#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"

#include <cstdint>

namespace Engine {

	// Registry name "RackAndPinionJoint" (M69, Architecture §5.3, §9.10; Docs/Decisions/0093-m69-joints-ii.md decision 3A):
	// couples the HingeJoint of the entity Hinge names (the pinion) to the SliderJoint of Slider (the rack), so the rack travels
	// MetresPerTurn along its slider's Axis for each turn of the pinion about its hinge's Axis (a drum of radius R winding a
	// cable: 2 pi R), carrying force both ways. It meshes where the two joints are when it is first made. Its own entity needs
	// no body; CollideConnected false keeps the pinion's and the rack's bodies apart. Requires Transform; excludes the eleven
	// other joints. BreakForce (N, along the rack) slips it.
	struct RackAndPinionJointComponent
	{
		UUID Hinge{};               // EntityRef: the entity of the pinion's HingeJoint
		UUID Slider{};              // EntityRef: the entity of the rack's SliderJoint
		float MetresPerTurn = 0.1f; // [-1000, 1000], |MetresPerTurn| >= 0.0001
		bool CollideConnected = false;
		float BreakForce = 0.0f; // N; 0 never breaks
		bool Broken = false;
		uint32_t VelocitySteps = 0; // [0, 255]
		uint32_t PositionSteps = 0; // [0, 255]
	};

}
