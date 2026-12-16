#pragma once

#include "Engine/Automation/Methods/AutomationTypes.h"
#include "Engine/Automation/Methods/ReplayMethods.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Testing/FeatureTestRunner.h"
#include "Engine/Testing/TestResults.h"

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace Engine {

	class EditorMethodContext;
	class MethodRegistry;
	class PendingOperation;
	class TypeRegistry;

	// The runner's inventory already has the exact payload: suites in settings order, cases in declaration order
	// with locations, and unique sorted replay paths. Register this type once as TestListResult.
	using TestListResult = TestInventory;

	struct TestRunParams
	{
		std::string Filter{};      // Case-insensitive substring of suite/case; replays match their path.
		uint32_t TimeoutTicks = 0; // Omitted: no additional run limit; when present require 1..UINT32_MAX.
		std::string Record{};      // Optional project://Assets/... .replay destination; exactly one selected suite required.
		bool Coverage = false;     // Return Coverage.Counters (they are left out unless this or Testing.CoverageGates).
		// M19 (Docs/Decisions/0030-m19-contract.md decision 6, A-RECEXPECT; ADR 0026 friction F10): with record only, the
		// expectations the recorded replay carries, as input.record's Stop takes them ({tick, luau}): compiled before the run
		// starts (ScriptCompiler ExpressionOrChunk, chunk "=test.run", located at /expect/<index>/luau), written into the
		// replay and verified with its input before it is written (FeatureTestRunOptions::RecordExpect). InvalidArgument at
		// /expect without record.
		std::vector<InputRecordExpectation> Expect{};
		// M38 (Docs/Decisions/0055-m38-runtime-locale.md decision 7): the run's locale, a tag, the locale of every selected suite
		// whose Testing.Suites entry names none (FeatureTestRunOptions::Locale); replays keep their headers'. Absent: each such
		// suite starts in the project's Localization.Locale. "" is refused at /locale (empty means inherit: name the tag).
		std::string Locale{};
		// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3E): with record only, the form of the
		// recording's divergence record (FeatureTestRunOptions::RecordDivergence): Sketch, the default, or Exact. InvalidArgument
		// at /recordDivergence without record.
		ReplayDivergenceMode RecordDivergence = ReplayDivergenceMode::Sketch;
	};

	// The RPC returns the runner's exact schema (§11.10), without nesting it in a second result envelope. The alias
	// follows the method-name collision convention; reflection continues to identify this one type as TestRunResult. One
	// difference from the JSON report: the result leaves Coverage.Counters empty unless TestRunParams::Coverage or the
	// project's Testing.CoverageGates asks for them (Docs/Decisions/0026-m16-contract.md, friction S1-02), so an ordinary
	// run's result stays inline; the report at JsonPath always holds them. A recording run that wrote its replay fills
	// TestRunResult::Recording (M16 friction S3-03) in both, from the written document and the runner's input-check tick
	// (FeatureTestRunner::GetInputCheckTick).
	using TestRunMethodResult = TestRunResult;

	inline constexpr std::chrono::milliseconds TestRunFrameBudget{ 50 };

	namespace Automation {

		// Collects suites in scratch sessions without executing case bodies; restores editor selection/scene/play state.
		// InvalidState while another owner controls time or a run is active. Type errors block discovery with structured
		// diagnostics, not a partial inventory. Missing scenes/scripts/replays retain located NotFound/Validation errors.
		[[nodiscard]] Result<TestListResult> TestList(EditorMethodContext& context, const NoParams& params);

		// Pending, main-thread adapter over FeatureTestRunner. Preflight validates scripts, all requested paths, filter
		// selection and recording destination before acquiring the exclusive run lease or replacing any session. After a
		// successful FeatureTestRunner::Begin and before the lease, it refuses (InvalidState, nothing run) an open scene with
		// unsaved changes, among every open scene (Docs/Decisions/0031-m20-contract.md decision 14), that a selected suite or
		// replay plays, since the run plays the saved file (the runner's GetSelection; Docs/Decisions/0027-m17-contract.md
		// decision 3, A2); the errors of Preflight and Begin come first.
		// Each Poll advances at least one bounded runner unit and then stops when the 50 ms wall budget is consumed, or
		// when the runner's stage (FeatureTestRunner::GetStage) changed, so a recording's next run or the replays after
		// the suites begin in a frame of their own and the operation's $/progress reports each (GetProgress: the
		// runner's; Architecture §13.2 "Progress"); simulated clocks, tick deadlines and outcomes never depend on this
		// partition. OwnsAudioTime is set on every suite session, including ScriptedClock suites. The regular editor
		// frame loop must not also advance it.
		// Cases failing/timing out are successful RPC reports with Passed=false and locations, not transport failures.
		// Writes JSON/JUnit outputs and the optional replay through the host's output/project writer with attribution.
		// Cancel/disconnect unpublishes/destroys the runner sessions, cancels case/tasks/captures, releases audio/time
		// ownership and restores the prior editor state without another Poll; it never publishes an incomplete replay.
		// Errors: InvalidArgument at /timeoutTicks or /record; Validation for script/check/selection failures;
		// InvalidState for a conflicting run/time owner or a dirty open scene that a selected suite or replay plays (A2);
		// PermissionDenied for recording in a read-only project; I/O errors.
		[[nodiscard]] Result<Scope<PendingOperation>> TestRun(EditorMethodContext& context, const TestRunParams& params);

	}

	// Calls RegisterTestResultTypes exactly once, plus the discovery types and TestRunParams; no duplicate run schema.
	void RegisterTestMethodTypes(TypeRegistry& registry);
	// Editor only, no launcher, no dry run, no batch, no Mutates flag (record's optional write checks permissions itself).
	// test.list is immediate and not a tool; test.run is pending, exposed as test_run, TimeoutSeconds=900.
	void RegisterTestMethods(MethodRegistry& methods);

}
