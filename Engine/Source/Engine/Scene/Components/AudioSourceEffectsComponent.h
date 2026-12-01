#pragma once

#include "Engine/Core/Base.h"

namespace Engine {

	// Registry name "AudioSourceEffects" (Architecture §5.3, §10.2; M56, Docs/Decisions/0076-m56-audio-effects-and-ambience.md
	// decision 3F): requires AudioSource; its voice's filter and reverb send, and where its voice starts. A component of its
	// own rather than AudioSource fields, so no scene with an AudioSource changes its canonical form or its hash (ADR 0042's
	// rule). LowPass and HighPass in Hz (0 is off; a value between 0 and MinAudioFilterHz is refused by a type rule);
	// ReverbSend a multiplier of the group's send (0 to MaxAudioReverbSend); StartOffset in the clip's seconds;
	// RandomStartOffset starts the voice at Hash64(the entity's UUID, the clip's handle) modulo the clip's frames instead.
	// Play-session behaviour is Scene/AudioSystem.h's.
	struct AudioSourceEffectsComponent
	{
		float LowPass = 0.0f;
		float HighPass = 0.0f;
		float ReverbSend = 1.0f;
		float StartOffset = 0.0f;
		bool RandomStartOffset = false;
	};

}
