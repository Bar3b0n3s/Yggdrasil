#pragma once

#include "Engine/Audio/AudioTypes.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"
#include "Engine/Scene/Components/AudioReverbZoneComponent.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <span>
#include <vector>

// The listener's reverb (Architecture §10.2; M56, Docs/Decisions/0076-m56-audio-effects-and-ambience.md decision 3G): the
// AudioReverbZone presets, a zone's weight at a position and the blend of a scene's zones. Pure functions of their
// arguments, from arithmetic and sqrt only (Scene is on the simulation path, §4.12), so they give the same result in
// every configuration; AudioSystem calls them at the listener's rendered pose, presentation only, never hashed.

namespace Engine {

	// A preset's reverb (decision 3F's engine constants); Custom has none of its own and gives the AudioReverbSettings
	// defaults (a Custom zone's reverb is its fields, GetAudioReverbZoneSettings).
	[[nodiscard]] AudioReverbSettings GetAudioReverbPreset(AudioReverbPreset preset);

	// The reverb `zone` stands for: its preset's, or its own RoomSize, Damping, Width and Wet for Custom, each clamped to 0
	// to 1 (a runtime system may write any value; a non-finite one is 0).
	[[nodiscard]] AudioReverbSettings GetAudioReverbZoneSettings(const AudioReverbZoneComponent& zone);

	// The weight of `zone` at `position` (world space) for a zone whose entity has the world matrix `world`: 1 at least
	// BlendDistance inside the zone's surface, falling linearly to 0 at the surface, 0 outside (with a BlendDistance of 0: 1
	// inside or on the surface). A box is HalfExtents along the matrix's axes, each scaled by its axis's length; a sphere is
	// Radius scaled by the longest axis. Shear is ignored. 0 for a degenerate matrix or a non-finite value.
	[[nodiscard]] float ComputeAudioReverbZoneWeight(const AudioReverbZoneComponent& zone, const glm::mat4& world, const glm::vec3& position);

	// One zone of a blend, in the scene's canonical order.
	struct AudioReverbZoneSample
	{
		UUID Entity{};
		int32_t Priority = 0;
		float Weight = 0.0f; // ComputeAudioReverbZoneWeight
		AudioReverbSettings Settings{};
	};

	// A zone that takes part in the listener's reverb, and its weight.
	struct AudioZoneWeight
	{
		UUID Entity{};
		float Weight = 0.0f;

		bool operator==(const AudioZoneWeight&) const = default;
	};

	// The listener's reverb and the zones it blends (AudioSystem::GetReverb; audio.stats "reverb").
	struct AudioReverbBlend
	{
		AudioReverbSettings Settings{};
		// The zones with a weight above 0, in blend order (the highest Priority first, then canonical order).
		std::vector<AudioZoneWeight> Zones{};

		bool operator==(const AudioReverbBlend&) const = default;
	};

	// The blend of `zones` (canonical order): by Priority, the highest first, then in the given order, each zone takes its
	// weight times the share still unclaimed, so a zone at weight 1 wins outright and lower ones fill the rest. Wet is the
	// sum of each share times the zone's wet; RoomSize, Damping and Width the share-weighted mean of the zones'. With no share
	// (outside every zone) the wet is 0 and the other three are `previous`'s, so the reverb's tail keeps its colour as it
	// fades. Pure.
	[[nodiscard]] AudioReverbBlend BlendAudioReverbZones(std::span<const AudioReverbZoneSample> zones, const AudioReverbSettings& previous);

}
