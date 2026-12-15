#include "EnginePCH.h"
#include "Engine/Scene/Components/BuiltinComponents.h"

#include "Engine/Physics/PhysicsRope.h"
#include "Engine/Physics/PhysicsTypes.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/ComponentRegistration.h"

// The Ropes category (M70, Docs/Decisions/0094-m70-ropes.md decision 3A; ADR 0091's phase 14 ledger: the 23rd category, after
// M61's Weather, the last): Rope, a cable between the body at or above its entity and another body, a world point or a free end
// (Architecture §9.14), and RopeRenderer, which draws it as a lit, shadowed tube (§8.2). Field bounds are the world's
// (Physics/PhysicsRope.h), so every value Jolt and the cable receive is valid (§9.1); what spans fields or entities (a Length
// outside [MinLength, MaxLength], MinLength above MaxLength, ends that make no body) is PHYSICS_ROPE_INVALID's
// (Scene/PhysicsRopes.h), never a write error, so a script may set the fields in any order.

namespace Engine {

	namespace Utils {

		constexpr double MaxRopeCoordinate = static_cast<double>(MaxPhysicsCoordinate);
		constexpr double MinRopeLengthBound = static_cast<double>(MinRopeLength);
		constexpr double MaxRopeLengthBound = static_cast<double>(MaxRopeLength);

	}

	void RegisterRopesComponents(TypeRegistry& registry)
	{
		RegisterComponent<RopeComponent>(registry, "Rope",
			"A cable from a point of the body of the RigidBody at or above the entity (the hoist's sheave) to a point of another body or of "
			"the world, or hanging free: it sags and swings, stretches under load, winds on a winch, rests on, slides over and wraps round "
			"bodies, terrains and other ropes with friction, and lets go of its connected end above its BreakForce.")
			.Category("Ropes")
			.Version(1)
			.Requires<TransformComponent>()
			.Field("ConnectedBody", &RopeComponent::ConnectedBody,
				"The entity whose body holds the rope's end: the body of the RigidBody at or above it, else the whole static body its own "
				"colliders belong to; null holds the end at the world point ConnectedAnchor. An entity that leaves play frees the end, and "
				"its return attaches it again.")
			.Field("Anchor", &RopeComponent::Anchor, "The rope's start in this entity's space, in metres (its scale applies): the hoist's sheave.",
				{ .Min = -Utils::MaxRopeCoordinate, .Max = Utils::MaxRopeCoordinate, .Unit = "m" })
			.Field("ConnectedAnchor", &RopeComponent::ConnectedAnchor,
				"The rope's end in ConnectedBody's space, in metres (its scale applies); in world space when ConnectedBody is null.",
				{ .Min = -Utils::MaxRopeCoordinate, .Max = Utils::MaxRopeCoordinate, .Unit = "m" })
			.Field("Attached", &RopeComponent::Attached,
				"Whether the end is held (by ConnectedBody or at the world point); false lets it hang free. Attaching a rope shorter than "
				"the path between its ends lengthens Length to the path (at most MaxLength), so attaching never yanks.")
			.Field("Length", &RopeComponent::Length,
				"The unstretched length now, in metres, within [MinLength, MaxLength]; the winch writes it each tick as it pays out or "
				"reels in.",
				{ .Min = Utils::MinRopeLengthBound, .Max = Utils::MaxRopeLengthBound, .Unit = "m" })
			.Field("MinLength", &RopeComponent::MinLength, "The shortest the winch reels the rope in to (the drum's stop), in metres.",
				{ .Min = Utils::MinRopeLengthBound, .Max = Utils::MaxRopeLengthBound, .Unit = "m" })
			.Field("MaxLength", &RopeComponent::MaxLength, "The longest the winch pays the rope out to (the drum's capacity), in metres.",
				{ .Min = Utils::MinRopeLengthBound, .Max = Utils::MaxRopeLengthBound, .Unit = "m" })
			.Field("WinchSpeed", &RopeComponent::WinchSpeed,
				"The speed the winch runs at, in metres per second: positive pays out, negative reels in, 0 holds; it ramps to it at "
				"WinchAcceleration and stops at MinLength and MaxLength.",
				{ .Min = -static_cast<double>(MaxRopeWinchSpeed), .Max = static_cast<double>(MaxRopeWinchSpeed), .Unit = "m/s" })
			.Field("WinchAcceleration", &RopeComponent::WinchAcceleration, "How fast the winch's speed ramps toward WinchSpeed, in metres per second squared.",
				{ .Min = static_cast<double>(MinRopeWinchAcceleration), .Max = static_cast<double>(MaxRopeWinchAcceleration), .Unit = "m/s^2" })
			.Field("WinchMaxForce", &RopeComponent::WinchMaxForce,
				"The start's tension, in newtons, above which reeling in stalls (the hoist jams) until the load lightens; 0 never stalls.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxRopeForce), .Unit = "N" })
			.Field("MassPerMetre", &RopeComponent::MassPerMetre, "The cable's mass per metre, in kilograms: its weight sags it and pulls on its ends.",
				{ .Min = static_cast<double>(MinRopeMassPerMetre), .Max = static_cast<double>(MaxRopeMassPerMetre), .Unit = "kg/m" })
			.Field("Stiffness", &RopeComponent::Stiffness,
				"The cable's axial stiffness EA, in newtons: a span of length L under tension T stretches by T L / EA (steel cable about 1e7, "
				"rope about 1e5).",
				{ .Min = static_cast<double>(MinRopeStiffness), .Max = static_cast<double>(MaxRopeStiffness), .Unit = "N" })
			.Field("Damping", &RopeComponent::Damping, "The damping ratio of the stretch and of the taut cable's ringing: 0 rings, 1 is critically damped.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxRopeDamping) })
			.Field("BendStiffness", &RopeComponent::BendStiffness, "How much the cable resists bending, from limp (0) to stiff (1).", { .Min = 0.0, .Max = 1.0 })
			.Field("Radius", &RopeComponent::Radius, "The cable's radius, in metres: its contact radius and the drawn tube's.",
				{ .Min = static_cast<double>(MinRopeRadius), .Max = static_cast<double>(MaxRopeRadius), .Unit = "m" })
			.Field("SegmentLength", &RopeComponent::SegmentLength,
				"The spacing of the cable's points, in metres; a cable longer than 256 of them spaces them further apart.",
				{ .Min = static_cast<double>(MinRopeSegmentLength), .Max = static_cast<double>(MaxRopeSegmentLength), .Unit = "m" })
			.Field("DragCoefficient", &RopeComponent::DragCoefficient,
				"The cable's cross-flow drag coefficient against the air (the scene's Wind), which damps its swing and blows it sideways.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxRopeDragCoefficient) })
			.Field("Collide", &RopeComponent::Collide, "Whether the cable rests on, slides over and wraps round bodies and terrains.")
			.Field("CollideRopes", &RopeComponent::CollideRopes, "Whether the cable meets other ropes and itself; false lets it pass through them.")
			.Field("CollisionLayer", &RopeComponent::CollisionLayer, "Physics layer name from project settings, of the cable's contacts.")
			.Field("Friction", &RopeComponent::Friction,
				"The cable's friction, combined as sqrt(f1 f2) with a surface's at its contacts and wraps: a wrap holds until its sides' "
				"tensions part by e^(mu theta) (a capstan), then slips.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxPhysicsFriction) })
			.Field("CollideConnected", &RopeComponent::CollideConnected,
				"Whether the two end bodies still collide with each other (a load hits its aircraft); false keeps them apart, as a joint's "
				"CollideConnected does.")
			.Field("BreakForce", &RopeComponent::BreakForce,
				"The span tension, in newtons, above which the rope lets go of its connected end (OnRopeBreak); 0 never breaks.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxRopeForce), .Unit = "N" })
			.Field("Broken", &RopeComponent::Broken,
				"Whether the rope has let go of its end: the physics sets it when the rope breaks; writing false attaches it again (lengthened "
				"to the path when shorter), writing true lets go without OnRopeBreak.")
			.Field("VelocitySteps", &RopeComponent::VelocitySteps,
				"The load path's velocity solver iterations; 0 uses the world's (10). Raise it for a heavy load on a light hook.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxRopeSolverSteps) })
			.Field("PositionSteps", &RopeComponent::PositionSteps, "The load path's position solver iterations; 0 uses the world's (2).",
				{ .Min = 0.0, .Max = static_cast<double>(MaxRopeSolverSteps) });

		RegisterComponent<RopeRendererComponent>(registry, "RopeRenderer",
			"Draws the entity's Rope as a lit, shadowed tube of the rope's Radius along its cable, smooth between physics steps, and never "
			"narrower on screen than MinScreenWidth pixels, so a thin cable stays visible far away. Presentation only.")
			.Category("Ropes")
			.Version(1)
			.Requires<RopeComponent>()
			.Field("Material", &RopeRendererComponent::Material, "The tube's material; null uses the Default material.")
			.Field("MinScreenWidth", &RopeRendererComponent::MinScreenWidth,
				"The narrowest the tube is drawn on screen, in pixels: farther away it widens past its Radius to keep this width; 0 draws the "
				"Radius alone. Presentation only.",
				{ .Min = 0.0, .Max = 8.0, .Unit = "px" })
			.Field("CastShadows", &RopeRendererComponent::CastShadows, "Whether the tube casts shadows (as wide as it is drawn).")
			.Field("ReceiveShadows", &RopeRendererComponent::ReceiveShadows, "Whether the tube receives shadows.");
	}

}
