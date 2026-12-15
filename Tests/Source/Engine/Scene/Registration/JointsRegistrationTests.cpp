#include "TestsPCH.h"

#include "Engine/Physics/PhysicsJoint.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/Components/BuiltinComponents.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsJoints.h"
#include "Engine/Scene/Scene.h"
#include "Support/SceneTestFixture.h"

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string_view>

// The Joints category's rules (M69, Docs/Decisions/0093-m69-joints-ii.md decision 3A): every joint component excludes the
// eleven others, so an entity holds at most one joint, and the joint tuning M69 adds to the four M37 joints defaults to what
// M37's joints did (no limit spring, a motor that pushes both ways, the world's solver steps).

namespace Engine {

	TEST_SUITE("Scene")
	{
		TEST_CASE("JointsRegistration: the twelve joints exclude each other, and the four M37 joints' new fields default to today's behaviour")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			constexpr std::array<std::string_view, 12> Joints = { "HingeJoint", "SliderJoint", "DistanceJoint", "FixedJoint", "PointJoint", "SwingTwistJoint",
				"ConeJoint", "SixDofJoint", "PathJoint", "PulleyJoint", "GearJoint", "RackAndPinionJoint" };
			for (const std::string_view name : Joints)
			{
				CAPTURE(name);
				const ComponentInfo* info = registry->FindComponent(name);
				REQUIRE(info != nullptr);
				CHECK(info->GetCategory() == "Joints");
				CHECK(info->GetVersion() == 1);
				const std::span<const ComponentInfo* const> excludes = info->GetExcludes();
				for (const std::string_view other : Joints)
				{
					CAPTURE(other);
					const bool excluded = std::any_of(excludes.begin(), excludes.end(), [other](const ComponentInfo* component)
					{
						return component->GetName() == other;
					});
					CHECK(excluded == (other != name));
				}
			}

			// The four M37 joints read with their new fields at their defaults: the settings M37 gave the world.
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity hinge = scene.CreateEntity("Hinge");
			hinge.AddComponent<HingeJointComponent>();
			Entity slider = scene.CreateEntity("Slider");
			slider.AddComponent<SliderJointComponent>();
			Entity distance = scene.CreateEntity("Distance");
			distance.AddComponent<DistanceJointComponent>();
			Entity fixed = scene.CreateEntity("Fixed");
			fixed.AddComponent<FixedJointComponent>();
			for (const Entity entity : { hinge, slider, distance, fixed })
			{
				const std::optional<PhysicsJointFields> fields = ReadPhysicsJoint(entity);
				REQUIRE(fields.has_value());
				CHECK(fields->Settings.VelocitySteps == 0);
				CHECK(fields->Settings.PositionSteps == 0);
				CHECK(fields->Settings.MotorDirection == PhysicsJointMotorDirection::Both);
			}
			for (const Entity entity : { hinge, slider })
			{
				const std::optional<PhysicsJointFields> fields = ReadPhysicsJoint(entity);
				REQUIRE(fields.has_value());
				CHECK(fields->Settings.LimitFrequency == 0.0f);
				CHECK(fields->Settings.LimitDamping == 0.0f);
			}
			// A hand-written entity holding two joints is read through the first in BuiltinComponents order.
			Entity both = scene.CreateEntity("Both");
			both.AddComponent<GearJointComponent>();
			both.AddComponent<PointJointComponent>();
			const std::optional<PhysicsJointFields> first = ReadPhysicsJoint(both);
			REQUIRE(first.has_value());
			CHECK(first->Type == PhysicsJointType::Point);
		}
	}

}
