#pragma once

#include "Shared/ShaderTypes.h"

#if !defined(ENGINE_SHADER)
	#include <cstddef>
	#include <cstdint>

namespace Engine {

#endif

	// The samples of the sky's horizon that a view's fog takes under an enabled Sky (FogConstants::Horizon; ADR 0067 item 4):
	// one per column of the sky-view LUT (SkyViewLutWidth, Renderer/SkyAtmosphere.h; SkyViewLutSize.x, Common/Atmosphere.slang),
	// at the same world azimuths, so the fog's horizon is the sky's own.
#if defined(ENGINE_SHADER)
	static const uint FogHorizonSamples = 192;
#else
inline constexpr uint32_t FogHorizonSamples = 192;
#endif

	// The view's fog (M32, Docs/Decisions/0047-m32-fog-ssr.md decisions 3 and 5; Renderer/Fog.h, Common/Fog.slang): one
	// constant buffer per view, written by the scene renderer with the other per-view constants from the snapshot's RenderFog
	// (MakeFogConstants), and read by the forward passes (b5 of the forward view layout), the terrain, the skybox (b5), the SSR
	// composite (b5), the QuadBatcher's Hdr and HdrLit pipelines (b1) and, from M33's merge, the Particles program (b1;
	// Docs/Decisions/0048-m33-particle-look.md decision 10); M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3D): the
	// programs that also bind the view's volumetric fog (the forward set's t29, the Skybox's t0, the Sky draw's t6, the SSR
	// composite's t9 and the unlit Particles set's t2) read VolumeDistance and VolumeSlices. Self-contained: with a world
	// position, the camera's position and forward axis here give the point's view depth and view ray, so a pass needs no other
	// constants to fog. Without fog (no Fog component, a view other than Lit, the wireframe) Enabled is 0 and nothing reads the
	// rest.
	struct FogConstants
	{
		// The fog's colour before the sun glow, linear: Fog.Color tinted by the environment's ambient light (lerp(1, ambient,
		// AmbientTint)), or under an enabled Sky Fog.Color alone, which the shaders tint by the sky's horizon (SkyTint); and the
		// distance fog's density per metre of view depth.
		Float3 Color;
		float Density = 0.0f;
		// The camera's position in render space (M68: relative to the snapshot's Origin; Renderer/RenderSnapshot.h, §8.2) and
		// the view depth where fog begins.
		Float3 CameraPosition;
		float StartDistance = 0.0f;
		// The camera's forward axis (its -Z) in world space, unit; and the most fog a point receives, in [0, 1].
		Float3 ViewForward;
		float MaxOpacity = 0.0f;
		// The direction toward the glow's light, unit (an enabled Sky's Sun, else the light list's first directional light, in
		// canonical order: GetSkyGlowLight, Renderer/SkyAtmosphere.h); and the glow's exponent.
		Float3 SunDirection;
		float SunGlowExponent = 1.0f;
		// The glow's radiance at its centre: Fog.SunGlow times that light's Color times its Intensity; zero without a
		// directional light. And the height fog's density per metre at BaseHeight.
		Float3 SunColor;
		float HeightDensity = 0.0f;
		float HeightFalloff = 1.0f; // per metre of height, > 0
		float BaseHeight = 0.0f;    // metres in render space (M68: the fog's BaseHeight less the snapshot's Origin.y)
		uint32_t Enabled = 0;       // 1: the view is fogged
		uint32_t FogSkybox = 0;     // 1: the skybox is fogged too
		uint32_t Orthographic = 0;  // 1: an orthographic camera (each pixel's view ray is ViewForward)
		// ADR 0067 item 4: how much the colour along a view ray takes the sky's horizon toward the ray's azimuth (Horizon):
		// Color * lerp(1, horizon, SkyTint). Fog.AmbientTint in a view an enabled Sky lights, else 0 (Color then holds the
		// ambient tint, and Horizon is unread).
		float SkyTint = 0.0f;
		// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3D; the two padding words before it): the view's volumetric
		// fog (Renderer/VolumetricFog.h), which the programs that bind it as FogVolume (FOG_VOLUME) sample in Common/Fog.slang's
		// EvaluateFog: its far view depth in metres, where the analytic fog takes over (from max(StartDistance, VolumeDistance)),
		// and its slices, 0 without a volume (every view but a Lit main view whose VolumetricFog is enabled and whose volume
		// exists), which keeps the analytic fog's arithmetic exactly. A mirror view's constants carry none.
		float VolumeDistance = 0.0f;
		uint32_t VolumeSlices = 0;
		// M32's milestone review: the camera's clear colour (linear, CameraData::ClearColor), and whether it is the view's
		// sky (1: no skybox draws over the cleared pixels, set by the renderer). With FogSkybox the skybox pass then fogs the
		// cleared pixels as the sky, so a void below a bridge and the world's edge fade into the fog as a skybox does.
		Float3 ClearColor;
		uint32_t SkyIsClearColor = 0;
		// ADR 0067 item 4: the sky's radiance at the horizon (rgb, times the Sky's Intensity), sample i at the world azimuth
		// of the sky-view LUT's column i (atan2(x, -z) = (i + 0.5) / FogHorizonSamples * 2 pi - pi), seen from the camera
		// along the level ray (elevation 0), as the Sky pass draws it there; the w of samples 0, 1 and 2 hold the r, g and b
		// of the samples' mean, toward which a steep ray fades (Common/Fog.slang's GetFogHorizon), the other w 0.
		// Written by the sky's GPU copy (CSSkyFinalize, RecordSkyResultCopies) in a view an enabled Sky lights; zero from
		// the CPU.
		Float4 Horizon[FogHorizonSamples];
	};

#if !defined(ENGINE_SHADER)
	static_assert(sizeof(FogConstants) == 128 + 16 * FogHorizonSamples, "FogConstants must match its constant-buffer layout");
	static_assert(offsetof(FogConstants, Density) == 12 && offsetof(FogConstants, CameraPosition) == 16 && offsetof(FogConstants, StartDistance) == 28
			&& offsetof(FogConstants, ViewForward) == 32 && offsetof(FogConstants, MaxOpacity) == 44 && offsetof(FogConstants, SunDirection) == 48
			&& offsetof(FogConstants, SunGlowExponent) == 60 && offsetof(FogConstants, SunColor) == 64 && offsetof(FogConstants, HeightDensity) == 76
			&& offsetof(FogConstants, HeightFalloff) == 80 && offsetof(FogConstants, Enabled) == 88 && offsetof(FogConstants, Orthographic) == 96
			&& offsetof(FogConstants, SkyTint) == 100 && offsetof(FogConstants, VolumeDistance) == 104
			&& offsetof(FogConstants, VolumeSlices) == 108 && offsetof(FogConstants, ClearColor) == 112 && offsetof(FogConstants, SkyIsClearColor) == 124
			&& offsetof(FogConstants, Horizon) == 128,
		"FogConstants members must sit where the constant-buffer layout puts them");

}
#endif
