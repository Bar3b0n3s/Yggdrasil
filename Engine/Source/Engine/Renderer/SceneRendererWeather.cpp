#include "EnginePCH.h"
#include "Engine/Renderer/SceneRenderer.h"

#include "Engine/Core/Assert.h"
#include "Engine/Graphics/GpuOutOfMemory.h"
#include "Engine/Graphics/RenderTargetPool.h"
#include "Engine/Renderer/PrecipitationPass.h"
#include "Engine/Renderer/Private/ForwardPipelines.h"
#include "Engine/Renderer/Private/SceneRendererState.h"
#include "Engine/Renderer/RenderStats.h"
#include "Engine/Renderer/ShadowPass.h"
#include "Engine/Renderer/Weather.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

// The scene renderer's weather (M61, Docs/Decisions/0082-m61-weather.md decisions 3D and 3F; Architecture §8.3 "Weather"):
// the view's weather in the Prepare stage, its precipitation occlusion map and the Precipitation pass in the Sprites stage.
// The views (decision 3D): a Lit view with a camera outside the wireframe shades with an enabled Weather that has drops or
// wetness: the scene and game views draw its drops and splashes and their occlusion face; a texture view's child wets its
// surfaces with the neutral map (all exposed) and draws no drops; a mirror view shades with its main view's constants and
// map (MakeForwardSetDesc's) and draws no drops; a probe capture's snapshot has no Weather (ProbeCapture.cpp); the data,
// material and Overdraw views and the wireframe have none. Without a Weather the view's constants are zero and t28 binds
// the empty atlas, so every pass runs exactly its arithmetic without weather.

namespace Engine {

	void SceneRenderer::State::PrepareWeather(Detail::SceneRendererFrame& frame)
	{
		const RenderSnapshot& snapshot = *frame.Snapshot;
		const RenderWeather& weather = snapshot.Weather;
		// The drops' previous time: the last render's, when this render continues the view's history.
		const bool continuesHistory = frame.HasCamera && frame.Camera.PreviousViewProjection.has_value();
		const std::optional<double> previousTime = continuesHistory ? PreviousWeatherTime : std::nullopt;
		PreviousWeatherTime.reset();
		if (!frame.HasCamera || !frame.IsLit || frame.Wireframe || !weather.Enabled)
			return;
		const bool child = frame.TextureView != nullptr;
		RenderWeather source = weather;
		if (child)
			source.Precipitation = RenderPrecipitation::None;
		const double rate = std::isfinite(source.Rate) ? std::clamp(static_cast<double>(source.Rate), 0.0, 1.0) : 0.0;
		const bool drops = source.Precipitation != RenderPrecipitation::None && std::lround(rate * MaxPrecipitationDrops) > 0;
		const bool wet = source.Wetness > 0.0f;
		if (!drops && !wet)
			return;
		PreviousWeatherTime = weather.Time;
		// The occlusion face: a main view's, created at its first render with a Weather, before any pass records (its creation
		// may trim). A map that cannot be created leaves the view dry and without drops this render, its error kept.
		if (!child && PrecipitationOcclusionTarget == nullptr)
		{
			const Status created = RetryAfterTrim(*Device, "a view's precipitation occlusion map", [this]() -> Status
			{
				ENGINE_TRY_ASSIGN(nvrhi::TextureHandle target, TargetPool->Acquire(ShadowPass::GetPrecipitationTargetDesc()));
				ENGINE_TRY_ASSIGN(std::vector<nvrhi::FramebufferHandle> framebuffers, ShadowPass::CreateFramebuffers(*Device, *target));
				PrecipitationOcclusionTarget = std::move(target);
				PrecipitationOcclusionFramebuffer = std::move(framebuffers.front());
				ShadowCache.Precipitation = 0; // a new map holds nothing the cache knows
				return {};
			});
			if (!created.has_value())
			{
				frame.KeepFirstError(created);
				return;
			}
		}
		frame.Weather = true;
		frame.Precipitation = !child && drops;
		frame.PrecipitationOcclusion = !child;
		frame.WeatherSource = source;
		frame.WeatherGeometry = MakeWeatherFrame(weather, snapshot.Wind, glm::dvec3(frame.Camera.Position), snapshot.AnchorOrigin); // M68: anchored
		frame.PrecipitationViewProjection = glm::mat4(frame.WeatherGeometry.OcclusionViewProjection);
		frame.WeatherPreviousTime = previousTime;
		// The drops stop at the base of the scene's Ocean the camera's layers draw.
		for (const WaterItem& water : snapshot.Waters)
		{
			if (water.Shape == RenderWaterShape::Ocean && Detail::IsDrawnByLayers(water.LayerMask, frame.Camera.LayerMask) && std::isfinite(water.World[3].y))
			{
				frame.WeatherOcean = water.World[3].y;
				break;
			}
		}
	}

	nvrhi::ITexture* SceneRenderer::State::GetPrecipitationOcclusionBinding(const Detail::SceneRendererFrame& frame) const
	{
		return frame.PrecipitationOcclusion ? PrecipitationOcclusionTarget.Get() : Pipelines->EmptyAtlas.Get();
	}

	Result<nvrhi::IBindingSet*> SceneRenderer::State::GetViewForwardSet(const Detail::SceneRendererFrame& frame)
	{
		if (LightClusterConstantsBuffer == nullptr || LightClusterBuffer == nullptr || ProbeResources.Constants == nullptr)
			return MakeError(ErrorCode::InvalidState, "the view's forward set has no light clusters or probe constants this render");
		std::array<nvrhi::ITexture*, MaxPlanarReflectionsPerView> planarReflections{};
		for (uint32_t slot = 0; slot < MaxPlanarReflectionsPerView; ++slot)
			planarReflections[slot] = slot < frame.PlanarReflectionCount ? ReflectionSlots[slot].Color.Get() : Pipelines->EmptyPlanarReflection.Get();
		const nvrhi::BindingSetDesc desc = MakeForwardSetDesc(frame, ViewConstantsBuffer, FogConstantsBuffer, LightBuffer, LightClusterConstantsBuffer,
			LightClusterBuffer, frame.Occlusion, frame.LinearDepth, Targets.SceneNormals, planarReflections, GetDecalBindings(), GetFogVolumeBinding(frame));
		return ViewBindings.GetOrCreate(*Device, desc, *Pipelines->Layouts.ForwardView);
	}

	void SceneRenderer::State::RecordPrecipitation(Detail::SceneRendererFrame& frame)
	{
		const WeatherConstants& constants = frame.WeatherView;
		if (!frame.Precipitation || (constants.DropCount == 0 && constants.SplashCount == 0) || LightClusterConstantsBuffer == nullptr
			|| LightClusterBuffer == nullptr || ProbeResources.Constants == nullptr)
			return;
		ENGINE_CORE_ASSERT(Pipelines->Precipitation != nullptr, "the pipeline set has no Precipitation pass");
		if (Pipelines->Precipitation == nullptr)
		{
			frame.KeepFirstError(MakeError(ErrorCode::InvalidState, "the scene renderer's pipelines have no Precipitation pass; the precipitation is not drawn"));
			return;
		}
		auto set = GetViewForwardSet(frame);
		if (!set)
		{
			frame.KeepFirstError(std::unexpected(std::move(set).error()));
			return;
		}
		nvrhi::ICommandList& commandList = *frame.CommandList;
		frame.Recording->BeginPass("Precipitation", &commandList);
		RenderPassCounters counters;
		Pipelines->Precipitation->Record(commandList,
			{ .ColorFramebuffer = Targets.ForwardFramebuffer,
				.VelocityFramebuffer = frame.Taa ? Targets.PrecipitationVelocityFramebuffer.Get() : nullptr,
				.ViewSet = *set,
				.DropCount = constants.DropCount,
				.SplashCount = constants.SplashCount },
			counters);
		frame.Recording->EndPass(counters);
		frame.PrecipitationDrops = constants.DropCount;
		frame.PrecipitationSplashes = constants.SplashCount;
	}

}
