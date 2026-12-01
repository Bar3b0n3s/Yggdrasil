#pragma once

#include "Engine/Core/Base.h"

namespace Engine {

	// Registry name "UiRotation" (M58, Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3A; requires UiRect): turns
	// the element, with its descendants, clockwise on screen (x right, y down) by Angle degrees about its pivot point (its
	// UiRect's Pivot within its laid-out rectangle). The element is laid out unturned in its parent's frame, as without the
	// component, and its rectangle is then turned (Scene/UiLayout.h): an element's turn is the sum of its chain's angles, so a
	// child turns with its parent and by its own Angle about its own pivot. Hit tests, navigation and the widgets' drags follow
	// the turned rectangle (Scene/UiInteraction.h); a container places its children by their unturned rectangles. There is no
	// scale or skew.
	struct UiRotationComponent
	{
		float Angle = 0.0f; // degrees, clockwise on screen; any finite value
	};

}
