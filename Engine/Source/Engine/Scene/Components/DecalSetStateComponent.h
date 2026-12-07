#pragma once

#include "Engine/Core/Base.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <vector>

namespace Engine {

	// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3B): one placement of a DecalSet, in world space.
	struct DecalPlacement
	{
		glm::vec3 Position = glm::vec3(0.0f);
		glm::quat Rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
		glm::vec3 Size = glm::vec3(0.5f); // the box, metres: X and Z across the surface, Y the projection depth along -Y
		float Opacity = 1.0f;             // the placement's own, [0, 1], times the set's Opacity and fades
		double Time = 0.0;                // the world's time it was placed at (Time.GetTime), seconds
		uint64_t Serial = 0;              // from 1, in placement order within the set
	};

	// A runtime-only component (Components/RuntimeComponents.h's rules: never registered, serialized or hashed, invisible to
	// scripts and automation, and adding or patching it changes neither the scene's revision nor the change tracker): a
	// DecalSet's placements (M59; Docs/Decisions/0080-m59-decals-and-trails.md decision 3B, Scene/DecalSets.h). The first
	// PlaceDecal makes it; the Particles frame phase drops it from an entity that lost its DecalSet or became effectively
	// disabled (Scene/TrailSystem.h); a destroyed entity's goes with it. A play copy never carries one and edit scenes hold
	// none. Readers: render extraction, DecalSet:GetCount and Test.GetDecalSetDigest.
	struct DecalSetStateComponent
	{
		// The ring: placements in slot order, at most the set's Capacity of them once trimmed (DecalSets.h). While it holds
		// fewer than Capacity, Next is 0 and the slots are in placement order; once full, Next is the oldest slot, which the
		// next placement overwrites.
		std::vector<DecalPlacement> Ring{};
		uint32_t Next = 0;
		uint64_t LastSerial = 0; // the serial of the last placement (0: none yet); Clear keeps it, so serials never repeat
	};

}
