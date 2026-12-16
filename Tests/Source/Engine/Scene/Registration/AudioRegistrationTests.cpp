#include "TestsPCH.h"

#include "Engine/Audio/AudioTypes.h"
#include "Engine/Core/Random.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/AudioSystem.h"
#include "Engine/Scene/Components/BuiltinComponents.h"
#include "Support/SceneTestFixture.h"

#include <array>
#include <string_view>
#include <vector>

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

		// M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3E).
		TEST_CASE("AudioRegistration: the occluder, room, portal and occlusion components register in Audio with their ranges, requirements and descriptions")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const std::array<std::string_view, 4> names = { "AudioOccluder", "AudioRoom", "AudioPortal", "AudioOcclusion" };
			for (const std::string_view name : names)
			{
				INFO(std::string(name));
				const ComponentInfo* component = registry->FindComponent(name);
				REQUIRE(component != nullptr);
				CHECK(component->GetCategory() == "Audio");
				CHECK(component->GetVersion() == 1);
				CHECK_FALSE(component->GetDescription().empty());
				REQUIRE(component->GetRequires().size() == 1);
				CHECK(component->GetRequires()[0] == registry->FindComponent(name == "AudioOcclusion" ? "AudioSource" : "Transform"));
				for (const Scope<FieldInfo>& field : component->GetFields())
				{
					INFO(field->GetName());
					CHECK_FALSE(field->GetDescription().empty());
				}
			}

			// The Audio category's order: M56's components, then M72's four after AudioReverbZone.
			std::vector<std::string_view> audio;
			for (const ComponentInfo* component : registry->GetComponents())
			{
				if (component->GetCategory() == "Audio")
					audio.push_back(component->GetName());
			}
			const std::vector<std::string_view> expected = { "AudioSource", "AudioListener", "AudioSourceEffects", "AudioReverbZone", "AudioOccluder",
				"AudioRoom", "AudioPortal", "AudioOcclusion" };
			CHECK(audio == expected);

			const EnumInfo* material = registry->FindEnum("AudioOccluderMaterial");
			REQUIRE(material != nullptr);
			REQUIRE(material->GetEntries().size() == 6);
			for (const std::string_view value : { "Custom", "Stone", "Wood", "Glass", "Cloth", "Metal" })
			{
				INFO(std::string(value));
				const EnumEntry* entry = material->FindByName(value);
				REQUIRE(entry != nullptr);
				CHECK_FALSE(entry->Description.empty());
			}

			const ComponentInfo* occluder = registry->FindComponent("AudioOccluder");
			CHECK(occluder->FindField("Material")->GetType().GetEnum() == material);
			CHECK(occluder->FindField("Transmission")->GetMeta().Min == 0.0);
			CHECK(occluder->FindField("Transmission")->GetMeta().Max == 1.0);
			CHECK(occluder->FindField("LowPass")->GetMeta().Min == 0.0);
			CHECK(occluder->FindField("LowPass")->GetMeta().Max == static_cast<double>(MaxAudioFilterHz));
			CHECK(occluder->FindField("LowPass")->GetMeta().Unit == "Hz");

			const ComponentInfo* room = registry->FindComponent("AudioRoom");
			CHECK(room->FindField("HalfExtents")->GetMeta().Min == 0.01);
			CHECK(room->FindField("HalfExtents")->GetMeta().Unit == "m");
			CHECK(room->FindField("Priority")->GetMeta().Min == -1000.0);
			CHECK(room->FindField("Priority")->GetMeta().Max == 1000.0);
			CHECK(room->FindField("Outdoor")->GetKind() == FieldType::Bool);

			const ComponentInfo* portal = registry->FindComponent("AudioPortal");
			CHECK(portal->FindField("HalfExtents")->GetMeta().Min == 0.01);
			CHECK(portal->FindField("Openness")->GetMeta().Min == 0.0);
			CHECK(portal->FindField("Openness")->GetMeta().Max == 1.0);

			CHECK(registry->FindComponent("AudioOcclusion")->FindField("Occluded")->GetKind() == FieldType::Bool);

			// The defaults of decision 3E.
			const AudioOccluderComponent occluderDefaults;
			CHECK(occluderDefaults.Material == AudioOccluderMaterial::Stone);
			CHECK(occluderDefaults.Transmission == 0.25f);
			CHECK(occluderDefaults.LowPass == 1200.0f);
			const AudioRoomComponent roomDefaults;
			CHECK(roomDefaults.HalfExtents == glm::vec3(5.0f, 3.0f, 5.0f));
			CHECK(roomDefaults.Priority == 0);
			CHECK_FALSE(roomDefaults.Outdoor);
			const AudioPortalComponent portalDefaults;
			CHECK(portalDefaults.HalfExtents == glm::vec3(0.5f, 1.0f, 0.1f));
			CHECK(portalDefaults.Openness == 1.0f);
			CHECK_FALSE(AudioOcclusionComponent{}.Occluded);

			// A Custom occluder's cutoff is 0 or at least 10 Hz; generation turns a lower one off.
			ResolveContext resolve;
			resolve.Registry = registry.get();
			AudioOccluderComponent custom{ .Material = AudioOccluderMaterial::Custom, .Transmission = 0.5f, .LowPass = 5.0f };
			ValidationContext below;
			occluder->Validate(&custom, resolve, below);
			REQUIRE(below.GetErrorCount() == 1);
			CHECK(below.GetIssues()[0].JsonPointer == "/LowPass");
			Random random(9);
			occluder->Generate(&custom, random);
			CHECK(custom.LowPass == 0.0f);
			ValidationContext repaired;
			occluder->Validate(&custom, resolve, repaired);
			CHECK_FALSE(repaired.HasErrors());
		}
	}

}
