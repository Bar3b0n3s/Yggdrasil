#include "TestsPCH.h"

#include "Engine/Audio/AudioTypes.h"
#include "Engine/Core/Random.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/AudioSystem.h"
#include "Engine/Scene/Components/BuiltinComponents.h"
#include "Support/SceneTestFixture.h"

namespace Engine {

	TEST_SUITE("Scene")
	{
		TEST_CASE("AudioRegistration: AudioSource and AudioListener are registered with their enums")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const ComponentInfo* source = registry->FindComponent("AudioSource");
			REQUIRE(source != nullptr);
			CHECK(source->GetCategory() == "Audio");
			CHECK(source->FindField("Clip")->GetMeta().AssetFilter == "AudioClip");
			CHECK(source->FindField("Attenuation")->GetType().GetEnum() == registry->FindEnum("Attenuation"));
			CHECK(source->FindField("Group")->GetType().GetEnum() == registry->FindEnum("AudioGroup"));
			CHECK(registry->FindEnum("Attenuation")->GetEntries().size() == 4);
			CHECK(registry->FindEnum("AudioGroup")->FindByName("Ui") != nullptr);

			const ComponentInfo* listener = registry->FindComponent("AudioListener");
			REQUIRE(listener != nullptr);
			CHECK(listener->GetCategory() == "Audio");
			CHECK(listener->FindField("Primary")->GetKind() == FieldType::Bool);
		}

		TEST_CASE("AudioRegistration: attenuation distances and pitch are strictly positive")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const ComponentInfo* source = registry->FindComponent("AudioSource");
			REQUIRE(source != nullptr);
			for (const std::string_view field : { "MinDistance", "MaxDistance", "Pitch" })
			{
				INFO(std::string(field));
				const FieldMeta& meta = source->FindField(field)->GetMeta();
				REQUIRE(meta.Min.has_value());
				CHECK(*meta.Min > 0.0);
			}
			CHECK(source->FindField("MinDistance")->GetMeta().Unit == "m");
			for (const std::string_view field : { "Volume", "Rolloff", "DopplerFactor" })
			{
				INFO(std::string(field));
				CHECK(source->FindField(field)->GetMeta().Min == 0.0);
			}
		}

		TEST_CASE("AudioRegistration: MinDistance does not exceed MaxDistance")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const ComponentInfo* sourceType = registry->FindComponent("AudioSource");
			REQUIRE(sourceType != nullptr);
			ResolveContext resolve;
			resolve.Registry = registry.get();

			AudioSourceComponent source;
			source.MinDistance = 50.0f; // equal to MaxDistance: no attenuation, but valid
			ValidationContext equal;
			sourceType->Validate(&source, resolve, equal);
			CHECK_FALSE(equal.HasErrors());

			source.MinDistance = 60.0f;
			ValidationContext inverted;
			sourceType->Validate(&source, resolve, inverted);
			REQUIRE(inverted.GetErrorCount() == 1);
			CHECK(inverted.GetIssues()[0].JsonPointer == "/MinDistance");

			Random random(9);
			sourceType->Generate(&source, random);
			CHECK(source.MinDistance == 50.0f);
			CHECK(source.MaxDistance == 60.0f);
			ValidationContext repaired;
			sourceType->Validate(&source, resolve, repaired);
			CHECK_FALSE(repaired.HasErrors());
		}

		TEST_CASE("AudioRegistration: AudioSourceEffects and AudioReverbZone are registered with their enums, requirements and ranges")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const ComponentInfo* effects = registry->FindComponent("AudioSourceEffects");
			REQUIRE(effects != nullptr);
			CHECK(effects->GetCategory() == "Audio");
			CHECK(effects->GetVersion() == 1);
			REQUIRE(effects->GetRequires().size() == 1);
			CHECK(effects->GetRequires()[0] == registry->FindComponent("AudioSource"));
			for (const std::string_view field : { "LowPass", "HighPass" })
			{
				INFO(std::string(field));
				const FieldMeta& meta = effects->FindField(field)->GetMeta();
				CHECK(meta.Min == 0.0);
				CHECK(meta.Max == static_cast<double>(MaxAudioFilterHz));
				CHECK(meta.Unit == "Hz");
			}
			CHECK(effects->FindField("ReverbSend")->GetMeta().Max == static_cast<double>(MaxAudioReverbSend));
			CHECK(effects->FindField("StartOffset")->GetMeta().Max == static_cast<double>(MaxAudioStartOffsetSeconds));
			CHECK(effects->FindField("RandomStartOffset")->GetKind() == FieldType::Bool);

			const ComponentInfo* zone = registry->FindComponent("AudioReverbZone");
			REQUIRE(zone != nullptr);
			CHECK(zone->GetCategory() == "Audio");
			REQUIRE(zone->GetRequires().size() == 1);
			CHECK(zone->GetRequires()[0] == registry->FindComponent("Transform"));
			CHECK(zone->FindField("Shape")->GetType().GetEnum() == registry->FindEnum("AudioZoneShape"));
			CHECK(zone->FindField("Preset")->GetType().GetEnum() == registry->FindEnum("AudioReverbPreset"));
			CHECK(registry->FindEnum("AudioZoneShape")->GetEntries().size() == 2);
			CHECK(registry->FindEnum("AudioReverbPreset")->GetEntries().size() == 6);
			for (const std::string_view field : { "HalfExtents", "Radius" })
			{
				INFO(std::string(field));
				CHECK(zone->FindField(field)->GetMeta().Min == 0.01);
			}
			for (const std::string_view field : { "RoomSize", "Damping", "Width", "Wet" })
			{
				INFO(std::string(field));
				CHECK(zone->FindField(field)->GetMeta().Min == 0.0);
				CHECK(zone->FindField(field)->GetMeta().Max == 1.0);
			}
			CHECK(zone->FindField("Priority")->GetMeta().Min == -1000.0);
			CHECK(zone->FindField("Priority")->GetMeta().Max == 1000.0);
		}

		TEST_CASE("AudioRegistration: an AudioSourceEffects cutoff is 0 or at least 10 Hz, and generation turns a lower one off")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const ComponentInfo* effectsType = registry->FindComponent("AudioSourceEffects");
			REQUIRE(effectsType != nullptr);
			ResolveContext resolve;
			resolve.Registry = registry.get();

			AudioSourceEffectsComponent effects;
			effects.LowPass = MinAudioFilterHz;
			effects.HighPass = 0.0f;
			ValidationContext atFloor;
			effectsType->Validate(&effects, resolve, atFloor);
			CHECK_FALSE(atFloor.HasErrors());

			effects.LowPass = 5.0f;
			effects.HighPass = 0.5f;
			ValidationContext below;
			effectsType->Validate(&effects, resolve, below);
			REQUIRE(below.GetErrorCount() == 2);
			CHECK(below.GetIssues()[0].JsonPointer == "/LowPass");
			CHECK(below.GetIssues()[1].JsonPointer == "/HighPass");

			Random random(9);
			effectsType->Generate(&effects, random);
			CHECK(effects.LowPass == 0.0f);
			CHECK(effects.HighPass == 0.0f);
			ValidationContext repaired;
			effectsType->Validate(&effects, resolve, repaired);
			CHECK_FALSE(repaired.HasErrors());
		}
	}

}
