#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/UUID.h"
#include "Engine/Reflection/ValidationContext.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

// The ParticleWorld check of one scene (M61, Docs/Decisions/0082-m61-weather.md decision 3H): what project.validate reports
// about a scene's ParticleWorld components. The code is appended to both of ProjectValidator.cpp's code tables after phase 11's
// earlier codes (ADR 0060's phase 11 ledger), with its Tests/Data/Validation/PARTICLE_SUBEMITTER_INVALID/ fixture and its row
// in the game-debugging skill's validation-codes page, and checked inside the validator's sprite checks beside M33's
// PARTICLE_FRAME_OUT_OF_RANGE. Not fixable: the Particles phase queues nothing on such a sub-emitter, without reporting it.

namespace Engine {

	class Scene;

	// Warning: a ParticleWorld whose SubEmitter names an entity that is not in the scene, holds no ParticleEmitter, or is the
	// ParticleWorld's own entity: nothing is sub-emitted.
	inline constexpr std::string_view ParticleSubemitterInvalidCode = "PARTICLE_SUBEMITTER_INVALID";
	// The codes, an array of their own (ADR 0060's phase 11 ledger; M36's and M37's pattern).
	inline constexpr std::array<std::string_view, 1> ParticleWorldDiagnosticCodes = { ParticleSubemitterInvalidCode };

	// One ParticleWorld validation finding.
	struct ParticleWorldSceneIssue
	{
		std::string Code{}; // one of ParticleWorldDiagnosticCodes
		DiagnosticSeverity Severity = DiagnosticSeverity::Warning;
		UUID Entity{};
		std::string Component{}; // "ParticleWorld"
		std::string Field{};     // "SubEmitter"
		std::string Message{};
		std::string Hint{};

		bool operator==(const ParticleWorldSceneIssue&) const = default;
	};

	// The checks over `scene` (every entity, enabled or not, in canonical order): PARTICLE_SUBEMITTER_INVALID for each
	// ParticleWorld whose SubEmitter is not null and names no entity of the scene holding a ParticleEmitter, or its own entity.
	// None when the scene holds no ParticleWorld. Pure function of its input; main thread.
	[[nodiscard]] std::vector<ParticleWorldSceneIssue> FindParticleWorldIssues(const Scene& scene);

}
