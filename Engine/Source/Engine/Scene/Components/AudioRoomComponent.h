#pragma once

#include "Engine/Core/Base.h"

#include <glm/glm.hpp>

#include <cstdint>

namespace Engine {

	// Registry name "AudioRoom" (Architecture §5.3, §10.2; M72, Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md
	// decision 3E): requires Transform; an authored room of the occlusion model, a box of HalfExtents (metres) along the
	// entity's axes, each scaled by its axis. A point's room is the effectively enabled room holding it with the highest
	// Priority, ties in canonical order; Outdoor rooms are outside for the Diffraction floor.
	struct AudioRoomComponent
	{
		glm::vec3 HalfExtents{ 5.0f, 3.0f, 5.0f };
		int32_t Priority = 0;
		bool Outdoor = false;
	};

}
