#include "EnginePCH.h"
#include "Engine/Scene/Components/BuiltinComponents.h"

#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Scene/ComponentRegistration.h"

// The Fog category (M32, Docs/Decisions/0047-m32-fog-ssr.md decision 2; ADR 0042's phase-5 ledger: after Terrain, in
// landing order): the Fog component, the scene's distance and height fog, which every Lit view's forward shading, terrain,
// skybox, SSR composite and 3D sprites apply (Renderer/Fog.h, Shared/FogConstants.h); and M64's VolumetricFog after it
// (Docs/Decisions/0086-m64-volumetric-light.md decision 3A; ADR 0060's phase 12 ledger), the light the Fog scatters in a Lit
// main view's froxel volume (Renderer/VolumetricFog.h).

namespace Engine {

	namespace Utils {

		// The densest fog, per metre: at 10 /m a metre of fog is already 99.995 % opaque.
		constexpr double MaxFogDensity = 10.0;
		// The farthest fog start, in metres.
		constexpr double MaxFogStartDistance = 100000.0;
		// The height falloff's range, per metre: from fog that thins over a kilometre to fog that ends within centimetres.
		constexpr double MinFogHeightFalloff = 0.001;
		constexpr double MaxFogHeightFalloff = 100.0;
		// The strongest sun glow (a multiple of the light's colour times its intensity) and the glow exponent's range.
		constexpr double MaxFogSunGlow = 100.0;
		constexpr double MinFogSunGlowExponent = 1.0;
		constexpr double MaxFogSunGlowExponent = 1000.0;

		// A colour channel range: linear colours in [0, 1].
		static FieldMeta FogColorRange()
		{
			FieldMeta meta;
			meta.Min = 0.0;
			meta.Max = 1.0;
			return meta;
		}

	}

	void RegisterFogComponents(TypeRegistry& registry)
	{
		RegisterComponent<FogComponent>(registry, "Fog",
			"The scene's distance and height fog, drawn over every surface, terrain, 3D sprite and, optionally, the skybox by view depth (one per "
			"scene).")
			.Category("Fog")
			.Version(1)
			.Flags(ComponentFlags::UniquePerScene)
			.ColorField("Color", &FogComponent::Color, "The fog's linear colour.", Utils::FogColorRange())
			.Field("AmbientTint", &FogComponent::AmbientTint,
				"How much the environment's ambient light tints Color: 0 keeps Color, 1 multiplies it by the ambient light. Under an enabled Sky "
				"the light is the sky's horizon toward each view ray, so with a white Color and 1 the fogged distance meets the sky without a "
				"seam and darkens with it.",
				{ .Min = 0.0, .Max = 1.0 })
			.Field("Density", &FogComponent::Density, "The distance fog's density: the share of light it absorbs per metre of view depth, as an exponent.",
				{ .Min = 0.0, .Max = Utils::MaxFogDensity, .Unit = "1/m" })
			.Field("StartDistance", &FogComponent::StartDistance, "The view depth, in metres, where fog begins.",
				{ .Min = 0.0, .Max = Utils::MaxFogStartDistance, .Unit = "m" })
			.Field("MaxOpacity", &FogComponent::MaxOpacity, "The most fog any point receives, from none (0) to fully fogged (1).", { .Min = 0.0, .Max = 1.0 })
			.Field("HeightDensity", &FogComponent::HeightDensity, "The height fog's density per metre at BaseHeight; 0 has no height fog.",
				{ .Min = 0.0, .Max = Utils::MaxFogDensity, .Unit = "1/m" })
			.Field("HeightFalloff", &FogComponent::HeightFalloff,
				"How fast the height fog thins above BaseHeight and thickens below it, per metre, as an exponent.",
				{ .Min = Utils::MinFogHeightFalloff, .Max = Utils::MaxFogHeightFalloff, .Unit = "1/m" })
			.Field("BaseHeight", &FogComponent::BaseHeight, "The world height, in metres, where the height fog has HeightDensity.", { .Unit = "m" })
			.Field("SunGlow", &FogComponent::SunGlow,
				"How strongly the fog glows toward the first directional light, or an enabled Sky's Sun, as a multiple of that light's colour times its "
				"intensity; 0 has no glow.",
				{ .Min = 0.0, .Max = Utils::MaxFogSunGlow })
			.Field("SunGlowExponent", &FogComponent::SunGlowExponent, "How tightly the sun glow gathers around the light's direction: higher is tighter.",
				{ .Min = Utils::MinFogSunGlowExponent, .Max = Utils::MaxFogSunGlowExponent })
			.Field("FogSkybox", &FogComponent::FogSkybox, "Whether the skybox is fogged too, as if it lay infinitely far away.");

		registry.Enum<VolumetricFogQuality>("VolumetricFogQuality", "The size of a VolumetricFog's froxels and the number of its depth slices.")
			.Entry(VolumetricFogQuality::Low, "Low", "16-pixel froxels and 64 slices: the cheapest, with softer shafts.")
			.Entry(VolumetricFogQuality::Medium, "Medium", "8-pixel froxels and 64 slices.")
			.Entry(VolumetricFogQuality::High, "High", "8-pixel froxels and 128 slices: the finest in depth.")
			.Entry(VolumetricFogQuality::Ultra, "Ultra", "4-pixel froxels and 64 slices: the finest columns, at twice High's froxels.");

		RegisterComponent<VolumetricFogComponent>(registry, "VolumetricFog",
			"The light the scene's Fog scatters: the sun's shafts, a spot light's cone and a lamp's halo in the fog, in a froxel volume out to "
			"MaxDistance, beyond which the Fog goes on without them (one per scene, on the Fog's entity). Presentation only.")
			.Category("Fog")
			.Version(1)
			.Flags(ComponentFlags::UniquePerScene)
			.Requires<FogComponent>()
			.Field("Quality", &VolumetricFogComponent::Quality,
				"The froxels' size and the depth slices: Low is cheapest, High finest in depth, Ultra finest across the view. Removing the component "
				"turns the volume off.")
			.Field("MaxDistance", &VolumetricFogComponent::MaxDistance,
				"The view depth, in metres, the volume reaches (the camera's far clip if nearer); beyond it the Fog is drawn without shafts.",
				{ .Min = static_cast<double>(MinVolumetricFogMaxDistance), .Max = static_cast<double>(MaxVolumetricFogMaxDistance), .Unit = "m" })
			.Field("Scattering", &VolumetricFogComponent::Scattering,
				"The share of the Fog's extinction that scatters the lights toward the eye, from none (0) to all (1).", { .Min = 0.0, .Max = 1.0 })
			.Field("Anisotropy", &VolumetricFogComponent::Anisotropy,
				"How much the fog scatters light forward: 0 alike in every direction, toward 0.9 a bright halo looking into a light, negative backward.",
				{ .Min = -static_cast<double>(MaxVolumetricFogAnisotropy), .Max = static_cast<double>(MaxVolumetricFogAnisotropy) })
			.Field("SunIntensity", &VolumetricFogComponent::SunIntensity,
				"A multiplier of the directional lights' light in the fog: brighter shafts without a thicker fog.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxVolumetricFogIntensity) })
			.Field("LightIntensity", &VolumetricFogComponent::LightIntensity,
				"A multiplier of the point and spot lights' light in the fog: a brighter beam or halo without a thicker fog.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxVolumetricFogIntensity) });
	}

}
