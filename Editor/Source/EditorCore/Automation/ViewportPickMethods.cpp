#include "EditorPCH.h"
#include "EditorCore/Automation/ViewportPickMethods.h"

#include "EditorCore/Automation/EditorMethodContext.h"
#include "EditorCore/EditorContext.h"
#include "EditorCore/Viewport/WorldContextPlan.h"
#include "Engine/Automation/Methods/SharedMethodSupport.h"
#include "Engine/Automation/Protocol/MethodRegistry.h"
#include "Engine/Project/ProjectSettings.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/SceneRaycast.h"
#include "Engine/Scene/SpritePicking.h"
#include "Engine/Scene/TransformSystem.h"
#include "Engine/Session/PlaySession.h"

#include <optional>

namespace Engine {

	Result<ViewportPickResult> Automation::ViewportPick(EditorMethodContext& context, const ViewportPickParams& params)
	{
		if (params.View != ViewportView::Scene && params.View != ViewportView::Game)
			return std::unexpected(Utils::MakeParamError(ErrorCode::InvalidArgument, "/view", "expected scene or game"));
		// Without a target, the scene view reads the scene it shows (M20 decisions 13 and 14): the play scene only while the
		// editor shows it, so a pick in another open scene's tab while a session plays reads that tab's edit scene, as
		// viewport.frame does. The game view keeps the reads' default, the session while one plays.
		const bool given = context.HasParam("target");
		const bool shownScene = !given && params.View == ViewportView::Scene;
		const SceneTarget target = shownScene ? (context.GetEditor().ShowsPlayScene() ? SceneTarget::Play : SceneTarget::Edit) : params.Target;
		ENGINE_TRY_ASSIGN(Scene * scene, context.ResolveTargetScene(target, given || shownScene, false));
		AssetManager* assets = context.GetAssets();
		if (assets == nullptr)
			return MakeError(ErrorCode::Unsupported, "this host has no asset manager for visual queries");
		ENGINE_TRY_ASSIGN(const ViewportPixelSize size, context.GetViewportPixelSize(params.View));
		if (size.Width == 0 || size.Height == 0)
			return MakeError(ErrorCode::InvalidState, "viewport framebuffer is unavailable");
		if (params.X >= size.Width)
			return std::unexpected(Utils::MakeParamError(ErrorCode::InvalidArgument, "/x", "pixel is outside the viewport width"));
		if (params.Y >= size.Height)
			return std::unexpected(Utils::MakeParamError(ErrorCode::InvalidArgument, "/y", "pixel is outside the viewport height"));
		RenderExtractionRequest request;
		request.Width = size.Width;
		request.Height = size.Height;
		if (params.View == ViewportView::Scene)
		{
			const auto camera = context.GetSceneViewCamera();
			if (!camera)
				return MakeError(ErrorCode::InvalidState, "scene view camera is unavailable");
			request.Camera = RenderCameraSource::Explicit;
			request.ExplicitCamera = *camera;
		}
		const ProjectSettings* settings = context.GetProjectSettings();
		if (settings == nullptr)
			return MakeError(ErrorCode::InvalidState, "no project settings available for visual queries");
		request.SortingLayers = settings->SortingLayers.Layers;
		request.RenderLayers = settings->RenderLayers.Layers; // M52
		PlaySession* session = context.GetPlaySession();
		const bool playTarget = session != nullptr && &session->GetScene() == scene;
		if (!playTarget)
			TransformSystem::Update(*scene);
		ENGINE_TRY_ASSIGN(const RenderSnapshot snapshot, playTarget ? session->ExtractView(request) : ExtractRenderSnapshot(*scene, request));
		if (!snapshot.HasCamera)
			return MakeError(ErrorCode::InvalidState, "SCENE_NO_PRIMARY_CAMERA: target scene has no active primary camera");
		// The framebuffer pixel is a view pixel of the snapshot's output stage (M18, Docs/Decisions/0029-m18-contract.md
		// decision 6): it is mapped to its scene pixel once, and a pixel of the letterbox shows no scene, so it hits nothing.
		const RenderOutputMapping mapping = ComputeRenderOutputMapping(size.Width, size.Height, snapshot.Output);
		ENGINE_TRY_ASSIGN(const std::optional<RenderRayInterval> ray, ComputeOutputPixelRayInterval(snapshot.Camera, mapping, params.X, params.Y));
		ENGINE_TRY_ASSIGN(const PhysicsLayerTable layers, PhysicsLayerTable::Create(settings->Physics.Layers, settings->Physics.Collisions));
		ViewportPickResult result{ .View = params.View, .Width = size.Width, .Height = size.Height };
		if (!ray)
			return result;
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3K): the scene is raycast in world space, so the pixel's
		// ray leaves the snapshot's render space first.
		const RenderRay worldRay = ToWorldRay(ray->Ray, snapshot.Origin);
		// M21 (Docs/Decisions/0032-m21-contract.md decision 14): sprites draw over meshes without writing depth, so the sprite
		// the pixel shows comes first, in the project's sorting layers; without one, the nearest mesh or terrain triangle (M26).
		ENGINE_TRY_ASSIGN(std::optional<SceneRaycastHit> hit,
			PickSprite(*scene, *assets, { .Ray = worldRay, .MaxDistance = ray->MaxDistance, .MinDistance = ray->MinDistance, .Alpha = snapshot.Alpha, .SortingLayers = settings->SortingLayers.Layers }));
		const bool sprite = hit.has_value();
		if (!hit)
		{
			ENGINE_TRY_ASSIGN(hit, RaycastScene(*scene, *assets, layers, { .Ray = worldRay, .MaxDistance = ray->MaxDistance, .MinDistance = ray->MinDistance, .Alpha = snapshot.Alpha }));
		}
		// M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3G; the W50.2 review, finding 5; ledger cc6046af): the
		// Scene view of the active tab's edit scene draws the world context around it (not under the UI preview), and a pixel that
		// shows a context item nearer than the scene's own picks what a click there selects: the item's anchor in the world's tab,
		// nothing in an island's. Sprites draw over it, as over meshes.
		const bool sceneView = params.View == ViewportView::Scene && !playTarget && scene == &context.GetEditor().GetScene();
		if (!sprite && sceneView && !context.GetEditor().GetViewportState().GetOptions().UiPreview)
		{
			ENGINE_TRY_ASSIGN(const std::optional<WorldContextHit> around, RaycastWorldContext(context.GetEditor(), *scene, *assets, layers, { .Ray = worldRay, .MaxDistance = ray->MaxDistance, .MinDistance = ray->MinDistance, .Alpha = snapshot.Alpha }));
			if (around.has_value() && (!hit || around->Hit.Distance < hit->Distance))
			{
				if (!around->PickAs.IsValid())
					return result;
				hit = around->Hit;
				hit->Entity = around->PickAs;
			}
		}
		if (hit)
		{
			result.Raycast.Hit = true;
			result.Raycast.Entity = context.MakeEntitySummary(scene->FindEntityByID(hit->Entity));
			result.Raycast.Position = hit->Position;
			result.Raycast.Normal = hit->Normal;
			result.Raycast.Barycentric = hit->Barycentric;
			result.Raycast.Distance = hit->Distance;
			result.Raycast.Submesh = hit->Submesh;
			result.Raycast.Triangle = hit->Triangle;
		}
		return result;
	}

	Result<ViewportPixelSize> EditorMethodContext::GetViewportPixelSize(ViewportView view) const
	{
		ENGINE_TRY_ASSIGN(const glm::uvec2 size, GetEditor().GetViewportState().GetPixelSize(view));
		return ViewportPixelSize{ .Width = size.x, .Height = size.y };
	}

	void RegisterViewportPickMethodTypes(TypeRegistry& registry)
	{
		registry.Struct<ViewportPickParams>("ViewportPickParams", "A CPU visual query through the centre of a current viewport framebuffer pixel.")
			.Field("x", &ViewportPickParams::X, "Horizontal pixel from the left; must be below the actual framebuffer width.")
			.Field("y", &ViewportPickParams::Y, "Vertical pixel from the top; must be below the actual framebuffer height.")
			.Field("view", &ViewportPickParams::View, "Scene camera or the target scene's primary game camera.")
			.Field("target", &ViewportPickParams::Target, "Defaults to the scene the view shows: for the scene view, play only while the played "
														  "scene's tab is active; for the game view, play while playing; edit otherwise.");
		registry.Struct<ViewportPickResult>("ViewportPickResult", "A camera-clipped visual ray hit without changing selection or history.")
			.Field("view", &ViewportPickResult::View, "The viewport queried.")
			.Field("width", &ViewportPickResult::Width, "Actual framebuffer width used for the projection.")
			.Field("height", &ViewportPickResult::Height, "Actual framebuffer height used for the projection.")
			.Field("raycast", &ViewportPickResult::Raycast,
				"The sprite or tile the pixel shows (the last drawn whose quad covers it: submesh 0, triangle 0 or 1 of the quad; a tile is "
				"reported as its tilemap's entity), else the nearest mesh or terrain triangle, in the camera's near-to-far interval. In the "
				"scene view of an edit scene with the world context on, an island or world item nearer than the scene's own is reported as "
				"a click there selects: as its SubScene anchor in the world's tab (its position, normal and triangle the item's), and as no "
				"hit in an island's tab.");
	}

	void RegisterViewportPickMethods(MethodRegistry& methods)
	{
		methods.Add({ .Name = "viewport.pick", .Description = "Queries what a viewport pixel shows without a GPU, clipping to the camera's near and far planes: the last-drawn sprite or tile whose quad covers it, in the project's sorting layers (a tile names its tilemap's entity), else the nearest mesh or terrain triangle. With the world context on, the scene view picks through its context as a click does: a world's island item as its anchor, nothing around an island. Returns the hit without changing selection.", .RequiredParams = { "x", "y", "view" }, .SupportsDryRun = true, .AllowedInBatch = true, .Examples = { { .Description = "Query the centre of the default scene viewport.", .Params = Json{ { "x", 320 }, { "y", 180 }, { "view", "scene" } } } } },
			&Automation::ViewportPick);
	}

}
