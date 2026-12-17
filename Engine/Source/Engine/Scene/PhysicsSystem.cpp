#include "EnginePCH.h"
#include "Engine/Scene/PhysicsSystem.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Core/Assert.h"
#include "Engine/Core/Hash.h"
#include "Engine/Core/Log.h"
#include "Engine/Core/Profiler.h"
#include "Engine/Reflection/FieldType.h"
#include "Engine/Scene/Components/BoxColliderComponent.h"
#include "Engine/Scene/Components/BuoyancyComponent.h"
#include "Engine/Scene/Components/CapsuleColliderComponent.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/ColliderSurfaceComponent.h"
#include "Engine/Scene/Components/DisabledTag.h"
#include "Engine/Scene/Components/IDComponent.h"
#include "Engine/Scene/Components/MassPropertiesComponent.h"
#include "Engine/Scene/Components/MeshColliderComponent.h"
#include "Engine/Scene/Components/MeshRendererComponent.h"
#include "Engine/Scene/Components/RelationshipComponent.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Components/SphereColliderComponent.h"
#include "Engine/Scene/Components/TerrainColliderComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsMassValidation.h"
#include "Engine/Scene/Private/PhysicsBodySettings.h"
#include "Engine/Scene/Private/PhysicsSystemState.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"

#include <glm/gtc/matrix_inverse.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <format>
#include <iterator>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>

// The play session's physics (PhysicsSystem.h). How the parts fit:
//   - Rebuilds. EnTT signals on the physics components, MeshRenderer and DisabledTag, and a comparison of the hierarchy
//     whenever the scene's revision moved, tell PreStep that the composition may have changed: it composes again
//     (ComposePhysicsBodies) and diffs the plans against the created bodies by (owner, origin). Everything a body's shape
//     was built from that changes without a signal (local transforms, written directly by runtime systems and scripts, and
//     the versions of meshes and M26's heightfields) is compared bit for bit every PreStep (PhysicsShapeInput,
//     PhysicsAssetInput), and the entities it was built from are compared again when the hierarchy changed. A body is
//     described again only when one of these changed, so a moving body whose shape inputs stay the same is never touched.
//     M26 (Docs/Decisions/0037-m26-contract.md decision 21): a TerrainCollider and its Terrain signal like the collider
//     components; its own entity's implicit static body, when it holds the TerrainCollider, takes its friction and
//     restitution (MakeBodySettings), as the composition gives that body its layer.
//   - Pairs. Records are keyed by sub-shape contact (PhysicsSubShapeKey) and grouped into pairs of owners
//     (PhysicsPairKey). A pair's reference count is its number of contacts; enters and exits are its transitions from and
//     to zero over a step. Jolt reports OnContactRemoved when a pair of bodies falls asleep, although they still touch;
//     such a removal (both bodies asleep after the step, no character listener involved) leaves the contact dormant
//     instead: it keeps counting, a later OnContactAdded for it changes nothing, and it is dropped (possibly ending its
//     pair) only after a step that began with one of its bodies awake and did not report it again. So sleeping never ends
//     a pair, and a sleeping body that is moved away still gets its exit.
//   - Touching (M20, Docs/Decisions/0031-m20-contract.md decision 3). A contact remembers whether it touched (its Added
//     record's Touching, or a Touched record since); a pair remembers whether one of its contacts touched since it began
//     (PhysicsPair::Touched), and an inactive pair enters at the PostStep that sets it. A pair whose enter was dropped has
//     set it already, so it never enters again; the flush that follows removes it.
//   - Collider pairs (M20, decision 2). A contact also counts in a collider pair for each side whose collider is a scripted
//     gathered collider. PostStep keeps them in step after the records: it resolves again the colliders of the contacts of
//     bodies whose shape PreStep replaced in place (Jolt keeps a persisting contact's sub-shape IDs, whose collider may have
//     changed), links each scripted gathered collider's contacts to its collider pairs, and unlinks every contact of a
//     collider that is not one any more (an active pair of a collider still present then ends with a synthesized exit, as an
//     unconfirmed pair does). Collider pairs never wake bodies and never count in the stats or physics.bodyInfo, so they
//     cannot change the simulation or what body pairs report. They see the sub-shape contacts Jolt reports: its manifold
//     reduction merges a body pair's contacts whose normals agree into the manifold of the first sub-shape pair it found,
//     so of two coplanar pieces under one body, only that one counts the merged contact.
//   - Callbacks to the listener run with Dispatching set; the step hooks assert it is clear. Diagnostics raised inside a
//     hook are logged at once and heard by the listener when the hook's own work is done, so a listener that changes the
//     scene never runs in the middle of a rebuild.
//   - Range. Every pose the system hands to the world or a character passes IsPlaceablePhysicsPose first. A Transform
//     written beyond it is not applied: PreStep writes the body's own pose back into it (the values PostStep last wrote,
//     or the pose the body was placed at), and a Kinematic body stops there instead of keeping its last velocity.
//   - The cross-indexes (Pairs, Contacts, ContactsByBody, PairsByOwner, GatheredContacts, ColliderPairsByCollider,
//     BodiesByOwner, GatheredColliders) are kept in step by the functions that change them; a lookup that finds one out of
//     step is verified (ENGINE_CORE_VERIFY, also in Dist), since going on would corrupt the pair state.

namespace Engine {

	namespace {

		// The largest force, impulse, torque, velocity or gravity component that the body functions accept (PhysicsSystem.h
		// "out-of-range value"; positions: MaxPhysicsCoordinate): far beyond any game, and far enough below the float range
		// that Jolt's products of such values stay finite (PhysicsWorld bounds what forces add to a velocity in one step).
		constexpr float MaxVectorMagnitude = 1.0e12f;

		// One pair event before dispatch (§9.4 steps 2 to 4).
		struct PendingPairEvent
		{
			PhysicsPairKey Key{};
			PhysicsEventType Type = PhysicsEventType::CollisionEnter;
			bool Synthesized = false;
			// CollisionEnter: the first contact, its normal pointing from the pair's Low owner towards its High owner.
			glm::vec3 Point = glm::vec3(0.0f);
			glm::vec3 Normal = glm::vec3(0.0f, 1.0f, 0.0f);
			float RelativeSpeed = 0.0f;
			// Enter events: the collider entities of the first sub-shape pair.
			UUID LowCollider{};
			UUID HighCollider{};
			// A collider pair's: its collider's body owner (PhysicsEvent::SelfBody).
			UUID ColliderBody{};
		};

		// A pair as PostStep first found it, before the step's records changed it.
		struct PairBefore
		{
			size_t Contacts = 0;
			bool Touched = false;
		};

		// The first contact of a pair entering this step, oriented from the pair's Low side to its High one (a collider pair's
		// sides are its collider's and its partner's). The step's records arrive in a different order every run, so "first" is
		// the smallest by a total order on the record's content.
		struct FirstContact
		{
			UUID LowCollider{};
			UUID HighCollider{};
			uint32_t LowSubShape = 0;
			uint32_t HighSubShape = 0;
			std::array<uint32_t, 7> Bits{}; // point, normal and speed as bit patterns
			glm::vec3 Point = glm::vec3(0.0f);
			glm::vec3 Normal = glm::vec3(0.0f, 1.0f, 0.0f);
			float RelativeSpeed = 0.0f;

			[[nodiscard]] bool operator<(const FirstContact& other) const
			{
				return std::tie(LowCollider, HighCollider, LowSubShape, HighSubShape, Bits)
					< std::tie(other.LowCollider, other.HighCollider, other.LowSubShape, other.HighSubShape, other.Bits);
			}
		};

		// A pair FlushDestroyed closes: who gets a synthesized exit, and the colliders it names.
		struct ClosingPair
		{
			PhysicsPairKey Key{};
			bool ToLow = false;
			bool ToHigh = false;
			UUID LowCollider{};
			UUID HighCollider{};
			UUID ColliderBody{};
		};

		// A body or character inner body resolved to its owner and the collider entity of a sub-shape.
		struct ResolvedBody
		{
			UUID Owner{};
			UUID Collider{};
		};

	}

	namespace Utils {

		template<typename Component, auto Handler, typename Instance>
		static void ConnectComponentSignals(entt::registry& registry, Instance& instance)
		{
			registry.on_construct<Component>().template connect<Handler>(instance);
			registry.on_update<Component>().template connect<Handler>(instance);
			registry.on_destroy<Component>().template connect<Handler>(instance);
		}

		template<typename Component, typename Instance>
		static void DisconnectComponentSignals(entt::registry& registry, Instance& instance)
		{
			registry.on_construct<Component>().disconnect(&instance);
			registry.on_update<Component>().disconnect(&instance);
			registry.on_destroy<Component>().disconnect(&instance);
		}

		// The registry names of the marked components, in PhysicsMarkComponent order.
		constexpr std::array<std::string_view, 10> MarkComponentNames = { "RigidBody", "BoxCollider", "SphereCollider", "CapsuleCollider",
			"MeshCollider", "CharacterController", "MeshRenderer", "TerrainCollider", "Terrain", "MassProperties" };

		// M65: the bytes of `value` appended (a float's bits, so inputs compare bit for bit).
		template<typename T>
		static void AppendInputBytes(std::vector<std::byte>& bytes, const T& value)
		{
			static_assert(std::is_trivially_copyable_v<T>);
			const auto raw = std::bit_cast<std::array<std::byte, sizeof(T)>>(value);
			bytes.insert(bytes.end(), raw.begin(), raw.end());
		}

		static void AppendInputBytes(std::vector<std::byte>& bytes, const std::string& value)
		{
			AppendInputBytes(bytes, static_cast<uint64_t>(value.size()));
			const std::span<const std::byte> raw = std::as_bytes(std::span(value));
			bytes.insert(bytes.end(), raw.begin(), raw.end());
		}

		// M65: a section of the inputs: its tag, then `append`'s bytes, when `component` is present.
		template<typename Component, typename Append>
		static void AppendInputSection(std::vector<std::byte>& bytes, PhysicsMarkComponent tag, const Component* component, Append&& append)
		{
			if (component == nullptr)
				return;
			AppendInputBytes(bytes, tag);
			append(*component);
		}

		static bool SameBits(float a, float b)
		{
			return std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b);
		}

		static bool SameBits(const glm::vec3& a, const glm::vec3& b)
		{
			return SameBits(a.x, b.x) && SameBits(a.y, b.y) && SameBits(a.z, b.z);
		}

		static bool SameBits(const glm::quat& a, const glm::quat& b)
		{
			return SameBits(a.x, b.x) && SameBits(a.y, b.y) && SameBits(a.z, b.z) && SameBits(a.w, b.w);
		}

		static bool SameBits(const glm::mat4& a, const glm::mat4& b)
		{
			for (glm::length_t column = 0; column < 4; ++column)
			{
				for (glm::length_t row = 0; row < 4; ++row)
				{
					if (!SameBits(a[column][row], b[column][row]))
						return false;
				}
			}
			return true;
		}

		static std::unexpected<Error> MakeNoBodyError(UUID entity)
		{
			return std::unexpected(Error(ErrorCode::NotFound, std::format("entity {} has no physics body", entity))
					.WithHint("bodies exist for enabled entities with a RigidBody whose colliders the physics composition accepts"));
		}

		static std::unexpected<Error> MakeMotionTypeError(UUID entity, PhysicsMotionType type, std::string_view operation, std::string_view needed)
		{
			return std::unexpected(Error(ErrorCode::InvalidState,
				std::format("the body of entity {} is {}, and {} needs a {} body", entity, PhysicsMotionTypeToString(type), operation, needed)));
		}

		// The refusal of a velocity on a body that is not Dynamic: a Kinematic body's velocity comes from its Transform at every
		// step (PreStep's MoveKinematic), so a velocity set on it would be overwritten before the step uses it.
		static std::unexpected<Error> MakeVelocityError(UUID entity, PhysicsMotionType type, std::string_view operation)
		{
			std::unexpected<Error> error = MakeMotionTypeError(entity, type, operation, "Dynamic");
			if (type == PhysicsMotionType::Kinematic)
				return std::unexpected(std::move(error).error().WithHint("Kinematic bodies follow their Transform: move them with MoveKinematic"));
			return error;
		}

		// InvalidArgument unless every component is finite and at most `limit` in magnitude.
		static Status CheckVector(const glm::vec3& value, float limit, std::string_view what)
		{
			if (!IsFinite(value))
				return MakeError(ErrorCode::InvalidArgument, "the {} ({}, {}, {}) is not finite", what, value.x, value.y, value.z);
			if (std::abs(value.x) > limit || std::abs(value.y) > limit || std::abs(value.z) > limit)
				return MakeError(ErrorCode::InvalidArgument, "the {} ({}, {}, {}) is out of range: each component must be at most {}", what, value.x,
					value.y, value.z, limit);
			return {};
		}

		// The unit quaternion `rotation` normalized, or InvalidArgument when it is not finite or not unit (within the Quat field
		// rule's tolerance).
		static Result<glm::quat> CheckRotation(const glm::quat& rotation)
		{
			if (!IsFinite(rotation))
				return MakeError(ErrorCode::InvalidArgument, "the rotation ({}, {}, {}, {}) is not finite", rotation.x, rotation.y, rotation.z, rotation.w);
			const double length = std::sqrt(static_cast<double>(rotation.x) * rotation.x + static_cast<double>(rotation.y) * rotation.y
				+ static_cast<double>(rotation.z) * rotation.z + static_cast<double>(rotation.w) * rotation.w);
			if (std::abs(length - 1.0) > UnitQuaternionTolerance)
				return MakeError(ErrorCode::InvalidArgument, "the rotation ({}, {}, {}, {}) is not a unit quaternion (length {})", rotation.x, rotation.y,
					rotation.z, rotation.w, length);
			return glm::normalize(rotation);
		}

		// The entity's world matrix: WorldTransformComponent, which the step hooks find current (PlaySession runs
		// TransformSystem::Update before PreStep and before the system is created), else computed from the parent chain.
		static glm::mat4 GetWorldMatrix(ConstEntity entity)
		{
			if (const WorldTransformComponent* world = entity.TryGetComponent<WorldTransformComponent>())
				return world->Matrix;
			return TransformSystem::ComputeWorldMatrix(entity);
		}

		// A body origin's world pose from its entity: the world translation and the world rotation (TransformSystem's
		// convention: the parent's world rotation times the local one), without scale (baked into the shape).
		static PhysicsPose GetWorldPose(ConstEntity entity, const glm::mat4& world)
		{
			return PhysicsPose{ .Position = glm::vec3(world[3]), .Rotation = TransformSystem::GetWorldRotation(entity) };
		}

		// Writes the entity's local Translation and Rotation back to `translation` and `rotation` (values the system wrote or
		// placed the body from), directly (a runtime write, §5.1): a Transform written beyond the physics range is not applied.
		static void RestoreLocalPose(Entity entity, const glm::vec3& translation, const glm::quat& rotation)
		{
			TransformComponent& transform = entity.GetComponent<TransformComponent>();
			transform.Translation = translation;
			transform.Rotation = rotation;
			entity.GetScene()->MarkTransformWritten(entity);
		}

		// Writes `pose` as the entity's local Translation and Rotation, through the parent's current world inverse, directly
		// (a runtime write, §5.1); returns what it wrote.
		static std::pair<glm::vec3, glm::quat> WriteWorldPose(Entity entity, const PhysicsPose& pose)
		{
			TransformComponent& transform = entity.GetComponent<TransformComponent>();
			const Entity parent = entity.GetParent();
			if (parent.IsValid())
			{
				const glm::mat4 parentWorld = TransformSystem::ComputeWorldMatrix(parent);
				transform.Translation = glm::vec3(glm::affineInverse(parentWorld) * glm::vec4(pose.Position, 1.0f));
				transform.Rotation = glm::normalize(glm::conjugate(TransformSystem::GetWorldRotation(parent)) * pose.Rotation);
			}
			else
			{
				transform.Translation = pose.Position;
				transform.Rotation = pose.Rotation;
			}
			entity.GetScene()->MarkTransformWritten(entity);
			return { transform.Translation, transform.Rotation };
		}

		// M44: writes each wheel entity's local Translation and Rotation from its wheel's pose (PhysicsSystem.h's M44 paragraph)
		// directly (a runtime write, §5.1), only where a bit differs, and marks each write (M43's change tracking).
		static void WriteWheelPoses(Scene& scene, std::span<const PhysicsWheelPose> poses)
		{
			for (const PhysicsWheelPose& pose : poses)
			{
				Entity wheel = scene.FindEntityByID(pose.Entity);
				TransformComponent& transform = wheel.GetComponent<TransformComponent>();
				if (SameBits(transform.Translation, pose.Translation) && SameBits(transform.Rotation, pose.Rotation))
					continue;
				transform.Translation = pose.Translation;
				transform.Rotation = pose.Rotation;
				// M43 (§5.2): a direct write is marked, so the next update recomputes the wheel's subtree and the world-change
				// lists and the render static cache see it.
				scene.MarkTransformWritten(wheel);
			}
		}

		// The body settings of `plan` (BodyDescription without its shape, pose and velocities, §9.2 "Body settings").
		static BodyDescription MakeBodySettings(const PhysicsBodyPlan& plan, ConstEntity owner)
		{
			BodyDescription settings;
			settings.MotionType = plan.MotionType;
			settings.Layer = plan.Layer;
			settings.IsSensor = plan.IsSensor;
			// §9.2: sensors detect kinematic platforms and character inner bodies.
			settings.CollideKinematicVsNonDynamic = plan.IsSensor;
			settings.UserData = plan.Owner.GetValue();
			settings.CollisionGroup = plan.CollisionGroup.GetValue();
			if (plan.Origin == PhysicsBodyOrigin::RigidBody)
			{
				const RigidBodyComponent& body = owner.GetComponent<RigidBodyComponent>();
				settings.MotionQuality = ToPhysicsMotionQuality(body.MotionQuality);
				settings.AllowedDofs = GetRigidBodyDofs(body);
				settings.Mass = body.Mass;
				settings.Friction = body.Friction;
				settings.Restitution = body.Restitution;
				settings.LinearDamping = body.LinearDamping;
				settings.AngularDamping = body.AngularDamping;
				settings.GravityFactor = body.GravityFactor;
				settings.MaxLinearVelocity = body.MaxLinearVelocity;
				settings.MaxAngularVelocity = body.MaxAngularVelocity;
				settings.AllowSleeping = body.AllowSleeping;
				settings.EnhancedInternalEdgeRemoval = body.EnhancedInternalEdgeRemoval;
				// M44: a Dynamic body's MassProperties (the world ignores it for any other, so it is read for none).
				if (plan.MotionType == PhysicsMotionType::Dynamic && !plan.IsSensor)
					settings.MassOverride = GetPhysicsMassOverride(owner);
			}
			else if (plan.Origin == PhysicsBodyOrigin::ImplicitStatic && HoldsOwnTerrainCollider(plan.Colliders, plan.Owner))
			{
				// M26 (decision 21): a terrain's own implicit static body has the TerrainCollider's material.
				const TerrainColliderComponent& terrain = owner.GetComponent<TerrainColliderComponent>();
				settings.Friction = terrain.Friction;
				settings.Restitution = terrain.Restitution;
			}
			return settings;
		}

		static bool SameBodySettings(const BodyDescription& a, const BodyDescription& b)
		{
			return std::tie(a.MotionType, a.Layer, a.IsSensor, a.CollideKinematicVsNonDynamic, a.MotionQuality, a.AllowedDofs, a.Mass, a.Friction,
					   a.Restitution, a.LinearDamping, a.AngularDamping, a.GravityFactor, a.MaxLinearVelocity, a.MaxAngularVelocity, a.AllowSleeping,
					   a.EnhancedInternalEdgeRemoval, a.UserData, a.CollisionGroup, a.MassOverride)
				== std::tie(b.MotionType, b.Layer, b.IsSensor, b.CollideKinematicVsNonDynamic, b.MotionQuality, b.AllowedDofs, b.Mass, b.Friction,
					b.Restitution, b.LinearDamping, b.AngularDamping, b.GravityFactor, b.MaxLinearVelocity, b.MaxAngularVelocity, b.AllowSleeping,
					b.EnhancedInternalEdgeRemoval, b.UserData, b.CollisionGroup, b.MassOverride);
		}

		static bool SameGeometry(const PhysicsShapeGeometry& a, const PhysicsShapeGeometry& b)
		{
			if (a.index() != b.index())
				return false;
			if (const BoxShapeGeometry* box = std::get_if<BoxShapeGeometry>(&a))
				return box->HalfExtents == std::get<BoxShapeGeometry>(b).HalfExtents;
			if (const SphereShapeGeometry* sphere = std::get_if<SphereShapeGeometry>(&a))
				return sphere->Radius == std::get<SphereShapeGeometry>(b).Radius;
			if (const CapsuleShapeGeometry* capsule = std::get_if<CapsuleShapeGeometry>(&a))
			{
				const CapsuleShapeGeometry& other = std::get<CapsuleShapeGeometry>(b);
				return capsule->HalfHeight == other.HalfHeight && capsule->Radius == other.Radius;
			}
			if (const ConvexHullShapeGeometry* hull = std::get_if<ConvexHullShapeGeometry>(&a))
				return hull->Points == std::get<ConvexHullShapeGeometry>(b).Points;
			if (const MeshShapeGeometry* mesh = std::get_if<MeshShapeGeometry>(&a))
			{
				const MeshShapeGeometry& other = std::get<MeshShapeGeometry>(b);
				return mesh->Vertices == other.Vertices && mesh->Indices == other.Indices;
			}
			// M26 (C26.1, decision 21): a terrain's height field, which stream T-B composes. M54
			// (Docs/Decisions/0074-m54-terrain-for-islands.md decisions 3C and 3H; ADR 0060's phase-10 ledger, amended at M54's
			// W54.1 review): and its holes and cell layers, so a run-time change to either replaces the terrain's Jolt shape.
			if (const HeightFieldShapeGeometry* heightField = std::get_if<HeightFieldShapeGeometry>(&a))
			{
				const HeightFieldShapeGeometry& other = std::get<HeightFieldShapeGeometry>(b);
				return heightField->SampleCount == other.SampleCount && heightField->CellSize == other.CellSize && heightField->Heights == other.Heights
					&& heightField->Holes == other.Holes && heightField->CellLayers == other.CellLayers;
			}
			return std::get<SharedShapeGeometry>(a).Shape == std::get<SharedShapeGeometry>(b).Shape;
		}

		static bool SameShapeDescription(const BodyShapeDescription& a, const BodyShapeDescription& b)
		{
			return std::equal(a.Colliders.begin(), a.Colliders.end(), b.Colliders.begin(), b.Colliders.end(),
				[](const ColliderShapeDescription& left, const ColliderShapeDescription& right)
			{
				return left.UserData == right.UserData && left.Scale == right.Scale && left.Position == right.Position && left.Rotation == right.Rotation
					&& SameGeometry(left.Geometry, right.Geometry);
			});
		}

		static bool SameColliders(const std::vector<PhysicsColliderPlan>& a, const std::vector<PhysicsColliderPlan>& b)
		{
			return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const PhysicsColliderPlan& left, const PhysicsColliderPlan& right)
			{
				return left.Entity == right.Entity && left.Type == right.Type && left.IsTrigger == right.IsTrigger;
			});
		}

#if defined(ENGINE_DEBUG)
		// M65: whether two plans are one (the Debug full-composition check, decision 3B).
		static bool SamePlan(const PhysicsBodyPlan& a, const PhysicsBodyPlan& b)
		{
			return std::tie(a.Owner, a.Origin, a.MotionType, a.IsSensor, a.Layer, a.CollisionGroup, a.IsCreatable)
				== std::tie(b.Owner, b.Origin, b.MotionType, b.IsSensor, b.Layer, b.CollisionGroup, b.IsCreatable)
				&& SameColliders(a.Colliders, b.Colliders);
		}
#endif

		// M65: whether `entity` holds a RigidBody, a CharacterController or a solid collider, whose plan gathers descendants
		// or carries them state (PhysicsComposition.h): a unit widens to its topmost such ancestor (decision 3B).
		static bool MakesBodies(ConstEntity entity)
		{
			if (entity.HasComponent<RigidBodyComponent>() || entity.HasComponent<CharacterControllerComponent>())
				return true;
			const BoxColliderComponent* box = entity.TryGetComponent<BoxColliderComponent>();
			const SphereColliderComponent* sphere = entity.TryGetComponent<SphereColliderComponent>();
			const CapsuleColliderComponent* capsule = entity.TryGetComponent<CapsuleColliderComponent>();
			const MeshColliderComponent* mesh = entity.TryGetComponent<MeshColliderComponent>();
			const TerrainComponent* terrain = entity.TryGetComponent<TerrainComponent>();
			return (box != nullptr && !box->IsTrigger) || (sphere != nullptr && !sphere->IsTrigger) || (capsule != nullptr && !capsule->IsTrigger)
				|| (mesh != nullptr && !mesh->IsTrigger)
				|| (entity.HasComponent<TerrainColliderComponent>() && terrain != nullptr && terrain->Heightfield.IsValid());
		}

		static bool SameCharacterDescription(const CharacterControllerDescription& a, const CharacterControllerDescription& b)
		{
			return std::tie(a.Height, a.Radius, a.MaxSlopeAngle, a.StepHeight, a.Mass, a.Layer, a.UserData, a.CollisionGroup)
				== std::tie(b.Height, b.Radius, b.MaxSlopeAngle, b.StepHeight, b.Mass, b.Layer, b.UserData, b.CollisionGroup);
		}

		// `message` without a leading "<PHYSICS CODE>: ".
		static std::string_view StripCode(std::string_view message, std::string_view code)
		{
			if (!code.empty() && message.starts_with(code) && message.size() > code.size() + 1)
				return message.substr(code.size() + 2);
			return message;
		}

		// The sub-shape key of a record, its bodies ordered by handle value.
		static PhysicsSubShapeKey MakeSubShapeKey(const ContactEvent& record)
		{
			if (record.BodyA.GetValue() <= record.BodyB.GetValue())
				return { record.BodyA.GetValue(), record.SubShapeA, record.BodyB.GetValue(), record.SubShapeB, record.FromCharacter };
			return { record.BodyB.GetValue(), record.SubShapeB, record.BodyA.GetValue(), record.SubShapeA, record.FromCharacter };
		}

		static PhysicsEventType GetEnterType(PhysicsPairKind kind)
		{
			return kind == PhysicsPairKind::Trigger ? PhysicsEventType::TriggerEnter : PhysicsEventType::CollisionEnter;
		}

		static PhysicsEventType GetExitType(PhysicsPairKind kind)
		{
			return kind == PhysicsPairKind::Trigger ? PhysicsEventType::TriggerExit : PhysicsEventType::CollisionExit;
		}

		static bool IsEnter(PhysicsEventType type)
		{
			return type == PhysicsEventType::CollisionEnter || type == PhysicsEventType::TriggerEnter;
		}

		// The side (0: the contact's BodyA, 1: its BodyB) whose collider is `collider` gathered into another owner's body.
		static std::optional<size_t> FindGatheredSide(const PhysicsSubShapeContact& contact, UUID collider)
		{
			for (size_t side = 0; side < 2; ++side)
			{
				if (contact.Colliders[side] == collider && contact.Owners[side] != collider)
					return side;
			}
			return std::nullopt;
		}

		// The collider pair of `collider` with the partner's body owner `partner` (PhysicsPairKey).
		static PhysicsPairKey MakeColliderPairKey(UUID collider, UUID partner, PhysicsPairKind kind)
		{
			const bool colliderIsLow = collider < partner;
			return PhysicsPairKey{ .Low = colliderIsLow ? collider : partner, .High = colliderIsLow ? partner : collider, .Kind = kind, .Collider = collider };
		}

		// The side of `contact` on which `key`'s Low party is: a body pair's Low owner, or a collider pair's collider or partner.
		static size_t GetLowSide(const PhysicsPairKey& key, const PhysicsSubShapeContact& contact)
		{
			if (!key.IsColliderPair())
				return contact.Owners[0] == key.Low ? 0 : 1;
			const size_t colliderSide = FindGatheredSide(contact, key.Collider).value_or(0);
			return key.Low == key.Collider ? colliderSide : 1 - colliderSide;
		}

		// `contact` as the enter contact of a pair whose Low party is on its side `lowSide`.
		static FirstContact MakeFirstContact(const PhysicsSubShapeKey& key, const PhysicsSubShapeContact& contact, size_t lowSide)
		{
			const std::array<uint32_t, 2> subShapes = { key.SubShapeA, key.SubShapeB };
			FirstContact candidate;
			candidate.LowCollider = contact.Colliders[lowSide];
			candidate.HighCollider = contact.Colliders[1 - lowSide];
			candidate.LowSubShape = subShapes[lowSide];
			candidate.HighSubShape = subShapes[1 - lowSide];
			candidate.Point = contact.Point;
			candidate.Normal = lowSide == 0 ? contact.Normal : -contact.Normal;
			candidate.RelativeSpeed = contact.RelativeSpeed;
			candidate.Bits = { std::bit_cast<uint32_t>(candidate.Point.x), std::bit_cast<uint32_t>(candidate.Point.y), std::bit_cast<uint32_t>(candidate.Point.z),
				std::bit_cast<uint32_t>(candidate.Normal.x), std::bit_cast<uint32_t>(candidate.Normal.y), std::bit_cast<uint32_t>(candidate.Normal.z),
				std::bit_cast<uint32_t>(candidate.RelativeSpeed) };
			return candidate;
		}

		// The canonical order key (PhysicsEventOrderKey) of a pair's event of `type`: a body pair's owners, or a collider pair's
		// collider body owner and partner with the collider.
		static PhysicsEventOrderKey GetPairOrderKey(const PhysicsPairKey& key, PhysicsEventType type, UUID colliderBody)
		{
			if (!key.IsColliderPair())
				return PhysicsEventOrderKey{ .Low = key.Low, .High = key.High, .Type = type, .Collider = UUID() };
			const UUID partner = key.Low == key.Collider ? key.High : key.Low;
			const bool bodyIsLow = colliderBody < partner;
			return PhysicsEventOrderKey{ .Low = bodyIsLow ? colliderBody : partner, .High = bodyIsLow ? partner : colliderBody, .Type = type, .Collider = key.Collider };
		}

		// The body origins of one owner, in the order its bodies are listed, hashed and reported (PhysicsComposition.h).
		constexpr std::array<PhysicsBodyOrigin, 3> BodyOrigins = { PhysicsBodyOrigin::RigidBody, PhysicsBodyOrigin::ImplicitStatic,
			PhysicsBodyOrigin::ImplicitSensor };
		// In enumerator order, so an owner's entries of State::BodiesByOwner (ordered by owner, then origin) walk in this
		// order from the first (AppendBodiesPart, M71).
		static_assert(std::ranges::is_sorted(BodyOrigins) && BodyOrigins.front() == PhysicsBodyOrigin{}, "BodyOrigins must be the first origins in enumerator order");

	}

	// --- State: signals and structure ---------------------------------------------------------------------------------

	template<PhysicsMarkComponent Component, PhysicsCompositionCause Cause>
	void PhysicsSystem::State::OnMark(entt::registry& registry, entt::entity entity)
	{
		// An entity being destroyed may have lost its IDComponent already; the structure change list names it. Each entity is
		// marked once until the next look, with its first change.
		const IDComponent* id = registry.try_get<IDComponent>(entity);
		if (id != nullptr && MarkedEntities.insert(id->ID).second)
			Marks.push_back(PhysicsMark{ .Entity = id->ID, .Component = Component, .Cause = Cause });
	}

	template<typename Component, PhysicsMarkComponent Mark>
	void PhysicsSystem::State::ConnectMarkSignals(entt::registry& registry)
	{
		registry.on_construct<Component>().template connect<&State::OnMark<Mark, PhysicsCompositionCause::Added>>(*this);
		registry.on_update<Component>().template connect<&State::OnMark<Mark, PhysicsCompositionCause::Written>>(*this);
		registry.on_destroy<Component>().template connect<&State::OnMark<Mark, PhysicsCompositionCause::Removed>>(*this);
	}

	void PhysicsSystem::State::OnToggled(entt::registry& /*registry*/, entt::entity /*entity*/)
	{
		TogglesPending = true;
	}

	void PhysicsSystem::State::ConnectSignals()
	{
		entt::registry& registry = Specification.RuntimeScene->GetRegistry();
		// M65: the physics components' signals mark their entities (decision 3A).
		ConnectMarkSignals<RigidBodyComponent, PhysicsMarkComponent::RigidBody>(registry);
		ConnectMarkSignals<BoxColliderComponent, PhysicsMarkComponent::BoxCollider>(registry);
		ConnectMarkSignals<SphereColliderComponent, PhysicsMarkComponent::SphereCollider>(registry);
		ConnectMarkSignals<CapsuleColliderComponent, PhysicsMarkComponent::CapsuleCollider>(registry);
		ConnectMarkSignals<MeshColliderComponent, PhysicsMarkComponent::MeshCollider>(registry);
		ConnectMarkSignals<CharacterControllerComponent, PhysicsMarkComponent::CharacterController>(registry);
		ConnectMarkSignals<MeshRendererComponent, PhysicsMarkComponent::MeshRenderer>(registry);
		ConnectMarkSignals<TerrainColliderComponent, PhysicsMarkComponent::TerrainCollider>(registry);
		ConnectMarkSignals<TerrainComponent, PhysicsMarkComponent::Terrain>(registry);
		// M36: a surface never recomposes the scene (PhysicsSystemSurfaces.cpp).
		Utils::ConnectComponentSignals<ColliderSurfaceComponent, &State::OnSurfaceChanged>(registry, *this);
		// M44: a mass override is a body setting, as a RigidBody field is.
		ConnectMarkSignals<MassPropertiesComponent, PhysicsMarkComponent::MassProperties>(registry);
		// M65: what a toggle changes is read from the structure change list; its signals only say that SynchronizeBodies has
		// one to read.
		registry.on_construct<DisabledTag>().connect<&State::OnToggled>(*this);
		registry.on_destroy<DisabledTag>().connect<&State::OnToggled>(*this);
		registry.on_construct<PendingDestroyTag>().connect<&State::OnEntityLeavingPlay>(*this);
		registry.on_construct<HierarchyDisabledTag>().connect<&State::OnEntityLeavingPlay>(*this);
		// M37: the joint components mark the joints, never the bodies (PhysicsSystemJoints.cpp).
		ConnectJointSignals(registry);
		// M44: the vehicle components mark the vehicles, never the bodies (PhysicsSystemVehicles.cpp).
		ConnectVehicleSignals(registry);
		// M49: a Foliage marks the foliage bodies, never the composed ones (PhysicsSystemFoliage.cpp).
		ConnectFoliageSignals(registry);
		// M70: a Rope marks the ropes, never the bodies (PhysicsSystemRopes.cpp).
		ConnectRopeSignals(registry);
	}

	void PhysicsSystem::State::DisconnectSignals()
	{
		entt::registry& registry = Specification.RuntimeScene->GetRegistry();
		Utils::DisconnectComponentSignals<RigidBodyComponent>(registry, *this);
		Utils::DisconnectComponentSignals<BoxColliderComponent>(registry, *this);
		Utils::DisconnectComponentSignals<SphereColliderComponent>(registry, *this);
		Utils::DisconnectComponentSignals<CapsuleColliderComponent>(registry, *this);
		Utils::DisconnectComponentSignals<MeshColliderComponent>(registry, *this);
		Utils::DisconnectComponentSignals<CharacterControllerComponent>(registry, *this);
		Utils::DisconnectComponentSignals<MeshRendererComponent>(registry, *this);
		Utils::DisconnectComponentSignals<TerrainColliderComponent>(registry, *this);
		Utils::DisconnectComponentSignals<TerrainComponent>(registry, *this);
		Utils::DisconnectComponentSignals<ColliderSurfaceComponent>(registry, *this);
		Utils::DisconnectComponentSignals<MassPropertiesComponent>(registry, *this);
		registry.on_construct<DisabledTag>().disconnect(this);
		registry.on_destroy<DisabledTag>().disconnect(this);
		registry.on_construct<PendingDestroyTag>().disconnect(this);
		registry.on_construct<HierarchyDisabledTag>().disconnect(this);
		DisconnectJointSignals(registry);
		DisconnectVehicleSignals(registry);
		DisconnectFoliageSignals(registry);
		DisconnectRopeSignals(registry);
	}

	void PhysicsSystem::State::OnEntityLeavingPlay(entt::registry& registry, entt::entity entity)
	{
		if (const IDComponent* id = registry.try_get<IDComponent>(entity))
			FlushCandidates.insert(id->ID);
	}

	bool PhysicsSystem::State::IsPresent(UUID entity) const
	{
		const ConstEntity found = std::as_const(*Specification.RuntimeScene).FindEntityByID(entity);
		return found.IsValid() && !found.HasComponent<HierarchyDisabledTag>();
	}

	// --- State: diagnostics -------------------------------------------------------------------------------------------

	void PhysicsSystem::State::RaiseDiagnostic(PhysicsDiagnostic diagnostic, bool alreadyLogged)
	{
		// Severity is part of the key: a limit's warning near it and its error at it are two diagnostics. So is the component (M70,
		// the W70.3 session review's finding 8): a rope's unknown CollisionLayer and its RigidBody's unknown Layer on one entity
		// are two.
		if (!RaisedDiagnostics.emplace(diagnostic.Code, diagnostic.Severity, diagnostic.Entity, diagnostic.Component, diagnostic.Subject).second)
			return;

		if (!alreadyLogged)
		{
			if (diagnostic.Severity == DiagnosticSeverity::Error)
				ENGINE_CORE_ERROR("{}: {}", diagnostic.Code, diagnostic.Message);
			else
				ENGINE_CORE_WARN("{}: {}", diagnostic.Code, diagnostic.Message);
		}

		const auto position = std::upper_bound(Diagnostics.begin(), Diagnostics.end(), diagnostic, [](const PhysicsDiagnostic& a, const PhysicsDiagnostic& b)
		{
			return std::tie(a.Entity, a.Code, a.Component, a.Subject, a.Severity) < std::tie(b.Entity, b.Code, b.Component, b.Subject, b.Severity);
		});
		Diagnostics.insert(position, diagnostic);
		PendingListenerDiagnostics.push_back(std::move(diagnostic));
	}

	void PhysicsSystem::State::RaiseBodyError(const PhysicsBodyPlan& plan, const Error& error, std::string_view field, std::string_view fieldComponent)
	{
		const Scene& scene = *Specification.RuntimeScene;
		std::string_view code = GetPhysicsDiagnosticCode(error);
		const std::string_view reason = Utils::StripCode(error.GetMessageText(), code);
		// A refusal without a physics code is a value the world does not place (a position beyond MaxPhysicsCoordinate) or
		// one no write path lets through (the registry's field rules hold for every edit); it is reported as the body's
		// invalid shape so the body is still refused with a diagnostic, never an assert.
		const bool carriesCode = !code.empty();
		if (!carriesCode)
			code = PhysicsInvalidShapeCode;

		UUID entity = plan.Owner;
		std::string component;
		if (plan.Origin == PhysicsBodyOrigin::Character)
			component = "CharacterController";
		else if (plan.Origin == PhysicsBodyOrigin::Foliage)
			component = "Foliage"; // M49: a Foliage's bodies (PhysicsSystemFoliage.cpp)
		else if (plan.Origin == PhysicsBodyOrigin::RigidBody && !fieldComponent.empty())
			component = std::string(fieldComponent);
		else if (plan.Origin == PhysicsBodyOrigin::RigidBody && (code != PhysicsInvalidShapeCode || !carriesCode || !field.empty()))
			component = "RigidBody";
		if (component.empty() && code == PhysicsInvalidShapeCode)
		{
			// The collider at fault: the entity the error names (DescribePhysicsBodyShape), or the collider index Jolt's shape
			// error names (PhysicsShape::Create).
			if (error.GetLocation().Entity.IsValid())
				entity = error.GetLocation().Entity;
			else if (const std::optional<uint32_t> index = Utils::ParseColliderIndex(reason); index.has_value() && *index < plan.Colliders.size())
				entity = plan.Colliders[*index].Entity;
			const auto collider = std::find_if(plan.Colliders.begin(), plan.Colliders.end(), [entity](const PhysicsColliderPlan& candidate)
			{
				return candidate.Entity == entity;
			});
			if (collider != plan.Colliders.end())
				component = std::string(Utils::GetColliderComponentName(collider->Type));
		}

		const ConstEntity owner = scene.FindEntityByID(plan.Owner);
		const std::string ownerName = owner.IsValid() ? owner.GetName() : std::string();
		PhysicsDiagnostic diagnostic;
		diagnostic.Code = std::string(code);
		diagnostic.Severity = DiagnosticSeverity::Error;
		diagnostic.Entity = entity;
		diagnostic.Component = std::move(component);
		diagnostic.Field = std::string(field);
		const bool isFoliage = plan.Origin == PhysicsBodyOrigin::Foliage;
		diagnostic.Message = std::format("the {} of '{}' ({}) {} not created: {}",
			plan.Origin == PhysicsBodyOrigin::Character ? "character" : (isFoliage ? "foliage bodies" : "body"), ownerName, plan.Owner, isFoliage ? "are" : "is",
			reason);
		diagnostic.Hint = error.GetHint().empty() ? std::string("fix the component values the message names; the rest of the scene keeps simulating")
												  : error.GetHint();
		if (code == PhysicsLimitExceededCode)
			diagnostic.Subject = "bodies";
		RaiseDiagnostic(std::move(diagnostic));
	}

	void PhysicsSystem::State::RaiseDynamicBodyError(const PhysicsBodyPlan& plan, const PhysicsShape& shape, const BodyDescription& settings, const Error& error)
	{
		// M44: a refusal that only the MassProperties' override causes names it, with a hint to change it.
		const Utils::DynamicBodyFault fault = Utils::GetDynamicBodyFault(shape, settings.Mass, settings.AllowedDofs, settings.MassOverride, error);
		if (fault.Hint.empty())
			RaiseBodyError(plan, error, fault.Field, fault.Component);
		else
			RaiseBodyError(plan, Error(error).WithHint(std::string(fault.Hint)), fault.Field, fault.Component);
	}

	void PhysicsSystem::State::DeliverPendingDiagnostics()
	{
		if (PendingListenerDiagnostics.empty())
			return;
		std::vector<PhysicsDiagnostic> pending = std::move(PendingListenerDiagnostics);
		PendingListenerDiagnostics.clear();
		if (Listener == nullptr)
			return;
		Dispatching = true;
		for (const PhysicsDiagnostic& diagnostic : pending)
			Listener->OnPhysicsDiagnostic(diagnostic);
		Dispatching = false;
	}

	// --- State: contacts and pairs ------------------------------------------------------------------------------------

	PhysicsSubShapeContact& PhysicsSystem::State::AddContact(const PhysicsSubShapeKey& key, const PhysicsPairKey& pair)
	{
		PhysicsSubShapeContact& contact = Contacts[key];
		contact.Pair = pair;
		const auto found = Pairs.find(pair);
		ENGINE_CORE_VERIFY(found != Pairs.end(), "PhysicsSystem: a contact is added to a pair that does not exist");
		if (found != Pairs.end())
			found->second.Contacts.insert(key);
		ContactsByBody[key.BodyA].insert(key);
		ContactsByBody[key.BodyB].insert(key);
		return contact;
	}

	void PhysicsSystem::State::EraseContact(const PhysicsSubShapeKey& key)
	{
		const auto found = Contacts.find(key);
		if (found == Contacts.end())
			return;
		PhysicsSubShapeContact& contact = found->second;
		if (const auto pair = Pairs.find(contact.Pair); pair != Pairs.end())
			pair->second.Contacts.erase(key);
		for (const PhysicsPairKey& colliderPair : contact.ColliderPairs)
		{
			if (const auto pair = Pairs.find(colliderPair); pair != Pairs.end())
				pair->second.Contacts.erase(key);
		}
		for (size_t side = 0; side < 2; ++side)
		{
			if (!contact.Colliders[side].IsValid() || contact.Colliders[side] == contact.Owners[side])
				continue;
			if (const auto gathered = GatheredContacts.find(contact.Colliders[side]); gathered != GatheredContacts.end())
			{
				gathered->second.erase(key);
				if (gathered->second.empty())
					GatheredContacts.erase(gathered);
			}
		}
		for (const uint32_t body : { key.BodyA, key.BodyB })
		{
			if (const auto contacts = ContactsByBody.find(body); contacts != ContactsByBody.end())
			{
				contacts->second.erase(key);
				if (contacts->second.empty())
					ContactsByBody.erase(contacts);
			}
		}
		EligibleDormantContacts.erase(key);
		Contacts.erase(found);
	}

	void PhysicsSystem::State::ErasePair(const PhysicsPairKey& key)
	{
		const auto pair = Pairs.find(key);
		if (pair == Pairs.end())
			return;
		const std::vector<PhysicsSubShapeKey> contacts(pair->second.Contacts.begin(), pair->second.Contacts.end());
		for (const PhysicsSubShapeKey& contact : contacts)
		{
			if (!key.IsColliderPair())
			{
				EraseContact(contact);
				continue;
			}
			// A collider pair's contacts stay in their body pair.
			const auto found = Contacts.find(contact);
			ENGINE_CORE_VERIFY(found != Contacts.end(), "PhysicsSystem: a collider pair counts a contact that does not exist (Pairs and Contacts out of step)");
			if (found != Contacts.end())
				UnlinkColliderPair(contact, found->second, key);
		}
		Pairs.erase(key);
		for (const UUID owner : { key.Low, key.High })
		{
			if (const auto owned = PairsByOwner.find(owner); owned != PairsByOwner.end())
			{
				owned->second.erase(key);
				if (owned->second.empty())
					PairsByOwner.erase(owned);
			}
		}
		if (key.IsColliderPair())
		{
			if (const auto owned = ColliderPairsByCollider.find(key.Collider); owned != ColliderPairsByCollider.end())
			{
				owned->second.erase(key);
				if (owned->second.empty())
					ColliderPairsByCollider.erase(owned);
			}
		}
	}

	void PhysicsSystem::State::PurgeBodyContacts(uint32_t handle, std::set<UUID>& partners)
	{
		const auto found = ContactsByBody.find(handle);
		if (found == ContactsByBody.end())
			return;
		const std::set<PhysicsSubShapeKey> contacts = found->second;
		for (const PhysicsSubShapeKey& contact : contacts)
		{
			const auto state = Contacts.find(contact);
			ENGINE_CORE_VERIFY(state != Contacts.end(), "PhysicsSystem: a body's contact does not exist (ContactsByBody and Contacts out of step)");
			if (state == Contacts.end())
				continue;
			// Its body pair first, then its collider pairs (M20), each of which follows the body pair's rule.
			std::vector<PhysicsPairKey> keys = { state->second.Pair };
			keys.insert(keys.end(), state->second.ColliderPairs.begin(), state->second.ColliderPairs.end());
			EraseContact(contact);
			for (const PhysicsPairKey& key : keys)
			{
				const auto pairEntry = Pairs.find(key);
				ENGINE_CORE_VERIFY(pairEntry != Pairs.end(), "PhysicsSystem: a contact names a pair that does not exist (Contacts and Pairs out of step)");
				if (pairEntry == Pairs.end())
					continue;
				PhysicsPair& pair = pairEntry->second;
				// The partners woken are the body pairs' owners only: a collider pair never changes the simulation.
				if (!key.IsColliderPair())
				{
					partners.insert(key.Low);
					partners.insert(key.High);
				}
				if (pair.Contacts.empty())
				{
					if (pair.Active)
						pair.Unconfirmed = true; // §9.4: PostStep ends it unless a contact re-establishes it
					else
						ErasePair(key);
				}
			}
		}
	}

	void PhysicsSystem::State::SetContactSides(const PhysicsSubShapeKey& key, PhysicsSubShapeContact& contact, const std::array<UUID, 2>& owners,
		const std::array<UUID, 2>& colliders)
	{
		for (size_t side = 0; side < 2; ++side)
		{
			const UUID previous = contact.Colliders[side];
			const bool wasGathered = previous.IsValid() && previous != contact.Owners[side];
			if (!wasGathered || (previous == colliders[side] && owners[side] == contact.Owners[side]))
				continue;
			if (const auto gathered = GatheredContacts.find(previous); gathered != GatheredContacts.end())
			{
				gathered->second.erase(key);
				if (gathered->second.empty())
					GatheredContacts.erase(gathered);
			}
			const std::vector<PhysicsPairKey> linked = contact.ColliderPairs;
			for (const PhysicsPairKey& pair : linked)
			{
				if (pair.Collider == previous)
					UnlinkColliderPair(key, contact, pair);
			}
		}
		contact.Owners = owners;
		contact.Colliders = colliders;
		for (size_t side = 0; side < 2; ++side)
		{
			if (colliders[side].IsValid() && colliders[side] != owners[side])
				GatheredContacts[colliders[side]].insert(key);
		}
	}

	void PhysicsSystem::State::LinkColliderPair(const PhysicsSubShapeKey& key, PhysicsSubShapeContact& contact, const PhysicsPairKey& pair)
	{
		const auto found = Pairs.find(pair);
		ENGINE_CORE_VERIFY(found != Pairs.end(), "PhysicsSystem: a contact is linked to a collider pair that does not exist");
		if (found == Pairs.end())
			return;
		found->second.Contacts.insert(key);
		const auto position = std::lower_bound(contact.ColliderPairs.begin(), contact.ColliderPairs.end(), pair);
		if (position == contact.ColliderPairs.end() || *position != pair)
			contact.ColliderPairs.insert(position, pair);
		PairsByOwner[pair.Low].insert(pair);
		PairsByOwner[pair.High].insert(pair);
		ColliderPairsByCollider[pair.Collider].insert(pair);
	}

	void PhysicsSystem::State::UnlinkColliderPair(const PhysicsSubShapeKey& key, PhysicsSubShapeContact& contact, const PhysicsPairKey& pair)
	{
		if (const auto found = Pairs.find(pair); found != Pairs.end())
			found->second.Contacts.erase(key);
		std::erase(contact.ColliderPairs, pair);
	}

	bool PhysicsSystem::State::IsScriptedGatheredCollider(UUID entity) const
	{
		if (!GatheredColliders.contains(entity))
			return false;
		const ConstEntity found = std::as_const(*Specification.RuntimeScene).FindEntityByID(entity);
		if (!found.IsValid() || found.HasComponent<HierarchyDisabledTag>())
			return false;
		// A Script component names a script when one of its slots has one (Docs/Decisions/0031-m20-contract.md decision 17).
		const ScriptComponent* script = found.TryGetComponent<ScriptComponent>();
		return script != nullptr && std::ranges::any_of(script->Scripts, [](const ScriptSlot& slot)
		{
			return slot.Script.IsValid();
		});
	}

	void PhysicsSystem::State::CollectPartners(UUID owner, std::set<UUID>& partners) const
	{
		const auto owned = PairsByOwner.find(owner);
		if (owned == PairsByOwner.end())
			return;
		for (const PhysicsPairKey& key : owned->second)
		{
			// Body pairs only: a collider pair never changes the simulation.
			if (!key.IsColliderPair())
				partners.insert(key.Low == owner ? key.High : key.Low);
		}
	}

	void PhysicsSystem::State::WakeOwners(const std::set<UUID>& owners)
	{
		for (const UUID owner : owners)
		{
			for (const PhysicsBodyOrigin origin : Utils::BodyOrigins)
			{
				const PhysicsBodyEntry* entry = FindOwnedBody(owner, origin);
				if (entry != nullptr && entry->Plan.MotionType != PhysicsMotionType::Static)
					World->WakeUp(entry->Handle);
			}
			if (const auto character = Characters.find(owner); character != Characters.end())
				World->WakeUp(character->second.Controller->GetInnerBody());
		}
	}

	// --- State: bodies ------------------------------------------------------------------------------------------------

	const PhysicsBodyEntry* PhysicsSystem::State::FindOwnedBody(UUID owner, PhysicsBodyOrigin origin) const
	{
		const auto found = BodiesByOwner.find({ owner, origin });
		return found != BodiesByOwner.end() ? FindBody(found->second) : nullptr;
	}

	PhysicsBodyEntry* PhysicsSystem::State::FindOwnedBody(UUID owner, PhysicsBodyOrigin origin)
	{
		const auto found = BodiesByOwner.find({ owner, origin });
		return found != BodiesByOwner.end() ? FindBody(found->second) : nullptr;
	}

	const PhysicsBodyEntry* PhysicsSystem::State::FindBody(uint32_t handle) const
	{
		const auto found = Bodies.find(handle);
		ENGINE_CORE_VERIFY(found != Bodies.end(), "PhysicsSystem: an index names body 0x{:08x}, which the body table does not hold", handle);
		return found != Bodies.end() ? &found->second : nullptr;
	}

	PhysicsBodyEntry* PhysicsSystem::State::FindBody(uint32_t handle)
	{
		const auto found = Bodies.find(handle);
		ENGINE_CORE_VERIFY(found != Bodies.end(), "PhysicsSystem: an index names body 0x{:08x}, which the body table does not hold", handle);
		return found != Bodies.end() ? &found->second : nullptr;
	}

	Result<PhysicsBodyEntry*> PhysicsSystem::State::FindRigidBody(UUID entity)
	{
		PhysicsBodyEntry* entry = FindOwnedBody(entity, PhysicsBodyOrigin::RigidBody);
		if (entry == nullptr || !IsPresent(entity))
			return Utils::MakeNoBodyError(entity);
		return entry;
	}

	Result<const PhysicsBodyEntry*> PhysicsSystem::State::FindRigidBody(UUID entity) const
	{
		const PhysicsBodyEntry* entry = FindOwnedBody(entity, PhysicsBodyOrigin::RigidBody);
		if (entry == nullptr || !IsPresent(entity))
			return Utils::MakeNoBodyError(entity);
		return entry;
	}

	namespace Utils {

		// Whether `local` holds the values of the parts a shape input baked in (FindShapeChanges and, M43,
		// FindWrittenShapeChanges compare alike; the 2D twin is Physics2DSystem.cpp's Same2DShapeInputParts).
		static bool SameShapeInputParts(const PhysicsShapeInput& input, const TransformComponent& local)
		{
			switch (input.Parts)
			{
				case PhysicsShapeInputParts::Scale:
					return SameBits(local.Scale, input.Local.Scale);
				case PhysicsShapeInputParts::ScaleRotation:
					return SameBits(local.Scale, input.Local.Scale) && SameBits(local.Rotation, input.Local.Rotation);
				case PhysicsShapeInputParts::Whole:
					break;
			}
			return SameBits(local.Translation, input.Local.Translation) && SameBits(local.Rotation, input.Local.Rotation)
				&& SameBits(local.Scale, input.Local.Scale);
		}

		// Whether a shape input's entity is gone, or holds other values of the parts its shape baked in.
		static bool IsShapeInputChanged(const entt::registry& registry, const PhysicsShapeInput& input)
		{
			const TransformComponent* local = registry.valid(input.Entity) ? registry.try_get<TransformComponent>(input.Entity) : nullptr;
			return local == nullptr || !SameShapeInputParts(input, *local);
		}

	}

	bool PhysicsSystem::State::IsShapeChanged(const PhysicsBodyEntry& entry) const
	{
		const entt::registry& registry = Specification.RuntimeScene->GetRegistry();
		bool changed = false;
		if (IsPresent(entry.Owner))
		{
			// The entities a shape bakes in may be others now (a reparent above the owner or between it and a collider); with
			// the same entities, this compares what the inputs compare.
			const std::vector<PhysicsShapeInput> current = CaptureShapeInputs(entry.Plan);
			changed = !std::equal(current.begin(), current.end(), entry.ShapeInputs.begin(), entry.ShapeInputs.end(),
				[](const PhysicsShapeInput& now, const PhysicsShapeInput& then)
			{
				return now.Entity == then.Entity && now.Parts == then.Parts && Utils::SameShapeInputParts(then, now.Local);
			});
		}
		else
		{
			changed = std::any_of(entry.ShapeInputs.begin(), entry.ShapeInputs.end(), [&registry](const PhysicsShapeInput& input)
			{
				return Utils::IsShapeInputChanged(registry, input);
			});
		}
		return changed || HasAssetInputChanged(entry);
	}

	std::set<UUID> PhysicsSystem::State::FindShapeChanges(const std::unordered_set<UUID>* owners) const
	{
		std::set<UUID> changed;
		if (owners == nullptr)
		{
			for (const auto& [handle, entry] : Bodies)
			{
				if (IsShapeChanged(entry))
					changed.insert(entry.Owner);
			}
			return changed;
		}
		for (const UUID owner : *owners)
		{
			for (const PhysicsBodyOrigin origin : Utils::BodyOrigins)
			{
				const PhysicsBodyEntry* entry = FindOwnedBody(owner, origin);
				if (entry != nullptr && IsShapeChanged(*entry))
					changed.insert(owner);
			}
		}
		return changed;
	}

	bool PhysicsSystem::State::HasAssetInputChanged(const PhysicsBodyEntry& entry) const
	{
		return Specification.Assets != nullptr
			&& std::any_of(entry.AssetInputs.begin(), entry.AssetInputs.end(), [this](const PhysicsAssetInput& input)
		{
			return Specification.Assets->GetVersion(input.Asset) != input.Version;
		});
	}

	void PhysicsSystem::State::TakeWorldChanges()
	{
		Scene& scene = *Specification.RuntimeScene;
		if (!scene.TakeWorldChanges(WorldChanges, ChangedTransforms))
			ChangedTransformsAll = true;
		// What a paused world's start flushes take waits for the next PreStep; past the scene's own list bound it is
		// "everything", as an overflowed list is.
		if (ChangedTransforms.size() > std::max<size_t>(4096, 4 * scene.GetEntityCount()))
			ChangedTransformsAll = true;
		if (ChangedTransformsAll)
			ChangedTransforms.clear();
	}

	std::set<UUID> PhysicsSystem::State::FindWrittenShapeChanges(bool& written)
	{
		written = false;
		if (ChangedTransformsAll)
		{
			Specification.RuntimeScene->AddEntitiesVisited(Bodies.size());
			const entt::registry& registry = Specification.RuntimeScene->GetRegistry();
			std::set<UUID> owners;
			for (const auto& [handle, entry] : Bodies)
			{
				const bool changed = std::ranges::any_of(entry.ShapeInputs, [&registry](const PhysicsShapeInput& input)
				{
					return Utils::IsShapeInputChanged(registry, input);
				});
				written = written || changed;
				if (changed || HasAssetInputChanged(entry))
					owners.insert(entry.Owner);
			}
			return owners;
		}
		RefreshOwnerLists();
		const entt::registry& registry = Specification.RuntimeScene->GetRegistry();
		// The bodies that bake a written entity in (the tick's visits), and those with asset inputs while the asset manager's
		// version revision has moved since every one of them was last found current (the lead's W43.1 review): a version
		// changes only with that revision, and a body made or reshaped since captured the versions of its time, so an
		// unchanged mesh or terrain collider costs nothing. The asset check is not counted: it follows asset events (a load,
		// a hot reload, a built-in's first use, a dry run's restore), which are not simulation input and differ between a
		// rendering and a headless session (the renderer streams its textures and meshes), so the counters stay deterministic.
		// Each is checked as FindShapeChanges checks it.
		std::vector<uint32_t> candidates;
		for (const entt::entity entity : ChangedTransforms)
		{
			if (const auto found = ShapeInputBodies.find(entity); found != ShapeInputBodies.end())
				candidates.insert(candidates.end(), found->second.begin(), found->second.end());
		}
		std::ranges::sort(candidates);
		const auto [first, last] = std::ranges::unique(candidates);
		candidates.erase(first, last);
		Specification.RuntimeScene->AddEntitiesVisited(candidates.size());
		const uint64_t assetRevision = Specification.Assets != nullptr ? Specification.Assets->GetVersionRevision() : 0;
		const bool checkAssets = AssetInputsCurrentAt != assetRevision;
		if (checkAssets)
		{
			candidates.insert(candidates.end(), AssetInputBodies.begin(), AssetInputBodies.end());
			std::ranges::sort(candidates);
			const auto [assetFirst, assetLast] = std::ranges::unique(candidates);
			candidates.erase(assetFirst, assetLast);
		}
		std::set<UUID> owners;
		bool assetsCurrent = true;
		for (const uint32_t handle : candidates)
		{
			const auto body = Bodies.find(handle);
			if (body == Bodies.end())
				continue;
			const PhysicsBodyEntry& entry = body->second;
			const bool changed = std::any_of(entry.ShapeInputs.begin(), entry.ShapeInputs.end(), [&registry](const PhysicsShapeInput& input)
			{
				return Utils::IsShapeInputChanged(registry, input);
			});
			const bool assetChanged = HasAssetInputChanged(entry);
			assetsCurrent = assetsCurrent && !assetChanged;
			written = written || changed;
			if (changed || assetChanged)
				owners.insert(entry.Owner);
		}
		// A body whose asset inputs are stale stays a candidate on every PreStep until it is reshaped (one whose owner is
		// disabled waits for the rebuild its enable makes), as every body was before.
		if (checkAssets && assetsCurrent)
			AssetInputsCurrentAt = assetRevision;
		return owners;
	}

	void PhysicsSystem::State::RefreshOwnerLists()
	{
		const Scene& scene = *Specification.RuntimeScene;
		if (!OwnerListsStale && OwnerListsStructure == scene.GetStructureRevision())
			return;
		if (OwnerListsStale)
		{
			BodyOwners.clear();
			ShapeInputBodies.clear();
			AssetInputBodies.clear();
			for (const auto& [handle, entry] : Bodies)
			{
				BodyOwners.insert(entry.Owner);
				for (const PhysicsShapeInput& input : entry.ShapeInputs)
					ShapeInputBodies[input.Entity].push_back(handle);
				if (!entry.AssetInputs.empty())
					AssetInputBodies.push_back(handle);
			}
		}
		std::vector<UUID> kinematic;
		std::vector<UUID> writeBack;
		std::vector<UUID> characters;
		for (const auto& [handle, entry] : Bodies)
		{
			static_cast<void>(handle);
			if (entry.Plan.MotionType == PhysicsMotionType::Kinematic)
				kinematic.push_back(entry.Owner);
			else if (entry.Plan.MotionType == PhysicsMotionType::Dynamic && entry.Origin == PhysicsBodyOrigin::RigidBody)
				writeBack.push_back(entry.Owner);
		}
		for (const auto& [owner, entry] : Characters)
		{
			static_cast<void>(entry);
			characters.push_back(owner);
			writeBack.push_back(owner);
		}
		CollectOwnerHandles(kinematic, KinematicOwners);
		CollectOwnerHandles(writeBack, WriteBackOwners);
		CollectOwnerHandles(characters, CharacterOwners);
		OwnerListsStale = false;
		OwnerListsStructure = scene.GetStructureRevision();
	}

	void PhysicsSystem::State::CollectOwnerHandles(const std::vector<UUID>& ids, std::vector<entt::entity>& owners) const
	{
		const Scene& scene = *Specification.RuntimeScene;
		owners.clear();
		for (const UUID id : ids)
		{
			if (const ConstEntity entity = scene.FindEntityByID(id); entity.IsValid())
				owners.push_back(entity.GetHandle());
		}
		std::ranges::sort(owners);
		const auto [first, last] = std::ranges::unique(owners);
		owners.erase(first, last);
		scene.SortCanonical(owners);
	}

	std::optional<PendingBody> PhysicsSystem::State::PrepareBody(const PhysicsBodyPlan& plan, std::optional<std::pair<glm::vec3, glm::vec3>> velocities)
	{
		const Scene& scene = *Specification.RuntimeScene;
		const ConstEntity owner = scene.FindEntityByID(plan.Owner);
		Result<BodyShapeDescription> description = DescribePhysicsBodyShape(scene, plan, Specification.Assets, &MeshShapes);
		if (!description)
		{
			RaiseBodyError(plan, description.error());
			return std::nullopt;
		}
		Result<Ref<const PhysicsShape>> shape = PhysicsShape::Create(*description);
		if (!shape)
		{
			RaiseBodyError(plan, shape.error());
			return std::nullopt;
		}

		const glm::mat4 world = Utils::GetWorldMatrix(owner);
		BodyDescription body = Utils::MakeBodySettings(plan, owner);
		const BodyDescription settings = body;
		if (plan.MotionType == PhysicsMotionType::Dynamic)
		{
			// The world checks the same; checked here, the refusal names the RigidBody's field.
			if (const Status checked = (*shape)->CheckDynamicBody(body.Mass, body.AllowedDofs, body.MassOverride); !checked)
			{
				RaiseDynamicBodyError(plan, **shape, body, checked.error());
				return std::nullopt;
			}
		}
		body.Shape = *shape;
		body.Pose = Utils::GetWorldPose(owner, world);
		if (velocities.has_value())
		{
			body.LinearVelocity = velocities->first;
			body.AngularVelocity = velocities->second;
		}
		else if (plan.Origin == PhysicsBodyOrigin::RigidBody && plan.MotionType == PhysicsMotionType::Dynamic)
		{
			// Only Dynamic bodies start moving: a Kinematic body follows its Transform (PhysicsSystem.h).
			const RigidBodyComponent& component = owner.GetComponent<RigidBodyComponent>();
			body.LinearVelocity = component.InitialLinearVelocity;
			body.AngularVelocity = component.InitialAngularVelocity;
		}
		return PendingBody{ .Plan = &plan,
			.Shape = std::move(*shape),
			.ShapeDescription = std::move(*description),
			.Settings = settings,
			.Body = std::move(body),
			.World = world };
	}

	void PhysicsSystem::State::AddCreatedBody(PendingBody pending, BodyHandle handle)
	{
		const PhysicsBodyPlan& plan = *pending.Plan;
		const ConstEntity owner = std::as_const(*Specification.RuntimeScene).FindEntityByID(plan.Owner);
		PhysicsBodyEntry entry;
		entry.Handle = handle;
		entry.Owner = plan.Owner;
		entry.Origin = plan.Origin;
		entry.Shape = std::move(pending.Shape);
		const TransformComponent& local = owner.GetComponent<TransformComponent>();
		entry.WrittenTranslation = local.Translation;
		entry.WrittenRotation = local.Rotation;
		entry.PlacedMatrix = pending.World;
		entry.Settings = pending.Settings;
		entry.ShapeDescription = std::move(pending.ShapeDescription);
		const uint32_t value = handle.GetValue();
		BodiesByOwner[{ plan.Owner, plan.Origin }] = value;
		PhysicsBodyEntry& created = Bodies.emplace(value, std::move(entry)).first->second;
		AssignPlan(created, plan);
		// M36: the new body's collider surfaces (PhysicsSystemSurfaces.cpp).
		SendSurfaces(created);
		// M37: a new body may complete a joint; M44: or a vehicle; M70: or hold a rope's end.
		JointsChanged = true;
		VehiclesChanged = true;
		VehicleBodiesChanged = true;
		RopesChanged = true;
	}

	bool PhysicsSystem::State::CreateBody(const PhysicsBodyPlan& plan, std::optional<std::pair<glm::vec3, glm::vec3>> velocities)
	{
		std::optional<PendingBody> pending = PrepareBody(plan, velocities);
		if (!pending.has_value())
			return false;
		const Result<BodyHandle> handle = World->CreateBody(pending->Body);
		if (!handle)
		{
			RaiseBodyError(plan, handle.error());
			return false;
		}
		AddCreatedBody(std::move(*pending), *handle);
		return true;
	}

	void PhysicsSystem::State::CreateBodyBatch(std::span<const PhysicsBodyPlan* const> plans, std::set<std::pair<UUID, PhysicsBodyOrigin>>& refused)
	{
		if (plans.size() == 1)
		{
			if (!CreateBody(*plans.front(), std::nullopt))
				refused.emplace(plans.front()->Owner, plans.front()->Origin);
			return;
		}
		ENGINE_PROFILE_SCOPE("PhysicsSystem::CreateBodies");
		std::vector<PendingBody> pending;
		pending.reserve(plans.size());
		for (const PhysicsBodyPlan* plan : plans)
		{
			if (std::optional<PendingBody> prepared = PrepareBody(*plan, std::nullopt))
				pending.push_back(std::move(*prepared));
			else
				refused.emplace(plan->Owner, plan->Origin);
		}
		std::vector<BodyDescription> descriptions;
		descriptions.reserve(pending.size());
		for (const PendingBody& body : pending)
			descriptions.push_back(body.Body);
		// The handles a CreateBody call for each in turn gives (PhysicsWorld::CreateBodies), so the batch changes no handle.
		Result<std::vector<BodyHandle>> handles = World->CreateBodies(descriptions);
		if (handles.has_value())
		{
			for (size_t index = 0; index < pending.size(); ++index)
				AddCreatedBody(std::move(pending[index]), (*handles)[index]);
			return;
		}
		// A refused batch made nothing: each in turn, as CreateBody makes it, so each refusal is its own.
		for (PendingBody& body : pending)
		{
			const PhysicsBodyPlan& plan = *body.Plan;
			const Result<BodyHandle> handle = World->CreateBody(body.Body);
			if (!handle)
			{
				RaiseBodyError(plan, handle.error());
				refused.emplace(plan.Owner, plan.Origin);
				continue;
			}
			AddCreatedBody(std::move(body), *handle);
		}
	}

	std::vector<PhysicsShapeInput> PhysicsSystem::State::CaptureShapeInputs(const PhysicsBodyPlan& plan) const
	{
		// What a shape bakes in: the owner's world scale (the scales from the root down to the owner, and the rotations below a
		// non-uniformly scaled ancestor), then every local transform below the owner down to each collider, each entity once.
		const Scene& scene = *Specification.RuntimeScene;
		std::vector<PhysicsShapeInput> inputs;
		const ConstEntity owner = scene.FindEntityByID(plan.Owner);
		std::vector<ConstEntity> chain;
		for (ConstEntity current = owner; current.IsValid(); current = current.GetParent())
			chain.push_back(current);
		std::set<entt::entity> captured;
		bool nonUniformAbove = false;
		for (auto link = chain.rbegin(); link != chain.rend(); ++link)
		{
			const TransformComponent& local = link->GetComponent<TransformComponent>();
			const PhysicsShapeInputParts parts = nonUniformAbove ? PhysicsShapeInputParts::ScaleRotation : PhysicsShapeInputParts::Scale;
			inputs.push_back(PhysicsShapeInput{ .Entity = link->GetHandle(), .Parts = parts, .Local = local });
			captured.insert(link->GetHandle());
			const glm::vec3 magnitude = glm::abs(local.Scale);
			nonUniformAbove = nonUniformAbove || magnitude.x != magnitude.y || magnitude.y != magnitude.z;
		}
		for (const PhysicsColliderPlan& collider : plan.Colliders)
		{
			for (ConstEntity current = scene.FindEntityByID(collider.Entity); current.IsValid() && current != owner; current = current.GetParent())
			{
				if (captured.insert(current.GetHandle()).second)
				{
					inputs.push_back(
						PhysicsShapeInput{ .Entity = current.GetHandle(), .Parts = PhysicsShapeInputParts::Whole, .Local = current.GetComponent<TransformComponent>() });
				}
			}
		}
		return inputs;
	}

	std::vector<PhysicsAssetInput> PhysicsSystem::State::CaptureAssetInputs(const PhysicsBodyPlan& plan) const
	{
		std::vector<PhysicsAssetInput> inputs;
		if (Specification.Assets == nullptr)
			return inputs;
		const Scene& scene = *Specification.RuntimeScene;
		for (const PhysicsColliderPlan& collider : plan.Colliders)
		{
			const ConstEntity entity = scene.FindEntityByID(collider.Entity);
			if (!entity.IsValid())
				continue;
			AssetHandle asset;
			if (collider.Type == PhysicsColliderType::Mesh)
			{
				asset = entity.GetComponent<MeshColliderComponent>().Mesh.GetHandle();
				if (const MeshRendererComponent* renderer = entity.TryGetComponent<MeshRendererComponent>(); !asset.IsValid() && renderer != nullptr)
					asset = renderer->Mesh.GetHandle();
			}
			else if (collider.Type == PhysicsColliderType::Terrain)
			{
				// M26 (decision 21): an edit or a reimport of the heightfield rebuilds the terrain's shape. M54 (decision 3H): so
				// does one of a splat map, when a layer names a surface (its cells' layers come from the maps).
				const TerrainComponent& terrain = entity.GetComponent<TerrainComponent>();
				asset = terrain.Heightfield.GetHandle();
				if (HasNamedTerrainLayer(terrain))
				{
					for (const AssetHandle splat : { terrain.SplatMap.GetHandle(), terrain.SplatMap2.GetHandle() })
					{
						if (splat.IsValid())
							inputs.push_back(PhysicsAssetInput{ .Asset = splat, .Version = Specification.Assets->GetVersion(splat) });
					}
				}
			}
			else
			{
				continue;
			}
			inputs.push_back(PhysicsAssetInput{ .Asset = asset, .Version = Specification.Assets->GetVersion(asset) });
		}
		return inputs;
	}

	void PhysicsSystem::State::AssignPlan(PhysicsBodyEntry& entry, const PhysicsBodyPlan& plan)
	{
		const uint32_t handle = entry.Handle.GetValue();
		for (const UUID collider : entry.Colliders)
		{
			if (const auto gathered = GatheredColliders.find(collider); gathered != GatheredColliders.end() && gathered->second == handle)
				GatheredColliders.erase(gathered);
		}
		entry.Plan = plan;
		entry.Colliders.clear();
		for (const PhysicsColliderPlan& collider : plan.Colliders)
		{
			entry.Colliders.push_back(collider.Entity);
			if (collider.Entity != plan.Owner)
				GatheredColliders[collider.Entity] = handle;
		}

		entry.ShapeInputs = CaptureShapeInputs(plan);
		entry.AssetInputs = CaptureAssetInputs(plan);
		OwnerListsStale = true; // M43
	}

	void PhysicsSystem::State::RemoveBody(uint32_t handle, std::set<UUID>& woken)
	{
		const auto found = Bodies.find(handle);
		if (found == Bodies.end())
			return;
		const PhysicsBodyEntry& entry = found->second;
		PurgeBodyContacts(handle, woken);
		// M44: its vehicle, then (M37) its joints before the body (a Jolt constraint holds raw body pointers); M70: the world frees
		// its ropes' ends in DestroyBody, keeping their cables for the body made again.
		RemoveBodyVehicles(entry.Handle);
		RemoveBodyJoints(entry.Handle);
		RemoveBodyRopes(entry.Handle);
		World->DestroyBody(entry.Handle);
		BodiesByOwner.erase({ entry.Owner, entry.Origin });
		for (const UUID collider : entry.Colliders)
		{
			if (const auto gathered = GatheredColliders.find(collider); gathered != GatheredColliders.end() && gathered->second == handle)
				GatheredColliders.erase(gathered);
		}
		Bodies.erase(found);
		OwnerListsStale = true; // M43
	}

	bool PhysicsSystem::State::ReplaceShape(PhysicsBodyEntry& entry, const PhysicsBodyPlan& plan, std::set<UUID>& woken)
	{
		const Scene& scene = *Specification.RuntimeScene;
		const uint32_t handle = entry.Handle.GetValue();
		Result<BodyShapeDescription> description = DescribePhysicsBodyShape(scene, plan, Specification.Assets, &MeshShapes);
		if (!description)
		{
			// A body refused after an edit: removed, its pairs end at PostStep (§9.4).
			RaiseBodyError(plan, description.error());
			RemoveBody(handle, woken);
			return false;
		}
		// An input written back to the same value (a transform restored, a hierarchy change elsewhere) changes nothing.
		if (!Utils::SameShapeDescription(*description, entry.ShapeDescription))
		{
			Result<Ref<const PhysicsShape>> shape = PhysicsShape::Create(*description);
			if (!shape)
			{
				RaiseBodyError(plan, shape.error());
				RemoveBody(handle, woken);
				return false;
			}
			if (plan.MotionType == PhysicsMotionType::Dynamic)
			{
				if (const Status checked = (*shape)->CheckDynamicBody(entry.Settings.Mass, entry.Settings.AllowedDofs, entry.Settings.MassOverride); !checked)
				{
					RaiseDynamicBodyError(plan, **shape, entry.Settings, checked.error());
					RemoveBody(handle, woken);
					return false;
				}
			}
			if (const Status replaced = World->SetShape(entry.Handle, *shape); !replaced)
			{
				RaiseBodyError(plan, replaced.error());
				RemoveBody(handle, woken);
				return false;
			}
			entry.Shape = std::move(*shape);
			entry.ShapeDescription = std::move(*description);
		}
		AssignPlan(entry, plan);
		// The collider behind a sub-shape ID of the body may be another one now (M20, PhysicsSystemState.h).
		ReattributedBodies.insert(handle);
		// M36: the colliders behind the indices, and their rotations relative to the body, may have changed.
		SendSurfaces(entry);
		return true;
	}

	bool PhysicsSystem::State::CreateCharacter(const PhysicsBodyPlan& plan, std::optional<glm::vec3> velocity)
	{
		const Scene& scene = *Specification.RuntimeScene;
		const ConstEntity owner = scene.FindEntityByID(plan.Owner);
		const CharacterControllerComponent& component = owner.GetComponent<CharacterControllerComponent>();
		CharacterControllerDescription description;
		description.Height = component.Height;
		description.Radius = component.Radius;
		description.MaxSlopeAngle = component.MaxSlopeAngle;
		description.StepHeight = component.StepHeight;
		description.Mass = component.Mass;
		description.InheritGroundVelocity = component.InheritGroundVelocity;
		description.RideGround = component.RideGround;
		description.Layer = plan.Layer;
		description.Pose = Utils::GetWorldPose(owner, Utils::GetWorldMatrix(owner));
		description.UserData = plan.Owner.GetValue();
		description.CollisionGroup = plan.CollisionGroup.GetValue();
		Result<Scope<CharacterController>> controller = CharacterController::Create(*World, description);
		if (!controller)
		{
			RaiseBodyError(plan, controller.error());
			return false;
		}
		if (velocity.has_value())
			(*controller)->SetVelocity(*velocity);

		PhysicsCharacterEntry entry;
		entry.Owner = plan.Owner;
		entry.Controller = std::move(*controller);
		const TransformComponent& local = owner.GetComponent<TransformComponent>();
		entry.WrittenTranslation = local.Translation;
		entry.WrittenRotation = local.Rotation;
		entry.Description = description;
		entry.GravityFactor = component.GravityFactor;
		InnerBodies[entry.Controller->GetInnerBody().GetValue()] = plan.Owner;
		Characters.emplace(plan.Owner, std::move(entry));
		OwnerListsStale = true; // M43
		return true;
	}

	void PhysicsSystem::State::RemoveCharacter(UUID owner, std::set<UUID>& woken)
	{
		const auto found = Characters.find(owner);
		if (found == Characters.end())
			return;
		const uint32_t inner = found->second.Controller->GetInnerBody().GetValue();
		PurgeBodyContacts(inner, woken);
		InnerBodies.erase(inner);
		Characters.erase(found);
		OwnerListsStale = true; // M43
	}

	std::vector<std::byte> PhysicsSystem::State::CaptureCompositionInputs(ConstEntity entity) const
	{
		// Decision 3A's inputs, each component's as a tagged section: what the composition, the body settings, a character's
		// description and a terrain's shape read. A character's GravityFactor, InheritGroundVelocity and RideGround apply in
		// place (ApplyCharacterSettings); a MeshRenderer counts only where a MeshCollider without a mesh takes its mesh, and a
		// Terrain only beside a TerrainCollider.
		std::vector<std::byte> bytes;
		Utils::AppendInputSection(bytes, PhysicsMarkComponent::RigidBody, entity.TryGetComponent<RigidBodyComponent>(), [&bytes](const RigidBodyComponent& body)
		{
			Utils::AppendInputBytes(bytes, body.Type);
			Utils::AppendInputBytes(bytes, body.Mass);
			Utils::AppendInputBytes(bytes, body.Friction);
			Utils::AppendInputBytes(bytes, body.Restitution);
			Utils::AppendInputBytes(bytes, body.LinearDamping);
			Utils::AppendInputBytes(bytes, body.AngularDamping);
			Utils::AppendInputBytes(bytes, body.GravityFactor);
			Utils::AppendInputBytes(bytes, body.MotionQuality);
			Utils::AppendInputBytes(bytes, body.AllowSleeping);
			Utils::AppendInputBytes(bytes, body.LockTranslation);
			Utils::AppendInputBytes(bytes, body.LockRotation);
			Utils::AppendInputBytes(bytes, body.Layer);
			Utils::AppendInputBytes(bytes, body.MaxLinearVelocity);
			Utils::AppendInputBytes(bytes, body.MaxAngularVelocity);
			Utils::AppendInputBytes(bytes, body.EnhancedInternalEdgeRemoval);
			Utils::AppendInputBytes(bytes, body.InitialLinearVelocity);
			Utils::AppendInputBytes(bytes, body.InitialAngularVelocity);
		});
		Utils::AppendInputSection(bytes, PhysicsMarkComponent::BoxCollider, entity.TryGetComponent<BoxColliderComponent>(), [&bytes](const BoxColliderComponent& box)
		{
			Utils::AppendInputBytes(bytes, box.HalfExtents);
			Utils::AppendInputBytes(bytes, box.Offset);
			Utils::AppendInputBytes(bytes, box.Rotation);
			Utils::AppendInputBytes(bytes, box.IsTrigger);
		});
		Utils::AppendInputSection(bytes, PhysicsMarkComponent::SphereCollider, entity.TryGetComponent<SphereColliderComponent>(),
			[&bytes](const SphereColliderComponent& sphere)
		{
			Utils::AppendInputBytes(bytes, sphere.Radius);
			Utils::AppendInputBytes(bytes, sphere.Offset);
			Utils::AppendInputBytes(bytes, sphere.IsTrigger);
		});
		Utils::AppendInputSection(bytes, PhysicsMarkComponent::CapsuleCollider, entity.TryGetComponent<CapsuleColliderComponent>(),
			[&bytes](const CapsuleColliderComponent& capsule)
		{
			Utils::AppendInputBytes(bytes, capsule.Radius);
			Utils::AppendInputBytes(bytes, capsule.HalfHeight);
			Utils::AppendInputBytes(bytes, capsule.Offset);
			Utils::AppendInputBytes(bytes, capsule.Rotation);
			Utils::AppendInputBytes(bytes, capsule.IsTrigger);
		});
		const MeshColliderComponent* meshCollider = entity.TryGetComponent<MeshColliderComponent>();
		Utils::AppendInputSection(bytes, PhysicsMarkComponent::MeshCollider, meshCollider, [&bytes](const MeshColliderComponent& mesh)
		{
			Utils::AppendInputBytes(bytes, mesh.Mesh.GetHandle().GetValue());
			Utils::AppendInputBytes(bytes, mesh.Convex);
			Utils::AppendInputBytes(bytes, mesh.IsTrigger);
		});
		if (meshCollider != nullptr && !meshCollider->Mesh.IsValid())
		{
			Utils::AppendInputSection(bytes, PhysicsMarkComponent::MeshRenderer, entity.TryGetComponent<MeshRendererComponent>(),
				[&bytes](const MeshRendererComponent& renderer)
			{
				Utils::AppendInputBytes(bytes, renderer.Mesh.GetHandle().GetValue());
			});
		}
		Utils::AppendInputSection(bytes, PhysicsMarkComponent::CharacterController, entity.TryGetComponent<CharacterControllerComponent>(),
			[&bytes](const CharacterControllerComponent& character)
		{
			Utils::AppendInputBytes(bytes, character.Height);
			Utils::AppendInputBytes(bytes, character.Radius);
			Utils::AppendInputBytes(bytes, character.MaxSlopeAngle);
			Utils::AppendInputBytes(bytes, character.StepHeight);
			Utils::AppendInputBytes(bytes, character.Mass);
			Utils::AppendInputBytes(bytes, character.Layer);
		});
		const TerrainColliderComponent* terrainCollider = entity.TryGetComponent<TerrainColliderComponent>();
		Utils::AppendInputSection(bytes, PhysicsMarkComponent::TerrainCollider, terrainCollider, [&bytes](const TerrainColliderComponent& collider)
		{
			Utils::AppendInputBytes(bytes, collider.Layer);
			Utils::AppendInputBytes(bytes, collider.Friction);
			Utils::AppendInputBytes(bytes, collider.Restitution);
		});
		if (terrainCollider != nullptr)
		{
			Utils::AppendInputSection(bytes, PhysicsMarkComponent::Terrain, entity.TryGetComponent<TerrainComponent>(), [&bytes](const TerrainComponent& terrain)
			{
				Utils::AppendInputBytes(bytes, terrain.Heightfield.GetHandle().GetValue());
				Utils::AppendInputBytes(bytes, terrain.Size);
				Utils::AppendInputBytes(bytes, terrain.HeightScale);
				Utils::AppendInputBytes(bytes, terrain.SplatMap.GetHandle().GetValue());
				Utils::AppendInputBytes(bytes, terrain.SplatMap2.GetHandle().GetValue());
				Utils::AppendInputBytes(bytes, static_cast<uint64_t>(terrain.Layers.size()));
				for (const TerrainLayer& layer : terrain.Layers)
					Utils::AppendInputBytes(bytes, layer.Surface);
			});
		}
		Utils::AppendInputSection(bytes, PhysicsMarkComponent::MassProperties, entity.TryGetComponent<MassPropertiesComponent>(),
			[&bytes](const MassPropertiesComponent& mass)
		{
			Utils::AppendInputBytes(bytes, mass.CenterOfMassOffset);
			Utils::AppendInputBytes(bytes, mass.InertiaScale);
		});
		return bytes;
	}

	void PhysicsSystem::State::ApplyCharacterSettings(ConstEntity owner)
	{
		const auto character = Characters.find(owner.GetUUID());
		const CharacterControllerComponent* component = owner.TryGetComponent<CharacterControllerComponent>();
		if (character == Characters.end() || component == nullptr)
			return;
		character->second.GravityFactor = component->GravityFactor;
		character->second.Description.InheritGroundVelocity = component->InheritGroundVelocity;
		character->second.Controller->SetInheritGroundVelocity(component->InheritGroundVelocity);
		// M55: RideGround switches in place too.
		character->second.Description.RideGround = component->RideGround;
		character->second.Controller->SetRideGround(component->RideGround);
	}

	bool PhysicsSystem::State::HoldsComposedEntity(ConstEntity root) const
	{
		const Scene& scene = *Specification.RuntimeScene;
		std::vector<ConstEntity> pending{ root };
		while (!pending.empty())
		{
			const ConstEntity entity = pending.back();
			pending.pop_back();
			if (entity.HasComponent<RigidBodyComponent>() || entity.HasComponent<CharacterControllerComponent>() || entity.HasComponent<BoxColliderComponent>()
				|| entity.HasComponent<SphereColliderComponent>() || entity.HasComponent<CapsuleColliderComponent>()
				|| entity.HasComponent<MeshColliderComponent>() || entity.HasComponent<TerrainColliderComponent>() || ComposedInputs.contains(entity.GetUUID()))
				return true;
			for (const UUID child : entity.GetComponent<RelationshipComponent>().Children)
				pending.push_back(scene.FindEntityByID(child));
		}
		return false;
	}

	void PhysicsSystem::State::ApplyComposition(PhysicsComposition composition, const PhysicsCompositionWork& work, bool whole, std::set<UUID>& woken)
	{
		Scene& scene = *Specification.RuntimeScene;
		// Whole: every plan and body. Units: their entities' (decision 3B), and the owners the shape-change finders name.
		const auto inWork = [&work, whole](UUID entity)
		{
			return whole || work.Entities.contains(entity);
		};
		// Each entity refused by the body limit gets its diagnostic (recorded and heard by the listener), but only the first
		// is logged: a scene far over the limit would log thousands of identical lines.
		bool loggedBodyLimit = false;
		for (const PhysicsDiagnostic& diagnostic : composition.Diagnostics)
		{
			if (!inWork(diagnostic.Entity))
				continue;
			const bool isBodyLimit = diagnostic.Code == PhysicsLimitExceededCode && diagnostic.Subject == "bodies";
			RaiseDiagnostic(diagnostic, isBodyLimit && loggedBodyLimit);
			loggedBodyLimit = loggedBodyLimit || isBodyLimit;
		}

		std::set<std::pair<UUID, PhysicsBodyOrigin>> wanted;
		for (const PhysicsBodyPlan& plan : composition.Bodies)
		{
			if (plan.IsCreatable && inWork(plan.Owner))
				wanted.emplace(plan.Owner, plan.Origin);
		}

		// Removals first, so their slots are free: bodies and characters no creatable plan wants any more, except those of
		// entities pending destruction or disabled, which keep theirs until FlushDestroyed (§5.7 step 8).
		std::vector<std::pair<UUID, PhysicsBodyOrigin>> stale;
		const auto collectStale = [this, &wanted, &stale](UUID owner, PhysicsBodyOrigin origin)
		{
			if (!wanted.contains({ owner, origin }) && IsPresent(owner))
				stale.emplace_back(owner, origin);
		};
		if (whole)
		{
			for (const auto& [key, handle] : BodiesByOwner)
				collectStale(key.first, key.second);
			for (const auto& [owner, entry] : Characters)
				collectStale(owner, PhysicsBodyOrigin::Character);
		}
		else
		{
			for (const UUID entity : work.Entities)
			{
				for (const PhysicsBodyOrigin origin : Utils::BodyOrigins)
				{
					if (BodiesByOwner.contains({ entity, origin }))
						collectStale(entity, origin);
				}
				if (Characters.contains(entity))
					collectStale(entity, PhysicsBodyOrigin::Character);
			}
		}
		std::sort(stale.begin(), stale.end());
		for (const auto& [owner, origin] : stale)
		{
			if (origin == PhysicsBodyOrigin::Character)
				RemoveCharacter(owner, woken);
			else if (const PhysicsBodyEntry* entry = FindOwnedBody(owner, origin))
				RemoveBody(entry->Handle.GetValue(), woken);
		}

		const std::set<UUID> shapeChanges = whole ? FindShapeChanges(nullptr) : work.ShapeChanges;
		const auto isDirty = [&work](UUID entity)
		{
			return work.Dirty.contains(entity);
		};
		// The plans this composition refused itself (a creation, re-creation or reshape), which the Debug check names.
		std::set<std::pair<UUID, PhysicsBodyOrigin>> refused;
		// M65 (decision 3E): a placed island's new bodies, a run of consecutive creations in canonical order, made in one batch
		// where the next other operation, or the end, finds them; nothing else between them, so every handle is one-at-a-time's.
		std::vector<const PhysicsBodyPlan*> batch;
		const auto flushBatch = [this, &batch, &refused]()
		{
			if (!batch.empty())
				CreateBodyBatch(batch, refused);
			batch.clear();
		};
		for (const PhysicsBodyPlan& plan : composition.Bodies)
		{
			if (!plan.IsCreatable || (!inWork(plan.Owner) && !shapeChanges.contains(plan.Owner)))
				continue;
			if (plan.Origin != PhysicsBodyOrigin::Character && BatchOwners.contains(plan.Owner) && FindOwnedBody(plan.Owner, plan.Origin) == nullptr)
			{
				batch.push_back(&plan);
				continue;
			}
			flushBatch();
			const ConstEntity owner = scene.FindEntityByID(plan.Owner);

			if (plan.Origin == PhysicsBodyOrigin::Character)
			{
				const auto existing = Characters.find(plan.Owner);
				if (existing == Characters.end())
				{
					if (!CreateCharacter(plan, std::nullopt))
						refused.emplace(plan.Owner, plan.Origin);
					continue;
				}
				ApplyCharacterSettings(owner);
				const CharacterControllerComponent& component = owner.GetComponent<CharacterControllerComponent>();
				CharacterControllerDescription wantedDescription = existing->second.Description;
				wantedDescription.Height = component.Height;
				wantedDescription.Radius = component.Radius;
				wantedDescription.MaxSlopeAngle = component.MaxSlopeAngle;
				wantedDescription.StepHeight = component.StepHeight;
				wantedDescription.Mass = component.Mass;
				wantedDescription.Layer = plan.Layer;
				wantedDescription.CollisionGroup = plan.CollisionGroup.GetValue();
				if (Utils::SameCharacterDescription(wantedDescription, existing->second.Description))
					continue;
				const glm::vec3 velocity = existing->second.Controller->GetVelocity();
				RemoveCharacter(plan.Owner, woken);
				if (!CreateCharacter(plan, velocity))
					refused.emplace(plan.Owner, plan.Origin);
				continue;
			}

			PhysicsBodyEntry* existing = FindOwnedBody(plan.Owner, plan.Origin);
			if (existing == nullptr)
			{
				if (!CreateBody(plan, std::nullopt))
					refused.emplace(plan.Owner, plan.Origin);
				continue;
			}

			BodyDescription settings = Utils::MakeBodySettings(plan, owner);
			bool settingsChanged = existing->Plan.MotionType != plan.MotionType || existing->Plan.IsSensor != plan.IsSensor
				|| !Utils::SameBodySettings(existing->Settings, settings);
			// M70 (Docs/Decisions/0094-m70-ropes.md decision 3H): a Dynamic body whose Mass or MassProperties alone changed keeps its
			// body, the new mass applied in place (a collider change with it still reshapes it below); a refusal takes the path
			// below (the body made again, refused with its diagnostic).
			if (settingsChanged && existing->Plan.MotionType == plan.MotionType && existing->Plan.IsSensor == plan.IsSensor
				&& plan.MotionType == PhysicsMotionType::Dynamic && !plan.IsSensor)
			{
				BodyDescription massChanged = existing->Settings;
				massChanged.Mass = settings.Mass;
				massChanged.MassOverride = settings.MassOverride;
				if (Utils::SameBodySettings(massChanged, settings) && World->SetBodyMass(existing->Handle, settings.Mass, settings.MassOverride))
				{
					existing->Settings = std::move(settings);
					settingsChanged = false;
				}
			}
			if (settingsChanged)
			{
				// §9.2: a RigidBody change creates the body again, with its current velocities.
				const uint32_t handle = existing->Handle.GetValue();
				const auto velocities = std::make_pair(World->GetLinearVelocity(existing->Handle), World->GetAngularVelocity(existing->Handle));
				RemoveBody(handle, woken);
				if (!CreateBody(plan, velocities))
					refused.emplace(plan.Owner, plan.Origin);
				continue;
			}

			const bool touched = shapeChanges.contains(plan.Owner) || isDirty(plan.Owner)
				|| std::any_of(plan.Colliders.begin(), plan.Colliders.end(), [&isDirty](const PhysicsColliderPlan& collider)
			{
				return isDirty(collider.Entity);
			}) || !Utils::SameColliders(plan.Colliders, existing->Plan.Colliders);
			if (touched && !ReplaceShape(*existing, plan, woken))
				refused.emplace(plan.Owner, plan.Origin);
		}
		flushBatch();
		BatchOwners.clear();
		MeshShapes.Prune();

		// M65: the refusals kept (decision 3B): every creatable plan without its body after a whole composition; after one by
		// units, which runs only while none was kept, those it refused.
		if (whole)
		{
			RefusedPlans.clear();
			for (const PhysicsBodyPlan& plan : composition.Bodies)
			{
				const bool made = plan.Origin == PhysicsBodyOrigin::Character ? Characters.contains(plan.Owner)
																			  : BodiesByOwner.contains({ plan.Owner, plan.Origin });
				if (plan.IsCreatable && !made)
					RefusedPlans.emplace(plan.Owner, plan.Origin);
			}
		}
		else
		{
			RefusedPlans = refused;
		}

		// The inputs the composition read, recorded for the marks to come (decision 3A).
		const auto recordInputs = [this, &scene](UUID id)
		{
			const ConstEntity entity = std::as_const(scene).FindEntityByID(id);
			std::vector<std::byte> inputs = entity.IsValid() ? CaptureCompositionInputs(entity) : std::vector<std::byte>{};
			if (inputs.empty())
				ComposedInputs.erase(id);
			else
				ComposedInputs.insert_or_assign(id, std::move(inputs));
		};
		if (whole)
		{
			ComposedInputs.clear();
			for (const UUID id : scene.GetCanonicalOrder())
				recordInputs(id);
		}
		else
		{
			for (const UUID id : work.Entities)
				recordInputs(id);
		}

		// M37: the joints after every body of the pass, over this composition (PhysicsSystemJoints.cpp); M44: then the vehicles
		// (PhysicsSystemVehicles.cpp); M49: then, after a whole composition, every Foliage's bodies, after every composed body
		// (PhysicsSystemFoliage.cpp; M65: after one by units, the callers' synchronization that follows visits them).
		SynchronizeJointsAfterRebuild(std::move(composition));
		SynchronizeVehiclesAfterRebuild();
		if (whole)
			SynchronizeFoliage(true, false, woken);
		// M70: then the ropes, over the same composition (PhysicsSystemRopes.cpp).
		SynchronizeRopesAfterRebuild();
#if defined(ENGINE_DEBUG)
		if (!whole)
			VerifyComposition(refused);
#endif
	}

	void PhysicsSystem::State::ComposeWhole(const PhysicsCompositionWork& work, std::set<UUID>& woken)
	{
		ENGINE_PROFILE_SCOPE("PhysicsSystem::Compose");
		PhysicsComposition composition = ComposePhysicsBodies(*Specification.RuntimeScene, Layers, Specification.Limits.MaxBodies);
		++CompositionStats.Compositions;
		++CompositionStats.WholeCompositions;
		CompositionStats.LastUnits = 0;
		CompositionStats.LastComposition = work.Cause;
		ApplyComposition(std::move(composition), work, true, woken);
	}

	bool PhysicsSystem::State::ComposeUnits(PhysicsCompositionWork& work, std::set<UUID>& woken)
	{
		ENGINE_PROFILE_SCOPE("PhysicsSystem::ComposeUnits");
		std::optional<PhysicsComposition> composition = ComposePhysicsBodies(*Specification.RuntimeScene, Layers, Composition, work.Roots, work.Entities,
			Specification.Limits.MaxBodies);
		if (!composition.has_value())
			return false;
		// The shape-change finders' owners (decision 3B's unit 3): the bodies baking a written transform or a changed asset
		// version anywhere, as the whole pass finds them, and the units' own bodies, their inputs captured again (a reparent).
		bool written = false;
		work.ShapeChanges = FindWrittenShapeChanges(written);
		work.ShapeChanges.merge(FindShapeChanges(&work.Entities));
		++CompositionStats.Compositions;
		CompositionStats.LastUnits = static_cast<uint32_t>(work.Roots.size());
		CompositionStats.LastComposition = work.Cause;
		ApplyComposition(std::move(*composition), work, false, woken);
		return true;
	}

	bool PhysicsSystem::State::ComposeChanges(std::set<UUID>& woken)
	{
		Scene& scene = *Specification.RuntimeScene;
		std::vector<StructureChange> changes;
		const bool listed = scene.TakeStructureChanges(StructureChanges, changes);
		const std::vector<PhysicsMark> marks = std::exchange(Marks, {});
		MarkedEntities.clear();
		TogglesPending = false;
		const std::set<UUID> flushed = std::exchange(FlushedOwners, {});
		LookedAtChanges = !listed || !changes.empty() || !marks.empty() || !flushed.empty();
		if (!LookedAtChanges)
			return false;
		// The joints and vehicles follow the structure whether or not the bodies compose (a wheel or a joint entity disabled,
		// enabled, moved or made): their plans are composed again at the synchronization that follows, as every structure
		// change's whole pass made them before.
		if (!listed || !changes.empty())
		{
			JointPlansStale = true;
			JointsChanged = true;
			VehiclePlansStale = true;
			VehiclesChanged = true;
			RopePlansStale = true; // M70
			RopesChanged = true;
		}

		PhysicsCompositionWork work;
		std::vector<UUID> seeds;
		const auto noteCause = [this, &work](PhysicsCompositionCause cause, UUID entity, std::string_view component)
		{
			if (work.Cause.Cause == PhysicsCompositionCause::None)
				work.Cause = PhysicsCompositionEvent{ .Tick = CurrentTick, .Cause = cause, .Entity = entity, .Component = std::string(component) };
		};
		// The kept plans that gather each entity's colliders into another owner's body (built when a change needs them).
		std::unordered_map<UUID, std::vector<UUID>> gatheringOwners;
		bool gatheringIndexed = false;
		const auto findGatheringOwners = [this, &gatheringOwners, &gatheringIndexed](UUID entity) -> const std::vector<UUID>*
		{
			if (!gatheringIndexed)
			{
				gatheringIndexed = true;
				for (const PhysicsBodyPlan& plan : Composition.Bodies)
				{
					for (const PhysicsColliderPlan& collider : plan.Colliders)
					{
						if (collider.Entity != plan.Owner)
							gatheringOwners[collider.Entity].push_back(plan.Owner);
					}
				}
			}
			const auto found = gatheringOwners.find(entity);
			return found != gatheringOwners.end() ? &found->second : nullptr;
		};

		// Destroyed entities first: their recorded inputs go (an id placed again, an island's derived ids, compares as new),
		// and the owners whose bodies gathered their colliders compose again.
		UUID firstDestroyed{};
		// The first destroyed entity whose gathering owner composes again: the cause after the marks (the rule below).
		UUID destroyedCause{};
		for (const StructureChange& change : changes)
		{
			if (change.Kind != StructureChangeKind::Destroyed)
				continue;
			ComposedInputs.erase(change.Entity);
			if (!firstDestroyed.IsValid())
				firstDestroyed = change.Entity;
			if (const std::vector<UUID>* owners = findGatheringOwners(change.Entity))
			{
				for (const UUID owner : *owners)
				{
					if (scene.FindEntityByID(owner).IsValid())
					{
						seeds.push_back(owner);
						if (!destroyedCause.IsValid())
							destroyedCause = change.Entity;
					}
				}
			}
		}

		// The marks, each entity once in the order they came: one whose composition inputs hold their bits is passed by
		// (decision 3A), its controller's in-place settings applied.
		for (const PhysicsMark& mark : marks)
		{
			const ConstEntity entity = std::as_const(scene).FindEntityByID(mark.Entity);
			if (!entity.IsValid())
				continue;
			const std::string_view component = Utils::MarkComponentNames[std::to_underlying(mark.Component)];
			const std::vector<std::byte> inputs = CaptureCompositionInputs(entity);
			const auto recorded = ComposedInputs.find(mark.Entity);
			if (recorded != ComposedInputs.end() ? recorded->second == inputs : inputs.empty())
			{
				++CompositionStats.WritesIgnored;
				CompositionStats.LastIgnored = PhysicsCompositionEvent{ .Tick = CurrentTick, .Cause = mark.Cause, .Entity = mark.Entity, .Component = std::string(component) };
				if (IsPresent(mark.Entity))
					ApplyCharacterSettings(entity);
				continue;
			}
			work.Dirty.insert(mark.Entity);
			seeds.push_back(mark.Entity);
			noteCause(mark.Cause, mark.Entity, component);
		}
		// A composition's cause, one rule (PhysicsCompositionEvent): its first dirty mark in signal order, else its first
		// destroyed gathered collider, else its first move, else its first toggle (a flushed owner's included), each in the
		// change list's order.
		if (destroyedCause.IsValid())
			noteCause(PhysicsCompositionCause::Destroyed, destroyedCause, {});

		// The moves (the moved subtree, and the former owners of its colliders: a reparent between two compounds) and the
		// toggles whose subtree's effective state differs from the last composition's.
		std::vector<std::pair<UUID, bool>> toggles; // the entity, and whether it held DisabledTag at the last look
		std::unordered_map<UUID, bool> heldTag;
		for (const StructureChange& change : changes)
		{
			if (change.Kind == StructureChangeKind::Enabled || change.Kind == StructureChangeKind::Disabled)
			{
				if (heldTag.emplace(change.Entity, change.Kind == StructureChangeKind::Enabled).second)
					toggles.emplace_back(change.Entity, change.Kind == StructureChangeKind::Enabled);
				continue;
			}
			if (change.Kind != StructureChangeKind::Moved)
				continue;
			const ConstEntity moved = std::as_const(scene).FindEntityByID(change.Entity);
			if (!moved.IsValid() || !HoldsComposedEntity(moved))
				continue;
			seeds.push_back(change.Entity);
			noteCause(PhysicsCompositionCause::Moved, change.Entity, {});
			std::vector<ConstEntity> pending{ moved };
			while (!pending.empty())
			{
				const ConstEntity entity = pending.back();
				pending.pop_back();
				if (const std::vector<UUID>* owners = findGatheringOwners(entity.GetUUID()))
				{
					for (const UUID owner : *owners)
					{
						if (scene.FindEntityByID(owner).IsValid())
							seeds.push_back(owner);
					}
				}
				for (const UUID child : entity.GetComponent<RelationshipComponent>().Children)
					pending.push_back(std::as_const(scene).FindEntityByID(child));
			}
		}
		for (const auto& [id, hadTag] : toggles)
		{
			const ConstEntity entity = std::as_const(scene).FindEntityByID(id);
			if (!entity.IsValid() || entity.HasComponent<DisabledTag>() == hadTag)
				continue;
			// Its effective state at the last look: its own tag then, or an ancestor's (an ancestor that toggled too, as it was).
			bool disabledBefore = hadTag;
			for (ConstEntity ancestor = entity.GetParent(); !disabledBefore && ancestor.IsValid(); ancestor = ancestor.GetParent())
			{
				const auto held = heldTag.find(ancestor.GetUUID());
				disabledBefore = held != heldTag.end() ? held->second : ancestor.HasComponent<DisabledTag>();
			}
			if (disabledBefore == entity.HasComponent<HierarchyDisabledTag>() || !HoldsComposedEntity(entity))
				continue;
			seeds.push_back(id);
			noteCause(hadTag ? PhysicsCompositionCause::Enabled : PhysicsCompositionCause::Disabled, id, "Active");
		}
		// The owners the destroy flush took a body, character or foliage from while they stayed in the scene (disabled), now
		// present again: their toggles may cancel out, so they compose here (the W65.1 review's finding 1).
		for (const UUID id : flushed)
		{
			if (!IsPresent(id))
				continue;
			seeds.push_back(id);
			noteCause(PhysicsCompositionCause::Enabled, id, "Active");
		}

		const bool refusalKept = !RefusedPlans.empty() || std::ranges::any_of(Foliage, [](const auto& foliage)
		{
			return foliage.second.RefusedCells != 0;
		});
		const bool pruned = firstDestroyed.IsValid();
		if (listed && seeds.empty())
		{
			if (!pruned)
				return false;
			// Only plans and diagnostics of entities gone from the scene: they are dropped (their bodies went at
			// FlushDestroyed), and the joints and vehicles follow, as a whole pass would; nothing is composed. A kept refusal,
			// which may fit now, composes the whole scene.
			std::unordered_set<UUID> none;
			if (!refusalKept)
			{
				if (std::optional<PhysicsComposition> remaining = ComposePhysicsBodies(scene, Layers, Composition, {}, none, Specification.Limits.MaxBodies))
				{
					SynchronizeJointsAfterRebuild(std::move(*remaining));
					SynchronizeVehiclesAfterRebuild();
					SynchronizeRopesAfterRebuild(); // M70
					return false;
				}
			}
			noteCause(PhysicsCompositionCause::Destroyed, firstDestroyed, {});
		}

		ENGINE_PROFILE_SCOPE("PhysicsSystem::Rebuild");
		if (!listed)
			work.Cause = PhysicsCompositionEvent{ .Tick = CurrentTick, .Cause = PhysicsCompositionCause::Everything };
		if (listed && !refusalKept)
		{
			// Each seed widened to its topmost ancestor that holds a RigidBody, a CharacterController or a solid collider (whose
			// plan gathers descendants or carries them state), none kept below another.
			std::set<UUID> widened;
			for (const UUID seed : seeds)
			{
				ConstEntity root = std::as_const(scene).FindEntityByID(seed);
				for (ConstEntity ancestor = root; ancestor.IsValid(); ancestor = ancestor.GetParent())
				{
					if (Utils::MakesBodies(ancestor))
						root = ancestor;
				}
				widened.insert(root.GetUUID());
			}
			for (const UUID root : widened)
			{
				bool below = false;
				for (ConstEntity ancestor = std::as_const(scene).FindEntityByID(root).GetParent(); !below && ancestor.IsValid(); ancestor = ancestor.GetParent())
					below = widened.contains(ancestor.GetUUID());
				if (!below)
					work.Roots.push_back(root);
			}
			if (ComposeUnits(work, woken))
				return true;
		}
		ComposeWhole(work, woken);
		return true;
	}

#if defined(ENGINE_DEBUG)
	void PhysicsSystem::State::VerifyComposition(const std::set<std::pair<UUID, PhysicsBodyOrigin>>& refused) const
	{
		// M65's Debug full-composition check (decision 3B), as M43's VerifyWorldMatrices: the spliced plans and diagnostics equal
		// a whole composition's, and every body and character is what its plan wants. Pure: no asset loads, no shape cache.
		const Scene& scene = *Specification.RuntimeScene;
		const PhysicsComposition whole = ComposePhysicsBodies(scene, Layers, Specification.Limits.MaxBodies);
		const auto mismatch = std::ranges::mismatch(whole.Bodies, Composition.Bodies, Utils::SamePlan);
		ENGINE_CORE_VERIFY(mismatch.in1 == whole.Bodies.end() && mismatch.in2 == Composition.Bodies.end(),
			"PhysicsSystem: the incremental composition differs from a whole one at the plan of {} in scene '{}': a component the "
			"composition reads changed past its marks (write it through Entity::Patch or the registry's patch)",
			mismatch.in1 != whole.Bodies.end() ? mismatch.in1->Owner : mismatch.in2->Owner, scene.GetName());
		// The diagnostics as a multiset, without their messages (which name entities, and a rename is no input) and without
		// PHYSICS_NONUNIFORM_SCALE (a world scale, which a transform write changes without composing: it follows each unit's
		// composition, the W65.1 record).
		const auto diagnosticKey = [](const PhysicsDiagnostic& diagnostic)
		{
			return std::tie(diagnostic.Entity, diagnostic.Code, diagnostic.Subject, diagnostic.Severity, diagnostic.Component, diagnostic.Field);
		};
		const auto compared = [&diagnosticKey](const std::vector<PhysicsDiagnostic>& diagnostics)
		{
			std::vector<PhysicsDiagnostic> kept;
			std::ranges::copy_if(diagnostics, std::back_inserter(kept), [](const PhysicsDiagnostic& diagnostic)
			{
				return diagnostic.Code != PhysicsNonuniformScaleCode;
			});
			std::ranges::sort(kept, [&diagnosticKey](const PhysicsDiagnostic& a, const PhysicsDiagnostic& b)
			{
				return diagnosticKey(a) < diagnosticKey(b);
			});
			return kept;
		};
		const std::vector<PhysicsDiagnostic> expected = compared(whole.Diagnostics);
		const std::vector<PhysicsDiagnostic> spliced = compared(Composition.Diagnostics);
		const auto differs = std::ranges::mismatch(expected, spliced, [&diagnosticKey](const PhysicsDiagnostic& a, const PhysicsDiagnostic& b)
		{
			return diagnosticKey(a) == diagnosticKey(b);
		});
		ENGINE_CORE_VERIFY(differs.in1 == expected.end() && differs.in2 == spliced.end(),
			"PhysicsSystem: the incremental composition's diagnostics differ from a whole one's at {} on {} in scene '{}'",
			differs.in1 != expected.end() ? differs.in1->Code : differs.in2->Code,
			differs.in1 != expected.end() ? differs.in1->Entity : differs.in2->Entity, scene.GetName());

		std::set<std::pair<UUID, PhysicsBodyOrigin>> wanted;
		for (const PhysicsBodyPlan& plan : whole.Bodies)
		{
			if (!plan.IsCreatable)
				continue;
			wanted.emplace(plan.Owner, plan.Origin);
			if (refused.contains({ plan.Owner, plan.Origin }))
				continue;
			if (plan.Origin == PhysicsBodyOrigin::Character)
			{
				ENGINE_CORE_VERIFY(Characters.contains(plan.Owner), "PhysicsSystem: the character of {} is missing after an incremental composition", plan.Owner);
				continue;
			}
			const PhysicsBodyEntry* entry = FindOwnedBody(plan.Owner, plan.Origin);
			ENGINE_CORE_VERIFY(entry != nullptr && Utils::SamePlan(entry->Plan, plan),
				"PhysicsSystem: the {} body of {} is not its plan's after an incremental composition", PhysicsBodyOriginToString(plan.Origin), plan.Owner);
		}
		for (const auto& [key, handle] : BodiesByOwner)
		{
			ENGINE_CORE_VERIFY(wanted.contains(key) || !IsPresent(key.first), "PhysicsSystem: the {} body of {} has no plan after an incremental composition",
				PhysicsBodyOriginToString(key.second), key.first);
		}
		for (const auto& [owner, entry] : Characters)
		{
			ENGINE_CORE_VERIFY(wanted.contains({ owner, PhysicsBodyOrigin::Character }) || !IsPresent(owner),
				"PhysicsSystem: the character of {} has no plan after an incremental composition", owner);
		}
	}
#endif

	void PhysicsSystem::State::RefreshShapes(const std::set<UUID>& owners, bool canonical, std::set<UUID>& woken)
	{
		std::vector<UUID> ordered(owners.begin(), owners.end());
		if (canonical)
		{
			// M65 (the W65.1 review's watch item): a look that saw a change made a whole pass before, which reshaped in
			// canonical plan order; SetShape activates a body, so the order is kept.
			const Scene& scene = *Specification.RuntimeScene;
			std::vector<entt::entity> live;
			for (const UUID owner : owners)
			{
				if (const ConstEntity entity = scene.FindEntityByID(owner); entity.IsValid())
					live.push_back(entity.GetHandle());
			}
			scene.SortCanonical(live);
			ordered.clear();
			for (const entt::entity handle : live)
				ordered.push_back(scene.GetRegistry().get<IDComponent>(handle).ID);
		}
		for (const UUID owner : ordered)
		{
			for (const PhysicsBodyOrigin origin : Utils::BodyOrigins)
			{
				PhysicsBodyEntry* entry = FindOwnedBody(owner, origin);
				if (entry == nullptr || !IsPresent(owner))
					continue;
				const PhysicsBodyPlan plan = entry->Plan;
				// M65: a refused reshape removes the body, a refusal the next composition retries (whole while it is kept).
				if (!ReplaceShape(*entry, plan, woken))
					RefusedPlans.emplace(owner, origin);
			}
		}
		MeshShapes.Prune();
	}

	// --- PhysicsSystem ------------------------------------------------------------------------------------------------

	PhysicsSystem::PhysicsSystem(ConstructionKey /*key*/)
		: m_State(CreateScope<State>())
	{
	}

	PhysicsSystem::~PhysicsSystem()
	{
		State& state = *m_State;
		if (state.Specification.RuntimeScene != nullptr && state.World != nullptr)
		{
			state.DisconnectSignals();
			state.Specification.RuntimeScene->CloseWorldChangeList(state.WorldChanges);
			state.Specification.RuntimeScene->CloseStructureChangeList(state.StructureChanges);
		}
		// Characters first (their inner bodies live in the world), then (M70) the ropes, (M44) the vehicles and (M37) the joints,
		// then (M49) the foliage bodies and the bodies, then the world; no events.
		state.Characters.clear();
		if (state.World != nullptr)
		{
			state.DestroyAllRopes();
			state.DestroyAllVehicles();
			state.DestroyAllJoints();
			state.DestroyAllFoliage();
			for (const auto& [handle, entry] : state.Bodies)
				state.World->DestroyBody(entry.Handle);
		}
		state.Bodies.clear();
		state.MeshShapes.Clear();
		state.World.reset();
	}

	Result<Scope<PhysicsSystem>> PhysicsSystem::Create(const PhysicsSystemSpecification& specification)
	{
		if (specification.RuntimeScene == nullptr)
			return MakeError(ErrorCode::InvalidArgument, "RuntimeScene: a physics system needs the play session's runtime scene");
		if (specification.FixedHz == 0)
			return MakeError(ErrorCode::InvalidArgument, "FixedHz: the fixed rate must be at least 1 Hz (got 0)");
		if (const Status gravity = Utils::CheckVector(specification.Gravity, MaxPhysicsGravity, "gravity"); !gravity)
		{
			return std::unexpected(Error(gravity.error())
					.WithContext("in the project's Physics.Gravity")
					.WithHint(std::format("give each component of Physics.Gravity a magnitude of at most {} m/s^2", MaxPhysicsGravity)));
		}

		Result<PhysicsLayerTable> layers = PhysicsLayerTable::Create(specification.Layers, specification.Collisions);
		if (!layers)
			return std::unexpected(std::move(layers).error().WithContext("while reading the project's physics layers"));
		PhysicsWorldSpecification worldSpecification;
		worldSpecification.Gravity = specification.Gravity;
		worldSpecification.Layers = *layers;
		worldSpecification.Limits = specification.Limits;
		Result<Scope<PhysicsWorld>> world = PhysicsWorld::Create(worldSpecification);
		if (!world)
			return std::unexpected(std::move(world).error().WithContext("while creating the physics world"));

		Scope<PhysicsSystem> system = CreateScope<PhysicsSystem>(ConstructionKey());
		State& state = *system->m_State;
		state.Specification = specification;
		state.Layers = std::move(*layers);
		state.World = std::move(*world);
		// §9.3 in integers: max(1, ceil(60 / FixedHz)).
		state.CollisionSteps = std::max<uint32_t>(1, (60 + specification.FixedHz - 1) / specification.FixedHz);
		state.ConnectSignals();
		// M43: the world matrices changed from here on (the bodies are placed from the current ones below). M65: and the
		// structure changes, which the setup's whole composition covers until now.
		state.WorldChanges = specification.RuntimeScene->OpenWorldChangeList();
		state.StructureChanges = specification.RuntimeScene->OpenStructureChangeList();

		// §5.6: every body and character in canonical order, so queries and physics.bodyInfo work at tick 0.
		std::set<UUID> woken;
		{
			ENGINE_PROFILE_SCOPE("PhysicsSystem::Rebuild");
			state.ComposeWhole(PhysicsCompositionWork{ .Cause = PhysicsCompositionEvent{ .Cause = PhysicsCompositionCause::Setup } }, woken);
		}
		state.Marks.clear();
		state.MarkedEntities.clear();
		state.TogglesPending = false;
		std::vector<StructureChange> setupChanges;
		static_cast<void>(specification.RuntimeScene->TakeStructureChanges(state.StructureChanges, setupChanges));
		state.FlushCandidates.clear();
		state.DirtySurfaces.clear();              // every created body sent its surfaces
		state.PendingListenerDiagnostics.clear(); // no listener yet: GetDiagnostics holds them
		return system;
	}

	void PhysicsSystem::PreStep(const SimStep& step)
	{
		State& state = *m_State;
		ENGINE_CORE_ASSERT(!state.Dispatching, "PhysicsSystem::PreStep was called from a physics listener callback");
		Scene& scene = *state.Specification.RuntimeScene;
		entt::registry& registry = scene.GetRegistry();
		const auto deltaTime = static_cast<float>(step.FixedDelta);
		std::set<UUID> woken;

		state.CurrentTick = step.Tick;
		// M43: the transforms changed since the last PreStep (the world-change list, Scene::TakeWorldChanges; M65: with what a
		// start flush's composition took since).
		state.TakeWorldChanges();

		// 1-2. Rebuilds (M65: the composition of what changed, decision 3B), and the partners of destroyed bodies woken so the
		// step reports what still touches.
		if (!state.ComposeChanges(woken))
		{
			bool written = false;
			if (const std::set<UUID> changed = state.FindWrittenShapeChanges(written); !changed.empty())
			{
				state.RefreshShapes(changed, state.LookedAtChanges, woken);
				// M65: a reshape an asset version alone caused is counted apart (decision 3A).
				if (!written)
					++state.CompositionStats.AssetCompositions;
			}
		}
		// M36: the collider surfaces written since the last PreStep (PhysicsSystemSurfaces.cpp).
		state.RefreshSurfaces();
		// M37: the joints, when a joint component changed or a body was created or removed (a rebuild did it already); M44: then
		// the vehicles; M49: then the foliage bodies, of a changed Foliage or of a Foliage entity whose world matrix changed
		// (PhysicsSystemFoliage.cpp).
		state.SynchronizeJoints();
		state.SynchronizeVehicles();
		state.SynchronizeFoliage(false, true, woken);
		// M70: then the ropes, when a Rope changed or a body was created or removed (PhysicsSystemRopes.cpp).
		state.SynchronizeRopes();

		// 3-4. Kinematic moves and teleports, in canonical order of the owners; entities pending destruction or disabled keep
		// their bodies as they are until FlushDestroyed. M43: the kinematic bodies' owners and the owners whose transforms
		// changed since the last PreStep; any other owner's body would do nothing here (its pose was written back or placed
		// from the transform it still has).
		state.RefreshOwnerLists();
		std::vector<entt::entity> owners = state.KinematicOwners;
		if (state.ChangedTransformsAll)
		{
			for (const UUID id : state.BodyOwners)
			{
				if (const Entity entity = scene.FindEntityByID(id); entity.IsValid())
					owners.push_back(entity.GetHandle());
			}
		}
		else
		{
			for (const entt::entity entity : state.ChangedTransforms)
			{
				if (registry.valid(entity) && !registry.all_of<PendingDestroyTag>(entity)
					&& state.BodyOwners.contains(registry.get<IDComponent>(entity).ID))
					owners.push_back(entity);
			}
		}
		std::ranges::sort(owners);
		const auto [duplicate, ownersEnd] = std::ranges::unique(owners);
		owners.erase(duplicate, ownersEnd);
		scene.SortCanonical(owners);
		scene.AddEntitiesVisited(owners.size());
		for (const entt::entity handle : owners)
		{
			const Entity entity(handle, &scene);
			const UUID id = entity.GetUUID();
			if (!entity.IsValid() || entity.HasComponent<HierarchyDisabledTag>())
				continue;
			for (const PhysicsBodyOrigin origin : Utils::BodyOrigins)
			{
				PhysicsBodyEntry* entry = state.FindOwnedBody(id, origin);
				if (entry == nullptr)
					continue;
				const glm::mat4 world = Utils::GetWorldMatrix(entity);
				switch (entry->Plan.MotionType)
				{
					case PhysicsMotionType::Kinematic:
					{
						const PhysicsPose target = Utils::GetWorldPose(entity, world);
						if (!IsPlaceablePhysicsPose(target))
						{
							// Not applied: the entity shows where the body is, and the body stops there (Jolt keeps a kinematic
							// body's last velocity otherwise, so it would drift on).
							const PhysicsPose current = state.World->GetPose(entry->Handle);
							static_cast<void>(Utils::WriteWorldPose(entity, current));
							state.World->MoveKinematic(entry->Handle, current, deltaTime);
							break;
						}
						if (registry.all_of<InterpolationResetTag>(entity.GetHandle()))
						{
							// Teleported in steps 1 to 4: placed, never swept, so what rests on it is not flung, and at rest
							// there, so the step does not carry it on with the velocity of its last sweep.
							state.World->SetPose(entry->Handle, target, true);
							state.World->SetLinearVelocity(entry->Handle, glm::vec3(0.0f));
							state.World->SetAngularVelocity(entry->Handle, glm::vec3(0.0f));
							state.CollectPartners(id, woken);
						}
						else
						{
							state.World->MoveKinematic(entry->Handle, target, deltaTime);
						}
						break;
					}
					case PhysicsMotionType::Dynamic:
					{
						const TransformComponent& local = entity.GetComponent<TransformComponent>();
						if (Utils::SameBits(local.Translation, entry->WrittenTranslation) && Utils::SameBits(local.Rotation, entry->WrittenRotation))
							break;
						const PhysicsPose target = Utils::GetWorldPose(entity, world);
						if (!IsPlaceablePhysicsPose(target))
						{
							// Not applied: the entity shows where the body is again.
							Utils::RestoreLocalPose(entity, entry->WrittenTranslation, entry->WrittenRotation);
							break;
						}
						state.World->SetPose(entry->Handle, target, true);
						entry->WrittenTranslation = local.Translation;
						entry->WrittenRotation = local.Rotation;
						state.CollectPartners(id, woken);
						break;
					}
					case PhysicsMotionType::Static:
					{
						if (Utils::SameBits(world, entry->PlacedMatrix))
							break;
						const PhysicsPose target = Utils::GetWorldPose(entity, world);
						if (!IsPlaceablePhysicsPose(target))
						{
							// Not applied: the entity's local pose goes back to the one the body was placed from.
							Utils::RestoreLocalPose(entity, entry->WrittenTranslation, entry->WrittenRotation);
							break;
						}
						// Activated: a static body cannot wake, so the world wakes what rested on it and what it now touches.
						state.World->SetPose(entry->Handle, target, true);
						const TransformComponent& local = entity.GetComponent<TransformComponent>();
						entry->WrittenTranslation = local.Translation;
						entry->WrittenRotation = local.Rotation;
						entry->PlacedMatrix = world;
						state.CollectPartners(id, woken);
						break;
					}
				}
			}
		}
		state.WakeOwners(woken);

		// 4b. M44: the vehicles' driver input, in canonical order of the vehicles (PhysicsSystemVehicles.cpp).
		state.ApplyVehicleInput();

		// 4c (M47, Docs/Decisions/0065-m47-water.md decision 3; after M44's 4b at the merge): buoyancy, over the Buoyancy owners in
		// canonical order (PhysicsSystemBuoyancy.cpp).
		state.ApplyBuoyancyItem(step);

		// 4d (M70, Docs/Decisions/0094-m70-ropes.md decision 3F): the ropes' winches, then their air, in canonical order of the
		// ropes (PhysicsSystemRopes.cpp).
		state.ApplyRopeItem(step);

		// 5. Characters: a Transform write teleports them, then each runs its update with the velocity and mode of its last
		// MoveCharacter, which the update consumes (M48: Walk when the tick made no call; kept in PendingMoves, so a rebuild of
		// the character in items 1-2 keeps it).
		const glm::vec3 gravity = state.World->GetGravity();
		scene.AddEntitiesVisited(state.CharacterOwners.size());
		for (const entt::entity handle : state.CharacterOwners)
		{
			const Entity entity(handle, &scene);
			if (!entity.IsValid() || entity.HasComponent<HierarchyDisabledTag>())
				continue;
			const auto character = state.Characters.find(entity.GetUUID());
			if (character == state.Characters.end())
				continue;
			PhysicsCharacterEntry& entry = character->second;
			const TransformComponent& local = entity.GetComponent<TransformComponent>();
			if (!Utils::SameBits(local.Translation, entry.WrittenTranslation) || !Utils::SameBits(local.Rotation, entry.WrittenRotation))
			{
				if (const PhysicsPose target = Utils::GetWorldPose(entity, Utils::GetWorldMatrix(entity)); IsPlaceablePhysicsPose(target))
				{
					entry.Controller->SetPose(target);
					entry.WrittenTranslation = local.Translation;
					entry.WrittenRotation = local.Rotation;
				}
				else
				{
					// Not applied: the entity shows where the character is again.
					Utils::RestoreLocalPose(entity, entry.WrittenTranslation, entry.WrittenRotation);
				}
			}
			// A gravity factor so large that the product overflows is content the session cannot simulate: no gravity then
			// (the registry gives GravityFactor no maximum).
			glm::vec3 characterGravity = gravity * entry.GravityFactor;
			if (!Utils::IsFinite(characterGravity))
				characterGravity = glm::vec3(0.0f);
			PhysicsCharacterMove move{};
			if (const auto pending = state.PendingMoves.find(entity.GetUUID()); pending != state.PendingMoves.end())
			{
				move = pending->second;
				state.PendingMoves.erase(pending);
			}
			entry.Controller->Update(deltaTime, move.Velocity, characterGravity, move.Mode);
		}
		// The move of a character that no longer exists goes with it; one skipped above (its entity disabled or pending
		// destruction) waits for its next update.
		std::erase_if(state.PendingMoves, [&state](const std::pair<const UUID, PhysicsCharacterMove>& pending)
		{
			return !state.Characters.contains(pending.first);
		});

		// Dormant contacts a body of which is awake now: the step will report them again if they still touch.
		state.EligibleDormantContacts.clear();
		for (const auto& [contact, contactState] : state.Contacts)
		{
			if (!contactState.Dormant)
				continue;
			const BodyHandle a(contact.BodyA);
			const BodyHandle b(contact.BodyB);
			const bool awake = (state.World->IsBodyValid(a) && !state.World->IsSleeping(a)) || (state.World->IsBodyValid(b) && !state.World->IsSleeping(b));
			if (awake)
				state.EligibleDormantContacts.insert(contact);
		}

		// M65: the transforms this PreStep read are spent, and so are the placed islands' batches (decision 3E).
		state.ChangedTransforms.clear();
		state.ChangedTransformsAll = false;
		state.BatchOwners.clear();
		state.DeliverPendingDiagnostics();
	}

	void PhysicsSystem::SynchronizeBodies()
	{
		State& state = *m_State;
		ENGINE_CORE_ASSERT(!state.Dispatching, "PhysicsSystem::SynchronizeBodies was called from a physics listener callback");
		const bool marked = !state.Marks.empty() || state.TogglesPending || !state.FlushedOwners.empty();
		if (!marked && !state.JointsChanged && !state.VehiclesChanged && !state.FoliageChanged && !state.RopesChanged)
			return;
		// PreStep's items 1 and 2 when a component or an entity's active state changed: the structure changes seen here are
		// composed with them, as PreStep composes them, and the transforms written since are read for the shapes, as the
		// next PreStep reads them again.
		std::set<UUID> woken;
		if (marked)
		{
			state.TakeWorldChanges();
			static_cast<void>(state.ComposeChanges(woken));
		}
		// M37: a joint change alone is synchronized here too (a rebuild did it already); M44: and a vehicle change; M49: and a
		// Foliage change; M70: and a Rope change.
		state.SynchronizeJoints();
		state.SynchronizeVehicles();
		state.SynchronizeFoliage(false, false, woken);
		state.SynchronizeRopes();
		state.WakeOwners(woken);
		state.DeliverPendingDiagnostics();
	}

	void PhysicsSystem::AddPlacedIsland(std::span<const UUID> placed, std::span<const PreparedPhysicsShape> shapes)
	{
		State& state = *m_State;
		state.BatchOwners.insert(placed.begin(), placed.end());
		if (state.Specification.Assets != nullptr)
			static_cast<void>(state.MeshShapes.Insert(*state.Specification.Assets, shapes));
	}

	void PhysicsSystem::PruneShapeCache()
	{
		m_State->MeshShapes.Prune();
	}

	void PhysicsSystem::Step(const SimStep& step)
	{
		State& state = *m_State;
		ENGINE_CORE_ASSERT(!state.Dispatching, "PhysicsSystem::Step was called from a physics listener callback");
		const Status stepped = state.World->Step(static_cast<float>(step.FixedDelta), state.CollisionSteps);
		const PhysicsWorldStats stats = state.World->GetStats();
		const PhysicsWorldLimits& limits = state.World->GetLimits();
		if (!stepped)
		{
			// §9.1: a full cache drops contacts beyond it; the session keeps running.
			PhysicsDiagnostic diagnostic;
			diagnostic.Code = std::string(PhysicsLimitExceededCode);
			diagnostic.Severity = DiagnosticSeverity::Error;
			diagnostic.Subject = stats.ContactConstraintCount >= limits.MaxContactConstraints ? "contactConstraints" : "bodyPairs";
			diagnostic.Message = std::format("the physics step at tick {} overflowed: {}", step.Tick,
				Utils::StripCode(stepped.error().GetMessageText(), PhysicsLimitExceededCode));
			diagnostic.Hint = "fewer bodies touching at once, or fewer bodies in the scene";
			state.RaiseDiagnostic(std::move(diagnostic));
		}

		// §9.1 "approaching a limit": a warning when a count first reaches LimitWarningFraction of its limit. The world has
		// logged it already (PhysicsWorldLimits), so the diagnostic is only recorded and heard by the listener.
		const std::array<std::tuple<std::string_view, uint32_t, uint32_t>, 3> counts = { {
			{ "bodies", stats.BodyCount, limits.MaxBodies },
			{ "bodyPairs", stats.BodyPairCount, limits.MaxBodyPairs },
			{ "contactConstraints", stats.ContactConstraintCount, limits.MaxContactConstraints },
		} };
		for (const auto& [subject, count, limit] : counts)
		{
			if (static_cast<float>(count) < PhysicsWorldLimits::LimitWarningFraction * static_cast<float>(limit))
				continue;
			PhysicsDiagnostic diagnostic;
			diagnostic.Code = std::string(PhysicsLimitExceededCode);
			diagnostic.Severity = DiagnosticSeverity::Warning;
			diagnostic.Subject = std::string(subject);
			diagnostic.Message = std::format("the physics world holds {} {} of at most {}", count, subject, limit);
			diagnostic.Hint = "merge colliders into compounds or remove bodies before the limit is reached";
			state.RaiseDiagnostic(std::move(diagnostic), true);
		}
		state.DeliverPendingDiagnostics();
	}

	void PhysicsSystem::PostStep(const SimStep& step)
	{
		State& state = *m_State;
		ENGINE_CORE_ASSERT(!state.Dispatching, "PhysicsSystem::PostStep was called from a physics listener callback");
		Scene& scene = *state.Specification.RuntimeScene;
		state.LastEvents.clear();
		// M37: the joints over their thresholds break, measured on the step that just ran (dispatched after the pair events).
		state.BreakJoints(step.Tick);
		// M70: then the ropes that let go of their ends in the step (dispatched after the joint breaks), and the ropes' cables for
		// extraction (PhysicsSystemRopes.cpp).
		state.BreakRopes(step.Tick);
		state.WriteRopeStates();

		// Write-back (§9.3), in canonical order: Dynamic bodies that are awake or have a parent, then characters. M43: over
		// the owners of dynamic bodies and characters only.
		state.RefreshOwnerLists();
		scene.AddEntitiesVisited(state.WriteBackOwners.size());
		for (const entt::entity handle : state.WriteBackOwners)
		{
			const Entity entity(handle, &scene);
			if (!entity.IsValid() || entity.HasComponent<HierarchyDisabledTag>())
				continue;
			const UUID id = entity.GetUUID();
			if (PhysicsBodyEntry* entry = state.FindOwnedBody(id, PhysicsBodyOrigin::RigidBody);
				entry != nullptr && entry->Plan.MotionType == PhysicsMotionType::Dynamic
				&& (!state.World->IsSleeping(entry->Handle) || entity.GetParent().IsValid()))
			{
				std::tie(entry->WrittenTranslation, entry->WrittenRotation) = Utils::WriteWorldPose(entity, state.World->GetPose(entry->Handle));
			}
			if (const auto character = state.Characters.find(id); character != state.Characters.end())
			{
				// M55: the character rides first (CharacterController::Ride), so the entity shows the ridden pose and the ride
				// never reads as a teleport.
				PhysicsCharacterEntry& entry = character->second;
				entry.Controller->Ride();
				std::tie(entry.WrittenTranslation, entry.WrittenRotation) = Utils::WriteWorldPose(entity, entry.Controller->GetPose());
			}
		}
		// M44: the wheels' poses, after their vehicles' write-back (PhysicsSystemVehicles.cpp).
		Utils::WriteWheelPoses(scene, state.CollectWheelPoses());

		// §9.4 steps 1 to 4: map, collapse into pairs, sort, dispatch.
		const auto resolve = [&state](BodyHandle handle, uint32_t collider) -> std::optional<ResolvedBody>
		{
			if (const auto body = state.Bodies.find(handle.GetValue()); body != state.Bodies.end())
			{
				const PhysicsBodyEntry& entry = body->second;
				const UUID entity = collider < entry.Colliders.size() ? entry.Colliders[collider] : entry.Owner;
				return ResolvedBody{ .Owner = entry.Owner, .Collider = entity };
			}
			if (const auto inner = state.InnerBodies.find(handle.GetValue()); inner != state.InnerBodies.end())
				return ResolvedBody{ .Owner = inner->second, .Collider = inner->second };
			// M49: a foliage body names its Foliage's entity on both counts (PhysicsSystemFoliage.cpp).
			if (const UUID foliage = state.FindFoliageOwner(handle); foliage.IsValid())
				return ResolvedBody{ .Owner = foliage, .Collider = foliage };
			return std::nullopt;
		};

		// Each pair as the step found it (captured before anything changes it), and the first touching contact of each pair
		// the step's records touched.
		std::map<PhysicsPairKey, PairBefore> before;
		std::map<PhysicsPairKey, FirstContact> firstContacts;
		const auto touch = [&state, &before](const PhysicsPairKey& key) -> PhysicsPair&
		{
			PhysicsPair& pair = state.Pairs[key];
			before.try_emplace(key, PairBefore{ .Contacts = pair.Contacts.size(), .Touched = pair.Touched });
			return pair;
		};
		const auto touchContact = [&state, &touch](const PhysicsSubShapeKey& contact)
		{
			const auto found = state.Contacts.find(contact);
			if (found == state.Contacts.end())
				return;
			static_cast<void>(touch(found->second.Pair));
			for (const PhysicsPairKey& key : found->second.ColliderPairs)
				static_cast<void>(touch(key));
		};
		const auto offerFirstContact = [&firstContacts](const PhysicsPairKey& key, const FirstContact& candidate)
		{
			if (const auto [first, added] = firstContacts.try_emplace(key, candidate); !added && candidate < first->second)
				first->second = candidate;
		};
		// M20 (decision 2): whether an entity is a scripted gathered collider, decided once per entity and PostStep.
		std::map<UUID, bool> scriptedColliders;
		const auto isScriptedCollider = [&state, &scriptedColliders](UUID entity)
		{
			const auto [found, added] = scriptedColliders.try_emplace(entity, false);
			if (added)
				found->second = state.IsScriptedGatheredCollider(entity);
			return found->second;
		};
		// The collider pairs a contact counts in by its sides: one for each side whose collider is a scripted gathered collider
		// (and is not the partner's owner itself).
		const auto forEachColliderPair = [&isScriptedCollider](const PhysicsSubShapeContact& contact, const auto& visit)
		{
			for (size_t side = 0; side < 2; ++side)
			{
				const UUID collider = contact.Colliders[side];
				const UUID partner = contact.Owners[1 - side];
				if (!collider.IsValid() || collider == contact.Owners[side] || collider == partner || !isScriptedCollider(collider))
					continue;
				visit(Utils::MakeColliderPairKey(collider, partner, contact.Pair.Kind));
			}
		};
		// A touching record's contact is a candidate for the enter contact of its body pair and of its collider pairs.
		const auto offerTouchingContact = [&offerFirstContact, &forEachColliderPair](const PhysicsSubShapeKey& key, const PhysicsSubShapeContact& contact)
		{
			offerFirstContact(contact.Pair, Utils::MakeFirstContact(key, contact, Utils::GetLowSide(contact.Pair, contact)));
			forEachColliderPair(contact, [&offerFirstContact, &key, &contact](const PhysicsPairKey& pair)
			{
				offerFirstContact(pair, Utils::MakeFirstContact(key, contact, Utils::GetLowSide(pair, contact)));
			});
		};
		// The state of a contact an index names (verified: going on with the indexes out of step would corrupt the pairs).
		const auto findContact = [&state](const PhysicsSubShapeKey& key) -> PhysicsSubShapeContact*
		{
			const auto found = state.Contacts.find(key);
			ENGINE_CORE_VERIFY(found != state.Contacts.end(), "PhysicsSystem: an index names a contact that does not exist (indexes and Contacts out of step)");
			return found != state.Contacts.end() ? &found->second : nullptr;
		};
		const auto markTouched = [&state](const PhysicsSubShapeContact& contact)
		{
			state.Pairs[contact.Pair].Touched = true;
			for (const PhysicsPairKey& key : contact.ColliderPairs)
				state.Pairs[key].Touched = true;
		};

		for (const ContactEvent& record : state.World->DrainContactEvents())
		{
			const PhysicsSubShapeKey contact = Utils::MakeSubShapeKey(record);
			if (record.Kind == ContactEventKind::Removed)
			{
				const auto found = state.Contacts.find(contact);
				if (found == state.Contacts.end())
					continue; // a contact of a body already destroyed, or one never recorded
				touchContact(contact);
				const auto pair = state.Pairs.find(found->second.Pair);
				ENGINE_CORE_VERIFY(pair != state.Pairs.end() && pair->second.Contacts.contains(contact),
					"PhysicsSystem: a contact's pair does not hold it (Contacts and Pairs out of step)");
				const BodyHandle a(contact.BodyA);
				const BodyHandle b(contact.BodyB);
				const bool asleep = !record.FromCharacter && state.World->IsBodyValid(a) && state.World->IsBodyValid(b) && state.World->IsSleeping(a)
					&& state.World->IsSleeping(b);
				if (asleep)
					found->second.Dormant = true;
				else
					state.EraseContact(contact);
				continue;
			}

			const std::optional<ResolvedBody> a = resolve(record.BodyA, record.ColliderA);
			const std::optional<ResolvedBody> b = resolve(record.BodyB, record.ColliderB);
			if (!a.has_value() || !b.has_value() || a->Owner == b->Owner)
				continue;
			// The record's sides in the contact's order (its lower body handle first), with its normal from the first to the
			// second.
			const bool recordAIsFirst = record.BodyA.GetValue() <= record.BodyB.GetValue();
			const std::array<UUID, 2> owners = recordAIsFirst ? std::array<UUID, 2>{ a->Owner, b->Owner } : std::array<UUID, 2>{ b->Owner, a->Owner };
			const std::array<UUID, 2> colliders = recordAIsFirst ? std::array<UUID, 2>{ a->Collider, b->Collider }
																 : std::array<UUID, 2>{ b->Collider, a->Collider };
			const glm::vec3 normal = recordAIsFirst ? record.Normal : -record.Normal;
			const auto keep = [&record, &normal](PhysicsSubShapeContact& target)
			{
				target.Point = record.Point;
				target.Normal = normal;
				target.RelativeSpeed = record.RelativeNormalSpeed;
			};

			if (record.Kind == ContactEventKind::Touched)
			{
				// A speculative contact touches now (decision 3): its pairs may enter.
				const auto found = state.Contacts.find(contact);
				if (found == state.Contacts.end() || found->second.Owners != owners)
					continue; // a contact the system never recorded (an owner it does not know), or one of other bodies
				touchContact(contact);
				PhysicsSubShapeContact& contactState = found->second;
				state.SetContactSides(contact, contactState, owners, colliders);
				contactState.Touching = true;
				keep(contactState);
				markTouched(contactState);
				offerTouchingContact(contact, contactState);
				continue;
			}

			const bool aIsLow = a->Owner < b->Owner;
			const PhysicsPairKey key{ .Low = aIsLow ? a->Owner : b->Owner,
				.High = aIsLow ? b->Owner : a->Owner,
				.Kind = record.IsSensor ? PhysicsPairKind::Trigger : PhysicsPairKind::Collision };
			if (const auto existing = state.Contacts.find(contact); existing != state.Contacts.end() && existing->second.Pair != key)
			{
				// The same sub-shape pair now belongs to another pair of owners (a body rebuilt in place): move it.
				touchContact(contact);
				state.EraseContact(contact);
			}
			static_cast<void>(touch(key));
			state.PairsByOwner[key.Low].insert(key);
			state.PairsByOwner[key.High].insert(key);
			const auto existing = state.Contacts.find(contact);
			const bool isNew = existing == state.Contacts.end();
			if (!isNew)
				touchContact(contact);
			PhysicsSubShapeContact& contactState = isNew ? state.AddContact(contact, key) : existing->second;
			const bool wasTouching = !isNew && contactState.Touching;
			contactState.Dormant = false;
			// A contact Jolt adds again (after its bodies slept) keeps having touched; one that touched now has.
			contactState.Touching = wasTouching || record.Touching;
			state.SetContactSides(contact, contactState, owners, colliders);
			if (!wasTouching || record.Touching)
				keep(contactState);
			if (contactState.Touching)
				markTouched(contactState);
			if (record.Touching)
				offerTouchingContact(contact, contactState);
		}
		// Dormant contacts that a step begun with one of their bodies awake did not report again have really ended.
		const std::vector<PhysicsSubShapeKey> eligible(state.EligibleDormantContacts.begin(), state.EligibleDormantContacts.end());
		state.EligibleDormantContacts.clear();
		for (const PhysicsSubShapeKey& contact : eligible)
		{
			const auto found = state.Contacts.find(contact);
			if (found == state.Contacts.end())
				continue;
			touchContact(contact);
			const auto pair = state.Pairs.find(found->second.Pair);
			ENGINE_CORE_VERIFY(pair != state.Pairs.end() && pair->second.Contacts.contains(contact),
				"PhysicsSystem: a contact's pair does not hold it (Contacts and Pairs out of step)");
			if (found->second.Dormant)
				state.EraseContact(contact);
		}

		// M20 (decision 2): the contacts of bodies whose shape PreStep replaced in place may name other colliders now; resolve
		// the colliders of their sub-shapes again.
		const std::set<uint32_t> reshaped = std::exchange(state.ReattributedBodies, {});
		for (const uint32_t handle : reshaped)
		{
			const auto contacts = state.ContactsByBody.find(handle);
			if (contacts == state.ContactsByBody.end() || !state.Bodies.contains(handle) || !state.World->IsBodyValid(BodyHandle(handle)))
				continue;
			const std::vector<PhysicsSubShapeKey> keys(contacts->second.begin(), contacts->second.end());
			for (const PhysicsSubShapeKey& contact : keys)
			{
				PhysicsSubShapeContact* contactState = findContact(contact);
				if (contactState == nullptr)
					continue;
				std::array<UUID, 2> colliders = contactState->Colliders;
				const std::array<std::pair<uint32_t, uint32_t>, 2> sides = { { { contact.BodyA, contact.SubShapeA }, { contact.BodyB, contact.SubShapeB } } };
				for (size_t side = 0; side < 2; ++side)
				{
					if (sides[side].first != handle)
						continue;
					const BodyHandle body(handle);
					if (const std::optional<ResolvedBody> resolved = resolve(body, state.World->GetSubShapeCollider(body, sides[side].second)))
						colliders[side] = resolved->Collider;
				}
				if (colliders == contactState->Colliders)
					continue;
				touchContact(contact);
				state.SetContactSides(contact, *contactState, contactState->Owners, colliders);
			}
		}

		// M20 (decision 2): the collider pairs. A scripted gathered collider's contacts count in its collider pairs; a collider
		// that is not one (any more) counts in none, and when it is still present, its active collider pairs end with
		// synthesized exits.
		std::set<UUID> colliders;
		for (const auto& [collider, contacts] : state.GatheredContacts)
			colliders.insert(collider);
		for (const auto& [collider, pairs] : state.ColliderPairsByCollider)
			colliders.insert(collider);
		for (const UUID collider : colliders)
		{
			if (!isScriptedCollider(collider))
			{
				const auto owned = state.ColliderPairsByCollider.find(collider);
				if (owned == state.ColliderPairsByCollider.end())
					continue;
				const bool leaving = state.IsPresent(collider);
				const std::vector<PhysicsPairKey> keys(owned->second.begin(), owned->second.end());
				for (const PhysicsPairKey& key : keys)
				{
					PhysicsPair& pair = touch(key);
					const std::vector<PhysicsSubShapeKey> contacts(pair.Contacts.begin(), pair.Contacts.end());
					for (const PhysicsSubShapeKey& contact : contacts)
					{
						if (PhysicsSubShapeContact* contactState = findContact(contact))
							state.UnlinkColliderPair(contact, *contactState, key);
					}
					if (leaving && pair.Active)
						pair.Unconfirmed = true;
				}
				continue;
			}
			const auto gathered = state.GatheredContacts.find(collider);
			if (gathered == state.GatheredContacts.end())
				continue;
			const std::vector<PhysicsSubShapeKey> contacts(gathered->second.begin(), gathered->second.end());
			for (const PhysicsSubShapeKey& contact : contacts)
			{
				PhysicsSubShapeContact* contactState = findContact(contact);
				const std::optional<size_t> side = contactState != nullptr ? Utils::FindGatheredSide(*contactState, collider) : std::nullopt;
				const UUID partner = side.has_value() ? contactState->Owners[1 - *side] : UUID();
				if (!side.has_value() || partner == collider)
					continue;
				const PhysicsPairKey key = Utils::MakeColliderPairKey(collider, partner, contactState->Pair.Kind);
				if (std::binary_search(contactState->ColliderPairs.begin(), contactState->ColliderPairs.end(), key))
					continue;
				PhysicsPair& pair = touch(key);
				pair.ColliderBody = contactState->Owners[*side];
				state.LinkColliderPair(contact, *contactState, key);
				if (contactState->Touching)
					pair.Touched = true;
			}
		}

		// Transitions over the step: an inactive pair enters when it has touched since the step began (decision 3: a contact
		// added without touching cannot start it), a count that fell to zero exits; an active pair left without contacts
		// otherwise (a body PreStep destroyed and nothing re-established, or a collider that left) ends with a synthesized
		// exit.
		std::vector<PendingPairEvent> events;
		std::vector<PhysicsPairKey> finished;
		for (auto& [key, pair] : state.Pairs)
		{
			const size_t after = pair.Contacts.size();
			const auto counted = before.find(key);
			const PairBefore previous = counted != before.end() ? counted->second : PairBefore{ .Contacts = after, .Touched = pair.Touched };
			if (after > 0)
			{
				pair.Unconfirmed = false;
				if (!pair.Active && pair.Touched && !previous.Touched)
				{
					PendingPairEvent event;
					event.Key = key;
					event.Type = Utils::GetEnterType(key.Kind);
					event.ColliderBody = pair.ColliderBody;
					auto first = firstContacts.find(key);
					if (first == firstContacts.end())
					{
						// No touching record of the step (a collider pair that its collider's script or a resolution started):
						// the first of its touching contacts.
						for (const PhysicsSubShapeKey& contact : pair.Contacts)
						{
							const PhysicsSubShapeContact* contactState = findContact(contact);
							if (contactState != nullptr && contactState->Touching)
								offerFirstContact(key, Utils::MakeFirstContact(contact, *contactState, Utils::GetLowSide(key, *contactState)));
						}
						first = firstContacts.find(key);
					}
					if (first != firstContacts.end())
					{
						event.LowCollider = first->second.LowCollider;
						event.HighCollider = first->second.HighCollider;
						if (key.Kind == PhysicsPairKind::Collision)
						{
							event.Point = first->second.Point;
							event.Normal = first->second.Normal;
							event.RelativeSpeed = first->second.RelativeSpeed;
						}
					}
					events.push_back(event);
				}
				continue;
			}
			if (!pair.Active)
			{
				finished.push_back(key);
				continue;
			}
			PendingPairEvent event;
			event.Key = key;
			event.Type = Utils::GetExitType(key.Kind);
			event.Synthesized = pair.Unconfirmed || previous.Contacts == 0;
			event.ColliderBody = pair.ColliderBody;
			events.push_back(event);
		}
		for (const PhysicsPairKey& key : finished)
			state.ErasePair(key);

		// The canonical order (PhysicsEventOrderKey): a total order on the step's events, since each pair has one event.
		std::sort(events.begin(), events.end(), [](const PendingPairEvent& a, const PendingPairEvent& b)
		{
			return Utils::GetPairOrderKey(a.Key, a.Type, a.ColliderBody) < Utils::GetPairOrderKey(b.Key, b.Type, b.ColliderBody);
		});

		// Dispatch (§9.4 steps 3 and 4; the drop rules of IPhysicsEventListener). A body event goes to Low, then High; a
		// collider event to its collider alone, with SelfBody its body's owner.
		std::vector<bool> blocked(events.size());
		for (size_t index = 0; index < events.size(); ++index)
			blocked[index] = !state.IsPresent(events[index].Key.Low) || !state.IsPresent(events[index].Key.High);
		const auto deliver = [&state, &step](PhysicsEventType type, UUID self, UUID other, UUID selfBody, const PhysicsContact& contact, bool synthesized)
		{
			const PhysicsEvent event{ .Type = type, .Self = self, .Other = other, .Contact = contact, .Synthesized = synthesized, .Tick = step.Tick, .SelfBody = selfBody };
			state.LastEvents.push_back(event);
			if (state.Listener != nullptr)
				state.Listener->OnPhysicsEvent(event);
		};
		state.Dispatching = true;
		for (size_t index = 0; index < events.size(); ++index)
		{
			const PendingPairEvent& event = events[index];
			const auto found = state.Pairs.find(event.Key);
			if (found == state.Pairs.end() || blocked[index])
				continue; // an enter of a pair with a gone entity never becomes active; an exit is left to FlushDestroyed
			PhysicsPair& pair = found->second;
			const UUID low = event.Key.Low;
			const UUID high = event.Key.High;
			const bool isColliderPair = event.Key.IsColliderPair();
			const bool lowReceives = !isColliderPair || event.Key.Collider == low;
			const bool highReceives = !isColliderPair || event.Key.Collider == high;
			const UUID lowBody = isColliderPair && lowReceives ? pair.ColliderBody : low;
			const UUID highBody = isColliderPair && highReceives ? pair.ColliderBody : high;
			if (Utils::IsEnter(event.Type))
			{
				pair.Active = true;
				pair.SinceTick = step.Tick;
				pair.LowCollider = event.LowCollider;
				pair.HighCollider = event.HighCollider;
				const PhysicsContact lowContact{ .Point = event.Point,
					.Normal = event.Normal,
					.RelativeSpeed = event.RelativeSpeed,
					.Collider = event.LowCollider,
					.OtherCollider = event.HighCollider };
				const PhysicsContact highContact{ .Point = event.Point,
					.Normal = event.Key.Kind == PhysicsPairKind::Collision ? -event.Normal : event.Normal,
					.RelativeSpeed = event.RelativeSpeed,
					.Collider = event.HighCollider,
					.OtherCollider = event.LowCollider };
				// Callbacks cannot erase pairs (only the step hooks do, and they are not reentrant), so `pair` stays valid.
				if (lowReceives && state.IsPresent(low))
				{
					pair.EnteredLow = true;
					deliver(event.Type, low, high, lowBody, lowContact, false);
				}
				if (highReceives && state.IsPresent(high))
				{
					pair.EnteredHigh = true;
					deliver(event.Type, high, low, highBody, highContact, false);
				}
				continue;
			}

			const bool toLow = pair.EnteredLow;
			const bool toHigh = pair.EnteredHigh;
			const PhysicsContact lowContact{ .Collider = pair.LowCollider, .OtherCollider = pair.HighCollider };
			const PhysicsContact highContact{ .Collider = pair.HighCollider, .OtherCollider = pair.LowCollider };
			state.ErasePair(event.Key);
			if (toLow && state.IsPresent(low))
				deliver(event.Type, low, high, lowBody, lowContact, event.Synthesized);
			if (toHigh && state.IsPresent(high))
				deliver(event.Type, high, low, highBody, highContact, event.Synthesized);
		}
		state.Dispatching = false;
		// M37: the joints that broke, after the pair events, in UUID order; M70: then the ropes.
		state.DispatchJointBreaks();
		state.DispatchRopeBreaks();
	}

	void PhysicsSystem::FlushDestroyed(uint64_t tick)
	{
		State& state = *m_State;
		ENGINE_CORE_ASSERT(!state.Dispatching, "PhysicsSystem::FlushDestroyed was called from a physics listener callback");
		std::set<UUID> handled;
		while (true)
		{
			// The entities that left play since the last pass and still have a body, a character or a pair.
			std::vector<UUID> gone;
			const std::set<UUID> candidates = std::move(state.FlushCandidates);
			state.FlushCandidates.clear();
			// M44 and M37: the vehicles and joints of entities that left play go now; a body's go with it below (RemoveBody).
			state.RemoveLeavingVehicles(candidates);
			state.RemoveLeavingJoints(candidates);
			state.RemoveLeavingRopes(candidates); // M70
			for (const UUID candidate : candidates)
			{
				if (handled.contains(candidate) || state.IsPresent(candidate))
					continue;
				handled.insert(candidate);
				const bool ownsBody = std::any_of(Utils::BodyOrigins.begin(), Utils::BodyOrigins.end(), [&state, candidate](PhysicsBodyOrigin origin)
				{
					return state.FindOwnedBody(candidate, origin) != nullptr;
				});
				// M49: or foliage bodies.
				if (ownsBody || state.Characters.contains(candidate) || state.PairsByOwner.contains(candidate) || state.Foliage.contains(candidate))
					gone.push_back(candidate);
				// M65 (the W65.1 review's finding 1): an owner disabled, not destroyed, whose body, character or foliage goes
				// here; the next look composes it again if it is present by then (off and on again across this flush).
				if ((ownsBody || state.Characters.contains(candidate) || state.Foliage.contains(candidate))
					&& std::as_const(*state.Specification.RuntimeScene).FindEntityByID(candidate).IsValid())
					state.FlushedOwners.insert(candidate);
			}
			if (gone.empty())
				break;

			// Close their pairs: a synthesized exit for each side that got the enter and is still here, in the canonical order
			// (PhysicsEventOrderKey; a collider pair's to its collider alone).
			std::set<PhysicsPairKey> closing;
			std::set<UUID> woken;
			for (const UUID owner : gone)
			{
				if (const auto owned = state.PairsByOwner.find(owner); owned != state.PairsByOwner.end())
					closing.insert(owned->second.begin(), owned->second.end());
				state.CollectPartners(owner, woken);
			}
			std::vector<ClosingPair> exits;
			for (const PhysicsPairKey& key : closing)
			{
				const auto found = state.Pairs.find(key);
				ENGINE_CORE_VERIFY(found != state.Pairs.end(), "PhysicsSystem: an owner's pair does not exist (PairsByOwner and Pairs out of step)");
				if (found != state.Pairs.end() && found->second.Active)
				{
					const PhysicsPair& pair = found->second;
					exits.push_back(ClosingPair{ .Key = key,
						.ToLow = pair.EnteredLow,
						.ToHigh = pair.EnteredHigh,
						.LowCollider = pair.LowCollider,
						.HighCollider = pair.HighCollider,
						.ColliderBody = pair.ColliderBody });
				}
				state.ErasePair(key);
			}
			std::sort(exits.begin(), exits.end(), [](const ClosingPair& a, const ClosingPair& b)
			{
				return Utils::GetPairOrderKey(a.Key, Utils::GetExitType(a.Key.Kind), a.ColliderBody)
					< Utils::GetPairOrderKey(b.Key, Utils::GetExitType(b.Key.Kind), b.ColliderBody);
			});
			const auto deliver = [&state, tick](PhysicsEventType type, UUID self, UUID other, UUID selfBody, UUID collider, UUID otherCollider)
			{
				const PhysicsEvent event{ .Type = type,
					.Self = self,
					.Other = other,
					.Contact = PhysicsContact{ .Collider = collider, .OtherCollider = otherCollider },
					.Synthesized = true,
					.Tick = tick,
					.SelfBody = selfBody };
				state.LastEvents.push_back(event);
				if (state.Listener != nullptr)
					state.Listener->OnPhysicsEvent(event);
			};
			state.Dispatching = true;
			for (const ClosingPair& ending : exits)
			{
				const PhysicsEventType type = Utils::GetExitType(ending.Key.Kind);
				const bool isColliderPair = ending.Key.IsColliderPair();
				const UUID lowBody = isColliderPair && ending.Key.Collider == ending.Key.Low ? ending.ColliderBody : ending.Key.Low;
				const UUID highBody = isColliderPair && ending.Key.Collider == ending.Key.High ? ending.ColliderBody : ending.Key.High;
				if (ending.ToLow && state.IsPresent(ending.Key.Low))
					deliver(type, ending.Key.Low, ending.Key.High, lowBody, ending.LowCollider, ending.HighCollider);
				if (ending.ToHigh && state.IsPresent(ending.Key.High))
					deliver(type, ending.Key.High, ending.Key.Low, highBody, ending.HighCollider, ending.LowCollider);
			}
			state.Dispatching = false;

			// Then their bodies and characters; what rested on them wakes (a re-enabled entity gets its body back at the next
			// PreStep).
			for (const UUID owner : gone)
			{
				for (const PhysicsBodyOrigin origin : Utils::BodyOrigins)
				{
					if (const PhysicsBodyEntry* entry = state.FindOwnedBody(owner, origin))
						state.RemoveBody(entry->Handle.GetValue(), woken);
				}
				state.RemoveCharacter(owner, woken);
				state.RemoveFoliage(owner, woken); // M49
			}
			for (const UUID owner : gone)
				woken.erase(owner);
			state.WakeOwners(woken);
		}
	}

	void PhysicsSystem::SetEventListener(IPhysicsEventListener* listener)
	{
		ENGINE_CORE_ASSERT(!m_State->Dispatching, "PhysicsSystem::SetEventListener was called from a physics listener callback");
		m_State->Listener = listener;
	}

	std::span<const PhysicsEvent> PhysicsSystem::GetLastEvents() const
	{
		return m_State->LastEvents;
	}

	Status PhysicsSystem::AddForce(UUID entity, const glm::vec3& force)
	{
		ENGINE_TRY_ASSIGN(PhysicsBodyEntry * entry, m_State->FindRigidBody(entity));
		ENGINE_TRY(Utils::CheckVector(force, MaxVectorMagnitude, "force"));
		if (entry->Plan.MotionType != PhysicsMotionType::Dynamic)
			return Utils::MakeMotionTypeError(entity, entry->Plan.MotionType, "AddForce", "Dynamic");
		m_State->World->AddForce(entry->Handle, force);
		return {};
	}

	Status PhysicsSystem::AddForceAtPosition(UUID entity, const glm::vec3& force, const glm::vec3& position)
	{
		ENGINE_TRY_ASSIGN(PhysicsBodyEntry * entry, m_State->FindRigidBody(entity));
		ENGINE_TRY(Utils::CheckVector(force, MaxVectorMagnitude, "force"));
		ENGINE_TRY(Utils::CheckVector(position, MaxPhysicsCoordinate, "position"));
		if (entry->Plan.MotionType != PhysicsMotionType::Dynamic)
			return Utils::MakeMotionTypeError(entity, entry->Plan.MotionType, "AddForceAtPosition", "Dynamic");
		m_State->World->AddForceAtPosition(entry->Handle, force, position);
		return {};
	}

	Status PhysicsSystem::AddTorque(UUID entity, const glm::vec3& torque)
	{
		ENGINE_TRY_ASSIGN(PhysicsBodyEntry * entry, m_State->FindRigidBody(entity));
		ENGINE_TRY(Utils::CheckVector(torque, MaxVectorMagnitude, "torque"));
		if (entry->Plan.MotionType != PhysicsMotionType::Dynamic)
			return Utils::MakeMotionTypeError(entity, entry->Plan.MotionType, "AddTorque", "Dynamic");
		m_State->World->AddTorque(entry->Handle, torque);
		return {};
	}

	Status PhysicsSystem::AddImpulse(UUID entity, const glm::vec3& impulse)
	{
		ENGINE_TRY_ASSIGN(PhysicsBodyEntry * entry, m_State->FindRigidBody(entity));
		ENGINE_TRY(Utils::CheckVector(impulse, MaxVectorMagnitude, "impulse"));
		if (entry->Plan.MotionType != PhysicsMotionType::Dynamic)
			return Utils::MakeMotionTypeError(entity, entry->Plan.MotionType, "AddImpulse", "Dynamic");
		m_State->World->AddImpulse(entry->Handle, impulse);
		return {};
	}

	Status PhysicsSystem::AddAngularImpulse(UUID entity, const glm::vec3& angularImpulse)
	{
		ENGINE_TRY_ASSIGN(PhysicsBodyEntry * entry, m_State->FindRigidBody(entity));
		ENGINE_TRY(Utils::CheckVector(angularImpulse, MaxVectorMagnitude, "angular impulse"));
		if (entry->Plan.MotionType != PhysicsMotionType::Dynamic)
			return Utils::MakeMotionTypeError(entity, entry->Plan.MotionType, "AddAngularImpulse", "Dynamic");
		m_State->World->AddAngularImpulse(entry->Handle, angularImpulse);
		return {};
	}

	Result<glm::vec3> PhysicsSystem::GetLinearVelocity(UUID entity) const
	{
		ENGINE_TRY_ASSIGN(const PhysicsBodyEntry* entry, m_State->FindRigidBody(entity));
		return m_State->World->GetLinearVelocity(entry->Handle);
	}

	Status PhysicsSystem::SetLinearVelocity(UUID entity, const glm::vec3& velocity)
	{
		ENGINE_TRY_ASSIGN(PhysicsBodyEntry * entry, m_State->FindRigidBody(entity));
		ENGINE_TRY(Utils::CheckVector(velocity, MaxVectorMagnitude, "velocity"));
		if (entry->Plan.MotionType != PhysicsMotionType::Dynamic)
			return Utils::MakeVelocityError(entity, entry->Plan.MotionType, "SetLinearVelocity");
		m_State->World->SetLinearVelocity(entry->Handle, velocity);
		return {};
	}

	Result<glm::vec3> PhysicsSystem::GetAngularVelocity(UUID entity) const
	{
		ENGINE_TRY_ASSIGN(const PhysicsBodyEntry* entry, m_State->FindRigidBody(entity));
		return m_State->World->GetAngularVelocity(entry->Handle);
	}

	Status PhysicsSystem::SetAngularVelocity(UUID entity, const glm::vec3& velocity)
	{
		ENGINE_TRY_ASSIGN(PhysicsBodyEntry * entry, m_State->FindRigidBody(entity));
		ENGINE_TRY(Utils::CheckVector(velocity, MaxVectorMagnitude, "angular velocity"));
		if (entry->Plan.MotionType != PhysicsMotionType::Dynamic)
			return Utils::MakeVelocityError(entity, entry->Plan.MotionType, "SetAngularVelocity");
		m_State->World->SetAngularVelocity(entry->Handle, velocity);
		return {};
	}

	Status PhysicsSystem::MoveKinematic(UUID entity, const glm::vec3& position, const glm::quat& rotation)
	{
		ENGINE_TRY_ASSIGN(PhysicsBodyEntry * entry, m_State->FindRigidBody(entity));
		ENGINE_TRY(Utils::CheckVector(position, MaxPhysicsCoordinate, "position"));
		ENGINE_TRY_ASSIGN(const glm::quat unit, Utils::CheckRotation(rotation));
		if (entry->Plan.MotionType != PhysicsMotionType::Kinematic)
			return Utils::MakeMotionTypeError(entity, entry->Plan.MotionType, "MoveKinematic", "Kinematic");
		// The entity's Transform is the single source of a kinematic body's pose: the next PreStep sweeps the body there.
		const PhysicsPose target{ .Position = position, .Rotation = unit };
		static_cast<void>(Utils::WriteWorldPose(m_State->Specification.RuntimeScene->FindEntityByID(entity), target));
		return {};
	}

	Status PhysicsSystem::Teleport(UUID entity, const glm::vec3& position, std::optional<glm::quat> rotation)
	{
		State& state = *m_State;
		Scene& scene = *state.Specification.RuntimeScene;
		const bool ownsBody = std::any_of(Utils::BodyOrigins.begin(), Utils::BodyOrigins.end(), [&state, entity](PhysicsBodyOrigin origin)
		{
			return state.FindOwnedBody(entity, origin) != nullptr;
		});
		if ((!ownsBody && !state.Characters.contains(entity)) || !state.IsPresent(entity))
			return Utils::MakeNoBodyError(entity);
		ENGINE_TRY(Utils::CheckVector(position, MaxPhysicsCoordinate, "position"));
		const Entity target = scene.FindEntityByID(entity);
		glm::quat unit = TransformSystem::GetWorldRotation(target);
		if (rotation.has_value())
		{
			ENGINE_TRY_ASSIGN(const glm::quat checked, Utils::CheckRotation(*rotation));
			unit = checked;
		}

		// The pose the Transform write gives, through the parent and in float, may round past the range the requested one
		// was within: it is checked before anything is applied, and the Transform is put back when it fails.
		TransformComponent& transform = target.GetComponent<TransformComponent>();
		const glm::vec3 previousTranslation = transform.Translation;
		const glm::quat previousRotation = transform.Rotation;
		const auto [translation, local] = Utils::WriteWorldPose(target, PhysicsPose{ .Position = position, .Rotation = unit });
		const glm::mat4 world = TransformSystem::ComputeWorldMatrix(target);
		const PhysicsPose placed = Utils::GetWorldPose(target, world);
		if (!IsPlaceablePhysicsPose(placed))
		{
			Utils::RestoreLocalPose(target, previousTranslation, previousRotation);
			return MakeError(ErrorCode::InvalidArgument,
				"the position ({}, {}, {}) is out of range under the entity's parent: each coordinate of the world position must be at most {} m",
				position.x, position.y, position.z, MaxPhysicsCoordinate);
		}

		scene.GetRegistry().emplace_or_replace<InterpolationResetTag>(target.GetHandle());
		std::set<UUID> partners;
		state.CollectPartners(entity, partners);
		for (const PhysicsBodyOrigin origin : Utils::BodyOrigins)
		{
			PhysicsBodyEntry* entry = state.FindOwnedBody(entity, origin);
			if (entry == nullptr)
				continue;
			// Activated: a Dynamic body wakes, and a Static one wakes what rested on it and what it now touches.
			state.World->SetPose(entry->Handle, placed, true);
			entry->WrittenTranslation = translation;
			entry->WrittenRotation = local;
			entry->PlacedMatrix = world;
		}
		if (const auto character = state.Characters.find(entity); character != state.Characters.end())
		{
			character->second.Controller->SetPose(placed);
			character->second.WrittenTranslation = translation;
			character->second.WrittenRotation = local;
		}
		state.WakeOwners(partners);
		return {};
	}

	Result<bool> PhysicsSystem::IsSleeping(UUID entity) const
	{
		ENGINE_TRY_ASSIGN(const PhysicsBodyEntry* entry, m_State->FindRigidBody(entity));
		return m_State->World->IsSleeping(entry->Handle);
	}

	Status PhysicsSystem::WakeUp(UUID entity)
	{
		ENGINE_TRY_ASSIGN(PhysicsBodyEntry * entry, m_State->FindRigidBody(entity));
		if (entry->Plan.MotionType != PhysicsMotionType::Static)
			m_State->World->WakeUp(entry->Handle);
		return {};
	}

	const PhysicsLayerTable& PhysicsSystem::GetLayers() const
	{
		return m_State->Layers;
	}

	glm::vec3 PhysicsSystem::GetGravity() const
	{
		return m_State->World->GetGravity();
	}

	Status PhysicsSystem::SetGravity(const glm::vec3& gravity)
	{
		ENGINE_TRY(Utils::CheckVector(gravity, MaxPhysicsGravity, "gravity"));
		return m_State->World->SetGravity(gravity);
	}

	std::optional<PhysicsBodyReport> PhysicsSystem::GetBodyInfo(UUID entity) const
	{
		const State& state = *m_State;
		// An entity pending destruction or disabled has no body for scripts and automation, as for the body functions.
		if (!state.IsPresent(entity))
			return std::nullopt;
		const PhysicsBodyEntry* entry = state.FindOwnedBody(entity, PhysicsBodyOrigin::RigidBody);
		const PhysicsCharacterEntry* character = nullptr;
		if (entry == nullptr)
		{
			if (const auto found = state.Characters.find(entity); found != state.Characters.end())
				character = &found->second;
		}
		if (entry == nullptr && character == nullptr)
			entry = state.FindOwnedBody(entity, PhysicsBodyOrigin::ImplicitStatic);
		if (entry == nullptr && character == nullptr)
			entry = state.FindOwnedBody(entity, PhysicsBodyOrigin::ImplicitSensor);
		if (entry == nullptr && character == nullptr)
		{
			if (const auto gathered = state.GatheredColliders.find(entity); gathered != state.GatheredColliders.end())
				entry = state.FindBody(gathered->second);
		}
		if ((entry == nullptr && character == nullptr) || (entry != nullptr && !state.IsPresent(entry->Owner)))
			return std::nullopt;

		PhysicsBodyReport report;
		report.Owner = entry != nullptr ? entry->Owner : character->Owner;
		report.Handle = entry != nullptr ? entry->Handle : character->Controller->GetInnerBody();
		if (entry != nullptr)
		{
			report.Origin = entry->Origin;
			report.MotionType = entry->Plan.MotionType;
			report.IsSensor = entry->Plan.IsSensor;
			report.Layer = entry->Plan.Layer;
			report.Colliders = entry->Colliders;
			report.Pose = state.World->GetPose(entry->Handle);
			report.LinearVelocity = state.World->GetLinearVelocity(entry->Handle);
			report.AngularVelocity = state.World->GetAngularVelocity(entry->Handle);
			report.IsSleeping = state.World->IsSleeping(entry->Handle);
			report.Bounds = state.World->GetBodyBounds(entry->Handle).value_or(Aabb{});
			report.CenterOfMass = state.World->GetCenterOfMassPosition(entry->Handle);
		}
		else
		{
			report.Origin = PhysicsBodyOrigin::Character;
			report.MotionType = PhysicsMotionType::Kinematic;
			report.Layer = character->Description.Layer;
			report.Pose = character->Controller->GetPose();
			report.LinearVelocity = character->Controller->GetVelocity();
			report.Bounds = state.World->GetBodyBounds(character->Controller->GetInnerBody()).value_or(Aabb{});
			report.Character = state.MakeCharacterState(*character->Controller);
			if (state.World->IsBodyValid(character->Controller->GetInnerBody()))
				report.CenterOfMass = state.World->GetCenterOfMassPosition(character->Controller->GetInnerBody());
		}
		// M47 (Docs/Decisions/0065-m47-water.md decision 3): an owner holding a Buoyancy reports what PreStep's item 4c last
		// applied (zero before it was applied and when it is skipped as invalid).
		if (const ConstEntity owner = state.Specification.RuntimeScene->FindEntityByID(report.Owner); owner.IsValid() && owner.HasComponent<BuoyancyComponent>())
		{
			const auto found = state.Buoyancy.find(report.Owner);
			report.Buoyancy = found != state.Buoyancy.end() ? found->second.Report : PhysicsBuoyancyReport{};
		}
		report.LayerName = report.Layer < state.Layers.GetLayerCount() ? state.Layers.GetName(report.Layer) : std::string();
		if (const auto owned = state.PairsByOwner.find(report.Owner); owned != state.PairsByOwner.end())
		{
			for (const PhysicsPairKey& key : owned->second)
			{
				const auto found = state.Pairs.find(key);
				ENGINE_CORE_VERIFY(found != state.Pairs.end(), "PhysicsSystem: an owner's pair does not exist (PairsByOwner and Pairs out of step)");
				// The body's pairs: a collider pair is its collider's (M20), not the body's.
				if (found == state.Pairs.end() || !found->second.Active || key.IsColliderPair())
					continue;
				const PhysicsPair& pair = found->second;
				const bool low = key.Low == report.Owner;
				report.Contacts.push_back(PhysicsContactInfo{ .Other = low ? key.High : key.Low,
					.Collider = low ? pair.LowCollider : pair.HighCollider,
					.OtherCollider = low ? pair.HighCollider : pair.LowCollider,
					.IsTrigger = key.Kind == PhysicsPairKind::Trigger,
					.SinceTick = pair.SinceTick });
			}
		}
		std::sort(report.Contacts.begin(), report.Contacts.end(), [](const PhysicsContactInfo& a, const PhysicsContactInfo& b)
		{
			return std::tie(a.Other, a.IsTrigger) < std::tie(b.Other, b.IsTrigger);
		});
		return report;
	}

	std::span<const PhysicsDiagnostic> PhysicsSystem::GetDiagnostics() const
	{
		return m_State->Diagnostics;
	}

	const PhysicsCompositionStats& PhysicsSystem::GetCompositionStats() const
	{
		return m_State->CompositionStats;
	}

	PhysicsSystemStats PhysicsSystem::GetStats() const
	{
		const State& state = *m_State;
		const PhysicsWorldStats world = state.World->GetStats();
		PhysicsSystemStats stats;
		stats.BodyCount = world.BodyCount;
		stats.ActiveBodyCount = world.ActiveBodyCount;
		stats.CharacterCount = static_cast<uint32_t>(state.Characters.size());
		stats.ContactPairCount = static_cast<uint32_t>(std::count_if(state.Pairs.begin(), state.Pairs.end(), [](const auto& pair)
		{
			return pair.second.Active && !pair.first.IsColliderPair();
		}));
		return stats;
	}

	void PhysicsSystem::State::AppendBodiesPart(UUID owner, PhysicsStateSink& sink) const
	{
		// The owner's bodies in BodyOrigins order: one walk of its entries (the map orders them by origin) rather than a
		// lookup each; under a Pose sink, no velocity or sleep read (the W71.2 review).
		for (auto found = BodiesByOwner.lower_bound({ owner, Utils::BodyOrigins.front() });
			found != BodiesByOwner.end() && found->first.first == owner && found->first.second <= Utils::BodyOrigins.back(); ++found)
		{
			const PhysicsBodyEntry* entry = FindBody(found->second);
			if (entry == nullptr)
				continue;
			const PhysicsPose pose = World->GetPose(entry->Handle);
			sink.Owner(owner);
			sink.PoseVector(pose.Position);
			sink.PoseQuat(pose.Rotation);
			if (sink.WritesState())
			{
				sink.StateVector(World->GetLinearVelocity(entry->Handle));
				sink.StateVector(World->GetAngularVelocity(entry->Handle));
				sink.StateByte(World->IsSleeping(entry->Handle) ? 1 : 0);
			}
		}
		if (const auto character = Characters.find(owner); character != Characters.end())
		{
			const CharacterController& controller = *character->second.Controller;
			const PhysicsPose pose = controller.GetPose();
			sink.Owner(owner);
			sink.PoseVector(pose.Position);
			sink.PoseQuat(pose.Rotation);
			if (sink.WritesState())
			{
				sink.StateVector(controller.GetVelocity());
				sink.StateVector(glm::vec3(0.0f));
				sink.StateByte(0);
				// M55: every character's air momentum, after its sleeping byte (zero but after a ride's take-off).
				sink.StateVector(controller.GetRide().AirMomentum);
			}
		}
	}

	void PhysicsSystem::AppendStateHash(XXH64Hasher& hasher) const
	{
		const State& state = *m_State;
		// M37: kept joint frames (M69: or a kept path, fixed points or phase) outlive their bodies while an entity is disabled,
		// so they alone keep the block; M44: kept wheel frames too; M49: and foliage bodies, so a scene without Foliage hashes as
		// before; M70: and ropes in force, so a scene without ropes hashes as before.
		if (state.Bodies.empty() && state.Characters.empty() && !state.HasKeptJointFrames() && !state.HasKeptVehicleFrames() && state.FoliageBodies.empty()
			&& !state.HasRopesInForce())
			return;

		// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3B): every part per owner through the
		// world hash's sink, so these bytes are the per-owner appenders' that an entity's fingerprint reads too.
		const Scene& scene = *state.Specification.RuntimeScene;
		std::vector<std::byte> bytes;
		PhysicsStateSink sink(PhysicsStateSinkMode::WorldHash, bytes);
		// M43: the owners of bodies and characters in canonical order (the live ones, as the canonical order holds them).
		std::vector<UUID> ids;
		for (const auto& [key, handle] : state.BodiesByOwner)
		{
			static_cast<void>(handle);
			ids.push_back(key.first);
		}
		for (const auto& [owner, character] : state.Characters)
		{
			static_cast<void>(character);
			ids.push_back(owner);
		}
		std::vector<entt::entity> owners;
		state.CollectOwnerHandles(ids, owners);
		for (const entt::entity handle : owners)
			state.AppendBodiesPart(scene.GetRegistry().get<IDComponent>(handle).ID, sink);
		// M37: the joint part, after the bodies and characters; M44: the vehicle part after it; M49: the foliage part last.
		state.AppendJointHash(sink);
		state.AppendVehicleHash(sink);
		state.AppendFoliageHash(sink);
		// M70: the rope part after the foliage part (PhysicsSystemRopes.cpp), through the sink since the landing.
		state.AppendRopeHash(sink);
		hasher.Update(bytes);
	}

	void PhysicsSystem::AppendEntityState(UUID entity, FingerprintBody body, std::vector<std::byte>& bytes) const
	{
		if (body == FingerprintBody::None)
			return;
		const State& state = *m_State;
		PhysicsStateSink sink(GetFingerprintSinkMode(body), bytes);
		// The entity's parts in the world hash's part order.
		state.AppendBodiesPart(entity, sink);
		state.AppendJointPart(entity, sink);
		state.AppendVehiclePart(entity, sink);
		state.AppendWheelPosePart(entity, sink);
		state.AppendFoliagePart(entity, sink);
		state.AppendRopePart(entity, sink); // M70
	}

	PhysicsEventOrderKey GetPhysicsEventOrderKey(const PhysicsEvent& event)
	{
		const UUID selfBody = event.SelfBody.IsValid() ? event.SelfBody : event.Self;
		const bool selfIsLow = selfBody < event.Other;
		return PhysicsEventOrderKey{ .Low = selfIsLow ? selfBody : event.Other,
			.High = selfIsLow ? event.Other : selfBody,
			.Type = event.Type,
			.Collider = event.IsColliderEvent() ? event.Self : UUID() };
	}

	std::string_view PhysicsCompositionCauseToString(PhysicsCompositionCause cause)
	{
		switch (cause)
		{
			case PhysicsCompositionCause::None:       return "None";
			case PhysicsCompositionCause::Setup:      return "Setup";
			case PhysicsCompositionCause::Written:    return "Written";
			case PhysicsCompositionCause::Added:      return "Added";
			case PhysicsCompositionCause::Removed:    return "Removed";
			case PhysicsCompositionCause::Enabled:    return "Enabled";
			case PhysicsCompositionCause::Disabled:   return "Disabled";
			case PhysicsCompositionCause::Moved:      return "Moved";
			case PhysicsCompositionCause::Destroyed:  return "Destroyed";
			case PhysicsCompositionCause::Everything: return "Everything";
		}

		ENGINE_CORE_ASSERT(false, "Unknown PhysicsCompositionCause {}", std::to_underlying(cause));
		return "Unknown";
	}

	std::string_view PhysicsEventTypeToString(PhysicsEventType type)
	{
		switch (type)
		{
			case PhysicsEventType::CollisionEnter: return "CollisionEnter";
			case PhysicsEventType::CollisionExit:  return "CollisionExit";
			case PhysicsEventType::TriggerEnter:   return "TriggerEnter";
			case PhysicsEventType::TriggerExit:    return "TriggerExit";
		}

		ENGINE_CORE_ASSERT(false, "Unknown PhysicsEventType {}", std::to_underlying(type));
		return "Unknown";
	}

}
