#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"
#include "Engine/Physics/PhysicsDiagnostics.h"
#include "Engine/Physics/PhysicsRope.h"
#include "Engine/Scene/PhysicsComposition.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

// The rope composition rules (M70, Docs/Decisions/0094-m70-ropes.md decisions 3E, 3F and 3I; Architecture §5.3, §9.14): which
// bodies each Rope joins, and which ropes cannot be made as authored. One pure function over ComposePhysicsBodies' result,
// never changing it, used by the play session's PhysicsSystem (which creates the ropes), the project validator (which reports
// them) and the rope debug draw (which draws them), so the rules exist once.
//
// The rules, over effectively enabled entities only (DisabledTag on the entity or an ancestor excludes it):
//   - A rope's start is the body of the RigidBody at or above its entity (§5.3's gathering rule, no CharacterController on the
//     way), else the implicit static body the solid colliders of its entity or of its nearest ancestor holding one belong to (a
//     sheave below a static beam); its end is ConnectedBody's by M37's end resolution (ADR 0054 decision 3: its RigidBody at or
//     above, else the implicit static body its own solid colliders belong to), or the world point ConnectedAnchor when
//     ConnectedBody is null. A rope whose Attached is false, or that is Broken, hangs free, but its
//     ends are composed alike, so writing it attached joins them.
//   - PHYSICS_ROPE_INVALID (Error, not fixable; one per rope, the first reason in this order, each its own Subject): the start
//     first: no body at or above the rope's entity, or a RigidBody that makes no body, having no collider ("body"), or the
//     start under a CharacterController, a character being no body ("character"), or under a RigidBody2D ("2d"); then the end:
//     a ConnectedBody that names no entity or resolves to no body ("connected"), or under a CharacterController
//     ("character") or a RigidBody2D ("2d"); then both ends the same body ("same"); then a Length outside [MinLength,
//     MaxLength], or a MinLength above MaxLength ("length"). Such a rope is listed not creatable. A rope whose start a body
//     diagnostic refused is listed not creatable without a second diagnostic. A rope whose ConnectedBody is effectively
//     disabled, or resolves to a body a body diagnostic refused, is creatable with its end absent: it hangs free until the
//     entity returns or its body is made (decision 3E: a connected entity leaving play frees the end, with no diagnostic).
//   - An unknown CollisionLayer is PHYSICS_UNKNOWN_LAYER's (the project validator's and the session's, as a Foliage's), never
//     a reason here.
//   - Ropes are listed in canonical order of their entities (§5.1).
//
// Determinism: a pure function of the scene and the body composition; canonical order throughout. Main thread (the scene).

namespace Engine {

	class ConstEntity;
	class Scene;
	struct RopeComponent;

	// Error, not fixable: a rope that cannot be made as authored (the rules above). The rope is not created.
	inline constexpr std::string_view PhysicsRopeInvalidCode = "PHYSICS_ROPE_INVALID";

	// M70's codes, in the validator's order: an array of their own, appended last in ProjectValidator.cpp's tables (ADR 0091's
	// phase 14 ledger: after M73's two and M72's three).
	inline constexpr std::array<std::string_view, 1> PhysicsRopeDiagnosticCodes = { PhysicsRopeInvalidCode };

	// What a rope's end resolved to.
	enum class PhysicsRopeEnd : uint8_t
	{
		World, // ConnectedBody is null: the world point ConnectedAnchor
		Body,  // the body of Connected (ConnectedOrigin)
		Absent // ConnectedBody's entity is effectively disabled: the end hangs free until it returns
	};

	// One rope the scene makes.
	struct PhysicsRopePlan
	{
		UUID Entity{}; // the entity holding the Rope
		// The owner of the start's body and its origin (RigidBody or ImplicitStatic); the invalid UUID when there is none.
		UUID Body{};
		PhysicsBodyOrigin BodyOrigin = PhysicsBodyOrigin::RigidBody;
		// The end: the owner of its body and its origin while End is Body.
		PhysicsRopeEnd End = PhysicsRopeEnd::World;
		UUID Connected{};
		PhysicsBodyOrigin ConnectedOrigin = PhysicsBodyOrigin::RigidBody;
		// False when PHYSICS_ROPE_INVALID refuses it, or when its start's body plan is not creatable (no diagnostic then).
		bool IsCreatable = true;
		// Its ConnectedBody names no entity of the scene (the "connected" reason): the play session frees the end of a rope
		// whose connected entity was destroyed in play instead, without a diagnostic (Scene/PhysicsSystemRopes.cpp).
		bool ConnectedMissing = false;
	};

	struct PhysicsRopeComposition
	{
		std::vector<PhysicsRopePlan> Ropes{};
		// PHYSICS_ROPE_INVALID diagnostics, on the rope's entity and its Rope, sorted by (entity UUID, code, subject).
		std::vector<PhysicsDiagnostic> Diagnostics{};
	};

	// The ropes of `scene` under the rules above, `bodies` being ComposePhysicsBodies' result for the same scene. Works on edit and
	// runtime scenes.
	[[nodiscard]] PhysicsRopeComposition ComposePhysicsRopes(const Scene& scene, const PhysicsComposition& bodies);

	// The world's settings of `rope` (every field but its ends; PhysicsWorld::SetRopeSettings), on project layer `layer`.
	[[nodiscard]] PhysicsRopeSettings MakePhysicsRopeSettings(const RopeComponent& rope, uint32_t layer);

	// Whether `rope`'s Length lies within [MinLength, MaxLength] and MinLength at most MaxLength (PHYSICS_ROPE_INVALID's
	// "length").
	[[nodiscard]] bool HasValidRopeLength(const RopeComponent& rope);

	// The cable an edit scene draws for `rope` (its debug view and its tube), in world space from `start` to `end` (nullopt: a
	// free end, hanging straight down Length): the catenary of Length through the ends along -Y (ComputeRopeCatenary), straight
	// when Length is at most their distance, one point per SegmentLength (at most MaxRopePoints, at least 2).
	[[nodiscard]] std::vector<glm::dvec3> MakePhysicsRopeRestCable(const RopeComponent& rope, const glm::dvec3& start, const std::optional<glm::dvec3>& end);

}
