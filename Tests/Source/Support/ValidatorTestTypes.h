#pragma once

#include "Engine/Core/UUID.h"

#include <map>
#include <string>
#include <vector>

// The validator's test components (ADR 0022 decision 11), shared by ProjectValidatorTests and the Tests/Data/Validation
// fixtures whose Expected.json sets TestComponents. Every built-in requirement is Transform, which every entity has, and no
// user-facing built-in component has an EntityRef field, so COMPONENT_MISSING_REQUIREMENT and a component's
// ENTITY_DANGLING_REFERENCE need components of the tests' own.

namespace Engine {

	class TypeRegistry;

	namespace Test {

		// Registry component "ValidatorTarget": a user component with an EntityRef field.
		struct ValidatorTargetComponent
		{
			UUID Target;
		};

		// Registry component "ValidatorFollower": requires ValidatorTarget.
		struct ValidatorFollowerComponent
		{
			float Speed = 1.0f;
		};

		// Registry component "ValidatorCrew": crews of entity references by name, so several references share one map key, the
		// subject of their diagnostics (the p11s-validate review's finding 3: the fix walk's guard).
		struct ValidatorCrewComponent
		{
			std::map<std::string, std::vector<UUID>> Crews{};
		};

		// The editor's types (RegisterEditorMethodTypes) plus ValidatorTarget, ValidatorFollower and ValidatorCrew, in that order
		// (an EditorTestFixture registration hook).
		void RegisterValidatorTestTypes(TypeRegistry& registry);

	}

}
