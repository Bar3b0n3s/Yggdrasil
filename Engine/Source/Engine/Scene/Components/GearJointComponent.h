#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"

#include <cstdint>

namespace Engine {

	// Registry name "GearJoint" (M69, Architecture §5.3, §9.10; Docs/Decisions/0093-m69-joints-ii.md decision 3A): couples the
	// HingeJoint of the entity Hinge names to the HingeJoint of ConnectedHinge, so the first turns Ratio times as far as the
	// second, each about its own hinge's Axis (negative when they turn opposite ways: two meshing gears have Ratio
	// -teethConnected / teethThis), carrying torque both ways. It meshes where the two hinges are when it is first made and
	// counts their whole turns exactly. Its own entity needs no body (a child of the mechanism); CollideConnected false keeps
	// the two gears' bodies apart. Requires Transform; excludes the eleven other joints. BreakTorque (N m) slips the gear.
	struct GearJointComponent
	{
		UUID Hinge{};          // EntityRef: the entity of this gear's HingeJoint
		UUID ConnectedHinge{}; // EntityRef: the entity of the other gear's HingeJoint
		float Ratio = -1.0f;   // [-1000, 1000], |Ratio| >= 0.001
		bool CollideConnected = false;
		float BreakTorque = 0.0f; // N m; 0 never breaks
		bool Broken = false;
		uint32_t VelocitySteps = 0; // [0, 255]
		uint32_t PositionSteps = 0; // [0, 255]
	};

}
