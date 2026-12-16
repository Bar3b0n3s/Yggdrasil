#pragma once

#include "Engine/Asset/IScriptDiagnosticsProvider.h"
#include "Engine/Asset/ScriptData.h"
#include "Engine/Core/Json/Json.h"
#include "Engine/Core/Random.h"
#include "Engine/Renderer/DebugDrawList.h"
#include "Engine/Scripting/ScriptApiRegistry.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Support/InMemoryAssetManager.h"
#include "Support/SceneTestFixture.h"

#include <nlohmann/json.hpp>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Engine {

	namespace Test {

		struct ScriptTestFixtureSpecification
		{
			uint64_t Seed = 17;
			ScriptingSettings Settings{};
			RunModes Mode = RunModes::Editor;
			bool TestMode = false;
			bool ReadOnly = false;
			IScriptTestHost* TestHost = nullptr; // borrowed, outlives the fixture's engine
			// Add a native observation function before Freeze. The built-in registrations are already present.
			std::function<Status(ScriptApiRegistry&)> ConfigureApi{};
			// Deterministic safety-clock injection (ScriptEngineSpecification); copied into the engine, captures outlive the
			// fixture. Script compilation's load-time VMs get ClockSeconds alone, their only clock when it is set.
			std::function<double()> ClockSeconds{};
			std::function<double()> CpuClockSeconds{};
			// M22 (Docs/Decisions/0033-m22-contract.md decision 11): the engine's locale (ScriptEngineSpecification::Locale).
			std::string Locale{};
		};

		// Real compiler/extraction, immutable memory assets, and one runtime engine. Host requests are observed rather
		// than serviced by an application loop. Tests of phase ordering, scene replacement, audio and physics use a
		// real PlaySession instead. All borrowed fixture services outlive the engine, which is destroyed first.
		class ScriptTestFixture final : public IScriptHost, public IScriptModuleReader
		{
		public:
			explicit ScriptTestFixture(const ScriptTestFixtureSpecification& specification = {});
			~ScriptTestFixture() override;
			ScriptTestFixture(const ScriptTestFixture&) = delete;
			ScriptTestFixture& operator=(const ScriptTestFixture&) = delete;

			// Source paths are Assets/... . A failed extraction is returned without replacing a published asset/schema.
			void SetSource(std::string path, std::string source);
			[[nodiscard]] Result<AssetRef<ScriptData>> CompileScript(AssetHandle handle, std::string_view path);
			[[nodiscard]] Result<AssetRef<ScriptData>> AddScript(AssetHandle handle, std::string path, std::string source);
			[[nodiscard]] Status Start();
			void Stop();
			[[nodiscard]] ScriptEngine* GetEngine() { return m_Engine.get(); }
			[[nodiscard]] ScriptApiRegistry& GetApi() { return m_Api; }
			[[nodiscard]] InMemoryAssetManager& GetAssetManager() { return m_Assets; }
			[[nodiscard]] Ref<const ScriptFieldSchemaSource> GetSchemaSnapshot() const { return m_Schemas; }
			// ScriptEngine::Evaluate over the fixture's engine; a failure in the VM is its caller's error (ADR 0038, friction
			// F01), which EvaluationFailure holds and Errors never receives.
			[[nodiscard]] Result<ScriptEvaluation> Evaluate(std::string_view source, std::optional<UUID> entity = std::nullopt);
			[[nodiscard]] Result<std::string> ReadModule(const VfsPath& path) override;

			[[nodiscard]] Scene& GetScene() override { return m_Scene.GetScene(); }
			[[nodiscard]] const TypeRegistry& GetTypes() const override;
			[[nodiscard]] AssetManager* GetAssets() override { return &m_Assets; }
			[[nodiscard]] const IFieldSchemaSource* GetFieldSchemas() const override { return m_Schemas.get(); }
			[[nodiscard]] PhysicsSystem* GetPhysics() override { return Physics; }
			[[nodiscard]] Physics2DSystem* GetPhysics2D() override { return Physics2D; }
			[[nodiscard]] AudioSystem* GetAudio() override { return Audio; }
			[[nodiscard]] DebugDrawList* GetDebugDraw() override { return &DebugDraw; }
			[[nodiscard]] Random& GetRandom() override { return m_Random; }
			[[nodiscard]] const InputState& GetInput() const override { return Input; }
			[[nodiscard]] ScriptFrameState GetFrameState() const override { return Frame; }
			[[nodiscard]] ScriptEnvironment GetEnvironment() const override { return Environment; }
			[[nodiscard]] uint64_t GetSceneGeneration() const override { return Generation; }
			[[nodiscard]] const Json& GetLoadParameters() const override { return Parameters; }
			[[nodiscard]] Result<ScriptActionState> GetAction(std::string_view name) const override;
			[[nodiscard]] Result<UUID> CreateEntity(std::string_view name, UUID parent) override;
			[[nodiscard]] Result<UUID> Instantiate(AssetHandle prefab, const std::optional<glm::vec3>& position,
				const std::optional<glm::quat>& rotation, UUID parent) override;
			void MarkTeleported(UUID entity) override;
			[[nodiscard]] Status SetTimeScale(double scale) override;
			// M35 (Docs/Decisions/0050-m35-pause-entity-state.md decision 1): with WorldPaused set, the host has a world and
			// records Time.PauseWorld's and Time.ResumeWorld's requests there (and WorldSounds); without it, the default, it
			// refuses them as a host without a world does (IScriptHost's defaults).
			[[nodiscard]] Status RequestWorldPause(bool paused, WorldPauseSounds sounds) override
			{
				if (!WorldPaused.has_value())
					return IScriptHost::RequestWorldPause(paused, sounds);
				WorldPaused = paused;
				WorldSounds = sounds;
				return {};
			}
			[[nodiscard]] bool IsWorldPaused() const override { return WorldPaused.value_or(false); }
			[[nodiscard]] Status SetCursorMode(CursorMode mode) override;
			[[nodiscard]] CursorMode GetCursorMode() const override { return Cursor; }
			[[nodiscard]] Status RequestSceneLoad(AssetHandle scene, Json parameters) override;
			[[nodiscard]] Status RequestSceneReload(std::optional<Json> parameters) override;
			[[nodiscard]] AssetHandle GetCurrentScene() const override { return CurrentScene; }
			void RequestQuit(int32_t exitCode) override { QuitCode = exitCode; }
			void RequestPause() override { PauseRequested = true; }
			void OnScriptError(const ScriptError& error, bool fatal) override;
			void OnExternalMutation(std::string_view reason) override;
			[[nodiscard]] bool IsReloadDeferred() const override { return ReloadDeferred; }
			[[nodiscard]] UiSystem* GetUi() override { return Ui; }
			// M30 (Docs/Decisions/0045-m30-navigation.md decision 11): the navigation the Navigation module queries.
			[[nodiscard]] NavigationWorld* GetNavigation() override { return Navigation; }
			// M38 (Docs/Decisions/0055-m38-runtime-locale.md decision 1): with SessionLocale set, the host has a session locale:
			// Loc.SetLocale's change is recorded there and set on the engine (ScriptEngine::SetLocale), as a play session's host
			// does; without it, the default, it refuses as a host without a session does (IScriptHost's default).
			[[nodiscard]] Status SetLocale(std::string_view locale) override
			{
				if (!SessionLocale.has_value())
					return IScriptHost::SetLocale(locale);
				SessionLocale = std::string(locale);
				if (m_Engine != nullptr)
					m_Engine->SetLocale(std::string(locale));
				return {};
			}
			// M40 (Docs/Decisions/0057-m40-music.md decision 5): the music the Audio module's music calls drive.
			[[nodiscard]] SessionMusic* GetMusic() override { return Music; }
			// M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3I): the occlusion model
			// Audio.GetPropagation and GetAudibility read (IScriptHost::GetAudioOcclusion).
			[[nodiscard]] const AudioOcclusionModel* GetAudioOcclusion() const override { return AudioOcclusion; }
			// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3C): fingerprints over GetScene() and
			// the optional physics systems, as a play session computes them (no native module); with Fingerprints false the
			// IScriptHost default, Unsupported, as in an edit evaluation.
			[[nodiscard]] Result<std::vector<uint64_t>> ComputeEntityFingerprints(std::span<const UUID> entities,
				const EntityFingerprintOptions& options) const override;

			ScriptFrameState Frame{};
			std::optional<bool> WorldPaused{};          // M35: the recorded world pause; nullopt for a host without a world
			std::optional<std::string> SessionLocale{}; // M38: the recorded session locale; nullopt for a host without one
			WorldPauseSounds WorldSounds = WorldPauseSounds::Pause;
			ScriptEnvironment Environment{ .IsEditor = true, .Platform = "Test", .Version = "1" };
			uint64_t Generation = 1;
			InputState Input{};
			DebugDrawList DebugDraw{};
			// Optional test services over GetScene(); callers stop the VM before destroying these borrowed systems.
			PhysicsSystem* Physics = nullptr;
			Physics2DSystem* Physics2D = nullptr; // M21
			AudioSystem* Audio = nullptr;
			// M22 (C22.2, Docs/Decisions/0033-m22-contract.md decision 28): the UI the Ui module reads (IScriptHost::GetUi); null
			// as in an edit evaluation.
			UiSystem* Ui = nullptr;
			// M30 (decision 11): the navigation the Navigation module queries (IScriptHost::GetNavigation); null as in an edit
			// evaluation, where every query finds nothing.
			NavigationWorld* Navigation = nullptr;
			// M40 (decision 5): the music Audio.PlayMusic, StopMusic, GetMusic and Test.GetMusic drive
			// (IScriptHost::GetMusic); null as in an edit evaluation, where they raise "audio is unavailable".
			SessionMusic* Music = nullptr;
			// M72: the occlusion model Audio.GetPropagation and GetAudibility read with Physics; null as in an edit evaluation,
			// where they raise "audio is unavailable".
			const AudioOcclusionModel* AudioOcclusion = nullptr;
			Json Parameters = Json::object();
			std::map<std::string, ScriptActionState> Actions{};
			CursorMode Cursor = CursorMode::Normal;
			uint32_t EntityLimit = 1000;
			bool ReloadDeferred = false;
			bool Fingerprints = true; // M71: false answers fingerprints as an edit evaluation does
			bool PauseRequested = false;
			std::optional<int32_t> QuitCode{};
			AssetHandle RequestedScene{};
			Json RequestedParameters{};
			// The last Evaluate's failure in the VM (ScriptEngine::Evaluate's `failure`); empty after one that succeeded.
			std::optional<ScriptError> EvaluationFailure{};
			// Scene.Reload requests (the last one's parameters; nullopt: keep the current ones) and what Scene.GetCurrent
			// returns.
			bool ReloadRequested = false;
			std::optional<Json> RequestedReloadParameters{};
			AssetHandle CurrentScene{};
			std::vector<ScriptError> Errors{};
			bool FatalError = false;
			std::vector<std::string> ExternalMutations{};
			std::vector<UUID> Teleported{};
			// Optional observer called first in CreateEntity and Instantiate with the request's name, while the requesting
			// script call is still running (for example to advance a test's injected safety clock). Captures outlive the
			// fixture's engine.
			std::function<void(std::string_view request)> OnHostRequest{};
		private:
			ScriptTestFixtureSpecification m_Specification{};
			SceneTestFixture m_Scene;
			ScriptApiRegistry m_Api{};
			InMemoryAssetManager m_Assets{};
			Random m_Random;
			std::map<std::string, std::string> m_Sources{};
			std::map<AssetHandle, AssetRef<ScriptData>> m_Scripts{};
			Ref<const ScriptFieldSchemaSource> m_Schemas{};
			Scope<ScriptEngine> m_Engine{};
		};

	}

}
