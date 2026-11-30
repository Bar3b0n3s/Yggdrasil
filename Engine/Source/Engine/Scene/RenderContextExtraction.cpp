#include "EnginePCH.h"
#include "Engine/Scene/RenderContextExtraction.h"

#include "Engine/Core/Hash.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/RenderStaticSet.h"
#include "Engine/Scene/Components/DirectionalLightComponent.h"
#include "Engine/Scene/Components/EnvironmentComponent.h"
#include "Engine/Scene/Components/FogComponent.h"
#include "Engine/Scene/Components/PostProcessComponent.h"
#include "Engine/Scene/Components/SkyComponent.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Components/WaterComponent.h"
#include "Engine/Scene/Components/WindComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SubScenes.h"

#include <algorithm>
#include <limits>
#include <set>
#include <utility>
#include <vector>

namespace Engine {

	namespace Utils {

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
					.Hidden = {} });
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
		plan.push_back(RenderContextScene{ .Source = &world, .Placement = toIsland, .PickAs = UUID(), .Salt = UUID(), .LendsSettings = true, .Hidden = {} });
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
				.Hidden = {} });
		}
		return plan;
	}

	RenderContextResult AppendRenderContext(RenderSnapshot& view, const Scene& viewScene, std::span<const RenderContextScene> scenes,
		const RenderExtractionRequest& request)
	{
		RenderContextResult result;
		RenderExtractionRequest contextRequest = request;
		contextRequest.SelectedEntities.clear();
		std::vector<Ref<const RenderStaticCell>> cells;
		if (view.StaticSet != nullptr)
			cells = view.StaticSet->Cells;
		const size_t viewCells = cells.size();
		for (const RenderContextScene& context : scenes)
		{
			if (context.Source == nullptr)
				continue;
			Result<RenderSnapshot> extracted = ExtractRenderSnapshot(*context.Source, contextRequest);
			if (!extracted)
				continue; // a context scene that does not extract is left out; the view's own scene draws as before
			const RenderSnapshot& source = *extracted;
			const std::set<UUID> hidden = Utils::CollectHiddenSubtrees(*context.Source, context.Hidden);
			const uint32_t pickId = context.PickAs.IsValid() ? Utils::GetContextPickId(view, context.PickAs) : 0;
			const auto addMesh = [&view, &context, &result, &hidden, pickId](const MeshDrawItem& item)
			{
				if (hidden.contains(item.Entity))
					return;
				MeshDrawItem placed = item;
				placed.World = context.Placement * item.World;
				placed.PreviousWorld.reset();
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
				placed.World = context.Placement * item.World;
				placed.Entity = Utils::SaltContextEntity(context.Salt, item.Entity);
				placed.PickId = pickId;
				view.Terrains.push_back(std::move(placed));
				++result.Items;
			}
			if (source.StaticSet != nullptr)
			{
				// By reference under the identity placement, as the renderer keys a cell by its object; copied otherwise, and
				// when the cell holds a hidden item.
				const bool identity = context.Placement == glm::mat4(1.0f);
				for (const Ref<const RenderStaticCell>& cell : source.StaticSet->Cells)
				{
					if (cell == nullptr)
						continue;
					const bool holdsHidden = !hidden.empty() && std::ranges::any_of(cell->PickTable, [&hidden](UUID entity)
					{
						return hidden.contains(entity);
					});
					if (identity && !holdsHidden)
					{
						if (std::ranges::find(cells, cell) != cells.end())
							continue;
						cells.push_back(cell);
						for (const UUID entity : cell->PickTable)
							result.Picks.emplace(entity, context.PickAs);
						result.Items += static_cast<uint32_t>(std::min<size_t>(cell->Items.size(), std::numeric_limits<uint32_t>::max()));
						continue;
					}
					for (const MeshDrawItem& item : cell->Items)
						addMesh(item);
				}
			}
			if (!context.LendsSettings)
				continue;
			// The world's settings where the island has none, as Play shows the island placed in its world (decision 3D).
			if (!Utils::HasEnabled<EnvironmentComponent>(viewScene))
				view.Environment = source.Environment;
			if (!Utils::HasEnabled<PostProcessComponent>(viewScene))
				view.Post = source.Post;
			if (!Utils::HasEnabled<FogComponent>(viewScene))
				view.Fog = source.Fog;
			if (!Utils::HasEnabled<WindComponent>(viewScene))
				view.Wind = source.Wind;
			if (!Utils::HasEnabled<WaterComponent>(viewScene))
			{
				for (const WaterItem& item : source.Waters)
				{
					if (hidden.contains(item.Entity))
						continue;
					WaterItem placed = item;
					placed.World = context.Placement * item.World;
					placed.PreviousWorld.reset();
					placed.PreviousPhases.reset();
					placed.PickId = 0;
					view.Waters.push_back(std::move(placed));
				}
			}
			const glm::mat3 rotation(context.Placement);
			const auto turn = [&rotation](const glm::vec3& direction)
			{
				const glm::vec3 turned = rotation * direction;
				return glm::dot(turned, turned) > 0.0f ? glm::normalize(turned) : direction;
			};
			const bool lendsLights = !Utils::HasEnabled<DirectionalLightComponent>(viewScene);
			if (lendsLights)
			{
				// With their authored colours: the sky's roles are resolved and driven again below.
				for (size_t index = 0; index < source.Lights.size(); ++index)
				{
					const LightData& light = source.Lights[index];
					if (light.Type != RenderLightType::Directional || hidden.contains(light.Entity))
						continue;
					LightData placed = light;
					placed.Position = glm::vec3(context.Placement * glm::vec4(light.Position, 1.0f));
					placed.Direction = turn(light.Direction);
					const uint32_t sourceIndex = static_cast<uint32_t>(index);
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

}
