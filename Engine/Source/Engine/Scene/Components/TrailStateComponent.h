#pragma once

#include "Engine/Core/Base.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <optional>
#include <vector>

namespace Engine {

	// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3C): one recorded point of a Trail, in world space; M68
	// (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3I): relative to its trail's Anchor.
	struct TrailPoint
	{
		glm::vec3 Position = glm::vec3(0.0f);
		uint64_t Tick = 0; // the world tick whose position it is
		double Time = 0.0; // the world's time at Tick: Tick times the session's fixed delta, seconds
	};

	// A runtime-only component (Components/RuntimeComponents.h's rules: never registered, serialized or hashed, invisible to
	// scripts and automation, and adding or patching it changes neither the scene's revision nor the change tracker): a
	// Trail's recorded points (M59; Docs/Decisions/0080-m59-decals-and-trails.md decision 3C). The Particles frame phase makes
	// it on every effectively enabled Trail entity that has none, records into it (Scene/TrailSystem.h) and drops it from an
	// entity that lost its Trail or became effectively disabled; Trail:Clear empties its points. A play copy never carries one
	// and edit scenes hold none. Readers: render extraction, Trail:GetPointCount and Test.GetTrailDigest.
	struct TrailStateComponent
	{
		std::vector<TrailPoint> Points{}; // oldest first, ticks ascending
		// The world tick the trail was last stepped to and its entity's position then; empty until its first phase.
		std::optional<uint64_t> LastTick{};
		glm::vec3 LastPosition = glm::vec3(0.0f);
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3I): the world position the points and LastPosition are
		// relative to, a multiple of ParticleAnchorGrid (Scene/ParticleSimulation.h) on every axis, chosen as a World emitter's
		// anchor from the entity's precise translation; 0 at home.
		glm::dvec3 Anchor = glm::dvec3(0.0);
	};

}
