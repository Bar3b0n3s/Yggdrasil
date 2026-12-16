#include "EnginePCH.h"
#include "Engine/Automation/Methods/PlayMethods.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/StringTableData.h"
#include "Engine/Automation/Methods/AutomationMethodContext.h"
#include "Engine/Automation/Methods/Private/PlayMethodSupport.h"
#include "Engine/Automation/Methods/SharedMethodSupport.h"
#include "Engine/Automation/Protocol/MethodRegistry.h"
#include "Engine/Automation/Protocol/PendingOperation.h"
#include "Engine/Core/Assert.h"
#include "Engine/Core/EventLog.h"
#include "Engine/Platform/Input/InputState.h"
#include "Engine/Reflection/EnumInfo.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/EntityFingerprint.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scripting/ScriptCompiler.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Session/ReplayRecorder.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Engine {

	namespace {

		class PlayWaitForOperation final : public PendingOperation
		{
		public:
			PlayWaitForOperation(const PlaySession& session, ScriptCompilation compilation, uint32_t timeout)
				: m_Serial(session.GetSerial()), m_ExpectedTick(session.GetTick()), m_Timeout(timeout)
			{
				m_Predicate.Bytecode = std::move(compilation.Bytecode);
				m_Predicate.SourceMap = std::move(compilation.SourceMap);
			}

			[[nodiscard]] std::optional<Result<Json>> Poll(MethodContext& context) override
			{
				auto& host = static_cast<AutomationMethodContext&>(context);
				const auto start = host.GetWallClockTime();
				do
				{
					PlaySession* session = host.GetPlaySession();
					if (session == nullptr || session->GetSerial() != m_Serial || !session->IsStepping() || session->GetTick() != m_ExpectedTick)
					{
						Cancel(context);
						return MakeError(ErrorCode::Cancelled, "the play.waitFor session ended or its tick changed");
					}
					session->Tick();
					++m_Ran;
					++m_ExpectedTick;
					// Scene.Load can replace the VM at the end of Tick. Neither VM nor entity pointers cross that boundary.
					session = host.GetPlaySession();
					if (session == nullptr || session->GetSerial() != m_Serial || session->GetTick() != m_ExpectedTick)
					{
						Cancel(context);
						return MakeError(ErrorCode::Cancelled, "the play.waitFor session ended during its tick");
					}
					ScriptEngine* scripts = session->GetScripts();
					if (scripts == nullptr || scripts->IsStopped())
					{
						Cancel(context);
						return MakeError(ErrorCode::InvalidState, "play.waitFor requires a live Play VM");
					}
					const uint64_t before = scripts->GetErrors().GetCursor();
					Result<ScriptEvaluation> evaluated = scripts->ExecuteBytecode(m_Predicate);
					if (!evaluated)
					{
						const std::vector<ScriptError> errors = scripts->GetErrors().Read(before, 1000);
						if (!errors.empty())
							context.SetErrorData("scriptError", ScriptErrorToJson(errors.back()));
						Cancel(context);
						return std::unexpected(evaluated.error());
					}
					m_LastValue = std::move(evaluated->Value);
					const Json& value = m_LastValue.Get();
					const bool satisfied = !value.is_null() && (!value.is_boolean() || value == Json(true));
					if (satisfied || m_Ran == m_Timeout)
					{
						const PlayWaitForResult result{ .Satisfied = satisfied, .Tick = ToAutomationCounter(m_ExpectedTick), .Value = m_LastValue };
						Cancel(context);
						return context.SerializeResult(result);
					}
				} while (host.GetWallClockTime() - start < PlayStepFrameBudget);
				return std::nullopt;
			}

			void Cancel(MethodContext& context) override
			{
				if (m_Released)
					return;
				m_Released = true;
				PlaySession* session = static_cast<AutomationMethodContext&>(context).GetPlaySession();
				if (session != nullptr && session->GetSerial() == m_Serial)
				{
					session->SetStepping(false);
					session->SetExtractionEnabled(true);
				}
			}

			[[nodiscard]] std::string GetPhase() const override { return std::format("Play:waitFor {}/{}", m_Ran, m_Timeout); }
		private:
			uint64_t m_Serial = 0;
			uint64_t m_ExpectedTick = 0;
			uint32_t m_Timeout = 0;
			uint32_t m_Ran = 0;
			bool m_Released = false;
			ScriptData m_Predicate{};
			VariantValue m_LastValue{};
		};

		// play.step's operation (PlayMethods.h): ticks run from Poll, as many per frame as fit PlayStepFrameBudget on the
		// host's wall clock (AutomationMethodContext::GetWallClockTime).
		//
		// It holds no session pointer: every Poll and the Cancel resolve the host's session again and use it only when it is
		// the one the step started on: the same serial (PlaySession::GetSerial, which a host never repeats, unlike an
		// address a new session may reuse), still stepping and at the tick this step left it. A session that ended
		// meanwhile, or another that took its place, fails that test, so the step resolves with Cancelled.
		class PlayStepOperation final : public PendingOperation
		{
		public:
			PlayStepOperation(const PlaySession& session, uint32_t ticks, PlayStepRender render)
				: m_SessionSerial(session.GetSerial()), m_FirstTick(session.GetTick()), m_Ticks(ticks), m_Render(render), m_ExtractionsBefore(session.GetExtractionCount())
			{
			}

			[[nodiscard]] std::optional<Result<Json>> Poll(MethodContext& context) override
			{
				// The registry ran the handler on this host's AutomationMethodContext, and polls with the same context.
				auto& automation = static_cast<AutomationMethodContext&>(context);
				PlaySession* session = FindSession(automation);
				if (session == nullptr)
				{
					Cancel(context);
					return std::optional<Result<Json>>(std::unexpected(
						Error(ErrorCode::Cancelled, std::format("the play session ended after {} of {} ticks of this play.step", m_Ran, m_Ticks))));
				}

				++m_Frames;
				const std::chrono::steady_clock::time_point start = automation.GetWallClockTime();
				do
				{
					// render: "every" extracts every tick (one per frame), "last" only the call's last tick, "none" no tick.
					const bool last = m_Ran + 1 == m_Ticks;
					session->SetExtractionEnabled(m_Render == PlayStepRender::Every || (m_Render == PlayStepRender::Last && last));
					session->Tick();
					++m_Ran;
					session = FindSession(automation);
					if (session == nullptr)
					{
						Cancel(context);
						return MakeError(ErrorCode::Cancelled, "the play.step session ended or its tick changed during the step");
					}
				} while (m_Ran < m_Ticks && m_Render != PlayStepRender::Every && automation.GetWallClockTime() - start < PlayStepFrameBudget);

				if (m_Ran < m_Ticks)
					return std::nullopt;

				Release(*session);
				PlayStepResult result;
				result.Tick = ToAutomationCounter(session->GetTick());
				result.StateHash = Utils::FormatStateHash(session->ComputeStateHash());
				result.Ticks = m_Ticks;
				result.Frames = m_Frames;
				result.Rendered = ToAutomationCounter(session->GetExtractionCount() - m_ExtractionsBefore);
				return context.SerializeResult(result);
			}

			void Cancel(MethodContext& context) override
			{
				// The ticks already run stay (§13.2 "Disconnect"); the session is left as play.step found it otherwise.
				if (m_Released)
					return;
				PlaySession* session = static_cast<AutomationMethodContext&>(context).GetPlaySession();
				if (session != nullptr && session->GetSerial() == m_SessionSerial)
					Release(*session);
				else
					m_Released = true;
			}

			[[nodiscard]] std::string GetPhase() const override
			{
				return std::format("Play:step {}/{}", m_Ran, m_Ticks);
			}
		private:
			// The host's session when it is still the one this step runs on (see the class comment); nullptr otherwise.
			[[nodiscard]] PlaySession* FindSession(const AutomationMethodContext& context) const
			{
				PlaySession* session = context.GetPlaySession();
				if (m_Released || session == nullptr || session->GetSerial() != m_SessionSerial || !session->IsStepping() || session->GetTick() != m_FirstTick + m_Ran)
					return nullptr;
				return session;
			}

			// Ends the step's hold on `session`: the host's loop is throttled again and every frame phase extracts.
			void Release(PlaySession& session)
			{
				m_Released = true;
				session.SetStepping(false);
				session.SetExtractionEnabled(true);
			}
		private:
			uint64_t m_SessionSerial = 0; // PlaySession::GetSerial of the session the step started on
			uint64_t m_FirstTick = 0;
			uint32_t m_Ticks = 0;
			PlayStepRender m_Render = PlayStepRender::Last;
			uint64_t m_ExtractionsBefore = 0;
			uint32_t m_Ran = 0;
			uint32_t m_Frames = 0;
			bool m_Released = false;
		};

	}

	namespace Utils {

		// §11.1: a session a fatal script error stopped no longer advances; play.step and play.resume say so up front.
		static Status CheckNotStopped(const PlaySession& session)
		{
			const std::optional<ScriptError>& fatal = session.GetFatalError();
			if (!fatal.has_value())
				return {};
			return std::unexpected(Error(ErrorCode::InvalidState, std::format("a fatal {} script error stopped the play session at tick {}: {}", ScriptErrorKindToString(fatal->Kind), fatal->Tick, fatal->Message))
					.WithHint("play.state reports it as stopError; end the session with play.stop (or input.record/input.replay restart it)"));
		}

	}

	PlayRunState GetPlayRunState(const PlaySession* session)
	{
		if (session == nullptr)
			return PlayRunState::Edit;
		if (session->IsPaused())
			return PlayRunState::Paused;
		return session->GetMode() == PlayMode::Simulate ? PlayRunState::Simulate : PlayRunState::Play;
	}

	std::string_view PlayRunStateToString(PlayRunState state)
	{
		switch (state)
		{
			case PlayRunState::Edit:     return "Edit";
			case PlayRunState::Play:     return "Play";
			case PlayRunState::Simulate: return "Simulate";
			case PlayRunState::Paused:   return "Paused";
		}
		ENGINE_CORE_ASSERT(false, "unknown PlayRunState {}", std::to_underlying(state));
		return "Edit";
	}

	namespace Automation {

		PlayStateResult MakePlayStateResult(AutomationMethodContext& context)
		{
			PlayStateResult result;
			const PlaySession* session = context.GetPlaySession();
			if (session == nullptr)
				return result;

			result.Mode = session->GetMode();
			result.State = GetPlayRunState(session);
			result.Tick = ToAutomationCounter(session->GetTick());
			result.StateHash = Utils::FormatStateHash(session->ComputeStateHash());
			result.Lockstep = session->IsLockstep();
			if (result.Lockstep)
			{
				const ClientId owner = session->GetLockstepOwner();
				result.LockstepOwner = owner == NoClient ? std::string() : context.GetClientName(owner);
				result.OwnedByCaller = owner != NoClient && owner == context.GetRequest().Client;
			}
			result.TimeScale = static_cast<float>(session->GetTimeScale());
			result.Modified = session->IsModified();
			result.Recording = session->GetRecorder() != nullptr && session->GetRecorder()->IsRecording();
			if (const std::optional<ScriptError>& fatal = session->GetFatalError())
			{
				result.Stopped = true;
				result.StopError = VariantValue(ScriptErrorToJson(*fatal));
			}
			result.EntityCount = ToAutomationCounter(session->GetScene().GetEntityCount());
			result.MaxEntities = session->GetMaxEntities();
			result.Input = session->GetInput().GetSummary(InputPhase::Step);
			result.WorldPaused = session->IsWorldPaused();
			result.WorldSounds = session->GetWorldPauseSounds();
			result.WorldTick = ToAutomationCounter(session->GetWorldTick());
			result.Locale = std::string(session->GetLocale());
			// M50 (decision 3H): the anchors in canonical order.
			const Scene& scene = session->GetScene();
			const TypeRegistry& types = scene.GetTypeRegistry();
			const EnumInfo* states = types.FindEnum<SubSceneState>();
			std::vector<entt::entity> anchors;
			scene.CollectCanonical<SubSceneComponent>(anchors);
			for (const entt::entity handle : anchors)
			{
				const ConstEntity anchor(handle, &scene);
				const SubSceneComponent& subScene = anchor.GetComponent<SubSceneComponent>();
				PlaySubSceneSummary summary;
				summary.Anchor = anchor.GetUUID().ToString();
				summary.Path = scene.GetEntityPath(anchor);
				if (subScene.Scene.IsValid())
				{
					const AssetManager* assets = session->GetAssets();
					const std::string path = assets != nullptr ? assets->GetReferencePath(subScene.Scene.GetHandle()) : std::string();
					summary.Scene = path.empty() ? subScene.Scene.GetHandle().ToString() : path;
				}
				const EnumEntry* state = states != nullptr ? states->FindByValue(std::to_underlying(subScene.State)) : nullptr;
				summary.State = state != nullptr ? state->Name : std::string();
				summary.ActivationTick = subScene.ActivationTick;
				result.SubScenes.push_back(std::move(summary));
			}
			return result;
		}

		Result<PlayStateResult> PlayStart(AutomationMethodContext& context, const PlayStartParams& params)
		{
			if (context.HasParam("parameters") && !params.Parameters.Get().is_object())
				return std::unexpected(Utils::MakeParamError(ErrorCode::InvalidArgument, "/parameters", "parameters must be an object", {}));

			PlayStartOptions options;
			options.Mode = params.Mode;
			options.Lockstep = params.Lockstep;
			options.LockstepOwner = params.Lockstep ? context.GetRequest().Client : NoClient;
			options.Seed = context.HasParam("seed") ? std::optional<uint64_t>(params.Seed) : std::nullopt;
			options.ScenePath = params.Scene;
			options.Paused = params.Paused;
			options.TimeScale = params.TimeScale;
			options.Parameters = params.Parameters;
			options.PauseOnError = context.HasParam("pauseOnError") ? std::optional<bool>(params.PauseOnError) : std::nullopt;
			// M38 (Docs/Decisions/0055-m38-runtime-locale.md decision 7): absent, the project's; "" the empty locale.
			if (context.HasParam("locale"))
			{
				if (!params.Locale.empty() && !IsLocaleTag(params.Locale))
				{
					return std::unexpected(Utils::MakeParamError(ErrorCode::InvalidArgument, "/locale",
						std::format("'{}' is not a locale: the empty locale or a tag of 1 to {} ASCII letters, digits and '-' starting with a letter, such as de or ar", params.Locale, MaxStringTableLocaleBytes), {}));
				}
				options.Locale = params.Locale;
			}
			ENGINE_TRY(context.StartPlay(options));
			return MakePlayStateResult(context);
		}

		Result<PlayStopResult> PlayStop(AutomationMethodContext& context, const NoParams& /*params*/)
		{
			ENGINE_TRY_ASSIGN(PlaySession * session, Utils::RequirePlaySession(context));
			ENGINE_TRY(Utils::CheckLockstepOwner(context, *session));
			const PlayStopResult result{ .Tick = ToAutomationCounter(session->GetTick()), .StateHash = Utils::FormatStateHash(session->ComputeStateHash()) };
			ENGINE_TRY(context.StopPlay());
			return result;
		}

		Result<PlayStateResult> PlayPause(AutomationMethodContext& context, const NoParams& /*params*/)
		{
			ENGINE_TRY_ASSIGN(PlaySession * session, Utils::RequirePlaySession(context));
			ENGINE_TRY(Utils::CheckLockstepOwner(context, *session));
			const PlayRunState before = GetPlayRunState(session);
			// The owner's pause leaves lockstep, as its disconnect does (§13.2): the session then waits for play.resume or
			// play.step like any paused session. Paused first, so its voices pause before the audio engine's time goes back
			// to the device (PlaySession "Audio").
			session->SetPaused(true);
			session->SetLockstep(false);
			if (GetPlayRunState(session) != before)
				context.GetEventLog().Append(Utils::MakePlayStateChangedEvent(session));
			return MakePlayStateResult(context);
		}

		Result<PlayStateResult> PlayResume(AutomationMethodContext& context, const NoParams& /*params*/)
		{
			ENGINE_TRY_ASSIGN(PlaySession * session, Utils::RequirePlaySession(context));
			ENGINE_TRY(Utils::CheckLockstepOwner(context, *session));
			if (session->IsLockstep())
			{
				return std::unexpected(Error(ErrorCode::InvalidState, "lockstep sessions advance only through play.step")
						.WithHint("step it with play.step, or leave lockstep with play.pause first"));
			}
			if (session->IsStepping())
			{
				return std::unexpected(
					Error(ErrorCode::InvalidState, "a play.step is running on the paused session").WithHint("resume once its play.step has finished"));
			}
			ENGINE_TRY(Utils::CheckNotStopped(*session));
			const bool wasPaused = session->IsPaused();
			session->SetPaused(false);
			if (wasPaused)
				context.GetEventLog().Append(Utils::MakePlayStateChangedEvent(session));
			return MakePlayStateResult(context);
		}

		Result<Scope<PendingOperation>> PlayStep(AutomationMethodContext& context, const PlayStepParams& params)
		{
			ENGINE_TRY_ASSIGN(PlaySession * session, Utils::RequirePlaySession(context));
			ENGINE_TRY(Utils::CheckLockstepOwner(context, *session));
			if (!session->IsLockstep() && !session->IsPaused())
			{
				return std::unexpected(Error(ErrorCode::InvalidState, "the play session is running: play.step needs a paused session or lockstep")
						.WithHint("pause first with play.pause, or start with play.start {lockstep: true}"));
			}
			if (session->IsStepping())
			{
				return std::unexpected(
					Error(ErrorCode::InvalidState, "a play.step is already running on this play session").WithHint("wait for it to finish, then step again"));
			}
			ENGINE_TRY(Utils::CheckNotStopped(*session));
			if (params.Ticks < 1 || params.Ticks > MaxPlayStepTicks)
			{
				return std::unexpected(Utils::MakeParamError(ErrorCode::InvalidArgument, "/ticks",
					std::format("ticks must be 1 to {} (got {})", MaxPlayStepTicks, params.Ticks), "split a longer run into several play.step calls"));
			}

			// The events are stamped from the first tick this call runs, and all are checked before any is queued.
			PlayInput& input = session->GetInput();
			std::vector<PlayInputEvent> events;
			events.reserve(params.Input.size());
			for (size_t index = 0; index < params.Input.size(); ++index)
			{
				const InputEventParams& event = params.Input[index];
				if (event.Tick >= params.Ticks)
				{
					return std::unexpected(Utils::MakeParamError(ErrorCode::InvalidArgument, std::format("/input/{}/tick", index),
						std::format("tick offset {} lies outside this play.step's {} ticks", event.Tick, params.Ticks),
						std::format("give an offset from 0 to {}", params.Ticks - 1)));
				}
				ENGINE_TRY_ASSIGN(PlayInputEvent converted, MakePlayInputEvent(context, event, std::format("/input/{}", index), input.GetActions()));
				events.push_back(std::move(converted));
			}
			const uint64_t first = session->GetTick();
			for (size_t index = 0; index < events.size(); ++index)
				ENGINE_TRY(input.Queue(first + params.Input[index].Tick, events[index]));

			session->SetStepping(true);
			return Scope<PendingOperation>(CreateScope<PlayStepOperation>(*session, params.Ticks, params.Render));
		}

		// M71: `error` of PlaySession::ComputeEntityFingerprints located in play.state's params: "/Include/<i>" and
		// "/Exclude/<i>" below /fingerprints/include and /fingerprints/exclude, "/<index>..." below /fingerprints/entities;
		// InvalidArgument (a bad option) stays InvalidArgument (InvalidParams), its issues and suggestions kept.
		static Error LocateFingerprintError(const Error& error)
		{
			const auto relocate = [](std::string_view pointer) -> std::string
			{
				if (pointer.starts_with("/Include"))
					return "/fingerprints/include" + std::string(pointer.substr(8));
				if (pointer.starts_with("/Exclude"))
					return "/fingerprints/exclude" + std::string(pointer.substr(8));
				return "/fingerprints/entities" + std::string(pointer);
			};
			const std::string pointer = relocate(error.GetLocation().JsonPointer.value_or(std::string()));
			std::vector<ErrorIssue> issues = error.GetIssues();
			for (ErrorIssue& issue : issues)
				issue.JsonPointer = relocate(issue.JsonPointer);
			if (issues.empty())
				issues.push_back(ErrorIssue{ .JsonPointer = pointer, .Message = error.GetMessageText(), .Hint = error.GetHint(), .Suggestions = {} });
			ErrorLocation location;
			location.JsonPointer = pointer;
			location.Entity = error.GetLocation().Entity;
			return Error(error.GetCode(), error.GetMessageText()).WithHint(error.GetHint()).WithLocation(std::move(location)).WithIssues(std::move(issues));
		}

		Result<PlayStateResult> PlayState(AutomationMethodContext& context, const PlayStateParams& params)
		{
			PlayStateResult result = MakePlayStateResult(context);
			if (!context.HasParam("fingerprints"))
				return result;
			const PlaySession* session = context.GetPlaySession();
			if (session == nullptr)
			{
				return std::unexpected(Utils::MakeParamError(ErrorCode::InvalidState, "/fingerprints",
					"play.state's fingerprints read a play session, and none is running", "start one with play.start"));
			}
			const PlayStateFingerprintsRequest& request = params.Fingerprints;
			if (request.Entities.size() > MaxFingerprintEntities)
			{
				return std::unexpected(Utils::MakeParamError(ErrorCode::InvalidArgument, "/fingerprints/entities",
					std::format("{} entities requested; at most {} are fingerprinted in one call", request.Entities.size(), MaxFingerprintEntities)));
			}
			EntityFingerprintOptions options;
			options.Subtree = request.Subtree;
			options.Members = request.Members;
			options.Exclude = request.Exclude;
			const std::optional<JsonReader> fingerprints = JsonReader(context.GetParams()).FindMember("fingerprints");
			if (fingerprints.has_value() && fingerprints->FindMember("include").has_value())
				options.Include = request.Include;
			if (request.Body == "Full")
				options.Body = FingerprintBody::Full;
			else if (request.Body == "Pose")
				options.Body = FingerprintBody::Pose;
			else if (request.Body == "None")
				options.Body = FingerprintBody::None;
			else
			{
				return std::unexpected(Utils::MakeParamError(ErrorCode::InvalidArgument, "/fingerprints/body",
					std::format("unknown body '{}': expected Full, Pose or None", request.Body)));
			}
			Scene& scene = context.GetPlaySession()->GetScene();
			std::vector<UUID> ids;
			ids.reserve(request.Entities.size());
			for (size_t index = 0; index < request.Entities.size(); ++index)
			{
				ENGINE_TRY_ASSIGN(const Entity entity,
					context.ResolveEntity(scene, request.Entities[index], JsonReader::AppendPointer("/fingerprints/entities", index)));
				ids.push_back(entity.GetUUID());
			}
			const Result<std::vector<uint64_t>> computed = session->ComputeEntityFingerprints(ids, options);
			if (!computed)
				return std::unexpected(LocateFingerprintError(computed.error()));
			result.Fingerprints.reserve(ids.size());
			for (size_t index = 0; index < ids.size(); ++index)
			{
				result.Fingerprints.push_back(PlayStateFingerprint{ .Entity = ids[index].ToString(),
					.Path = scene.GetEntityPath(scene.FindEntityByID(ids[index])),
					.Fingerprint = FormatEntityFingerprint((*computed)[index]) });
			}
			return result;
		}

		Result<Scope<PendingOperation>> PlayWaitFor(AutomationMethodContext& context, const PlayWaitForParams& params)
		{
			ENGINE_TRY_ASSIGN(PlaySession * session, Utils::RequirePlaySession(context));
			ENGINE_TRY(Utils::CheckLockstepOwner(context, *session));
			if (session->IsStepping() || (!session->IsLockstep() && !session->IsPaused()))
				return MakeError(ErrorCode::InvalidState, "play.waitFor needs an idle paused or lockstep session");
			if (session->GetMode() != PlayMode::Play || session->GetScripts() == nullptr || session->GetScripts()->IsStopped())
				return MakeError(ErrorCode::InvalidState, "play.waitFor requires a live Play VM");
			if (params.TimeoutTicks < 1 || params.TimeoutTicks > MaxPlayStepTicks)
				return std::unexpected(Utils::MakeParamError(ErrorCode::InvalidArgument, "/timeoutTicks", "timeoutTicks is outside the supported range", {}));
			ENGINE_TRY_ASSIGN(ScriptCompilation compiled, ScriptCompiler::Compile({ .Source = params.Until, .Mode = ScriptCompileMode::ExpressionOrChunk, .ChunkName = "=play.waitFor", .JsonPointer = "/until" }));
			auto operation = CreateScope<PlayWaitForOperation>(*session, std::move(compiled), params.TimeoutTicks);
			session->SetStepping(true);
			return Scope<PendingOperation>(std::move(operation));
		}

		Result<PlayStateResult> PlaySetTimeScale(AutomationMethodContext& context, const PlaySetTimeScaleParams& params)
		{
			ENGINE_TRY_ASSIGN(PlaySession * session, Utils::RequirePlaySession(context));
			ENGINE_TRY(Utils::CheckLockstepOwner(context, *session));
			const Status scaled = session->SetTimeScale(static_cast<double>(params.Scale));
			if (!scaled)
				return std::unexpected(Utils::MakeParamError(ErrorCode::InvalidArgument, "/scale", scaled.error().GetMessageText(), scaled.error().GetHint()));
			return MakePlayStateResult(context);
		}

		Result<PlayStateResult> PlaySetWorldPaused(AutomationMethodContext& context, const PlaySetWorldPausedParams& params)
		{
			ENGINE_TRY_ASSIGN(PlaySession * session, Utils::RequirePlaySession(context));
			ENGINE_TRY(Utils::CheckLockstepOwner(context, *session));
			// M35 (Docs/Decisions/0050-m35-pause-entity-state.md decision 5): a recording or a replay reproduces its world
			// pauses from its scripts, so automation sets none while one records or plays.
			if (session->GetRecorder() != nullptr && session->GetRecorder()->IsRecording())
			{
				return std::unexpected(Error(ErrorCode::InvalidState, "an input recording is active, and a recording reproduces its world pauses from its scripts")
						.WithHint("pause the world from the game's scripts (Time.PauseWorld), or stop the recording first"));
			}
			if (session->IsStepping())
			{
				return std::unexpected(Error(ErrorCode::InvalidState, "a play.step, play.waitFor or replay is advancing the session")
						.WithHint("set the world pause between them, or from the game's scripts (Time.PauseWorld)"));
			}
			ENGINE_TRY(session->RequestWorldPause(params.Paused, params.Sounds));
			return MakePlayStateResult(context);
		}

	}

	void RegisterPlayMethodTypes(TypeRegistry& registry)
	{
		const FieldMeta timeScaleMeta{ .Min = 0.0, .Max = PlaySession::MaxTimeScale };

		registry.Enum<PlayMode>("PlayMode", "How a play session runs (§5.6).")
			.Entry(PlayMode::Play, "Play", "The game as it ships: scripts and audio run.")
			.Entry(PlayMode::Simulate, "Simulate", "Play without scripts and audio, viewed through the editor camera.");

		registry.Enum<PlayRunState>("PlayRunState", "The play state, in the vocabulary of _meta.playState.")
			.Entry(PlayRunState::Edit, "Edit", "No play session (the editor edits its scene).")
			.Entry(PlayRunState::Play, "Play", "A running Play session.")
			.Entry(PlayRunState::Simulate, "Simulate", "A running Simulate session.")
			.Entry(PlayRunState::Paused, "Paused", "A paused session of either mode.");

		// M35 (decision 5). The script API registers the same vocabulary for Time.PauseWorld (Scripting/Bindings/Time.cpp).
		registry.Enum<WorldPauseSounds>("WorldPauseSounds", "What a world pause does to the world's playing voices, those of every group but Music and Ui (the Sfx and Ambience groups'); the Music and Ui groups' play on either way.")
			.Entry(WorldPauseSounds::Pause, "Pause", "The world's voices (every group's but Music and Ui) pause until the world resumes.")
			.Entry(WorldPauseSounds::Finish, "Finish", "The voices play on to their end.");

		registry.Enum<PlayStepRender>("PlayStepRender", "Which ticks of a play.step extract the play scene's game view (its primary camera) for rendering.")
			.Entry(PlayStepRender::Every, "Every", "Every tick, one tick per frame.")
			.Entry(PlayStepRender::Last, "Last", "Only the last tick; the ticks before it run as fast as the frame budget allows.")
			.Entry(PlayStepRender::None, "None", "No tick.");

		registry.Struct<PlayStartParams>("PlayStartParams", "The params of play.start (§13.5).")
			.Field("mode", &PlayStartParams::Mode, "Play (the default) or Simulate.")
			.Field("lockstep", &PlayStartParams::Lockstep, "Advance only through this client's play.step calls (§13.6).")
			.Field("seed", &PlayStartParams::Seed, "The session seed; absent: the project's Simulation.Seed xor the scene's Seed.")
			.Field("scene", &PlayStartParams::Scene, "A project scene to play, such as \"Assets/Scenes/Level2.scene\"; absent: the open scene.")
			.Field("parameters", &PlayStartParams::Parameters, "Object returned by Scene.GetLoadParameters; absent means an empty object.")
			.Field("paused", &PlayStartParams::Paused, "Start paused at tick 0.")
			.Field("timeScale", &PlayStartParams::TimeScale, "The time scale, 0 to 100 (1 is real time).", timeScaleMeta)
			.Field("pauseOnError", &PlayStartParams::PauseOnError, "Pause on a script error; absent inherits project settings.")
			.Field("locale", &PlayStartParams::Locale,
				"The locale the session starts in, such as de or ar, which Loc.Get reads until a script calls Loc.SetLocale; \"\" the empty locale "
				"(every string table's fallback); absent: the project's Localization.Locale. Check a language's texts with ui.tree {target: \"Play\"} "
				"without editing the project.");

		// M50 (decision 3H).
		registry.Struct<PlaySubSceneSummary>("PlaySubSceneSummary", "One SubScene anchor of the play scene and where its island is.")
			.Field("anchor", &PlaySubSceneSummary::Anchor, "The anchor's id (16 lowercase hex digits).")
			.Field("path", &PlaySubSceneSummary::Path, "The anchor's entity path; the island's entities are below it (/Landfall/Harbour/Beacon).")
			.Field("scene", &PlaySubSceneSummary::Scene, "The island's scene asset by its path; empty when the anchor names none.")
			.Field("state", &PlaySubSceneSummary::State, "Unloaded, Preparing, Loaded, Unloading or Failed (SubScene.State).")
			.Field("activationTick", &PlaySubSceneSummary::ActivationTick,
				"The world tick the pending or last load places, or placed, the island at (SubScene.ActivationTick).");

		registry.Struct<PlayStateFingerprintsRequest>("PlayStateFingerprintsRequest",
					"play.state's fingerprints request (M71): the entities and the options of their fingerprints (Entity:GetFingerprint's).")
			.Field("entities", &PlayStateFingerprintsRequest::Entities,
				std::format("The entities, each by path or 16-hex id (§13.4), in the order the answer lists them; at most {}.", MaxFingerprintEntities))
			.Field("subtree", &PlayStateFingerprintsRequest::Subtree, "Fingerprint each entity's subtree (the entity and its descendants) rather than the entity alone.")
			.Field("include", &PlayStateFingerprintsRequest::Include,
				std::format("Only these components, by registry name (at most {}); absent: every component, unknown preserved ones included.",
					MaxFingerprintComponentNames))
			.Field("exclude", &PlayStateFingerprintsRequest::Exclude, std::format("These components left out, by registry name (at most {}).", MaxFingerprintComponentNames))
			.Field("members", &PlayStateFingerprintsRequest::Members, "Hold each entity's name, parent, active flag and tags (default true).")
			.Field("body", &PlayStateFingerprintsRequest::Body,
				"The physics state held, a FingerprintBody name: Full (every byte but the entity's id), Pose (positions and rotations) or None.");
		registry.Struct<PlayStateParams>("PlayStateParams", "The params of play.state (M71).")
			.Field("fingerprints", &PlayStateParams::Fingerprints,
				"Named entities whose fingerprints the result lists (fingerprints), as gameplay reads them with Entity:GetFingerprint; refused in "
				"Edit. Absent: none.");
		registry.Struct<PlayStateFingerprint>("PlayStateFingerprint", "One requested entity's fingerprint (M71).")
			.Field("entity", &PlayStateFingerprint::Entity, "The entity's id (16 lowercase hex digits).")
			.Field("path", &PlayStateFingerprint::Path, "The entity's path.")
			.Field("fingerprint", &PlayStateFingerprint::Fingerprint, "Its fingerprint, 16 lowercase hex digits (Entity:GetFingerprint's).");

		registry.Struct<PlayStateResult>("PlayStateResult", "A play session's state (play.state, and the result of play.start, pause, resume and setTimeScale).")
			.Field("state", &PlayStateResult::State, "Edit, Play, Simulate or Paused (as _meta.playState).")
			.Field("mode", &PlayStateResult::Mode, "Play or Simulate; tells them apart while Paused.")
			.Field("tick", &PlayStateResult::Tick, "The next tick: the ticks run so far.")
			.Field("stateHash", &PlayStateResult::StateHash, "The state hash (16 lowercase hex digits); empty in Edit. It covers the simulated world (every entity with its serialized components, the tick, the session's Random state, the id draws and every body's physics state), never script tables, audio or input.")
			.Field("lockstep", &PlayStateResult::Lockstep, "Ticks advance only through the owner's play.step.")
			.Field("lockstepOwner", &PlayStateResult::LockstepOwner, "The name of the client that owns lockstep; empty without lockstep.")
			.Field("ownedByCaller", &PlayStateResult::OwnedByCaller, "The requesting client owns lockstep.")
			.Field("timeScale", &PlayStateResult::TimeScale, "The time scale (1 is real time).")
			.Field("modified", &PlayStateResult::Modified, "A script or an asset reloaded during play (§7.5); a material's reload, which only changes what is drawn, does not count.")
			.Field("recording", &PlayStateResult::Recording, "An input recording is active.")
			.Field("stopped", &PlayStateResult::Stopped, "A fatal script error (such as a second memory-limit breach) stopped the session: ticks no longer advance.")
			.Field("stopError", &PlayStateResult::StopError, "The script error that stopped the session (§11.7 form, as scriptError error data); null while it runs.")
			.Field("entityCount", &PlayStateResult::EntityCount, "The entities of the play scene.")
			.Field("maxEntities", &PlayStateResult::MaxEntities, "The project's entity cap of a session (Simulation.MaxEntities).")
			.Field("input", &PlayStateResult::Input, "The game input as the last tick's step view saw it.")
			.Field("worldPaused", &PlayStateResult::WorldPaused, "The world pause the next tick runs with (Time.PauseWorld, play.setWorldPaused): the world's physics, animation, particles and native systems hold and only behaviours that run while the world is paused update, while the session, its input and UI run on. Not the run state's Paused.")
			.Field("worldSounds", &PlayStateResult::WorldSounds, "The world pause's choice for the world's voices: Pause or Finish.")
			.Field("worldTick", &PlayStateResult::WorldTick, "The world's clock: the ticks the world ran (tick less the ticks the world pause held), what Time.GetTick reads.")
			.Field("locale", &PlayStateResult::Locale, "The session's locale, which Loc.Get reads: the one it started in (play.start's locale, the project's Localization.Locale) or the last Loc.SetLocale's; empty in Edit and for the empty locale.")
			.Field("subScenes", &PlayStateResult::SubScenes, "The play scene's SubScene anchors in canonical order, each with its island's scene, state and activation tick; empty in Edit.")
			.Field("fingerprints", &PlayStateResult::Fingerprints,
				"play.state {fingerprints}'s entities with their fingerprints, in request order; empty without the parameter and in the results of "
				"play.start, pause, resume and setTimeScale.");

		registry.Struct<PlayStopResult>("PlayStopResult", "Where a stopped play session ended.")
			.Field("tick", &PlayStopResult::Tick, "The ticks the session ran.")
			.Field("stateHash", &PlayStopResult::StateHash, "Its final state hash (16 lowercase hex digits).");

		registry.Struct<PlayStepParams>("PlayStepParams", "The params of play.step (§13.6).")
			.Field("ticks", &PlayStepParams::Ticks, "The ticks to run (required), each a fixed step and a frame phase.",
				{ .Min = 1.0, .Max = static_cast<double>(MaxPlayStepTicks) })
			.Field("input", &PlayStepParams::Input, "Input events, each with a tick offset from the first tick this call runs (below ticks).")
			.Field("render", &PlayStepParams::Render,
				"Which ticks extract the play scene's game view (its primary camera) for rendering: every, last (the default) or none. The Runtime "
				"renders that view; an editor renders only its displayed viewport panels, once per frame (a headless editor: the Scene view).");

		registry.Struct<PlayStepResult>("PlayStepResult", "Where a play.step left the session.")
			.Field("tick", &PlayStepResult::Tick, "The session's tick after the call.")
			.Field("stateHash", &PlayStepResult::StateHash, "The state hash after the call (16 lowercase hex digits): the simulated world only (entities and their serialized components, the tick, Random, id draws, physics), never script tables, audio or input.")
			.Field("ticks", &PlayStepResult::Ticks, "The ticks this call ran.")
			.Field("frames", &PlayStepResult::Frames, "The host frames it spanned (ticks per frame fit a 50 ms budget).")
			.Field("rendered", &PlayStepResult::Rendered, "The game-view extractions during the call (the ticks render selected).");

		registry.Struct<PlaySetTimeScaleParams>("PlaySetTimeScaleParams", "The params of play.setTimeScale.")
			.Field("scale", &PlaySetTimeScaleParams::Scale, "The time scale, 0 to 100 (required; 1 is real time).", timeScaleMeta);
		registry.Struct<PlaySetWorldPausedParams>("PlaySetWorldPausedParams", "The params of play.setWorldPaused.")
			.Field("paused", &PlaySetWorldPausedParams::Paused, "Pause (true) or resume (false) the world from the next tick on (required).")
			.Field("sounds", &PlaySetWorldPausedParams::Sounds, "A pause's choice for the world's voices, those of every group but Music and Ui (the Sfx and Ambience groups'): Pause (the default) or Finish; the Music and Ui groups' play on either way.");
		registry.Struct<PlayWaitForParams>("PlayWaitForParams", "Advance until a Luau predicate becomes truthy.")
			.Field("until", &PlayWaitForParams::Until, "Expression or chunk evaluated after every tick in the live VM. Its value must be JSON: one that is not, a vector, Color or Quat included (only script.eval returns those as arrays), ends the wait with its Script error.")
			.Field("timeoutTicks", &PlayWaitForParams::TimeoutTicks, "Maximum ticks to advance.", { .Min = 1.0, .Max = static_cast<double>(MaxPlayStepTicks) });
		registry.Struct<PlayWaitForResult>("PlayWaitForResult", "The final predicate value and tick.")
			.Field("satisfied", &PlayWaitForResult::Satisfied, "The predicate returned a Lua-truthy value.")
			.Field("tick", &PlayWaitForResult::Tick, "Completed simulation ticks.")
			.Field("value", &PlayWaitForResult::Value, "Last predicate value, including false or null on timeout.");
	}

	void RegisterPlayMethods(MethodRegistry& methods, bool includeEditorMethods)
	{
		methods.AddPending<AutomationMethodContext, PlayWaitForParams, PlayWaitForResult>(
			{ .Name = "play.waitFor", .Description = "Advances a paused or lockstep Play session until the predicate is truthy or timeoutTicks is reached.", .RequiredParams = { "until", "timeoutTicks" }, .ExposeAsTool = true, .AvailableInRuntime = true, .TimeoutSeconds = 600, .Examples = { { .Description = "Wait for tick 60.", .Params = Json{ { "until", "Time.GetTick() >= 60" }, { "timeoutTicks", 600 } } } } },
			&Automation::PlayWaitFor);
		Json startExample = Json::object();
		startExample["lockstep"] = true;
		startExample["seed"] = 42;
		Json stepExample = Json::object();
		stepExample["ticks"] = 600;
		stepExample["render"] = "last";
		Json stepInputExample = Json::object();
		Json tap = Json::object();
		tap["tick"] = 0;
		tap["type"] = "action";
		tap["name"] = "Jump";
		tap["state"] = "tap";
		stepInputExample["ticks"] = 60;
		stepInputExample["input"] = Json::array({ tap });
		Json scaleExample = Json::object();
		scaleExample["scale"] = 0.5;

		if (includeEditorMethods)
		{
			methods.Add(
				{
					.Name = "play.start",
					.Description = "Starts a play session of the open scene (or of scene) through the serializer copy; with lockstep, ticks advance "
								   "only through this client's play.step. The editor refreshes the project's assets first, as input.record does, so a "
								   "scene file written since the last refresh plays with its scene asset. Returns the session's state.",
					.ExposeAsTool = true,
					.Examples = { { .Description = "Play in lockstep with seed 42.", .Params = startExample } },
				},
				&Automation::PlayStart);

			methods.Add(
				{
					.Name = "play.stop",
					.Description = "Stops the play session; the edit scene was never touched. Returns the final tick and state hash.",
					.ExposeAsTool = true,
					.Examples = { { .Description = "Stop playing.", .Params = Json::object() } },
				},
				&Automation::PlayStop);
		}

		methods.Add(
			{
				.Name = "play.pause",
				.Description = "Pauses the play session; the lockstep owner's pause also leaves lockstep. Returns the session's state.",
				.AvailableInRuntime = true,
				.Examples = { { .Description = "Pause.", .Params = Json::object() } },
			},
			&Automation::PlayPause);

		methods.Add(
			{
				.Name = "play.resume",
				.Description = "Resumes a paused session that is not in lockstep. Returns the session's state.",
				.AvailableInRuntime = true,
				.Examples = { { .Description = "Resume.", .Params = Json::object() } },
			},
			&Automation::PlayResume);

		methods.AddPending<AutomationMethodContext, PlayStepParams, PlayStepResult>(
			{
				.Name = "play.step",
				.Description = "Runs ticks (fixed step + frame phase each) of a lockstep or paused session, as many per frame as fit 50 ms, with "
							   "optional tick-stamped input. Returns the tick, the state hash, and the frames and renders it took.",
				.RequiredParams = { "ticks" },
				.ExposeAsTool = true,
				.AvailableInRuntime = true,
				.TimeoutSeconds = 600,
				.Examples = { { .Description = "Fast-forward 10 s at 60 Hz and render the last tick.", .Params = stepExample },
					{ .Description = "Tap Jump on the first of 60 ticks.", .Params = stepInputExample } },
			},
			&Automation::PlayStep);

		methods.Add(
			{
				.Name = "play.state",
				.Description = "The play state (Edit without a session), with the tick, the state hash, lockstep and the input the last tick saw, "
							   "and with fingerprints the named entities' fingerprints (a play session only).",
				.AvailableInRuntime = true,
				.Examples = { { .Description = "Read the play state.", .Params = Json::object() } },
			},
			&Automation::PlayState);

		methods.Add(
			{
				.Name = "play.setTimeScale",
				.Description = "Sets the time scale of the play session (0 to 100, 1 is real time). Returns the session's state.",
				.RequiredParams = { "scale" },
				.AvailableInRuntime = true,
				.Examples = { { .Description = "Half speed.", .Params = scaleExample } },
			},
			&Automation::PlaySetTimeScale);

		// M35 (decision 5): the world pause, beside the run state's play.pause.
		Json worldPauseExample = Json::object();
		worldPauseExample["paused"] = true;
		worldPauseExample["sounds"] = "Pause";
		methods.Add(
			{
				.Name = "play.setWorldPaused",
				.Description = "Pauses or resumes the play session's world from its next tick on, as Time.PauseWorld and Time.ResumeWorld do: the world's physics, animation, particles and native systems hold, bodies keep their velocities, and only behaviours whose class sets RunsWhileWorldPaused update, while ticks, input, the UI and its callbacks run on. Not play.pause, which stops every tick. Refused while an input recording is active or a play.step, play.waitFor or replay advances the session. Returns the session's state.",
				.RequiredParams = { "paused" },
				.AvailableInRuntime = true,
				.Examples = { { .Description = "Pause the world, holding its sounds.", .Params = worldPauseExample } },
			},
			&Automation::PlaySetWorldPaused);
	}

}
