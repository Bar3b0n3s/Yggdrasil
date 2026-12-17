#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Physics/PhysicsTypes.h"

#include <glm/glm.hpp>

#include <compare>
#include <cstdint>
#include <span>
#include <vector>

// The vocabulary of the physics world's ropes (M70, Docs/Decisions/0094-m70-ropes.md decision 3B; Architecture §9.14): a
// cable between two bodies, a body and a world point, or a body and a free end, in engine types. PhysicsWorld's ropes
// section (PhysicsWorld.h) creates, changes, reads and destroys them; Scene/PhysicsSystem makes them from the Rope component.
// Plain value types; thread-compatible.
//
// A rope is two things the world keeps together (decision 3C, 3D): its load path, a Jolt user constraint
// (EConstraintSubType::User2) that holds the end bodies at the rope's length through a soft, one-sided row of stiffness
// Stiffness / Length solved implicitly with every body's mass, and its cable, a first-party position-based simulation of the
// line's shape (gravity, drag against the air, its own weight on its ends), stepped after Jolt's update relative to the
// rope's own cable anchor, a double point on RopeCableAnchorGrid, so it steps as precisely far from the world origin as at
// home. Units are metres, kilograms, newtons and seconds.

namespace Engine {

	// One rope of a PhysicsWorld: a value the world hands out in creation order from 1, never reused while the world lives,
	// so a handle of a destroyed rope never names another one. The default handle is invalid.
	class RopeHandle
	{
	public:
		static constexpr uint32_t InvalidValue = 0;

		constexpr RopeHandle() = default;
		explicit constexpr RopeHandle(uint32_t value)
			: m_Value(value)
		{
		}

		[[nodiscard]] constexpr uint32_t GetValue() const { return m_Value; }
		[[nodiscard]] constexpr bool IsValid() const { return m_Value != InvalidValue; }

		constexpr auto operator<=>(const RopeHandle&) const = default;
	private:
		uint32_t m_Value = InvalidValue;
	};

	// The engine constants of ropes (ADR 0094 decision 8).
	//   - The most points a cable has: the skinned tube's joint limit (MaxMeshSkinJoints); a longer cable spaces its points
	//     further apart than its SegmentLength.
	inline constexpr uint32_t MaxRopePoints = 256;
	//   - The cable's substeps per world step, one Gauss-Seidel pass each.
	inline constexpr uint32_t RopeSubsteps = 8;
	//   - The ticks a cable stays still (both ends asleep or static, every point within RopeSleepSpeed times the ticks of where it
	//     was when they began) before it sleeps.
	inline constexpr uint32_t RopeSleepTicks = 30;
	//   - The speed (m/s) under which a cable's point counts as still, over RopeSleepTicks ticks (0.5 mm at 60 Hz).
	inline constexpr float RopeSleepSpeed = 0.001f;
	//   - The air's density (kg/m^3) in the cable's drag.
	inline constexpr float RopeAirDensity = 1.225f;
	//   - The grid (m) a cable's anchor sits on: its points are float offsets from it, so a cable steps as precisely at the
	//     map's corner as at home.
	inline constexpr double RopeCableAnchorGrid = 256.0;

	// The ranges the world checks a rope's settings against (the Rope component's registry ranges are the same).
	inline constexpr float MinRopeLength = 0.05f;
	inline constexpr float MaxRopeLength = 1.0e4f;
	inline constexpr float MaxRopeWinchSpeed = 20.0f;
	inline constexpr float MinRopeWinchAcceleration = 0.01f;
	inline constexpr float MaxRopeWinchAcceleration = 100.0f;
	inline constexpr float MaxRopeForce = 1.0e12f;
	inline constexpr float MinRopeMassPerMetre = 0.001f;
	inline constexpr float MaxRopeMassPerMetre = 100.0f;
	inline constexpr float MinRopeStiffness = 1.0f;
	inline constexpr float MaxRopeStiffness = 1.0e10f;
	inline constexpr float MaxRopeDamping = 10.0f;
	inline constexpr float MinRopeRadius = 0.001f;
	inline constexpr float MaxRopeRadius = 0.5f;
	inline constexpr float MinRopeSegmentLength = 0.05f;
	inline constexpr float MaxRopeSegmentLength = 10.0f;
	inline constexpr float MaxRopeDragCoefficient = 10.0f;
	inline constexpr uint32_t MaxRopeSolverSteps = 255;

	// What a rope does, changeable in place (PhysicsWorld::SetRopeSettings): every Rope component field but its ends, in
	// world units. Every float finite and within its range (the constants above).
	struct PhysicsRopeSettings
	{
		// The unstretched length now, in [MinLength, MaxLength]; the winch (PhysicsWorld::StepRopeWinch) changes it.
		float Length = 10.0f;
		// The drum's stop and capacity, each in [MinRopeLength, MaxRopeLength], MinLength <= MaxLength.
		float MinLength = 0.5f;
		float MaxLength = 100.0f;
		// The winch: the target speed (m/s, positive pays out) in [-MaxRopeWinchSpeed, MaxRopeWinchSpeed], the ramp to it
		// (m/s^2), and the start's tension (N, PhysicsRopeState::Tension) above which reeling in stalls (0: never).
		float WinchSpeed = 0.0f;
		float WinchAcceleration = 2.0f;
		float WinchMaxForce = 0.0f;
		// The cable's mass per metre (kg/m) and its stiffness EA (N): a span stretches by T L / EA.
		float MassPerMetre = 0.1f;
		float Stiffness = 1.0e6f;
		// The stretch's damping ratio, [0, MaxRopeDamping].
		float Damping = 0.1f;
		// How much the cable resists bending, [0, 1]; 0 is limp.
		float BendStiffness = 0.0f;
		// The cable's radius (m): its contact and drawn radius.
		float Radius = 0.005f;
		// The cable's point spacing (m); a cable longer than MaxRopePoints points of it spaces them further apart.
		float SegmentLength = 0.5f;
		// The cross-flow drag coefficient against the air, [0, MaxRopeDragCoefficient].
		float DragCoefficient = 1.2f;
		// Whether the cable meets bodies, and other ropes and itself.
		bool Collide = true;
		bool CollideRopes = true;
		// The project layer the cable's contacts use (< the world's layer count).
		uint32_t Layer = 0;
		// The cable's friction, [0, MaxPhysicsFriction], combined sqrt(f1 f2) with a surface's at contacts and wraps.
		float Friction = 0.5f;
		// Whether the two end bodies collide with each other; false keeps them apart as a joint's pair.
		bool CollideConnected = true;
		// The largest span tension (N) the rope holds before it lets go of its connected end; 0 never breaks.
		float BreakForce = 0.0f;
		// The load path's solver overrides (Jolt's velocity and position steps), [0, MaxRopeSolverSteps]; 0 the world's.
		uint32_t VelocitySteps = 0;
		uint32_t PositionSteps = 0;

		bool operator==(const PhysicsRopeSettings&) const = default;
	};

	// A rope's connected end (PhysicsRopeDescription, PhysicsWorld::SetRopeEnd).
	struct PhysicsRopeEndDescription
	{
		// The body the end holds, or the invalid handle for the world point ConnectedAnchor.
		BodyHandle ConnectedBody{};
		// The end in ConnectedBody's space (relative to its origin), else in world space; within MaxPhysicsCoordinate.
		glm::vec3 ConnectedAnchor = glm::vec3(0.0f);
		// False: the end hangs free (ConnectedBody and ConnectedAnchor ignored).
		bool Attached = true;
	};

	// Everything a rope is created from.
	struct PhysicsRopeDescription
	{
		// The start's body (required, live; any motion type) and the start in its space, relative to its origin (the hoist's
		// sheave), within MaxPhysicsCoordinate.
		BodyHandle Body{};
		glm::vec3 Anchor = glm::vec3(0.0f);
		// The connected end; its body differs from Body.
		PhysicsRopeEndDescription End{};
		PhysicsRopeSettings Settings{};
		// The cable's first shape in world space, from the start to the end (2 to MaxRopePoints points, each within
		// MaxPhysicsCoordinate, at rest); empty for the catenary of Length through the ends (straight when Length is at most
		// their distance, a free end hanging straight down).
		std::vector<glm::dvec3> Points{};
		// The solver order among ropes (Jolt's constraint priority, and the order the world solves cables and rope pairs
		// in); Scene/PhysicsSystem gives each rope its entity's rank in UUID order after the joints and vehicles.
		uint32_t Priority = 0;
	};

	// One place a cable touches a body or another rope (PhysicsRopeState::Contacts).
	struct PhysicsRopeContact
	{
		// The body and collider touched, or the other rope (the invalid body then).
		BodyHandle Body{};
		uint32_t Collider = 0;
		RopeHandle Rope{};
		// World space; Normal points from the surface toward the cable.
		glm::vec3 Point = glm::vec3(0.0f);
		glm::vec3 Normal = glm::vec3(0.0f);
		// Metres along the cable from its start.
		float Distance = 0.0f;
		// Whether the taut cable bends round it (the load path runs over it).
		bool Wrap = false;
	};

	// One end of a rope after the last step: its world position and velocity, and the force the rope applies to it (its
	// load path's tension along the path and the cable's own weight and drag).
	struct PhysicsRopeEndState
	{
		glm::vec3 Position = glm::vec3(0.0f);
		glm::vec3 Velocity = glm::vec3(0.0f);
		glm::vec3 Force = glm::vec3(0.0f);
	};

	// A rope's reading after the last step (PhysicsWorld::GetRopeState).
	struct PhysicsRopeState
	{
		// The start's tension (N): the magnitude of Start.Force while the load path pulls (its tension along its first segment
		// and the cable's own weight and drag the start takes, so a hoist's drum reads its load's weight and the cable's), 0
		// while slack, free or before the first step. WinchMaxForce's stall reads it.
		float Tension = 0.0f;
		// The load path's largest span tension (N, the break measure, the strain the path holds: a span stretches by
		// MaxTension L / EA): its impulse in the last collision step divided by that step's duration. 0 while slack or free.
		float MaxTension = 0.0f;
		// The load path's length now (m), along its wraps; the cable's for a free end.
		float PathLength = 0.0f;
		// The load path's material less its cable's (m): the model's geometric error that a layout change keeps rather than
		// stepping a span's stretch, returning to 0 as the cable moves along its path (Docs/Decisions/0094-m70-ropes.md
		// decision 3C). 0 for a free end.
		float MaterialExcess = 0.0f;
		// The unstretched length now (the winch's) and the winch's speed (m/s).
		float Length = 0.0f;
		float WinchSpeed = 0.0f;
		PhysicsRopeEndState Start{};
		PhysicsRopeEndState End{};
		// Where the cable touches bodies and ropes, by distance from the start.
		std::vector<PhysicsRopeContact> Contacts{};
		// The wrap runs the load path holds.
		uint32_t Wraps = 0;
		// Whether the connected end is attached; whether it let go in the last step (above BreakForce).
		bool Attached = false;
		bool Broke = false;
		// The tension it broke at (MaxTension of that step), when Broke.
		float BreakTension = 0.0f;
		bool Sleeping = false;
	};

	// `points` (2 or more, world space) of the catenary of `length` metres from `start` to `end` hanging along `down` (unit),
	// spaced evenly by arc length from the start (the first `start`, the last `end`): straight when `length` is at most the ends'
	// distance, a V when they are one above the other. The cable a rope is created with (PhysicsWorld::CreateRope, at its own
	// spacing, hanging along its world's gravity), and the rest cable an edit scene draws for a rope (the session's
	// MakePhysicsRopeRestCable, Scene/PhysicsRopes.h, hanging along -Y). Double, DetMath only.
	void ComputeRopeCatenary(const glm::dvec3& start, const glm::dvec3& end, double length, const glm::dvec3& down, std::span<glm::dvec3> points);

}
