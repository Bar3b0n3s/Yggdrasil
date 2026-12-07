#include "EnginePCH.h"
#include "Engine/Scene/Components/BuiltinComponents.h"

#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Random.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Scene/ComponentRegistration.h"

#include <nlohmann/json.hpp>

#include <format>
#include <optional>
#include <utility>

// The Rendering category (Docs/Decisions/0006-m3-decisions.md, decision 9): mesh drawing, cameras, lights, the scene's
// environment and post-processing, and text. Colours are linear and registered as Color fields in [0, 1] (light and
// ambient strength comes from the Intensity fields); angles are degrees, distances metres. Bounds that are not whole
// numbers are float constants, so a value written with the bound's own decimal spelling reads back in range.

namespace Engine {

	namespace Utils {

		// The smallest positive length a camera, light or post effect accepts, in metres.
		constexpr float MinRenderLength = 0.001f;
		// The perspective vertical field of view, in degrees: a projection needs an angle strictly between 0 and 180.
		constexpr double MinVerticalFov = 1.0;
		constexpr double MaxVerticalFov = 179.0;
		// The largest spot cone angle, measured from the light's axis (a half angle), in degrees: below 90, so the cone
		// stays a cone and its shadow frustum (§8.7) a valid perspective projection.
		constexpr double MaxSpotConeAngle = 89.0;
		// The exposure compensation range of PostProcess, in EV (stops): 2^EV stays far inside the float range. M26: also the
		// range of the adapted exposure's bounds (AutoExposureMinEV and AutoExposureMaxEV).
		constexpr double MaxExposureEV = 16.0;
		// M26 (Docs/Decisions/0037-m26-contract.md decision 27): the automatic exposure's adaptation speeds, in EV per second.
		constexpr float MinExposureSpeed = 0.01f;
		constexpr double MaxExposureSpeed = 100.0;
		// M26: the screen-space reflections' ray length and assumed surface thickness, in metres.
		constexpr float MinSsrMaxDistance = 0.1f;
		constexpr double MaxSsrMaxDistance = 1000.0;
		constexpr float MinSsrThickness = 0.001f;
		constexpr double MaxSsrThickness = 10.0;
		// The smallest SSAO radius, in metres.
		constexpr float MinSsaoRadius = 0.01f;
		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3E): CameraLens's bounds: the focus distance in metres, the
		// f-number, the largest blur radius in pixels of a 1080-pixel-high image and the vignette's smallest smoothness.
		constexpr float MinFocusDistance = 0.1f;
		constexpr double MaxFocusDistance = 10000.0;
		constexpr float MinFStop = 0.7f;
		constexpr double MaxFStop = 32.0;
		constexpr double MinLensBlur = 1.0;
		constexpr double MaxLensBlur = 64.0;
		constexpr float MinVignetteSmoothness = 0.01f;
		// The text size range, in pixels per em at the 1080p reference height: the largest is about 93 screen heights per em on
		// the screen and 1 km per em in the world (WorldTextPixelsPerMetre, Renderer/RenderSnapshot.h).
		constexpr double MinTextSize = 1.0;
		constexpr double MaxTextSize = 100000.0;
		// The largest environment intensity: the largest finite binary16 value, which the renderer clamps it to like the baked
		// environment it scales (Renderer/Private/LightingInputs.h).
		constexpr double MaxEnvironmentIntensity = 65504.0;

		// A colour channel range: linear colours in [0, 1].
		static FieldMeta ColorRange()
		{
			FieldMeta meta;
			meta.Min = 0.0;
			meta.Max = 1.0;
			return meta;
		}

		// A projection needs a depth range: the near plane strictly before the far plane.
		static void ValidateCamera(const CameraComponent& camera, ValidationContext& context)
		{
			if (!(camera.NearClip < camera.FarClip))
				context.Error("FarClip", "must be greater than NearClip");
		}

		static void MakeCameraValid(CameraComponent& camera, Random& /*random*/)
		{
			if (camera.FarClip < camera.NearClip)
				std::swap(camera.NearClip, camera.FarClip);
			if (camera.FarClip == camera.NearClip)
				camera.FarClip = camera.NearClip + 1.0f;
		}

		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3A): a camera draws at most MaxRenderLayers
		// layers, which is every layer a project declares.
		static void ValidateCameraLayers(const CameraLayersComponent& layers, ValidationContext& context)
		{
			if (layers.Layers.size() > MaxRenderLayers)
				context.Error("Layers", std::format("must hold at most {} layer names, not {}", MaxRenderLayers, layers.Layers.size()));
		}

		static void MakeCameraLayersValid(CameraLayersComponent& layers, Random& /*random*/)
		{
			if (layers.Layers.size() > MaxRenderLayers)
				layers.Layers.resize(MaxRenderLayers);
		}

		// The light fades from full strength at the inner cone to zero at the outer one, so the inner cone is strictly
		// narrower (equal angles would make the falloff a division by zero).
		static void ValidateSpotLight(const SpotLightComponent& light, ValidationContext& context)
		{
			if (!(light.InnerConeAngle < light.OuterConeAngle))
				context.Error("InnerConeAngle", "must be less than OuterConeAngle");
		}

		static void MakeSpotLightValid(SpotLightComponent& light, Random& /*random*/)
		{
			if (light.OuterConeAngle < light.InnerConeAngle)
				std::swap(light.InnerConeAngle, light.OuterConeAngle);
			if (light.InnerConeAngle == light.OuterConeAngle)
			{
				if (light.OuterConeAngle > 0.0f)
					light.InnerConeAngle = light.OuterConeAngle * 0.5f;
				else
					light.OuterConeAngle = static_cast<float>(MaxSpotConeAngle);
			}
		}

		// The PointLight component from version 1 to 2 (M23, R-PLS; Docs/Decisions/0034-m23-contract.md decision 3): writes
		// "CastShadows": false, a version 1 light casting no shadows, and keeps every other member. Errors: Validation
		// (located within the component) for a component that is not an object.
		static Status MigratePointLightV1(Json& component)
		{
			ENGINE_TRY(JsonReader(component).ExpectType(JsonType::Object));
			component["CastShadows"] = false;
			return {};
		}

		// Automatic exposure adapts within [AutoExposureMinEV, AutoExposureMaxEV] (Renderer/AutoExposure.h), so the range is not
		// inverted (equal bounds fix the adapted exposure).
		static void ValidatePostProcess(const PostProcessComponent& post, ValidationContext& context)
		{
			if (post.AutoExposureMaxEV < post.AutoExposureMinEV)
				context.Error("AutoExposureMaxEV", "must not be less than AutoExposureMinEV");
		}

		static void MakePostProcessValid(PostProcessComponent& post, Random& /*random*/)
		{
			if (post.AutoExposureMaxEV < post.AutoExposureMinEV)
				std::swap(post.AutoExposureMinEV, post.AutoExposureMaxEV);
		}

		// The PostProcess component from version 1 to 2 (M26, R-AEX, R-LUT, R-TAA, R-SSR; Docs/Decisions/0037-m26-contract.md
		// decision 12): FxaaEnabled becomes AntiAliasing in its place, "Fxaa" for true and "None" for false, and every other
		// member is kept; the members version 2 adds (the exposure mode and range, the LUT, SSR) are left to their defaults,
		// which render as version 1 did. A component without FxaaEnabled keeps every member (its AntiAliasing then takes its
		// default, Fxaa, as version 1's absent FxaaEnabled took true). Migrations.cpp's follow-up migrates the component's prefab
		// overrides through this function too. Errors: Validation (located within the component) for a component that is not
		// an object or a FxaaEnabled that is not a boolean.
		static Status MigratePostProcessV1(Json& component)
		{
			const JsonReader reader(component);
			ENGINE_TRY(reader.ExpectType(JsonType::Object));
			const std::optional<JsonReader> fxaa = reader.FindMember("FxaaEnabled");
			if (!fxaa)
				return {};
			ENGINE_TRY_ASSIGN(const bool enabled, fxaa->ReadBool());
			Json migrated = Json::object();
			for (auto member = component.begin(); member != component.end(); ++member)
			{
				if (member.key() == "FxaaEnabled")
					migrated["AntiAliasing"] = enabled ? "Fxaa" : "None";
				else
					migrated[member.key()] = *member;
			}
			component = std::move(migrated);
			return {};
		}

	}

	void RegisterRenderingComponents(TypeRegistry& registry)
	{
		registry.Enum<ProjectionType>("ProjectionType", "How a camera projects the scene onto the screen.")
			.Entry(ProjectionType::Perspective, "Perspective", "Perspective projection with the vertical field of view VerticalFov.")
			.Entry(ProjectionType::Orthographic, "Orthographic", "Parallel projection whose half height is OrthographicSize.");

		registry.Enum<ClearMode>("ClearMode", "What a camera draws behind the scene's geometry.")
			.Entry(ClearMode::Skybox, "Skybox", "The scene's Sky, or its Environment skybox (its fallback colour when none is shown).")
			.Entry(ClearMode::Color, "Color", "The camera's ClearColor.");

		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3G).
		registry.Enum<CameraTargetPath>("CameraTargetPath", "How a camera target's texture view is post-processed.")
			.Entry(CameraTargetPath::Simple, "Simple",
				"The scene's tonemapper and grading LUT, exposed as the view that shows it; no ambient occlusion, reflections, bloom, "
				"anti-aliasing or shadows.")
			.Entry(CameraTargetPath::Full, "Full",
				"The scene's PostProcess with the texture view's own TAA and exposure history, its own shadows and planar reflections.");

		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3E).
		registry.Enum<DepthOfFieldQuality>("DepthOfFieldQuality", "How many taps a camera lens's depth-of-field blur gathers.")
			.Entry(DepthOfFieldQuality::Low, "Low", "16 taps: fastest, grainiest at large blurs.")
			.Entry(DepthOfFieldQuality::Medium, "Medium", "32 taps (the default).")
			.Entry(DepthOfFieldQuality::High, "High", "48 taps: smoothest, slowest.");

		registry.Enum<Tonemapper>("Tonemapper", "The curve that maps HDR scene colours to the display.")
			.Entry(Tonemapper::AgX, "AgX", "AgX: filmic, hue-preserving highlight roll-off (the default).")
			.Entry(Tonemapper::ACES, "ACES", "The ACES filmic approximation: higher contrast and saturation.")
			.Entry(Tonemapper::PbrNeutral, "PbrNeutral", "Khronos PBR Neutral: keeps base colours faithful up to the highlights.")
			.Entry(Tonemapper::Linear, "Linear", "No curve: exposure only, then clamped to the display range.");

		registry.Enum<SsaoQuality>("SsaoQuality", "The sample count of screen-space ambient occlusion (GTAO).")
			.Entry(SsaoQuality::Low, "Low", "Fewest samples: fastest, noisiest.")
			.Entry(SsaoQuality::Medium, "Medium", "Balanced sample count (the default).")
			.Entry(SsaoQuality::High, "High", "Most samples: smoothest, slowest.");

		// M26 (Docs/Decisions/0037-m26-contract.md decisions 12 and 27): PostProcess version 2's enums.
		registry.Enum<ExposureMode>("ExposureMode", "How the image is exposed.")
			.Entry(ExposureMode::Manual, "Manual", "The image is multiplied by 2^ExposureEV.")
			.Entry(ExposureMode::Auto, "Auto",
				"A histogram of the image's luminance adapts the exposure towards middle grey, ExposureEV added as compensation.");

		registry.Enum<AntiAliasing>("AntiAliasing", "How edges are anti-aliased.")
			.Entry(AntiAliasing::None, "None", "No anti-aliasing.")
			.Entry(AntiAliasing::Fxaa, "Fxaa", "FXAA on the final image (the default).")
			.Entry(AntiAliasing::Taa, "Taa", "Temporal anti-aliasing: the jittered image resolved against its history (off in pixel-art mode).");

		registry.Enum<TextSpace>("TextSpace", "Where a text element is placed.")
			.Entry(TextSpace::Screen, "Screen", "On the screen, positioned by Anchor, Pivot and Offset.")
			.Entry(TextSpace::World, "World", "In the world, at the entity's transform.");

		registry.Enum<TextAlignment>("TextAlignment", "How the lines of a text element are aligned to each other.")
			.Entry(TextAlignment::Left, "Left", "Lines start at the left edge of the text block.")
			.Entry(TextAlignment::Center, "Center", "Lines are centred in the text block.")
			.Entry(TextAlignment::Right, "Right", "Lines end at the right edge of the text block.")
			.Entry(TextAlignment::Start, "Start",
				"Each line starts where its paragraph's direction starts: at the left edge for a left-to-right paragraph, at the right edge for a "
				"right-to-left one (Arabic, Hebrew); a paragraph without a strong character reads left to right. The Text component reads it as Left.")
			.Entry(TextAlignment::End, "End",
				"Each line ends where its paragraph's direction ends: at the right edge for a left-to-right paragraph, at the left edge for a "
				"right-to-left one. The Text component reads it as Right.");

		RegisterComponent<MeshRendererComponent>(registry, "MeshRenderer", "Draws a mesh asset with one material per submesh.")
			.Category("Rendering")
			.Version(1)
			.Field("Mesh", &MeshRendererComponent::Mesh, "The mesh to draw; null draws nothing.")
			.Field("Materials", &MeshRendererComponent::Materials,
				"One material per submesh; an empty list or a null slot uses the mesh's default material for that submesh.")
			.Field("CastShadows", &MeshRendererComponent::CastShadows, "Whether the mesh casts shadows.")
			.Field("ReceiveShadows", &MeshRendererComponent::ReceiveShadows, "Whether shadows fall on the mesh.")
			.Field("Visible", &MeshRendererComponent::Visible, "Whether the mesh is drawn at all.");

		RegisterComponent<CameraComponent>(registry, "Camera", "Renders the scene from the entity, looking down its local -Z axis.")
			.Category("Rendering")
			.Version(1)
			.Field("Projection", &CameraComponent::Projection, "Perspective or orthographic projection.")
			.Field("VerticalFov", &CameraComponent::VerticalFov, "The vertical field of view of the perspective projection, in degrees.",
				{ .Min = Utils::MinVerticalFov, .Max = Utils::MaxVerticalFov, .Unit = "deg" })
			.Field("OrthographicSize", &CameraComponent::OrthographicSize, "Half the visible height of the orthographic projection, in metres.",
				{ .Min = Utils::MinRenderLength, .Unit = "m" })
			.Field("NearClip", &CameraComponent::NearClip, "The near clipping distance, in metres; below FarClip.",
				{ .Min = Utils::MinRenderLength, .Unit = "m" })
			.Field("FarClip", &CameraComponent::FarClip, "The far clipping distance, in metres; beyond it nothing is drawn or culled in.",
				{ .Min = Utils::MinRenderLength, .Unit = "m" })
			.Field("Primary", &CameraComponent::Primary,
				"Whether this is the scene's primary camera (exactly one active camera should be); a camera with a CameraTarget never renders the "
				"game view.")
			.Field("Clear", &CameraComponent::Clear, "What the camera draws behind the scene.")
			.ColorField("ClearColor", &CameraComponent::ClearColor, "The linear background colour when Clear is Color.", Utils::ColorRange())
			.Validate(&Utils::ValidateCamera)
			.Generate(&Utils::MakeCameraValid);

		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3A; ADR 0060's phase-9 ledger): after the
		// Camera, in this order.
		RegisterComponent<CameraTargetComponent>(registry, "CameraTarget",
			"Renders the entity's camera into a texture view that UI raw images show, instead of the game view.")
			.Category("Rendering")
			.Version(1)
			.Requires<CameraComponent>()
			.Field("Width", &CameraTargetComponent::Width, "The texture view's width in pixels.",
				{ .Min = static_cast<double>(MinTextureViewSize), .Max = static_cast<double>(MaxTextureViewSize), .Unit = "px" })
			.Field("Height", &CameraTargetComponent::Height, "The texture view's height in pixels.",
				{ .Min = static_cast<double>(MinTextureViewSize), .Max = static_cast<double>(MaxTextureViewSize), .Unit = "px" })
			.Field("UpdateInterval", &CameraTargetComponent::UpdateInterval,
				"Renders on every Nth render of the view that shows it (4 at 60 frames a second is 15 a second); between renders its raw "
				"images show its last image.",
				{ .Min = 1.0, .Max = static_cast<double>(MaxTextureViewInterval), .Unit = "frames" })
			.Field("Path", &CameraTargetComponent::Path, "How the texture view is post-processed: Simple (cheap) or Full (its own TAA, exposure and shadows).");

		RegisterComponent<CameraLayersComponent>(registry, "CameraLayers",
			"The render layers the entity's camera draws; a camera without one draws every layer.")
			.Category("Rendering")
			.Version(1)
			.Requires<CameraComponent>()
			.Field("Layers", &CameraLayersComponent::Layers,
				"Names of the project's RenderLayers the camera draws, at most 32; an undeclared name adds none (RENDER_LAYER_UNKNOWN), so an "
				"empty list, or one of undeclared names, draws nothing.")
			.Validate(&Utils::ValidateCameraLayers)
			.Generate(&Utils::MakeCameraLayersValid);

		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3E; ADR 0060's phase 11 ledger): after CameraLayers.
		RegisterComponent<CameraLensComponent>(registry, "CameraLens",
			"The entity's camera lens: depth of field and a vignette, drawn in the views its camera renders.")
			.Category("Rendering")
			.Version(1)
			.Requires<CameraComponent>()
			.Field("DepthOfField", &CameraLensComponent::DepthOfField,
				"Whether what lies nearer or farther than FocusDistance is blurred (a perspective camera only, RENDER_CAMERA_LENS_IGNORED).")
			.Field("FocusDistance", &CameraLensComponent::FocusDistance,
				"The distance in sharp focus, in metres; set it from a raycast in OnFixedUpdate to focus on what the camera looks at.",
				{ .Min = Utils::MinFocusDistance, .Max = Utils::MaxFocusDistance, .Unit = "m" })
			.Field("FStop", &CameraLensComponent::FStop,
				"The aperture's f-number: a smaller one blurs more, as a real lens's does at the camera's field of view.",
				{ .Min = Utils::MinFStop, .Max = Utils::MaxFStop })
			.Field("Quality", &CameraLensComponent::Quality, "How many taps the blur gathers.")
			.Field("MaxBlur", &CameraLensComponent::MaxBlur, "The largest blur radius, in pixels of a 1080-pixel-high image (scaled with the view).",
				{ .Min = Utils::MinLensBlur, .Max = Utils::MaxLensBlur, .Unit = "px" })
			.Field("VignetteIntensity", &CameraLensComponent::VignetteIntensity, "How much the corners darken, from 0 (no vignette) to 1 (black).",
				{ .Min = 0.0, .Max = 1.0 })
			.Field("VignetteSmoothness", &CameraLensComponent::VignetteSmoothness,
				"How far from the corners the darkening starts, as a share of the centre-to-corner distance.",
				{ .Min = Utils::MinVignetteSmoothness, .Max = 1.0 });

		RegisterComponent<RenderLayerComponent>(registry, "RenderLayer",
			"The render layer the entity and its descendants down to the next RenderLayer draw in.")
			.Category("Rendering")
			.Version(1)
			.Field("Layer", &RenderLayerComponent::Layer,
				"A name of the project's RenderLayers; a camera draws the entity only when its CameraLayers name it, and an undeclared name "
				"draws in Default (RENDER_LAYER_UNKNOWN).");

		RegisterComponent<DirectionalLightComponent>(registry, "DirectionalLight", "A sun-like light shining down the entity's local -Z axis.")
			.Category("Rendering")
			.Version(1)
			.ColorField("Color", &DirectionalLightComponent::Color, "The linear light colour.", Utils::ColorRange())
			.Field("Intensity", &DirectionalLightComponent::Intensity, "The unitless brightness multiplied with Color.", { .Min = 0.0 })
			.Field("CastShadows", &DirectionalLightComponent::CastShadows, "Whether the light casts cascaded soft shadows.")
			.Field("ShadowDistance", &DirectionalLightComponent::ShadowDistance, "How far from the camera shadows reach, in metres.",
				{ .Min = Utils::MinRenderLength, .Unit = "m" })
			.Field("CascadeCount", &DirectionalLightComponent::CascadeCount, "The number of shadow cascades, from 1 to 4.",
				{ .Min = 1.0, .Max = 4.0 })
			.Field("CascadeSplitLambda", &DirectionalLightComponent::CascadeSplitLambda,
				"The cascade split blend from uniform (0) to logarithmic (1).", { .Min = 0.0, .Max = 1.0 })
			.Field("LightAngle", &DirectionalLightComponent::LightAngle,
				"The angular diameter of the light source, in degrees; larger values soften shadow penumbrae.",
				{ .Min = 0.0, .Max = 90.0, .Unit = "deg" })
			.Field("DepthBias", &DirectionalLightComponent::DepthBias, "The shadow depth bias, in shadow-map texels.", { .Min = 0.0 })
			.Field("NormalBias", &DirectionalLightComponent::NormalBias, "The shadow normal-offset bias, in shadow-map texels.", { .Min = 0.0 });

		RegisterComponent<PointLightComponent>(registry, "PointLight", "A light shining in every direction from the entity.")
			.Category("Rendering")
			.Version(2)
			.Migration(1, &Utils::MigratePointLightV1)
			.ColorField("Color", &PointLightComponent::Color, "The linear light colour.", Utils::ColorRange())
			.Field("Intensity", &PointLightComponent::Intensity, "The unitless brightness multiplied with Color.", { .Min = 0.0 })
			.Field("Range", &PointLightComponent::Range, "The distance at which the light's falloff reaches zero, in metres.",
				{ .Min = Utils::MinRenderLength, .Unit = "m" })
			.Field("CastShadows", &PointLightComponent::CastShadows,
				"Whether the light casts soft shadows (a view shadows its 16 most important point lights, the four most important at full "
				"resolution; the shadow budget applies).")
			.Field("SourceRadius", &PointLightComponent::SourceRadius,
				"The radius of the emitting sphere, in metres; widens highlights and shadow penumbrae.", { .Min = 0.0, .Unit = "m" });

		RegisterComponent<SpotLightComponent>(registry, "SpotLight", "A cone of light shining down the entity's local -Z axis.")
			.Category("Rendering")
			.Version(1)
			.ColorField("Color", &SpotLightComponent::Color, "The linear light colour.", Utils::ColorRange())
			.Field("Intensity", &SpotLightComponent::Intensity, "The unitless brightness multiplied with Color.", { .Min = 0.0 })
			.Field("Range", &SpotLightComponent::Range, "The distance at which the light's falloff reaches zero, in metres.",
				{ .Min = Utils::MinRenderLength, .Unit = "m" })
			.Field("InnerConeAngle", &SpotLightComponent::InnerConeAngle,
				"The angle from the axis inside which the light is at full strength, in degrees; below OuterConeAngle.",
				{ .Min = 0.0, .Max = Utils::MaxSpotConeAngle, .Unit = "deg" })
			.Field("OuterConeAngle", &SpotLightComponent::OuterConeAngle, "The angle from the axis at which the light fades to zero, in degrees.",
				{ .Min = 0.0, .Max = Utils::MaxSpotConeAngle, .Unit = "deg" })
			.Field("CastShadows", &SpotLightComponent::CastShadows, "Whether the light casts soft shadows (shadow atlas budget applies).")
			.Field("SourceRadius", &SpotLightComponent::SourceRadius,
				"The radius of the emitting disc, in metres; widens highlights and shadow penumbrae.", { .Min = 0.0, .Unit = "m" })
			.Validate(&Utils::ValidateSpotLight)
			.Generate(&Utils::MakeSpotLightValid);

		RegisterComponent<EnvironmentComponent>(registry, "Environment", "The scene's image-based lighting and skybox (one per scene).")
			.Category("Rendering")
			.Version(1)
			.Flags(ComponentFlags::UniquePerScene)
			.Field("Environment", &EnvironmentComponent::Environment, "The environment map; null lights the scene with FallbackColor.")
			.Field("Intensity", &EnvironmentComponent::Intensity, "The unitless strength of the image-based lighting.",
				{ .Min = 0.0, .Max = Utils::MaxEnvironmentIntensity })
			.Field("Rotation", &EnvironmentComponent::Rotation, "The rotation of the environment about the +Y axis, in degrees.",
				{ .Unit = "deg" })
			.Field("ShowSkybox", &EnvironmentComponent::ShowSkybox, "Whether cameras that clear to the skybox show the environment map.")
			.Field("SkyboxBlur", &EnvironmentComponent::SkyboxBlur, "How blurred the visible skybox is, from sharp (0) to fully blurred (1).",
				{ .Min = 0.0, .Max = 1.0 })
			.ColorField("FallbackColor", &EnvironmentComponent::FallbackColor,
				"The linear ambient colour used when no environment map is assigned.", Utils::ColorRange());

		// M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3; ADR 0060's phase-8 ledger: after Environment).
		RegisterComponent<SkyComponent>(registry, "Sky",
			"The scene's procedural sky (one per scene): an atmosphere lit by its Sun light, with the sun's disc, a moon, stars and a cloud "
			"layer; it lights the scene in the Environment's place.")
			.Category("Rendering")
			.Version(1)
			.Flags(ComponentFlags::UniquePerScene)
			.Field("Sun", &SkyComponent::Sun,
				"The sun: an entity with a DirectionalLight, whose direction, Color and Intensity light the atmosphere; null takes the scene's "
				"first DirectionalLight. It owns the fog's glow, and the shadow cascades while it is above the horizon.")
			.Field("Moon", &SkyComponent::Moon,
				"The moon: an entity turned as a DirectionalLight is, the moon toward its local +Z, normally a dim DirectionalLight (the "
				"moonlight), which owns the shadow cascades while the Sun is below the horizon; its phase follows its angle from the Sun. Null: "
				"no moon.")
			.Field("Intensity", &SkyComponent::Intensity, "The unitless strength of the sky's radiance and of the image-based light it gives.",
				{ .Min = 0.0, .Max = Utils::MaxEnvironmentIntensity })
			.Field("DriveLights", &SkyComponent::DriveLights,
				"Whether the Sun's and the Moon light's rendered colours take the atmosphere's transmittance (reddening at dusk, dark below the "
				"horizon; the moon's also its illuminated fraction). The components keep their authored Color, which scripts read.")
			.Field("Haze", &SkyComponent::Haze, "The density of the atmosphere's aerosols, a multiple of a clear day's (1).", { .Min = 0.0, .Max = 10.0 })
			.Field("Overcast", &SkyComponent::Overcast,
				"How far the sky turns toward a grey overcast, from 0 (clear) to 1 (a storm's); it dims the sun's and the moon's discs and, "
				"with DriveLights, the sun.",
				{ .Min = 0.0, .Max = 1.0 })
			.ColorField("GroundAlbedo", &SkyComponent::GroundAlbedo, "The linear albedo of the atmosphere's ground, which brightens the sky above it.",
				Utils::ColorRange())
			.Field("SunDisc", &SkyComponent::SunDisc,
				"The brightness of the sun's disc, a multiple of its physical radiance (1: the Sun light's illuminance over the disc); its "
				"size is the Sun light's LightAngle; 0 draws no disc.",
				{ .Min = 0.0, .Max = 1000.0 })
			.Field("MoonSize", &SkyComponent::MoonSize, "The angular diameter of the moon's disc, in degrees.", { .Min = 0.1, .Max = 10.0, .Unit = "deg" })
			.Field("Stars", &SkyComponent::Stars, "The brightness of the stars, faded by the sky's own brightness; 0 draws none.",
				{ .Min = 0.0, .Max = 100.0 })
			.Field("Latitude", &SkyComponent::Latitude,
				"The elevation of the celestial pole above the northern horizon, in degrees: the stars turn about it with the Sun.",
				{ .Min = -90.0, .Max = 90.0, .Unit = "deg" })
			.Field("NorthAngle", &SkyComponent::NorthAngle,
				"The direction of north, in degrees about +Y from -Z (counter-clockwise seen from above).", { .Min = -360.0, .Max = 360.0, .Unit = "deg" })
			.Field("Clouds", &SkyComponent::Clouds, "The cloud layer's coverage, from 0 (none) to 1 (all); the layer casts no shadows.",
				{ .Min = 0.0, .Max = 1.0 })
			.Field("CloudSpeed", &SkyComponent::CloudSpeed,
				"How fast the cloud layer drifts, in metres per second of simulation time along world X and Z.", { .Min = -100.0, .Max = 100.0, .Unit = "m/s" });

		RegisterComponent<PostProcessComponent>(registry, "PostProcess",
			"The scene's exposure (manual or automatic), tone mapping and grading, ambient occlusion, reflections, bloom and anti-aliasing "
			"(one per scene).")
			.Category("Rendering")
			.Version(2)
			.Migration(1, &Utils::MigratePostProcessV1)
			.Flags(ComponentFlags::UniquePerScene)
			.Field("ExposureEV", &PostProcessComponent::ExposureEV, "The exposure compensation in stops: the image is multiplied by 2^EV.",
				{ .Min = -Utils::MaxExposureEV, .Max = Utils::MaxExposureEV, .Unit = "EV" })
			.Field("ExposureMode", &PostProcessComponent::ExposureMode, "Manual exposure, or automatic exposure from the image's luminance histogram.")
			.Field("AutoExposureMinEV", &PostProcessComponent::AutoExposureMinEV,
				"The least exposure automatic exposure may adapt to, in stops: it lifts only a scene whose metered exposure is below it, so "
				"lowering it never darkens a night (AutoExposureMaxEV bounds a night's brightening).",
				{ .Min = -Utils::MaxExposureEV, .Max = Utils::MaxExposureEV, .Unit = "EV" })
			.Field("AutoExposureMaxEV", &PostProcessComponent::AutoExposureMaxEV,
				"The most exposure automatic exposure may adapt to, in stops: how far it may brighten a dark scene. Lower it to keep a night "
				"dark, since the metered exposure lifts any scene toward middle grey.",
				{ .Min = -Utils::MaxExposureEV, .Max = Utils::MaxExposureEV, .Unit = "EV" })
			.Field("AutoExposureSpeedUp", &PostProcessComponent::AutoExposureSpeedUp,
				"How many stops per second automatic exposure adapts towards a brighter or a darker exposure.",
				{ .Min = Utils::MinExposureSpeed, .Max = Utils::MaxExposureSpeed, .Unit = "EV/s" })
			.Field("AutoExposureSpeedDown", &PostProcessComponent::AutoExposureSpeedDown,
				"How many stops per second automatic exposure adapts towards a brighter or a darker exposure.",
				{ .Min = Utils::MinExposureSpeed, .Max = Utils::MaxExposureSpeed, .Unit = "EV/s" })
			.Field("Tonemap", &PostProcessComponent::Tonemap, "The tone mapping curve.")
			.Field("Lut", &PostProcessComponent::Lut, "The colour-grading LUT applied after the tone mapping curve; null grades nothing.")
			.Field("LutIntensity", &PostProcessComponent::LutIntensity, "How much of the graded colour replaces the ungraded one, from 0 to 1.",
				{ .Min = 0.0, .Max = 1.0 })
			.Field("SsaoEnabled", &PostProcessComponent::SsaoEnabled,
				"Whether screen-space ambient occlusion (GTAO) is applied. It darkens the environment's image-based light only (the "
				"Environment's FallbackColor ambient without a map), never direct lights.")
			.Field("SsaoRadius", &PostProcessComponent::SsaoRadius,
				"The world-space radius within which ambient occlusion is sampled, in metres. An occluder further than this in front of a "
				"surface casts little occlusion on it: set it above the depth gap between the pieces and the surface behind them.",
				{ .Min = Utils::MinSsaoRadius, .Unit = "m" })
			.Field("SsaoIntensity", &PostProcessComponent::SsaoIntensity,
				"The strength of the ambient occlusion, which darkens the environment's image-based light only, never direct lights.", { .Min = 0.0 })
			.Field("SsaoQuality", &PostProcessComponent::SsaoQuality, "The ambient occlusion sample count.")
			.Field("SsrEnabled", &PostProcessComponent::SsrEnabled,
				"Whether glossy surfaces reflect what is on screen (screen-space reflections), falling back to the probes where a ray misses.")
			.Field("SsrIntensity", &PostProcessComponent::SsrIntensity, "How strongly screen-space reflections replace the probes' reflection, from 0 to 1.",
				{ .Min = 0.0, .Max = 1.0 })
			.Field("SsrMaxDistance", &PostProcessComponent::SsrMaxDistance, "How far a reflected ray travels, in metres.",
				{ .Min = Utils::MinSsrMaxDistance, .Max = Utils::MaxSsrMaxDistance, .Unit = "m" })
			.Field("SsrThickness", &PostProcessComponent::SsrThickness, "How thick a surface is assumed behind its depth when a ray passes it, in metres.",
				{ .Min = Utils::MinSsrThickness, .Max = Utils::MaxSsrThickness, .Unit = "m" })
			.Field("SsrMaxRoughness", &PostProcessComponent::SsrMaxRoughness, "The perceptual roughness above which only the probes reflect.",
				{ .Min = 0.0, .Max = 1.0 })
			.Field("BloomEnabled", &PostProcessComponent::BloomEnabled, "Whether bright areas bloom.")
			.Field("BloomIntensity", &PostProcessComponent::BloomIntensity, "How much of the bloom is blended into the image.",
				{ .Min = 0.0, .Max = 1.0 })
			.Field("AntiAliasing", &PostProcessComponent::AntiAliasing, "How edges are anti-aliased: none, FXAA (the default) or TAA.")
			.Validate(&Utils::ValidatePostProcess)
			.Generate(&Utils::MakePostProcessValid);

		RegisterComponent<TextComponent>(registry, "Text", "Draws a text string on the screen or in the world.")
			.Category("Rendering")
			.Version(1)
			.Field("Text", &TextComponent::Text, "The UTF-8 text; a line feed starts a new line.")
			.Field("Font", &TextComponent::Font, "The font; null uses the default font.")
			.Field("Size", &TextComponent::Size,
				"The em size. Screen space: pixels at the 1080p reference resolution, scaled by the viewport's height / 1080. World space: "
				"an em of Size / 100 metres (100 world-text pixels per metre) before the entity's scale, in the entity's local XY plane or "
				"facing the camera with Billboard, so the default 32 is 0.32 m.",
				{ .Min = Utils::MinTextSize, .Max = Utils::MaxTextSize, .Unit = "px" })
			.ColorField("Color", &TextComponent::Color, "The linear text colour with opacity in the fourth component.", Utils::ColorRange())
			.Field("Space", &TextComponent::Space, "Whether the text is placed on the screen or in the world.")
			.Field("Anchor", &TextComponent::Anchor,
				"Screen space: the point of the viewport the text is placed at, normalized: (0, 0) is the top-left corner and (1, 1) the "
				"bottom-right, X to the right and Y down; (0.5, 0.5) is the centre.",
				{ .Min = 0.0, .Max = 1.0 })
			.Field("Pivot", &TextComponent::Pivot,
				"The point of the text block that sits on the anchor (Screen space) or at the entity's origin (World space), normalized to "
				"the block: (0, 0) is its top-left corner and (1, 1) its bottom-right.",
				{ .Min = 0.0, .Max = 1.0 })
			.Field("Offset", &TextComponent::Offset,
				"Screen space: a further offset from the anchor in pixels at the 1080p reference resolution (scaled with the viewport's height), "
				"X to the right and Y down.",
				{ .Unit = "px" })
			.Field("Alignment", &TextComponent::Alignment, "How the lines are aligned to each other.")
			.Field("Billboard", &TextComponent::Billboard, "Whether world-space text always faces the camera.");
	}

}
