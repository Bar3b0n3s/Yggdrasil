#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/VolumetricFog.h"
#include "Shared/EnvironmentConstants.h"
#include "Shared/FogConstants.h"

#include <cstddef>
#include <optional>
#include <span>

// The view's fog (M32, Docs/Decisions/0047-m32-fog-ssr.md decisions 3 and 5; Architecture §8.6): the scene's Fog component,
// extracted into RenderSnapshot::Fog, drawn by every pass that shades the world in a Lit view: the forward passes' opaque and
// transparent shading (Passes/Scene.slang) and the terrains' (Passes/Terrain.slang), the skybox with FogSkybox
// (Passes/Skybox.slang), the SSR composite, whose addition is weighed by the point's remaining transparency (Passes/Ssr.slang),
// the Sprites stage's world-space quads (Passes/Quad.slang: blended quads fogged) and, from M33's merge, the particles
// (Passes/Particles.slang: alpha particles blended toward the fog's colour, additive ones faded). The model is
// Common/Fog.slang's: distance is view depth, so an orthographic camera fogs as evenly as a perspective one. A view without
// fog (no Fog component, a view other than Lit, the wireframe, no camera) has FogConstants::Enabled 0, and every pass then
// renders exactly as before M32. Particles are fogged by M33's particle program; World-space UI and world text are not
// fogged (Docs/Backlog.md §6). lighting.bake's probe captures turn the fog off (Renderer/ProbeCapture.h). M64
// (Docs/Decisions/0086-m64-volumetric-light.md decision 3D): a Lit main view with a VolumetricFog lights the fog's medium in a
// froxel volume (Renderer/VolumetricFog.h) out to its far depth, which the fogged passes sample where FogConstants'
// VolumeSlices is not 0, the analytic fog taking over beyond it (Common/Fog.slang's EvaluateFog and EvaluateSkyFog): the
// forward passes, the terrains, the water, the lit and unlit particles and trails, the precipitation, the skybox and the Sky
// with FogSkybox, and the SSR composite's fade (decision 3E). The QuadBatcher's world quads, the mirror views, the texture
// views and the probe captures keep the analytic fog; without a volume the arithmetic is M32's exactly.

namespace Engine {

	// The view's FogConstants (Shared/FogConstants.h) for `fog`, seen by `camera`, with `lights[glowLight]` as the sun (M45,
	// Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3: GetSkyGlowLight, Renderer/SkyAtmosphere.h, an enabled Sky's Sun
	// light, else the first directional light of `lights`) and `environment` (the view's EnvironmentConstants) as the ambient
	// light, in a view an enabled Sky lights when `skyLit` (SceneRenderer's PrepareSky took it):
	//   - Enabled: `fogged` (the view applies fog: a Lit view with a camera, outside the wireframe) and fog.Enabled; every other
	//     member is filled either way;
	//   - Color: fog.Color times lerp(1, ambient, AmbientTint), ambient being the environment's mean SH9 irradiance / pi
	//     (IrradianceSH9[0] times the SH basis' constant term, 0.282095) with an environment map, its AmbientColor without;
	//     when `skyLit`, fog.Color alone, and SkyTint the AmbientTint: the shaders tint it by the sky's horizon toward each view
	//     ray instead (ADR 0067 item 4; Common/Fog.slang's GetFogColor), from Horizon, which the sky's GPU copy writes
	//     (RecordSkyResultCopies) and which is zero here. Without `skyLit`, SkyTint is 0;
	//   - CameraPosition and ViewForward: camera.Position and the camera's -Z axis in world space (from camera.View, normalized;
	//     -Z when the matrix holds none); Orthographic for an orthographic projection;
	//   - SunDirection and SunColor: toward the glow light (its -Direction, normalized) and fog.SunGlow times its Color times its
	//     Intensity; +Y and zero without one (an empty glowLight, an index outside `lights`, a light that is not directional, or
	//     one without a finite, non-zero direction);
	//   - the densities, distances, opacity, falloff and exponent made usable: a non-finite value takes RenderFog's default and
	//     each is clamped to its Fog component range (Density and HeightDensity [0, 10] per metre, StartDistance [0, 100000] m,
	//     MaxOpacity and AmbientTint [0, 1], HeightFalloff [0.001, 100] per metre, SunGlow [0, 100], SunGlowExponent [1, 1000]),
	//     BaseHeight any finite value, and each colour channel finite and at least 0;
	//   - ClearColor: camera.ClearColor made usable the same way; SkyIsClearColor 0, which the renderer sets to 1 for a view
	//     whose cleared pixels no skybox draws over (M32's milestone review);
	//   - VolumeDistance and VolumeSlices (M64, decision 3D): `volume`'s FarDepth and Slices when the view is fogged (Enabled 1)
	//     and `volume` is a grid that is not empty (the view's volume exists: SceneRenderer's PrepareVolumetricFog made it), so
	//     the fog is analytic only beyond FarDepth; 0 and 0 otherwise (no volume: every view but a Lit main view with an
	//     enabled VolumetricFog, a mirror view's own constants, a volume that could not be created), and the fog is M32's.
	// Pure, thread-safe.
	[[nodiscard]] FogConstants MakeFogConstants(const RenderFog& fog, const CameraData& camera, std::span<const LightData> lights,
		std::optional<size_t> glowLight, const EnvironmentConstants& environment, bool fogged, bool skyLit, const VolumetricFogGrid* volume = nullptr);

}
