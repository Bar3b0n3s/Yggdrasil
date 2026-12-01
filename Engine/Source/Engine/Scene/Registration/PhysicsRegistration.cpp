#include "EnginePCH.h"
#include "Engine/Scene/Components/BuiltinComponents.h"

#include "Engine/Physics/CharacterController.h"
#include "Engine/Physics/PhysicsShape.h"
#include "Engine/Physics/PhysicsTypes.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/ComponentRegistration.h"

// The Physics category (Docs/Decisions/0006-m3-decisions.md, decision 9; Architecture §5.3, §9). Field bounds keep every
// value Jolt receives valid (§9.1 "nothing invalid reaches Jolt"): masses above 0 and at most MaxPhysicsMass (the most the
// physics world accepts, Docs/Decisions/0014-m11-decisions.md decision 34), friction from 0 to MaxPhysicsFriction (M36,
// Docs/Decisions/0053-m36-contact-surfaces.md decision 2), non-negative damping and velocity limits, restitution in
// [0, 1] and collider dimensions of at least MinColliderDimension. The composition rules that span several components or
// entities (a non-convex MeshCollider on a Dynamic body, Dynamic triggers, all six degrees of freedom locked, mixed
// triggers, unknown layers) are diagnostics of the physics validator (M11, PHYSICS_* codes of §13.7), not rules of a
// single component.

namespace Engine {

	namespace Utils {

		// The smallest mass of a body or character, in kilograms (§5.4: "Mass in kilograms (Dynamic only)", > 0).
		constexpr float MinPhysicsMass = 0.001f;
		// The steepest walkable slope a character can be given, in degrees.
		constexpr double MaxCharacterSlopeAngle = 90.0;

	}

	void RegisterPhysicsComponents(TypeRegistry& registry)
	{
		registry.Enum<BodyType>("BodyType", "How a rigid body moves.")
			.Entry(BodyType::Static, "Static", "Never moves; the cheapest body, used for level geometry.")
			.Entry(BodyType::Kinematic, "Kinematic",
				"Moved by script or animation; pushes dynamic bodies but is not pushed back, and static bodies never stop it (clamp its motion in the script).")
			.Entry(BodyType::Dynamic, "Dynamic", "Simulated: moved by gravity, forces and collisions.");

		registry.Enum<MotionQuality>("MotionQuality", "How a moving body is checked for collisions between steps.")
			.Entry(MotionQuality::Discrete, "Discrete", "Collisions are checked at the end of each step (fast bodies can tunnel through thin ones).")
			.Entry(MotionQuality::LinearCast, "LinearCast", "Continuous collision detection along the step's motion; prevents tunnelling.");

		RegisterComponent<RigidBodyComponent>(registry, "RigidBody", "Simulates the entity with Jolt physics.")
			.Category("Physics")
			.Version(1)
			.Requires<TransformComponent>()
			.Excludes<CharacterControllerComponent>()
			.Field("Type", &RigidBodyComponent::Type, "Static never moves; Kinematic is moved by script; Dynamic is simulated.")
			.Field("Mass", &RigidBodyComponent::Mass, "Mass in kilograms (Dynamic only).",
				{ .Min = Utils::MinPhysicsMass, .Max = static_cast<double>(MaxPhysicsMass), .Unit = "kg" })
			.Field("Friction", &RigidBodyComponent::Friction,
				"The friction coefficient of the body's colliders; a ColliderSurface replaces it for the colliders on its entity. A contact uses the "
				"geometric mean of its two sides' values, so 0 removes friction from every contact of those colliders.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxPhysicsFriction) })
			.Field("Restitution", &RigidBodyComponent::Restitution,
				"The bounciness of the body's colliders, from no bounce (0) to a perfectly elastic bounce (1); a ColliderSurface replaces it for the "
				"colliders on its entity. A contact uses the larger of its two sides' values, so 1 on a ball makes it bounce elastically off every "
				"surface.",
				{ .Min = 0.0, .Max = 1.0 })
			.Field("LinearDamping", &RigidBodyComponent::LinearDamping, "How quickly linear velocity decays, per second.", { .Min = 0.0 })
			.Field("AngularDamping", &RigidBodyComponent::AngularDamping, "How quickly angular velocity decays, per second.", { .Min = 0.0 })
			.Field("GravityFactor", &RigidBodyComponent::GravityFactor, "The multiplier of the project's gravity for this body (0 floats).")
			.Field("MotionQuality", &RigidBodyComponent::MotionQuality, "Discrete or continuous (LinearCast) collision detection.")
			.Field("AllowSleeping", &RigidBodyComponent::AllowSleeping, "Whether the body may sleep when it comes to rest.")
			.Field("LockTranslation", &RigidBodyComponent::LockTranslation, "Per world axis: whether the body cannot move along it.")
			.Field("LockRotation", &RigidBodyComponent::LockRotation, "Per world axis: whether the body cannot rotate about it.")
			.Field("Layer", &RigidBodyComponent::Layer, "Physics layer name from project settings.")
			.Field("MaxLinearVelocity", &RigidBodyComponent::MaxLinearVelocity, "The speed the body is clamped to, in metres per second.",
				{ .Min = 0.0, .Unit = "m/s" })
			.Field("MaxAngularVelocity", &RigidBodyComponent::MaxAngularVelocity,
				"The angular speed the body is clamped to, in radians per second; raise it for fast rolling balls.",
				{ .Min = 0.0, .Unit = "rad/s" })
			.Field("EnhancedInternalEdgeRemoval", &RigidBodyComponent::EnhancedInternalEdgeRemoval,
				"Removes ghost collisions with internal edges of compound shapes; set it on rolling bodies.")
			.Field("InitialLinearVelocity", &RigidBodyComponent::InitialLinearVelocity,
				"The world-space velocity the body starts with, in metres per second.", { .Unit = "m/s" })
			.Field("InitialAngularVelocity", &RigidBodyComponent::InitialAngularVelocity,
				"The world-space angular velocity the body starts with, in radians per second.", { .Unit = "rad/s" });

		RegisterComponent<BoxColliderComponent>(registry, "BoxCollider", "A box-shaped collider in the entity's space.")
			.Category("Physics")
			.Version(1)
			.Requires<TransformComponent>()
			.Field("HalfExtents", &BoxColliderComponent::HalfExtents, "Half the box's size along each local axis, in metres; at least 1 mm.",
				{ .Min = MinColliderDimension, .Unit = "m" })
			.Field("Offset", &BoxColliderComponent::Offset, "The box centre relative to the entity, in metres.", { .Unit = "m" })
			.Field("Rotation", &BoxColliderComponent::Rotation, "The box rotation relative to the entity: a unit quaternion.")
			.Field("IsTrigger", &BoxColliderComponent::IsTrigger, "Whether the collider only detects overlaps instead of colliding.");

		RegisterComponent<SphereColliderComponent>(registry, "SphereCollider", "A sphere-shaped collider in the entity's space.")
			.Category("Physics")
			.Version(1)
			.Requires<TransformComponent>()
			.Field("Radius", &SphereColliderComponent::Radius, "The sphere radius, in metres; at least 1 mm.",
				{ .Min = MinColliderDimension, .Unit = "m" })
			.Field("Offset", &SphereColliderComponent::Offset, "The sphere centre relative to the entity, in metres.", { .Unit = "m" })
			.Field("IsTrigger", &SphereColliderComponent::IsTrigger, "Whether the collider only detects overlaps instead of colliding.");

		RegisterComponent<CapsuleColliderComponent>(registry, "CapsuleCollider", "A capsule-shaped collider along the local Y axis.")
			.Category("Physics")
			.Version(1)
			.Requires<TransformComponent>()
			.Field("Radius", &CapsuleColliderComponent::Radius, "The radius of the capsule's hemispheres and cylinder, in metres; at least 1 mm.",
				{ .Min = MinColliderDimension, .Unit = "m" })
			.Field("HalfHeight", &CapsuleColliderComponent::HalfHeight, "Half the height of the cylinder between the hemispheres, in metres; at least 1 mm.",
				{ .Min = MinColliderDimension, .Unit = "m" })
			.Field("Offset", &CapsuleColliderComponent::Offset, "The capsule centre relative to the entity, in metres.", { .Unit = "m" })
			.Field("Rotation", &CapsuleColliderComponent::Rotation, "The capsule rotation relative to the entity: a unit quaternion.")
			.Field("IsTrigger", &CapsuleColliderComponent::IsTrigger, "Whether the collider only detects overlaps instead of colliding.");

		RegisterComponent<MeshColliderComponent>(registry, "MeshCollider",
			"A collider shaped like a mesh: its convex hull, or the exact triangles for Static and Kinematic bodies.")
			.Category("Physics")
			.Version(1)
			.Requires<TransformComponent>()
			.Field("Mesh", &MeshColliderComponent::Mesh, "The collision mesh; null uses the entity's MeshRenderer mesh.")
			.Field("Convex", &MeshColliderComponent::Convex,
				"Whether the convex hull is used; a non-convex mesh collider needs a Static or Kinematic body.")
			.Field("IsTrigger", &MeshColliderComponent::IsTrigger, "Whether the collider only detects overlaps instead of colliding.");

		RegisterComponent<CharacterControllerComponent>(registry, "CharacterController",
			"Moves the entity as a walking character that climbs steps and slopes and collides with the world.")
			.Category("Physics")
			.Version(1)
			.Requires<TransformComponent>()
			.Excludes<RigidBodyComponent>()
			.Field("Height", &CharacterControllerComponent::Height, "The character's total height, in metres.",
				{ .Min = MinColliderDimension, .Unit = "m" })
			.Field("Radius", &CharacterControllerComponent::Radius, "The radius of the character's capsule, in metres.",
				{ .Min = MinColliderDimension, .Unit = "m" })
			.Field("MaxSlopeAngle", &CharacterControllerComponent::MaxSlopeAngle, "The steepest slope the character can walk up, in degrees.",
				{ .Min = 0.0, .Max = Utils::MaxCharacterSlopeAngle, .Unit = "deg" })
			.Field("StepHeight", &CharacterControllerComponent::StepHeight, "The highest step the character climbs without jumping, in metres.",
				{ .Min = 0.0, .Unit = "m" })
			.Field("Mass", &CharacterControllerComponent::Mass,
				"The character's mass in kilograms, used when it pushes bodies; a Dynamic body lighter than it supports the character where it "
				"stands on it, and never pushes, launches or carries it. The character pushes such a body aside rather than climb it, unless "
				"joints hold the body to the world or to a body that is not Dynamic: then it walks up and steps onto it as onto any ground.",
				{ .Min = Utils::MinPhysicsMass, .Max = static_cast<double>(MaxPhysicsMass), .Unit = "kg" })
			.Field("GravityFactor", &CharacterControllerComponent::GravityFactor, "The multiplier of the project's gravity for the character.")
			.Field("Layer", &CharacterControllerComponent::Layer, "Physics layer name from project settings.")
			.Field("InheritGroundVelocity", &CharacterControllerComponent::InheritGroundVelocity,
				"While grounded, the character also moves with the horizontal velocity of what it stands on, so a moving platform carries it; "
				"a Dynamic platform lighter than the character never does. A ColliderSurface's SurfaceVelocity carries it either way.")
			.Field("RideGround", &CharacterControllerComponent::RideGround,
				"While grounded on a Kinematic body, a Dynamic body at least as heavy as the character, or a lighter one that joints or the "
				"water hold, the character rides it: each physics step moves and turns it with the body, and after a jump or a step off it "
				"keeps the body's velocity until it lands. InheritGroundVelocity adds nothing while it rides.");

		// M36 (Docs/Decisions/0053-m36-contact-surfaces.md decision 1): appended after CharacterController.
		RegisterComponent<ColliderSurfaceComponent>(registry, "ColliderSurface",
			"The surface of the solid colliders on this entity: their own friction and restitution, and a velocity that carries what touches them "
			"(a conveyor belt).")
			.Category("Physics")
			.Version(1)
			.Requires<TransformComponent>()
			.Field("Friction", &ColliderSurfaceComponent::Friction,
				"The friction coefficient of contacts with this entity's colliders, used instead of their body's; a contact uses the geometric mean of "
				"its two sides' values (0.02 is polished ice).",
				{ .Min = 0.0, .Max = static_cast<double>(MaxPhysicsFriction) })
			.Field("Restitution", &ColliderSurfaceComponent::Restitution,
				"The bounciness of contacts with this entity's colliders, used instead of their body's, from no bounce (0) to elastic (1); a contact "
				"uses the larger of its two sides' values.",
				{ .Min = 0.0, .Max = 1.0 })
			.Field("SurfaceVelocity", &ColliderSurfaceComponent::SurfaceVelocity,
				"The velocity this entity's colliders' surface moves at while the body stays still, in metres per second along the entity's own "
				"axes (its rotation, never its scale): a body resting on it is carried by friction, and a grounded character whatever its "
				"InheritGroundVelocity, each by its part along the surface alone (a part off the surface lifts and presses nothing). A write "
				"takes effect at the next physics step without rebuilding the body, so a belt can stop, reverse or speed up at any tick.",
				{ .Min = -static_cast<double>(MaxCharacterSpeed), .Max = static_cast<double>(MaxCharacterSpeed), .Unit = "m/s" });

		// M44 (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3): appended after ColliderSurface.
		RegisterComponent<MassPropertiesComponent>(registry, "MassProperties",
			"Moves the centre of mass of the entity's Dynamic RigidBody away from its colliders' and scales its inertia, so a vehicle or a boat with "
			"a lowered centre of mass stays upright.")
			.Category("Physics")
			.Version(1)
			.Requires<TransformComponent>()
			.Requires<RigidBodyComponent>()
			.Field("CenterOfMassOffset", &MassPropertiesComponent::CenterOfMassOffset,
				"Added to the centre of mass the colliders give the body, in metres along the entity's own axes (its rotation, never its scale); "
				"the colliders and the entity stay where they are. A negative Y lowers it. Only a Dynamic RigidBody uses it.",
				{ .Min = -static_cast<double>(PhysicsShape::MaxColliderSize), .Max = static_cast<double>(PhysicsShape::MaxColliderSize), .Unit = "m" })
			.Field("InertiaScale", &MassPropertiesComponent::InertiaScale,
				"Scales the body's inertia about each of the entity's own axes, after the centre of mass moved: below 1 the body turns more readily "
				"about that axis, above 1 less.",
				{ .Min = static_cast<double>(MinPhysicsInertiaScale), .Max = static_cast<double>(MaxPhysicsInertiaScale) });
	}

}
