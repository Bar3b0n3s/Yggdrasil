#pragma once

#include "Engine/Asset/ReplayData.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Error.h"
#include "Engine/Core/Json/Json.h"
#include "Engine/Core/Result.h"
#include "Engine/Reflection/VariantValue.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Engine {

	class PlaySession;

	struct ReplayPlaybackOptions
	{
		bool Verify = true;
		// Requires Verify. FeatureTest and determinism always set both true. Compares every state-hash checkpoint as playback
		// reaches its tick (ReplayData::Checkpoints) and the final hash at FinalTick.
		bool StrictHash = false;
		// Plays the replay's header and tick count with none of its input events: the check that its outcome depends on its
		// input. Expectations, checkpoints and the final hash are compared as usual, so a playback that still passes proves
		// that the replay's verification does not depend on its input (the recording guard of input.record and test.run's
		// record, input.replay {withoutInput}, the games suite). Failing that way is the expected outcome of a replay that
		// depends on its input, so a checkpoint that differs names no divergence causes (GetReplayDivergenceCauses) in
		// ReplayPlaybackResult::StopReason, which says instead that the replay ran without its input events.
		bool WithoutInput = false;
		// Whether a checkpoint that differs in a playback with the replay's input names the divergence causes
		// (GetReplayDivergenceCauses) in ReplayPlaybackResult::StopReason. False keeps the plain "the state hash at checkpoint
		// tick T is X, but the recording's is Y": input.record stop's verification of a candidate recorded moments before
		// (Docs/Decisions/0027-m17-contract.md decision 3, A1), where nothing changed since the recording and its refusal's
		// hint names the usual causes instead (M17 review C-01). Ignored WithoutInput, which never names them.
		bool NameDivergenceCauses = true;
		// Requires StrictHash (InvalidArgument from Begin otherwise; Docs/Decisions/0030-m19-contract.md decision 3, A-F29). A
		// checkpoint whose hash differs no longer ends the playback: the first one is kept in
		// ReplayPlaybackResult::FirstCheckpointFailure, every one counts in CheckpointsFailed, and the playback goes on to
		// FinalTick and compares the final hash as usual (HashMatched), so the input check can tell a recording whose final
		// hash alone does not depend on its input. Such a playback has failed whenever a checkpoint differed (Passed false,
		// CheckpointFailed true), whatever the final hash; StopReason stays empty unless gameplay ended it early.
		bool ContinuePastCheckpoint = false;
	};

	// The first checkpoint whose state hash differed in a playback that continued past it
	// (ReplayPlaybackOptions::ContinuePastCheckpoint).
	struct ReplayCheckpointFailure
	{
		uint64_t Tick = 0;
		std::string StateHash{};         // observed
		std::string ExpectedStateHash{}; // recorded
	};

	// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3F): one entity a playback names as
	// diverged from its recording.
	struct ReplayPlaybackDivergedEntity
	{
		UUID Entity{};
		// Scene::GetEntityPath in the playback's scene; for a Removed entity, its path in the replay's start fingerprint, or
		// empty when that does not hold it.
		std::string Path{};
		ReplayDivergenceKind Kind = ReplayDivergenceKind::Changed;
	};

	// M71 (decision 3F): what diverged at the first tick whose state hash differed, by the replay's divergence record.
	struct ReplayPlaybackDivergence
	{
		uint64_t Tick = 0; // the failing checkpoint's, the first one a ContinuePastCheckpoint playback continued past, or FinalTick
		// The entities named, in the playback's canonical order, the removed ones after by id; at most MaxReplayDivergedEntities.
		std::vector<ReplayPlaybackDivergedEntity> Entities{};
		uint64_t Count = 0;   // every entity named, listed or not
		bool Complete = true; // every differing entity is named (always for exact tables; a sketch names about a dozen)
		// The world parts that differ (ReplayDivergenceWorldParts' names), in their order.
		std::vector<std::string> WorldParts{};
		// Why the playback's own divergence table could not be taken (the error's text); then nothing above is named.
		std::string Failure{};
	};

	// The sentence a failed checkpoint's StopReason, input.replay's error, test.run's Checkpoint@<tick> and FinalStateHash
	// rows and a recording's failed verification add for `divergence`: "the first entity whose state differs from the
	// recording's is <path> (<id>)" (the id alone without a path); "; the world-level <part> differs" for the first world part
	// that differs (alone when no entity is named); "; more entities differ than the sketch names; it names <n> (record with
	// divergence "Exact" to name them all)" for an incomplete sketch; or why the playback's table could not be taken.
	[[nodiscard]] std::string DescribeReplayDivergence(const ReplayPlaybackDivergence& divergence);

	struct ReplayExpectationOutcome
	{
		uint64_t Tick = 0;
		bool Evaluated = false;
		bool Satisfied = false;
		VariantValue Value{};
		std::string File{};
		uint32_t Line = 0;
		std::optional<Error> Failure{};
	};

	struct ReplayPlaybackResult
	{
		bool Passed = false;
		bool Verified = false;
		bool HashChecked = false;
		bool HashMatched = false;
		std::vector<ReplayExpectationOutcome> Expect{};
		uint64_t FinalTick = 0; // the completed tick playback reached: the replay's FinalTick unless it stopped early
		std::string StateHash{};
		std::string ExpectedStateHash{};
		// Why playback ended before the replay's FinalTick: the game quit (Application.Quit), a fatal script error stopped
		// the session, or a checkpoint's state hash differed (CheckpointFailed). Empty when it reached FinalTick. A stopped
		// playback has failed: HashMatched is false and the expectations after FinalTick (the tick reached) are reported
		// unevaluated with a located failure.
		std::string StopReason{};
		// The checkpoints compared (StrictHash only), the failed one included. Playback stops at the first checkpoint whose
		// state hash differs, after that boundary's expectations: CheckpointFailed is true, FinalTick is the checkpoint's
		// tick, StateHash and ExpectedStateHash are the observed and the recorded hash there, and StopReason names the tick
		// and both hashes. The failed checkpoint is ReplayData::Checkpoints[CheckpointsChecked - 1].
		uint64_t CheckpointsChecked = 0;
		bool CheckpointFailed = false;
		// ContinuePastCheckpoint (decision 3): every checkpoint whose hash differed, and the first of them; 0 and nullopt
		// otherwise (a playback that stopped at its failed checkpoint describes it in FinalTick, StateHash and
		// ExpectedStateHash, as before).
		uint64_t CheckpointsFailed = 0;
		std::optional<ReplayCheckpointFailure> FirstCheckpointFailure{};
		// What differs between the replay's start fingerprint (ReplayData::Fingerprint) and this playback's own, taken at
		// Begin (ComputeReplayFingerprint; Docs/Decisions/0030-m19-contract.md decision 2, A-FPRINT): one line per change,
		// DescribeReplayFingerprintChanges' lines, at most MaxReplayFingerprintChanges. Filled only when a hash differed (the
		// failed checkpoint or the final hash) in a playback with the replay's input; empty for a replay without a fingerprint
		// (one migrated from version 1 or 2), for a playback WithoutInput and when nothing differs. When the playback's own
		// fingerprint could not be taken at Begin, the one line "not known, because the playback's start fingerprint could
		// not be taken: <error>" instead. A checkpoint's StopReason and the errors of input.replay and test.run's
		// Checkpoint@<tick> and FinalStateHash rows name the first of them.
		std::vector<std::string> Changes{};
		// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3F): in a playback with the replay's
		// input of a replay with a divergence record (version 6), when a hash differed (the failed checkpoint, the first one a
		// ContinuePastCheckpoint playback continued past, or the final hash) and the recording holds a table there: the
		// playback's own table there (PlaySession::ComputeDivergenceTable) compared with the recorded one (a sketch's peel or a
		// rebuilt exact table). nullopt otherwise. A failed checkpoint's StopReason names it (DescribeReplayDivergence) when
		// NameDivergenceCauses, before the first change.
		std::optional<ReplayPlaybackDivergence> Divergence{};
	};

	// M17 friction F03: what a replay whose state hash differs from the recording's at a checkpoint or at its final tick
	// means. The state hash covers every serialized component, the look's included (PostProcess, Environment, the lights,
	// Camera, Text), so tuning the look after a recording fails its replay like any other change. A game's native module is
	// simulation code (Docs/Decisions/0030-m19-contract.md decision 28), which the start fingerprint does not record, so
	// the causes name it (the milestone review).
	// Both belong only to a playback with the replay's input, never to one WithoutInput (ReplayPlaybackOptions).
	//   GetReplayDivergenceCauses: the causes, which ReplayPlaybackResult::StopReason names for a checkpoint that differs
	//   unless ReplayPlaybackOptions::NameDivergenceCauses is false.
	//   GetReplayDivergenceHint: the causes and the remedy, the hint of input.replay's checkpoint and final-hash failures and
	//   the text test.run's Checkpoint@<tick> and FinalStateHash rows add to their messages.
	[[nodiscard]] std::string_view GetReplayDivergenceCauses();
	[[nodiscard]] std::string_view GetReplayDivergenceHint();

	// M19 (Docs/Decisions/0030-m19-contract.md decision 3, A-F29; ADR 0026 friction F29): the warning of an input check
	// (a playback WithoutInput with ContinuePastCheckpoint) whose run differed from the recording at checkpoints, so the
	// recording passes the guard, but reproduced its final state hash: the final hash proves only the end state, not the
	// play. Exactly: "'<replay>': its final state hash does not depend on its input: without its input events the run first
	// differed from the recording at checkpoint tick <checkpointTick>, then reached the recorded final state hash
	// <finalStateHash>, so only its checkpoints prove the play; end the recording while the played state is still in the
	// scene". input.record's Warnings, test.run's recording block and the games and determinism suites' input checks give
	// it word for word (the suites' Python spells the same text).
	[[nodiscard]] std::string MakeFinalHashIndependentWarning(std::string_view replay, uint64_t checkpointTick, std::string_view finalStateHash);
	// Whether an input check's `playback` is the one MakeFinalHashIndependentWarning describes: it continued past a
	// checkpoint that differed (FirstCheckpointFailure) to the final tick, stopped for nothing else, satisfied every
	// expectation and reproduced the recorded final state hash. input.record stop and test.run {record} both ask it.
	[[nodiscard]] bool IsFinalHashIndependent(const ReplayPlaybackResult& playback);

	// The adapter executes expectation.Script in the current play VM using ScriptEngine::ExecuteBytecode.
	// Re-resolve that VM for each call, especially after Scene.Load. No compiler, Automation or Testing dependency.
	class IReplayEvaluator
	{
	public:
		virtual ~IReplayEvaluator() = default;
		[[nodiscard]] virtual Result<Json> Evaluate(PlaySession& session, const ReplayBytecodeExpectation& expectation) = 0;
	};

	// A main-thread, compiler-free driver shared by input.replay and FeatureTest (including Dist). It does not own a
	// session, host clock, audio engine or lockstep client. The caller owns them and re-resolves the session each call.
	class ReplayPlayer
	{
	public:
		ReplayPlayer();
		~ReplayPlayer();
		ReplayPlayer(const ReplayPlayer&) = delete;
		ReplayPlayer& operator=(const ReplayPlayer&) = delete;

		// Session is fresh at tick 0 with the header's scene/parameters/seed/FixedHz; host validates scene identity and
		// suppresses live input before calling. Checks the entire event stream against the action map before queueing
		// anything (with options.WithoutInput too, which then queues none), stores immutable replay data and the session
		// serial. Does not step or evaluate a chunk. With the replay's input and a replay fingerprint, it also takes the
		// session's own fingerprint (ComputeReplayFingerprint(session.GetScene(), session.GetScriptSchemas(),
		// session.GetAssets()), decision 2), which ReplayPlaybackResult::Changes compares when a hash differs; an error taking
		// it does not fail Begin (the fingerprint only explains a difference): the playback goes on, and Changes names that
		// error if a hash differs. InvalidArgument for ContinuePastCheckpoint without StrictHash. M71 (decision 3G): a replay
		// whose header has a Game is refused (InvalidArgument, naming both) unless the session presents exactly that version,
		// label, development flag and engine version (PlaySession::GetGameVersion; the hosts start it with
		// PlayStartOptions::GameVersion), as a session in another start locale is.
		[[nodiscard]] Status Begin(AssetRef<ReplayData> replay, const PlaySession& session, const ReplayPlaybackOptions& options = {});
		// Runs at most one Tick (fixed + frame), then evaluates all expectations at the resulting completed-tick boundary,
		// then (StrictHash) compares the boundary's checkpoint, completing the playback as failed when it differs (see
		// ReplayPlaybackResult::CheckpointFailed), or with ContinuePastCheckpoint recording it and going on (decision 3).
		// Checks tick-0 expectations before the first Tick, including FinalTick=0.
		// Returns true when complete. A gameplay
		// quit request or a fatal stop (PlaySession::GetFatalError) that keeps the session from reaching FinalTick completes
		// the playback as failed (ReplayPlaybackResult::StopReason), never an outer error. Any other changed serial or
		// unexpected tick is Cancelled. Gameplay Scene.Load preserves serial and absolute tick. False predicates and
		// predicate errors are collected as outcomes; structurally invalid playback/session failure is an outer error.
		[[nodiscard]] Result<bool> Advance(PlaySession& session, IReplayEvaluator& evaluator);
		[[nodiscard]] Result<ReplayPlaybackResult> GetResult() const;
		// Idempotent; drops all unconsumed authored events and evaluator work. Already applied input stays at the paused
		// boundary's state; an applied Tap retains its generated next-tick Up. Explicit held buttons/axes remain until
		// subsequent input or input.inject releaseAll changes them. No future authored replay event enters PlayInput.
		// Caller separately pauses/releases its own time/input/audio lease; no session pointer is retained here.
		void Cancel();
	private:
		struct State;
		Scope<State> m_State{};
	};

}
