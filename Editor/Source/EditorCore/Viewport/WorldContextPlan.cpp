#include "EditorPCH.h"
#include "EditorCore/Viewport/WorldContextPlan.h"

#include "EditorCore/EditorContext.h"
#include "Engine/Asset/AssetRegistry.h"
#include "Engine/Asset/DocumentData.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Core/UUIDGenerator.h"
#include "Engine/Core/VfsPath.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scene/TransformSystem.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>
#include <vector>

namespace Engine {

	WorldContextPlan PlanWorldContext(EditorContext& editor, const Scene& viewScene, const std::function<const Scene*(AssetHandle)>& findScene)
	{
		WorldContextPlan plan;
		const std::string& context = editor.GetViewportState().GetOptions().WorldContext;
		const Result<VfsPath> worldPath = VfsPath::Create("project", context);
		if (context.empty() || !editor.HasProject() || !worldPath)
			return plan;
		const AssetRegistry& registry = editor.GetAssets().GetRegistry();
		// The scene asset registered for `path`, the null handle for none.
		const auto findSceneAsset = [&registry](const VfsPath& path)
		{
			const AssetRecord* record = registry.FindBySourcePath(path);
			const bool scene = record != nullptr && record->Metadata.Kind == AssetMetaKind::Asset && record->Metadata.Type == AssetType::Scene;
			return scene ? record->Metadata.Handle : AssetHandle();
		};
		// The open tab holding the file `path`, its world matrices brought up to date; null when none does.
		const auto findOpen = [&editor](const VfsPath& path) -> const Scene*
		{
			const OpenSceneId id = editor.FindOpenScene(path);
			Scene* open = id != NoOpenScene ? editor.FindScene(id) : nullptr;
			if (open != nullptr)
				static_cast<void>(TransformSystem::Update(*open));
			return open;
		};
		// A stale context (a path that no longer names a scene of the project: moved, deleted) draws nothing and picks nothing.
		const AssetHandle worldAsset = findSceneAsset(*worldPath);
		if (!worldAsset.IsValid())
			return plan;
		plan.Active = true;
		const std::optional<VfsPath>& activePath = editor.GetScenePath();
		const bool activeIsWorld = activePath.has_value() && *activePath == *worldPath;
		const AssetHandle activeAsset = activePath.has_value() ? findSceneAsset(*activePath) : AssetHandle();
		const auto findIsland = [&registry, &findOpen, &findScene, &plan, activeAsset](AssetHandle handle) -> const Scene*
		{
			const AssetRecord* record = handle.IsValid() ? registry.Find(handle) : nullptr;
			if (record == nullptr || record->Metadata.Kind != AssetMetaKind::Asset || record->Metadata.Type != AssetType::Scene || handle == activeAsset)
				return nullptr;
			if (const Scene* open = findOpen(record->SourcePath))
				return open;
			plan.Loaded.insert(handle);
			return findScene(handle);
		};
		const Scene* world = activeIsWorld ? &viewScene : findOpen(*worldPath);
		if (world == nullptr)
		{
			plan.Loaded.insert(worldAsset);
			world = findScene(worldAsset);
		}
		if (world != nullptr)
			plan.Scenes = PlanRenderContext(*world, worldAsset, activeIsWorld, activeAsset, findIsland);
		return plan;
	}

	namespace {

		// Whether `entity` of `scene` is one of `hidden` or lies below one of them.
		bool IsHiddenContextEntity(const Scene& scene, UUID entity, std::span<const UUID> hidden)
		{
			for (ConstEntity at = scene.FindEntityByID(entity); at.IsValid(); at = at.GetParent())
			{
				if (std::ranges::find(hidden, at.GetUUID()) != hidden.end())
					return true;
			}
			return false;
		}

		// How many hidden items a ray passes through in one context scene before it gives up on that scene.
		constexpr size_t MaxHiddenContextHits = 16;

	}

	Result<std::optional<WorldContextHit>> RaycastWorldContext(EditorContext& editor, const Scene& viewScene, AssetManager& assets,
		const PhysicsLayerTable& layers, const SceneRaycastRequest& request)
	{
		UUIDGenerator ids = UUIDGenerator::CreateDeterministic(0);
		std::vector<Scope<Scene>> made;
		const WorldContextPlan plan = PlanWorldContext(editor, viewScene, [&editor, &ids, &made](AssetHandle handle) -> const Scene*
		{
			Result<AssetRef<Asset>> loaded = editor.GetAssets().Load(handle);
			const AssetRef<SceneData> data = loaded ? AssetCast<SceneData>(*loaded) : nullptr;
			if (data == nullptr)
				return nullptr;
			Result<Scope<Scene>> scene = MakeWorldContextScene(editor, *data, editor.GetAssets().GetReferencePath(handle), ids);
			if (!scene)
				return nullptr;
			made.push_back(std::move(*scene));
			return made.back().get();
		});
		std::optional<WorldContextHit> nearest;
		for (const RenderContextScene& context : plan.Scenes)
		{
			if (context.Source == nullptr)
				continue;
			// The ray in the context scene's space; its distances scale with the placement's. M68 (Docs/Decisions/0092-m68-camera-
			// relative-rendering.md decision 3K): the placement inverted and applied in double, each result rounded once.
			const glm::dmat4 toContext = glm::inverse(glm::dmat4(context.Placement));
			const glm::dvec3 preciseDirection = glm::dmat3(toContext) * glm::dvec3(request.Ray.Direction);
			const auto scale = static_cast<float>(glm::length(preciseDirection));
			if (!(scale > 0.0f))
				continue;
			SceneRaycastRequest local = request;
			local.Ray = { .Origin = glm::vec3(toContext * glm::dvec4(glm::dvec3(request.Ray.Origin), 1.0)),
				.Direction = glm::vec3(preciseDirection / static_cast<double>(scale)) };
			local.MinDistance = request.MinDistance * scale;
			local.MaxDistance = request.MaxDistance * scale;
			for (size_t attempt = 0; attempt < MaxHiddenContextHits; ++attempt)
			{
				ENGINE_TRY_ASSIGN(const std::optional<SceneRaycastHit> hit, RaycastScene(*context.Source, assets, layers, local));
				if (!hit)
					break;
				if (IsHiddenContextEntity(*context.Source, hit->Entity, context.Hidden))
				{
					// A hidden Proxy is not drawn: the ray goes on behind it.
					local.MinDistance = std::nextafter(hit->Distance, local.MaxDistance);
					if (!(local.MinDistance < local.MaxDistance))
						break;
					continue;
				}
				const float distance = hit->Distance / scale;
				if (!nearest || distance < nearest->Hit.Distance)
				{
					WorldContextHit found{ .Hit = *hit, .PickAs = context.PickAs };
					found.Hit.Distance = distance;
					found.Hit.Position = glm::vec3(glm::dmat4(context.Placement) * glm::dvec4(glm::dvec3(hit->Position), 1.0));
					const glm::vec3 normal(glm::dmat3(glm::transpose(toContext)) * glm::dvec3(hit->Normal));
					found.Hit.Normal = glm::dot(normal, normal) > 0.0f ? glm::normalize(normal) : hit->Normal;
					nearest = found;
				}
				break;
			}
		}
		return nearest;
	}

	Result<Scope<Scene>> MakeWorldContextScene(EditorContext& editor, const SceneData& data, const std::string& path, UUIDGenerator& ids)
	{
		if (data.Document == nullptr)
			return MakeError(ErrorCode::InvalidArgument, "'{}' is not a scene", path);
		SceneSpecification specification;
		specification.Name = path;
		specification.Registry = &editor.GetTypeRegistry();
		specification.IdGenerator = &ids;
		Scope<Scene> scene = Scene::Create(specification);
		LoadOptions options;
		options.Mode = LoadMode::Repair;
		options.RepairIdGenerator = &ids;
		options.SourcePath = path;
		LoadReport report;
		ENGINE_TRY(SceneSerializer::FromJson(*scene, *data.Document, options, report));
		static_cast<void>(TransformSystem::Update(*scene));
		return scene;
	}

}
