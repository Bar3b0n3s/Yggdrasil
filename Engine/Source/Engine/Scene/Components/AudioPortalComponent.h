#pragma once

#include "Engine/Core/Base.h"

#include <glm/glm.hpp>

namespace Engine {

	// Registry name "AudioPortal" (Architecture §5.3, §10.2; M72, Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md
	// decision 3E): requires Transform; an opening of the occlusion model on a doorway's or a window's frame (never its
	// moving leaf): HalfExtents (metres: half width along X, half height along Y, half depth along Z, scaled by the entity's
	// axes) joins the rooms found at its centre +- (its depth + 0.05 m) along its Z, and Openness (0 to 1; 0 closed) is the
	// level it lets through, which a door's script writes as the leaf swings.
	struct AudioPortalComponent
	{
		glm::vec3 HalfExtents{ 0.5f, 1.0f, 0.1f };
		float Openness = 1.0f;
	};

}
