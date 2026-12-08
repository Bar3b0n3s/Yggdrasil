#include "TestsPCH.h"

#include "Engine/Core/Random.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Scene/Components/BuiltinComponents.h"
#include "Support/SceneTestFixture.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cstdint>
#include <format>
#include <limits>
#include <string>
#include <tuple>
#include <vector>

namespace Engine {

	static const ComponentInfo& FindRenderingComponent(const TypeRegistry& registry, std::string_view name)
	{
		const ComponentInfo* info = registry.FindComponent(name);
		REQUIRE(info != nullptr);
		return *info;
	}

	// The JSON pointers of the errors a validation of `object` (of `type`) reports.
	static std::vector<std::string> ValidateRendering(const TypeRegistry& registry, const StructInfo& type, const void* object)
	{
		ResolveContext resolve;
		resolve.Registry = &registry;
		ValidationContext context;
		type.Validate(object, resolve, context);
		std::vector<std::string> pointers;
		for (const ValidationIssue& issue : context.GetIssues())
		{
			if (issue.Severity == DiagnosticSeverity::Error)
				pointers.push_back(issue.JsonPointer);
		}
		return pointers;
	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("RenderingRegistration: Environment and PostProcess are unique per scene")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			CHECK(registry->FindComponent("Environment")->HasFlag(ComponentFlags::UniquePerScene));
			CHECK(registry->FindComponent("PostProcess")->HasFlag(ComponentFlags::UniquePerScene));
			CHECK_FALSE(registry->FindComponent("Camera")->HasFlag(ComponentFlags::UniquePerScene));
			for (const std::string_view name : { "MeshRenderer", "Camera", "DirectionalLight", "PointLight", "SpotLight", "Text" })
			{
				INFO(std::string(name));
				const ComponentInfo& component = FindRenderingComponent(*registry, name);
				CHECK(component.GetCategory() == "Rendering");
				CHECK(component.GetFlags() == ComponentFlags::Default);
			}
		}

		TEST_CASE("RenderingRegistration: the Sky follows the Environment, unique per scene, with its fields' kinds and ranges")
		{
			// M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3; ADR 0060's phase-8 ledger).
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const ComponentInfo& sky = FindRenderingComponent(*registry, "Sky");
			CHECK(sky.GetCategory() == "Rendering");
			CHECK(sky.GetVersion() == 1);
			CHECK(sky.HasFlag(ComponentFlags::UniquePerScene));
			CHECK(sky.HasFlag(ComponentFlags::ScriptVisible));
			// Registered right after the Environment (the ledger's position in Rendering).
			CHECK(sky.GetIndex() == FindRenderingComponent(*registry, "Environment").GetIndex() + 1);
			const auto kind = [&sky](std::string_view field, FieldType expected)
			{
				INFO(std::string(field));
				const FieldInfo* info = sky.FindField(field);
				REQUIRE(info != nullptr);
				CHECK(info->GetKind() == expected);
			};
			kind("Sun", FieldType::EntityRef);
			kind("Moon", FieldType::EntityRef);
			kind("GroundAlbedo", FieldType::Color3);
			kind("CloudSpeed", FieldType::Vec2);
			const auto range = [&sky](std::string_view field, double min, double max)
			{
				INFO(std::string(field));
				const FieldInfo* info = sky.FindField(field);
				REQUIRE(info != nullptr);
				CHECK(info->GetMeta().Min == min);
				CHECK(info->GetMeta().Max == max);
			};
			range("Intensity", 0.0, 65504.0);
			range("Haze", 0.0, 10.0);
			range("Overcast", 0.0, 1.0);
			range("GroundAlbedo", 0.0, 1.0);
			range("SunDisc", 0.0, 1000.0);
			range("MoonSize", 0.1, 10.0);
			range("Stars", 0.0, 100.0);
			range("Latitude", -90.0, 90.0);
			range("NorthAngle", -360.0, 360.0);
			range("Clouds", 0.0, 1.0);
			range("CloudSpeed", -100.0, 100.0);
			// Out-of-range writes are refused.
			SkyComponent component;
			component.Latitude = 91.0f;
			component.CloudSpeed = glm::vec2(0.0f, -101.0f);
			const std::vector<std::string> errors = ValidateRendering(*registry, sky, &component);
			REQUIRE(errors.size() == 2);
			CHECK(errors[0] == "/Latitude");
			CHECK(errors[1].starts_with("/CloudSpeed"));
		}

		TEST_CASE("RenderingRegistration: colours are Color fields and ranges follow the table")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			CHECK(registry->FindComponent("Camera")->FindField("ClearColor")->GetKind() == FieldType::Color3);
			CHECK(registry->FindComponent("Text")->FindField("Color")->GetKind() == FieldType::Color4);
			CHECK(registry->FindComponent("Environment")->FindField("FallbackColor")->GetKind() == FieldType::Color3);
			for (const std::string_view light : { "DirectionalLight", "PointLight", "SpotLight" })
			{
				INFO(std::string(light));
				const FieldInfo* color = FindRenderingComponent(*registry, light).FindField("Color");
				REQUIRE(color != nullptr);
				CHECK(color->GetKind() == FieldType::Color3);
				CHECK(color->GetMeta().Min == 0.0);
				CHECK(color->GetMeta().Max == 1.0);
			}

			const FieldInfo* cascades = registry->FindComponent("DirectionalLight")->FindField("CascadeCount");
			REQUIRE(cascades != nullptr);
			CHECK(cascades->GetMeta().Min == 1.0);
			CHECK(cascades->GetMeta().Max == 4.0);

			const FieldInfo* blur = registry->FindComponent("Environment")->FindField("SkyboxBlur");
			REQUIRE(blur != nullptr);
			CHECK(blur->GetMeta().Min == 0.0);
			CHECK(blur->GetMeta().Max == 1.0);
			// The environment's intensity is bounded by the largest finite binary16 value, as the renderer clamps it
			// (Docs/Decisions/0013-m8-decisions.md decision 27).
			const FieldInfo* intensity = registry->FindComponent("Environment")->FindField("Intensity");
			REQUIRE(intensity != nullptr);
			CHECK(intensity->GetMeta().Min == 0.0);
			CHECK(intensity->GetMeta().Max == 65504.0);

			CHECK(registry->FindComponent("MeshRenderer")->FindField("Mesh")->GetMeta().AssetFilter == "Mesh");
			CHECK(registry->FindComponent("MeshRenderer")->FindField("Materials")->GetType().GetElement()->GetAssetTypeName() == "Material");
			CHECK(registry->FindComponent("Environment")->FindField("Environment")->GetMeta().AssetFilter == "Environment");
			CHECK(registry->FindComponent("Text")->FindField("Font")->GetMeta().AssetFilter == "Font");
		}

		TEST_CASE("RenderingRegistration: angles, distances and sizes carry units and bounds")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const ComponentInfo& camera = FindRenderingComponent(*registry, "Camera");
			const FieldMeta& fov = camera.FindField("VerticalFov")->GetMeta();
			CHECK(fov.Unit == "deg");
			CHECK(fov.Min == 1.0);
			CHECK(fov.Max == 179.0);
			for (const std::string_view length : { "OrthographicSize", "NearClip", "FarClip" })
			{
				INFO(std::string(length));
				const FieldMeta& meta = camera.FindField(length)->GetMeta();
				CHECK(meta.Unit == "m");
				REQUIRE(meta.Min.has_value());
				CHECK(*meta.Min > 0.0);
			}

			const ComponentInfo& spot = FindRenderingComponent(*registry, "SpotLight");
			for (const std::string_view cone : { "InnerConeAngle", "OuterConeAngle" })
			{
				INFO(std::string(cone));
				const FieldMeta& meta = spot.FindField(cone)->GetMeta();
				CHECK(meta.Unit == "deg");
				CHECK(meta.Min == 0.0);
				CHECK(meta.Max == 89.0);
			}
			CHECK(FindRenderingComponent(*registry, "DirectionalLight").FindField("LightAngle")->GetMeta().Unit == "deg");
			CHECK(FindRenderingComponent(*registry, "Environment").FindField("Rotation")->GetMeta().Unit == "deg");

			const ComponentInfo& post = FindRenderingComponent(*registry, "PostProcess");
			CHECK(post.FindField("ExposureEV")->GetMeta().Min == -16.0);
			CHECK(post.FindField("ExposureEV")->GetMeta().Max == 16.0);
			CHECK(post.FindField("BloomIntensity")->GetMeta().Max == 1.0);

			const ComponentInfo& text = FindRenderingComponent(*registry, "Text");
			CHECK(text.FindField("Size")->GetMeta().Unit == "px");
			CHECK(text.FindField("Size")->GetMeta().Min == 1.0);
			CHECK(text.FindField("Size")->GetMeta().Max == 100000.0);
			CHECK(text.FindField("Anchor")->GetMeta().Max == 1.0);
			CHECK(text.FindField("Offset")->GetMeta().Unit == "px");
			CHECK_FALSE(text.FindField("Offset")->GetMeta().Min.has_value());
		}

		TEST_CASE("RenderingRegistration: a spot light's inner cone is narrower than its outer cone")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const ComponentInfo& spotType = FindRenderingComponent(*registry, "SpotLight");

			SpotLightComponent light;
			CHECK(ValidateRendering(*registry, spotType, &light).empty());
			light.InnerConeAngle = 30.0f;
			CHECK(ValidateRendering(*registry, spotType, &light) == std::vector<std::string>{ "/InnerConeAngle" });
			light.InnerConeAngle = 45.0f;
			CHECK(ValidateRendering(*registry, spotType, &light) == std::vector<std::string>{ "/InnerConeAngle" });

			Random random(3);
			spotType.Generate(&light, random);
			CHECK(light.InnerConeAngle == 30.0f);
			CHECK(light.OuterConeAngle == 45.0f);

			light.InnerConeAngle = 40.0f;
			light.OuterConeAngle = 40.0f;
			spotType.Generate(&light, random);
			CHECK(light.InnerConeAngle == 20.0f);
			CHECK(light.OuterConeAngle == 40.0f);

			light.InnerConeAngle = 0.0f;
			light.OuterConeAngle = 0.0f;
			spotType.Generate(&light, random);
			CHECK(light.InnerConeAngle == 0.0f);
			CHECK(light.OuterConeAngle == 89.0f);
			CHECK(ValidateRendering(*registry, spotType, &light).empty());
		}

		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3A; the W52.1 review's finding 5): a camera
		// draws at most MaxRenderLayers names, refused past it and cut to it by Generate.
		TEST_CASE("RenderingRegistration: a camera's layers hold at most 32 names")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const ComponentInfo& layersType = FindRenderingComponent(*registry, "CameraLayers");
			CameraLayersComponent layers;
			CHECK(ValidateRendering(*registry, layersType, &layers).empty());
			layers.Layers.clear();
			CHECK(ValidateRendering(*registry, layersType, &layers).empty()); // an empty list draws nothing, and is valid
			for (uint32_t index = 0; index < MaxRenderLayers; ++index)
				layers.Layers.push_back(std::format("Layer{}", index));
			CHECK(ValidateRendering(*registry, layersType, &layers).empty());
			layers.Layers.push_back("OneTooMany");
			CHECK(ValidateRendering(*registry, layersType, &layers) == std::vector<std::string>{ "/Layers" });
			Random random(3);
			layersType.Generate(&layers, random);
			CHECK(layers.Layers.size() == MaxRenderLayers);
			CHECK(ValidateRendering(*registry, layersType, &layers).empty());
		}

		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3E): CameraLens follows CameraLayers, requires a Camera, and bounds
		// every number: the focus distance and the blur carry units, the f-number and the vignette none.
		TEST_CASE("RenderingRegistration: a camera lens requires a Camera and bounds its focus, aperture, blur and vignette")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const ComponentInfo& lens = FindRenderingComponent(*registry, "CameraLens");
			CHECK(lens.GetVersion() == 1);
			REQUIRE(lens.GetRequires().size() == 1);
			CHECK(lens.GetRequires()[0] == registry->FindComponent("Camera"));
			const auto bounds = [&lens](std::string_view field)
			{
				const FieldMeta& meta = lens.FindField(field)->GetMeta();
				REQUIRE(meta.Min.has_value());
				REQUIRE(meta.Max.has_value());
				return std::tuple{ static_cast<float>(*meta.Min), static_cast<float>(*meta.Max), meta.Unit };
			};
			CHECK(bounds("FocusDistance") == std::tuple{ 0.1f, 10000.0f, std::string("m") });
			CHECK(bounds("FStop") == std::tuple{ 0.7f, 32.0f, std::string() });
			CHECK(bounds("MaxBlur") == std::tuple{ 1.0f, 64.0f, std::string("px") });
			CHECK(bounds("VignetteIntensity") == std::tuple{ 0.0f, 1.0f, std::string() });
			CHECK(bounds("VignetteSmoothness") == std::tuple{ 0.01f, 1.0f, std::string() });
			CHECK(lens.FindField("Quality")->GetType().GetEnum() == registry->FindEnum("DepthOfFieldQuality"));

			CameraLensComponent value;
			CHECK(ValidateRendering(*registry, lens, &value).empty());
			value.FStop = 0.5f;
			value.MaxBlur = 65.0f;
			CHECK(ValidateRendering(*registry, lens, &value) == std::vector<std::string>{ "/FStop", "/MaxBlur" });
		}

		// M52 (decision 3A; the W52.1 review's finding 5): a raw image's UV rectangle is at least 1/4096 wide and high; a NaN
		// size is refused, and Generate raises a size to the minimum.
		TEST_CASE("UiRegistration: a raw image's UV rectangle is at least 1/4096 wide and high")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const ComponentInfo& imageType = FindRenderingComponent(*registry, "UiRawImage");
			UiRawImageComponent image;
			CHECK(ValidateRendering(*registry, imageType, &image).empty());
			image.UvRect = glm::vec4(0.5f, 0.5f, 1.0f / 4096.0f, 1.0f / 4096.0f);
			CHECK(ValidateRendering(*registry, imageType, &image).empty());
			for (const glm::vec2 size : { glm::vec2(1.0f / 8192.0f, 1.0f), glm::vec2(1.0f, 0.0f), glm::vec2(-0.5f, 1.0f), glm::vec2(1.0f, std::numeric_limits<float>::quiet_NaN()) })
			{
				CAPTURE(size.x);
				CAPTURE(size.y);
				image.UvRect = glm::vec4(0.0f, 0.0f, size.x, size.y);
				const std::vector<std::string> pointers = ValidateRendering(*registry, imageType, &image);
				CHECK_FALSE(pointers.empty());
				CHECK(std::ranges::all_of(pointers, [](const std::string& pointer)
				{
					return pointer.starts_with("/UvRect");
				}));
			}
			image.UvRect = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f / 8192.0f);
			Random random(5);
			imageType.Generate(&image, random);
			CHECK(image.UvRect.z == 1.0f / 4096.0f);
			CHECK(image.UvRect.w == 1.0f / 4096.0f);
		}

		TEST_CASE("RenderingRegistration: a camera's near clip is closer than its far clip")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const ComponentInfo& cameraType = FindRenderingComponent(*registry, "Camera");

			CameraComponent camera;
			CHECK(ValidateRendering(*registry, cameraType, &camera).empty());
			camera.NearClip = 2000.0f;
			CHECK(ValidateRendering(*registry, cameraType, &camera) == std::vector<std::string>{ "/FarClip" });

			Random random(5);
			cameraType.Generate(&camera, random);
			CHECK(camera.NearClip == 1000.0f);
			CHECK(camera.FarClip == 2000.0f);

			camera.FarClip = camera.NearClip;
			CHECK(ValidateRendering(*registry, cameraType, &camera) == std::vector<std::string>{ "/FarClip" });
			cameraType.Generate(&camera, random);
			CHECK(camera.FarClip == 1001.0f);
			CHECK(ValidateRendering(*registry, cameraType, &camera).empty());
		}

		TEST_CASE("RenderingRegistration: every rendering enum value is registered by name")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const std::vector<std::pair<std::string_view, std::vector<std::string>>> enums = {
				{ "ProjectionType", { "Perspective", "Orthographic" } },
				{ "ClearMode", { "Skybox", "Color" } },
				{ "Tonemapper", { "AgX", "ACES", "PbrNeutral", "Linear" } },
				{ "SsaoQuality", { "Low", "Medium", "High" } },
				{ "ExposureMode", { "Manual", "Auto" } },
				{ "AntiAliasing", { "None", "Fxaa", "Taa" } },
				{ "TextSpace", { "Screen", "World" } },
				{ "TextAlignment", { "Left", "Center", "Right", "Start", "End" } }, // M38 appends Start and End (ADR 0055 decision 11)
				{ "DepthOfFieldQuality", { "Low", "Medium", "High" } },             // M60 (ADR 0081 decision 3E)
			};
			for (const auto& [name, values] : enums)
			{
				INFO(std::string(name));
				const EnumInfo* info = registry->FindEnum(name);
				REQUIRE(info != nullptr);
				std::vector<std::string> registered;
				for (const EnumEntry& entry : info->GetEntries())
					registered.push_back(entry.Name);
				CHECK(registered == values);
			}
			CHECK(registry->FindComponent("PostProcess")->FindField("SsaoQuality")->GetType().GetEnum() == registry->FindEnum("SsaoQuality"));
			CHECK(registry->FindComponent("PostProcess")->FindField("ExposureMode")->GetType().GetEnum() == registry->FindEnum("ExposureMode"));
			CHECK(registry->FindComponent("PostProcess")->FindField("AntiAliasing")->GetType().GetEnum() == registry->FindEnum("AntiAliasing"));
		}

		// M26 (C26.1, R-AEX, R-LUT, R-TAA, R-SSR; Docs/Decisions/0037-m26-contract.md decisions 12 and 27, stream X-A):
		// PostProcess version 2 lists its fields in the format's order with their ranges and units, AntiAliasing in version
		// 1's FxaaEnabled's place, and its validator refuses an inverted automatic exposure range, which Generate swaps.
		TEST_CASE("RenderingRegistration: PostProcess version 2 lists the format's fields and refuses an inverted exposure range")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const ComponentInfo& post = FindRenderingComponent(*registry, "PostProcess");
			CHECK(post.GetVersion() == 2);
			std::vector<std::string> fields;
			for (const Scope<FieldInfo>& field : post.GetFields())
				fields.push_back(field->GetName());
			const std::vector<std::string> expected = { "ExposureEV", "ExposureMode", "AutoExposureMinEV", "AutoExposureMaxEV",
				"AutoExposureSpeedUp", "AutoExposureSpeedDown", "Tonemap", "Lut", "LutIntensity", "SsaoEnabled", "SsaoRadius",
				"SsaoIntensity", "SsaoQuality", "SsrEnabled", "SsrIntensity", "SsrMaxDistance", "SsrThickness", "SsrMaxRoughness",
				"BloomEnabled", "BloomIntensity", "AntiAliasing" };
			CHECK(fields == expected);
			for (const std::string_view name : { "AutoExposureMinEV", "AutoExposureMaxEV" })
			{
				INFO(std::string(name));
				CHECK(post.FindField(name)->GetMeta().Min == -16.0);
				CHECK(post.FindField(name)->GetMeta().Max == 16.0);
				CHECK(post.FindField(name)->GetMeta().Unit == "EV");
			}
			for (const std::string_view name : { "AutoExposureSpeedUp", "AutoExposureSpeedDown" })
			{
				INFO(std::string(name));
				CHECK(post.FindField(name)->GetMeta().Min == doctest::Approx(0.01));
				CHECK(post.FindField(name)->GetMeta().Max == 100.0);
				CHECK(post.FindField(name)->GetMeta().Unit == "EV/s");
			}
			CHECK(post.FindField("SsrMaxDistance")->GetMeta().Min == doctest::Approx(0.1));
			CHECK(post.FindField("SsrMaxDistance")->GetMeta().Max == 1000.0);
			CHECK(post.FindField("SsrMaxDistance")->GetMeta().Unit == "m");
			CHECK(post.FindField("SsrThickness")->GetMeta().Min == doctest::Approx(0.001));
			CHECK(post.FindField("SsrThickness")->GetMeta().Max == 10.0);
			for (const std::string_view name : { "LutIntensity", "SsrIntensity", "SsrMaxRoughness" })
			{
				INFO(std::string(name));
				CHECK(post.FindField(name)->GetMeta().Min == 0.0);
				CHECK(post.FindField(name)->GetMeta().Max == 1.0);
			}

			PostProcessComponent component;
			CHECK(ValidateRendering(*registry, post, &component).empty());
			component.AutoExposureMinEV = 4.0f;
			component.AutoExposureMaxEV = 4.0f;
			CHECK(ValidateRendering(*registry, post, &component).empty());
			component.AutoExposureMaxEV = 2.0f;
			CHECK(ValidateRendering(*registry, post, &component) == std::vector<std::string>{ "/AutoExposureMaxEV" });
			Random random(7);
			post.Generate(&component, random);
			CHECK(component.AutoExposureMinEV == 2.0f);
			CHECK(component.AutoExposureMaxEV == 4.0f);
			CHECK(ValidateRendering(*registry, post, &component).empty());
		}
	}

}
