#pragma once

#include "Engine/Core/Base.h"

namespace Engine {

	// Registry name "AudioOcclusion" (Architecture §5.3, §10.2; M72, Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md
	// decision 3E): requires AudioSource; present, it overrides the project's Audio.Occlusion.Enabled for its source: false
	// (the default) plays the source unoccluded, true occludes it where the project leaves occlusion off.
	struct AudioOcclusionComponent
	{
		bool Occluded = false;
	};

}
