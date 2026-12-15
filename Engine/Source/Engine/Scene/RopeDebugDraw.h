#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <span>
#include <vector>

// The ropes' debug view (M70, Docs/Decisions/0094-m70-ropes.md decision 3I; Architecture §8.10, §9.14): every rope the rope
// composition lists, drawn with the colliders (RenderViewFlags::Colliders: the editor's collider view and
// viewport.screenshot's colliders annotation, through AppendRenderAnnotations after the vehicles), as debug lines of the
// Overlays declaration's DebugLines pipelines: the cable's polyline in its state's colour, a small cross at each place its load
// path wraps round a collider or another rope, and each contact's normal. In play the cable is the session's, its last two
// steps' points interpolated at the snapshot's alpha (RopeStateComponent), with the contacts of its last step
// (PhysicsSystem::GetRopeInfo); in an edit scene (and for a rope not in force) the catenary it would start from
// (MakePhysicsRopeRestCable) between its ends at their drawn poses. Absolute float lines, as the other debug views.

namespace Engine {

	class DebugDrawList;
	class PhysicsLayerTable;
	class PhysicsSystem;
	class Scene;

	// A rope's state as the view colours it.
	enum class RopeDebugState : uint8_t
	{
		Taut,   // gold: its load path pulls (play), or its ends lie at least Length apart (edit)
		Slack,  // green: in force but slack, or hanging free
		Broken, // orange: Broken
		Refused // crimson: PHYSICS_ROPE_INVALID, or not in force in play
	};

	// One contact of a rope's record: where and the surface's normal, and whether its load path wraps there.
	struct RopeDebugContact
	{
		glm::vec3 Point = glm::vec3(0.0f);
		glm::vec3 Normal = glm::vec3(0.0f);
		bool Wrap = false;
	};

	// One rope's record, in world space.
	struct RopeDebugShape
	{
		UUID Entity{};
		RopeDebugState State = RopeDebugState::Slack;
		std::vector<glm::vec3> Points{};
		std::vector<RopeDebugContact> Contacts{};
	};

	// The size of a wrap's cross and the length of a contact's normal line, in metres.
	inline constexpr float RopeDebugCrossSize = 0.1f;
	inline constexpr float RopeDebugNormalLength = 0.25f;

	// The colour of a rope of `state` (linear RGBA): none of ColliderDebugCategory's or JointDebugState's, mid-tone and saturated.
	[[nodiscard]] glm::vec4 GetRopeDebugColor(RopeDebugState state);

	// The records of `scene`'s ropes, in canonical order of their entities (ComposePhysicsRopes over ComposePhysicsBodies(scene,
	// layers)), at interpolation alpha `alpha` in [0, 1] (asserted): with `physics` (the session's), a rope in force is its cable
	// interpolated and its last step's contacts, and any other is Refused (or Broken) at its catenary; without it (an edit
	// scene), every rope at its catenary between its ends' drawn poses, Refused when the composition refuses it. An empty list,
	// composing nothing, for a scene without a Rope. Main thread.
	[[nodiscard]] std::vector<RopeDebugShape> BuildRopeDebugDraw(const Scene& scene, const PhysicsLayerTable& layers, const PhysicsSystem* physics, float alpha = 1.0f);

	// Appends `shapes` to `list` as lines (duration 0, DepthMode OnTop): the polyline, three lines for each wrap's cross and one
	// along each contact's normal.
	void AppendRopeDebugDraw(std::span<const RopeDebugShape> shapes, DebugDrawList& list);

}
