#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Scene/PhysicsSystem.h"

#include <optional>

// The SurfaceInfo table scripts read (M54, Docs/Decisions/0074-m54-terrain-for-islands.md decision 3I; Architecture §11.5):
// Physics.GetSurface, CharacterController:GetGroundSurface and VehicleWheel:GetContactSurface push one shape. Private to the
// Scripting module; defined in Bindings/Physics.cpp.

namespace Engine {

	struct ScriptCall;

	namespace Detail {

		// Pushes `surface` as a SurfaceInfo table {Friction, Restitution, SurfaceVelocity, Layer, Name}, Layer 1-based and nil
		// off a terrain cell, Name nil when empty; nil for nullopt. Leaves one value on the stack.
		void PushSurfaceInfo(ScriptCall& call, const std::optional<PhysicsSurfaceInfo>& surface);

	}

}
