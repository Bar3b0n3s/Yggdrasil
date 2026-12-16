#include "EnginePCH.h"
#include "Engine/Scene/NavigationBakeInput.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/DocumentData.h"
#include "Engine/Asset/FoliageData.h"
#include "Engine/Asset/MeshData.h"
#include "Engine/Asset/NavMeshData.h"
#include "Engine/Core/BinaryWriter.h"
#include "Engine/Core/DetMath.h"
#include "Engine/Core/Hash.h"
#include "Engine/Core/UUIDGenerator.h"
#include "Engine/Physics/PhysicsLayers.h"
#include "Engine/Physics/PhysicsShape.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/MeshColliderComponent.h"
#include "Engine/Scene/Components/MeshRendererComponent.h"
#include "Engine/Scene/Components/NavLinkComponent.h"
#include "Engine/Scene/Components/NavPassageComponent.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsComposition.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scene/SubScenes.h"
#include "Engine/Scene/TransformSystem.h"

#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#include <nlohmann/json.hpp>

#include <cmath>
#include <format>
#include <optional>
#include <set>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

// The navigation bake's input (NavigationBakeInput.h; Docs/Decisions/0045-m30-navigation.md decision 6,
// Docs/Decisions/0070-m51-tiled-navigation.md decision 3D, Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3C).

namespace Engine {

	namespace Utils {

		// A triangle soup in a collider's local space, before its placement.
		struct LocalTriangles
		{
			std::vector<glm::vec3> Vertices{};
			std::vector<uint32_t> Indices{};

			void AddTriangle(uint32_t a, uint32_t b, uint32_t c) { Indices.insert(Indices.end(), { a, b, c }); }
			void AddQuad(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
			{
				AddTriangle(a, b, c);
				AddTriangle(a, c, d);
			}
		};

		// A box's 12 triangles, outward.
		static LocalTriangles TriangulateBox(const glm::vec3& halfExtents)
		{
			LocalTriangles box;
			for (uint32_t corner = 0; corner < 8; ++corner)
			{
				box.Vertices.emplace_back((corner & 1U) != 0 ? halfExtents.x : -halfExtents.x, (corner & 2U) != 0 ? halfExtents.y : -halfExtents.y,
					(corner & 4U) != 0 ? halfExtents.z : -halfExtents.z);
			}
			// Corner bits: 1 = +X, 2 = +Y, 4 = +Z. Each face counter-clockwise seen from outside.
			box.AddQuad(1, 3, 7, 5); // +X
			box.AddQuad(0, 4, 6, 2); // -X
			box.AddQuad(2, 6, 7, 3); // +Y
			box.AddQuad(0, 1, 5, 4); // -Y
			box.AddQuad(4, 5, 7, 6); // +Z
			box.AddQuad(0, 2, 3, 1); // -Z
			return box;
		}

		// The point at latitude `ring` of `rings` (0 the north pole) and longitude `segment` of a unit sphere, raised by
		// `lift` along Y: the rings of spheres and of a capsule's hemispheres.
		static glm::vec3 SpherePoint(uint32_t ring, uint32_t rings, uint32_t segment, float radius, float lift)
		{
			const float polar = glm::pi<float>() * static_cast<float>(ring) / static_cast<float>(rings);
			const float azimuth = 2.0f * glm::pi<float>() * static_cast<float>(segment) / static_cast<float>(NavBakeSphereSegments);
			const SinCosResult<float> latitude = DetMath::SinCos(polar);
			const SinCosResult<float> longitude = DetMath::SinCos(azimuth);
			return glm::vec3(radius * latitude.Sin * longitude.Cos, radius * latitude.Cos + lift, -radius * latitude.Sin * longitude.Sin);
		}

		// A capsule along Y of half height `halfHeight` (0 for a sphere) capped by hemispheres of `radius`: the north
		// hemisphere's rings raised by halfHeight, the south's lowered, each pole one vertex, outward.
		static LocalTriangles TriangulateRoundShape(float radius, float halfHeight)
		{
			LocalTriangles shape;
			constexpr uint32_t Half = NavBakeSphereRings / 2;
			// Rows from the north pole (row 0) to the south pole: the north hemisphere's rings 0..Half, then the south
			// hemisphere's Half..Rings; a capsule's equator appears twice (its cylinder's two ends), a sphere's once.
			std::vector<std::pair<uint32_t, float>> rows;
			for (uint32_t ring = 0; ring <= Half; ++ring)
				rows.emplace_back(ring, halfHeight);
			for (uint32_t ring = halfHeight > 0.0f ? Half : Half + 1; ring <= NavBakeSphereRings; ++ring)
				rows.emplace_back(ring, -halfHeight);
			std::vector<uint32_t> rowStart;
			for (const auto& [ring, lift] : rows)
			{
				rowStart.push_back(static_cast<uint32_t>(shape.Vertices.size()));
				const bool pole = ring == 0 || ring == NavBakeSphereRings;
				const uint32_t count = pole ? 1 : NavBakeSphereSegments;
				for (uint32_t segment = 0; segment < count; ++segment)
					shape.Vertices.push_back(SpherePoint(ring, NavBakeSphereRings, segment, radius, lift));
			}
			const auto at = [&rowStart, &rows](size_t row, uint32_t segment)
			{
				const bool pole = rows[row].first == 0 || rows[row].first == NavBakeSphereRings;
				return rowStart[row] + (pole ? 0U : segment % NavBakeSphereSegments);
			};
			for (size_t row = 0; row + 1 < rows.size(); ++row)
			{
				for (uint32_t segment = 0; segment < NavBakeSphereSegments; ++segment)
				{
					const uint32_t a = at(row, segment);
					const uint32_t b = at(row, segment + 1);
					const uint32_t c = at(row + 1, segment + 1);
					const uint32_t d = at(row + 1, segment);
					// Longitude grows toward -Z from +X (SpherePoint), counter-clockwise seen from above: outward is a, d, c and
					// a, c, b; a pole row has a == b, its first triangle alone.
					if (a != b)
						shape.AddTriangle(a, c, b);
					if (c != d)
						shape.AddTriangle(a, d, c);
				}
			}
			return shape;
		}

		// A height field's cells (Asset/TerrainGeometry.h's split), sample (x, z) at (x * CellSize.x, height, z * CellSize.y).
		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3C): a triangle with a hole sample (the field's Holes,
		// TerrainGeometry.h's hole rule) stays out, so a field without holes gives the triangles, and the input hash, it always
		// did.
		static LocalTriangles TriangulateHeightField(const HeightFieldShapeGeometry& field)
		{
			LocalTriangles terrain;
			const uint32_t count = field.SampleCount;
			for (uint32_t z = 0; z < count; ++z)
			{
				for (uint32_t x = 0; x < count; ++x)
				{
					terrain.Vertices.emplace_back(static_cast<float>(x) * field.CellSize.x, field.Heights[x + static_cast<size_t>(count) * z],
						static_cast<float>(z) * field.CellSize.y);
				}
			}
			const auto isHole = [&field](uint32_t sample)
			{
				return !field.Holes.empty() && field.Holes[sample] != 0;
			};
			for (uint32_t z = 0; z + 1 < count; ++z)
			{
				for (uint32_t x = 0; x + 1 < count; ++x)
				{
					const uint32_t corner = x + count * z;
					// (x, z), (x, z + 1), (x + 1, z + 1) and (x, z), (x + 1, z + 1), (x + 1, z): both face up. The diagonal's two
					// samples are both triangles'.
					if (isHole(corner) || isHole(corner + count + 1))
						continue;
					if (!isHole(corner + count))
						terrain.AddTriangle(corner, corner + count, corner + count + 1);
					if (!isHole(corner + 1))
						terrain.AddTriangle(corner, corner + count + 1, corner + 1);
				}
			}
			return terrain;
		}

		// The mesh a MeshCollider uses (PhysicsComposition's rule): its Mesh, else its entity's MeshRenderer mesh.
		static AssetHandle ResolveColliderMesh(ConstEntity entity)
		{
			const MeshColliderComponent& collider = entity.GetComponent<MeshColliderComponent>();
			if (collider.Mesh.IsValid())
				return collider.Mesh.GetHandle();
			if (const MeshRendererComponent* renderer = entity.TryGetComponent<MeshRendererComponent>())
				return renderer->Mesh.GetHandle();
			return AssetHandle();
		}

		// The local triangles of `shape`, the collider `collider` of `plan`. A convex hull's points are its mesh's vertex
		// positions in order (DescribePhysicsBodyShape), so the mesh's indices triangulate it.
		static LocalTriangles TriangulateCollider(const Scene& scene, const PhysicsBodyPlan& plan, const ColliderShapeDescription& shape, AssetManager& assets)
		{
			LocalTriangles local;
			if (const auto* box = std::get_if<BoxShapeGeometry>(&shape.Geometry))
				return TriangulateBox(box->HalfExtents);
			if (const auto* sphere = std::get_if<SphereShapeGeometry>(&shape.Geometry))
				return TriangulateRoundShape(sphere->Radius, 0.0f);
			if (const auto* capsule = std::get_if<CapsuleShapeGeometry>(&shape.Geometry))
				return TriangulateRoundShape(capsule->Radius, capsule->HalfHeight);
			if (const auto* mesh = std::get_if<MeshShapeGeometry>(&shape.Geometry))
			{
				local.Vertices = mesh->Vertices;
				local.Indices = mesh->Indices;
				return local;
			}
			if (const auto* hull = std::get_if<ConvexHullShapeGeometry>(&shape.Geometry))
			{
				const ConstEntity entity = scene.FindEntityByID(plan.Colliders[shape.UserData].Entity);
				const AssetRef<MeshData> data = assets.GetOrPlaceholder<MeshData>(ResolveColliderMesh(entity));
				local.Vertices = hull->Points;
				for (const uint32_t index : data->Indices)
				{
					if (index >= local.Vertices.size())
						return LocalTriangles{};
				}
				local.Indices = data->Indices;
				return local;
			}
			if (const auto* field = std::get_if<HeightFieldShapeGeometry>(&shape.Geometry))
				return TriangulateHeightField(*field);
			// A SharedShapeGeometry comes only with a mesh shape cache, which the bake never passes.
			return local;
		}

		// Appends `local` placed by `shape` within its body and the body at (`position`, `rotation`) to `input`, turning the
		// winding back when the placement mirrors it.
		static void AppendPlaced(NavigationBakeInput& input, const LocalTriangles& local, const ColliderShapeDescription& shape, const glm::vec3& position,
			const glm::quat& rotation)
		{
			const uint32_t base = static_cast<uint32_t>(input.Vertices.size());
			for (const glm::vec3& vertex : local.Vertices)
				input.Vertices.push_back(position + rotation * (shape.Position + shape.Rotation * (shape.Scale * vertex)));
			const bool mirrored = shape.Scale.x * shape.Scale.y * shape.Scale.z < 0.0f;
			for (size_t index = 0; index + 2 < local.Indices.size(); index += 3)
			{
				const uint32_t a = base + local.Indices[index];
				const uint32_t b = base + local.Indices[index + 1];
				const uint32_t c = base + local.Indices[index + 2];
				if (mirrored)
					input.Indices.insert(input.Indices.end(), { a, c, b });
				else
					input.Indices.insert(input.Indices.end(), { a, b, c });
			}
		}

		[[nodiscard]] static bool IsInRange(float value, float minimum, float maximum)
		{
			return std::isfinite(value) && value >= minimum && value <= maximum;
		}

		[[nodiscard]] static bool IsFinite(const glm::vec3& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		}

		// A NavLink's fields within the component's ranges (NavLinkComponent.h), so the bake's payload holds them.
		[[nodiscard]] static Status CheckLink(const NavBakeLink& link)
		{
			const std::string entity = link.Entity.ToString();
			if (!(link.Radius >= MinNavLinkRadius && link.Radius <= MaxNavLinkRadius))
				return MakeError(ErrorCode::Validation, "the NavLink of {} has the Radius {}; a link's radius is in [{}, {}] metres", entity, link.Radius, MinNavLinkRadius, MaxNavLinkRadius);
			if (!(link.Cost >= 1.0f && link.Cost <= MaxNavAreaCost))
				return MakeError(ErrorCode::Validation, "the NavLink of {} has the Cost {}; a link's cost is in [1, {}]", entity, link.Cost, MaxNavAreaCost);
			if (link.Kind.empty() || link.Kind.size() > MaxNavLinkKindLength)
				return MakeError(ErrorCode::Validation, "the NavLink of {} has a Kind of {} bytes; a Kind has 1 to {}", entity, link.Kind.size(), MaxNavLinkKindLength);
			return {};
		}

		// Whether `point` lies within the navigation grid's reach along X and Z (MaxNavTileReach, in double), as a NavLink's
		// ends must before their tiles are computed.
		[[nodiscard]] static bool IsWithinNavReach(const glm::vec3& point)
		{
			return std::abs(static_cast<double>(point.x)) <= static_cast<double>(MaxNavTileReach)
				&& std::abs(static_cast<double>(point.z)) <= static_cast<double>(MaxNavTileReach);
		}

		// Whether every corner and the vertical extent of `modifier` are finite.
		[[nodiscard]] static bool IsFinite(const NavBakeModifier& modifier)
		{
			bool finite = std::isfinite(modifier.MinY) && std::isfinite(modifier.MaxY);
			for (const glm::vec2& corner : modifier.Corners)
				finite = finite && std::isfinite(corner.x) && std::isfinite(corner.y);
			return finite;
		}

		// The component's settings against its ranges (the registry's, which a file or a patch may have bypassed).
		[[nodiscard]] static Status CheckSettings(const NavigationComponent& navigation)
		{
			if (navigation.AgentTypes.empty() || navigation.AgentTypes.size() > MaxNavAgentTypes)
				return MakeError(ErrorCode::Validation, "it has {} agent types; a Navigation component has 1 to {}", navigation.AgentTypes.size(), MaxNavAgentTypes);
			std::set<std::string_view> names;
			for (const NavAgentType& agent : navigation.AgentTypes)
			{
				if (agent.Name.empty() || agent.Name.size() > MaxNavAgentNameLength || !names.insert(agent.Name).second)
					return MakeError(ErrorCode::Validation, "the agent type '{}' needs a unique name of 1 to {} bytes", agent.Name, MaxNavAgentNameLength);
				if (!IsInRange(agent.Radius, MinNavAgentRadius, MaxNavAgentRadius) || !IsInRange(agent.Height, MinNavAgentHeight, MaxNavAgentHeight)
					|| !IsInRange(agent.MaxSlope, 0.0f, MaxNavAgentSlope) || !IsInRange(agent.MaxStep, 0.0f, MaxNavAgentStep))
				{
					return MakeError(ErrorCode::Validation, "the agent type '{}' has a Radius, Height, MaxSlope or MaxStep outside its range", agent.Name);
				}
			}
			if (!IsInRange(navigation.CellSize, MinNavCellSize, MaxNavCellSize) || !IsInRange(navigation.CellHeight, MinNavCellSize, MaxNavCellSize))
			{
				return MakeError(ErrorCode::Validation, "its cells are {} x {} metres; each is in [{}, {}]", navigation.CellSize, navigation.CellHeight, MinNavCellSize,
					MaxNavCellSize);
			}
			if (!IsInRange(navigation.MinRegionArea, 0.0f, 10000.0f))
				return MakeError(ErrorCode::Validation, "its MinRegionArea is {}; it is in [0, 10000] square metres", navigation.MinRegionArea);
			return {};
		}

		// The box of `halfExtents` round `entity` (a NavModifier's, M73's NavPassage's; see the file comment): the yaw axes from
		// the world rotation's X axis (its Z axis when X points straight up or down), with square roots only.
		static void MakeYawedBox(ConstEntity entity, const glm::vec3& halfExtents, std::array<glm::vec2, 4>& corners, float& minY, float& maxY)
		{
			const glm::mat4 world = TransformSystem::ComputeWorldMatrix(entity);
			const glm::vec3 center(world[3]);
			const glm::quat rotation = TransformSystem::GetWorldRotation(entity);
			const glm::vec3 scale = glm::abs(TransformSystem::GetWorldScale(entity));
			const glm::vec3 rotatedX = rotation * glm::vec3(1.0f, 0.0f, 0.0f);
			glm::vec2 axisX(rotatedX.x, rotatedX.z);
			glm::vec2 axisZ{ 0.0f };
			if (glm::dot(axisX, axisX) > 1.0e-12f)
			{
				axisX /= std::sqrt(glm::dot(axisX, axisX));
				axisZ = glm::vec2(-axisX.y, axisX.x);
			}
			else
			{
				const glm::vec3 rotatedZ = rotation * glm::vec3(0.0f, 0.0f, 1.0f);
				axisZ = glm::vec2(rotatedZ.x, rotatedZ.z);
				const float length = std::sqrt(glm::dot(axisZ, axisZ));
				axisZ = length > 0.0f ? axisZ / length : glm::vec2(0.0f, 1.0f);
				axisX = glm::vec2(axisZ.y, -axisZ.x);
			}
			const glm::vec2 center2(center.x, center.z);
			const glm::vec2 alongX = axisX * (halfExtents.x * scale.x);
			const glm::vec2 alongZ = axisZ * (halfExtents.z * scale.z);
			const float halfHeight = halfExtents.y * scale.y;
			corners = { center2 + alongX + alongZ, center2 + alongX - alongZ, center2 - alongX - alongZ, center2 - alongX + alongZ };
			minY = center.y - halfHeight;
			maxY = center.y + halfHeight;
		}

		// The modifier box of `entity`'s NavModifier (see the file comment).
		static NavBakeModifier MakeModifier(ConstEntity entity, const NavModifierComponent& modifier)
		{
			NavBakeModifier box;
			box.Entity = entity.GetUUID();
			box.Kind = modifier.Kind;
			box.Cost = modifier.Cost;
			MakeYawedBox(entity, modifier.HalfExtents, box.Corners, box.MinY, box.MaxY);
			return box;
		}

		// M73: the box and cost of `entity`'s NavPassage (see the file comment).
		static NavBakePassage MakePassage(ConstEntity entity, const NavPassageComponent& passage)
		{
			NavBakePassage box;
			box.Entity = entity.GetUUID();
			box.Cost = passage.Cost;
			MakeYawedBox(entity, passage.HalfExtents, box.Corners, box.MinY, box.MaxY);
			return box;
		}

		// M73: whether every corner and the vertical extent of `passage` lie within MaxNavMeshCoordinate of the origin, as the
		// mesh's passage table holds them (ValidateNavMeshData).
		[[nodiscard]] static bool IsWithinNavMeshCoordinates(const NavBakePassage& passage)
		{
			bool within = std::abs(passage.MinY) <= MaxNavMeshCoordinate && std::abs(passage.MaxY) <= MaxNavMeshCoordinate;
			for (const glm::vec2& corner : passage.Corners)
				within = within && std::abs(corner.x) <= MaxNavMeshCoordinate && std::abs(corner.y) <= MaxNavMeshCoordinate;
			return within;
		}

		// Whether every corner and the vertical extent of `passage` are finite.
		[[nodiscard]] static bool IsFinite(const NavBakePassage& passage)
		{
			bool finite = std::isfinite(passage.MinY) && std::isfinite(passage.MaxY);
			for (const glm::vec2& corner : passage.Corners)
				finite = finite && std::isfinite(corner.x) && std::isfinite(corner.y);
			return finite;
		}

	}

	namespace Utils {

		// The bake input of `scene` itself (the file comment's list, without the gathering of its islands).
		static Result<NavigationBakeInput> CollectSceneBakeInput(const Scene& scene, const PhysicsLayerTable& layers, AssetManager& assets)
		{
			NavigationBakeInput input;
			bool found = false;
			scene.ForEachCanonical([&input, &found](ConstEntity entity)
			{
				if (found || !entity.IsActive())
					return;
				if (const NavigationComponent* navigation = entity.TryGetComponent<NavigationComponent>())
				{
					input.NavigationEntity = entity.GetUUID();
					input.Settings = *navigation;
					found = true;
				}
			});
			if (!found)
			{
				return std::unexpected(Error(ErrorCode::NotFound, std::format("scene '{}' has no Navigation component on an enabled entity", scene.GetName()))
						.WithHint("add a Navigation component (entity.update {components: {Navigation: {}}}) to an entity of the scene"));
			}
			const std::string navigationEntity = input.NavigationEntity.ToString();
			ENGINE_TRY(WithContext(Utils::CheckSettings(input.Settings), std::format("the Navigation component of {}", navigationEntity)));

			std::set<uint32_t> readLayers;
			for (const std::string& name : input.Settings.Layers)
			{
				const std::optional<uint32_t> index = layers.FindLayer(name);
				if (!index.has_value())
				{
					return std::unexpected(
						Error(ErrorCode::Validation, std::format("the Navigation component of {} names the layer '{}', which the project does not define", navigationEntity, name))
							.WithHint("name layers of the project's Physics.Layers settings, or leave Layers empty to read every layer"));
				}
				readLayers.insert(*index);
			}

			const PhysicsComposition composition = ComposePhysicsBodies(scene, layers);
			for (const PhysicsBodyPlan& plan : composition.Bodies)
			{
				if (!plan.IsCreatable || plan.IsSensor || plan.MotionType != PhysicsMotionType::Static || plan.Origin == PhysicsBodyOrigin::Character)
					continue;
				if (!readLayers.empty() && !readLayers.contains(plan.Layer))
					continue;
				const Result<BodyShapeDescription> description = DescribePhysicsBodyShape(scene, plan, &assets);
				if (!description.has_value())
				{
					input.SkippedBodies.push_back(plan.Owner);
					continue;
				}
				const ConstEntity owner = scene.FindEntityByID(plan.Owner);
				const glm::vec3 position(TransformSystem::ComputeWorldMatrix(owner)[3]);
				const glm::quat rotation = TransformSystem::GetWorldRotation(owner);
				const size_t first = input.Vertices.size();
				for (const ColliderShapeDescription& shape : description->Colliders)
					Utils::AppendPlaced(input, Utils::TriangulateCollider(scene, plan, shape, assets), shape, position, rotation);
				for (size_t vertex = first; vertex < input.Vertices.size(); ++vertex)
				{
					if (!Utils::IsFinite(input.Vertices[vertex]))
					{
						return std::unexpected(Error(ErrorCode::Validation,
							std::format("the static body of {} is placed where a coordinate is not finite: its world transform overflows", plan.Owner.ToString()))
								.WithHint("keep the entity's and its parents' translations and scales within float's range"));
					}
				}
			}

			// M49 (Docs/Decisions/0068-m49-scatter.md decision 3H): every effectively enabled Foliage's colliders, after the bodies.
			std::vector<entt::entity> foliageHolders;
			scene.CollectCanonical<FoliageComponent>(foliageHolders);
			for (const entt::entity handle : foliageHolders)
			{
				const ConstEntity owner(handle, &scene);
				const FoliageComponent& foliage = owner.GetComponent<FoliageComponent>();
				if (!owner.IsActive() || !foliage.Instances.IsValid() || !HasFoliageColliders(foliage))
					continue;
				if (!readLayers.empty() && !readLayers.contains(layers.FindLayer(foliage.CollisionLayer).value_or(0)))
					continue;
				const Result<AssetRef<Asset>> loaded = assets.Load(foliage.Instances.GetHandle());
				const AssetRef<FoliageData> instances = loaded.has_value() ? AssetCast<FoliageData>(*loaded) : nullptr;
				if (instances == nullptr)
				{
					input.SkippedBodies.push_back(owner.GetUUID());
					continue;
				}
				const Result<std::vector<FoliageColliderCell>> cells = DescribeFoliageColliders(owner, *instances, &assets);
				if (!cells.has_value())
				{
					input.SkippedBodies.push_back(owner.GetUUID());
					continue;
				}
				const glm::vec3 position(TransformSystem::ComputeWorldMatrix(owner)[3]);
				const glm::quat rotation = TransformSystem::GetWorldRotation(owner);
				const size_t first = input.Vertices.size();
				for (const FoliageColliderCell& cell : *cells)
				{
					// A foliage collider is never a convex hull, the one geometry whose triangulation reads its body's plan.
					for (const ColliderShapeDescription& shape : cell.Shape.Colliders)
						Utils::AppendPlaced(input, Utils::TriangulateCollider(scene, PhysicsBodyPlan{}, shape, assets), shape, position, rotation);
				}
				for (size_t vertex = first; vertex < input.Vertices.size(); ++vertex)
				{
					if (!Utils::IsFinite(input.Vertices[vertex]))
					{
						return std::unexpected(Error(ErrorCode::Validation,
							std::format("the foliage of {} is placed where a coordinate is not finite: its world transform overflows", owner.GetUUID().ToString()))
								.WithHint("keep the entity's and its parents' translations and scales within float's range"));
					}
				}
			}

			std::optional<UUID> unplaced;
			scene.ForEachCanonical([&input, &unplaced](ConstEntity entity)
			{
				if (unplaced.has_value() || !entity.IsActive())
					return;
				if (const NavModifierComponent* modifier = entity.TryGetComponent<NavModifierComponent>())
				{
					input.Modifiers.push_back(Utils::MakeModifier(entity, *modifier));
					if (!Utils::IsFinite(input.Modifiers.back()))
						unplaced = entity.GetUUID();
				}
			});
			if (unplaced.has_value())
			{
				return std::unexpected(Error(ErrorCode::Validation,
					std::format("the NavModifier of {} is placed where a coordinate is not finite: its world transform overflows", unplaced->ToString()))
						.WithHint("keep the entity's and its parents' translations and scales within float's range"));
			}

			// M51: every effectively enabled NavLink, in canonical order, its start at the entity's world position and its end
			// through its world transform.
			std::optional<UUID> unplacedLink;
			std::optional<UUID> farLink;
			scene.ForEachCanonical([&input, &unplacedLink, &farLink](ConstEntity entity)
			{
				if (unplacedLink.has_value() || farLink.has_value() || !entity.IsActive())
					return;
				if (const NavLinkComponent* link = entity.TryGetComponent<NavLinkComponent>())
				{
					const glm::mat4 world = TransformSystem::ComputeWorldMatrix(entity);
					NavBakeLink baked;
					baked.Entity = entity.GetUUID();
					baked.Start = glm::vec3(world[3]);
					baked.End = glm::vec3(world * glm::vec4(link->End, 1.0f));
					baked.Radius = link->Radius;
					baked.Bidirectional = link->Bidirectional;
					baked.Cost = link->Cost;
					baked.AgentTypes = link->AgentTypes;
					baked.Kind = link->Kind;
					if (!Utils::IsFinite(baked.Start) || !Utils::IsFinite(baked.End))
						unplacedLink = entity.GetUUID();
					else if (!Utils::IsWithinNavReach(baked.Start) || !Utils::IsWithinNavReach(baked.End))
						farLink = entity.GetUUID();
					input.Links.push_back(std::move(baked));
				}
			});
			if (unplacedLink.has_value())
			{
				return std::unexpected(Error(ErrorCode::Validation,
					std::format("the NavLink of {} is placed where a coordinate is not finite: its world transform overflows", unplacedLink->ToString()))
						.WithHint("keep the entity's and its parents' translations and scales within float's range"));
			}
			if (farLink.has_value())
			{
				return std::unexpected(Error(ErrorCode::Validation,
					std::format("the NavLink of {} lies beyond {} metres of the origin along X or Z, past the navigation grid's reach", farLink->ToString(), MaxNavTileReach))
						.WithHint("move the NavLink and its End to the walkable geometry within 16,384 m of the origin"));
			}
			for (const NavBakeLink& link : input.Links)
				ENGINE_TRY(Utils::CheckLink(link));

			// M73: every effectively enabled NavPassage, in canonical order, its box as a NavModifier's; its box is stored in the
			// mesh's passage table, so it lies within MaxNavMeshCoordinate of the origin (the W73.1 review's finding 8).
			std::optional<UUID> unplacedPassage;
			std::optional<UUID> farPassage;
			scene.ForEachCanonical([&input, &unplacedPassage, &farPassage](ConstEntity entity)
			{
				if (unplacedPassage.has_value() || farPassage.has_value() || !entity.IsActive())
					return;
				if (const NavPassageComponent* passage = entity.TryGetComponent<NavPassageComponent>())
				{
					input.Passages.push_back(Utils::MakePassage(entity, *passage));
					if (!Utils::IsFinite(input.Passages.back()))
						unplacedPassage = entity.GetUUID();
					else if (!Utils::IsWithinNavMeshCoordinates(input.Passages.back()))
						farPassage = entity.GetUUID();
				}
			});
			if (unplacedPassage.has_value())
			{
				return std::unexpected(Error(ErrorCode::Validation,
					std::format("the NavPassage of {} is placed where a coordinate is not finite: its world transform overflows", unplacedPassage->ToString()))
						.WithHint("keep the entity's and its parents' translations and scales within float's range"));
			}
			if (farPassage.has_value())
			{
				return std::unexpected(Error(ErrorCode::Validation,
					std::format("the NavPassage of {} has a box reaching beyond {} metres of the origin, which a navigation mesh cannot hold", farPassage->ToString(),
						MaxNavMeshCoordinate))
						.WithHint("move the NavPassage to the doorway it marks"));
			}
			for (const NavBakePassage& passage : input.Passages)
			{
				if (!(passage.Cost >= 1.0f && passage.Cost <= MaxNavAreaCost))
				{
					return MakeError(ErrorCode::Validation, "the NavPassage of {} has the Cost {}; a passage's cost is in [1, {}]", passage.Entity.ToString(), passage.Cost,
						MaxNavAreaCost);
				}
			}
			return input;
		}

		// Whether `scene` holds a Navigation component on an effectively enabled entity (the world's own: a placement leaves an
		// island's out).
		static bool HasNavigation(const Scene& scene)
		{
			bool found = false;
			scene.ForEachCanonical([&found](ConstEntity entity)
			{
				found = found || (entity.IsActive() && entity.HasComponent<NavigationComponent>());
			});
			return found;
		}

		// The SubScene anchors whose islands a world's bake gathers (M51's W51.4, Docs/Decisions/0070-m51-tiled-navigation.md
		// decision 3C): every effectively enabled entity whose SubScene names a scene, in canonical order.
		static std::vector<UUID> FindIslandAnchors(const Scene& scene)
		{
			std::vector<UUID> anchors;
			scene.ForEachCanonical([&anchors](ConstEntity entity)
			{
				if (!entity.IsActive())
					return;
				if (const SubSceneComponent* subScene = entity.TryGetComponent<SubSceneComponent>(); subScene != nullptr && subScene->Scene.GetHandle().IsValid())
					anchors.push_back(entity.GetUUID());
			});
			return anchors;
		}

		// Places the island of each of `anchors` in `world`, a bake-only copy of the scene, from the island's saved scene asset
		// (as an export loads it) through M50's PlaceSubScene: ids derived from the anchor, the anchor's transform, and the
		// settings rule that leaves the island's Navigation out. `islands` receives each placement. Errors, naming the anchor:
		// the asset's load error, an asset that is not a scene, and the placement's errors.
		static Status PlaceIslands(Scene& world, const std::vector<UUID>& anchors, AssetManager& assets, std::vector<NavBakeIsland>& islands)
		{
			for (const UUID id : anchors)
			{
				const Entity anchor = world.FindEntityByID(id);
				const AssetHandle handle = anchor.GetComponent<SubSceneComponent>().Scene.GetHandle();
				const std::string context = std::format("the island of the SubScene of {}", id.ToString());
				ENGINE_TRY_ASSIGN(const AssetRef<Asset> loaded, WithContext(assets.Load(handle), context));
				const AssetRef<SceneData> island = AssetCast<SceneData>(loaded);
				if (island == nullptr || island->Document == nullptr)
				{
					return std::unexpected(Error(ErrorCode::Validation, std::format("{}: the asset {} is not a scene", context, handle))
							.WithHint("name a scene in the SubScene's Scene field"));
				}
				SubScenePlacementOptions options;
				options.SourcePath = assets.GetReferencePath(handle);
				LoadReport report;
				ENGINE_TRY_ASSIGN(SubScenePlacement placement, WithContext(PlaceSubScene(world, anchor, *island->Document, options, report), context));
				islands.push_back(NavBakeIsland{ .Anchor = id,
					.Path = std::move(options.SourcePath),
					.Entities = std::move(placement.Entities),
					.Roots = std::move(placement.Roots) });
			}
			return {};
		}

	}

	NavigationBakeScene::NavigationBakeScene() = default;
	NavigationBakeScene::~NavigationBakeScene() = default;
	NavigationBakeScene::NavigationBakeScene(NavigationBakeScene&& other) noexcept = default;

	const Scene& NavigationBakeScene::GetScene() const
	{
		return m_Copy != nullptr ? *m_Copy : *m_Source;
	}

	Result<NavigationBakeScene> NavigationBakeScene::Create(const Scene& scene, AssetManager& assets)
	{
		NavigationBakeScene read;
		read.m_Source = &scene;
		const std::vector<UUID> anchors = Utils::FindIslandAnchors(scene);
		if (anchors.empty() || !Utils::HasNavigation(scene))
			return read;
		// A world scene (M51's W51.4, decision 3C): a bake-only copy of the scene with every anchor's island placed, so the
		// world's one mesh covers its islands and an island's saved edit makes it stale.
		ENGINE_TRY_ASSIGN(const Json document, SceneSerializer::ToJson(scene));
		read.m_Ids = CreateScope<UUIDGenerator>(UUIDGenerator::CreateDeterministic(scene.GetSeed()));
		read.m_Copy = Scene::Create({ .Name = scene.GetName(), .Seed = scene.GetSeed(), .Registry = &scene.GetTypeRegistry(), .IdGenerator = read.m_Ids.get() });
		LoadReport report;
		ENGINE_TRY(WithContext(SceneSerializer::FromJson(*read.m_Copy, document, LoadOptions{}, report), std::format("the bake-only copy of scene '{}'", scene.GetName())));
		ENGINE_TRY(Utils::PlaceIslands(*read.m_Copy, anchors, assets, read.m_Islands));
		return read;
	}

	Result<NavigationBakeInput> CollectNavigationBakeInput(const Scene& scene, const PhysicsLayerTable& layers, AssetManager& assets)
	{
		ENGINE_TRY_ASSIGN(const NavigationBakeScene read, NavigationBakeScene::Create(scene, assets));
		return CollectNavigationBakeInput(read, layers, assets);
	}

	Result<NavigationBakeInput> CollectNavigationBakeInput(const NavigationBakeScene& scene, const PhysicsLayerTable& layers, AssetManager& assets)
	{
		return Utils::CollectSceneBakeInput(scene.GetScene(), layers, assets);
	}

	Buffer SerializeNavigationBakeInput(const NavigationBakeInput& input)
	{
		BinaryWriter writer;
		writer.WriteU32(NavigationBakeInputVersion);
		const NavigationComponent& settings = input.Settings;
		writer.WriteU32(static_cast<uint32_t>(settings.AgentTypes.size()));
		for (const NavAgentType& agent : settings.AgentTypes)
		{
			writer.WriteString(agent.Name);
			for (const float value : { agent.Radius, agent.Height, agent.MaxSlope, agent.MaxStep })
				writer.WriteF32(value);
		}
		writer.WriteU32(static_cast<uint32_t>(settings.Layers.size()));
		for (const std::string& layer : settings.Layers)
			writer.WriteString(layer);
		for (const float value : { settings.CellSize, settings.CellHeight, settings.MinRegionArea })
			writer.WriteF32(value);
		writer.WriteU64(input.Vertices.size());
		for (const glm::vec3& vertex : input.Vertices)
		{
			for (glm::length_t axis = 0; axis < 3; ++axis)
				writer.WriteF32(vertex[axis]);
		}
		writer.WriteU64(input.Indices.size());
		for (const uint32_t index : input.Indices)
			writer.WriteU32(index);
		writer.WriteU32(static_cast<uint32_t>(input.Modifiers.size()));
		for (const NavBakeModifier& modifier : input.Modifiers)
		{
			writer.WriteU8(static_cast<uint8_t>(modifier.Kind));
			// A NotWalkable or HeightBands box's Cost is never read by the bake, so it never makes a mesh stale.
			if (modifier.Kind == NavModifierKind::Cost)
				writer.WriteF32(modifier.Cost);
			for (const glm::vec2& corner : modifier.Corners)
			{
				writer.WriteF32(corner.x);
				writer.WriteF32(corner.y);
			}
			writer.WriteF32(modifier.MinY);
			writer.WriteF32(modifier.MaxY);
		}
		// The links (M51), a block written only when the scene has links, so a scene without links hashes as before and its
		// committed mesh stays current (NavigationBakeInputVersion stays 1).
		if (!input.Links.empty())
		{
			writer.WriteU32(static_cast<uint32_t>(input.Links.size()));
			for (const NavBakeLink& link : input.Links)
			{
				writer.WriteU64(link.Entity.GetValue());
				for (const glm::vec3& end : { link.Start, link.End })
				{
					for (glm::length_t axis = 0; axis < 3; ++axis)
						writer.WriteF32(end[axis]);
				}
				writer.WriteF32(link.Radius);
				writer.WriteU8(link.Bidirectional ? 1 : 0);
				writer.WriteF32(link.Cost);
				writer.WriteU32(static_cast<uint32_t>(link.AgentTypes.size()));
				for (const std::string& agent : link.AgentTypes)
					writer.WriteString(agent);
				writer.WriteString(link.Kind);
			}
		}
		// The passages (M73), a tagged block written only when the scene has passages, so a scene without them hashes as before
		// and its committed mesh stays current (NavigationBakeInputVersion stays 1).
		if (!input.Passages.empty())
		{
			writer.WriteU32(NavBakePassagesTag);
			writer.WriteU32(static_cast<uint32_t>(input.Passages.size()));
			for (const NavBakePassage& passage : input.Passages)
			{
				writer.WriteU64(passage.Entity.GetValue());
				for (const glm::vec2& corner : passage.Corners)
				{
					writer.WriteF32(corner.x);
					writer.WriteF32(corner.y);
				}
				writer.WriteF32(passage.MinY);
				writer.WriteF32(passage.MaxY);
				writer.WriteF32(passage.Cost);
			}
		}
		return writer.TakeBuffer();
	}

	uint64_t HashNavigationBakeInput(const NavigationBakeInput& input)
	{
		return XXH64(SerializeNavigationBakeInput(input));
	}

}
