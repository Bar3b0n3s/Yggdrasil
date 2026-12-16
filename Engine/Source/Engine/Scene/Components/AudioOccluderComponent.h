#pragma once

#include "Engine/Core/Base.h"

#include <cstdint>

namespace Engine {

	// Registry enum "AudioOccluderMaterial" (§5.3; M72, Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md
	// decision 3E): what a crossed collider lets through, the engine's presets (Scene/AudioPropagation.h
	// GetAudioOccluderMaterial) or, for Custom, the occluder's own Transmission and LowPass.
	enum class AudioOccluderMaterial : uint8_t
	{
		Custom,
		Stone,
		Wood,
		Glass,
		Cloth,
		Metal
	};

	// Registry name "AudioOccluder" (Architecture §5.3, §10.2; M72, decision 3E): requires Transform; the acoustic material of
	// the colliders on its entity, or, on a body's entity, of every collider of that body without one of its own.
	// Transmission (0 to 1) is the level a crossing lets through and LowPass (Hz; 0 none, else 10 to 20,000) the cutoff it
	// muffles to, both read for Custom only.
	struct AudioOccluderComponent
	{
		AudioOccluderMaterial Material = AudioOccluderMaterial::Stone;
		float Transmission = 0.25f;
		float LowPass = 1200.0f;
	};

}
