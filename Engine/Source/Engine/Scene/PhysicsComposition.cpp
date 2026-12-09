#include "EnginePCH.h"
#include "Engine/Scene/PhysicsComposition.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/FoliageData.h"
#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Asset/MeshData.h"
#include "Engine/Asset/TerrainGeometry.h"
#include "Engine/Asset/TerrainLayers.h"
#include "Engine/Asset/TextureData.h"
#include "Engine/Core/Assert.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Profiler.h"
#include "Engine/Reflection/ComponentInfo.h"
#include "Engine/Reflection/FuzzySuggest.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/Components/BoxColliderComponent.h"
#include "Engine/Scene/Components/CapsuleColliderComponent.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/DisabledTag.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/MeshColliderComponent.h"
#include "Engine/Scene/Components/MeshRendererComponent.h"
#include "Engine/Scene/Components/RelationshipComponent.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
#include "Engine/Scene/Components/SphereColliderComponent.h"
#include "Engine/Scene/Components/TerrainColliderComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Private/EntityDocument.h"
#include "Engine/Scene/Private/PhysicsBodySettings.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"

#include <glm/gtc/matrix_transform.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <format>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <variant>

// The composition rules of PhysicsComposition.h in one canonical walk (parents before children, Architecture §5.1): every
// entity inherits from its parent what the rules need (its nearest RigidBody or CharacterController, the layer implicit
// bodies take, the owner of an implicit static compound, whether an ancestor moves), so each plan is complete when its
// owner is visited and gathered colliders are appended in canonical order. Shapes are described relative to their owner:
// the owner's world scale (TransformSystem::GetWorldScale), then the local matrices below the owner down to each collider,
// so a description does not depend on where the owner is.

namespace Engine {

	namespace {

		// What the walk carries from an entity to its children.
		struct CompositionEntity
		{
			// The nearest entity at or above with a RigidBody or a CharacterController; invalid for none.
			UUID Carrier{};
			bool CarrierIsCharacter = false;
			// The layer of the nearest RigidBody at or above (implicit bodies take it); 0 without one.
			uint32_t InheritedLayer = 0;
			// Without a carrier: the topmost entity at or above with solid colliders, the owner of their implicit static body.
			UUID ImplicitStaticOwner{};
			// A strict ancestor owns a Kinematic or Dynamic RigidBody or a CharacterController (it moves on its own).
			bool MovingAncestor = false;
			// The entity itself owns a Kinematic or Dynamic RigidBody or a CharacterController.
			bool Moving = false;
		};

		// The walk's lookups (output order comes from the canonical walk): what each visited entity carries to its children,
		// each body owner's RigidBody or implicit static plan, and the RigidBody plans to finish once their colliders are known.
		struct CompositionWalk
		{
			std::unordered_map<UUID, CompositionEntity> Entities{};
			std::unordered_map<UUID, size_t> SolidPlans{};
			std::vector<size_t> RigidBodyPlans{};
		};

	}

	struct PhysicsMeshShapeCache::State
	{
		std::map<PhysicsShapeKey, Ref<const PhysicsShape>> Entries;
	};

	namespace Utils {

		// The entity's collider components in BuiltinComponents order (§9.2: the order of sub-shape user data).
		static void AppendOwnColliders(ConstEntity entity, std::vector<PhysicsColliderPlan>& colliders)
		{
			const UUID id = entity.GetUUID();
			if (const BoxColliderComponent* box = entity.TryGetComponent<BoxColliderComponent>())
				colliders.push_back(PhysicsColliderPlan{ .Entity = id, .Type = PhysicsColliderType::Box, .IsTrigger = box->IsTrigger });
			if (const SphereColliderComponent* sphere = entity.TryGetComponent<SphereColliderComponent>())
				colliders.push_back(PhysicsColliderPlan{ .Entity = id, .Type = PhysicsColliderType::Sphere, .IsTrigger = sphere->IsTrigger });
			if (const CapsuleColliderComponent* capsule = entity.TryGetComponent<CapsuleColliderComponent>())
				colliders.push_back(PhysicsColliderPlan{ .Entity = id, .Type = PhysicsColliderType::Capsule, .IsTrigger = capsule->IsTrigger });
			if (const MeshColliderComponent* mesh = entity.TryGetComponent<MeshColliderComponent>())
				colliders.push_back(PhysicsColliderPlan{ .Entity = id, .Type = PhysicsColliderType::Mesh, .IsTrigger = mesh->IsTrigger });
			// M26 (decision 21): a TerrainCollider is solid, and makes nothing while its Terrain has no Heightfield.
			const TerrainComponent* terrain = entity.TryGetComponent<TerrainComponent>();
			if (entity.HasComponent<TerrainColliderComponent>() && terrain != nullptr && terrain->Heightfield.IsValid())
				colliders.push_back(PhysicsColliderPlan{ .Entity = id, .Type = PhysicsColliderType::Terrain, .IsTrigger = false });
		}

		// "'Name' (<uuid>)", how diagnostics name an entity.
		static std::string DescribeEntity(ConstEntity entity)
		{
			return std::format("'{}' ({})", entity.GetName(), entity.GetUUID());
		}

		static PhysicsDiagnostic MakeDiagnostic(std::string_view code, DiagnosticSeverity severity, UUID entity, std::string_view component,
			std::string_view field, std::string message, std::string hint)
		{
			PhysicsDiagnostic diagnostic;
			diagnostic.Code = std::string(code);
			diagnostic.Severity = severity;
			diagnostic.Entity = entity;
			diagnostic.Component = std::string(component);
			diagnostic.Field = std::string(field);
			diagnostic.Message = std::move(message);
			diagnostic.Hint = std::move(hint);
			return diagnostic;
		}

		// The layer named `name`, or layer 0 with PHYSICS_UNKNOWN_LAYER on `entity`'s `component`.
		static uint32_t ResolveLayer(const PhysicsLayerTable& layers, ConstEntity entity, std::string_view component, const std::string& name,
			std::vector<PhysicsDiagnostic>& diagnostics)
		{
			if (const std::optional<uint32_t> index = layers.FindLayer(name); index.has_value())
				return *index;

			const std::vector<std::string> suggestions = FuzzySuggest(name, layers.GetNames());
			std::string hint = MakeDidYouMeanHint(suggestions);
			if (hint.empty())
				hint = "declare the layer in the project's physics settings (PhysicsSettings.Layers), or use one of its layers";
			diagnostics.push_back(MakeDiagnostic(PhysicsUnknownLayerCode, DiagnosticSeverity::Error, entity.GetUUID(), component, "Layer",
				std::format("the {} of {} names the layer '{}', which the project's physics settings do not declare; it uses layer '{}'", component,
					DescribeEntity(entity), name, DefaultPhysicsLayerName),
				std::move(hint)));
			return 0;
		}

		// Whether the three components have the same magnitude, up to the rounding of a scale read back from a rotated world
		// matrix (TransformSystem::GetWorldScale takes column lengths).
		static bool IsUniformScale(const glm::vec3& scale)
		{
			constexpr float RelativeTolerance = 1.0e-5f;
			const glm::vec3 magnitude = glm::abs(scale);
			const float largest = std::max({ magnitude.x, magnitude.y, magnitude.z });
			const float smallest = std::min({ magnitude.x, magnitude.y, magnitude.z });
			return largest - smallest <= largest * RelativeTolerance;
		}

		// The checks of a RigidBody plan once its colliders are known (see ComposePhysicsBodies).
		static void FinishRigidBodyPlan(const Scene& scene, PhysicsBodyPlan& plan, std::vector<PhysicsDiagnostic>& diagnostics,
			const std::unordered_map<UUID, CompositionEntity>& entities)
		{
			if (plan.Colliders.empty())
			{
				plan.IsCreatable = false;
				return;
			}

			const ConstEntity owner = scene.FindEntityByID(plan.Owner);
			const RigidBodyComponent& body = owner.GetComponent<RigidBodyComponent>();
			const auto triggers = static_cast<size_t>(std::count_if(plan.Colliders.begin(), plan.Colliders.end(), [](const PhysicsColliderPlan& collider)
			{
				return collider.IsTrigger;
			}));
			if (triggers != 0 && triggers != plan.Colliders.size())
			{
				diagnostics.push_back(MakeDiagnostic(PhysicsMixedTriggerCode, DiagnosticSeverity::Error, plan.Owner, "", "IsTrigger",
					std::format("the {} colliders of the body of {} disagree on IsTrigger ({} triggers, {} solid); the body is not created",
						plan.Colliders.size(), DescribeEntity(owner), triggers, plan.Colliders.size() - triggers),
					"make every collider of the body a trigger or none of them; a trigger on a child entity without a RigidBody gets a sensor body "
					"of its own"));
				plan.IsCreatable = false;
				return;
			}

			plan.IsSensor = triggers != 0;
			if (plan.IsSensor && body.Type == BodyType::Dynamic)
			{
				diagnostics.push_back(MakeDiagnostic(PhysicsDynamicTriggerCode, DiagnosticSeverity::Error, plan.Owner, "RigidBody", "Type",
					std::format("the RigidBody of {} is Dynamic but its colliders are triggers, and a trigger cannot be simulated; the body is not "
								"created",
						DescribeEntity(owner)),
					"set RigidBody.Type to Kinematic or Static, or clear IsTrigger on its colliders"));
				plan.IsCreatable = false;
			}
			if (plan.IsSensor && body.Type == BodyType::Static)
				plan.MotionType = PhysicsMotionType::Kinematic; // §9.2: triggers are Kinematic and kept active

			if (body.Type != BodyType::Dynamic)
				return;

			for (const PhysicsColliderPlan& collider : plan.Colliders)
			{
				const ConstEntity entity = scene.FindEntityByID(collider.Entity);
				if (collider.Type == PhysicsColliderType::Terrain)
				{
					// M26 (decision 21): a height field is never convex.
					diagnostics.push_back(MakeDiagnostic(PhysicsNonconvexDynamicCode, DiagnosticSeverity::Error, collider.Entity, "TerrainCollider", "",
						std::format("the TerrainCollider of {} is a height field, which the Dynamic body of {} cannot use; the body is not created",
							DescribeEntity(entity), DescribeEntity(owner)),
						"make the RigidBody Static or Kinematic, or move the terrain out from under the Dynamic body"));
					plan.IsCreatable = false;
					continue;
				}
				if (collider.Type != PhysicsColliderType::Mesh)
					continue;
				if (entity.GetComponent<MeshColliderComponent>().Convex)
					continue;
				diagnostics.push_back(MakeDiagnostic(PhysicsNonconvexDynamicCode, DiagnosticSeverity::Error, collider.Entity, "MeshCollider", "Convex",
					std::format("the MeshCollider of {} is not convex, which the Dynamic body of {} cannot use; the body is not created",
						DescribeEntity(entity), DescribeEntity(owner)),
					"set MeshCollider.Convex to true, or make the RigidBody Static or Kinematic"));
				plan.IsCreatable = false;
			}
			if (GetRigidBodyDofs(body) == PhysicsDofs::None)
			{
				diagnostics.push_back(MakeDiagnostic(PhysicsAllDofsLockedCode, DiagnosticSeverity::Error, plan.Owner, "RigidBody", "LockRotation",
					std::format("the Dynamic RigidBody of {} locks every translation and rotation axis, so it cannot move; the body is not created",
						DescribeEntity(owner)),
					"unlock at least one axis of LockTranslation or LockRotation, or make the body Kinematic or Static"));
				plan.IsCreatable = false;
			}
			const auto ownerInfo = entities.find(plan.Owner);
			ENGINE_CORE_VERIFY(ownerInfo != entities.end(), "PhysicsComposition: the owner of a RigidBody plan was not visited");
			if (ownerInfo != entities.end() && ownerInfo->second.MovingAncestor)
			{
				diagnostics.push_back(MakeDiagnostic(PhysicsDynamicUnderMovingParentCode, DiagnosticSeverity::Warning, plan.Owner, "RigidBody", "Type",
					std::format("the Dynamic body of {} is below an entity that moves on its own; it simulates in world space and does not follow "
								"its parent",
						DescribeEntity(owner)),
					"move the entity out from under the moving body, or make it Kinematic to have it carried"));
			}
		}

		// PHYSICS_NONUNIFORM_SCALE for each entity with a sphere or capsule collider in a body under a non-uniform world scale.
		static void CheckColliderScales(const Scene& scene, const std::vector<PhysicsBodyPlan>& bodies, std::vector<PhysicsDiagnostic>& diagnostics)
		{
			std::map<UUID, PhysicsColliderType> reported;
			for (const PhysicsBodyPlan& plan : bodies)
			{
				for (const PhysicsColliderPlan& collider : plan.Colliders)
				{
					if (collider.Type != PhysicsColliderType::Sphere && collider.Type != PhysicsColliderType::Capsule)
						continue;
					if (reported.contains(collider.Entity))
						continue;
					const ConstEntity entity = scene.FindEntityByID(collider.Entity);
					const glm::vec3 scale = TransformSystem::GetWorldScale(entity);
					if (IsUniformScale(scale))
						continue;
					reported.emplace(collider.Entity, collider.Type);
					const std::string_view component = GetColliderComponentName(collider.Type);
					diagnostics.push_back(MakeDiagnostic(PhysicsNonuniformScaleCode, DiagnosticSeverity::Warning, collider.Entity, component, "",
						std::format("the {} of {} is under the non-uniform world scale ({}, {}, {}); it uses the largest axis", component,
							DescribeEntity(entity), scale.x, scale.y, scale.z),
						"give the entity and its ancestors a uniform scale, or use a BoxCollider or MeshCollider"));
				}
			}
		}

		// Marks the creatable bodies beyond `maxBodies` (canonical order) as refused, with one diagnostic per refused owner
		// (§9.1: every refused entity gets one; an owner's two bodies are adjacent in the list).
		static void ApplyBodyLimit(const Scene& scene, std::vector<PhysicsBodyPlan>& bodies, uint32_t maxBodies, std::vector<PhysicsDiagnostic>& diagnostics)
		{
			uint32_t creatable = 0;
			UUID reported{};
			for (PhysicsBodyPlan& plan : bodies)
			{
				if (!plan.IsCreatable)
					continue;
				if (creatable < maxBodies)
				{
					++creatable;
					continue;
				}
				plan.IsCreatable = false;
				if (plan.Owner == reported)
					continue;
				reported = plan.Owner;
				PhysicsDiagnostic diagnostic = MakeDiagnostic(PhysicsLimitExceededCode, DiagnosticSeverity::Error, plan.Owner, "", "",
					std::format("the {} of {} is not created: the scene makes more than {} physics bodies, the most a world holds, and the bodies "
								"beyond them in canonical order are refused",
						plan.Origin == PhysicsBodyOrigin::Character ? "character" : "body", DescribeEntity(scene.FindEntityByID(plan.Owner)), maxBodies),
					"merge colliders into compounds (one RigidBody on a parent gathers its collider-only children) or remove bodies");
				diagnostic.Subject = "bodies";
				diagnostics.push_back(std::move(diagnostic));
			}
		}

		// The location of an error about `entity` (DescribePhysicsBodyShape's errors name the collider entity at fault).
		static ErrorLocation AtEntity(UUID entity)
		{
			ErrorLocation location;
			location.Entity = entity;
			return location;
		}

		static std::unexpected<Error> MakeShapeError(UUID entity, std::string message)
		{
			return std::unexpected(Error(ErrorCode::Validation, std::format("{}: {}", PhysicsInvalidShapeCode, std::move(message))).WithLocation(AtEntity(entity)));
		}

		// The product of the local matrices from the owner's child down to `entity` (the identity for the owner itself); nullopt
		// when `entity` is not `owner` or one of its descendants.
		static std::optional<glm::mat4> GetMatrixBelowOwner(ConstEntity owner, ConstEntity entity)
		{
			std::vector<ConstEntity> chain;
			ConstEntity current = entity;
			while (current.IsValid() && current != owner)
			{
				chain.push_back(current);
				current = current.GetParent();
			}
			if (!current.IsValid())
				return std::nullopt;

			glm::mat4 matrix(1.0f);
			for (auto link = chain.rbegin(); link != chain.rend(); ++link)
				matrix = matrix * TransformSystem::ComputeLocalMatrix(link->GetComponent<TransformComponent>());
			return matrix;
		}

		// A collider's placement in its body as translation, rotation and scale along the collider's axes (the lengths of the
		// matrix's columns). The rotation is TransformSystem::DecomposeMatrix's of the matrix with unit columns: its minimum
		// scale is for one Transform, and the scales of nested entities multiply below it (0.01 under 0.01), which is valid
		// content; whether a shape takes a tiny scale is PhysicsShape::Create's question (Shape::IsValidScale).
		static Result<TransformDecomposition> DecomposePlacement(const glm::mat4& placement)
		{
			glm::mat4 unit = placement;
			glm::vec3 lengths(1.0f);
			for (glm::length_t axis = 0; axis < 3; ++axis)
			{
				lengths[axis] = glm::length(glm::vec3(placement[axis]));
				if (!std::isfinite(lengths[axis]) || lengths[axis] <= 0.0f)
					return MakeError(ErrorCode::InvalidArgument, "axis {} of the placement has the scale {}", axis, lengths[axis]);
				unit[axis] = glm::vec4(glm::vec3(placement[axis]) / lengths[axis], 0.0f);
			}
			ENGINE_TRY_ASSIGN(TransformDecomposition decomposed, TransformSystem::DecomposeMatrix(unit));
			// A mirroring placement comes back as a negative X scale.
			decomposed.Scale = glm::vec3(std::copysign(lengths.x, decomposed.Scale.x), lengths.y, lengths.z);
			return decomposed;
		}

		// A collider's frame within its entity from its Offset and Rotation.
		static glm::mat4 MakeColliderLocalMatrix(const glm::vec3& offset, const glm::quat& rotation)
		{
			glm::mat4 matrix = glm::mat4_cast(rotation);
			matrix[3] = glm::vec4(offset, 1.0f);
			return matrix;
		}

		// The collider's frame within the entity: its Offset, then its Rotation (spheres have none; meshes and terrains are in
		// entity space).
		static glm::mat4 GetColliderLocalMatrix(ConstEntity entity, PhysicsColliderType type)
		{
			glm::vec3 offset(0.0f);
			glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
			switch (type)
			{
				case PhysicsColliderType::Box:
				{
					const BoxColliderComponent& box = entity.GetComponent<BoxColliderComponent>();
					offset = box.Offset;
					rotation = box.Rotation;
					break;
				}
				case PhysicsColliderType::Sphere:
					offset = entity.GetComponent<SphereColliderComponent>().Offset;
					break;
				case PhysicsColliderType::Capsule:
				{
					const CapsuleColliderComponent& capsule = entity.GetComponent<CapsuleColliderComponent>();
					offset = capsule.Offset;
					rotation = capsule.Rotation;
					break;
				}
				case PhysicsColliderType::Mesh:
				case PhysicsColliderType::Terrain:
					break;
			}
			return MakeColliderLocalMatrix(offset, rotation);
		}

		// The world scale an entity of an island document would have (TransformSystem::GetWorldScale): the lengths of its
		// world matrix's axes, each negated once per negative local component on its chain (`mirror`, the parity).
		static glm::vec3 GetMirroredScale(const glm::mat4& world, const glm::bvec3& mirror)
		{
			glm::vec3 scale(glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])), glm::length(glm::vec3(world[2])));
			for (glm::length_t axis = 0; axis < 3; ++axis)
			{
				if (mirror[axis])
					scale[axis] = -scale[axis];
			}
			return scale;
		}

		// The mesh a MeshCollider uses: its own, else the entity's MeshRenderer mesh; null when neither is set.
		static AssetHandle ResolveColliderMesh(ConstEntity entity)
		{
			const MeshColliderComponent& collider = entity.GetComponent<MeshColliderComponent>();
			if (collider.Mesh.IsValid())
				return collider.Mesh.GetHandle();
			if (const MeshRendererComponent* renderer = entity.TryGetComponent<MeshRendererComponent>())
				return renderer->Mesh.GetHandle();
			return AssetHandle();
		}

		// The vertex positions of `mesh`.
		static std::vector<glm::vec3> GetMeshPositions(const MeshData& mesh)
		{
			std::vector<glm::vec3> positions;
			positions.reserve(mesh.Vertices.size());
			for (const MeshVertex& vertex : mesh.Vertices)
				positions.push_back(vertex.Position);
			return positions;
		}

		// A mesh's collider geometry: its convex hull or its triangles.
		static PhysicsShapeGeometry MakeMeshGeometry(const MeshData& mesh, bool convex)
		{
			if (convex)
				return ConvexHullShapeGeometry{ .Points = GetMeshPositions(mesh) };
			return MeshShapeGeometry{ .Vertices = GetMeshPositions(mesh), .Indices = mesh.Indices };
		}

		// The splat maps a terrain's cell layers read (M54, decision 3H), in layer-bank order.
		static std::array<AssetHandle, 2> GetTerrainSplatHandles(const TerrainComponent& terrain)
		{
			return { terrain.SplatMap.GetHandle(), terrain.SplatMap2.GetHandle() };
		}

		// The cell layers a terrain's height field holds: its layer count when a layer names a surface (M54, decision 3H), so a
		// terrain without one builds the field it always did; 0 otherwise.
		static uint32_t GetTerrainCellLayerCount(const TerrainComponent& terrain)
		{
			return HasNamedTerrainLayer(terrain) ? static_cast<uint32_t>(std::min<size_t>(terrain.Layers.size(), MaxTerrainLayers)) : 0;
		}

		// The height field of `terrain` over the validated `heightfield` (Asset/TerrainGeometry.h's layout: each sample's local
		// height, cells of Size / (Resolution - 1), the heightfield's holes) and, when a layer names a surface, the cells'
		// layers from the splat maps (null: weighs nothing). Pure: M65's preparations build it on jobs (decision 3E).
		static HeightFieldShapeGeometry BuildTerrainGeometry(const TerrainComponent& terrain, const HeightfieldData& heightfield, const TextureData* splat,
			const TextureData* splat2)
		{
			const TerrainExtent extent{ .Size = terrain.Size, .HeightScale = terrain.HeightScale };
			const uint32_t resolution = heightfield.Resolution;
			HeightFieldShapeGeometry field;
			field.SampleCount = resolution;
			field.CellSize = terrain.Size / static_cast<float>(resolution - 1);
			field.Heights.reserve(static_cast<size_t>(resolution) * resolution);
			for (uint32_t z = 0; z < resolution; ++z)
			{
				for (uint32_t x = 0; x < resolution; ++x)
					field.Heights.push_back(GetTerrainSamplePosition(heightfield, extent, x, z).y);
			}
			field.Holes = heightfield.Holes;
			if (const uint32_t layerCount = GetTerrainCellLayerCount(terrain); layerCount > 0)
			{
				TerrainSplatMaps maps;
				AddTerrainSplatMap(maps, 0, splat);
				AddTerrainSplatMap(maps, 1, splat2);
				field.CellLayers = ComputeTerrainCellLayers(maps, layerCount, resolution);
			}
			return field;
		}

		// The cache's key of a mesh collider's shape.
		static PhysicsShapeKey MakeMeshShapeKey(AssetHandle mesh, uint64_t version, bool convex, const glm::vec3& scale)
		{
			return PhysicsShapeKey{ .Type = PhysicsColliderType::Mesh,
				.Asset = mesh,
				.Version = version,
				.Convex = convex,
				.ScaleBits = { std::bit_cast<uint32_t>(scale.x), std::bit_cast<uint32_t>(scale.y), std::bit_cast<uint32_t>(scale.z) } };
		}

		// The cache's key of a terrain collider's height field (M65, decision 3E): what BuildTerrainGeometry reads besides the
		// assets' contents, which their versions stand for.
		static PhysicsShapeKey MakeTerrainShapeKey(const TerrainComponent& terrain, uint64_t version, uint32_t layerCount, const std::array<AssetHandle, 2>& splats,
			const std::array<uint64_t, 2>& splatVersions, const glm::vec3& scale)
		{
			return PhysicsShapeKey{ .Type = PhysicsColliderType::Terrain,
				.Asset = terrain.Heightfield.GetHandle(),
				.Version = version,
				.Convex = false,
				.SizeBits = { std::bit_cast<uint32_t>(terrain.Size.x), std::bit_cast<uint32_t>(terrain.Size.y) },
				.HeightScaleBits = std::bit_cast<uint32_t>(terrain.HeightScale),
				.LayerCount = layerCount,
				.SplatMaps = layerCount > 0 ? splats : std::array<AssetHandle, 2>{},
				.SplatVersions = layerCount > 0 ? splatVersions : std::array<uint64_t, 2>{},
				.ScaleBits = { std::bit_cast<uint32_t>(scale.x), std::bit_cast<uint32_t>(scale.y), std::bit_cast<uint32_t>(scale.z) } };
		}

		// The cache's shape of one collider: `geometry` at `scale`, at the body's origin.
		static Result<Ref<const PhysicsShape>> CreateSingleColliderShape(PhysicsShapeGeometry geometry, const glm::vec3& scale)
		{
			BodyShapeDescription description;
			description.Colliders.push_back(ColliderShapeDescription{ .Geometry = std::move(geometry), .Scale = scale });
			return PhysicsShape::Create(description);
		}

		// M26 (Docs/Decisions/0037-m26-contract.md decision 21): the height field of `entity`'s TerrainCollider, from its
		// Terrain's Heightfield laid out by Asset/TerrainGeometry.h, the rule the drawing and the queries share: each sample's
		// local height (GetTerrainSamplePosition) and cells of Size / (Resolution - 1). M54 (Docs/Decisions/
		// 0074-m54-terrain-for-islands.md decision 3C): the heightfield's holes as the field's. PHYSICS_INVALID_SHAPE located at
		// the entity without an asset manager or when the heightfield does not load as one (the shape's creation refuses a
		// field whose every triangle is a hole the same way); the composition makes no terrain collider without a Heightfield.
		static Result<HeightFieldShapeGeometry> MakeTerrainGeometry(ConstEntity entity, AssetManager* assets)
		{
			const TerrainComponent& terrain = entity.GetComponent<TerrainComponent>();
			const AssetHandle handle = terrain.Heightfield.GetHandle();
			if (assets == nullptr)
			{
				return MakeShapeError(entity.GetUUID(),
					std::format("the TerrainCollider of {} cannot load its Terrain's heightfield {} without an asset manager", DescribeEntity(entity), handle));
			}
			const Result<AssetRef<Asset>> loaded = assets->Load(handle);
			if (!loaded)
			{
				return MakeShapeError(entity.GetUUID(),
					std::format("the TerrainCollider of {} has no height field: its Terrain's heightfield {} does not load: {}", DescribeEntity(entity),
						assets->GetReferencePath(handle), loaded.error().GetMessageText()));
			}
			const AssetRef<HeightfieldData> heightfield = AssetCast<HeightfieldData>(*loaded);
			if (heightfield == nullptr || !ValidateHeightfieldData(*heightfield).has_value())
			{
				return MakeShapeError(entity.GetUUID(),
					std::format("the TerrainCollider of {} has no height field: its Terrain's heightfield {} is not a heightfield", DescribeEntity(entity),
						assets->GetReferencePath(handle)));
			}
			// M54 (decision 3H): a splat map that does not load weighs nothing; one that is not raw gives no layers.
			std::array<AssetRef<TextureData>, 2> splats{};
			if (HasNamedTerrainLayer(terrain))
			{
				const std::array<AssetHandle, 2> handles = GetTerrainSplatHandles(terrain);
				for (size_t index = 0; index < handles.size(); ++index)
				{
					const Result<AssetRef<Asset>> splat = handles[index].IsValid() ? assets->Load(handles[index]) : Result<AssetRef<Asset>>(nullptr);
					splats[index] = splat.has_value() ? AssetCast<TextureData>(*splat) : nullptr;
				}
			}
			return BuildTerrainGeometry(terrain, *heightfield, splats[0].get(), splats[1].get());
		}

		// Visits `id` in the canonical walk (ComposePhysicsBodies' rules): its plans appended to `composition`, what it carries
		// recorded in `walk`. `unitRoot` (M65): the root of a unit, walked as a root of the scene is.
		static void ComposeEntity(const Scene& scene, const PhysicsLayerTable& layers, UUID id, bool unitRoot, CompositionWalk& walk,
			PhysicsComposition& composition)
		{
			std::unordered_map<UUID, CompositionEntity>& entities = walk.Entities;
			const ConstEntity entity = scene.FindEntityByID(id);
			const ConstEntity parent = entity.GetParent();
			// M65: a unit's root starts from the walk's first state, as a root of the scene does (no ancestor carries anything).
			const auto parentInfo = parent.IsValid() && !unitRoot ? entities.find(parent.GetUUID()) : entities.end();
			// A disabled entity and its subtree make nothing (§5.2); its children find no parent entry and skip too.
			if (entity.HasComponent<DisabledTag>() || (parent.IsValid() && !unitRoot && parentInfo == entities.end()))
				return;

			CompositionEntity info;
			if (parentInfo != entities.end())
			{
				info = parentInfo->second;
				info.MovingAncestor = parentInfo->second.MovingAncestor || parentInfo->second.Moving;
				info.Moving = false;
			}

			std::vector<PhysicsColliderPlan> colliders;
			Utils::AppendOwnColliders(entity, colliders);
			const bool hasSolid = std::any_of(colliders.begin(), colliders.end(), [](const PhysicsColliderPlan& collider)
			{
				return !collider.IsTrigger;
			});
			const RigidBodyComponent* rigidBody = entity.TryGetComponent<RigidBodyComponent>();
			const CharacterControllerComponent* character = rigidBody == nullptr ? entity.TryGetComponent<CharacterControllerComponent>() : nullptr;

			if (rigidBody != nullptr)
			{
				info.Carrier = id;
				info.CarrierIsCharacter = false;
				info.Moving = rigidBody->Type != BodyType::Static;
				info.InheritedLayer = Utils::ResolveLayer(layers, entity, "RigidBody", rigidBody->Layer, composition.Diagnostics);

				PhysicsBodyPlan plan;
				plan.Owner = id;
				plan.Origin = PhysicsBodyOrigin::RigidBody;
				plan.MotionType = Utils::ToPhysicsMotionType(rigidBody->Type);
				plan.Layer = info.InheritedLayer;
				plan.CollisionGroup = id;
				plan.Colliders = colliders; // its own colliders, triggers included (they must agree)
				walk.SolidPlans.emplace(id, composition.Bodies.size());
				walk.RigidBodyPlans.push_back(composition.Bodies.size());
				composition.Bodies.push_back(std::move(plan));
			}
			else if (character != nullptr)
			{
				info.Carrier = id;
				info.CarrierIsCharacter = true;
				info.Moving = true;

				PhysicsBodyPlan plan;
				plan.Owner = id;
				plan.Origin = PhysicsBodyOrigin::Character;
				plan.MotionType = PhysicsMotionType::Kinematic;
				plan.Layer = Utils::ResolveLayer(layers, entity, "CharacterController", character->Layer, composition.Diagnostics);
				plan.CollisionGroup = id;
				composition.Bodies.push_back(std::move(plan));
			}

			// Solid colliders of an entity without its own RigidBody.
			if (rigidBody == nullptr && hasSolid)
			{
				// The plan index of `owner`, which an ancestor (or this entity) registered before its descendants are visited.
				const auto findPlan = [&walk](UUID owner) -> std::optional<size_t>
				{
					const auto found = walk.SolidPlans.find(owner);
					ENGINE_CORE_VERIFY(found != walk.SolidPlans.end(), "PhysicsComposition: a collider's body owner has no plan");
					return found != walk.SolidPlans.end() ? std::optional<size_t>(found->second) : std::nullopt;
				};
				std::optional<size_t> target;
				if (info.Carrier.IsValid() && !info.CarrierIsCharacter)
				{
					target = findPlan(info.Carrier);
				}
				else if (!info.Carrier.IsValid())
				{
					if (!info.ImplicitStaticOwner.IsValid())
					{
						info.ImplicitStaticOwner = id;
						PhysicsBodyPlan plan;
						plan.Owner = id;
						plan.Origin = PhysicsBodyOrigin::ImplicitStatic;
						plan.MotionType = PhysicsMotionType::Static;
						plan.Layer = 0;
						// M26 (decision 21): the body its own TerrainCollider is in takes that collider's layer.
						if (Utils::HoldsOwnTerrainCollider(colliders, id))
						{
							plan.Layer = Utils::ResolveLayer(layers, entity, "TerrainCollider", entity.GetComponent<TerrainColliderComponent>().Layer,
								composition.Diagnostics);
						}
						walk.SolidPlans.emplace(id, composition.Bodies.size());
						composition.Bodies.push_back(std::move(plan));
					}
					target = findPlan(info.ImplicitStaticOwner);
				}
				// Under a CharacterController the capsule is the shape: solid colliders there make nothing.
				if (target.has_value())
				{
					std::vector<PhysicsColliderPlan>& bodyColliders = composition.Bodies[*target].Colliders;
					std::copy_if(colliders.begin(), colliders.end(), std::back_inserter(bodyColliders), [](const PhysicsColliderPlan& collider)
					{
						return !collider.IsTrigger;
					});
				}
			}

			// Trigger colliders of an entity without its own RigidBody: its implicit sensor body.
			if (rigidBody == nullptr && std::any_of(colliders.begin(), colliders.end(), [](const PhysicsColliderPlan& collider)
			{
				return collider.IsTrigger;
			}))
			{
				PhysicsBodyPlan plan;
				plan.Owner = id;
				plan.Origin = PhysicsBodyOrigin::ImplicitSensor;
				plan.MotionType = PhysicsMotionType::Kinematic;
				plan.IsSensor = true;
				plan.Layer = info.InheritedLayer;
				plan.CollisionGroup = info.Carrier;
				std::copy_if(colliders.begin(), colliders.end(), std::back_inserter(plan.Colliders), [](const PhysicsColliderPlan& collider)
				{
					return collider.IsTrigger;
				});
				composition.Bodies.push_back(std::move(plan));
			}

			entities.emplace(id, info);
		}

		// The end of a walk: each RigidBody plan finished once its colliders are known, and the scale check.
		static void FinishWalk(const Scene& scene, const CompositionWalk& walk, PhysicsComposition& composition)
		{
			for (const size_t index : walk.RigidBodyPlans)
				FinishRigidBodyPlan(scene, composition.Bodies[index], composition.Diagnostics, walk.Entities);
			CheckColliderScales(scene, composition.Bodies, composition.Diagnostics);
		}

		static void SortDiagnostics(std::vector<PhysicsDiagnostic>& diagnostics)
		{
			std::sort(diagnostics.begin(), diagnostics.end(), [](const PhysicsDiagnostic& a, const PhysicsDiagnostic& b)
			{
				return std::tie(a.Entity, a.Code, a.Subject) < std::tie(b.Entity, b.Code, b.Subject);
			});
		}

		// M65: `root`'s subtree in canonical order (depth-first pre-order, children in sibling order).
		static void CollectSubtree(const Scene& scene, ConstEntity root, std::vector<UUID>& subtree)
		{
			std::vector<ConstEntity> pending{ root };
			while (!pending.empty())
			{
				const ConstEntity entity = pending.back();
				pending.pop_back();
				subtree.push_back(entity.GetUUID());
				const std::vector<UUID>& children = entity.GetComponent<RelationshipComponent>().Children;
				for (auto child = children.rbegin(); child != children.rend(); ++child)
					pending.push_back(scene.FindEntityByID(*child));
			}
		}

		// M65: whether `entity` or one of its ancestors holds DisabledTag.
		static bool IsEffectivelyDisabled(ConstEntity entity)
		{
			for (ConstEntity current = entity; current.IsValid(); current = current.GetParent())
			{
				if (current.HasComponent<DisabledTag>())
					return true;
			}
			return false;
		}

	}

	PhysicsMeshShapeCache::PhysicsMeshShapeCache()
		: m_State(CreateScope<State>())
	{
	}

	PhysicsMeshShapeCache::~PhysicsMeshShapeCache() = default;

	Result<Ref<const PhysicsShape>> PhysicsMeshShapeCache::GetOrCreate(AssetManager& assets, AssetHandle mesh, bool convex, const glm::vec3& scale)
	{
		// Loading first: the version is 0 until the first load.
		const AssetRef<MeshData> data = assets.GetOrPlaceholder<MeshData>(mesh);
		const PhysicsShapeKey key = Utils::MakeMeshShapeKey(mesh, assets.GetVersion(mesh), convex, scale);
		if (const auto found = m_State->Entries.find(key); found != m_State->Entries.end())
			return found->second;

		ENGINE_TRY_ASSIGN(Ref<const PhysicsShape> shape, Utils::CreateSingleColliderShape(Utils::MakeMeshGeometry(*data, convex), scale));
		m_State->Entries.emplace(key, shape);
		return shape;
	}

	Result<Ref<const PhysicsShape>> PhysicsMeshShapeCache::GetOrCreateTerrain(AssetManager& assets, ConstEntity entity, const glm::vec3& scale)
	{
		const TerrainComponent& terrain = entity.GetComponent<TerrainComponent>();
		const AssetHandle handle = terrain.Heightfield.GetHandle();
		// Loading first: the versions are 0 until the first load.
		const Result<AssetRef<Asset>> loaded = assets.Load(handle);
		const uint32_t layerCount = Utils::GetTerrainCellLayerCount(terrain);
		std::array<AssetHandle, 2> splats{};
		std::array<uint64_t, 2> splatVersions{};
		if (loaded.has_value() && layerCount > 0)
		{
			splats = Utils::GetTerrainSplatHandles(terrain);
			for (size_t index = 0; index < splats.size(); ++index)
			{
				if (splats[index].IsValid())
				{
					static_cast<void>(assets.Load(splats[index]));
					splatVersions[index] = assets.GetVersion(splats[index]);
				}
			}
		}
		const PhysicsShapeKey key = Utils::MakeTerrainShapeKey(terrain, assets.GetVersion(handle), layerCount, splats, splatVersions, scale);
		if (loaded.has_value())
		{
			if (const auto found = m_State->Entries.find(key); found != m_State->Entries.end())
				return found->second;
		}
		ENGINE_TRY_ASSIGN(HeightFieldShapeGeometry field, Utils::MakeTerrainGeometry(entity, &assets));
		Result<Ref<const PhysicsShape>> shape = Utils::CreateSingleColliderShape(std::move(field), scale);
		if (!shape)
		{
			return std::unexpected(std::move(shape)
					.error()
					.WithLocation(Utils::AtEntity(entity.GetUUID()))
					.WithContext(std::format("while building the TerrainCollider of {}", Utils::DescribeEntity(entity))));
		}
		m_State->Entries.emplace(key, *shape);
		return shape;
	}

	size_t PhysicsMeshShapeCache::Insert(AssetManager& assets, std::span<const PreparedPhysicsShape> prepared)
	{
		size_t taken = 0;
		for (const PreparedPhysicsShape& shape : prepared)
		{
			if (shape.Shape == nullptr || shape.Sources.empty())
				continue;
			// Each source as the job read it: the same loaded object (a source loaded again or reloaded since is another one),
			// or still failing for a splat map that did not load.
			const bool current = std::ranges::all_of(shape.Sources, [&assets](const std::pair<AssetHandle, AssetRef<Asset>>& source)
			{
				const Result<AssetRef<Asset>> held = assets.Load(source.first);
				return source.second == nullptr ? !held.has_value() : held.has_value() && held->get() == source.second.get();
			});
			if (!current)
				continue;
			PhysicsShapeKey key = shape.Key;
			key.Version = assets.GetVersion(key.Asset);
			for (size_t index = 0; index < key.SplatMaps.size(); ++index)
				key.SplatVersions[index] = key.SplatMaps[index].IsValid() ? assets.GetVersion(key.SplatMaps[index]) : 0;
			if (m_State->Entries.emplace(key, shape.Shape).second)
				++taken;
		}
		return taken;
	}

	std::vector<PreparedPhysicsShape> PreparePhysicsShapes(const TypeRegistry& registry, const Json& document, const glm::mat4& anchorWorld,
		const glm::bvec3& anchorMirror, const std::map<AssetHandle, AssetRef<Asset>>& assets)
	{
		ENGINE_PROFILE_SCOPE("PhysicsComposition::PrepareShapes");
		std::vector<PreparedPhysicsShape> prepared;
		const auto entities = document.find("Entities");
		const ComponentInfo* transformInfo = registry.FindComponent<TransformComponent>();
		const ComponentInfo* meshColliderInfo = registry.FindComponent<MeshColliderComponent>();
		const ComponentInfo* meshRendererInfo = registry.FindComponent<MeshRendererComponent>();
		const ComponentInfo* terrainInfo = registry.FindComponent<TerrainComponent>();
		const ComponentInfo* terrainColliderInfo = registry.FindComponent<TerrainColliderComponent>();
		if (entities == document.end() || !entities->is_array() || transformInfo == nullptr || meshColliderInfo == nullptr || meshRendererInfo == nullptr
			|| terrainInfo == nullptr || terrainColliderInfo == nullptr)
			return prepared;
		const ReadContext context{};
		// Reads the component `info` names from an entity's "Components" into `component`; false without it or when it does not
		// read (the placement's strict read is the rule: the main thread builds what this passes by).
		const auto read = [&context](const ComponentInfo& info, const Json& components, void* component)
		{
			const auto found = components.find(info.GetName());
			return found != components.end() && info.FromJson(component, JsonReader(*found), context).has_value();
		};
		const auto find = [&assets](AssetHandle handle) -> AssetRef<Asset>
		{
			const auto found = handle.IsValid() ? assets.find(handle) : assets.end();
			return found != assets.end() ? found->second : nullptr;
		};

		// Each entity's world matrix and mirror parity, its parent's first (canonical order); lookup only.
		struct Placed
		{
			glm::mat4 World = glm::mat4(1.0f);
			glm::bvec3 Mirror = glm::bvec3(false);
		};
		std::unordered_map<UUID, Placed> placed;
		std::set<PhysicsShapeKey> seen;
		for (const Json& entity : *entities)
		{
			const auto components = entity.is_object() ? entity.find("Components") : entity.end();
			const UUID id = entity.is_object() ? Utils::ReadEntityUUID(entity, "ID") : UUID();
			if (!id.IsValid() || components == entity.end() || !components->is_object())
				continue;
			const auto parent = placed.find(Utils::ReadEntityUUID(entity, "Parent"));
			const Placed& up = parent != placed.end() ? parent->second : Placed{ .World = anchorWorld, .Mirror = anchorMirror };
			TransformComponent transform;
			static_cast<void>(read(*transformInfo, *components, &transform));
			const Placed self{ .World = up.World * TransformSystem::ComputeLocalMatrix(transform),
				.Mirror = glm::bvec3(up.Mirror.x != (transform.Scale.x < 0.0f), up.Mirror.y != (transform.Scale.y < 0.0f), up.Mirror.z != (transform.Scale.z < 0.0f)) };
			placed.insert_or_assign(id, self);

			// The scale DescribePhysicsBodyShape bakes for a collider whose entity owns its body: the same products in its order.
			const glm::mat4 bakedScale = glm::scale(glm::mat4(1.0f), Utils::GetMirroredScale(self.World, self.Mirror));
			const Result<TransformDecomposition> decomposed =
				Utils::DecomposePlacement(bakedScale * glm::mat4(1.0f) * Utils::MakeColliderLocalMatrix(glm::vec3(0.0f), glm::quat(1.0f, 0.0f, 0.0f, 0.0f)));
			if (!decomposed)
				continue;
			const glm::vec3 scale = decomposed->Scale;

			const auto add = [&prepared, &seen](PhysicsShapeKey key, std::vector<std::pair<AssetHandle, AssetRef<Asset>>> sources, PhysicsShapeGeometry geometry,
								 const glm::vec3& at)
			{
				if (!seen.insert(key).second)
					return;
				Result<Ref<const PhysicsShape>> shape = Utils::CreateSingleColliderShape(std::move(geometry), at);
				if (shape.has_value())
					prepared.push_back(PreparedPhysicsShape{ .Key = key, .Sources = std::move(sources), .Shape = std::move(*shape) });
			};
			MeshColliderComponent meshCollider;
			if (read(*meshColliderInfo, *components, &meshCollider))
			{
				AssetHandle mesh = meshCollider.Mesh.GetHandle();
				MeshRendererComponent renderer;
				if (!mesh.IsValid() && read(*meshRendererInfo, *components, &renderer))
					mesh = renderer.Mesh.GetHandle();
				const AssetRef<Asset> source = find(mesh);
				if (const AssetRef<MeshData> data = AssetCast<MeshData>(source))
				{
					add(Utils::MakeMeshShapeKey(mesh, 0, meshCollider.Convex, scale), { { mesh, source } }, Utils::MakeMeshGeometry(*data, meshCollider.Convex),
						scale);
				}
			}
			TerrainColliderComponent terrainCollider;
			TerrainComponent terrain;
			if (read(*terrainColliderInfo, *components, &terrainCollider) && read(*terrainInfo, *components, &terrain))
			{
				const AssetHandle handle = terrain.Heightfield.GetHandle();
				const AssetRef<Asset> source = find(handle);
				const AssetRef<HeightfieldData> heightfield = AssetCast<HeightfieldData>(source);
				if (heightfield == nullptr || !ValidateHeightfieldData(*heightfield).has_value())
					continue;
				std::vector<std::pair<AssetHandle, AssetRef<Asset>>> sources{ { handle, source } };
				const uint32_t layerCount = Utils::GetTerrainCellLayerCount(terrain);
				const std::array<AssetHandle, 2> splats = Utils::GetTerrainSplatHandles(terrain);
				std::array<AssetRef<TextureData>, 2> splatData{};
				if (layerCount > 0)
				{
					for (size_t index = 0; index < splats.size(); ++index)
					{
						if (!splats[index].IsValid())
							continue;
						const AssetRef<Asset> splat = find(splats[index]);
						sources.emplace_back(splats[index], splat);
						splatData[index] = AssetCast<TextureData>(splat);
					}
				}
				add(Utils::MakeTerrainShapeKey(terrain, 0, layerCount, splats, {}, scale), std::move(sources),
					Utils::BuildTerrainGeometry(terrain, *heightfield, splatData[0].get(), splatData[1].get()), scale);
			}
		}
		return prepared;
	}

	void PhysicsMeshShapeCache::Prune()
	{
		std::erase_if(m_State->Entries, [](const auto& entry)
		{
			return entry.second.use_count() == 1;
		});
	}

	void PhysicsMeshShapeCache::Clear()
	{
		m_State->Entries.clear();
	}

	size_t PhysicsMeshShapeCache::GetSize() const
	{
		return m_State->Entries.size();
	}

	PhysicsComposition ComposePhysicsBodies(const Scene& scene, const PhysicsLayerTable& layers, uint32_t maxBodies)
	{
		PhysicsComposition composition;
		CompositionWalk walk;
		for (const UUID id : scene.GetCanonicalOrder())
			Utils::ComposeEntity(scene, layers, id, false, walk, composition);
		Utils::FinishWalk(scene, walk, composition);
		Utils::ApplyBodyLimit(scene, composition.Bodies, maxBodies, composition.Diagnostics);
		Utils::SortDiagnostics(composition.Diagnostics);
		return composition;
	}

	std::optional<PhysicsComposition> ComposePhysicsBodies(const Scene& scene, const PhysicsLayerTable& layers, const PhysicsComposition& kept,
		std::span<const UUID> roots, std::unordered_set<UUID>& unitEntities, uint32_t maxBodies)
	{
		// The limit refuses by canonical order across the scene: a kept refusal may now fit, so the scene is composed whole.
		if (std::ranges::any_of(kept.Diagnostics, [](const PhysicsDiagnostic& diagnostic)
		{
			return diagnostic.Code == PhysicsLimitExceededCode && diagnostic.Subject == "bodies";
		}))
			return std::nullopt;

		// The units in canonical order of their roots, each walked from the scene's first state; a unit below a disabled
		// entity makes nothing, as the whole walk skips it.
		std::vector<std::pair<CanonicalKey, ConstEntity>> ordered;
		ordered.reserve(roots.size());
		for (const UUID root : roots)
		{
			const ConstEntity entity = scene.FindEntityByID(root);
			ENGINE_CORE_VERIFY(entity.IsValid(), "PhysicsComposition: the unit root {} is not a live entity", root);
			if (entity.IsValid())
				ordered.emplace_back(scene.GetCanonicalKey(entity), entity);
		}
		std::ranges::sort(ordered, {}, &std::pair<CanonicalKey, ConstEntity>::first);
		PhysicsComposition units;
		CompositionWalk walk;
		std::vector<UUID> subtree;
		for (const auto& [key, root] : ordered)
		{
			static_cast<void>(key);
			subtree.clear();
			Utils::CollectSubtree(scene, root, subtree);
			unitEntities.insert(subtree.begin(), subtree.end());
			const ConstEntity parent = root.GetParent();
			if (parent.IsValid() && Utils::IsEffectivelyDisabled(parent))
				continue;
			for (const UUID id : subtree)
				Utils::ComposeEntity(scene, layers, id, id == root.GetUUID(), walk, units);
		}
		Utils::FinishWalk(scene, walk, units);

		// The splice: kept plans of live owners outside the units, and the units' plans, merged in canonical order of their
		// owners (an owner's plans all come from one side, so they stay adjacent and in the walk's order).
		PhysicsComposition composition;
		composition.Bodies.reserve(kept.Bodies.size() + units.Bodies.size());
		size_t next = 0;
		const auto ownerKey = [&scene](const PhysicsBodyPlan& plan)
		{
			return scene.GetCanonicalKey(scene.FindEntityByID(plan.Owner));
		};
		for (const PhysicsBodyPlan& plan : kept.Bodies)
		{
			if (unitEntities.contains(plan.Owner) || !scene.FindEntityByID(plan.Owner).IsValid())
				continue;
			const CanonicalKey key = ownerKey(plan);
			while (next < units.Bodies.size() && ownerKey(units.Bodies[next]) < key)
				composition.Bodies.push_back(std::move(units.Bodies[next++]));
			composition.Bodies.push_back(plan);
		}
		while (next < units.Bodies.size())
			composition.Bodies.push_back(std::move(units.Bodies[next++]));
		const auto creatable = static_cast<size_t>(std::ranges::count_if(composition.Bodies, [](const PhysicsBodyPlan& plan)
		{
			return plan.IsCreatable;
		}));
		if (creatable > maxBodies)
			return std::nullopt;

		for (const PhysicsDiagnostic& diagnostic : kept.Diagnostics)
		{
			if (!unitEntities.contains(diagnostic.Entity) && scene.FindEntityByID(diagnostic.Entity).IsValid())
				composition.Diagnostics.push_back(diagnostic);
		}
		composition.Diagnostics.insert(composition.Diagnostics.end(), std::make_move_iterator(units.Diagnostics.begin()),
			std::make_move_iterator(units.Diagnostics.end()));
		Utils::SortDiagnostics(composition.Diagnostics);
		return composition;
	}

	Result<BodyShapeDescription> DescribePhysicsBodyShape(const Scene& scene, const PhysicsBodyPlan& plan, AssetManager* assets,
		PhysicsMeshShapeCache* meshShapes)
	{
		const ConstEntity owner = scene.FindEntityByID(plan.Owner);
		if (!owner.IsValid())
			return MakeError(ErrorCode::InvalidArgument, "the body owner {} is not an entity of scene '{}'", plan.Owner, scene.GetName());

		const glm::mat4 bakedScale = glm::scale(glm::mat4(1.0f), TransformSystem::GetWorldScale(owner));
		BodyShapeDescription description;
		description.Colliders.reserve(plan.Colliders.size());
		for (size_t index = 0; index < plan.Colliders.size(); ++index)
		{
			const PhysicsColliderPlan& collider = plan.Colliders[index];
			const ConstEntity entity = scene.FindEntityByID(collider.Entity);
			if (!entity.IsValid())
				return MakeError(ErrorCode::InvalidArgument, "collider {} of the body of {} is not an entity of scene '{}'", collider.Entity, plan.Owner,
					scene.GetName());
			const std::optional<glm::mat4> below = Utils::GetMatrixBelowOwner(owner, entity);
			if (!below.has_value())
			{
				return MakeError(ErrorCode::InvalidArgument, "collider {} of the body of {} is not below its owner in scene '{}'", collider.Entity, plan.Owner,
					scene.GetName());
			}

			const glm::mat4 placement = bakedScale * *below * Utils::GetColliderLocalMatrix(entity, collider.Type);
			const Result<TransformDecomposition> decomposed = Utils::DecomposePlacement(placement);
			if (!decomposed)
			{
				return Utils::MakeShapeError(collider.Entity,
					std::format("the {} of {} cannot be placed in its body: {}", Utils::GetColliderComponentName(collider.Type), Utils::DescribeEntity(entity),
						decomposed.error().GetMessageText()));
			}

			ColliderShapeDescription shape;
			shape.Position = decomposed->Translation;
			shape.Rotation = decomposed->Rotation;
			shape.Scale = decomposed->Scale;
			shape.UserData = static_cast<uint32_t>(index);
			switch (collider.Type)
			{
				case PhysicsColliderType::Box:
					shape.Geometry = BoxShapeGeometry{ .HalfExtents = entity.GetComponent<BoxColliderComponent>().HalfExtents };
					break;
				case PhysicsColliderType::Sphere:
					shape.Geometry = SphereShapeGeometry{ .Radius = entity.GetComponent<SphereColliderComponent>().Radius };
					break;
				case PhysicsColliderType::Capsule:
				{
					const CapsuleColliderComponent& capsule = entity.GetComponent<CapsuleColliderComponent>();
					shape.Geometry = CapsuleShapeGeometry{ .HalfHeight = capsule.HalfHeight, .Radius = capsule.Radius };
					break;
				}
				case PhysicsColliderType::Mesh:
				{
					const AssetHandle mesh = Utils::ResolveColliderMesh(entity);
					if (!mesh.IsValid())
					{
						return Utils::MakeShapeError(collider.Entity,
							std::format("the MeshCollider of {} has no mesh: its Mesh is null and the entity has no MeshRenderer mesh",
								Utils::DescribeEntity(entity)));
					}
					if (assets == nullptr)
					{
						return Utils::MakeShapeError(collider.Entity,
							std::format("the MeshCollider of {} cannot load its mesh {} without an asset manager", Utils::DescribeEntity(entity), mesh));
					}
					const bool convex = entity.GetComponent<MeshColliderComponent>().Convex;
					if (meshShapes != nullptr)
					{
						Result<Ref<const PhysicsShape>> cached = meshShapes->GetOrCreate(*assets, mesh, convex, shape.Scale);
						if (!cached)
						{
							return std::unexpected(std::move(cached)
									.error()
									.WithLocation(Utils::AtEntity(collider.Entity))
									.WithContext(std::format("while building the MeshCollider of {}", Utils::DescribeEntity(entity))));
						}
						shape.Geometry = SharedShapeGeometry{ .Shape = std::move(*cached) };
						shape.Scale = glm::vec3(1.0f);
					}
					else
					{
						shape.Geometry = Utils::MakeMeshGeometry(*assets->GetOrPlaceholder<MeshData>(mesh), convex);
					}
					break;
				}
				case PhysicsColliderType::Terrain:
				{
					// M65 (decision 3E): with the session's cache, the height field is built once per key and shared, as a mesh is.
					if (meshShapes != nullptr && assets != nullptr)
					{
						Result<Ref<const PhysicsShape>> cached = meshShapes->GetOrCreateTerrain(*assets, entity, shape.Scale);
						if (!cached)
							return std::unexpected(std::move(cached).error());
						shape.Geometry = SharedShapeGeometry{ .Shape = std::move(*cached) };
						shape.Scale = glm::vec3(1.0f);
						break;
					}
					Result<HeightFieldShapeGeometry> field = Utils::MakeTerrainGeometry(entity, assets);
					if (!field)
						return std::unexpected(std::move(field).error());
					shape.Geometry = std::move(*field);
					break;
				}
			}
			// §9.2: spheres and capsules under a non-uniform scale use its largest axis (PHYSICS_NONUNIFORM_SCALE).
			if (collider.Type == PhysicsColliderType::Sphere || collider.Type == PhysicsColliderType::Capsule)
			{
				const glm::vec3 magnitude = glm::abs(shape.Scale);
				shape.Scale = glm::vec3(std::max({ magnitude.x, magnitude.y, magnitude.z }));
			}
			description.Colliders.push_back(std::move(shape));
		}
		return description;
	}

	std::string_view PhysicsBodyOriginToString(PhysicsBodyOrigin origin)
	{
		switch (origin)
		{
			case PhysicsBodyOrigin::RigidBody:      return "RigidBody";
			case PhysicsBodyOrigin::ImplicitStatic: return "ImplicitStatic";
			case PhysicsBodyOrigin::ImplicitSensor: return "ImplicitSensor";
			case PhysicsBodyOrigin::Character:      return "Character";
			case PhysicsBodyOrigin::Foliage:        return "Foliage";
		}

		ENGINE_CORE_ASSERT(false, "Unknown PhysicsBodyOrigin {}", std::to_underlying(origin));
		return "Unknown";
	}

	static_assert(MaxFoliageInstances <= (1u << FoliageColliderIndexBits), "a foliage collider's index bits hold every instance");
	static_assert(MaxFoliageLayers <= (1u << (32u - FoliageColliderIndexBits)), "a foliage collider's layer bits hold every layer");

	bool HasFoliageColliders(const FoliageComponent& foliage)
	{
		return std::any_of(foliage.Layers.begin(), foliage.Layers.end(), [](const FoliageLayer& layer)
		{
			return layer.Mesh.IsValid() && layer.Collider != FoliageCollider::None;
		});
	}

	Result<std::vector<FoliageColliderCell>> DescribeFoliageColliders(ConstEntity entity, const FoliageData& instances, AssetManager* assets,
		PhysicsMeshShapeCache* meshShapes)
	{
		ENGINE_PROFILE_SCOPE("DescribeFoliageColliders");
		const FoliageComponent& foliage = entity.GetComponent<FoliageComponent>();
		const glm::mat4 bakedScale = glm::scale(glm::mat4(1.0f), TransformSystem::GetWorldScale(entity));
		std::map<std::pair<int32_t, int32_t>, std::vector<ColliderShapeDescription>> cells;
		const size_t layerCount = std::min(foliage.Layers.size(), instances.Layers.size());
		for (size_t layerIndex = 0; layerIndex < layerCount; ++layerIndex)
		{
			const FoliageLayer& layer = foliage.Layers[layerIndex];
			if (!layer.Mesh.IsValid() || layer.Collider == FoliageCollider::None)
				continue;
			// The layer's geometry, and its frame within an instance's.
			PhysicsShapeGeometry geometry;
			glm::mat4 frame = glm::translate(glm::mat4(1.0f), layer.ColliderOffset);
			bool round = false;
			switch (layer.Collider)
			{
				case FoliageCollider::None:
					break;
				case FoliageCollider::Capsule:
				{
					round = true;
					const float halfHeight = std::max(layer.ColliderHeight * 0.5f - layer.ColliderRadius, 0.0f);
					if (halfHeight > 0.0f)
						geometry = CapsuleShapeGeometry{ .HalfHeight = halfHeight, .Radius = layer.ColliderRadius };
					else
						geometry = SphereShapeGeometry{ .Radius = layer.ColliderRadius };
					break;
				}
				case FoliageCollider::Box:
					geometry = BoxShapeGeometry{ .HalfExtents = layer.ColliderHalfExtents };
					break;
				case FoliageCollider::Mesh:
				{
					frame = glm::mat4(1.0f);
					const AssetHandle mesh = layer.Mesh.GetHandle();
					if (assets == nullptr)
					{
						return Utils::MakeShapeError(entity.GetUUID(),
							std::format("layer {} of the Foliage of {} cannot load its mesh {} without an asset manager", layerIndex, Utils::DescribeEntity(entity),
								mesh));
					}
					if (meshShapes != nullptr)
					{
						Result<Ref<const PhysicsShape>> cached = meshShapes->GetOrCreate(*assets, mesh, false, glm::vec3(1.0f));
						if (!cached)
						{
							return std::unexpected(std::move(cached)
									.error()
									.WithLocation(Utils::AtEntity(entity.GetUUID()))
									.WithContext(std::format("while building layer {} of the Foliage of {}", layerIndex, Utils::DescribeEntity(entity))));
						}
						geometry = SharedShapeGeometry{ .Shape = std::move(*cached) };
					}
					else
					{
						geometry = Utils::MakeMeshGeometry(*assets->GetOrPlaceholder<MeshData>(mesh), false);
					}
					break;
				}
			}

			const std::vector<FoliageInstance>& layerInstances = instances.Layers[layerIndex];
			for (size_t index = 0; index < layerInstances.size(); ++index)
			{
				const FoliageInstance& instance = layerInstances[index];
				const Result<TransformDecomposition> decomposed = Utils::DecomposePlacement(bakedScale * GetFoliageInstanceMatrix(instance) * frame);
				if (!decomposed)
				{
					return Utils::MakeShapeError(entity.GetUUID(),
						std::format("instance {} of layer {} of the Foliage of {} cannot be placed in its body: {}", index, layerIndex,
							Utils::DescribeEntity(entity), decomposed.error().GetMessageText()));
				}
				ColliderShapeDescription shape;
				shape.Geometry = geometry;
				shape.Position = decomposed->Translation;
				shape.Rotation = decomposed->Rotation;
				shape.Scale = decomposed->Scale;
				// §9.2: a sphere or a capsule takes the largest axis of its scale.
				if (round)
				{
					const glm::vec3 magnitude = glm::abs(shape.Scale);
					shape.Scale = glm::vec3(std::max({ magnitude.x, magnitude.y, magnitude.z }));
				}
				// A collider too small for a shape (a hand-made .foliage may hold any positive scale, subnormals included) is refused
				// here, naming its instance, before any shape is made (a mesh's extent is PhysicsShape::Create's to check).
				float extent = PhysicsShape::MinColliderSize;
				if (const CapsuleShapeGeometry* capsule = std::get_if<CapsuleShapeGeometry>(&shape.Geometry))
					extent = 2.0f * capsule->Radius * shape.Scale.x;
				else if (const SphereShapeGeometry* sphere = std::get_if<SphereShapeGeometry>(&shape.Geometry))
					extent = 2.0f * sphere->Radius * shape.Scale.x;
				else if (const BoxShapeGeometry* box = std::get_if<BoxShapeGeometry>(&shape.Geometry))
					extent = 2.0f * std::min({ box->HalfExtents.x * std::abs(shape.Scale.x), box->HalfExtents.y * std::abs(shape.Scale.y), box->HalfExtents.z * std::abs(shape.Scale.z) });
				if (!(extent >= PhysicsShape::MinColliderSize))
				{
					return Utils::MakeShapeError(entity.GetUUID(),
						std::format("instance {} of layer {} of the Foliage of {} is too small to collide: its collider is {} m across, below the {} m a collider "
									"needs",
							index, layerIndex, Utils::DescribeEntity(entity), extent, PhysicsShape::MinColliderSize));
				}
				shape.UserData = MakeFoliageColliderUserData(static_cast<uint32_t>(layerIndex), static_cast<uint32_t>(index));
				const glm::ivec2 key = GetFoliageCell(instance.Position);
				cells[{ key.x, key.y }].push_back(std::move(shape));
			}
		}

		std::vector<FoliageColliderCell> result;
		result.reserve(cells.size());
		for (auto& [key, colliders] : cells)
		{
			FoliageColliderCell& cell = result.emplace_back();
			cell.Key = glm::ivec2(key.first, key.second);
			cell.Shape.Colliders = std::move(colliders);
		}
		return result;
	}

	Status CheckFoliageColliders(ConstEntity entity, const FoliageData& instances, AssetManager& assets)
	{
		const FoliageComponent& foliage = entity.GetComponent<FoliageComponent>();
		const glm::mat4 bakedScale = glm::scale(glm::mat4(1.0f), TransformSystem::GetWorldScale(entity));
		const size_t layerCount = std::min(foliage.Layers.size(), instances.Layers.size());
		const auto within = [](float size)
		{
			return size >= PhysicsShape::MinColliderSize && size <= PhysicsShape::MaxColliderSize;
		};
		for (size_t layerIndex = 0; layerIndex < layerCount; ++layerIndex)
		{
			const FoliageLayer& layer = foliage.Layers[layerIndex];
			if (!layer.Mesh.IsValid() || layer.Collider == FoliageCollider::None)
				continue;
			glm::mat4 frame = glm::translate(glm::mat4(1.0f), layer.ColliderOffset);
			// A Mesh layer: its mesh's largest extent at scale 1, where play builds the layer's one shape.
			float meshExtent = 0.0f;
			if (layer.Collider == FoliageCollider::Mesh)
			{
				frame = glm::mat4(1.0f);
				const AssetRef<MeshData> mesh = assets.GetOrPlaceholder<MeshData>(layer.Mesh.GetHandle());
				const glm::vec3 size = mesh->Bounds.IsEmpty() ? glm::vec3(0.0f) : mesh->Bounds.Max - mesh->Bounds.Min;
				meshExtent = std::max({ size.x, size.y, size.z });
				if (!within(meshExtent))
				{
					return Utils::MakeShapeError(entity.GetUUID(),
						std::format("the mesh of layer {} of the Foliage of {} is {} m across at scale 1, where its collider's shape is built; a collider needs "
									"{} m to {} m",
							layerIndex, Utils::DescribeEntity(entity), meshExtent, PhysicsShape::MinColliderSize, PhysicsShape::MaxColliderSize));
				}
			}
			const std::vector<FoliageInstance>& layerInstances = instances.Layers[layerIndex];
			for (size_t index = 0; index < layerInstances.size(); ++index)
			{
				const Result<TransformDecomposition> decomposed = Utils::DecomposePlacement(bakedScale * GetFoliageInstanceMatrix(layerInstances[index]) * frame);
				if (!decomposed)
				{
					return Utils::MakeShapeError(entity.GetUUID(),
						std::format("instance {} of layer {} of the Foliage of {} cannot be placed in its body: {}", index, layerIndex,
							Utils::DescribeEntity(entity), decomposed.error().GetMessageText()));
				}
				const glm::vec3 scale = glm::abs(decomposed->Scale);
				const float largest = std::max({ scale.x, scale.y, scale.z });
				// DescribeFoliageColliders' size rule: a sphere or a capsule at its largest axis, a box at its smallest side.
				float extent = PhysicsShape::MinColliderSize;
				switch (layer.Collider)
				{
					case FoliageCollider::None:
						break;
					case FoliageCollider::Capsule: extent = 2.0f * layer.ColliderRadius * largest; break;
					case FoliageCollider::Box:
						extent = 2.0f * std::min({ layer.ColliderHalfExtents.x * scale.x, layer.ColliderHalfExtents.y * scale.y, layer.ColliderHalfExtents.z * scale.z });
						break;
					case FoliageCollider::Mesh: extent = meshExtent * largest; break;
				}
				if (!(extent >= PhysicsShape::MinColliderSize) || (layer.Collider == FoliageCollider::Mesh && !within(extent)))
				{
					return Utils::MakeShapeError(entity.GetUUID(),
						std::format("instance {} of layer {} of the Foliage of {} cannot collide: its collider is {} m across, and a collider needs {} m to {} m",
							index, layerIndex, Utils::DescribeEntity(entity), extent, PhysicsShape::MinColliderSize, PhysicsShape::MaxColliderSize));
				}
			}
		}
		return {};
	}

}
