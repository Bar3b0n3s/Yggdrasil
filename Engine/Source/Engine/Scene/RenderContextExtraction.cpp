#include "EnginePCH.h"
#include "Engine/Scene/RenderContextExtraction.h"

#include "Engine/Core/DetMath.h"
#include "Engine/Core/Hash.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/RenderStaticSet.h"
#include "Engine/Scene/Components/DirectionalLightComponent.h"
#include "Engine/Scene/Components/EnvironmentComponent.h"
#include "Engine/Scene/Components/FogComponent.h"
#include "Engine/Scene/Components/PostProcessComponent.h"
#include "Engine/Scene/Components/RenderLayerComponent.h"
#include "Engine/Scene/Components/SkyComponent.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Components/WaterComponent.h"
#include "Engine/Scene/Components/WeatherComponent.h"
#include "Engine/Scene/Components/WindComponent.h"
#include "Engine/Scene/DecalSets.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/RenderLayers.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SubScenes.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace Engine {

	namespace Utils {

		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decisions 3C and 3K): the render origin a context scene is
		// extracted at: the view's under the identity placement, else the view's origin taken into the scene's space by the
		// placement's inverse, in double, on the grid, so the scene's items are relative to an origin near where they draw.
		static glm::dvec3 SelectContextOrigin(const glm::mat4& placement, const glm::dvec3& viewOrigin)
		{
			if (placement == glm::mat4(1.0f))
				return viewOrigin;
			return SelectRenderOrigin(glm::dvec3(glm::inverse(glm::dmat4(placement)) * glm::dvec4(viewOrigin, 1.0)), std::nullopt);
		}

		// M68 (decisions 3C and 3K): the placement from a context scene's render space (origin `sourceOrigin`) into the view's
		// (origin `viewOrigin`), T(-viewOrigin) * placement * T(sourceOrigin) in double, rounded once: the placement itself at
		// equal origins of 0, and the identity under the identity placement.
		static glm::mat4 MakeRenderSpacePlacement(const glm::mat4& placement, const glm::dvec3& sourceOrigin, const glm::dvec3& viewOrigin)
		{
			glm::dmat4 matrix(placement);
			matrix[3] = glm::dvec4(glm::dvec3(matrix * glm::dvec4(sourceOrigin, 1.0)) - viewOrigin, 1.0);
			return glm::mat4(matrix);
		}

		// M68 (decision 3C): a foliage item of a context scene placed by `placement` (absolute, in double) into the view, its World
		// relative to its new cell: the item's absolute matrix (its World's translation plus Cell times StaticCellSize) placed, the
		// cell of its translation taken, the rest relative to it.
		static void PlaceFoliageItem(FoliageItem& item, const glm::mat4& placement)
		{
			const double cellSize = static_cast<double>(StaticCellSize);
			glm::dmat4 world(item.World);
			world[3] = glm::dvec4(glm::dvec3(item.Cell) * cellSize + glm::dvec3(glm::vec3(item.World[3])), 1.0);
			const glm::dmat4 placed = glm::dmat4(placement) * world;
			const glm::dvec3 translation(placed[3]);
			// Render extraction's cell rule: a non-finite coordinate in cell 0, a huge one clamped to the int32 range.
			const auto coordinate = [cellSize](double value)
			{
				if (!std::isfinite(value))
					return 0;
				constexpr double Lowest = static_cast<double>(std::numeric_limits<int32_t>::min());
				constexpr double Highest = static_cast<double>(std::numeric_limits<int32_t>::max());
				return static_cast<int32_t>(std::clamp(std::floor(value / cellSize), Lowest, Highest));
			};
			item.Cell = glm::ivec3(coordinate(translation.x), coordinate(translation.y), coordinate(translation.z));
			item.World = glm::mat4(placed);
			item.World[3] = glm::vec4(glm::vec3(translation - glm::dvec3(item.Cell) * cellSize), 1.0f);
		}

		// M59 (the W59.1 review's finding 3): ReceiveDecals of `snapshot`'s mesh, terrain and Foliage items, each resolved on its
		// entity in `scene` (ResolveReceiveDecals; an item whose entity `scene` does not hold receives decals).
		static void ResolveSnapshotReceiveDecals(RenderSnapshot& snapshot, const Scene& scene)
		{
			const auto receives = [&scene](UUID id)
			{
				const ConstEntity entity = scene.FindEntityByID(id);
				return !entity.IsValid() || ResolveReceiveDecals(entity);
			};
			for (MeshDrawItem& item : snapshot.Meshes)
				item.ReceiveDecals = receives(item.Entity);
			for (TerrainItem& item : snapshot.Terrains)
				item.ReceiveDecals = receives(item.Entity);
			for (FoliageItem& item : snapshot.Foliage)
				item.ReceiveDecals = receives(item.Entity);
		}

		// The world matrix of `entity` as the last transform update left it.
		static glm::mat4 GetContextWorldMatrix(const Scene& scene, entt::entity entity)
		{
			const WorldTransformComponent* world = scene.GetRegistry().try_get<WorldTransformComponent>(entity);
			return world != nullptr ? world->Matrix : glm::mat4(1.0f);
		}

		// True when `scene` has an effectively enabled entity holding T.
		template<typename T>
		static bool HasEnabled(const Scene& scene)
		{
			std::vector<entt::entity> holders;
			scene.CollectCanonical<T>(holders);
			return std::ranges::any_of(holders, [&scene](entt::entity holder)
			{
				return ConstEntity(holder, &scene).IsActive();
			});
		}

		// True when `scene` has an effectively enabled Water whose Shape is Ocean: what placement leaves out of an island (decision
		// 3D), so the world's waters do not show around it.
		static bool HasEnabledOcean(const Scene& scene)
		{
			std::vector<entt::entity> holders;
			scene.CollectCanonical<WaterComponent>(holders);
			return std::ranges::any_of(holders, [&scene](entt::entity holder)
			{
				const ConstEntity water(holder, &scene);
				return water.IsActive() && water.GetComponent<WaterComponent>().Shape == WaterShape::Ocean;
			});
		}

		// The effectively enabled anchors of `scene` with a Scene other than `worldAsset` (a world naming itself, which
		// SUBSCENE_NESTED reports), in canonical order.
		static std::vector<ConstEntity> CollectContextAnchors(const Scene& scene, AssetHandle worldAsset)
		{
			std::vector<entt::entity> holders;
			scene.CollectCanonical<SubSceneComponent>(holders);
			std::vector<ConstEntity> anchors;
			for (const entt::entity holder : holders)
			{
				const ConstEntity anchor(holder, &scene);
				const AssetHandle island = anchor.GetComponent<SubSceneComponent>().Scene.GetHandle();
				if (anchor.IsActive() && island.IsValid() && island != worldAsset)
					anchors.push_back(anchor);
			}
			return anchors;
		}

		// The Proxy `anchor` names, when it names another entity.
		static void AddContextProxy(ConstEntity anchor, std::vector<UUID>& hidden)
		{
			const UUID proxy = anchor.GetComponent<SubSceneComponent>().Proxy;
			if (proxy.IsValid() && proxy != anchor.GetUUID() && std::ranges::find(hidden, proxy) == hidden.end())
				hidden.push_back(proxy);
		}

		// Every entity of the subtrees `roots` name in `scene` (those that exist).
		static std::set<UUID> CollectHiddenSubtrees(const Scene& scene, std::span<const UUID> roots)
		{
			std::set<UUID> hidden;
			std::vector<UUID> pending(roots.begin(), roots.end());
			while (!pending.empty())
			{
				const UUID id = pending.back();
				pending.pop_back();
				const ConstEntity entity = scene.FindEntityByID(id);
				if (!entity || !hidden.insert(id).second)
					continue;
				for (const UUID child : entity.GetChildren())
					pending.push_back(child);
			}
			return hidden;
		}

		// The nearest RenderLayer on `entity` or an ancestor (ResolveRenderLayerMask's walk), null without one.
		static const RenderLayerComponent* FindNearestRenderLayer(ConstEntity entity)
		{
			for (ConstEntity current = entity; current.IsValid(); current = current.GetParent())
			{
				if (const RenderLayerComponent* layer = current.TryGetComponent<RenderLayerComponent>())
					return layer;
			}
			return nullptr;
		}

		// The layer the island of `anchor` inherits (RenderContextScene::AnchorLayer).
		static std::optional<std::string> FindAnchorLayer(ConstEntity anchor)
		{
			const RenderLayerComponent* layer = FindNearestRenderLayer(anchor);
			return layer != nullptr ? std::optional<std::string>(layer->Layer) : std::nullopt;
		}

		// The mask an island's entities without a RenderLayer of their own inherit from its anchor's layer `layer` against the
		// project's list `layers`, as ResolveRenderLayerMask resolves the anchor's: DefaultRenderLayerMask without a layer and
		// for a name the list does not declare.
		static uint32_t ResolveAnchorLayerMask(const std::optional<std::string>& layer, std::span<const std::string> layers)
		{
			const uint32_t bit = layer.has_value() ? FindRenderLayerBit(*layer, layers) : 0;
			return bit != 0 ? bit : DefaultRenderLayerMask;
		}

		// Whether the item of `entity`, an entity of the context scene `scene`, takes the mask its island inherits: no RenderLayer
		// on it or an ancestor in `scene` (`layered`: whether `scene` holds a RenderLayer at all, HasRenderLayers).
		static bool InheritsAnchorLayer(const Scene& scene, bool layered, UUID entity)
		{
			if (!layered)
				return true;
			const ConstEntity found = scene.FindEntityByID(entity);
			return found.IsValid() && FindNearestRenderLayer(found) == nullptr;
		}

		// `entity` salted by `salt` (when valid), so the items of two placements of one scene have distinct entities.
		static UUID SaltContextEntity(UUID salt, UUID entity)
		{
			return salt.IsValid() && entity.IsValid() ? DeriveSubSceneEntityID(salt, entity) : entity;
		}

		// The PickTable id of `entity` in `view`: its existing entry, else a new one (PickTable holds no duplicate).
		static uint32_t GetContextPickId(RenderSnapshot& view, UUID entity)
		{
			const auto found = std::ranges::find(view.PickTable, entity);
			if (found != view.PickTable.end())
				return static_cast<uint32_t>(found - view.PickTable.begin()) + 1;
			view.PickTable.push_back(entity);
			return static_cast<uint32_t>(view.PickTable.size());
		}

	}

	std::vector<RenderContextScene> PlanRenderContext(const Scene& world, AssetHandle worldAsset, bool activeIsWorld, AssetHandle activeAsset,
		const std::function<const Scene*(AssetHandle)>& findIsland)
	{
		std::vector<RenderContextScene> plan;
		const std::vector<ConstEntity> anchors = Utils::CollectContextAnchors(world, worldAsset);
		if (activeIsWorld)
		{
			for (const ConstEntity anchor : anchors)
			{
				const Scene* island = findIsland(anchor.GetComponent<SubSceneComponent>().Scene.GetHandle());
				if (island == nullptr)
					continue;
				plan.push_back(RenderContextScene{ .Source = island,
					.Placement = Utils::GetContextWorldMatrix(world, anchor.GetHandle()),
					.PickAs = anchor.GetUUID(),
					.Salt = anchor.GetUUID(),
					.LendsSettings = false,
					.Hidden = {},
					.AnchorLayer = Utils::FindAnchorLayer(anchor) });
			}
			return plan;
		}
		if (!activeAsset.IsValid() || activeAsset == worldAsset)
			return plan;
		const auto first = std::ranges::find_if(anchors, [activeAsset](ConstEntity anchor)
		{
			return anchor.GetComponent<SubSceneComponent>().Scene.GetHandle() == activeAsset;
		});
		if (first == anchors.end())
			return plan;
		const glm::mat4 toIsland = glm::inverse(Utils::GetContextWorldMatrix(world, first->GetHandle()));
		plan.push_back(RenderContextScene{ .Source = &world,
			.Placement = toIsland,
			.PickAs = UUID(),
			.Salt = first->GetUUID(),
			.LendsSettings = true,
			.Hidden = {},
			.AnchorLayer = std::nullopt });
		Utils::AddContextProxy(*first, plan.front().Hidden);
		for (const ConstEntity anchor : anchors)
		{
			const AssetHandle handle = anchor.GetComponent<SubSceneComponent>().Scene.GetHandle();
			if (handle == activeAsset)
				continue;
			const Scene* island = findIsland(handle);
			if (island == nullptr)
				continue;
			Utils::AddContextProxy(anchor, plan.front().Hidden);
			plan.push_back(RenderContextScene{ .Source = island,
				.Placement = toIsland * Utils::GetContextWorldMatrix(world, anchor.GetHandle()),
				.PickAs = UUID(),
				.Salt = anchor.GetUUID(),
				.LendsSettings = false,
				.Hidden = {},
				.AnchorLayer = Utils::FindAnchorLayer(anchor) });
		}
		return plan;
	}

	RenderContextResult AppendRenderContext(RenderSnapshot& view, const Scene& viewScene, std::span<const RenderContextScene> scenes,
		const RenderExtractionRequest& request, RenderContextCache* cache)
	{
		RenderContextResult result;
		RenderExtractionRequest contextRequest = request;
		contextRequest.SelectedEntities.clear();
		// M59 (the W59.1 review's finding 3): when the view's scene or a context scene holds a decal, the NoDecals tag is resolved
		// for the dynamic items of every scene of the view, as play's one runtime scene resolves it, a scene without a decal of
		// its own (whose extraction skipped the walk) included.
		const bool decals = HasDecals(viewScene) || std::ranges::any_of(scenes, [](const RenderContextScene& context)
		{
			return context.Source != nullptr && HasDecals(*context.Source);
		});
		if (decals && !HasDecals(viewScene))
			Utils::ResolveSnapshotReceiveDecals(view, viewScene);
		std::vector<Ref<const RenderStaticCell>> cells;
		if (view.StaticSet != nullptr)
			cells = view.StaticSet->Cells;
		const size_t viewCells = cells.size();
		std::vector<RenderSnapshot> sources;
		std::vector<std::set<UUID>> hiddenSets;
		// Per context scene: the mask its island's entities without a RenderLayer of their own inherit (the landing's merge review,
		// finding 5: in play they are the anchor's children), and, for an island that inherits a layer, whether it holds a
		// RenderLayer at all (HasRenderLayers; 0 otherwise, where it is never read).
		std::vector<uint32_t> inherited;
		std::vector<uint8_t> layeredScenes;
		sources.reserve(scenes.size());
		hiddenSets.reserve(scenes.size());
		inherited.reserve(scenes.size());
		layeredScenes.reserve(scenes.size());
		// What the static decisions depend on (RenderContextCache): the cells in visiting order, each scene's shape, the hidden.
		std::vector<Ref<const RenderStaticCell>> considered(cells.begin(), cells.end());
		std::vector<uint64_t> shape;
		std::vector<UUID> hiddenRoots;
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decisions 3C and 3K): each scene's placement from its render
		// space into the view's.
		std::vector<glm::mat4> placements;
		placements.reserve(scenes.size());
		for (const RenderContextScene& context : scenes)
		{
			// M68: extracted at an origin near where it draws (SelectContextOrigin), placed by the render-space placement.
			contextRequest.Origin = Utils::SelectContextOrigin(context.Placement, view.Origin);
			contextRequest.PreviousOrigin.reset();
			placements.push_back(Utils::MakeRenderSpacePlacement(context.Placement, *contextRequest.Origin, view.Origin));
			// A context scene that does not extract is left out (an empty snapshot); the view's own scene draws as before.
			bool extracted = false;
			if (context.Source != nullptr)
			{
				if (Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(*context.Source, contextRequest); snapshot)
				{
					if (decals && !HasDecals(*context.Source))
						Utils::ResolveSnapshotReceiveDecals(*snapshot, *context.Source); // M59: its unsalted entities
					sources.push_back(std::move(*snapshot));
					extracted = true;
				}
			}
			if (!extracted)
				sources.emplace_back();
			hiddenSets.push_back(extracted ? Utils::CollectHiddenSubtrees(*context.Source, context.Hidden) : std::set<UUID>{});
			inherited.push_back(Utils::ResolveAnchorLayerMask(context.AnchorLayer, request.RenderLayers));
			layeredScenes.push_back(extracted && inherited.back() != DefaultRenderLayerMask && HasRenderLayers(*context.Source) ? 1 : 0);
			const RenderSnapshot& source = sources.back();
			const size_t before = considered.size();
			if (source.StaticSet != nullptr)
				considered.insert(considered.end(), source.StaticSet->Cells.begin(), source.StaticSet->Cells.end());
			// The review of W50.3 (finding 3): the hidden items are the hidden roots' subtrees, which an edit of the context scene
			// can change without changing a cell or a root, so its revision is in the key.
			shape.push_back(extracted ? context.Source->GetRevision() : 0);
			shape.push_back(extracted && context.Placement == glm::mat4(1.0f) ? 1 : 0);
			shape.push_back(considered.size() - before);
			shape.push_back(context.Hidden.size());
			shape.push_back(inherited.back());
			hiddenRoots.insert(hiddenRoots.end(), context.Hidden.begin(), context.Hidden.end());
		}
		const bool cached = cache != nullptr && cache->ViewScene == &viewScene && cache->ViewRevision == viewScene.GetRevision()
			&& cache->Considered == considered && cache->Shape == shape && cache->Hidden == hiddenRoots;
		std::vector<uint8_t> byReference;
		if (cached)
			byReference = cache->ByReference;
		else
		{
			// A context cell joins by reference under the identity placement unless it holds a hidden item, an item taking the mask
			// its island inherits (the cell is the island's own, with its own masks), an entity of the view's scene or one of a cell
			// joined before it: its entities then name one scene, so a static pick of one resolves to it.
			std::set<const RenderStaticCell*> present;
			for (const Ref<const RenderStaticCell>& cell : cells)
				present.insert(cell.get());
			std::set<UUID> joined;
			for (size_t index = 0; index < scenes.size(); ++index)
			{
				const RenderSnapshot& source = sources[index];
				if (source.StaticSet == nullptr)
					continue;
				const bool identity = scenes[index].Placement == glm::mat4(1.0f);
				const bool inherits = inherited[index] != DefaultRenderLayerMask;
				const Scene* island = scenes[index].Source;
				const bool layered = layeredScenes[index] != 0;
				for (const Ref<const RenderStaticCell>& cell : source.StaticSet->Cells)
				{
					if (cell == nullptr)
					{
						byReference.push_back(0);
						continue;
					}
					const bool shared = std::ranges::any_of(cell->PickTable, [&viewScene, &joined, &hidden = hiddenSets[index]](UUID entity)
					{
						return hidden.contains(entity) || joined.contains(entity) || viewScene.FindEntityByID(entity).IsValid();
					});
					const bool relayered = inherits && std::ranges::any_of(cell->Items, [island, layered](const MeshDrawItem& item)
					{
						return Utils::InheritsAnchorLayer(*island, layered, item.Entity);
					});
					const bool reference = identity && !relayered && (present.contains(cell.get()) || !shared);
					byReference.push_back(reference ? 1 : 0);
					if (reference && present.insert(cell.get()).second)
						joined.insert(cell->PickTable.begin(), cell->PickTable.end());
				}
			}
			if (cache != nullptr)
			{
				cache->ViewScene = &viewScene;
				cache->ViewRevision = viewScene.GetRevision();
				cache->Considered = std::move(considered);
				cache->Shape = std::move(shape);
				cache->Hidden = std::move(hiddenRoots);
				cache->ByReference = byReference;
			}
		}

		std::set<const RenderStaticCell*> inSet;
		for (const Ref<const RenderStaticCell>& cell : cells)
			inSet.insert(cell.get());
		size_t decision = 0;
		for (size_t index = 0; index < scenes.size(); ++index)
		{
			const RenderContextScene& context = scenes[index];
			const RenderSnapshot& source = sources[index];
			const std::set<UUID>& hidden = hiddenSets[index];
			const glm::mat4& placement = placements[index]; // M68: from the scene's render space into the view's
			const uint32_t pickId = context.PickAs.IsValid() ? Utils::GetContextPickId(view, context.PickAs) : 0;
			// The mask of an item of `entity` whose own is `own`: the one its island inherits where no RenderLayer is above it there.
			const auto layerOf = [&context, inheritedMask = inherited[index], layered = layeredScenes[index] != 0](UUID entity, uint32_t own)
			{
				const bool inherits = inheritedMask != DefaultRenderLayerMask && Utils::InheritsAnchorLayer(*context.Source, layered, entity);
				return inherits ? inheritedMask : own;
			};
			const auto addMesh = [&view, &context, &result, &hidden, &layerOf, pickId, &placement](const MeshDrawItem& item)
			{
				if (hidden.contains(item.Entity))
					return;
				MeshDrawItem placed = item;
				placed.World = placement * item.World;
				placed.PreviousWorld.reset();
				placed.LayerMask = layerOf(item.Entity, item.LayerMask);
				placed.Entity = Utils::SaltContextEntity(context.Salt, item.Entity);
				placed.PickId = pickId;
				view.Meshes.push_back(std::move(placed));
				++result.Items;
			};
			for (const MeshDrawItem& item : source.Meshes)
				addMesh(item);
			for (const TerrainItem& item : source.Terrains)
			{
				if (hidden.contains(item.Entity))
					continue;
				TerrainItem placed = item;
				placed.World = placement * item.World;
				placed.LayerMask = layerOf(item.Entity, item.LayerMask);
				placed.Entity = Utils::SaltContextEntity(context.Salt, item.Entity);
				placed.PickId = pickId;
				view.Terrains.push_back(std::move(placed));
				++result.Items;
			}
			// M49 (phase 9's ledger, at its merge): each Foliage at its context placement, beside the mesh items, salted as they are,
			// so the renderer builds its cells from the placed item. Its cells' pick tables name the salted entity, which the view's
			// scene does not hold, so a click on a context instance selects nothing (its cells are not among result.Cells).
			for (const FoliageItem& item : source.Foliage)
			{
				if (hidden.contains(item.Entity))
					continue;
				FoliageItem placed = item;
				Utils::PlaceFoliageItem(placed, context.Placement); // M68: cell-anchored, placed absolute
				placed.LayerMask = layerOf(item.Entity, item.LayerMask);
				placed.Entity = Utils::SaltContextEntity(context.Salt, item.Entity);
				view.Foliage.push_back(std::move(placed));
				++result.Items;
			}
			// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3D): each decal at its context placement, salted as the
			// meshes are, so a context island's decals draw where its meshes and terrains do (each item's ReceiveDecals rides with it).
			for (const DecalItem& item : source.Decals)
			{
				if (hidden.contains(item.Entity))
					continue;
				DecalItem placed = item;
				placed.World = placement * item.World;
				placed.LayerMask = layerOf(item.Entity, item.LayerMask);
				placed.Entity = Utils::SaltContextEntity(context.Salt, item.Entity);
				view.Decals.push_back(placed);
				++result.Items;
			}
			if (source.StaticSet != nullptr)
			{
				for (const Ref<const RenderStaticCell>& cell : source.StaticSet->Cells)
				{
					const bool reference = decision < byReference.size() && byReference[decision] != 0;
					++decision;
					if (cell == nullptr)
						continue;
					if (reference)
					{
						if (!inSet.insert(cell.get()).second)
							continue;
						cells.push_back(cell);
						result.Cells.push_back(RenderContextCell{ .Cell = cell, .PickAs = context.PickAs });
						result.Items += static_cast<uint32_t>(std::min<size_t>(cell->Items.size(), std::numeric_limits<uint32_t>::max()));
						continue;
					}
					// M68 (decision 3C): a cell's items are absolute, its precise translations taken into the scene's render space.
					for (size_t item = 0; item < cell->Items.size(); ++item)
					{
						MeshDrawItem relative = cell->Items[item];
						relative.World[3] = glm::vec4(glm::vec3(GetStaticItemTranslation(*cell, item) - source.Origin), 1.0f);
						addMesh(relative);
					}
				}
			}
			if (!context.LendsSettings || context.Source == nullptr)
				continue;
			// The world's settings where the island has none, as Play shows the island placed in its world (decision 3D), turned
			// and moved with the placement (the review of W50.2, finding 11).
			const glm::mat3 rotation(context.Placement);
			const auto turn = [&rotation](const glm::vec3& direction)
			{
				const glm::vec3 turned = rotation * direction;
				return glm::dot(turned, turned) > 0.0f ? glm::normalize(turned) : direction;
			};
			if (!Utils::HasEnabled<EnvironmentComponent>(viewScene))
			{
				view.Environment = source.Environment;
				// The placement's yaw (about +Y) turns the environment as it turns the lights.
				const glm::vec3 x = rotation[0];
				view.Environment.Rotation += glm::degrees(DetMath::ATan2(-x.z, x.x));
			}
			if (!Utils::HasEnabled<PostProcessComponent>(viewScene))
				view.Post = source.Post;
			// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3B): the world's VolumetricFog with the world's Fog, as one
			// entity drives both; an island with a Fog of its own keeps its own (and its VolumetricFog, if that Fog's entity holds one).
			if (!Utils::HasEnabled<FogComponent>(viewScene))
			{
				view.Fog = source.Fog;
				view.Fog.BaseHeight += placement[3].y;
				view.VolumetricFog = source.VolumetricFog;
			}
			if (!Utils::HasEnabled<WindComponent>(viewScene))
			{
				view.Wind = source.Wind;
				view.Wind.Direction = turn(source.Wind.Direction);
			}
			// M61 (Docs/Decisions/0082-m61-weather.md decision 3G): the world's Weather, as its Wind; it holds no direction (its
			// fall slants with the wind the view draws).
			if (!Utils::HasEnabled<WeatherComponent>(viewScene))
				view.Weather = source.Weather;
			// Waters are not one a scene: placement leaves out only an island's Ocean, so the world's waters show around an island
			// unless the island has its own Ocean (the review of W50.2, finding 4).
			if (!Utils::HasEnabledOcean(viewScene))
			{
				for (const WaterItem& item : source.Waters)
				{
					if (hidden.contains(item.Entity))
						continue;
					WaterItem placed = item;
					placed.World = placement * item.World;
					placed.PreviousWorld.reset();
					placed.PreviousPhases.reset();
					placed.Entity = Utils::SaltContextEntity(context.Salt, item.Entity);
					placed.PickId = 0;
					view.Waters.push_back(std::move(placed));
				}
			}
			const bool lendsLights = !Utils::HasEnabled<DirectionalLightComponent>(viewScene);
			if (lendsLights)
			{
				// With their authored colours: the sky's roles are resolved and driven again below.
				for (size_t light = 0; light < source.Lights.size(); ++light)
				{
					const LightData& data = source.Lights[light];
					if (data.Type != RenderLightType::Directional || hidden.contains(data.Entity))
						continue;
					LightData placed = data;
					placed.Position = glm::vec3(placement * glm::vec4(data.Position, 1.0f));
					placed.Direction = turn(data.Direction);
					const uint32_t sourceIndex = static_cast<uint32_t>(light);
					if (source.Sky.SunLight == sourceIndex)
						placed.Color = source.Sky.SunLightColor;
					else if (source.Sky.MoonLight == sourceIndex)
						placed.Color = source.Sky.MoonLightColor;
					view.Lights.push_back(std::move(placed));
				}
			}
			const bool lendsSky = !Utils::HasEnabled<SkyComponent>(viewScene);
			if (lendsSky)
			{
				view.Sky = source.Sky;
				view.Sky.MoonDirection = turn(source.Sky.MoonDirection);
			}
			else if (lendsLights && view.Sky.Enabled)
			{
				// The view's own sky drove its roles: their authored colours back before they are resolved again (ResolveSkyLights'
				// precondition, RenderSnapshot.h).
				if (view.Sky.SunLight.has_value() && *view.Sky.SunLight < view.Lights.size())
					view.Lights[*view.Sky.SunLight].Color = view.Sky.SunLightColor;
				if (view.Sky.MoonLight.has_value() && *view.Sky.MoonLight < view.Lights.size())
					view.Lights[*view.Sky.MoonLight].Color = view.Sky.MoonLightColor;
			}
			// The sky's roles over the view's lights, as render extraction resolves a scene's (SkyExtraction.h).
			if ((lendsSky || lendsLights) && view.Sky.Enabled)
			{
				view.Sky.SunLight.reset();
				view.Sky.MoonLight.reset();
				ResolveSkyLights(view);
				ApplySkyLightDriving(view);
			}
		}
		if (cells.size() != viewCells)
		{
			const Ref<RenderStaticSet> merged = CreateRef<RenderStaticSet>();
			merged->Cells = std::move(cells);
			uint64_t version = view.StaticSet != nullptr ? view.StaticSet->Version : 0;
			for (const Ref<const RenderStaticCell>& cell : merged->Cells)
				version = Hash64(version, cell->Version);
			merged->Version = version;
			view.StaticSet = merged;
		}
		return result;
	}

	std::optional<UUID> ResolveRenderContextPick(std::span<const RenderContextCell> cells, UUID entity)
	{
		for (const RenderContextCell& cell : cells)
		{
			if (cell.Cell != nullptr && std::ranges::find(cell.Cell->PickTable, entity) != cell.Cell->PickTable.end())
				return cell.PickAs;
		}
		return std::nullopt;
	}

}
