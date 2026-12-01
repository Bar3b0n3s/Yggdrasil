#include "EnginePCH.h"
#include "Engine/Scene/AnimatorIk.h"

#include "Engine/Animation/AnimationIk.h"
#include "Engine/Animation/AnimationSampling.h"
#include "Engine/Asset/AssetManager.h"
#include "Engine/Core/Log.h"
#include "Engine/Core/Profiler.h"
#include "Engine/Physics/PhysicsLayers.h"
#include "Engine/Reflection/FuzzySuggest.h"
#include "Engine/Scene/AnimationSystem.h"
#include "Engine/Scene/Components/AnimationPoseComponent.h"
#include "Engine/Scene/Components/AnimatorComponent.h"
#include "Engine/Scene/Components/AnimatorIkComponent.h"
#include "Engine/Scene/Components/BoxColliderComponent.h"
#include "Engine/Scene/Components/CapsuleColliderComponent.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/MeshColliderComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Components/SphereColliderComponent.h"
#include "Engine/Scene/Components/TerrainColliderComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Private/AnimationTargets.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"

#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <format>
#include <iterator>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

// The solving pass and ANIMATION_IK_INVALID (AnimatorIk.h). Simulation path (§4.12): only + - * /, sqrt (glm's products,
// inverses, normalize and quat casts are built from them) and Core/DetMath, so every solve is bit-identical in every
// configuration.

namespace Engine {

	namespace Utils {

		constexpr float IkDegreesToRadians = 0.017453292519943295f;

		// A cause of ANIMATION_IK_INVALID: the field it names and its message and hint.
		struct IkCause
		{
			std::string Field{};
			std::string Message{};
			std::string Hint{};
		};

		// The names of `skeleton`'s joints, for "did you mean".
		static std::vector<std::string> CollectJointNames(const SkeletonData& skeleton)
		{
			std::vector<std::string> names;
			names.reserve(skeleton.Joints.size());
			for (const SkeletonJoint& joint : skeleton.Joints)
				names.push_back(joint.Name);
			return names;
		}

		static IkCause MakeMissingJoint(std::string_view path, std::string_view field, std::string_view name, const SkeletonData& skeleton)
		{
			const std::vector<std::string> names = CollectJointNames(skeleton);
			const std::vector<std::string> suggestions = FuzzySuggest(name, std::span<const std::string>(names));
			const std::string question = suggestions.empty() ? std::string() : std::format(" ({})", MakeDidYouMeanHint(suggestions));
			return IkCause{ .Field = std::string(field),
				.Message = std::format("The AnimatorIk of '{}' names the joint '{}'{} in {}, which the Skeleton of its Animator "
									   "does not hold; what names it is not solved.",
					path, name, question, field),
				.Hint = "Name a joint of the Animator's Skeleton exactly as the model names it; Animator:GetJointNames lists them." };
		}

		// The first ANIMATION_IK_INVALID cause of `ik` (AnimationIkInvalidCode's order), over `skeleton` when it loads (null:
		// no joint name is checked) and `layers` when known (null: no layer name is checked).
		static std::optional<IkCause> FindIkCause(std::string_view path, const AnimatorIkComponent& ik, const SkeletonData* skeleton,
			const PhysicsLayerTable* layers)
		{
			if (skeleton != nullptr)
			{
				for (const AnimatorIkLimb& limb : ik.Limbs)
				{
					for (const std::string* name : { &limb.Root, &limb.Mid, &limb.Tip })
					{
						if (!name->empty() && !FindSkeletonJoint(*skeleton, *name).has_value())
							return MakeMissingJoint(path, "Limbs", *name, *skeleton);
					}
				}
				const bool grounded = std::ranges::any_of(ik.Limbs, &AnimatorIkLimb::Ground);
				if (grounded && !ik.Ground.Pelvis.empty() && !FindSkeletonJoint(*skeleton, ik.Ground.Pelvis).has_value())
					return MakeMissingJoint(path, "Ground", ik.Ground.Pelvis, *skeleton);
				for (const std::string* name : { &ik.LookAt.Head, &ik.LookAt.Neck, &ik.LookAt.LeftEye, &ik.LookAt.RightEye })
				{
					if (!name->empty() && !FindSkeletonJoint(*skeleton, *name).has_value())
						return MakeMissingJoint(path, "LookAt", *name, *skeleton);
				}
				for (size_t index = 0; index < ik.Limbs.size(); ++index)
				{
					const AnimatorIkLimb& limb = ik.Limbs[index];
					const std::optional<uint32_t> root = FindSkeletonJoint(*skeleton, limb.Root);
					const std::optional<uint32_t> mid = FindSkeletonJoint(*skeleton, limb.Mid);
					const std::optional<uint32_t> tip = FindSkeletonJoint(*skeleton, limb.Tip);
					const bool chain = root.has_value() && mid.has_value() && tip.has_value()
						&& IsTwoBoneIkChain(*skeleton, TwoBoneIkChain{ .Root = *root, .Mid = *mid, .Tip = *tip });
					if (!chain)
					{
						return IkCause{ .Field = "Limbs",
							.Message = std::format("Limb {} of the AnimatorIk of '{}' ('{}', '{}', '{}') is not a chain of ancestors "
												   "(each of Root, Mid and Tip a joint, Root above Mid and Mid above Tip); the limb is "
												   "not solved.",
								index + 1, path, limb.Root, limb.Mid, limb.Tip),
							.Hint = "Name a two-bone chain of the Animator's Skeleton: a thigh, its shin and its foot, or an upper "
									"arm, its forearm and its hand." };
					}
				}
			}
			for (size_t index = 0; index < ik.Limbs.size(); ++index)
			{
				if (ik.Limbs[index].Ground && ik.Ground.Pelvis.empty())
				{
					return IkCause{ .Field = "Ground",
						.Message = std::format("Limb {} of the AnimatorIk of '{}' is grounded, but Ground.Pelvis names no joint; "
											   "ground placement does not run.",
							index + 1, path),
						.Hint = "Set Ground.Pelvis to the hips joint, the one lowered toward the lower foot." };
				}
			}
			if (layers != nullptr)
			{
				for (const std::string& layer : ik.Ground.Layers)
				{
					if (layers->FindLayer(layer).has_value())
						continue;
					std::vector<std::string> names(layers->GetNames().begin(), layers->GetNames().end());
					const std::vector<std::string> suggestions = FuzzySuggest(layer, std::span<const std::string>(names));
					const std::string question =
						suggestions.empty() ? std::string() : std::format(" ({})", MakeDidYouMeanHint(suggestions));
					return IkCause{ .Field = "Ground",
						.Message = std::format("The AnimatorIk of '{}' probes the physics layer '{}'{}, which the project does not "
											   "declare; its probes leave it out.",
							path, layer, question),
						.Hint = "Declare the layer in Physics.Layers with project.setSettings, or name a declared layer; an empty "
								"Layers probes every layer." };
				}
			}
			if (ik.LookAt.Head.empty() && (!ik.LookAt.Neck.empty() || !ik.LookAt.LeftEye.empty() || !ik.LookAt.RightEye.empty()))
			{
				return IkCause{ .Field = "LookAt",
					.Message = std::format("The LookAt of the AnimatorIk of '{}' names a neck or eyes but no Head; nothing turns.", path),
					.Hint = "Set LookAt.Head to the head joint, or clear the neck and eye names." };
			}
			return std::nullopt;
		}

		static AnimationSceneIssue MakeIkIssue(ConstEntity entity, IkCause cause)
		{
			return AnimationSceneIssue{ .Code = std::string(AnimationIkInvalidCode),
				.Severity = DiagnosticSeverity::Warning,
				.Entity = entity.GetUUID(),
				.Component = "AnimatorIk",
				.Field = std::move(cause.Field),
				.Message = std::move(cause.Message),
				.Hint = std::move(cause.Hint) };
		}

		// Whether a probe's hit on `entity` is ground: the entity holds a solid (non-trigger) collider component, or a Foliage
		// (whose bodies are static and solid, and whose hits name its entity on both counts), and no CharacterController
		// (whose capsule's and triggers' hits name its entity; its solid collider components form no body). Otherwise the
		// hit is a trigger or a character's capsule or trigger. A hit does not say which of its entity's bodies it struck,
		// so a trigger on an entity that also holds a solid collider counts as ground (an accepted limit, ADR 0077's W57.2
		// review fixes).
		static bool IsGroundEntity(ConstEntity entity)
		{
			if (entity.HasComponent<CharacterControllerComponent>())
				return false;
			const auto solid = [](const auto* collider)
			{
				return collider != nullptr && !collider->IsTrigger;
			};
			return solid(entity.TryGetComponent<BoxColliderComponent>()) || solid(entity.TryGetComponent<SphereColliderComponent>())
				|| solid(entity.TryGetComponent<CapsuleColliderComponent>()) || solid(entity.TryGetComponent<MeshColliderComponent>())
				|| entity.HasComponent<TerrainColliderComponent>() || entity.HasComponent<FoliageComponent>();
		}

		// Whether `entity` is `ancestor` or below it.
		static bool IsAtOrBelow(ConstEntity entity, ConstEntity ancestor)
		{
			for (ConstEntity current = entity; current.IsReadable(); current = current.GetParent())
			{
				if (current == ancestor)
					return true;
			}
			return false;
		}

		// The product of the local matrices of the entities from `ancestor` (excluded) down to `entity` (included), root side
		// first: `entity`'s matrix in `ancestor`'s space (`ancestor` at or above it).
		static glm::mat4 ComputeChainMatrix(ConstEntity ancestor, ConstEntity entity)
		{
			std::vector<ConstEntity> chain;
			for (ConstEntity current = entity; current.IsReadable() && current != ancestor; current = current.GetParent())
				chain.push_back(current);
			glm::mat4 matrix(1.0f);
			for (auto link = chain.rbegin(); link != chain.rend(); ++link)
				matrix = matrix * TransformSystem::ComputeLocalMatrix(link->GetComponent<TransformComponent>());
			return matrix;
		}

		// The pose of `target` relative to `animator` (decision 3F): through the local chains below their nearest common
		// ancestor when they share one, through both world matrices otherwise.
		static glm::mat4 ComputeRelativeMatrix(ConstEntity animator, ConstEntity target)
		{
			for (ConstEntity ancestor = animator; ancestor.IsReadable(); ancestor = ancestor.GetParent())
			{
				if (IsAtOrBelow(target, ancestor))
					return glm::affineInverse(ComputeChainMatrix(ancestor, animator)) * ComputeChainMatrix(ancestor, target);
			}
			return glm::affineInverse(TransformSystem::ComputeWorldMatrix(animator)) * TransformSystem::ComputeWorldMatrix(target);
		}

		static bool IsFiniteVector(const glm::vec3& vector)
		{
			return std::isfinite(vector.x) && std::isfinite(vector.y) && std::isfinite(vector.z);
		}

		static bool IsFiniteMatrix(const glm::mat4& matrix)
		{
			for (glm::length_t column = 0; column < 4; ++column)
			{
				if (!IsFiniteVector(glm::vec3(matrix[column])) || !std::isfinite(matrix[column][3]))
					return false;
			}
			return true;
		}

		// A goal of the Animator entity's space: its position, and its rotation unless its matrix does not decompose.
		struct ModelGoal
		{
			glm::vec3 Position{ 0.0f };
			std::optional<glm::quat> Rotation{};
		};

		// The goal `position` and `rotation` in `target`'s space (null: world space), in the space of `animator` (whose world
		// matrix's inverse is `toModel`); nullopt when the target is missing, pending destruction or disabled, or the result is
		// not finite. A result that does not decompose (a target scaled to nothing) has no rotation.
		static std::optional<ModelGoal> ResolveGoal(const Scene& scene, ConstEntity animator, const glm::mat4& toModel, UUID target,
			const glm::vec3& position, const glm::quat& rotation)
		{
			glm::mat4 local = glm::mat4_cast(glm::normalize(rotation));
			local[3] = glm::vec4(position, 1.0f);
			glm::mat4 goal = toModel * local;
			if (target.IsValid())
			{
				const ConstEntity entity = scene.FindEntityByID(target);
				if (!entity.IsValid() || entity.HasComponent<HierarchyDisabledTag>())
					return std::nullopt;
				goal = ComputeRelativeMatrix(animator, entity) * local;
			}
			if (!IsFiniteMatrix(goal))
				return std::nullopt;
			const Result<TransformDecomposition> decomposed = TransformSystem::DecomposeMatrix(goal);
			return ModelGoal{ .Position = glm::vec3(goal[3]),
				.Rotation = decomposed.has_value() ? std::optional(decomposed->Rotation) : std::nullopt };
		}

		// Whether `a` and `b` hold the same bits (a held state writes nothing; -0 and 0 serialize differently).
		static bool SameBits(float a, float b)
		{
			return std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b);
		}

		static bool SameBits(const glm::vec3& a, const glm::vec3& b)
		{
			return SameBits(a.x, b.x) && SameBits(a.y, b.y) && SameBits(a.z, b.z);
		}

		// One limb's joints as the pass resolved them this tick.
		struct ResolvedLimb
		{
			TwoBoneIkChain Chain{};
			bool Valid = false;
		};

		// What a grounded limb's probe found: the goal in world space and the drop it asks of the pelvis.
		struct GroundGoal
		{
			glm::vec3 Position{ 0.0f };
			glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
			float Drop = 0.0f;
		};

	}

	std::vector<AnimationSceneIssue> FindAnimatorIkIssues(const Scene& scene, AssetManager& assets, const PhysicsLayerTable* layers)
	{
		std::vector<AnimationSceneIssue> issues;
		if (scene.GetRegistry().view<AnimatorIkComponent>().empty())
			return issues;
		scene.ForEachCanonical([&issues, &assets, layers, &scene](ConstEntity entity)
		{
			const AnimatorIkComponent* ik = entity.TryGetComponent<AnimatorIkComponent>();
			if (ik == nullptr || !entity.IsActive())
				return;
			AssetRef<SkeletonData> skeleton;
			if (const AnimatorComponent* animator = entity.TryGetComponent<AnimatorComponent>())
				skeleton = Detail::LoadAnimationAsset<SkeletonData>(&assets, animator->Skeleton.GetHandle());
			if (std::optional<Utils::IkCause> cause = Utils::FindIkCause(scene.GetEntityPath(entity), *ik, skeleton.get(), layers))
				issues.push_back(Utils::MakeIkIssue(entity, std::move(*cause)));
		});
		return issues;
	}

	std::optional<uint32_t> AnimatorIkPass::FindJoint(const AssetRef<SkeletonData>& skeleton, std::string_view name)
	{
		if (name.empty())
			return std::nullopt;
		auto entry = std::ranges::find_if(m_Skeletons, [&skeleton](const SkeletonJoints& candidate)
		{
			return candidate.Skeleton.get() == skeleton.get();
		});
		if (entry == m_Skeletons.end())
		{
			m_Skeletons.push_back(SkeletonJoints{ .Skeleton = skeleton });
			entry = std::prev(m_Skeletons.end());
		}
		entry->Used = true;
		if (const auto found = entry->Joints.find(name); found != entry->Joints.end())
			return found->second;
		const std::optional<uint32_t> joint = FindSkeletonJoint(*skeleton, name);
		if (joint.has_value())
			entry->Joints.emplace(std::string(name), *joint);
		return joint;
	}

	void AnimatorIkPass::ReleaseJoints()
	{
		m_Skeletons.clear();
	}

	void AnimatorIkPass::Run(Scene& scene, const PhysicsSystem* physics, const SimStep& step, const AnimatorIkPoses& poses,
		std::vector<AnimationSceneIssue>& findings)
	{
		// Perf.py's animation part reads this zone (M57, decision 3L).
		ENGINE_PROFILE_SCOPE("AnimatorIkPass::Run");
		if (scene.GetRegistry().view<AnimatorIkComponent>().empty())
		{
			m_Skeletons.clear();
			return;
		}
		// M43: the AnimatorIk view in canonical order, counted in EntitiesVisited. Solving writes poses and two fields of the
		// component, never an AnimatorIk or an entity, so the list taken first is the whole-scene walk's.
		scene.CollectCanonical<AnimatorIkComponent>(m_Holders);
		scene.AddEntitiesVisited(m_Holders.size());
		const float fixedDelta = static_cast<float>(step.FixedDelta);
		const PhysicsLayerTable* layers = physics != nullptr ? &physics->GetLayers() : nullptr;
		for (const entt::entity handle : m_Holders)
		{
			const Entity entity(handle, &scene);
			if (!entity.IsValid() || !entity.HasComponent<AnimatorIkComponent>() || entity.HasComponent<HierarchyDisabledTag>())
				continue;
			const UUID id = entity.GetUUID();
			const auto local = poses.find(id);
			AnimationPoseComponent* posed = entity.TryGetComponent<AnimationPoseComponent>();
			if (local == poses.end() || posed == nullptr || posed->Skeleton == nullptr)
				continue;
			const AssetRef<SkeletonData> skeleton = posed->Skeleton;
			const AnimatorIkComponent ik = entity.GetComponent<AnimatorIkComponent>();
			AnimationPose pose = local->second;
			if (pose.Joints.size() < skeleton->Joints.size())
				continue;
			const glm::mat4 world = TransformSystem::ComputeWorldMatrix(entity);
			const Result<TransformDecomposition> frame = TransformSystem::DecomposeMatrix(world);
			if (!frame.has_value() || !Utils::IsFiniteMatrix(world))
				continue;
			const glm::mat4 toModel = glm::affineInverse(world);
			const glm::quat worldRotation = frame->Rotation;

			// The joints, by the pass's cache; a name that does not resolve is reported once for the entity.
			bool faulty = false;
			std::vector<Utils::ResolvedLimb> limbs(std::min(ik.Limbs.size(), static_cast<size_t>(MaxAnimatorIkLimbs)));
			for (size_t index = 0; index < limbs.size(); ++index)
			{
				const AnimatorIkLimb& limb = ik.Limbs[index];
				const std::optional<uint32_t> root = FindJoint(skeleton, limb.Root);
				const std::optional<uint32_t> mid = FindJoint(skeleton, limb.Mid);
				const std::optional<uint32_t> tip = FindJoint(skeleton, limb.Tip);
				if (root.has_value() && mid.has_value() && tip.has_value())
				{
					limbs[index].Chain = TwoBoneIkChain{ .Root = *root, .Mid = *mid, .Tip = *tip };
					limbs[index].Valid = IsTwoBoneIkChain(*skeleton, limbs[index].Chain);
				}
				faulty = faulty || !limbs[index].Valid;
			}
			const bool anyGrounded = std::ranges::any_of(ik.Limbs, &AnimatorIkLimb::Ground);
			const std::optional<uint32_t> pelvis = anyGrounded ? FindJoint(skeleton, ik.Ground.Pelvis) : std::nullopt;
			faulty = faulty || (anyGrounded && !pelvis.has_value());
			std::optional<LookAtIkJoints> lookJoints;
			if (!ik.LookAt.Head.empty())
			{
				LookAtIkJoints joints;
				const std::optional<uint32_t> head = FindJoint(skeleton, ik.LookAt.Head);
				joints.Neck = FindJoint(skeleton, ik.LookAt.Neck);
				joints.LeftEye = FindJoint(skeleton, ik.LookAt.LeftEye);
				joints.RightEye = FindJoint(skeleton, ik.LookAt.RightEye);
				faulty = faulty || !head.has_value() || (!ik.LookAt.Neck.empty() && !joints.Neck.has_value())
					|| (!ik.LookAt.LeftEye.empty() && !joints.LeftEye.has_value())
					|| (!ik.LookAt.RightEye.empty() && !joints.RightEye.has_value());
				if (head.has_value())
				{
					joints.Head = *head;
					lookJoints = joints;
				}
			}
			else
			{
				faulty = faulty || !ik.LookAt.Neck.empty() || !ik.LookAt.LeftEye.empty() || !ik.LookAt.RightEye.empty();
			}
			PhysicsLayerMask mask = ik.Ground.Layers.empty() ? AllPhysicsLayers : PhysicsLayerMask{ 0 };
			for (const std::string& name : ik.Ground.Layers)
			{
				const std::optional<uint32_t> layer = layers != nullptr ? layers->FindLayer(name) : std::nullopt;
				if (layer.has_value())
					mask |= PhysicsLayerMask{ 1 } << *layer;
				else
					faulty = faulty || layers != nullptr;
			}
			if (faulty && !m_Reported.contains(id) && m_Reported.size() < MaxAnimationSystemDiagnostics)
			{
				if (std::optional<Utils::IkCause> cause = Utils::FindIkCause(scene.GetEntityPath(entity), ik, skeleton.get(), layers))
				{
					m_Reported.insert(id);
					findings.push_back(Utils::MakeIkIssue(entity, std::move(*cause)));
				}
			}

			// 1. Ground placement: every probe from the animated pose, then the pelvis, then the grounded limbs.
			float pelvisOffset = ik.PelvisOffset;
			const float groundWeight = std::clamp(ik.Ground.Weight, 0.0f, 1.0f);
			const float pelvisStep =
				ik.Ground.PelvisSpeed > 0.0f ? ik.Ground.PelvisSpeed * fixedDelta : std::numeric_limits<float>::infinity();
			bool placing = false;
			for (size_t index = 0; index < limbs.size(); ++index)
				placing = placing || (limbs[index].Valid && ik.Limbs[index].Ground);
			placing = placing && groundWeight > 0.0f && pelvis.has_value();
			float targetOffset = 0.0f;
			std::vector<std::optional<Utils::GroundGoal>> grounds(limbs.size());
			if (placing)
			{
				ConstEntity plane = entity;
				for (ConstEntity current = entity; current.IsReadable(); current = current.GetParent())
				{
					if (current.HasComponent<CharacterControllerComponent>())
					{
						plane = current;
						break;
					}
				}
				const float planeHeight = TransformSystem::ComputeWorldMatrix(plane)[3][1];
				const float probeLength = ik.Ground.ProbeAbove + ik.Ground.ProbeBelow;
				std::optional<float> lowest;
				for (size_t index = 0; index < limbs.size(); ++index)
				{
					if (!limbs[index].Valid || !ik.Limbs[index].Ground || physics == nullptr || !(probeLength > 0.0f))
						continue;
					const glm::vec3 tip(world * ComputeJointModelTransform(*skeleton, pose, limbs[index].Chain.Tip)[3]);
					const Result<std::vector<PhysicsRaycastHit>> hits = physics->RaycastAll(
						tip + glm::vec3(0.0f, ik.Ground.ProbeAbove, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), probeLength, mask);
					if (!hits.has_value())
						continue;
					const auto ground = std::ranges::find_if(*hits, [&scene, plane](const PhysicsRaycastHit& hit)
					{
						const ConstEntity body = scene.FindEntityByID(hit.Body);
						const ConstEntity collider = scene.FindEntityByID(hit.Entity);
						return !(body.IsValid() && Utils::IsAtOrBelow(body, plane)) && collider.IsValid()
							&& Utils::IsGroundEntity(collider);
					});
					if (ground == hits->end())
						continue;
					const std::optional<glm::vec3> normal =
						glm::length(ground->Normal) > MinIkLength ? std::optional(glm::normalize(ground->Normal)) : std::nullopt;
					if (!normal.has_value())
						continue;
					const float lift = std::max(tip.y - planeHeight - ik.Ground.FootHeight, 0.0f);
					Utils::GroundGoal goal;
					goal.Position = ground->Point + *normal * ik.Ground.FootHeight + glm::vec3(0.0f, lift, 0.0f);
					const glm::quat align = SlerpQuaternion(glm::quat(1.0f, 0.0f, 0.0f, 0.0f),
						ComputeShortestRotation(glm::vec3(0.0f, 1.0f, 0.0f), *normal), ik.Ground.AlignToSlope);
					goal.Rotation = align * worldRotation * ComputeJointModelRotation(*skeleton, pose, limbs[index].Chain.Tip);
					goal.Drop = goal.Position.y - tip.y;
					lowest = lowest.has_value() ? std::min(*lowest, goal.Drop) : goal.Drop;
					grounds[index] = goal;
				}
				if (lowest.has_value())
					targetOffset = std::clamp(*lowest, -std::max(ik.Ground.MaxPelvisDrop, 0.0f), 0.0f);
			}
			pelvisOffset += std::clamp(targetOffset - pelvisOffset, -pelvisStep, pelvisStep);
			if (placing)
			{
				const glm::vec3 lowered = glm::inverse(glm::mat3(world)) * glm::vec3(0.0f, pelvisOffset * groundWeight, 0.0f);
				if (Utils::IsFiniteVector(lowered))
					OffsetJointTranslation(*skeleton, pose, *pelvis, lowered);
				for (size_t index = 0; index < limbs.size(); ++index)
				{
					if (!grounds[index].has_value())
						continue;
					const AnimatorIkLimb& limb = ik.Limbs[index];
					static_cast<void>(SolveTwoBoneIk(*skeleton, pose, limbs[index].Chain,
						TwoBoneIkGoal{ .Position = glm::vec3(toModel * glm::vec4(grounds[index]->Position, 1.0f)),
							.Rotation = glm::conjugate(worldRotation) * grounds[index]->Rotation,
							.Pole = limb.Pole,
							.Weight = limb.Weight * groundWeight,
							.RotationWeight = limb.RotationWeight }));
				}
			}

			// 2. The other limbs, in list order, each on its target's pose in the Animator entity's space.
			for (size_t index = 0; index < limbs.size(); ++index)
			{
				const AnimatorIkLimb& limb = ik.Limbs[index];
				if (!limbs[index].Valid || limb.Ground || !(limb.Weight > 0.0f))
					continue;
				const std::optional<Utils::ModelGoal> goal =
					Utils::ResolveGoal(scene, entity, toModel, limb.Target, limb.Position, limb.Rotation);
				if (!goal.has_value())
					continue;
				static_cast<void>(SolveTwoBoneIk(*skeleton, pose, limbs[index].Chain,
					TwoBoneIkGoal{ .Position = goal->Position,
						.Rotation = goal->Rotation.value_or(glm::quat(1.0f, 0.0f, 0.0f, 0.0f)),
						.Pole = limb.Pole,
						.Weight = limb.Weight,
						.RotationWeight = goal->Rotation.has_value() ? limb.RotationWeight : 0.0f }));
			}

			// 3. The look-at, last: LookDirection turns toward the point, and the head, neck and eyes follow it.
			glm::vec3 lookDirection = ik.LookDirection;
			if (lookJoints.has_value() && ik.LookAt.Weight > 0.0f)
			{
				const std::optional<Utils::ModelGoal> point =
					Utils::ResolveGoal(scene, entity, toModel, ik.LookAt.Target, ik.LookAt.Position, glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
				if (point.has_value())
				{
					const glm::vec3 head(ComputeJointModelTransform(*skeleton, pose, lookJoints->Head)[3]);
					const glm::vec3 toPoint = point->Position - head;
					const float distance = std::sqrt(glm::dot(toPoint, toPoint));
					if (std::isfinite(distance) && distance > MinIkLength)
					{
						const float turn = ik.LookAt.TurnSpeed > 0.0f ? ik.LookAt.TurnSpeed * Utils::IkDegreesToRadians * fixedDelta
																	  : std::numeric_limits<float>::infinity();
						lookDirection = TurnTowards(lookDirection, toPoint / distance, turn);
						LookAtIkGoal goal;
						goal.Point = head + lookDirection * distance;
						goal.Forward = ik.LookAt.Forward;
						goal.Up = ik.LookAt.Up;
						goal.MaxYaw = ik.LookAt.MaxYaw * Utils::IkDegreesToRadians;
						goal.MaxPitch = ik.LookAt.MaxPitch * Utils::IkDegreesToRadians;
						goal.EyeMaxAngle = ik.LookAt.EyeMaxAngle * Utils::IkDegreesToRadians;
						goal.NeckShare = ik.LookAt.NeckShare;
						goal.Weight = ik.LookAt.Weight;
						static_cast<void>(SolveLookAt(*skeleton, pose, *lookJoints, goal));
					}
				}
			}

			// 4. The solved pose, composed once; one that is not finite is dropped for the tick, with one warning.
			std::vector<glm::mat4> model = ComputeJointModelTransforms(*skeleton, pose);
			const bool finite =
				std::ranges::all_of(model, Utils::IsFiniteMatrix) && std::isfinite(pelvisOffset) && Utils::IsFiniteVector(lookDirection);
			if (!finite)
			{
				if (m_NonFiniteLogged.insert(id).second)
				{
					ENGINE_CORE_WARN("The AnimatorIk of entity {} ('{}') at tick {} solved a pose that is not finite; the Animator "
									 "keeps its stepped pose for the tick, and later such ticks of this entity are not logged",
						id.ToString(), scene.GetEntityPath(entity), step.Tick);
				}
				continue;
			}
			posed->Skin = ComputeSkinMatrices(*skeleton, model);
			posed->JointModel = std::move(model);

			// 5. The state, through the scene only when it changed bit for bit.
			if (!Utils::SameBits(pelvisOffset, ik.PelvisOffset) || !Utils::SameBits(lookDirection, ik.LookDirection))
			{
				entity.Patch<AnimatorIkComponent>([pelvisOffset, lookDirection](AnimatorIkComponent& written)
				{
					written.PelvisOffset = pelvisOffset;
					written.LookDirection = lookDirection;
				});
			}
		}
		std::erase_if(m_Skeletons, [](const SkeletonJoints& entry)
		{
			return !entry.Used;
		});
		for (SkeletonJoints& entry : m_Skeletons)
			entry.Used = false;
	}

}
