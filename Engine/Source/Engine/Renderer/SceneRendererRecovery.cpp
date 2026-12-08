#include "EnginePCH.h"
#include "Engine/Renderer/SceneRenderer.h"

#include "Engine/Core/Assert.h"
#include "Engine/Graphics/GpuProfiler.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/RenderTargetPool.h"
#include "Engine/Renderer/AsyncPicker.h"
#include "Engine/Renderer/Private/SceneRendererState.h"
#include "Engine/Renderer/RenderPrepare.h"
#include "Engine/Renderer/ShadowPass.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>

// A scene renderer's hooks in the recreation protocol (SceneRenderer::ReleaseGpuObjects and RecreateGpuObjects;
// Docs/Decisions/0029-m18-contract.md decisions 26 and 27): its per-view objects are released when the device is lost and
// created again on the recovered device.
//
// Release replaces the whole state with a new one that receives only what survives a loss (the back-references, the
// registration, the size, the stats of the last render, the once-per-renderer log flags, the debug view the last render
// recorded and the view generation), so a per-view object a later milestone adds to SceneRenderer::State is released
// without code of its own (the placement rule's "resets every member but"). The RenderTargetPool keeps its object and
// drops its targets (RenderTargetPool::ReleaseAll), and the picker keeps its object and its ticket counter and drops its
// GPU objects (AsyncPicker::ReleaseGpuObjects), so a pending pick resolves as cancelled and no ticket is reused; the
// profiler, which creates its GPU objects on use, is made new as Create makes it. The renderer answers CancelPicks,
// PollPick and RequestPick between Release and Recreate.

namespace Engine {

	namespace Detail {

		Result<nvrhi::BufferHandle> CreateViewBuffer(GraphicsDevice& device, size_t size, uint32_t structStride, std::string debugName)
		{
			nvrhi::BufferDesc desc;
			desc.byteSize = size;
			desc.isConstantBuffer = structStride == 0;
			desc.structStride = structStride;
			desc.initialState = structStride == 0 ? nvrhi::ResourceStates::ConstantBuffer : nvrhi::ResourceStates::ShaderResource;
			desc.keepInitialState = true;
			desc.debugName = std::move(debugName);
			return device.CreateBuffer(desc);
		}

	}

	void SceneRenderer::ReleaseGpuObjects()
	{
		State& released = *m_State;
		ENGINE_CORE_VERIFY(released.Generation < std::numeric_limits<uint64_t>::max(), "view generation exhausted");
		Scope<State> kept = CreateScope<State>();
		State& state = *kept;
		state.Device = released.Device;
		state.PipelineSet = released.PipelineSet;
		state.Pipelines = released.Pipelines;
		state.Cache = released.Cache;
		state.Assets = released.Assets;
		// Moving a registration over an empty one calls nothing on the registry, so this runs inside ReleaseAll.
		state.Recreation = std::move(released.Recreation);
		state.ViewWidth = released.ViewWidth;
		state.ViewHeight = released.ViewHeight;
		// GetRenderStats' history and GetLastStats' summary both describe the last render; neither holds a GPU object.
		state.History = std::move(released.History);
		state.Stats = released.Stats;
		state.SpotLimitLogged = released.SpotLimitLogged;
		state.ShadowRejectionLogged = released.ShadowRejectionLogged;
		state.WireframeBudgetLogged = released.WireframeBudgetLogged;
		state.AllocationLimitLogged = released.AllocationLimitLogged;
		state.LightLimitLogged = released.LightLimitLogged;
		state.Light2DLimitLogged = released.Light2DLimitLogged;
		state.TileLimitLogged = released.TileLimitLogged;
		state.PointShadowLimitLogged = released.PointShadowLimitLogged; // M23 (R-PLS): RENDER_POINT_SHADOW_BUDGET's once-per-renderer flag
		state.SkinMismatchLogged = released.SkinMismatchLogged;         // M23 (C23.3): RENDER_SKIN_MISMATCH's once-per-renderer flag
		state.ProbeLimitLogged = released.ProbeLimitLogged;             // M26 (stream Q-B): the dropped probes' once-per-renderer flags
		state.ProbeFormatLogged = released.ProbeFormatLogged;
		state.PlanarReflectionLimitLogged = released.PlanarReflectionLimitLogged; // M42: the dropped reflections' once-per-renderer flag
		state.StaticMorphLogged = std::move(released.StaticMorphLogged);          // M43: the default-morphed static items reported once each
		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decisions 3H and 3L): the dropped texture views'
		// once-per-renderer flag and the specification's rate; the slots, with their unregistered children and images, go with
		// the released state.
		state.TextureViewLimitLogged = released.TextureViewLimitLogged;
		state.TextureViewsEveryRender = released.TextureViewsEveryRender;
		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3F): the dropped decals' once-per-renderer flags; the view's
		// decal buffers, arrays and history go with the released state.
		state.DecalFailureLogged = released.DecalFailureLogged;
		state.DecalLayerLimitLogged = released.DecalLayerLimitLogged;
		// M18 (C18.4, decision 44): the mode a failed debug-view switch falls back to, and its once-per-view log flags.
		state.RenderedDebugView = released.RenderedDebugView;
		state.DebugViewFailureLogged = released.DebugViewFailureLogged;
		// M18's milestone review: the scene resolution Recreate creates the targets at.
		state.OutputSettings = released.OutputSettings;
		// The released image and its picks are gone: the next generation, as CancelPicks makes it, never reused.
		state.Generation = released.Generation + 1;

		state.TargetPool = std::move(released.TargetPool);
		state.TargetPool->ReleaseAll();
		state.Picker = std::move(released.Picker);
		state.Picker->ReleaseGpuObjects();
		state.Profiler = CreateScope<GpuProfiler>(*state.Device, state.Device->GetFramesInFlight());
		state.TimingSubmissions.resize(state.Device->GetFramesInFlight(), 0);

		// Everything else goes with the released state: the targets and the output stage's, the binding and material sets,
		// the per-view buffers, the old profiler's queries, a pending render's identity (PendingSubmission is false in the new
		// state, so no OnSubmitted is awaited) and the draws' borrowed pointers.
		m_State = std::move(kept);
	}

	Status SceneRenderer::RecreateGpuObjects()
	{
		State& state = *m_State;
		GraphicsDevice& device = *state.Device;
		// The targets follow the set's bloom format: the set registered before the renderer, so the recovery created its passes
		// again first (GpuRecreationRegistry::RecreateAll's order), as they exist when Create calls this.
		ENGINE_CORE_ASSERT(state.Pipelines->Bloom != nullptr, "SceneRenderer's per-view objects are created after its pipeline set's passes");
		// The per-view buffers and the targets of the renderer's size (Create makes them through this too), made aside and
		// kept only when every creation succeeded. The targets are at the scene resolution of the last Render's output settings
		// (the view's size for Create and the default settings), so a recovered view rendering at a scaled output does not
		// first create, and possibly run out of memory for, a view-size set its next Render replaces (M18's milestone review).
		ENGINE_TRY_ASSIGN(nvrhi::BufferHandle viewConstants,
			Detail::CreateViewBuffer(device, sizeof(ViewConstants), 0, "SceneRenderer.ViewConstants"));
		ENGINE_TRY_ASSIGN(nvrhi::BufferHandle environmentConstants,
			Detail::CreateViewBuffer(device, sizeof(EnvironmentConstants), 0, "SceneRenderer.EnvironmentConstants"));
		ENGINE_TRY_ASSIGN(nvrhi::BufferHandle fogConstants, Detail::CreateViewBuffer(device, sizeof(FogConstants), 0, "SceneRenderer.FogConstants"));
		ENGINE_TRY_ASSIGN(nvrhi::BufferHandle lights,
			Detail::CreateViewBuffer(device, sizeof(ShaderLight) * MaxShadedLightsCeiling, sizeof(ShaderLight), "SceneRenderer.Lights"));
		ENGINE_TRY_ASSIGN(nvrhi::BufferHandle shadowConstants,
			Detail::CreateViewBuffer(device, sizeof(ShadowConstants), 0, "SceneRenderer.ShadowConstants"));
		ENGINE_TRY_ASSIGN(nvrhi::BufferHandle casterConstants, device.CreateBuffer(ShadowPass::GetCasterConstantsDesc()));
		// M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3): b7 of the forward set, written by every Render.
		ENGINE_TRY_ASSIGN(nvrhi::BufferHandle planarReflectionConstants,
			Detail::CreateViewBuffer(device, sizeof(PlanarReflectionConstants), 0, "SceneRenderer.PlanarReflectionConstants"));
		// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3L): b8 of every mesh layout.
		ENGINE_TRY_ASSIGN(nvrhi::BufferHandle windConstants, Detail::CreateViewBuffer(device, sizeof(WindConstants), 0, "SceneRenderer.WindConstants"));
		// M61 (Docs/Decisions/0082-m61-weather.md decision 3F): b10 of the forward, mesh prepass and picking sets and the terrain
		// prepass's, written by every Render.
		ENGINE_TRY_ASSIGN(nvrhi::BufferHandle weatherConstants,
			Detail::CreateViewBuffer(device, sizeof(WeatherConstants), 0, "SceneRenderer.WeatherConstants"));
		const RenderOutputMapping mapping = ComputeRenderOutputMapping(state.ViewWidth, state.ViewHeight, state.OutputSettings);
		ENGINE_TRY_ASSIGN(Detail::SceneRendererTargets targets, state.CreateTargets(mapping.SceneWidth, mapping.SceneHeight));
		state.ViewConstantsBuffer = std::move(viewConstants);
		state.EnvironmentConstantsBuffer = std::move(environmentConstants);
		state.FogConstantsBuffer = std::move(fogConstants);
		state.LightBuffer = std::move(lights);
		state.ShadowConstantsBuffer = std::move(shadowConstants);
		state.ShadowCasterConstantsBuffer = std::move(casterConstants);
		state.PlanarReflectionConstantsBuffer = std::move(planarReflectionConstants);
		state.WindConstantsBuffer = std::move(windConstants);
		state.WeatherConstantsBuffer = std::move(weatherConstants);
		state.Targets = std::move(targets);
		state.FinalTarget = 0;
		state.Lights.reserve(MaxShadedLightsCeiling);
		return {};
	}

}
