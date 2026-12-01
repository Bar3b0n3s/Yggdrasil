#include "TestsPCH.h"

#include "Engine/Scene/AudioReverbZones.h"

#include <glm/gtc/matrix_transform.hpp>

#include <limits>
#include <vector>

// The listener's reverb zones (Architecture §10.2; Roadmap M56; Docs/Decisions/0076-m56-audio-effects-and-ambience.md
// decision 3G): pure functions, no scene.

namespace Engine {

	namespace {

		AudioReverbZoneComponent MakeBox(const glm::vec3& halfExtents, float blend)
		{
			return AudioReverbZoneComponent{ .Shape = AudioZoneShape::Box, .HalfExtents = halfExtents, .BlendDistance = blend };
		}

		AudioReverbZoneComponent MakeSphere(float radius, float blend)
		{
			return AudioReverbZoneComponent{ .Shape = AudioZoneShape::Sphere, .Radius = radius, .BlendDistance = blend };
		}

		AudioReverbZoneSample MakeSample(uint64_t id, int32_t priority, float weight, const AudioReverbSettings& settings)
		{
			return AudioReverbZoneSample{ .Entity = UUID(id), .Priority = priority, .Weight = weight, .Settings = settings };
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("AudioReverbZones: a zone's weight is 1 inside, falls to 0 across BlendDistance and is 0 outside, for a box and a sphere")
		{
			// A 10 x 6 x 10 m box at (100, 0, 0) with a 2 m fade: full from 2 m inside the nearest face.
			const glm::mat4 at = glm::translate(glm::mat4(1.0f), glm::vec3(100.0f, 0.0f, 0.0f));
			const AudioReverbZoneComponent box = MakeBox({ 5.0f, 3.0f, 5.0f }, 2.0f);
			CHECK(ComputeAudioReverbZoneWeight(box, at, { 100.0f, 0.0f, 0.0f }) == 1.0f);
			CHECK(ComputeAudioReverbZoneWeight(box, at, { 103.0f, 0.0f, 0.0f }) == 1.0f);
			CHECK(ComputeAudioReverbZoneWeight(box, at, { 104.0f, 0.0f, 0.0f }) == doctest::Approx(0.5f));
			CHECK(ComputeAudioReverbZoneWeight(box, at, { 100.0f, 2.5f, 0.0f }) == doctest::Approx(0.25f));
			CHECK(ComputeAudioReverbZoneWeight(box, at, { 105.0f, 0.0f, 0.0f }) == 0.0f);
			CHECK(ComputeAudioReverbZoneWeight(box, at, { 105.5f, 0.0f, 0.0f }) == 0.0f);
			CHECK(ComputeAudioReverbZoneWeight(box, at, { 0.0f, 0.0f, 0.0f }) == 0.0f);
			// The box follows its entity's rotation and scale: rotated a quarter turn about Y and scaled twice along its own
			// X, its X half-extent of 5 m lies along world -Z (10 m).
			const glm::mat4 turned = glm::scale(glm::rotate(at, glm::radians(90.0f), glm::vec3(0.0f, 1.0f, 0.0f)), glm::vec3(2.0f, 1.0f, 1.0f));
			CHECK(ComputeAudioReverbZoneWeight(box, turned, { 100.0f, 0.0f, -9.0f }) == doctest::Approx(0.5f));
			CHECK(ComputeAudioReverbZoneWeight(box, turned, { 104.5f, 0.0f, 0.0f }) == doctest::Approx(0.25f));
			CHECK(ComputeAudioReverbZoneWeight(box, turned, { 106.0f, 0.0f, 0.0f }) == 0.0f);

			// A 5 m sphere with a 1 m fade, its radius scaled by the largest axis.
			const AudioReverbZoneComponent sphere = MakeSphere(5.0f, 1.0f);
			CHECK(ComputeAudioReverbZoneWeight(sphere, glm::mat4(1.0f), { 0.0f, 0.0f, 0.0f }) == 1.0f);
			CHECK(ComputeAudioReverbZoneWeight(sphere, glm::mat4(1.0f), { 0.0f, 3.0f, 4.0f }) == 0.0f);
			CHECK(ComputeAudioReverbZoneWeight(sphere, glm::mat4(1.0f), { 4.5f, 0.0f, 0.0f }) == doctest::Approx(0.5f));
			CHECK(ComputeAudioReverbZoneWeight(sphere, glm::mat4(1.0f), { 0.0f, 0.0f, -7.0f }) == 0.0f);
			const glm::mat4 grown = glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 3.0f, 1.0f));
			CHECK(ComputeAudioReverbZoneWeight(sphere, grown, { 14.5f, 0.0f, 0.0f }) == doctest::Approx(0.5f));

			// Without a fade the whole volume weighs 1, its surface included; degenerate input weighs nothing.
			CHECK(ComputeAudioReverbZoneWeight(MakeSphere(5.0f, 0.0f), glm::mat4(1.0f), { 5.0f, 0.0f, 0.0f }) == 1.0f);
			CHECK(ComputeAudioReverbZoneWeight(MakeSphere(5.0f, 0.0f), glm::mat4(1.0f), { 5.01f, 0.0f, 0.0f }) == 0.0f);
			const float nan = std::numeric_limits<float>::quiet_NaN();
			CHECK(ComputeAudioReverbZoneWeight(box, at, { nan, 0.0f, 0.0f }) == 0.0f);
			CHECK(ComputeAudioReverbZoneWeight(box, glm::mat4(0.0f), { 0.0f, 0.0f, 0.0f }) == 0.0f);
		}

		TEST_CASE("AudioReverbZones: zones blend by priority, then canonical order, and outside every zone the wet is 0")
		{
			const AudioReverbSettings cave = GetAudioReverbPreset(AudioReverbPreset::Cave);
			const AudioReverbSettings hall = GetAudioReverbPreset(AudioReverbPreset::Hall);
			const AudioReverbSettings room = GetAudioReverbPreset(AudioReverbPreset::Room);

			// A zone at weight 1 of a higher priority wins outright, wherever it is in canonical order.
			const std::vector<AudioReverbZoneSample> outright{ MakeSample(1, 0, 1.0f, hall), MakeSample(2, 5, 1.0f, cave) };
			const AudioReverbBlend won = BlendAudioReverbZones(outright, {});
			CHECK(won.Settings == cave);
			CHECK(won.Zones == std::vector<AudioZoneWeight>{ { UUID(2), 1.0f }, { UUID(1), 1.0f } });

			// Equal priorities go in canonical order: the first takes its weight, the next its weight of the rest.
			const std::vector<AudioReverbZoneSample> shared{ MakeSample(3, 0, 0.5f, cave), MakeSample(4, 0, 1.0f, room), MakeSample(5, 0, 0.0f, hall) };
			const AudioReverbBlend mixed = BlendAudioReverbZones(shared, {});
			CHECK(mixed.Settings.Wet == doctest::Approx(0.5f * cave.Wet + 0.5f * room.Wet));
			CHECK(mixed.Settings.RoomSize == doctest::Approx(0.5f * cave.RoomSize + 0.5f * room.RoomSize));
			CHECK(mixed.Settings.Damping == doctest::Approx(0.5f * cave.Damping + 0.5f * room.Damping));
			CHECK(mixed.Zones == std::vector<AudioZoneWeight>{ { UUID(3), 0.5f }, { UUID(4), 1.0f } });

			// A lone zone half in: half its wet, its own colour.
			const std::vector<AudioReverbZoneSample> edge{ MakeSample(6, 0, 0.5f, cave) };
			const AudioReverbBlend half = BlendAudioReverbZones(edge, {});
			CHECK(half.Settings.Wet == doctest::Approx(0.5f * cave.Wet));
			CHECK(half.Settings.RoomSize == doctest::Approx(cave.RoomSize));

			// Outside every zone: the wet goes to 0 and the rest holds what the reverb had.
			const AudioReverbSettings previous{ .RoomSize = 0.7f, .Damping = 0.1f, .Width = 0.6f, .Wet = 0.4f };
			const std::vector<AudioReverbZoneSample> outside{ MakeSample(7, 0, 0.0f, cave) };
			const AudioReverbBlend dry = BlendAudioReverbZones(outside, previous);
			CHECK(dry.Settings == AudioReverbSettings{ .RoomSize = 0.7f, .Damping = 0.1f, .Width = 0.6f, .Wet = 0.0f });
			CHECK(dry.Zones.empty());
			CHECK(BlendAudioReverbZones({}, previous).Settings.Wet == 0.0f);
		}

		TEST_CASE("AudioReverbZones: a preset zone takes its preset's settings and a Custom zone its own fields")
		{
			CHECK(GetAudioReverbPreset(AudioReverbPreset::OpenAir) == AudioReverbSettings{ .RoomSize = 0.2f, .Damping = 0.8f, .Width = 1.0f, .Wet = 0.05f });
			CHECK(GetAudioReverbPreset(AudioReverbPreset::Room) == AudioReverbSettings{ .RoomSize = 0.4f, .Damping = 0.5f, .Width = 1.0f, .Wet = 0.2f });
			CHECK(GetAudioReverbPreset(AudioReverbPreset::Hall) == AudioReverbSettings{ .RoomSize = 0.8f, .Damping = 0.3f, .Width = 1.0f, .Wet = 0.3f });
			CHECK(GetAudioReverbPreset(AudioReverbPreset::Cave) == AudioReverbSettings{ .RoomSize = 0.9f, .Damping = 0.2f, .Width = 1.0f, .Wet = 0.45f });
			CHECK(GetAudioReverbPreset(AudioReverbPreset::Underwater) == AudioReverbSettings{ .RoomSize = 0.5f, .Damping = 0.9f, .Width = 0.5f, .Wet = 0.35f });

			// A preset zone ignores its own fields; a Custom one uses them, clamped to 0 to 1.
			AudioReverbZoneComponent zone{ .Preset = AudioReverbPreset::Hall, .RoomSize = 0.1f, .Damping = 0.2f, .Width = 0.3f, .Wet = 0.4f };
			CHECK(GetAudioReverbZoneSettings(zone) == GetAudioReverbPreset(AudioReverbPreset::Hall));
			zone.Preset = AudioReverbPreset::Custom;
			CHECK(GetAudioReverbZoneSettings(zone) == AudioReverbSettings{ .RoomSize = 0.1f, .Damping = 0.2f, .Width = 0.3f, .Wet = 0.4f });
			zone.Wet = 3.0f;
			zone.RoomSize = std::numeric_limits<float>::infinity();
			CHECK(GetAudioReverbZoneSettings(zone) == AudioReverbSettings{ .RoomSize = 0.0f, .Damping = 0.2f, .Width = 0.3f, .Wet = 1.0f });
		}
	}

}
