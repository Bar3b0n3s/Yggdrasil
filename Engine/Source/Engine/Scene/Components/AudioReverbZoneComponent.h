#pragma once

#include "Engine/Core/Base.h"

#include <glm/glm.hpp>

#include <cstdint>

namespace Engine {

	// Registry enum "AudioZoneShape" (§5.3; M56): the volume of an AudioReverbZone, in its entity's world frame.
	enum class AudioZoneShape : uint8_t
	{
		Box,   // HalfExtents along the entity's axes, scaled by their scales
		Sphere // Radius, scaled by the largest axis scale
	};

	// Registry enum "AudioReverbPreset" (§5.3; M56): an AudioReverbZone's reverb, the engine's constants
	// (Scene/AudioReverbZones.h GetAudioReverbPreset) or, for Custom, the zone's own fields.
	enum class AudioReverbPreset : uint8_t
	{
		Custom,
		OpenAir,
		Cave,
		Hall,
		Room,
		Underwater
	};

	// Registry name "AudioReverbZone" (Architecture §5.3, §10.2; M56, Docs/Decisions/0076-m56-audio-effects-and-ambience.md
	// decision 3F): requires Transform; a space whose reverb the listener hears inside it. HalfExtents, Radius and
	// BlendDistance in metres: the zone's weight at the listener is 1 at least BlendDistance inside its surface and falls
	// linearly to 0 at the surface. RoomSize, Damping, Width and Wet (0 to 1) are the reverb of a Custom zone; Priority orders
	// overlapping zones (the highest first). The blend is Scene/AudioReverbZones.h's, its use Scene/AudioSystem.h's.
	struct AudioReverbZoneComponent
	{
		AudioZoneShape Shape = AudioZoneShape::Box;
		glm::vec3 HalfExtents{ 5.0f, 3.0f, 5.0f };
		float Radius = 5.0f;
		float BlendDistance = 2.0f;
		AudioReverbPreset Preset = AudioReverbPreset::Cave;
		float RoomSize = 0.5f;
		float Damping = 0.5f;
		float Width = 1.0f;
		float Wet = 0.3f;
		int32_t Priority = 0;
	};

}
