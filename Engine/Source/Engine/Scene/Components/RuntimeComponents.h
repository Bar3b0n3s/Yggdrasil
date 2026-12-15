#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"

#include <glm/glm.hpp>

namespace Engine {

	// Runtime-only components (Architecture §5.2, §5.3, §5.7): never registered, never serialized, invisible to scripts and
	// automation. They are rebuilt from the authored components, so the serializer copy that starts a play session never
	// needs them. Adding, removing or patching them through Entity neither increments the scene's revision nor reaches
	// the change tracker (Scene::PrepareEntityChange ignores unregistered types other than DisabledTag), so rendering an
	// edit scene, which runs TransformSystem::Update, leaves its revision unchanged. The physics, character, audio and
	// script runtime components of §5.3 are defined by the milestones that own their contents (M11, M12, M13;
	// Docs/Decisions/0006-m3-decisions.md, decision 8).

	// The entity's world matrix, kept by TransformSystem::Update: recomputed for the subtrees whose transforms were written
	// since the last update (M43's change tracking, §5.2), parents before children.
	// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3A): Translation is the entity's precise world
	// translation, composed in double beside the float product (a root's is its float translation, exact; a child's is its
	// parent's plus the parent Matrix's linear part times its local translation, in double). Presentation only: render
	// extraction and the render static cache read it, nothing on the simulation path does, and it is never serialized or
	// hashed. Matrix stays the float product, bit for bit.
	struct WorldTransformComponent
	{
		glm::mat4 Matrix = glm::mat4(1.0f);
		glm::dvec3 Translation = glm::dvec3(0.0);
	};

	// The world matrix at the previous fixed step: copied from WorldTransformComponent for every entity at step 0 of each
	// fixed step (§5.7), and interpolated towards the current one by render extraction (M7). M68: with its precise
	// translation (WorldTransformComponent::Translation), which render extraction interpolates from.
	struct PreviousWorldTransformComponent
	{
		glm::mat4 Matrix = glm::mat4(1.0f);
		glm::dvec3 Translation = glm::dvec3(0.0);
	};

	// The entity renders at its current world pose this frame instead of interpolating (§5.2): its transform was written
	// in the frame phase, it was created or enabled since the last step, or it was teleported. Cleared at step 0.
	struct InterpolationResetTag
	{
	};

	// The entity is effectively disabled: it or an ancestor has DisabledTag (§5.2). Render extraction, physics, audio and
	// script updates skip it.
	struct HierarchyDisabledTag
	{
	};

	// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3): the entity is effectively static (§5.2): walking up from it,
	// the first Static component met is its own with a Scope other than NotStatic, or an ancestor's with Scope Subtree
	// (EntityOnly is passed by). Kept by the scene on every structural change and Static write, as HierarchyDisabledTag is.
	struct HierarchyStaticTag
	{
	};

	// M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3B; the lead's W50.1 review, finding 1): the entity is
	// a member of the island that PlaceSubScene placed under the SubScene anchor `Anchor` (Scene/SubScenes.h), one of the island's
	// roots when `Root`, so the anchor's unload finds every member wherever a script moved it since. Set by the placement only;
	// never serialized, hashed or copied, so a play copy or a scene saved from play holds the island's entities as ordinary ones.
	struct SubSceneMemberTag
	{
		UUID Anchor{};
		bool Root = false;
	};

	// Scene::DestroyEntity on a runtime scene: the entity is no longer valid (Entity::IsValid is false) and is destroyed at
	// the next flush point (§5.7 step 8, Scene::FlushPendingDestroys).
	struct PendingDestroyTag
	{
	};

}
