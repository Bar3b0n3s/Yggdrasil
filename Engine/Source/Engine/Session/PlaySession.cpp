#include "EnginePCH.h"
#include "Engine/Session/PlaySession.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/DocumentData.h"
#include "Engine/Asset/NavMeshData.h"
#include "Engine/Asset/StringTableData.h"
#include "Engine/Audio/AudioEngine.h"
#include "Engine/Core/Assert.h"
#include "Engine/Core/FixedStepScheduler.h"
#include "Engine/Core/Hash.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Log.h"
#include "Engine/Core/Profiler.h"
#include "Engine/Core/VersionText.h"
#include "Engine/Native/NativeComponents.h"
#include "Engine/Native/NativeModule.h"
#include "Engine/Navigation/NavigationWorld.h"
#include "Engine/Platform/GamepadRumble.h"
#include "Engine/Platform/Input/InputActionMap.h"
#include "Engine/Platform/Input/InputState.h"
#include "Engine/Platform/ProcessHeap.h"
#include "Engine/Reflection/FuzzySuggest.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Scene/AnimationSystem.h"
#include "Engine/Scene/AudioPropagation.h"
#include "Engine/Scene/AudioSystem.h"
#include "Engine/Scene/Components/BoxCollider2DComponent.h"
#include "Engine/Scene/Components/CircleCollider2DComponent.h"
#include "Engine/Scene/Components/PolygonCollider2DComponent.h"
#include "Engine/Scene/Components/RigidBody2DComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Components/TilemapColliderComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/EntityFingerprint.h"
#include "Engine/Scene/LoadReport.h"
#include "Engine/Scene/NavigationValidation.h"
#include "Engine/Scene/ParticleSystem.h"
#include "Engine/Scene/Physics2DSystem.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/PrefabAsset.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scene/SessionMusic.h"
#include "Engine/Scene/SpriteAnimationSystem.h"
#include "Engine/Scene/SubScenes.h"
#include "Engine/Scene/TransformSystem.h"
#include "Engine/Scene/UiExtraction.h"
#include "Engine/Scene/UiInteraction.h"
#include "Engine/Scene/UiSystem.h"
#include "Engine/Scripting/RegisterBindings.h"
#include "Engine/Scripting/ScriptApiRegistry.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Scripting/ScriptProxy.h"
#include "Engine/Session/NativeWorld.h"
#include "Engine/Session/NavigationAgents.h"
#include "Engine/Session/PhotoAlbum.h"
#include "Engine/Session/ReplayRecorder.h"
#include "Engine/Session/SaveDataStore.h"
#include "Engine/Session/SessionStatistics.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace Engine {

	namespace {

		// The world matrix an entity had at the end of the last fixed step or frame phase: what the frame phase and
		// ExtractView compare the current one with to find transforms written outside the fixed steps (§5.2). Runtime-only
		// and private to the session: never registered, so the serializer, the state hash and the change tracker never see
		// it.
		struct SessionReferenceTransform
		{
			glm::mat4 Matrix = glm::mat4(1.0f);
		};

		// The entity was effectively disabled (HierarchyDisabledTag) at the last interpolation snapshot, so becoming enabled
		// before the next one tags it (§5.2: "entities created or enabled since the last step" are not interpolated).
		struct SessionDisabledAtSnapshotTag
		{
		};

		// Sets a flag of the session's state for its lifetime and clears it on every exit path.
		class ScopedFlag
		{
		public:
			explicit ScopedFlag(bool& flag)
				: m_Flag(flag)
			{
				m_Flag = true;
			}
			~ScopedFlag() { m_Flag = false; }

			ScopedFlag(const ScopedFlag&) = delete;
			ScopedFlag& operator=(const ScopedFlag&) = delete;
		private:
			bool& m_Flag; // a documented back-reference to the state's flag, which outlives the scope
		};

		// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3D): applies, when its scope ends, the MarkModified that the
		// fixed step deferred (`pending`), after the step's own flags are cleared, on every exit path.
		class DeferredModification
		{
		public:
			DeferredModification(PlaySession& session, bool& pending)
				: m_Session(session), m_Pending(pending)
			{
			}
			~DeferredModification()
			{
				if (std::exchange(m_Pending, false))
					m_Session.MarkModified();
			}

			DeferredModification(const DeferredModification&) = delete;
			DeferredModification& operator=(const DeferredModification&) = delete;
		private:
			PlaySession& m_Session; // documented back-references to the session and its state's flag, which outlive the scope
			bool& m_Pending;
		};

	}

	namespace Utils {

		// InvalidArgument naming the specification member `member` that fails its rule.
		static std::unexpected<Error> MakeSpecificationError(std::string_view member, std::string message)
		{
			return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("{}: {}", member, message))
					.WithHint("check the project's settings (project.getSettings)"));
		}

		// The checks of PlaySession::Create on the specification (see there).
		static Status ValidateSpecification(const PlaySessionSpecification& specification)
		{
			if (specification.Registry == nullptr)
				return MakeSpecificationError("Registry", "a play session needs the context's type registry");
			if (!specification.Parameters.IsNull() && !specification.Parameters.Get().is_object())
				return MakeSpecificationError("Parameters", "scene parameters must be a JSON object");
			if (!specification.SaveData.IsNull())
			{
				SaveDataStore seeded;
				if (const Status valid = seeded.Replace(specification.SaveData.Get()); !valid)
					return MakeSpecificationError("SaveData", valid.error().GetMessageText());
			}
			const SimulationSettings& simulation = specification.Project.Simulation;
			if (simulation.FixedHz < 1 || simulation.FixedHz > FrameLoopConfig::MaxFixedHz)
			{
				return MakeSpecificationError("Project.Simulation.FixedHz",
					std::format("the fixed rate must be 1 to {} Hz (got {})", FrameLoopConfig::MaxFixedHz, simulation.FixedHz));
			}
			if (simulation.MaxStepsPerFrame < 1)
				return MakeSpecificationError("Project.Simulation.MaxStepsPerFrame", "a frame must be allowed at least 1 step (got 0)");
			if (simulation.MaxEntities < 1)
				return MakeSpecificationError("Project.Simulation.MaxEntities", "a play session must hold at least 1 entity (got 0)");
			// M38 (Docs/Decisions/0055-m38-runtime-locale.md decision 3): the locale the session starts in.
			if (const std::string& locale = specification.Project.Localization.Locale; !locale.empty() && !IsLocaleTag(locale))
				return MakeSpecificationError("Project.Localization.Locale", std::format("the start locale must be empty or a locale tag (got '{}')", locale));
			// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3H): the game's version, which
			// Application.GetGameVersion reads in its three parts (the project loader's rule, Core/VersionText.h).
			if (const std::string& version = specification.Project.Export.Version; !ParseVersionTriple(version).has_value())
			{
				return MakeSpecificationError("Project.Export.Version",
					std::format("the game's version must be three decimal parts of at most 65535 without signs or leading zeros (got '{}')", version));
			}
			// M71 (decision 3G): a replay's pinned game version, as its header's reader checks it.
			if (specification.GameVersion.has_value())
			{
				if (!ParseVersionTriple(specification.GameVersion->Version).has_value())
				{
					return MakeSpecificationError("GameVersion.Version",
						std::format("the game's version must be three decimal parts of at most 65535 without signs or leading zeros (got '{}')", specification.GameVersion->Version));
				}
				if (!IsBuildLabel(specification.GameVersion->Label))
				{
					return MakeSpecificationError("GameVersion.Label",
						std::format("a build label is empty or 1 to {} ASCII letters, digits, '-' and '.' (got '{}')", MaxBuildLabelBytes, specification.GameVersion->Label));
				}
			}
			if (specification.ViewWidth < 1 || specification.ViewHeight < 1)
			{
				return MakeSpecificationError("ViewWidth, ViewHeight",
					std::format("the game view must be at least 1 x 1 pixels (got {} x {})", specification.ViewWidth, specification.ViewHeight));
			}
			return {};
		}

		// M19 (Docs/Decisions/0030-m19-contract.md decision 27): the start of a Play session with a native module makes the
		// scene's native components canonical against it. Its errors (a value its type rejects) fail the start like a strict
		// load's, each one an issue naming its entity; its warnings (an unregistered component, a migrated field) are logged.
		static Status CanonicalizeNativeScene(Scene& scene, const NativeModuleTypes& types)
		{
			Result<NativeSceneReport> report = CanonicalizeNativeComponents(scene, &types, false);
			if (!report)
				return std::unexpected(std::move(report).error().WithContext("while starting the play session"));
			std::vector<ErrorIssue> issues;
			for (const LoadDiagnostic& diagnostic : report->Diagnostics)
			{
				if (diagnostic.Severity != DiagnosticSeverity::Error)
				{
					ENGINE_CORE_WARN("Native component of the entity {} at {} ({}): {}", diagnostic.Entity, diagnostic.JsonPointer, diagnostic.Code, diagnostic.Message);
					continue;
				}
				issues.push_back({ .JsonPointer = diagnostic.JsonPointer,
					.Message = std::format("entity {}: {} ({})", diagnostic.Entity, diagnostic.Message, diagnostic.Code),
					.Hint = {},
					.Suggestions = {} });
			}
			if (issues.empty())
				return {};
			return std::unexpected(Error(ErrorCode::Validation, std::format("{} native component value(s) of the scene are invalid", issues.size()))
					.WithIssues(std::move(issues))
					.WithHint("fix the values (native.setComponents) or the module's types, then play again")
					.WithContext("while starting the play session"));
		}

		// The entity cap's error (§5.7).
		static std::unexpected<Error> MakeEntityLimitError(uint32_t limit, size_t count, size_t additional)
		{
			return std::unexpected(Error(ErrorCode::InvalidState,
				std::format("entity limit {} reached: the play session holds {} entities and {} more were asked for", limit, count, additional))
					.WithHint("raise the project setting Simulation.MaxEntities, or destroy entities first"));
		}

		// The session's physics (M11, PlaySession::GetPhysics): the project's PhysicsSettings, its FixedHz and the session's
		// asset manager, over the session's runtime scene.
		static PhysicsSystemSpecification MakePhysicsSpecification(const PlaySessionSpecification& specification, Scene& scene)
		{
			const PhysicsSettings& physics = specification.Project.Physics;
			PhysicsSystemSpecification result;
			result.RuntimeScene = &scene;
			result.Gravity = physics.Gravity;
			result.Layers = physics.Layers;
			result.Collisions = physics.Collisions;
			result.FixedHz = specification.Project.Simulation.FixedHz;
			result.Assets = specification.Assets;
			return result;
		}

		// M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3G): the session's occlusion model, from
		// Project.Audio.Occlusion with its layer names resolved to the indices of Project.Physics.Layers (an empty Layers: every
		// layer; a name Physics.Layers does not declare is dropped, which project.validate reports as
		// AUDIO_OCCLUSION_UNKNOWN_LAYER).
		static AudioOcclusionModel MakeAudioOcclusionModel(const ProjectSettings& project)
		{
			const AudioOcclusionSettings& occlusion = project.Audio.Occlusion;
			const std::vector<std::string>& layers = project.Physics.Layers;
			const auto findLayer = [&layers](const std::string& name) -> std::optional<uint32_t>
			{
				const auto found = std::find(layers.begin(), layers.end(), name);
				if (found == layers.end() || static_cast<size_t>(found - layers.begin()) >= MaxPhysicsLayers)
					return std::nullopt;
				return static_cast<uint32_t>(found - layers.begin());
			};
			const auto toMaterial = [](const AudioMaterialSettings& material)
			{
				return AudioMaterial{ .Transmission = material.Transmission, .LowPass = material.LowPass };
			};

			AudioOcclusionModel model;
			model.Enabled = occlusion.Enabled;
			if (!occlusion.Layers.empty())
			{
				model.LayerMask = 0;
				for (const std::string& name : occlusion.Layers)
				{
					if (const std::optional<uint32_t> index = findLayer(name))
						model.LayerMask |= PhysicsLayerMask{ 1 } << *index;
				}
			}
			for (const auto& [name, material] : occlusion.LayerMaterials)
			{
				if (const std::optional<uint32_t> index = findLayer(name))
					model.LayerMaterials[*index] = toMaterial(material);
			}
			model.Default = toMaterial(occlusion.Default);
			model.Diffraction = toMaterial(occlusion.Diffraction);
			model.MaxDistance = occlusion.MaxDistance;
			model.MaxPortals = occlusion.MaxPortals;
			return model;
		}

		// The session's 2D physics (M21, Docs/Decisions/0032-m21-contract.md decision 10): Project.Physics2D's gravity, the
		// project's physics layers and collisions (shared with the 3D world), its FixedHz and the session's asset manager (the
		// TilemapColliders' tilemaps, C21.2's decision 25), over the session's runtime scene.
		static Physics2DSystemSpecification MakePhysics2DSpecification(const PlaySessionSpecification& specification, Scene& scene)
		{
			const PhysicsSettings& physics = specification.Project.Physics;
			Physics2DSystemSpecification result;
			result.RuntimeScene = &scene;
			result.Gravity = specification.Project.Physics2D.Gravity;
			result.Layers = physics.Layers;
			result.Collisions = physics.Collisions;
			result.FixedHz = specification.Project.Simulation.FixedHz;
			result.Assets = specification.Assets;
			return result;
		}

		// M30 (Docs/Decisions/0045-m30-navigation.md decision 11): the navigation of `scene` (PlaySession::GetNavigation), null
		// without a navigation mesh to build it from; a mesh that does not load or build is logged once, as a warning.
		static Scope<NavigationWorld> CreateSceneNavigation(const Scene& scene, AssetManager* assets)
		{
			const AssetHandle handle = FindSceneNavMesh(scene);
			if (assets == nullptr || !handle.IsValid())
				return nullptr;
			const Result<AssetRef<Asset>> loaded = assets->Load(handle);
			const AssetRef<NavMeshData> mesh = loaded.has_value() ? AssetCast<NavMeshData>(*loaded) : nullptr;
			if (mesh == nullptr)
			{
				ENGINE_CORE_WARN("The navigation mesh {} does not load ({}): every navigation query of the scene finds nothing", handle.ToString(),
					loaded.has_value() ? "not a NavMesh" : loaded.error().ToString());
				return nullptr;
			}
			Result<Scope<NavigationWorld>> world = NavigationWorld::Create(*mesh);
			if (!world.has_value())
			{
				ENGINE_CORE_WARN("The navigation mesh {} does not build ({}): every navigation query of the scene finds nothing", handle.ToString(),
					world.error().ToString());
				return nullptr;
			}
			return std::move(*world);
		}

		// Whether `scene` holds a 2D physics component (EnTT storage sizes): the Physics2DPreStep transform update is needed
		// only then (decision 10).
		static bool HoldsPhysics2DComponents(const Scene& scene)
		{
			const entt::registry& registry = scene.GetRegistry();
			const auto holds = [&registry]<typename Component>()
			{
				const auto* storage = registry.storage<Component>();
				return storage != nullptr && !storage->empty();
			};
			return holds.template operator()<RigidBody2DComponent>() || holds.template operator()<BoxCollider2DComponent>()
				|| holds.template operator()<CircleCollider2DComponent>() || holds.template operator()<PolygonCollider2DComponent>()
				|| holds.template operator()<TilemapColliderComponent>();
		}

		// The entity cap's error for a scene that holds more entities than a session may (§5.7), with the start's context.
		static std::unexpected<Error> MakeSceneOverLimitError(uint32_t limit, size_t count)
		{
			return std::unexpected(Error(ErrorCode::InvalidState, std::format("entity limit {} reached: the scene to play holds {} entities", limit, count))
					.WithHint("raise the project setting Simulation.MaxEntities, or play a smaller scene")
					.WithContext("while starting the play session"));
		}

		// M22 (C22.2, Docs/Decisions/0033-m22-contract.md decision 30): one command of the project's Ui settings and the
		// controls its list names, keys and gamepad buttons only, parsed when the session starts.
		struct UiCommandControls
		{
			UiNavigation Command = UiNavigation::None; // Next stands for Previous too: Next with a Shift key down
			std::vector<InputBinding::Control> Controls{};
		};

		// Submit, Cancel, Up, Down, Left, Right and Next, in UiSettings' order.
		constexpr size_t UiCommandCount = 7;
		using UiCommandBindings = std::array<UiCommandControls, UiCommandCount>;

		// Parses every list of the Ui settings (InputBinding::Parse), whether Navigation is on or not: a name that does not
		// parse, or names a mouse control or a gamepad axis, is a Validation issue at /Ui/<list>/<index>, as an action's
		// binding is at /Input/Actions.
		static Result<UiCommandBindings> ResolveUiCommands(const UiSettings& ui)
		{
			const std::array<std::pair<std::string_view, const std::vector<std::string>*>, UiCommandCount> lists = {
				std::pair{ std::string_view("Submit"), &ui.Submit }, std::pair{ std::string_view("Cancel"), &ui.Cancel },
				std::pair{ std::string_view("Up"), &ui.Up }, std::pair{ std::string_view("Down"), &ui.Down },
				std::pair{ std::string_view("Left"), &ui.Left }, std::pair{ std::string_view("Right"), &ui.Right },
				std::pair{ std::string_view("Next"), &ui.Next }
			};
			constexpr std::array<UiNavigation, UiCommandCount> Commands = { UiNavigation::Submit, UiNavigation::Cancel, UiNavigation::Up,
				UiNavigation::Down, UiNavigation::Left, UiNavigation::Right, UiNavigation::Next };
			constexpr std::string_view KeysAndButtons = "UI navigation takes keys and gamepad buttons, such as 'Key.Enter' or 'Gamepad.South'";
			UiCommandBindings bindings{};
			std::vector<ErrorIssue> issues;
			for (size_t list = 0; list < lists.size(); ++list)
			{
				const auto& [name, controls] = lists[list];
				bindings[list].Command = Commands[list];
				for (size_t index = 0; index < controls->size(); ++index)
				{
					const std::string& control = (*controls)[index];
					std::string pointer = std::format("/Ui/{}/{}", name, index);
					Result<InputBinding> binding = InputBinding::Parse(control);
					if (!binding)
					{
						issues.push_back({ .JsonPointer = std::move(pointer),
							.Message = binding.error().GetMessageText(),
							.Hint = binding.error().GetHint(),
							.Suggestions = {} });
						continue;
					}
					if (std::holds_alternative<MouseButton>(binding->Target) || std::holds_alternative<GamepadAxis>(binding->Target))
					{
						issues.push_back({ .JsonPointer = std::move(pointer),
							.Message = std::format("'{}' names a {}: Ui.{} lists keys and gamepad buttons only", control,
								std::holds_alternative<MouseButton>(binding->Target) ? "mouse button" : "gamepad axis", name),
							.Hint = std::string(KeysAndButtons),
							.Suggestions = {} });
						continue;
					}
					bindings[list].Controls.push_back(binding->Target);
				}
			}
			if (issues.empty())
				return bindings;
			Error error(ErrorCode::Validation,
				std::format("{} problem{} in the Ui settings' navigation bindings", issues.size(), issues.size() == 1 ? "" : "s"));
			ErrorLocation location;
			location.JsonPointer = "/Ui";
			return std::unexpected(std::move(error)
					.WithHint("fix the bindings in the project's Ui settings (project.setSettings), then play again")
					.WithLocation(std::move(location))
					.WithIssues(std::move(issues))
					.WithContext("while starting the play session"));
		}

		// Whether `control` (a key, or a gamepad button on any connected gamepad) was pressed in the step view.
		static bool WasUiControlPressed(const InputState& devices, const InputBinding::Control& control)
		{
			if (const Key* key = std::get_if<Key>(&control))
				return devices.WasKeyPressed(InputPhase::Step, *key);
			if (const GamepadButton* button = std::get_if<GamepadButton>(&control))
			{
				for (uint32_t gamepad = 0; gamepad < MaxGamepads; ++gamepad)
				{
					if (devices.IsGamepadConnected(InputPhase::Step, gamepad) && devices.WasGamepadButtonPressed(InputPhase::Step, gamepad, *button))
						return true;
				}
			}
			return false;
		}

		// M22 (C22.3, Docs/Decisions/0033-m22-contract.md decision 47): the text input's editing keys pressed in the step
		// view, fixed keys that no setting rebinds.
		static UiTextKeys GetUiTextKeys(const InputState& devices)
		{
			constexpr std::array<std::pair<Key, UiTextKeys>, 8> Keys = { std::pair{ Key::Backspace, UiTextKeys::Backspace },
				std::pair{ Key::Delete, UiTextKeys::Delete }, std::pair{ Key::Left, UiTextKeys::Left }, std::pair{ Key::Right, UiTextKeys::Right },
				std::pair{ Key::Home, UiTextKeys::Home }, std::pair{ Key::End, UiTextKeys::End }, std::pair{ Key::Enter, UiTextKeys::Enter },
				std::pair{ Key::KeypadEnter, UiTextKeys::Enter } };
			UiTextKeys keys = UiTextKeys::None;
			for (const auto& [key, flag] : Keys)
			{
				if (devices.WasKeyPressed(InputPhase::Step, key))
					keys |= flag;
			}
			return keys;
		}

		// The milestone review (decision 47): whether `control` is a key a focused text input edits with (GetUiTextKeys' keys
		// but Enter, whose Submit keeps its meaning), whose Cancel, Next or Previous binding a focused text input ignores.
		static bool IsUiTextEditingControl(const InputBinding::Control& control)
		{
			const Key* key = std::get_if<Key>(&control);
			return key != nullptr
				&& (*key == Key::Backspace || *key == Key::Delete || *key == Key::Left || *key == Key::Right || *key == Key::Home || *key == Key::End);
		}

	}

	struct PlaySession::State final : IScriptHost
	{
		explicit State(PlaySession& session)
			: Session(session)
		{
		}

		PlaySession& Session; // owning session, outlives every hosted VM and subsystem
		// The specification's back-references and settings.
		const TypeRegistry* Registry = nullptr;
		AssetManager* Assets = nullptr;
		IPlaySessionObserver* Observer = nullptr;
		JobSystem* Jobs = nullptr; // M65: the island preparations' jobs (null: inline)
		PlayMode Mode = PlayMode::Play;
		uint64_t Seed = 0;
		uint64_t Serial = 0;
		ProjectSettings Project;
		// M72: the occlusion model of Project (MakeAudioOcclusionModel), the same for the session's life.
		AudioOcclusionModel AudioOcclusion{};
		double FixedDelta = 1.0 / 60.0;
		// The session's deterministic UUIDs and random stream (§4.8, §4.12), declared before the scene that refers to the
		// generator, so the scene is destroyed first.
		UUIDGenerator IdGenerator = UUIDGenerator::CreateDeterministic(0);
		Random Stream{ 0 };
		Scope<Scene> RuntimeScene;
		// The scene's physics (M11), declared after the scene it refers to, so it is destroyed first.
		Scope<PhysicsSystem> Physics;
		// The scene's 2D physics (M21, Docs/Decisions/0032-m21-contract.md decision 10), likewise.
		Scope<Physics2DSystem> Physics2D{};
		// The scene's sprite animation (M21, decisions 5 and 10), likewise: the SpriteAnimation phase's system, null in a
		// session without an asset manager (CreateSpriteAnimation).
		Scope<SpriteAnimationSystem> SpriteAnimation{};
		// The scene's navigation (M30, Docs/Decisions/0045-m30-navigation.md decision 11), likewise; null without a mesh.
		Scope<NavigationWorld> Navigation{};
		// M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3C): the specification's open island documents
		// (SubSceneDocuments, which the systems read through a pointer), the current scene's sub-scenes and the pending
		// transition's, and the events whose callbacks the next start flush delivers: the start islands' of a session's or a
		// transition's startup, and the tick's SubScenes phase's.
		std::map<AssetHandle, Ref<const Json>> SubSceneDocuments{};
		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3A): the island-asset owner record the sub-scene
		// systems join: the specification's SubSceneOwners (the host's), or OwnSubSceneOwners for a session without one;
		// declared before the systems, so it outlives them.
		SubSceneAssetOwners OwnSubSceneOwners{};
		SubSceneAssetOwners* SubSceneOwners = &OwnSubSceneOwners;
		Scope<SubSceneSystem> SubScenes{};
		Scope<SubSceneSystem> PendingSubScenes{};
		std::vector<SubSceneEvent> SubSceneEvents{};
		std::vector<SubSceneEvent> PendingSubSceneEvents{};
		// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3G): the assets ReleaseStreamedAssets released, and an island
		// unloaded since its last call (the shape cache prunes then).
		uint64_t ReleasedAssets = 0;
		bool ShapesUnloaded = false;
		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3B): the session's photo album, kept across scene transitions,
		// and the presentation images it resolved for the last view extracted (the game view's or ExtractView's), which the
		// extraction request borrows.
		Scope<PhotoAlbum> Photos{};
		UiPresentationImages ShownPhotos{};
		PlayInput Input;
		uint64_t Tick = 0;       // the next tick
		uint64_t FrameIndex = 0; // frame phases run so far
		// FrameIndex during the previous fixed step (none before the first): still FrameIndex at the next step when no frame
		// phase ran in between, as when a grouping clock runs several steps in one frame (FeatureTestRunner).
		std::optional<uint64_t> PreviousStepFrame{};
		// The scene's revision at the session's last TransformSystem::Update: a different revision means a transform may
		// have been written since (automation at the safe point), so the world matrices are refreshed before they are read.
		uint64_t TransformRevision = 0;
		// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3): the runtime scene's world-change list
		// (Scene::OpenWorldChangeList), and the entities whose world matrix changed since the last interpolation snapshot and
		// since the references were last recorded (repeats allowed). `...All` stands for every entity: a new scene, or a list
		// that overflowed.
		uint32_t WorldChanges = 0;
		std::vector<entt::entity> SnapshotChanges;
		std::vector<entt::entity> ReferenceChanges;
		bool SnapshotChangesAll = true;
		bool ReferenceChangesAll = true;
		// The structure revision when SessionDisabledAtSnapshotTag was last recorded (none for a new scene).
		std::optional<uint64_t> DisabledSnapshotStructure{};
		// M43: the tick counters (PlaySession::GetLastTickWork): the scene's counters at the start of the last fixed step,
		// whether a frame phase has closed that tick's window, and the last closed window.
		uint64_t TickWorkTransformsStart = 0;
		uint64_t TickWorkVisitsStart = 0;
		uint64_t TickWorkRebuildsStart = 0;
		bool TickWorkOpen = false;
		PlaySessionTickWork LastTickWork{};
		// Run state.
		bool Paused = false;
		bool Lockstep = false;
		ClientId LockstepOwner = NoClient;
		double TimeScale = 1.0;
		bool Stepping = false;
		bool Modified = false;
		// M65 (decision 3D): a MarkModified during a fixed step or a frame phase (a reload's publication that a sub-scene wait
		// drained), applied when it ends, so nothing the wait runs touches the session inside its tick.
		bool ModifiedPending = false;
		bool Activated = false;
		// The game view.
		uint32_t ViewWidth = 1;
		uint32_t ViewHeight = 1;
		bool ExtractionEnabled = true;
		RenderSnapshot LastExtraction{};
		uint64_t ExtractionCount = 0;
		bool ExtractionErrorLogged = false;
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3B): the game view's last render origin, which its
		// next extraction keeps while the camera stays within reach of it (RenderExtractionRequest::PreviousOrigin): presentation
		// state outside the state hash, reset with the scene.
		std::optional<glm::dvec3> GameViewOrigin{};
		// GetViewAlpha: the last frame phase's alpha, and whether it ran through Tick().
		float LastFrameAlpha = 1.0f;
		bool LastFrameFromTick = false;
		// M12 audio (see "Audio" in PlaySession.h). Audio is the context's engine (a documented back-reference; null in
		// Simulate mode and without an engine) and SceneAudio the session's AudioSystem, declared after the scene so it is
		// destroyed first and releases its voices while the scene exists. TestRunAudioTime is
		// PlaySessionSpecification::OwnsAudioTime; AudioTimeOwned whether the session holds the engine's simulation time, and
		// AudioTick the tick up to which the engine has pulled frames since. AudioHeld keeps the voices paused from Create to
		// the first AudioUpdate phase, so nothing plays before the host has applied its paused and lockstep state.
		AudioEngine* Audio = nullptr;
		Scope<AudioSystem> SceneAudio;
		bool TestRunAudioTime = false;
		bool AudioTimeOwned = false;
		uint64_t AudioTick = 0;
		bool AudioHeld = false;
		// M40 (Docs/Decisions/0057-m40-music.md decision 5): the session's music, made by Activate in Play mode (with or
		// without an engine) and kept across scene transitions; MusicHeld keeps its voices paused from Activate to the first
		// AudioUpdate, as AudioHeld does the scene's, but a scene transition never sets it.
		Scope<SessionMusic> Music;
		bool MusicHeld = false;
		// M19: the native module's runtime (NativeWorld.h), in Play with PlaySessionSpecification::Native; null otherwise.
		Scope<NativeWorld> Native{};
		// M71: the module's component registry names, in registration order, for fingerprint filters
		// (ComputeEntityFingerprints); kept from the start, so a call copies none (the W71.2 review).
		std::vector<std::string> NativeComponentNames{};
		// M22 (C22.1, Docs/Decisions/0033-m22-contract.md decision 3): the UiLayout and FrameUiLayout phases' layouts, and
		// (C22.2, decisions 24 and 30) the UiInput phase's interaction state, with the Ui settings' commands it reads.
		UiSystem Ui{};
		// M28 (decision 8): the session's save data, which a scene replacement keeps, and why the host's store could not be read.
		SaveDataStore SaveData{};
		std::optional<std::string> SaveDataLoadError{};
		// M63 (Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3C): why the player's bindings, or an action in them,
		// were not applied at the start (the specification's InputBindingsLoadError and Prepare's dropped actions).
		std::optional<std::string> InputBindingsLoadError{};
		// M63 (decision 3G): each gamepad's rumble request, which ends at EndTick (the session's tick when it was made plus its
		// ticks, so a request made in a fixed step counts that step), and the pads whose motors the session set running
		// through its host (a live session's). Presentation: outside the state hash, never read by the simulation.
		struct RumbleRequest
		{
			float Low = 0.0f;
			float High = 0.0f;
			uint64_t EndTick = 0;
		};
		std::array<std::optional<RumbleRequest>, MaxGamepads> Rumble{};
		std::array<bool, MaxGamepads> RumbleDriven{};
		Utils::UiCommandBindings UiCommands{};
		// M23 (Docs/Decisions/0034-m23-contract.md decision 29): the scene's animation (GetAnimation), created after the physics
		// systems and replaced with them at a scene transition; never null once the session is created.
		Scope<AnimationSystem> Animation{};
		// M26 (Docs/Decisions/0037-m26-contract.md decision 6): the Particles phase's system (GetParticles), created with the
		// session and kept across a scene transition (its states are the scene's runtime components); never null once the
		// session is created.
		Scope<ParticleSystem> Particles{};
		Scope<ScriptApiRegistry> OwnedApi{};
		ScriptApiRegistry* Api = nullptr;
		Ref<const ScriptFieldSchemaSource> Schemas{};
		Scope<ReplayRecorder> Recorder{};
		Scope<ScriptEngine> Scripts{};
		ScriptErrorStream Errors{};
		ScriptFrameState ScriptFrame{};
		ScriptEnvironment Environment{};
		RunModes ScriptRunMode = RunModes::Editor;
		bool TestMode = false;
		IPlaySessionTestHook* TestHook = nullptr;
		IScriptTestHost* TestHost = nullptr;
		IPlaySessionHost* Host = nullptr;
		uint64_t SceneGeneration = 1;
		Json Parameters = Json::object();
		std::optional<int32_t> QuitRequest{};
		bool FatalStop = false;
		std::optional<ScriptError> FatalError{}; // set with FatalStop (GetFatalError)
		std::optional<ScriptError> FirstError{}; // the session's first published script error (GetFirstScriptError)
		bool ReplacingScene = false;
		DebugDrawList DebugDraw{};
		Scope<Scene> PendingScene{};
		Json PendingParameters = Json::object();
		// M20 (Scene.Reload, Scene.GetCurrent; Docs/Decisions/0031-m20-contract.md decision 5): the document the current
		// scene started from (the session's start document until a Scene.Load, then the loaded asset's document as it was
		// then; shared and immutable), the scene asset it came from (PlaySessionSpecification::SceneAsset, then the asset
		// Scene.Load named) and its path for load diagnostics (empty for the start document, as at the session's start);
		// then the same of the pending transition, which Scene.Reload takes from the current scene.
		Ref<const Json> CurrentDocument{};
		AssetHandle CurrentSceneAsset{};
		std::string CurrentSourcePath{};
		bool CurrentIsStartDocument = true; // CurrentDocument is the session's start document (no Scene.Load since)
		Ref<const Json> PendingDocument{};
		AssetHandle PendingSceneAsset{};
		std::string PendingSourcePath{};
		bool PendingIsReload = false; // the pending transition is a Scene.Reload, not a Scene.Load
		// ADR 0038 decision 15: whose tick a pending transition belongs to. FixedStep: requested in a fixed step (or a startup
		// request whose tick has run), so the frame runs no further step and applies it at its end; Startup: requested by a
		// scene's startup callbacks, waiting for the next tick; Frame: requested in the frame phase or between frames,
		// applied at that frame's end.
		enum class TransitionOrigin : uint8_t
		{
			Frame,
			FixedStep,
			Startup
		};
		TransitionOrigin PendingOrigin = TransitionOrigin::Frame;
		bool InFixedStep = false;   // FixedStep is running
		bool InFrameUpdate = false; // M65: FrameUpdate is running (a deferred MarkModified waits for its end)
		bool InStartup = false;     // StartScripts is running (a session's or a scene transition's startup)
		// M35 (Docs/Decisions/0050-m35-pause-entity-state.md decisions 1 to 4): the world pause. WorldPaused and
		// WorldPauseSoundsInForce hold for the current tick: each fixed step applies the pending request (PendingWorldPause,
		// the latest RequestWorldPause since the last step) before anything of the step runs, so a tick runs wholly paused or
		// wholly not. WorldTick counts the fixed steps the world ran (the session's Tick less the ticks the pause held), the
		// world's clock. WorldPauseUsed is set by the first request to pause; from then on the state hash carries the
		// world-pause block, so a session that never paused hashes as before M35. All of it is session state that a scene
		// transition keeps, as it keeps the tick and the time scale.
		struct WorldPauseRequest
		{
			bool Paused = false;
			WorldPauseSounds Sounds = WorldPauseSounds::Pause;
		};
		bool WorldPaused = false;
		WorldPauseSounds WorldPauseSoundsInForce = WorldPauseSounds::Pause;
		std::optional<WorldPauseRequest> PendingWorldPause{};
		uint64_t WorldTick = 0;
		bool WorldPauseUsed = false;
		// M38 (Docs/Decisions/0055-m38-runtime-locale.md decisions 1 and 4): the session's locale, which every VM it creates
		// starts in (PrepareScripts) and Loc.SetLocale changes, and the locale it started in (the specification's
		// Project.Localization.Locale), an input that a replay's header records. Session state that a scene transition keeps;
		// the state hash carries the locale while it differs from the start locale.
		std::string Locale{};
		std::string StartLocale{};
		// M71 (decision 3G): the game's version a replay's session presents (PlaySessionSpecification::GameVersion).
		std::optional<ReplayGameVersion> PinnedGameVersion{};

		[[nodiscard]] Scene& GetScene() override { return *RuntimeScene; }
		[[nodiscard]] const TypeRegistry& GetTypes() const override { return *Registry; }
		[[nodiscard]] AssetManager* GetAssets() override { return Assets; }
		[[nodiscard]] const IFieldSchemaSource* GetFieldSchemas() const override { return Schemas.get(); }
		[[nodiscard]] PhysicsSystem* GetPhysics() override { return Physics.get(); }
		[[nodiscard]] Physics2DSystem* GetPhysics2D() override { return Physics2D.get(); }
		[[nodiscard]] AudioSystem* GetAudio() override { return SceneAudio.get(); }
		[[nodiscard]] const AudioOcclusionModel* GetAudioOcclusion() const override { return &AudioOcclusion; }
		[[nodiscard]] DebugDrawList* GetDebugDraw() override { return &DebugDraw; }
		[[nodiscard]] Random& GetRandom() override { return Stream; }
		[[nodiscard]] const InputState& GetInput() const override { return Input.GetDevices(); }
		[[nodiscard]] ScriptFrameState GetFrameState() const override
		{
			ScriptFrameState frame = ScriptFrame;
			frame.TimeScale = TimeScale;
			return frame;
		}
		// The host supplies the application facts; the session owns the view its scripts' screen coordinates refer to.
		[[nodiscard]] ScriptEnvironment GetEnvironment() const override
		{
			ScriptEnvironment environment = Host != nullptr ? Host->GetScriptEnvironment() : Environment;
			environment.WindowSize = glm::vec2(static_cast<float>(ViewWidth), static_cast<float>(ViewHeight));
			// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3G): the session presents its own
			// project's Export.Version (the start's copy, valid by the specification's check) and the environment's engine
			// version; the host's Label, Development and Build stay.
			environment.Game.SetVersion(Project.Export.Version);
			environment.Game.EngineVersion = environment.Version;
			// A replay's session presents its recording's version, and Application.GetVersion its engine version (the lead's
			// decision: the two never disagree); the host's Build stays, since it is never pinned.
			if (PinnedGameVersion.has_value())
			{
				environment.Game.SetVersion(PinnedGameVersion->Version);
				environment.Game.Label = PinnedGameVersion->Label;
				environment.Game.Development = PinnedGameVersion->Development;
				environment.Game.EngineVersion = PinnedGameVersion->EngineVersion;
				environment.Version = PinnedGameVersion->EngineVersion;
			}
			return environment;
		}
		[[nodiscard]] uint64_t GetSceneGeneration() const override { return SceneGeneration; }
		[[nodiscard]] const Json& GetLoadParameters() const override { return Parameters; }
		[[nodiscard]] Result<ScriptActionState> GetAction(std::string_view name) const override;
		[[nodiscard]] Result<UUID> CreateEntity(std::string_view name, UUID parent) override;
		[[nodiscard]] Result<UUID> Instantiate(AssetHandle prefab, const std::optional<glm::vec3>& position,
			const std::optional<glm::quat>& rotation, UUID parent) override;
		void MarkTeleported(UUID entity) override;
		[[nodiscard]] Status SetTimeScale(double scale) override { return Session.SetTimeScale(scale); }
		// M35 (decision 1): Time.PauseWorld, Time.ResumeWorld and Time.IsWorldPaused.
		[[nodiscard]] Status RequestWorldPause(bool paused, WorldPauseSounds sounds) override { return Session.RequestWorldPause(paused, sounds); }
		[[nodiscard]] bool IsWorldPaused() const override { return Session.IsWorldPaused(); }
		[[nodiscard]] Status SetCursorMode(CursorMode mode) override;
		[[nodiscard]] CursorMode GetCursorMode() const override { return Host != nullptr ? Host->GetScriptCursorMode() : CursorMode::Normal; }
		[[nodiscard]] Status RequestSceneLoad(AssetHandle scene, Json parameters) override;
		[[nodiscard]] Status RequestSceneReload(std::optional<Json> parameters) override;
		[[nodiscard]] AssetHandle GetCurrentScene() const override;
		void RequestQuit(int32_t exitCode) override;
		void RequestPause() override { Session.SetPaused(true); }
		void OnScriptError(const ScriptError& error, bool fatal) override;
		void OnExternalMutation(std::string_view reason) override;
		[[nodiscard]] bool IsReloadDeferred() const override { return Lockstep || TestMode || (Recorder != nullptr && Recorder->IsRecording()); }
		void OnScriptPhase(std::string_view script, std::string_view callback) override
		{
			if (Host != nullptr)
				Host->OnScriptPhase(script, callback);
		}
		// M22 (C22.2, Docs/Decisions/0033-m22-contract.md decision 28): the session's UI, which the Ui script module reads.
		[[nodiscard]] UiSystem* GetUi() override { return &Ui; }
		// M30 (decision 11): the scene's navigation, which the Navigation script module queries.
		[[nodiscard]] NavigationWorld* GetNavigation() override { return Navigation.get(); }
		// M38 (Docs/Decisions/0055-m38-runtime-locale.md decision 1): Loc.SetLocale's change of the session's locale.
		[[nodiscard]] Status SetLocale(std::string_view locale) override { return Session.SetLocale(locale); }
		// M40 (decision 5): the session's music, which Audio.PlayMusic, StopMusic and GetMusic and Test.GetMusic drive.
		[[nodiscard]] SessionMusic* GetMusic() override { return Music.get(); }
		// M22 (C22.3, decision 46): the text latch, which Input.GetText reads.
		[[nodiscard]] std::string_view GetText(InputPhase phase) const override { return Input.GetText(phase); }
		// M28 (Docs/Decisions/0043-m28-game-services.md decision 4): Application.GetStats: the host's frame and render
		// observations, the session's counters and the VM's heap.
		[[nodiscard]] Result<ScriptPerformanceStats> GetPerformanceStats() const override
		{
			ScriptPerformanceStats stats;
			if (Host != nullptr)
				Host->ReadFrameStatistics(stats);
			const SessionStatistics counters = ReadSessionStatistics(Session);
			stats.Entities = counters.Entities;
			stats.Bodies = counters.Bodies;
			stats.ActiveBodies = counters.ActiveBodies;
			stats.Particles = counters.Particles;
			// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3): the last tick's work and the last extraction's static set.
			stats.TransformsUpdated = counters.TransformsUpdated;
			stats.EntitiesVisited = counters.EntitiesVisited;
			stats.StaticCellRebuilds = counters.StaticCellRebuilds;
			stats.StaticItems = counters.StaticItems;
			// M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3E): the loaded islands.
			stats.SubScenesLoaded = counters.SubScenesLoaded;
			stats.SubSceneEntities = counters.SubSceneEntities;
			// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3H): the compositions, the preparations, the stalls and
			// the released assets.
			const auto clamp = [](uint64_t value)
			{
				return static_cast<uint32_t>(std::min<uint64_t>(value, std::numeric_limits<uint32_t>::max()));
			};
			stats.PhysicsCompositions = clamp(counters.Structure.Physics.Compositions);
			stats.SubScenesPreparing = counters.Streaming.SubScenes.Preparing;
			stats.SubSceneStalls = clamp(counters.Streaming.SubScenes.Stalls);
			stats.SubSceneStallMilliseconds = counters.Streaming.SubScenes.MaxStallMilliseconds;
			stats.ReleasedAssets = clamp(counters.Streaming.ReleasedAssets);
			if (Scripts != nullptr)
				stats.ScriptHeapBytes = Scripts->GetMemoryState().UsedBytes;
			// Phase 11's setup (Docs/Decisions/0079-phase-11-setup-follow-ups.md decision 1 item 4): the process heap and the
			// audio engine's live voices, as stats.get reads them (StatsMethods.cpp); telemetry, never simulation state.
			if (const Result<uint64_t> heap = ProcessHeap::GetCommittedBytes(); heap.has_value())
			{
				stats.ProcessHeapAvailable = true;
				stats.ProcessHeapBytes = *heap;
			}
			if (Audio != nullptr)
				stats.Voices = Audio->GetStats().LiveVoices;
			return stats;
		}
		// M28 (decision 6): live signals reach ordinary play and recordings only; replays, suites, FeatureTest runs and
		// lockstep sessions without a recorder take the signals their input carries (played back or injected). The name is
		// checked first, so a malformed one raises whatever the session.
		[[nodiscard]] Result<bool> PostSignal(std::string_view name) override
		{
			ENGINE_TRY(ValidatePlayInputEvent(PlayInputEvent{ .Type = PlayInputEventType::Signal, .Name = std::string(name) }, Input.GetActions()));
			const bool recording = Recorder != nullptr && Recorder->IsRecording();
			if (TestMode || (Lockstep && !recording))
				return false;
			ENGINE_TRY(Input.QueueSignal(name));
			return true;
		}
		[[nodiscard]] bool WasSignalled(InputPhase phase, std::string_view name) const override { return Input.WasSignalled(phase, name); }
		// M28 (decision 3): where the display calls do nothing: the editor (its game view and every editor session), a
		// headless run and every fixed-view session (test runs, replays, recordings and lockstep, whose view is the project's
		// window size); the reason, or empty where the host's display applies.
		[[nodiscard]] std::string_view GetDisplayRefusal() const
		{
			const ScriptEnvironment environment = GetEnvironment();
			if (environment.IsEditor)
				return "the editor's game view keeps the project's window: display settings apply in the Runtime";
			if (environment.IsHeadless)
				return "a headless run has no display";
			if (TestMode || Lockstep || (Recorder != nullptr && Recorder->IsRecording()))
				return "a fixed-view session (a test run, replay, recording or lockstep session) keeps the project's window";
			return {};
		}
		[[nodiscard]] Result<std::vector<DisplayVideoMode>> GetDisplayModes() const override
		{
			if (!GetDisplayRefusal().empty())
				return std::vector<DisplayVideoMode>{};
			if (Host == nullptr)
				return MakeError(ErrorCode::Unsupported, "the session has no host display");
			return Host->GetDisplayModes();
		}
		[[nodiscard]] Result<DisplaySettings> GetDisplaySettings() const override
		{
			if (GetDisplayRefusal().empty() && Host != nullptr)
				return Host->GetDisplaySettings();
			return DisplaySettings{ .WindowMode = DisplayWindowMode::Windowed, .Width = ViewWidth, .Height = ViewHeight, .RefreshRate = 0, .VSync = Project.Window.VSync };
		}
		// M28 (decision 8): the SaveData module over the session's store. A fixed-view session (a test run, replay, recording or
		// lockstep session) keeps its store in memory, so its commit writes nothing and succeeds; a session without a host
		// does the same.
		[[nodiscard]] Result<Json> GetSaveValue(std::string_view key) const override
		{
			ENGINE_TRY(SaveDataStore::ValidateKey(key));
			const Json* found = SaveData.Find(key);
			return found != nullptr ? *found : Json(nullptr);
		}
		[[nodiscard]] Status SetSaveValue(std::string_view key, const Json& value) override { return SaveData.Set(key, value); }
		[[nodiscard]] Status ReplaceSaveData(const Json& values) override { return SaveData.Replace(values); }
		[[nodiscard]] Result<std::vector<std::string>> GetSaveKeys() const override { return SaveData.GetKeys(); }
		[[nodiscard]] Result<std::optional<std::string>> GetSaveDataLoadError() const override { return SaveDataLoadError; }
		[[nodiscard]] Status CommitSaveData() override
		{
			if (TestMode || Lockstep || (Recorder != nullptr && Recorder->IsRecording()) || Host == nullptr)
				return {};
			return Host->CommitSaveData(SaveData.ToJson());
		}
		[[nodiscard]] Status RequestDisplaySettings(const DisplaySettings& settings) override
		{
			if (const std::string_view refusal = GetDisplayRefusal(); !refusal.empty())
				return MakeError(ErrorCode::Unsupported, "{}", refusal);
			if (Host == nullptr)
				return MakeError(ErrorCode::Unsupported, "the session has no host display");
			return Host->RequestDisplaySettings(settings);
		}
		// M63 (Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3C): a fixed-view session (a test run, replay, recording
		// or lockstep session), which never starts with the player's bindings and whose rebindings gameplay replays.
		[[nodiscard]] bool IsFixedView() const { return TestMode || Lockstep || (Recorder != nullptr && Recorder->IsRecording()); }
		// M63 (decision 3C): rebinding works in every session; the player's bindings are saved by a live session's host only,
		// and a fixed-view session reports no load error, as its replay would.
		[[nodiscard]] const InputActionMap* GetInputActions() const override { return &Input.GetActions(); }
		[[nodiscard]] Status SetInputActionBindings(const InputActionDefinition& definition) override { return Input.SetActionBindings(definition); }
		[[nodiscard]] Status ResetInputActionBindings(std::optional<std::string_view> action) override { return Input.ResetActionBindings(action); }
		[[nodiscard]] Status SaveInputBindings() override
		{
			if (IsFixedView() || Host == nullptr)
				return {};
			const std::vector<InputActionDefinition> changed = Input.GetChangedActions();
			return Host->SaveInputBindings(changed);
		}
		[[nodiscard]] Result<std::optional<std::string>> GetInputBindingsLoadError() const override
		{
			if (IsFixedView())
				return std::optional<std::string>{};
			return InputBindingsLoadError;
		}
		// M63 (decision 3G): rumble requests are kept and read back in every session; only a live one reaches its host's pads.
		[[nodiscard]] Status SetGamepadRumble(uint32_t gamepad, const ScriptGamepadRumble& rumble) override
		{
			ENGINE_TRY(ValidateGamepadRumble(gamepad, MaxGamepads, rumble.Low, rumble.High));
			if (rumble.Ticks == 0)
			{
				Rumble[gamepad].reset();
				return {};
			}
			// A request made in a fixed step counts that tick, which no frame has driven yet, so it keeps at least one more for
			// the frame after it; one made between frames counts from the next tick.
			const uint64_t ticks = InFixedStep ? std::max<uint64_t>(rumble.Ticks, 2) : rumble.Ticks;
			Rumble[gamepad] = RumbleRequest{ .Low = rumble.Low, .High = rumble.High, .EndTick = Tick + ticks };
			return {};
		}
		[[nodiscard]] std::optional<ScriptGamepadRumble> GetGamepadRumble(uint32_t gamepad) const override
		{
			if (gamepad >= MaxGamepads || !Rumble[gamepad].has_value() || Rumble[gamepad]->EndTick <= Tick)
				return std::nullopt;
			const RumbleRequest& request = *Rumble[gamepad];
			return ScriptGamepadRumble{ .Low = request.Low, .High = request.High, .Ticks = request.EndTick - Tick };
		}
		[[nodiscard]] bool IsGamepadRumbleSupported(uint32_t gamepad) const override
		{
			return !IsFixedView() && Host != nullptr && gamepad < MaxGamepads && Host->IsGamepadRumbleSupported(gamepad);
		}
		// M63 (decision 3G): the AudioUpdate phase's rumble update (PlaySession.h), and the stops: one pad's motors when the
		// session set them running, and every request ended with every pad stopped.
		void UpdateRumble();
		void StopDrivenRumble(uint32_t gamepad);
		void EndRumble();
		// ADR 0038 decision 14: before each round of a start flush, the bodies of both worlds whose components changed, from
		// world matrices brought up to date first, so an entity has its body from its OnStart on.
		void SynchronizePhysicsBodies() override
		{
			if (RuntimeScene->GetRevision() != TransformRevision)
				UpdateTransforms();
			Physics->SynchronizeBodies();
			Physics2D->SynchronizeBodies();
		}
		// M50 (decision 3E): SubScene:Load and SubScene:Unload, at the world's clock (the running tick in a fixed step, the next
		// one in the frame phase).
		[[nodiscard]] Status RequestSubScene(UUID anchor, bool load) override
		{
			return SubScenes->Request(*RuntimeScene, anchor, load, WorldTick);
		}
		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3B): the Photos module over the session's album.
		[[nodiscard]] Status RequestPhoto(const PhotoRequest& request) override
		{
			Photos->Request(request);
			return {};
		}
		[[nodiscard]] Result<std::optional<PhotoState>> GetPhotoState(std::string_view name) const override { return Photos->GetState(name); }
		[[nodiscard]] Result<bool> DeletePhoto(std::string_view name) override { return Photos->Delete(name); }
		[[nodiscard]] Result<std::vector<std::string>> ListPhotos() const override { return Photos->List(); }
		// M71 (decision 3C): the session's own fingerprints.
		[[nodiscard]] Result<std::vector<uint64_t>> ComputeEntityFingerprints(std::span<const UUID> entities,
			const EntityFingerprintOptions& options) const override
		{
			return Session.ComputeEntityFingerprints(entities, options);
		}
		// M60 (decision 3B): the end of a frame phase serves the oldest waiting photo through the host's capture.
		void ServePhoto(PlaySession& session);
		// M50: a sub-scene system over the session's assets, schemas and cap.
		// M65 (decision 3D): its preparations on the session's jobs, and the observer told when an activation waits; (decision
		// 3G) `world`, the document its scene starts from, whose references are never released.
		[[nodiscard]] Scope<SubSceneSystem> CreateSubScenes(Ref<const Json> world) const
		{
			std::function<void(UUID)> onWait;
			if (Observer != nullptr)
			{
				onWait = [observer = Observer, session = &Session](UUID anchor)
				{
					observer->OnSubSceneWait(*session, anchor);
				};
			}
			return CreateScope<SubSceneSystem>(SubSceneSystemSpecification{ .Assets = Assets,
				.Schemas = Schemas,
				.MaxEntities = Project.Simulation.MaxEntities,
				.Documents = &SubSceneDocuments,
				.Jobs = Jobs,
				.OnWait = std::move(onWait),
				.WorldDocument = std::move(world),
				.Owners = SubSceneOwners });
		}
		// M50 (decision 3C): the SubScenes phase's events delivered at the end of a start flush, in their order (canonical order of
		// the anchors): OnSubSceneLoaded or OnSubSceneUnloaded on the anchor's own behaviours.
		void DeliverSubSceneEvents()
		{
			std::vector<SubSceneEvent> events = std::exchange(SubSceneEvents, {});
			if (Scripts == nullptr)
				return;
			for (const SubSceneEvent& event : events)
				Scripts->NotifySubScene(event.Anchor, event.Loaded);
		}
		// M50 (decision 3C): the SubScenes phase of the running world tick. The placed entities render at their pose without
		// interpolation, as created ones do, and in Play their OnCreate runs now; the start flush that follows gives them their
		// bodies and OnStart, then delivers the events' callbacks.
		void RunSubScenes(bool play)
		{
			std::vector<SubSceneEvent> events;
			SubScenes->Step(*RuntimeScene, WorldTick, events);
			for (SubSceneEvent& event : events)
			{
				for (const UUID id : event.Created)
				{
					if (const Entity created = RuntimeScene->FindEntityByID(id))
						RuntimeScene->GetRegistry().emplace_or_replace<InterpolationResetTag>(created.GetHandle());
				}
				// M65 (decision 3E): the island's prepared shapes join the shape cache, and its bodies come in one batch.
				if (event.Loaded)
					Physics->AddPlacedIsland(event.Created, event.Shapes);
				if (play && event.Loaded && Scripts != nullptr && !event.Created.empty())
				{
					if (const Status created = Scripts->NotifyCreated(event.Created); !created)
						ReportSessionError(created.error(), "SubScene:Load");
				}
				ShapesUnloaded = ShapesUnloaded || !event.Loaded;
				if (play)
					SubSceneEvents.push_back(std::move(event));
			}
		}
		// FatalStop with the session error that caused it, already published (ReportSessionError).
		void StopAfterSessionError()
		{
			FatalStop = true;
			if (!Errors.GetErrors().empty())
				FatalError = Errors.GetErrors().back();
		}
		[[nodiscard]] Status PrepareScripts();
		// The SpriteAnimation phase's system over `scene` (M21, Docs/Decisions/0032-m21-contract.md decisions 5 and 10), loading
		// sprite sheets through the session's asset manager; null without one, since no sheet can load then and the phase
		// changes nothing.
		[[nodiscard]] Result<Scope<SpriteAnimationSystem>> CreateSpriteAnimation(Scene& scene) const;
		// Creates and starts the scene's instances, then flushes what their startup callbacks destroyed or disabled (ADR 0038
		// decision 14); a failure is reported as the session error of `transition`, the request that made the scene current
		// (ReportSessionError).
		void StartScripts(std::string_view transition);
		void FlushDestroyed();
		// OK while the frame may still request a scene transition: one per frame, none during a replacement or after a stop
		// or quit request.
		[[nodiscard]] Status CheckSceneTransition() const;
		// Scene.Load's and Scene.Reload's (`reload`) request: `document` loaded strictly into a new runtime scene before the
		// request is accepted, so the caller still receives its located error, then kept with the parameters, the asset and
		// the path as the pending transition that ConsumeRequests commits at the end of the frame. A reload of the session's
		// start document in Play with a native module makes the new scene's native components canonical, as the start did
		// (Prepare; Docs/Decisions/0031-m20-contract.md decision 5, the milestone review's P2).
		[[nodiscard]] Status PrepareSceneTransition(Ref<const Json> document, AssetHandle asset, std::string sourcePath, Json parameters, bool reload);
		// Drops the pending transition.
		void ClearPendingTransition();
		void ConsumeRequests();
		// Publishes `error`, a failed scene transition, as a script error of the callback `transition` ("Scene.Load" or
		// "Scene.Reload") and pauses the session.
		void ReportSessionError(const Error& error, std::string_view transition);

		// The observer's notification at the start of `phase` (IPlaySessionObserver).
		void EnterPhase(PlaySession& session, PlaySessionPhase phase, uint64_t tick) const;
		// M35 (decisions 1 and 3): the pending world-pause request applied, at the start of a fixed step; then the world
		// pause's sounds choice applied to the AudioSystem (ApplyWorldPauseToAudio).
		void ApplyWorldPauseRequest();
		void ApplyWorldPauseToAudio();
		// The fixed step's physics phases of both worlds (PhysicsPreStep to Physics2DPostStep) as tick `tick` with `step`,
		// the world's; FixedStep skips them while the world is paused (M35, decision 2).
		void StepPhysics(PlaySession& session, uint64_t tick, const SimStep& step);
		// M35 (decision 2): the session ticks the world pause has held the world's clock so far (ScriptFrameState::WorldHeldTicks).
		[[nodiscard]] uint64_t GetWorldHeldTicks() const { return Tick - WorldTick; }
		// TransformSystem::Update, remembering the revision it saw.
		void UpdateTransforms();
		// M43: the runtime scene's world-change list opened for a new scene, which every entity's first snapshot and
		// reference then cover.
		void TrackWorldChanges();
		// M43: the world changes collected since the last pull, appended to SnapshotChanges and ReferenceChanges.
		void PullWorldChanges();
		// §5.7 step 0 (see PlaySessionPhase::InterpolationSnapshot).
		void TakeInterpolationSnapshot();
		// Records every entity's world matrix as the reference of TagWritesOutsideSteps.
		void RecordReferenceTransforms();
		// Tags (InterpolationResetTag) every entity whose world matrix differs from its reference, has none (created since),
		// or became effectively enabled since the last snapshot; with `record`, the current matrices become the references.
		void TagWritesOutsideSteps(bool record);
		// The step-0 refresh of a view between ticks: world matrices brought up to date and outside writes tagged.
		void RefreshViewState();
		// The frame phase (§5.7) with `frame`.
		void RunFramePhase(PlaySession& session, const FrameTime& frame);
		// The RenderExtraction phase's work: the game view through the primary camera at `alpha`.
		void ExtractGameView(float alpha);
		// M31 (Docs/Decisions/0046-m31-material-parameters.md decision 3): the simulation time a view at `alpha` renders at,
		// RenderExtractionRequest::SimulationTime, on the world's clock (batch 1's landing with M35: the scroll is the world's,
		// ADR 0042's execution-order rule, so it holds behind a world pause): (WorldTick - 1 + alpha) fixed steps, between the
		// last two world states that alpha interpolates (WorldTick fixed steps at alpha 1, Time.GetTime's value in the frame
		// phase); WorldTick fixed steps at any alpha while the last fixed step held the world, whose poses then stand still;
		// 0 before the world's first tick.
		[[nodiscard]] double GetRenderTime(float alpha) const
		{
			if (WorldTick == 0)
				return 0.0;
			if (WorldPaused)
				return static_cast<double>(WorldTick) * FixedDelta;
			return (static_cast<double>(WorldTick - 1) + static_cast<double>(alpha)) * FixedDelta;
		}
		// M22 (C22.2, Docs/Decisions/0033-m22-contract.md decision 24): how the UiInput phase maps the pointer's view
		// coordinates to the scene pixels the layout is in. Since M22's landing ("Landing", decisions 3 and 24): the game
		// view's output mapping (ComputeGameViewOutputMapping, Scene/RenderExtraction.h), the session's view through its
		// primary camera's output settings, which are PixelPerfectCamera's when the camera holds one, exactly as the
		// RenderExtraction phase draws the game view; the identity otherwise.
		[[nodiscard]] RenderOutputMapping GetUiOutputMapping() const
		{
			return ComputeGameViewOutputMapping(*RuntimeScene, glm::uvec2(ViewWidth, ViewHeight));
		}
		// M22 (decision 3): the scene resolution the UI phases lay the scene out at: GetUiOutputMapping's scene size, the
		// session's view size (GetViewSize) without a PixelPerfectCamera and its reference resolution under one, so the
		// layout the session hit-tests is the one its game view draws (M22's landing).
		[[nodiscard]] glm::uvec2 GetUiSceneResolution() const
		{
			const RenderOutputMapping mapping = GetUiOutputMapping();
			return { mapping.SceneWidth, mapping.SceneHeight };
		}
		// M22 (C22.2, decisions 24 and 30): the UiInput phase's input from the tick's step view: the mouse mapped to scene
		// pixels, Mouse.Left's state and edges and the scroll, then, while Ui.Navigation is on, the commands whose controls
		// were pressed (Next with a Shift key down is Previous) and, while Ui.StickNavigation is on too, the left stick of the
		// connected gamepad whose stick reaches farthest (the first such gamepad on a tie).
		[[nodiscard]] UiInputFrame MakeUiInputFrame() const;
		// M12: the AudioUpdate phase's work (see "Audio" in PlaySession.h).
		void UpdateAudio(double deltaSeconds);
		// M12: applies the run state to the audio: the voices are paused while held, or while the session is paused and not in
		// lockstep; the session owns the engine's simulation time while it is in lockstep or a test run. Voices pause before
		// time goes back to the device and resume only after the session has taken it, so the device never plays a voice
		// the session holds. M40 (decision 5): the music's voices likewise, held by MusicHeld rather than AudioHeld.
		void ApplyAudioRunState();
		// M12: takes (true) or gives back (false) the audio engine's simulation time, when the session has audio.
		void SetAudioTimeOwned(bool owned);
	};

	Result<ScriptActionState> PlaySession::State::GetAction(std::string_view name) const
	{
		const auto action = Input.GetActions().FindAction(name);
		if (!action.has_value())
		{
			std::vector<std::string_view> names;
			for (uint32_t index = 0; index < Input.GetActions().GetActionCount(); ++index)
				names.push_back(Input.GetActions().GetDefinition(index).Name);
			return std::unexpected(Error(ErrorCode::NotFound, std::format("INPUT_UNKNOWN_ACTION: no action '{}'", name))
					.WithHint(MakeDidYouMeanHint(FuzzySuggest(name, names))));
		}
		return ScriptActionState{ .Down = Input.IsActionDown(ScriptFrame.Phase, *action),
			.Pressed = Input.WasActionPressed(ScriptFrame.Phase, *action),
			.Released = Input.WasActionReleased(ScriptFrame.Phase, *action),
			.Axis = Input.GetActionAxis(ScriptFrame.Phase, *action) };
	}

	Result<UUID> PlaySession::State::CreateEntity(std::string_view name, UUID parent)
	{
		const Entity parentEntity = RuntimeScene->FindEntityByID(parent);
		if (parent.IsValid() && !parentEntity.IsValid())
			return MakeError(ErrorCode::NotFound, "No parent entity {}", parent);
		ENGINE_TRY_ASSIGN(const Entity entity, parentEntity ? Session.CreateEntity(name, parentEntity) : Session.CreateEntity(name));
		return entity.GetUUID();
	}

	Result<UUID> PlaySession::State::Instantiate(AssetHandle prefab, const std::optional<glm::vec3>& position,
		const std::optional<glm::quat>& rotation, UUID parent)
	{
		if (Assets == nullptr)
			return MakeError(ErrorCode::InvalidState, "Prefab instantiation requires an asset manager");
		const Entity parentEntity = RuntimeScene->FindEntityByID(parent);
		if (parent.IsValid() && !parentEntity.IsValid())
			return MakeError(ErrorCode::NotFound, "No parent entity {}", parent);
		// SetWorldPosition below asserts that the position is representable under the parent; script input never reaches
		// that assertion. Validate before the prefab subtree exists, since the position cannot be checked after it.
		if (position.has_value())
			ENGINE_TRY(ScriptProxy::ValidateWorldPosition(parentEntity, *position));
		LoadReport report;
		ENGINE_TRY_ASSIGN(const Prefab asset, LoadPrefabAsset(*Assets, prefab, *Registry, Schemas.get(), report));
		ENGINE_TRY(Session.CheckEntityCapacity(asset.GetEntityIDs().size()));
		PrefabInstantiateOptions options{};
		options.PrefabHandle = prefab;
		options.RootID = IdGenerator.Next();
		options.Parent = parentEntity;
		ENGINE_TRY_ASSIGN(const Entity root, PrefabInstantiator::Instantiate(*RuntimeScene, asset, options, { .Schemas = Schemas.get() }, report));
		// M50 (the lead's W50.2 review decision): an instance made under an island's member is the island's, all of it.
		JoinParentSubScene(*RuntimeScene, root);
		if (position.has_value())
			TransformSystem::SetWorldPosition(root, *position);
		if (rotation.has_value())
			TransformSystem::SetWorldRotation(root, *rotation);
		Session.MarkTeleported(root);
		return root.GetUUID();
	}

	void PlaySession::State::MarkTeleported(UUID entity)
	{
		if (const Entity target = RuntimeScene->FindEntityByID(entity))
			Session.MarkTeleported(target);
	}

	Status PlaySession::State::SetCursorMode(CursorMode mode)
	{
		if (mode != CursorMode::Normal && mode != CursorMode::Hidden && mode != CursorMode::Locked)
			return MakeError(ErrorCode::InvalidArgument, "Invalid cursor mode");
		if (Host == nullptr)
			return MakeError(ErrorCode::Unsupported, "This session has no cursor host");
		return Host->SetScriptCursorMode(mode);
	}

	Status PlaySession::State::CheckSceneTransition() const
	{
		if (ReplacingScene || PendingScene != nullptr || FatalStop || QuitRequest.has_value())
			return MakeError(ErrorCode::InvalidState, "The session already has a pending scene transition or stop");
		return {};
	}

	Status PlaySession::State::PrepareSceneTransition(Ref<const Json> document, AssetHandle asset, std::string sourcePath, Json parameters, bool reload)
	{
		// Validate before accepting the request, while the caller can still receive its located error. No gameplay or
		// teardown runs here; the active protected call continues in its original scene and VM until frame end.
		Scope<Scene> candidate = Scene::Create({ .Name = "Play", .Seed = 0, .Registry = Registry, .IdGenerator = &IdGenerator, .Runtime = true });
		LoadOptions options;
		options.Schemas = Schemas.get();
		options.SourcePath = sourcePath;
		LoadReport report;
		ENGINE_TRY(SceneSerializer::FromJson(*candidate, *document, options, report));
		if (candidate->GetEntityCount() > Project.Simulation.MaxEntities)
			return Utils::MakeSceneOverLimitError(Project.Simulation.MaxEntities, candidate->GetEntityCount());
		// The start document restarts as the start made it: canonical against the module (M19 decision 27). A scene
		// Scene.Load loaded stays as its file holds it (NativeWorld.h).
		if (reload && CurrentIsStartDocument && Native != nullptr)
			ENGINE_TRY(Utils::CanonicalizeNativeScene(*candidate, Native->GetTypes()));
		// M50 (decision 3C): the new scene's start islands, placed into the candidate as a session's start places them; their
		// OnSubSceneLoaded runs in the new scene's startup flush.
		Scope<SubSceneSystem> subScenes = CreateSubScenes(document);
		static_cast<void>(TransformSystem::Update(*candidate));
		std::vector<SubSceneEvent> subSceneEvents;
		subScenes->PlaceStartIslands(*candidate, subSceneEvents);
		PendingScene = std::move(candidate);
		PendingSubScenes = std::move(subScenes);
		PendingSubSceneEvents = std::move(subSceneEvents);
		PendingParameters = std::move(parameters);
		PendingDocument = std::move(document);
		PendingSceneAsset = asset;
		PendingSourcePath = std::move(sourcePath);
		PendingIsReload = reload;
		PendingOrigin = InFixedStep ? TransitionOrigin::FixedStep : InStartup ? TransitionOrigin::Startup
																			  : TransitionOrigin::Frame;
		return {};
	}

	void PlaySession::State::ClearPendingTransition()
	{
		// M67 (decision 3A): a transition that does not happen hands its start islands' ledger back to the current scene's,
		// whose next release keeps what its islands use and releases the rest.
		if (PendingSubScenes != nullptr && PendingScene != nullptr && SubScenes != nullptr)
			static_cast<void>(PendingSubScenes->ReleaseAll(*PendingScene, SubScenes.get()));
		PendingScene.reset();
		PendingSubScenes.reset();
		PendingSubSceneEvents.clear();
		PendingParameters = Json::object();
		PendingDocument.reset();
		PendingSceneAsset = AssetHandle();
		PendingSourcePath.clear();
		PendingIsReload = false;
		PendingOrigin = TransitionOrigin::Frame;
	}

	Status PlaySession::State::RequestSceneLoad(AssetHandle scene, Json parameters)
	{
		ENGINE_TRY(CheckSceneTransition());
		if (!parameters.is_object())
			return MakeError(ErrorCode::Validation, "Scene.Load parameters must be an object");
		if (Assets == nullptr)
			return MakeError(ErrorCode::InvalidState, "Scene.Load requires an asset manager");
		ENGINE_TRY_ASSIGN(const AssetRef<Asset> loaded, Assets->Load(scene));
		const AssetRef<SceneData> data = AssetCast<SceneData>(loaded);
		if (data == nullptr || data->Document == nullptr)
			return MakeError(ErrorCode::Validation, "Scene.Load requires a valid Scene asset");
		// The asset's document as it is now: a later Scene.Reload restarts from it even if the asset changes meanwhile.
		return PrepareSceneTransition(data->Document, scene, Assets->GetReferencePath(scene), std::move(parameters), false);
	}

	Status PlaySession::State::RequestSceneReload(std::optional<Json> parameters)
	{
		ENGINE_TRY(CheckSceneTransition());
		if (parameters.has_value() && !parameters->is_object())
			return MakeError(ErrorCode::Validation, "Scene.Reload parameters must be an object");
		ENGINE_CORE_ASSERT(CurrentDocument != nullptr, "A prepared play session keeps the document its scene started from");
		// The document the current scene started from, never its asset's file now: in editor play the play copy, so the
		// edit scene's unsaved edits are kept (§5.6), and what play changed since is not.
		Json kept = parameters.has_value() ? std::move(*parameters) : Parameters;
		return PrepareSceneTransition(CurrentDocument, CurrentSceneAsset, CurrentSourcePath, std::move(kept), true);
	}

	AssetHandle PlaySession::State::GetCurrentScene() const
	{
		return CurrentSceneAsset;
	}

	void PlaySession::State::RequestQuit(int32_t exitCode)
	{
		if (QuitRequest.has_value())
			return;
		QuitRequest = exitCode;
		if (TestHook != nullptr)
			TestHook->OnQuit(exitCode);
	}

	void PlaySession::State::OnScriptError(const ScriptError& error, bool fatal)
	{
		const ScriptError published = Errors.Add(error);
		if (!FirstError.has_value())
			FirstError = published;
		if (Host != nullptr)
			Host->OnScriptError(published, fatal);
		if (fatal)
		{
			FatalStop = true;
			if (!FatalError.has_value())
				FatalError = published;
			Session.SetPaused(true);
			if (Recorder != nullptr)
				Recorder->Invalidate("fatal script error");
		}
	}

	void PlaySession::State::OnExternalMutation(std::string_view reason)
	{
		Modified = true;
		if (Recorder != nullptr)
			Recorder->Invalidate(reason);
	}

	Status PlaySession::State::PrepareScripts()
	{
		if (Mode != PlayMode::Play)
			return {};
		if (Api == nullptr)
		{
			OwnedApi = CreateScope<ScriptApiRegistry>();
			ENGINE_TRY(RegisterBindings(*OwnedApi, *Registry));
			Api = OwnedApi.get();
		}
		// M22 (Docs/Decisions/0033-m22-contract.md decision 11) and M38 (Docs/Decisions/0055-m38-runtime-locale.md decision 1):
		// every VM of the session, a Scene.Load's or Scene.Reload's next one included, starts in the session's locale.
		ENGINE_TRY_ASSIGN(auto engine, ScriptEngine::Create({ .Host = this, .Api = Api, .Settings = Project.Scripting, .Mode = ScriptRunMode, .TestMode = TestMode, .TestHost = TestHost, .ReadOnly = false, .ClockSeconds = {}, .Locale = Locale }));
		Scripts = std::move(engine);
		Physics->SetEventListener(Scripts.get());
		Physics2D->SetEventListener(Scripts.get());
		// M23 (decision 29): the animation events reach the same engine, from its first tick and after every transition.
		Animation->SetEventListener(Scripts.get());
		return {};
	}

	Result<Scope<SpriteAnimationSystem>> PlaySession::State::CreateSpriteAnimation(Scene& scene) const
	{
		if (Assets == nullptr)
			return Scope<SpriteAnimationSystem>();
		return SpriteAnimationSystem::Create({ .RuntimeScene = &scene, .Assets = Assets });
	}

	void PlaySession::State::StartScripts(std::string_view transition)
	{
		if (Scripts == nullptr)
		{
			SubSceneEvents.clear();
			return;
		}
		// A transition the startup callbacks request belongs to the next tick (ADR 0038 decision 15).
		const ScopedFlag startup(InStartup);
		const Status initialized = Scripts->InitializeInstances();
		if (!initialized)
		{
			SubSceneEvents.clear();
			ReportSessionError(initialized.error(), transition);
			StopAfterSessionError();
			return;
		}
		for (const PhysicsDiagnostic& diagnostic : Physics->GetDiagnostics())
			Scripts->OnPhysicsDiagnostic(diagnostic);
		for (const PhysicsDiagnostic& diagnostic : Physics2D->GetDiagnostics())
			Scripts->OnPhysics2DDiagnostic(diagnostic);
		Scripts->StartPending();
		// M50 (decision 3C): the start islands' OnSubSceneLoaded, after the startup flush's OnStart rounds and before its
		// destroy flush.
		DeliverSubSceneEvents();
		// ADR 0038 decision 14: what the startup callbacks destroyed or disabled leaves here, in the step view, with its
		// OnDisable, OnDestroy and synthesized exits, so it is gone before the first tick however the frames group the ticks.
		FlushDestroyed();
	}

	void PlaySession::State::FlushDestroyed()
	{
		// OnDestroy may destroy peers; synthesized exits can do the same. Each script entry is marked before invocation,
		// so alternating these phases reaches a fixed point without rerunning a callback or using an arbitrary spin cap.
		// Both worlds flush, the 3D one first (M21, Docs/Decisions/0032-m21-contract.md decision 10).
		const auto flushPhysics = [this]()
		{
			Physics->FlushDestroyed(Tick);
			Physics2D->FlushDestroyed(Tick);
		};
		if (Scripts != nullptr)
		{
			while (Scripts->PrepareDestroyFlush() != 0)
				flushPhysics();
		}
		flushPhysics();
		if (Scripts != nullptr)
		{
			while (Scripts->PrepareDestroyFlush() != 0)
				flushPhysics();
			Scripts->FinishDestroyFlush();
		}
		RuntimeScene->FlushPendingDestroys();
	}

	void PlaySession::State::ReportSessionError(const Error& error, std::string_view transition)
	{
		ScriptError report{};
		report.Script = error.GetLocation().File;
		report.Line = error.GetLocation().Line;
		report.Column = error.GetLocation().Column;
		report.JsonPointer = error.GetLocation().JsonPointer.value_or("");
		report.Message = error.ToString();
		report.Callback = std::string(transition);
		report.Tick = Tick;
		ENGINE_CORE_ERROR("Script scene transition failed: {}", error);
		OnScriptError(report, false);
		if (TestHost != nullptr)
			TestHost->OnScriptError(report, false);
		Session.SetPaused(true);
	}

	void PlaySession::State::ConsumeRequests()
	{
		if (QuitRequest.has_value() || FatalStop)
		{
			ClearPendingTransition();
			if (FatalStop && Scripts != nullptr)
				Scripts->Stop();
			return;
		}
		// ADR 0038 decision 15: a startup callback's request belongs to the next tick, which this frame has not run.
		if (PendingScene == nullptr || PendingOrigin == TransitionOrigin::Startup)
			return;
		// The request a failure of the transition is reported as (the milestone review, P1).
		const bool reload = PendingIsReload;
		const std::string_view transition = reload ? "Scene.Reload" : "Scene.Load";
		// Create the new physics world before discarding the old scene. Failed setup leaves the current session intact.
		TransformSystem::Update(*PendingScene);
		// M21 (decision 10): the new scene's sprite animation, first, since it holds nothing that must go before the pending
		// scene does.
		Result<Scope<SpriteAnimationSystem>> spriteAnimation = CreateSpriteAnimation(*PendingScene);
		if (!spriteAnimation)
		{
			ReportSessionError(spriteAnimation.error(), transition);
			ClearPendingTransition();
			return;
		}
		PlaySessionSpecification specification{};
		specification.Project = Project;
		specification.Assets = Assets;
		auto physics = PhysicsSystem::Create(Utils::MakePhysicsSpecification(specification, *PendingScene));
		if (!physics)
		{
			ReportSessionError(physics.error(), transition);
			ClearPendingTransition();
			return;
		}
		auto physics2D = Physics2DSystem::Create(Utils::MakePhysics2DSpecification(specification, *PendingScene));
		if (!physics2D)
		{
			ReportSessionError(physics2D.error(), transition);
			physics->reset();
			ClearPendingTransition();
			return;
		}
		// M23 (decision 29): the new scene's animation, after its physics, as at the start: M57's ground probes query that
		// physics (Docs/Decisions/0077-m57-ik-and-additive-layers.md decision 3G).
		Result<Scope<AnimationSystem>> animation =
			AnimationSystem::Create({ .RuntimeScene = PendingScene.get(), .Assets = Assets, .Physics = physics->get() });
		if (!animation)
		{
			ReportSessionError(animation.error(), transition);
			physics2D->reset();
			physics->reset();
			ClearPendingTransition();
			return;
		}
		// M30 (decision 11): the new scene's navigation, which reads only its mesh; M73 (decision 3E): its passages synced once,
		// without an event, before the new scene's first startup callback.
		Scope<NavigationWorld> navigation = Utils::CreateSceneNavigation(*PendingScene, Assets);
		if (navigation != nullptr)
			static_cast<void>(SyncNavigationPassages(*PendingScene, *navigation));
		ReplacingScene = true;
		if (Scripts != nullptr)
			Scripts->Stop();
		// OnDestroy may request quit or hit a fatal budget error. Do not enter another scene after either request.
		if (QuitRequest.has_value() || FatalStop)
		{
			// The candidate physics systems own signal connections into PendingScene. Disconnect them while that
			// registry still exists, just as the committed session destroys physics before its scene.
			physics2D->reset();
			physics->reset();
			ClearPendingTransition();
			ReplacingScene = false;
			return;
		}
		Physics->SetEventListener(nullptr);
		Physics2D->SetEventListener(nullptr);
		Animation->SetEventListener(nullptr);
		Scripts.reset();
		// M28 (Docs/Decisions/0043-m28-game-services.md decision 9): the mix belongs to the session, so the replaced scene's
		// system hands it over instead of restoring the mix recorded before the session (M56: its filters and sends too).
		const std::optional<AudioMix> sessionMix = SceneAudio != nullptr ? SceneAudio->TakeMix() : std::nullopt;
		SceneAudio.reset();
		Animation.reset();
		SpriteAnimation.reset();
		Physics2D.reset();
		Physics.reset();
		// M67 (decision 3A): the replaced scene's ledger passes to the new scene's, whose next release keeps what its islands use
		// and releases the rest; ended while the replaced scene is still the system's.
		static_cast<void>(SubScenes->ReleaseAll(*RuntimeScene, PendingSubScenes.get()));
		RuntimeScene = std::move(PendingScene);
		TrackWorldChanges();
		Physics = std::move(*physics);
		Physics2D = std::move(*physics2D);
		SpriteAnimation = std::move(*spriteAnimation);
		Animation = std::move(*animation);
		Navigation = std::move(navigation);
		// M50: the new scene's sub-scenes; a request of the replaced scene goes with it.
		SubScenes = std::move(PendingSubScenes);
		SubSceneEvents = std::move(PendingSubSceneEvents);
		Parameters = std::move(PendingParameters);
		CurrentDocument = std::move(PendingDocument);
		CurrentSceneAsset = PendingSceneAsset;
		CurrentSourcePath = std::move(PendingSourcePath);
		CurrentIsStartDocument = CurrentIsStartDocument && reload;
		ClearPendingTransition();
		ENGINE_CORE_VERIFY(SceneGeneration != std::numeric_limits<uint64_t>::max(), "Session scene generation exhausted");
		++SceneGeneration;
		DebugDraw.Clear();
		LastExtraction = {};
		ExtractionErrorLogged = false;
		GameViewOrigin.reset(); // M68
		// M22 (C22.2, decision 24): the replaced scene's focus, hover, press and queued UI events go with it, before the new
		// scene's scripts start. Decision 3 (the review of W22.2): the new scene is laid out before its startup callbacks, so
		// the Ui module never reads the replaced scene's layout from them, and again once they ran (below).
		Ui.ResetInteraction();
		Ui.LayoutStep(*RuntimeScene, GetUiSceneResolution());
		UpdateTransforms();
		RecordReferenceTransforms();
		if (Audio != nullptr)
		{
			// M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3G): the new scene's physics occludes.
			SceneAudio = CreateScope<AudioSystem>(*RuntimeScene,
				AudioSystemSpecification{ .Audio = Audio, .Assets = Assets, .Physics = Physics.get(), .Occlusion = &AudioOcclusion });
			if (sessionMix.has_value())
				SceneAudio->AdoptMix(*sessionMix);
			else
				SceneAudio->InitializeMix();
			AudioHeld = true;
			ApplyAudioRunState();
			// M35 (decision 3): the world pause outlives the scene, so the new scene's voices follow it from the start.
			ApplyWorldPauseToAudio();
		}
		ReplacingScene = false;
		// ADR 0038 decision 14: the new scene's startup callbacks run as a session's do, in the step view of the tick the
		// frame ended with and with the fixed delta, so what they read does not depend on how the frame grouped its ticks;
		// the frame's state comes back for what runs between frames (an evaluation).
		const ScriptFrameState frameState = ScriptFrame;
		ScriptFrame = { .Phase = InputPhase::Step, .Tick = Tick, .Frame = FrameIndex, .DeltaTime = FixedDelta, .FixedDeltaTime = FixedDelta, .TimeScale = TimeScale, .InterpolationAlpha = 1.0f, .WorldPaused = WorldPaused, .WorldHeldTicks = GetWorldHeldTicks() };
		const Status prepared = PrepareScripts();
		if (!prepared)
		{
			ReportSessionError(prepared.error(), transition);
			StopAfterSessionError();
		}
		else
			StartScripts(transition);
		ScriptFrame = frameState;
		if (SceneAudio != nullptr)
			SceneAudio->Start();
		// M22 (decision 3): the new scene as its startup callbacks left it is the current layout before the next step, its
		// world transforms first brought up to date, so a World canvas they moved is laid out where it is drawn (the
		// milestone review; the next InterpolationSnapshot would make the same update, so nothing else changes).
		if (RuntimeScene->GetRevision() != TransformRevision)
			UpdateTransforms();
		Ui.LayoutStep(*RuntimeScene, GetUiSceneResolution());
	}

	void PlaySession::State::EnterPhase(PlaySession& session, PlaySessionPhase phase, uint64_t tick) const
	{
		if (Observer != nullptr)
			Observer->OnPhase(session, phase, tick);
	}

	void PlaySession::State::UpdateTransforms()
	{
		static_cast<void>(TransformSystem::Update(*RuntimeScene));
		TransformRevision = RuntimeScene->GetRevision();
	}

	void PlaySession::State::TrackWorldChanges()
	{
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3A): a Render list, so the interpolation snapshot
		// also takes the entities whose precise translation alone changed; the reference detection still compares float matrices.
		WorldChanges = RuntimeScene->OpenWorldChangeList(WorldChangeListKind::Render);
		SnapshotChanges.clear();
		ReferenceChanges.clear();
		SnapshotChangesAll = true;
		ReferenceChangesAll = true;
		DisabledSnapshotStructure.reset();
	}

	void PlaySession::State::PullWorldChanges()
	{
		const size_t start = SnapshotChanges.size();
		if (!RuntimeScene->TakeWorldChanges(WorldChanges, SnapshotChanges))
		{
			SnapshotChanges.clear();
			ReferenceChanges.clear();
			SnapshotChangesAll = true;
			ReferenceChangesAll = true;
			return;
		}
		ReferenceChanges.insert(ReferenceChanges.end(), SnapshotChanges.begin() + static_cast<std::ptrdiff_t>(start), SnapshotChanges.end());
		// The scene's own bound (Scene::TakeWorldChanges): a paused session whose views still refresh (ExtractView) collects
		// changes it consumes at the next step only, so a list longer than four entries an entity, at least 4,096, stands for
		// every entity instead.
		const size_t capacity = std::max<size_t>(4096, 4 * RuntimeScene->GetEntityCount());
		if (SnapshotChanges.size() > capacity)
		{
			SnapshotChanges.clear();
			SnapshotChangesAll = true;
		}
		if (ReferenceChanges.size() > capacity)
		{
			ReferenceChanges.clear();
			ReferenceChangesAll = true;
		}
	}

	void PlaySession::State::TakeInterpolationSnapshot()
	{
		if (RuntimeScene->GetRevision() != TransformRevision)
			UpdateTransforms();
		PullWorldChanges();
		entt::registry& registry = RuntimeScene->GetRegistry();
		// M43: only the entities whose world matrix changed since the last snapshot; every other one's previous matrix
		// already equals its current one.
		if (SnapshotChangesAll)
		{
			for (const auto [entity, world] : registry.view<WorldTransformComponent>().each())
				registry.emplace_or_replace<PreviousWorldTransformComponent>(entity, world.Matrix, world.Translation);
			SnapshotChangesAll = false;
		}
		else
		{
			for (const entt::entity entity : SnapshotChanges)
			{
				if (!registry.valid(entity))
					continue;
				if (const WorldTransformComponent* world = registry.try_get<WorldTransformComponent>(entity))
					registry.emplace_or_replace<PreviousWorldTransformComponent>(entity, world->Matrix, world->Translation);
			}
		}
		SnapshotChanges.clear();
		registry.clear<InterpolationResetTag>();
		// M43: the effectively disabled entities change only with the structure (DisabledTag, reparenting, creation).
		if (DisabledSnapshotStructure != RuntimeScene->GetStructureRevision())
		{
			registry.clear<SessionDisabledAtSnapshotTag>();
			for (const entt::entity entity : registry.view<HierarchyDisabledTag>())
				registry.emplace<SessionDisabledAtSnapshotTag>(entity);
			DisabledSnapshotStructure = RuntimeScene->GetStructureRevision();
		}
	}

	void PlaySession::State::RecordReferenceTransforms()
	{
		PullWorldChanges();
		entt::registry& registry = RuntimeScene->GetRegistry();
		// M43: only the entities whose world matrix changed since the references were recorded.
		if (ReferenceChangesAll)
		{
			for (const auto [entity, world] : registry.view<WorldTransformComponent>(entt::exclude<PendingDestroyTag>).each())
				registry.emplace_or_replace<SessionReferenceTransform>(entity, world.Matrix);
			ReferenceChangesAll = false;
		}
		else
		{
			for (const entt::entity entity : ReferenceChanges)
			{
				if (!registry.valid(entity) || registry.all_of<PendingDestroyTag>(entity))
					continue;
				if (const WorldTransformComponent* world = registry.try_get<WorldTransformComponent>(entity))
					registry.emplace_or_replace<SessionReferenceTransform>(entity, world->Matrix);
			}
		}
		ReferenceChanges.clear();
	}

	void PlaySession::State::TagWritesOutsideSteps(bool record)
	{
		PullWorldChanges();
		entt::registry& registry = RuntimeScene->GetRegistry();
		const auto tag = [&registry, record](entt::entity entity, const glm::mat4& world)
		{
			const SessionReferenceTransform* reference = registry.try_get<SessionReferenceTransform>(entity);
			if (reference == nullptr || reference->Matrix != world)
				registry.emplace_or_replace<InterpolationResetTag>(entity);
			if (record)
				registry.emplace_or_replace<SessionReferenceTransform>(entity, world);
		};
		// M43: only the entities whose world matrix changed since the references were recorded can differ from them; one
		// written to the same bits still equals its reference and is not tagged.
		if (ReferenceChangesAll)
		{
			for (const auto [entity, world] : registry.view<WorldTransformComponent>(entt::exclude<PendingDestroyTag>).each())
				tag(entity, world.Matrix);
			if (record)
				ReferenceChangesAll = false;
		}
		else
		{
			for (const entt::entity entity : ReferenceChanges)
			{
				if (!registry.valid(entity) || registry.all_of<PendingDestroyTag>(entity))
					continue;
				if (const WorldTransformComponent* world = registry.try_get<WorldTransformComponent>(entity))
					tag(entity, world->Matrix);
			}
		}
		if (record)
			ReferenceChanges.clear();
		for (const entt::entity entity : registry.view<SessionDisabledAtSnapshotTag>(entt::exclude<HierarchyDisabledTag, PendingDestroyTag>))
			registry.emplace_or_replace<InterpolationResetTag>(entity);
	}

	void PlaySession::State::StepPhysics(PlaySession& session, uint64_t tick, const SimStep& step)
	{
		ENGINE_PROFILE_SCOPE("PlaySession::Physics");
		PhysicsSystem& physics = *Physics;
		Physics2DSystem& physics2D = *Physics2D;
		EnterPhase(session, PlaySessionPhase::PhysicsPreStep, tick);
		physics.PreStep(step);
		EnterPhase(session, PlaySessionPhase::PhysicsStep, tick);
		physics.Step(step);
		EnterPhase(session, PlaySessionPhase::PhysicsPostStep, tick);
		physics.PostStep(step);
		// M21 (decision 10): the 2D world after the 3D one. Its pre-step reads cached world matrices and detects teleports
		// from local writes, so the transform update runs first when the 3D post-step may have changed a transform: when the
		// scene holds 2D components and the 3D world holds a body or a character (whose write-back and callbacks write
		// transforms) or the scene changed since the last update. A scene without 2D components skips it, so every 3D game
		// steps as before.
		EnterPhase(session, PlaySessionPhase::Physics2DPreStep, tick);
		if (Utils::HoldsPhysics2DComponents(*RuntimeScene))
		{
			const PhysicsSystemStats stats3D = physics.GetStats();
			if (stats3D.BodyCount != 0 || stats3D.CharacterCount != 0 || RuntimeScene->GetRevision() != TransformRevision)
				UpdateTransforms();
		}
		physics2D.PreStep(step);
		EnterPhase(session, PlaySessionPhase::Physics2DStep, tick);
		physics2D.Step(step);
		EnterPhase(session, PlaySessionPhase::Physics2DPostStep, tick);
		physics2D.PostStep(step);
	}

	void PlaySession::State::ApplyWorldPauseRequest()
	{
		if (!PendingWorldPause.has_value())
			return;
		const WorldPauseRequest request = *PendingWorldPause;
		PendingWorldPause.reset();
		// M63 (decision 3G): a world pause taking effect ends the running rumble requests; one made while the world is paused
		// (a pause menu's own feedback) runs.
		if (request.Paused && !WorldPaused)
			EndRumble();
		WorldPaused = request.Paused;
		if (request.Paused)
			WorldPauseSoundsInForce = request.Sounds;
		ApplyWorldPauseToAudio();
	}

	void PlaySession::State::ApplyWorldPauseToAudio()
	{
		// M35 (decision 3): Pause holds the world's voices (every group's but Music and Ui since M40,
		// Docs/Decisions/0057-m40-music.md decision 14) while the world is paused; Finish lets them play on, as a world that
		// is not paused does.
		if (SceneAudio != nullptr)
			SceneAudio->SetWorldPaused(WorldPaused && WorldPauseSoundsInForce == WorldPauseSounds::Pause);
	}

	void PlaySession::State::RefreshViewState()
	{
		if (RuntimeScene->GetRevision() != TransformRevision)
			UpdateTransforms();
		TagWritesOutsideSteps(false);
	}

	void PlaySession::State::RunFramePhase(PlaySession& session, const FrameTime& frame)
	{
		if (FatalStop)
		{
			ConsumeRequests();
			return;
		}
		// M60 (decision 3B): the photos written and loaded since the last frame phase, before any script reads their state.
		Photos->BeginFrame();
		const uint64_t tick = Tick;
		const auto alpha = static_cast<float>(frame.Alpha);
		Scene& scene = *RuntimeScene;
		const bool play = Mode == PlayMode::Play;
		scene.SetInterpolationAlpha(alpha);
		// M35 (decision 2): the frame phase runs with the world pause the last fixed step applied (a request since waits for
		// the next fixed step), so OnUpdate and OnLateUpdate reach only the behaviours that run while the world is paused.
		ScriptFrame = { .Phase = InputPhase::Frame, .Tick = tick, .Frame = FrameIndex, .DeltaTime = frame.DeltaTime, .FixedDeltaTime = FixedDelta, .TimeScale = TimeScale, .InterpolationAlpha = alpha, .WorldPaused = WorldPaused, .WorldHeldTicks = GetWorldHeldTicks() };

		EnterPhase(session, PlaySessionPhase::LatchFrame, tick);
		// W-CLOCK (Docs/Decisions/0033-m22-contract.md decision 12): live play previews the device input queued for the next
		// tick in the frame view; lockstep and recording sessions latch the frame view of the applied ticks only, so a
		// recording replays with the frame views its ticks gave.
		Input.SetFramePreview(!Lockstep && (Recorder == nullptr || !Recorder->IsRecording()));
		Input.LatchFrame();
		// No start flush here (ADR 0038 decision 14): an instance created since the last fixed step starts in the next fixed
		// step's, so its OnStart reads that tick's input and delta and its requests flush there, however the frame grouped
		// its ticks; until then OnUpdate and OnLateUpdate pass it by.
		if (play)
		{
			EnterPhase(session, PlaySessionPhase::Update, tick);
			Scripts->Update();
			EnterPhase(session, PlaySessionPhase::LateUpdate, tick);
			Scripts->LateUpdate();
		}
		EnterPhase(session, PlaySessionPhase::FrameDestroyFlush, tick);
		FlushDestroyed();
		EnterPhase(session, PlaySessionPhase::FrameTransformUpdate, tick);
		UpdateTransforms();
		TagWritesOutsideSteps(true);
		EnterPhase(session, PlaySessionPhase::FrameUiLayout, tick);
		Ui.LayoutFrame(scene, GetUiSceneResolution());
		if (play)
		{
			EnterPhase(session, PlaySessionPhase::AudioUpdate, tick);
			UpdateAudio(frame.DeltaTime);
			UpdateRumble();
		}
		// M26 (decision 6): the particles, one fixed step per tick run since each emitter's last phase, in Play and Simulate,
		// whether or not the game view is extracted; it writes nothing the state hash covers. M35 (decision 2): they are the
		// world's, so they step on the world's clock and hold while the world is paused (the ticks the world ran before the
		// pause took effect step at the first phase after it resumes).
		if (!WorldPaused)
		{
			EnterPhase(session, PlaySessionPhase::Particles, tick);
			Particles->Step(scene, WorldTick);
		}
		EnterPhase(session, PlaySessionPhase::RenderExtraction, tick);
		if (ExtractionEnabled)
			ExtractGameView(alpha);

		scene.SetInterpolationAlpha(1.0f);
		LastFrameAlpha = alpha;
		++FrameIndex;
		// M43: the last tick's window closes with its frame phase.
		if (TickWorkOpen)
		{
			LastTickWork = PlaySessionTickWork{ .TransformsUpdated = scene.GetTransformsUpdated() - std::min(TickWorkTransformsStart, scene.GetTransformsUpdated()),
				.EntitiesVisited = scene.GetEntitiesVisited() - std::min(TickWorkVisitsStart, scene.GetEntitiesVisited()),
				.StaticCellRebuilds = scene.GetStaticCellRebuilds() - std::min(TickWorkRebuildsStart, scene.GetStaticCellRebuilds()) };
			TickWorkOpen = false;
		}
		// M60 (decision 3B): one waiting photo, after the game view's extraction and before the scene's requests are consumed
		// (a Scene.Load's replacement keeps the album), so it shows the frame the game view shows; not a phase of its own.
		ServePhoto(session);
		ConsumeRequests();
	}

	void PlaySession::State::ServePhoto(PlaySession& session)
	{
		Photos->ServeNext([this, &session](const PhotoRequest& request) -> Result<PhotoCapture>
		{
			if (Host == nullptr)
				return MakeError(ErrorCode::Unsupported, "the session has no host to capture its view");
			return Host->CapturePhoto(session, MakePhotoExtractionRequest(request, glm::uvec2(ViewWidth, ViewHeight), Project));
		});
	}

	void PlaySession::State::ExtractGameView(float alpha)
	{
		++ExtractionCount;
		// M60 (decision 3B): the photos the UI shows, as far as the album has them.
		Photos->ResolveShown(Ui.GetPresentationImages(), ShownPhotos);
		const RenderExtractionRequest request{ .Camera = RenderCameraSource::Primary,
			.CameraEntity = UUID(),
			.ExplicitCamera = ExplicitRenderCamera{},
			.Width = ViewWidth,
			.Height = ViewHeight,
			.Alpha = alpha,
			.SimulationTime = GetRenderTime(alpha),
			.Quality = { .ShadowMapSize = Project.Rendering.ShadowMapSize,
				.SsaoHalfResolution = Project.Rendering.SsaoHalfResolution,
				.MaxShadedLights = Project.Rendering.MaxShadedLights,
				.SsrHalfResolution = Project.Rendering.SsrHalfResolution },
			.SortingLayers = Project.SortingLayers.Layers,
			.RenderLayers = Project.RenderLayers.Layers, // M52
			// M22 (C22.2, decision 25): the widgets' tints follow the session's interaction state.
			.UiInteraction = &Ui.GetInteraction(),
			.UiPresentation = &Ui.GetPresentationTexts(),
			.UiPresentationImages = &ShownPhotos,
			.PreviousOrigin = GameViewOrigin }; // M68
		Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(*RuntimeScene, request);
		if (snapshot)
		{
			// M68 (decision 3C): the scripts' debug drawings, absolute, enter the snapshot rebased into its render space.
			AppendRebasedDebugDraw(snapshot->DebugDraw, DebugDraw, snapshot->Origin);
			GameViewOrigin = snapshot->Origin;
			LastExtraction = std::move(*snapshot);
			return;
		}
		// The game view keeps its previous snapshot; the session keeps running. Reported once, not every frame.
		if (!ExtractionErrorLogged)
		{
			ENGINE_CORE_WARN("The game view of the play session could not be extracted (it keeps showing its previous view): {}", snapshot.error());
			ExtractionErrorLogged = true;
		}
	}

	UiInputFrame PlaySession::State::MakeUiInputFrame() const
	{
		const InputState& devices = Input.GetDevices();
		constexpr InputPhase Step = InputPhase::Step;
		// C22.3 (decisions 46 and 47): the text latch's characters and the editing keys, whether navigation is on or not.
		UiInputFrame frame{ .Pointer = MapViewPointToScenePoint(GetUiOutputMapping(), devices.GetMousePosition(Step)),
			.PointerDown = devices.IsMouseButtonDown(Step, MouseButton::Left),
			.PointerPressed = devices.WasMouseButtonPressed(Step, MouseButton::Left),
			.PointerReleased = devices.WasMouseButtonReleased(Step, MouseButton::Left),
			.Scroll = devices.GetScrollDelta(Step),
			.Text = std::string(Input.GetText(Step)),
			.TextKeys = Utils::GetUiTextKeys(devices) };
		// C22.3 (Docs/Decisions/0033-m22-contract.md decision 50): the pointer's ray through the primary camera at its simulated
		// pose, cast only while the current layout holds a World canvas (none otherwise, so a scene without one hashes as before).
		const bool hasWorldCanvas = std::ranges::any_of(Ui.GetLayout().Canvases, [](const UiCanvasLayout& canvas)
		{
			return canvas.RenderMode == UiCanvasRenderMode::World;
		});
		if (hasWorldCanvas)
			frame.Ray = ComputeUiPointerRay(*RuntimeScene, frame.Pointer, GetUiSceneResolution(), Project.RenderLayers.Layers); // M52: its layers
		if (!Project.Ui.Navigation)
			return frame;

		// A command a gamepad button binding pressed also goes to GamepadNavigation (C22.3), and one a control other than a
		// text-editing key pressed to NonEditingNavigation (the milestone review), which a focused text input keeps.
		const bool shift = devices.IsKeyDown(Step, Key::LeftShift) || devices.IsKeyDown(Step, Key::RightShift);
		for (const Utils::UiCommandControls& command : UiCommands)
		{
			bool pressed = false;
			bool pressedByGamepad = false;
			bool pressedByNonEditing = false;
			for (const InputBinding::Control& control : command.Controls)
			{
				if (!Utils::WasUiControlPressed(devices, control))
					continue;
				pressed = true;
				pressedByGamepad = pressedByGamepad || std::holds_alternative<GamepadButton>(control);
				pressedByNonEditing = pressedByNonEditing || !Utils::IsUiTextEditingControl(control);
			}
			if (!pressed)
				continue;
			const UiNavigation navigation = command.Command == UiNavigation::Next && shift ? UiNavigation::Previous : command.Command;
			frame.Navigation |= navigation;
			if (pressedByGamepad)
				frame.GamepadNavigation |= navigation;
			if (pressedByNonEditing)
				frame.NonEditingNavigation |= navigation;
		}
		if (!Project.Ui.StickNavigation)
			return frame;

		// The stick that reaches farthest, compared by squared length (correctly rounded products and sums, no square root).
		float farthest = 0.0f;
		for (uint32_t gamepad = 0; gamepad < MaxGamepads; ++gamepad)
		{
			if (!devices.IsGamepadConnected(Step, gamepad))
				continue;
			const glm::vec2 stick(devices.GetGamepadAxis(Step, gamepad, GamepadAxis::LeftX),
				devices.GetGamepadAxis(Step, gamepad, GamepadAxis::LeftY));
			const float reach = stick.x * stick.x + stick.y * stick.y;
			if (reach > farthest)
			{
				farthest = reach;
				frame.Stick = stick;
			}
		}
		return frame;
	}

	void PlaySession::State::UpdateAudio(double deltaSeconds)
	{
		// M12 audio hook (§5.7 frame phase step 3, §10.1): the first phase releases the voices held since Create; then the
		// listener and sources; then, while the session owns audio time, one tick of frames for every tick run since the last
		// pull (one per Tick, 0 to MaxStepsPerFrame per frame of a ScriptedClock test run). M40 (decision 5): the first phase
		// releases the music's start hold too, and the music takes its snapshot after the pulls.
		if (SceneAudio == nullptr)
			return;
		if (AudioHeld || MusicHeld)
		{
			AudioHeld = false;
			MusicHeld = false;
			ApplyAudioRunState();
		}
		SceneAudio->Update(deltaSeconds);
		if (AudioTimeOwned)
		{
			for (; AudioTick < Tick; ++AudioTick)
				Audio->AdvanceSimulationTick();
		}
		if (Music != nullptr)
			Music->Update();
	}

	void PlaySession::State::UpdateRumble()
	{
		// A live session (no test run, lockstep or recording, with a host, not paused) drives its host's pads; a fixed-view or
		// paused one never drives them, and stops once the pads it drove while it was live.
		const bool live = !IsFixedView() && Host != nullptr && !(Paused && !Lockstep);
		for (uint32_t gamepad = 0; gamepad < MaxGamepads; ++gamepad)
		{
			std::optional<RumbleRequest>& request = Rumble[gamepad];
			if (request.has_value() && request->EndTick <= Tick)
				request.reset();
			if (live && request.has_value())
				RumbleDriven[gamepad] = Host->SetGamepadRumble(gamepad, request->Low, request->High).has_value();
			else
				StopDrivenRumble(gamepad);
		}
	}

	void PlaySession::State::StopDrivenRumble(uint32_t gamepad)
	{
		if (!RumbleDriven[gamepad])
			return;
		RumbleDriven[gamepad] = false;
		if (Host == nullptr)
			return;
		if (const Status stopped = Host->SetGamepadRumble(gamepad, 0.0f, 0.0f); !stopped)
			ENGINE_CORE_WARN("Gamepad {}'s rumble did not stop: {}", gamepad, stopped.error().ToString());
	}

	void PlaySession::State::EndRumble()
	{
		for (uint32_t gamepad = 0; gamepad < MaxGamepads; ++gamepad)
		{
			Rumble[gamepad].reset();
			StopDrivenRumble(gamepad);
		}
	}

	void PlaySession::State::ApplyAudioRunState()
	{
		if (SceneAudio == nullptr)
			return;
		const bool voicesPaused = AudioHeld || (Paused && !Lockstep);
		const bool musicPaused = MusicHeld || (Paused && !Lockstep);
		if (voicesPaused)
			SceneAudio->SetPaused(true);
		if (musicPaused && Music != nullptr)
			Music->SetPaused(true);
		SetAudioTimeOwned(Lockstep || TestRunAudioTime);
		if (!voicesPaused)
			SceneAudio->SetPaused(false);
		if (!musicPaused && Music != nullptr)
			Music->SetPaused(false);
	}

	void PlaySession::State::SetAudioTimeOwned(bool owned)
	{
		if (Audio == nullptr || owned == AudioTimeOwned)
			return;
		if (owned)
		{
			Audio->BeginSimulationTime(Project.Simulation.FixedHz);
			AudioTick = Tick;
		}
		else
		{
			Audio->EndSimulationTime();
		}
		AudioTimeOwned = owned;
	}

	std::string_view PlaySessionPhaseToString(PlaySessionPhase phase)
	{
		switch (phase)
		{
			case PlaySessionPhase::InterpolationSnapshot:   return "InterpolationSnapshot";
			case PlaySessionPhase::ApplyInput:              return "ApplyInput";
			case PlaySessionPhase::TextLatch:               return "TextLatch";
			case PlaySessionPhase::UiInput:                 return "UiInput";
			case PlaySessionPhase::SubScenes:               return "SubScenes";
			case PlaySessionPhase::StartFlush:              return "StartFlush";
			case PlaySessionPhase::UiEvents:                return "UiEvents";
			case PlaySessionPhase::FixedUpdate:             return "FixedUpdate";
			case PlaySessionPhase::Tasks:                   return "Tasks";
			case PlaySessionPhase::NativeStep:              return "NativeStep";
			case PlaySessionPhase::SpriteAnimation:         return "SpriteAnimation";
			case PlaySessionPhase::AnimationSystem:         return "AnimationSystem";
			case PlaySessionPhase::NavigationAgents:        return "NavigationAgents";
			case PlaySessionPhase::PreStepTransformUpdate:  return "PreStepTransformUpdate";
			case PlaySessionPhase::PhysicsPreStep:          return "PhysicsPreStep";
			case PlaySessionPhase::PhysicsStep:             return "PhysicsStep";
			case PlaySessionPhase::PhysicsPostStep:         return "PhysicsPostStep";
			case PlaySessionPhase::Physics2DPreStep:        return "Physics2DPreStep";
			case PlaySessionPhase::Physics2DStep:           return "Physics2DStep";
			case PlaySessionPhase::Physics2DPostStep:       return "Physics2DPostStep";
			case PlaySessionPhase::DestroyFlush:            return "DestroyFlush";
			case PlaySessionPhase::PostStepTransformUpdate: return "PostStepTransformUpdate";
			case PlaySessionPhase::UiLayout:                return "UiLayout";
			case PlaySessionPhase::LatchFrame:              return "LatchFrame";
			case PlaySessionPhase::Update:                  return "Update";
			case PlaySessionPhase::LateUpdate:              return "LateUpdate";
			case PlaySessionPhase::FrameDestroyFlush:       return "FrameDestroyFlush";
			case PlaySessionPhase::FrameTransformUpdate:    return "FrameTransformUpdate";
			case PlaySessionPhase::FrameUiLayout:           return "FrameUiLayout";
			case PlaySessionPhase::AudioUpdate:             return "AudioUpdate";
			case PlaySessionPhase::Particles:               return "Particles";
			case PlaySessionPhase::RenderExtraction:        return "RenderExtraction";
		}

		ENGINE_CORE_ASSERT(false, "Unknown PlaySessionPhase {}", std::to_underlying(phase));
		return "Unknown";
	}

	std::optional<glm::vec2> MapToViewCoordinates(const glm::vec2& position, const glm::vec2& displayMin, const glm::vec2& displaySize,
		const glm::uvec2& viewSize)
	{
		if (viewSize.x == 0 || viewSize.y == 0)
			return std::nullopt;
		glm::dvec2 mapped(0.0);
		for (int axis = 0; axis < 2; ++axis)
		{
			if (!std::isfinite(position[axis]) || !std::isfinite(displayMin[axis]) || !std::isfinite(displaySize[axis]) || !(displaySize[axis] > 0.0f))
				return std::nullopt;
			mapped[axis] = (static_cast<double>(position[axis]) - displayMin[axis]) / displaySize[axis] * viewSize[axis];
			if (!std::isfinite(mapped[axis]) || std::abs(mapped[axis]) > static_cast<double>(std::numeric_limits<float>::max()))
				return std::nullopt;
		}
		return glm::vec2(mapped);
	}

	std::optional<glm::vec2> MapImageToViewCoordinates(const glm::vec2& position, const glm::vec2& displayMin, const glm::vec2& displaySize,
		const glm::uvec2& imageSize, const glm::uvec2& viewSize, const RenderOutputSettings& output)
	{
		if (imageSize.x == 0 || imageSize.y == 0 || viewSize.x == 0 || viewSize.y == 0)
			return std::nullopt;
		const RenderOutputMapping image = ComputeRenderOutputMapping(imageSize.x, imageSize.y, output);
		const RenderOutputMapping view = ComputeRenderOutputMapping(viewSize.x, viewSize.y, output);
		if (imageSize == viewSize || (image.IsIdentity() && view.IsIdentity()))
			return MapToViewCoordinates(position, displayMin, displaySize, viewSize);
		const glm::dvec2 imageOffset(image.OffsetX, image.OffsetY);
		const glm::dvec2 viewOffset(view.OffsetX, view.OffsetY);
		const glm::dvec2 imageScene(image.SceneWidth, image.SceneHeight);
		const glm::dvec2 viewScene(view.SceneWidth, view.SceneHeight);
		glm::dvec2 mapped(0.0);
		for (int axis = 0; axis < 2; ++axis)
		{
			if (!std::isfinite(position[axis]) || !std::isfinite(displayMin[axis]) || !std::isfinite(displaySize[axis]) || !(displaySize[axis] > 0.0f))
				return std::nullopt;
			// The image's pixels, its scene point (MapViewPointToScenePoint, in double), the view's scene resolution (the
			// same under a PixelPerfectCamera, so unchanged), then the view's pixels.
			const double inImage = (static_cast<double>(position[axis]) - displayMin[axis]) / displaySize[axis] * imageSize[axis];
			const double scene = (inImage - imageOffset[axis]) / image.Scale * viewScene[axis] / imageScene[axis];
			mapped[axis] = scene * view.Scale + viewOffset[axis];
			if (!std::isfinite(mapped[axis]) || std::abs(mapped[axis]) > static_cast<double>(std::numeric_limits<float>::max()))
				return std::nullopt;
		}
		return glm::vec2(mapped);
	}

	glm::uvec2 GetDeterministicViewSize(const WindowSettings& window)
	{
		return { std::max(window.Width, 1u), std::max(window.Height, 1u) };
	}

	Result<PhotoCapture> IPlaySessionHost::CapturePhoto(PlaySession& /*session*/, const RenderExtractionRequest& /*request*/)
	{
		return MakeError(ErrorCode::Unsupported, "the host renders nothing, so it takes no photos");
	}

	PlaySession::PlaySession(ConstructionKey /*key*/)
		: m_State(CreateScope<State>(*this))
	{
	}

	PlaySession::~PlaySession()
	{
		// M63 (decision 3G): the session's end stops the pads it drove.
		m_State->EndRumble();
		m_State->ReplacingScene = true;
		if (m_State->Scripts != nullptr)
			m_State->Scripts->Stop();
		if (m_State->Physics != nullptr)
			m_State->Physics->SetEventListener(nullptr);
		if (m_State->Physics2D != nullptr)
			m_State->Physics2D->SetEventListener(nullptr);
		if (m_State->Animation != nullptr)
			m_State->Animation->SetEventListener(nullptr);
		m_State->Scripts.reset();
		// M12 (§10.2 Stop): the AudioSystem releases its voices and restores the group volumes while the scene exists, and
		// only then does the engine's time go back to the device, so the device never plays a voice of the ended session.
		// M40 (decision 5): the music releases its voices first, before the mix is restored.
		m_State->Music.reset();
		m_State->SceneAudio.reset();
		m_State->SetAudioTimeOwned(false);
	}

	Result<Scope<PlaySession>> PlaySession::Create(const PlaySessionSpecification& specification, const Json& sceneDocument)
	{
		return Create(specification, CreateRef<const Json>(sceneDocument));
	}

	Result<Scope<PlaySession>> PlaySession::Create(const PlaySessionSpecification& specification, Ref<const Json> sceneDocument)
	{
		ENGINE_TRY_ASSIGN(auto session, Prepare(specification, std::move(sceneDocument)));
		session->Activate();
		return session;
	}

	Result<Scope<PlaySession>> PlaySession::Prepare(const PlaySessionSpecification& specification, const Json& sceneDocument)
	{
		return Prepare(specification, CreateRef<const Json>(sceneDocument));
	}

	Result<Scope<PlaySession>> PlaySession::Prepare(const PlaySessionSpecification& specification, Ref<const Json> startDocument)
	{
		if (startDocument == nullptr)
			return MakeError(ErrorCode::InvalidArgument, "a play session needs a scene document");
		const Json& sceneDocument = *startDocument;
		ENGINE_TRY(Utils::ValidateSpecification(specification));
		const uint32_t maxEntities = specification.Project.Simulation.MaxEntities;

		// A document over the cap does not start (§5.7); counted before anything is loaded.
		if (const std::optional<JsonReader> entities = JsonReader(sceneDocument).FindMember("Entities"); entities.has_value() && entities->IsArray())
		{
			const size_t count = entities->GetArraySize().value_or(0);
			if (count > maxEntities)
				return Utils::MakeSceneOverLimitError(maxEntities, count);
		}

		Result<PlayInput> input = PlayInput::Create(specification.Project.Input);
		if (!input)
			return std::unexpected(std::move(input).error().WithContext("while starting the play session"));
		// M22 (C22.2, decision 30): the Ui settings' bindings, keys and gamepad buttons only.
		ENGINE_TRY_ASSIGN(Utils::UiCommandBindings uiCommands, Utils::ResolveUiCommands(specification.Project.Ui));

		Scope<PlaySession> session = CreateScope<PlaySession>(ConstructionKey());
		State& state = *session->m_State;
		state.Registry = specification.Registry;
		state.Assets = specification.Assets;
		state.Observer = specification.Observer;
		state.Jobs = specification.Jobs;
		if (specification.SubSceneOwners != nullptr)
			state.SubSceneOwners = specification.SubSceneOwners;
		state.Mode = specification.Mode;
		state.Seed = specification.Seed;
		state.Serial = specification.Serial;
		state.Project = specification.Project;
		state.AudioOcclusion = Utils::MakeAudioOcclusionModel(state.Project);
		state.FixedDelta = 1.0 / static_cast<double>(specification.Project.Simulation.FixedHz);
		state.IdGenerator = UUIDGenerator::CreateDeterministic(specification.Seed);
		state.Stream.Seed(specification.Seed);
		state.Input = std::move(*input);
		// M63 (Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3C): the player's bindings, in name order; one the
		// session's actions refuse is dropped, logged and named by the load error after the host's own problem.
		{
			std::vector<const InputActionDefinition*> bindings;
			for (const InputActionDefinition& definition : specification.InputBindings)
				bindings.push_back(&definition);
			std::ranges::stable_sort(bindings, std::ranges::less{}, [](const InputActionDefinition* definition)
			{
				return std::string_view(definition->Name);
			});
			std::optional<std::string> loadError = specification.InputBindingsLoadError;
			for (const InputActionDefinition* definition : bindings)
			{
				const Status applied = state.Input.SetActionBindings(*definition);
				if (applied.has_value())
					continue;
				const std::string reason = std::format("the player's bindings of action '{}' are not applied: {}", definition->Name, applied.error().ToString());
				ENGINE_CORE_WARN("{}", reason);
				loadError = loadError.has_value() ? std::format("{}; {}", *loadError, reason) : reason;
			}
			state.InputBindingsLoadError = std::move(loadError);
		}
		state.UiCommands = std::move(uiCommands);
		state.ViewWidth = specification.ViewWidth;
		state.ViewHeight = specification.ViewHeight;
		state.Api = specification.ScriptApi;
		state.Schemas = specification.ScriptSchemas;
		state.Parameters = specification.Parameters.IsNull() ? Json::object() : specification.Parameters.Get();
		state.Locale = specification.Project.Localization.Locale;
		state.StartLocale = state.Locale;
		state.PinnedGameVersion = specification.GameVersion;
		if (!specification.SaveData.IsNull())
			ENGINE_TRY(WithContext(state.SaveData.Replace(specification.SaveData.Get()), "while seeding the session's save data"));
		state.SaveDataLoadError = specification.SaveDataLoadError;
		state.Environment = specification.Environment;
		state.ScriptRunMode = specification.ScriptRunMode;
		state.TestMode = specification.TestMode;
		state.TestHook = specification.TestHook;
		state.TestHost = specification.TestHost;
		state.Host = specification.Host;
		state.ScriptFrame.FixedDeltaTime = state.FixedDelta;
		state.ScriptFrame.DeltaTime = state.FixedDelta;
		if (state.Mode == PlayMode::Play)
			state.Recorder = CreateScope<ReplayRecorder>();

		// §5.6: the serializer path the exported Runtime uses, strict, into a runtime scene with the session's generator.
		state.RuntimeScene = Scene::Create(
			SceneSpecification{ .Name = "Play", .Seed = 0, .Registry = specification.Registry, .IdGenerator = &state.IdGenerator, .Runtime = true });
		state.TrackWorldChanges();
		LoadOptions options;
		options.Mode = LoadMode::Strict;
		options.Schemas = state.Schemas.get();
		LoadReport report;
		Status loaded = SceneSerializer::FromJson(*state.RuntimeScene, sceneDocument, options, report);
		if (!loaded)
			return std::unexpected(std::move(loaded).error().WithContext("while starting the play session"));
		const size_t loadedCount = state.RuntimeScene->GetEntityCount();
		if (loadedCount > maxEntities)
			return Utils::MakeSceneOverLimitError(maxEntities, loadedCount);
		// M19 (decisions 27 and 28): Play runs the module; Simulate ignores it, as it ignores scripts.
		if (specification.Native != nullptr && specification.Mode == PlayMode::Play)
		{
			ENGINE_TRY(Utils::CanonicalizeNativeScene(*state.RuntimeScene, *specification.Native));
			ENGINE_TRY_ASSIGN(state.Native, NativeWorld::Create(specification.Native));
			for (const NativeTypeInfo& type : state.Native->GetTypes().GetComponents())
				state.NativeComponentNames.push_back(type.RegistryName);
		}
		// M50 (decision 3C): the start islands, placed once the start document passed its checks, each placement checking the
		// cap itself, so they are created, bodied and started with the world (ActivationTick 0); their OnSubSceneLoaded runs in
		// the startup flush.
		state.SubSceneDocuments = specification.SubSceneDocuments;
		state.SubScenes = state.CreateSubScenes(startDocument);
		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3B): the album, for the session's life.
		state.Photos = CreateScope<PhotoAlbum>(specification.Photos);
		state.UpdateTransforms();
		state.SubScenes->PlaceStartIslands(*state.RuntimeScene, state.SubSceneEvents);
		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3A): a start that fails from here on ends its
		// start islands' ledger before the session goes, so it leaves none of their assets loaded.
		struct EndIslandsOnFailure
		{
			PlaySession* Session = nullptr;
			~EndIslandsOnFailure()
			{
				if (Session != nullptr)
					static_cast<void>(Session->ReleaseAllStreamedAssets());
			}
		};
		EndIslandsOnFailure failure{ .Session = session.get() };
		// M20: the start document Scene.Reload restarts from while this scene is current, and the asset it came from.
		state.CurrentDocument = std::move(startDocument);
		state.CurrentSceneAsset = specification.SceneAsset;

		state.UpdateTransforms();
		// M11: the bodies, in canonical order (§5.6 "Session setup").
		Result<Scope<PhysicsSystem>> physics = PhysicsSystem::Create(Utils::MakePhysicsSpecification(specification, *state.RuntimeScene));
		if (!physics)
			return std::unexpected(std::move(physics).error().WithContext("while starting the play session"));
		state.Physics = std::move(*physics);
		// M21 (decision 10): the 2D bodies, right after the 3D ones; the system makes its world only at the first 2D body.
		Result<Scope<Physics2DSystem>> physics2D = Physics2DSystem::Create(Utils::MakePhysics2DSpecification(specification, *state.RuntimeScene));
		if (!physics2D)
			return std::unexpected(std::move(physics2D).error().WithContext("while starting the play session"));
		state.Physics2D = std::move(*physics2D);
		state.RecordReferenceTransforms();
		// M21 (decision 10): the SpriteAnimation phase's system.
		Result<Scope<SpriteAnimationSystem>> spriteAnimation = state.CreateSpriteAnimation(*state.RuntimeScene);
		if (!spriteAnimation)
			return std::unexpected(std::move(spriteAnimation).error().WithContext("while starting the play session"));
		state.SpriteAnimation = std::move(*spriteAnimation);
		// M23 (decision 29): the AnimationSystem phase's system, after the physics systems and M21's sprite animation; M57's
		// ground probes query the session's physics.
		Result<Scope<AnimationSystem>> animation =
			AnimationSystem::Create({ .RuntimeScene = state.RuntimeScene.get(), .Assets = state.Assets, .Physics = state.Physics.get() });
		if (!animation)
			return std::unexpected(std::move(animation).error().WithContext("while starting the play session"));
		state.Animation = std::move(*animation);
		// M26 (Docs/Decisions/0037-m26-contract.md decision 6): the Particles phase's system, stepping at the fixed delta; M61
		// (Docs/Decisions/0082-m61-weather.md decision 3B): with the session's asset manager, for the terrains a ParticleWorld meets.
		state.Particles = CreateScope<ParticleSystem>(state.FixedDelta, state.Assets);
		// M30 (Docs/Decisions/0045-m30-navigation.md decision 11): the scene's navigation, from its baked mesh; M73
		// (Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3E): its passages synced once, without an event, before
		// the first startup callback.
		state.Navigation = Utils::CreateSceneNavigation(*state.RuntimeScene, state.Assets);
		if (state.Navigation != nullptr)
			static_cast<void>(SyncNavigationPassages(*state.RuntimeScene, *state.Navigation));

		if (specification.Audio != nullptr && specification.Mode == PlayMode::Play)
		{
			state.Audio = specification.Audio;
			state.TestRunAudioTime = specification.OwnsAudioTime;
		}
		ENGINE_TRY(state.PrepareScripts());
		failure.Session = nullptr;
		return session;
	}

	void PlaySession::Activate()
	{
		State& state = *m_State;
		ENGINE_CORE_VERIFY(!state.Activated, "PlaySession::Activate runs once per prepared session");
		state.Activated = true;
		// Retire the prior session before acquiring its shared engine's mixer/time. Voices remain held until AudioUpdate.
		if (state.Audio != nullptr)
		{
			state.SceneAudio = CreateScope<AudioSystem>(*state.RuntimeScene, AudioSystemSpecification{ .Audio = state.Audio, .Assets = state.Assets, .Physics = state.Physics.get(), .Occlusion = &state.AudioOcclusion });
			state.SceneAudio->InitializeMix();
			state.AudioHeld = true;
		}
		// M40 (decision 5): the session's music, before the startup callbacks that may play it, held like the scene's voices; in
		// every Play session, so those callbacks ask for their track alike with or without an engine (without one it records the
		// requests: the feature host's scratch sessions discover test suites by starting each suite's scene).
		if (state.Mode == PlayMode::Play)
		{
			state.Music = CreateScope<SessionMusic>(SessionMusicSpecification{ .Audio = state.Audio, .Assets = state.Assets });
			state.MusicHeld = true;
		}
		state.ApplyAudioRunState();
		// M22 (decision 3, the review of W22.2): the scene is laid out before its startup callbacks, so the Ui module reads its
		// layout from them, and again once they ran (below).
		state.Ui.LayoutStep(*state.RuntimeScene, state.GetUiSceneResolution());
		// The session's own scene: a failure is reported as a Scene.Load's, as before Scene.Reload existed.
		state.StartScripts("Scene.Load");
		if (state.SceneAudio != nullptr)
			state.SceneAudio->Start();
		// M22 (decision 3): the current layout describes the scene as its startup callbacks left it, before its first step, its
		// world transforms first brought up to date, so a World canvas they moved is laid out where it is drawn (the
		// milestone review; the first InterpolationSnapshot would make the same update, so nothing else changes).
		if (state.RuntimeScene->GetRevision() != state.TransformRevision)
			state.UpdateTransforms();
		state.Ui.LayoutStep(*state.RuntimeScene, state.GetUiSceneResolution());
	}

	Result<Scope<PlaySession>> PlaySession::CreateFromScene(const PlaySessionSpecification& specification, const Scene& editScene)
	{
		Result<Json> document = SceneSerializer::ToJson(editScene);
		if (!document)
			return std::unexpected(std::move(document).error().WithContext("while copying the edit scene for play"));
		// The copy's document becomes the session's start document without another copy (Scene.Reload, M20).
		return Create(specification, CreateRef<const Json>(std::move(*document)));
	}

	void PlaySession::FixedStep()
	{
		State& state = *m_State;
		ENGINE_CORE_ASSERT(state.Activated, "Activate the prepared play session before stepping");
		// A transition requested in a completed tick ends the frame's steps (EndsFrameSteps): no further step runs before it.
		if (state.FatalStop || state.QuitRequest.has_value() || EndsFrameSteps())
			return;
		// M50 (decision 3N): the fixed step's zones, which Scripts/Perf.py's subScenes part reads.
		ENGINE_PROFILE_SCOPE("PlaySession::FixedStep");
		// M65 (decision 3D): a MarkModified the step deferred applies when it ends, after the flag below is cleared.
		const DeferredModification deferred(*this, state.ModifiedPending);
		const ScopedFlag inFixedStep(state.InFixedStep);
		const uint64_t tick = state.Tick;
		const SimStep step = SimStep::FromTick(tick, state.FixedDelta);
		const bool play = state.Mode == PlayMode::Play;
		// The checkpoint of the completed-tick boundary this step starts from, before anything of the step runs
		// (ReplayRecorder.h). A step that follows the previous one in the same frame (a grouping scripted clock) starts from
		// no such boundary, since the previous tick's frame phase has not run, so it captures none.
		// M43: the tick counters' window opens here and closes at the end of the frame phase after this step.
		state.TickWorkTransformsStart = state.RuntimeScene->GetTransformsUpdated();
		state.TickWorkVisitsStart = state.RuntimeScene->GetEntitiesVisited();
		state.TickWorkRebuildsStart = state.RuntimeScene->GetStaticCellRebuilds();
		state.TickWorkOpen = true;
		const bool completedBoundary = state.PreviousStepFrame != state.FrameIndex;
		state.PreviousStepFrame = state.FrameIndex;
		if (completedBoundary && state.Recorder != nullptr && state.Recorder->IsRecording())
			state.Recorder->CaptureCheckpoint(*this);
		// M35 (Docs/Decisions/0050-m35-pause-entity-state.md decisions 1 and 2): the world pause requested since the last step
		// takes effect now, so this tick runs wholly paused or wholly not. While it holds, the world's phases (NativeStep,
		// SpriteAnimation, AnimationSystem, M62's NavigationAgents and the physics phases of both worlds) do not run, scripts'
		// OnFixedUpdate and tasks reach only the behaviours that run while the world is paused, and the world's clock holds; the
		// world's systems step on the world's clock (worldStep), which is the session's in a session that never paused.
		state.ApplyWorldPauseRequest();
		const bool worldPaused = state.WorldPaused;
		const SimStep worldStep = SimStep::FromTick(state.WorldTick, state.FixedDelta);
		state.ScriptFrame = { .Phase = InputPhase::Step, .Tick = tick, .Frame = state.FrameIndex, .DeltaTime = state.FixedDelta, .FixedDeltaTime = state.FixedDelta, .TimeScale = state.TimeScale, .InterpolationAlpha = 1.0f, .WorldPaused = worldPaused, .WorldHeldTicks = state.GetWorldHeldTicks() };
		state.DebugDraw.Advance(static_cast<float>(state.FixedDelta));

		state.EnterPhase(*this, PlaySessionPhase::InterpolationSnapshot, tick);
		state.TakeInterpolationSnapshot();
		state.EnterPhase(*this, PlaySessionPhase::ApplyInput, tick);
		state.Input.ApplyTick(tick);
		if (state.Recorder != nullptr && state.Recorder->IsRecording())
		{
			const Status captured = state.Recorder->CaptureAppliedInput(tick, state.Input.GetLastAppliedEvents());
			if (!captured)
				state.Recorder->Invalidate(captured.error().ToString());
		}
		// M22 (C22.3, Docs/Decisions/0033-m22-contract.md decision 46): the tick's committed characters latched into the step
		// view, so UiInput and the tick's scripts read the same text, in Play and Simulate.
		state.EnterPhase(*this, PlaySessionPhase::TextLatch, tick);
		state.Input.LatchStepText();
		// M22 (C22.2, decision 24): the tick's latched input against the current UI layout, in Play and Simulate, with or
		// without a canvas (without one it reads no input and keeps the interaction state empty).
		state.EnterPhase(*this, PlaySessionPhase::UiInput, tick);
		state.Ui.ProcessInput(*state.RuntimeScene, state.MakeUiInputFrame());
		// M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3C): the SubScenes phase, a world phase, before the
		// start flush, so an activation's island has its bodies and has started before this tick's OnFixedUpdate.
		if (!worldPaused)
		{
			ENGINE_PROFILE_SCOPE("PlaySession::SubScenes");
			state.EnterPhase(*this, PlaySessionPhase::SubScenes, tick);
			state.RunSubScenes(play);
		}
		else
		{
			// M65 (decision 3D): the pause holds the phase's starts and activations; a running preparation runs on.
			state.SubScenes->Poll();
		}
		if (play)
		{
			{
				ENGINE_PROFILE_SCOPE("PlaySession::StartFlush");
				state.EnterPhase(*this, PlaySessionPhase::StartFlush, tick);
				state.Scripts->StartPending();
				// M50 (decision 3C): the SubScenes phase's callbacks, at the end of the start flush.
				state.DeliverSubSceneEvents();
			}
			// M22 (C22.2, Docs/Decisions/0033-m22-contract.md decision 27): the UI events UiInput (and Ui.SetFocus since the
			// last UiEvents phase) queued, after OnStart and before OnFixedUpdate, bubbling from their elements.
			state.EnterPhase(*this, PlaySessionPhase::UiEvents, tick);
			const std::vector<UiEvent> uiEvents = state.Ui.TakeEvents();
			state.Scripts->DispatchUiEvents(uiEvents);
			state.EnterPhase(*this, PlaySessionPhase::FixedUpdate, tick);
			state.Scripts->FixedUpdate();
			state.EnterPhase(*this, PlaySessionPhase::Tasks, tick);
			state.Scripts->ResumeTasks();
			if (state.TestHook != nullptr)
				state.TestHook->AfterTasks(*this, step);
		}
		else
		{
			// Simulate runs no UiEvents phase (decision 27): the events UiInput raised are dropped, since no script receives them.
			static_cast<void>(state.Ui.TakeEvents());
		}
		// M19 (decision 28): the native module's systems, whose Transform writes the transform update below propagates
		// before physics. A fault in native code stops the session at once: no later phase or tick runs (NativeWorld.h).
		if (state.Native != nullptr && !state.FatalStop && !worldPaused)
		{
			state.EnterPhase(*this, PlaySessionPhase::NativeStep, tick);
			state.Native->Step(*this, worldStep);
			if (state.FatalStop)
				return;
		}
		if (!worldPaused)
		{
			// M21 (decision 5): every playing SpriteAnimator advances one tick, after the tick's gameplay code started or
			// stopped its clip and before the transform update, in Play and Simulate alike.
			state.EnterPhase(*this, PlaySessionPhase::SpriteAnimation, tick);
			if (state.SpriteAnimation != nullptr)
				state.SpriteAnimation->Step(worldStep);
			// M23 (decision 29): every Animator's layers advance and its pose is sampled after the tick's gameplay code, which
			// starts clips and sets weights, and before the transform update, so root motion reaches physics; in Play and
			// Simulate alike. Its events reach the scripts after every Animator was stepped.
			state.EnterPhase(*this, PlaySessionPhase::AnimationSystem, tick);
			state.Animation->Step(worldStep);
			// M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision 3C): the crowd, after the tick's scripts, native systems
			// and root motion, so its positions are current, and before the transform update and physics, so a Character
			// agent's move is the tick's last and PreStep's update takes it; in Play and Simulate alike.
			ENGINE_PROFILE_SCOPE("PlaySession::NavigationAgents");
			state.EnterPhase(*this, PlaySessionPhase::NavigationAgents, tick);
			// M73 (Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3E): first the passages' sync, the tick's writes
			// reaching the crowd below and every query from here on; in Play its changes reach OnNavPassageChanged, in table
			// order, before the crowd moves.
			if (state.Navigation != nullptr && state.Navigation->GetPassageCount() > 0)
			{
				const std::vector<NavPassageChange> changes = SyncNavigationPassages(*state.RuntimeScene, *state.Navigation);
				if (state.Mode == PlayMode::Play && state.Scripts != nullptr && !changes.empty())
					state.Scripts->DispatchNavPassageChanges(changes);
			}
			StepNavigationAgents(*state.RuntimeScene, state.Navigation.get(), *state.Physics, static_cast<float>(worldStep.FixedDelta));
		}
		state.EnterPhase(*this, PlaySessionPhase::PreStepTransformUpdate, tick);
		state.UpdateTransforms();
		if (!worldPaused)
			state.StepPhysics(*this, tick, worldStep);
		state.EnterPhase(*this, PlaySessionPhase::DestroyFlush, tick);
		state.FlushDestroyed();
		state.EnterPhase(*this, PlaySessionPhase::PostStepTransformUpdate, tick);
		state.UpdateTransforms();
		// Motion made inside the fixed step interpolates: the frame phase compares with the matrices as the step left them.
		state.RecordReferenceTransforms();
		state.EnterPhase(*this, PlaySessionPhase::UiLayout, tick);
		state.Ui.LayoutStep(*state.RuntimeScene, state.GetUiSceneResolution());
		state.Tick = tick + 1;
		// M35 (decision 2): the world's clock advances with the steps the world ran.
		if (!worldPaused)
			++state.WorldTick;
		// ADR 0038 decision 15: a startup callback's request waited for this tick, which has now run in the requesting scene.
		if (state.PendingScene != nullptr && state.PendingOrigin == State::TransitionOrigin::Startup)
			state.PendingOrigin = State::TransitionOrigin::FixedStep;
	}

	bool PlaySession::EndsFrameSteps() const
	{
		const State& state = *m_State;
		return state.PendingScene != nullptr && state.PendingOrigin == State::TransitionOrigin::FixedStep;
	}

	void PlaySession::FrameUpdate(const FrameTime& frame)
	{
		ENGINE_CORE_ASSERT(m_State->Activated, "Activate the prepared play session before updating");
		ENGINE_CORE_ASSERT(std::isfinite(frame.Alpha) && frame.Alpha >= 0.0 && frame.Alpha <= 1.0, "PlaySession::FrameUpdate: alpha {} is outside [0, 1]",
			frame.Alpha);
		ENGINE_CORE_ASSERT(std::isfinite(frame.DeltaTime) && frame.DeltaTime >= 0.0, "PlaySession::FrameUpdate: delta {} is not a duration",
			frame.DeltaTime);
		ENGINE_PROFILE_SCOPE("PlaySession::FrameUpdate");
		// M65 (decision 3D): as in FixedStep, a MarkModified during the frame phase applies when it ends.
		const DeferredModification deferred(*this, m_State->ModifiedPending);
		const ScopedFlag inFrameUpdate(m_State->InFrameUpdate);
		m_State->RunFramePhase(*this, frame);
		m_State->LastFrameFromTick = false;
	}

	void PlaySession::Tick()
	{
		if (m_State->FatalStop || m_State->QuitRequest.has_value())
			return;
		FixedStep();
		State& state = *m_State;
		state.RunFramePhase(*this,
			FrameTime{ .DeltaTime = state.FixedDelta, .UnscaledDeltaTime = state.FixedDelta, .Alpha = 1.0, .FrameIndex = state.FrameIndex });
		state.LastFrameFromTick = true;
	}

	void PlaySession::AdvanceLoopStep()
	{
		if (!m_State->Paused && !m_State->Lockstep)
			FixedStep();
	}

	void PlaySession::AdvanceLoopFrame(const FrameTime& frame)
	{
		if (!m_State->Paused && !m_State->Lockstep)
			FrameUpdate(frame);
	}

	Scene& PlaySession::GetScene()
	{
		return *m_State->RuntimeScene;
	}

	const Scene& PlaySession::GetScene() const
	{
		return *m_State->RuntimeScene;
	}

	PlayMode PlaySession::GetMode() const
	{
		return m_State->Mode;
	}

	uint64_t PlaySession::GetTick() const
	{
		return m_State->Tick;
	}

	PlaySessionTickWork PlaySession::GetLastTickWork() const
	{
		return m_State->LastTickWork;
	}

	double PlaySession::GetFixedDelta() const
	{
		return m_State->FixedDelta;
	}

	const ProjectSettings& PlaySession::GetProjectSettings() const
	{
		return m_State->Project;
	}

	AssetManager* PlaySession::GetAssets() const
	{
		return m_State->Assets;
	}

	const ScriptFieldSchemaSource* PlaySession::GetScriptSchemas() const
	{
		return m_State->Schemas.get();
	}

	uint64_t PlaySession::GetSeed() const
	{
		return m_State->Seed;
	}

	uint64_t PlaySession::GetSerial() const
	{
		return m_State->Serial;
	}

	Random& PlaySession::GetRandom()
	{
		return m_State->Stream;
	}

	UUIDGenerator& PlaySession::GetIdGenerator()
	{
		return m_State->IdGenerator;
	}

	PlayInput& PlaySession::GetInput()
	{
		return m_State->Input;
	}

	const PlayInput& PlaySession::GetInput() const
	{
		return m_State->Input;
	}

	ScriptEngine* PlaySession::GetScripts()
	{
		return m_State->Scripts.get();
	}

	const ScriptEngine* PlaySession::GetScripts() const
	{
		return m_State->Scripts.get();
	}

	uint64_t PlaySession::GetSceneGeneration() const
	{
		return m_State->SceneGeneration;
	}

	const SaveDataStore& PlaySession::GetSaveData() const
	{
		return m_State->SaveData;
	}

	const Json& PlaySession::GetLoadParameters() const
	{
		return m_State->Parameters;
	}

	AssetHandle PlaySession::GetCurrentSceneAsset() const
	{
		return m_State->CurrentSceneAsset;
	}

	ScriptErrorStream& PlaySession::GetScriptErrors()
	{
		return m_State->Errors;
	}

	const ScriptErrorStream& PlaySession::GetScriptErrors() const
	{
		return m_State->Errors;
	}

	const std::optional<ScriptError>& PlaySession::GetFirstScriptError() const
	{
		return m_State->FirstError;
	}

	std::optional<int32_t> PlaySession::GetQuitRequest() const
	{
		return m_State->QuitRequest;
	}

	const std::optional<ScriptError>& PlaySession::GetFatalError() const
	{
		return m_State->FatalError;
	}

	ReplayRecorder* PlaySession::GetRecorder()
	{
		return m_State->Recorder.get();
	}

	const ReplayRecorder* PlaySession::GetRecorder() const
	{
		return m_State->Recorder.get();
	}

	PhysicsSystem& PlaySession::GetPhysics()
	{
		return *m_State->Physics;
	}

	const PhysicsSystem& PlaySession::GetPhysics() const
	{
		return *m_State->Physics;
	}

	NativeWorld* PlaySession::GetNative()
	{
		return m_State->Native.get();
	}

	const NativeWorld* PlaySession::GetNative() const
	{
		return m_State->Native.get();
	}

	Physics2DSystem* PlaySession::GetPhysics2D()
	{
		return m_State->Physics2D.get();
	}

	const Physics2DSystem* PlaySession::GetPhysics2D() const
	{
		return m_State->Physics2D.get();
	}

	const SubSceneSystem& PlaySession::GetSubScenes() const
	{
		return *m_State->SubScenes;
	}

	const PhotoAlbum& PlaySession::GetPhotos() const
	{
		return *m_State->Photos;
	}

	std::vector<AssetHandle> PlaySession::TakeStreamingPrefetch()
	{
		State& state = *m_State;
		return state.SubScenes->TakePrefetch(*state.RuntimeScene);
	}

	uint32_t PlaySession::ReleaseStreamedAssets()
	{
		State& state = *m_State;
		const uint32_t released = state.SubScenes->ReleaseAssets(*state.RuntimeScene);
		state.ReleasedAssets += released;
		// After an island's unload its bodies are gone (the destroy flush), so the shapes only the cache holds go too.
		if (std::exchange(state.ShapesUnloaded, false))
			state.Physics->PruneShapeCache();
		return released;
	}

	uint32_t PlaySession::ReleaseAllStreamedAssets()
	{
		State& state = *m_State;
		uint32_t released = 0;
		if (state.SubScenes != nullptr)
			released += state.SubScenes->ReleaseAll(*state.RuntimeScene);
		if (state.PendingSubScenes != nullptr && state.PendingScene != nullptr)
			released += state.PendingSubScenes->ReleaseAll(*state.PendingScene);
		state.ReleasedAssets += released;
		state.ShapesUnloaded = false;
		if (state.Physics != nullptr)
			state.Physics->PruneShapeCache();
		return released;
	}

	uint64_t PlaySession::GetReleasedAssetCount() const
	{
		return m_State->ReleasedAssets;
	}

	NavigationWorld* PlaySession::GetNavigation()
	{
		return m_State->Navigation.get();
	}

	const NavigationWorld* PlaySession::GetNavigation() const
	{
		return m_State->Navigation.get();
	}

	const AudioOcclusionModel* PlaySession::GetAudioOcclusion() const
	{
		return &m_State->AudioOcclusion;
	}

	UiSystem& PlaySession::GetUi()
	{
		return m_State->Ui;
	}

	const UiSystem& PlaySession::GetUi() const
	{
		return m_State->Ui;
	}

	AnimationSystem* PlaySession::GetAnimation()
	{
		return m_State->Animation.get();
	}

	const AnimationSystem* PlaySession::GetAnimation() const
	{
		return m_State->Animation.get();
	}

	ParticleSystem* PlaySession::GetParticles()
	{
		return m_State->Particles.get();
	}

	const ParticleSystem* PlaySession::GetParticles() const
	{
		return m_State->Particles.get();
	}

	AudioSystem* PlaySession::GetAudioSystem()
	{
		return m_State->SceneAudio.get();
	}

	const AudioSystem* PlaySession::GetAudioSystem() const
	{
		return m_State->SceneAudio.get();
	}

	bool PlaySession::IsAudioTimeOwned() const
	{
		return m_State->AudioTimeOwned;
	}

	SessionMusic* PlaySession::GetMusic()
	{
		return m_State->Music.get();
	}

	const SessionMusic* PlaySession::GetMusic() const
	{
		return m_State->Music.get();
	}

	uint64_t PlaySession::ComputeStateHash() const
	{
		const State& state = *m_State;
		const Result<std::string> canonical = SceneSerializer::SaveToString(*state.RuntimeScene, JsonStyle::Minified);
		if (!canonical)
		{
			ENGINE_CORE_ERROR("Cannot compute the state hash of the play session at tick {}: {}", state.Tick, canonical.error());
			return 0;
		}
		XXH64Hasher hasher(0);
		hasher.Update(*canonical);
		hasher.UpdateU64(state.Tick);
		for (const uint64_t word : state.Stream.GetState())
			hasher.UpdateU64(word);
		hasher.UpdateU64(state.IdGenerator.GetDrawCount());
		state.Physics->AppendStateHash(hasher);
		// M19 (decision 28): the native block, the module's resources; nothing without a module.
		if (state.Native != nullptr)
			state.Native->AppendStateHash(hasher);
		// M21 (Docs/Decisions/0032-m21-contract.md decision 11): the physics2d block; nothing without a 2D body.
		state.Physics2D->AppendStateHash(hasher);
		// M22 (C22.2, decision 29; ADR 0028's phase-2 ledger: after M21's physics2d block): the ui block, the interaction
		// state and the queued UI events; nothing while both are empty, as in every scene without a canvas.
		state.Ui.AppendStateHash(hasher);
		// M28 (Docs/Decisions/0043-m28-game-services.md decision 10): the save-data block; nothing while the store is empty.
		state.SaveData.AppendStateHash(hasher);
		// M35 (Docs/Decisions/0050-m35-pause-entity-state.md decision 4; phase 5's ledger: after M28's save-data block): the
		// world-pause block, from the session's first request to pause on: the pause in force and its sounds choice, the
		// pending request (0 none, 1 pause, 2 resume) and its sounds choice, and the world's clock. Nothing before, so a session
		// that never paused hashes as before.
		if (state.WorldPauseUsed)
		{
			hasher.UpdateU64(state.WorldPaused ? 1U : 0U);
			hasher.UpdateU64(std::to_underlying(state.WorldPauseSoundsInForce));
			hasher.UpdateU64(!state.PendingWorldPause.has_value() ? 0U : state.PendingWorldPause->Paused ? 1U
																										 : 2U);
			hasher.UpdateU64(state.PendingWorldPause.has_value() ? std::to_underlying(state.PendingWorldPause->Sounds) : 0U);
			hasher.UpdateU64(state.WorldTick);
		}
		// M38 (Docs/Decisions/0055-m38-runtime-locale.md decision 4; phase 6's ledger: after M35's world-pause block): the
		// locale block, the session's locale, length-prefixed, while it differs byte-wise from the locale the session started
		// in, and nothing otherwise (not sticky: a change back to the start locale empties it), so a session that keeps its
		// start locale hashes as before. The start locale itself is an input, which a replay's header records and
		// ReplayPlayer::Begin enforces.
		if (state.Locale != state.StartLocale)
		{
			hasher.UpdateU64(state.Locale.size());
			hasher.Update(state.Locale);
		}
		return hasher.Digest();
	}

	Result<std::vector<uint64_t>> PlaySession::ComputeEntityFingerprints(std::span<const UUID> entities, const EntityFingerprintOptions& options) const
	{
		const State& state = *m_State;
		ENGINE_TRY_ASSIGN(const EntityFingerprintFilter filter,
			ResolveEntityFingerprintFilter(state.RuntimeScene->GetTypeRegistry(), state.NativeComponentNames, options));
		const EntityFingerprintSources sources{ .RuntimeScene = state.RuntimeScene.get(), .Physics = state.Physics.get(), .Physics2D = state.Physics2D.get() };
		return Engine::ComputeEntityFingerprints(sources, entities, filter);
	}

	Result<ReplayDivergenceTable> PlaySession::ComputeDivergenceTable() const
	{
		const State& state = *m_State;
		const Scene& scene = *state.RuntimeScene;
		ReplayDivergenceTable table;
		table.WorldParts.reserve(ReplayDivergenceWorldParts.size());
		// Random and Ids: the words and the count the state hash writes after the tick.
		XXH64Hasher random(0);
		for (const uint64_t word : state.Stream.GetState())
			random.UpdateU64(word);
		table.WorldParts.push_back(random.Digest());
		XXH64Hasher ids(0);
		ids.UpdateU64(state.IdGenerator.GetDrawCount());
		table.WorldParts.push_back(ids.Digest());
		// Structure: the scene document's header and its entity order, which no fingerprint holds (Members writes the parent's
		// id, never a sibling index); the entities the serializer writes, in its order.
		std::vector<UUID> entities;
		entities.reserve(scene.GetCanonicalOrder().size());
		for (const UUID id : scene.GetCanonicalOrder())
		{
			if (scene.FindEntityByID(id).IsValid())
				entities.push_back(id);
		}
		XXH64Hasher structure(0);
		const std::string_view name = scene.GetName();
		const uint32_t nameLength = static_cast<uint32_t>(name.size());
		structure.Update(std::as_bytes(std::span(&nameLength, 1)));
		structure.Update(name);
		structure.UpdateU64(scene.GetSeed());
		for (const UUID id : entities)
			structure.UpdateU64(id.GetValue());
		table.WorldParts.push_back(structure.Digest());
		// The world-level blocks of ComputeStateHash, each hashed alone, in its order.
		XXH64Hasher native(0);
		if (state.Native != nullptr)
			state.Native->AppendStateHash(native);
		table.WorldParts.push_back(native.Digest());
		XXH64Hasher ui(0);
		state.Ui.AppendStateHash(ui);
		table.WorldParts.push_back(ui.Digest());
		XXH64Hasher saveData(0);
		state.SaveData.AppendStateHash(saveData);
		table.WorldParts.push_back(saveData.Digest());
		XXH64Hasher worldPause(0);
		if (state.WorldPauseUsed)
		{
			worldPause.UpdateU64(state.WorldPaused ? 1U : 0U);
			worldPause.UpdateU64(std::to_underlying(state.WorldPauseSoundsInForce));
			worldPause.UpdateU64(!state.PendingWorldPause.has_value() ? 0U : state.PendingWorldPause->Paused ? 1U
																											 : 2U);
			worldPause.UpdateU64(state.PendingWorldPause.has_value() ? std::to_underlying(state.PendingWorldPause->Sounds) : 0U);
			worldPause.UpdateU64(state.WorldTick);
		}
		table.WorldParts.push_back(worldPause.Digest());
		XXH64Hasher locale(0);
		if (state.Locale != state.StartLocale)
		{
			locale.UpdateU64(state.Locale.size());
			locale.Update(state.Locale);
		}
		table.WorldParts.push_back(locale.Digest());
		ENGINE_CORE_ASSERT(table.WorldParts.size() == ReplayDivergenceWorldParts.size(), "The divergence table's world parts and their names differ");

		// Every entity's fingerprint: Members, every component, Body Full.
		ENGINE_TRY_ASSIGN(const EntityFingerprintFilter filter, ResolveEntityFingerprintFilter(scene.GetTypeRegistry(), state.NativeComponentNames, EntityFingerprintOptions{}));
		const EntityFingerprintSources sources{ .RuntimeScene = state.RuntimeScene.get(), .Physics = state.Physics.get(), .Physics2D = state.Physics2D.get() };
		ENGINE_TRY_ASSIGN(const std::vector<uint64_t> fingerprints, ComputeEntityFingerprintTable(sources, entities, filter));
		table.Entities.reserve(entities.size());
		for (size_t index = 0; index < entities.size(); ++index)
			table.Entities.push_back({ .Entity = entities[index], .Fingerprint = fingerprints[index] });
		return table;
	}

	uint32_t PlaySession::GetMaxEntities() const
	{
		return m_State->Project.Simulation.MaxEntities;
	}

	Status PlaySession::CheckEntityCapacity(size_t additional) const
	{
		const uint32_t limit = GetMaxEntities();
		const size_t count = m_State->RuntimeScene->GetEntityCount();
		if (count > limit || additional > limit - count)
			return Utils::MakeEntityLimitError(limit, count, additional);
		// Destroyed entities stay in the registry until the end-of-tick flush, so creating and destroying in a loop would
		// otherwise grow it without bound within one tick: live, new and pending entities together stay within twice the
		// limit. count + additional is at most the limit here, so the subtraction cannot wrap.
		const size_t pending = m_State->RuntimeScene->GetPendingDestroyCount();
		if (pending > 2 * static_cast<size_t>(limit) - (count + additional))
		{
			return std::unexpected(Error(ErrorCode::InvalidState,
				std::format("entity limit {} reached: {} entities destroyed this tick still wait for the end-of-tick flush beside {} live ones, and {} more were asked for",
					limit, pending, count, additional))
					.WithHint("destroy and create fewer entities in one tick, or raise the project setting Simulation.MaxEntities"));
		}
		return {};
	}

	Result<Entity> PlaySession::CreateEntity(std::string_view name, Entity parent)
	{
		ENGINE_CORE_ASSERT(parent.IsValid() && parent.GetScene() == m_State->RuntimeScene.get(),
			"PlaySession::CreateEntity: the parent of '{}' is not an entity of the session's scene", name);
		ENGINE_TRY(CheckEntityCapacity(1));
		const Entity entity = m_State->RuntimeScene->CreateEntity(name, parent);
		m_State->RuntimeScene->GetRegistry().emplace_or_replace<InterpolationResetTag>(entity.GetHandle());
		// M50 (the lead's W50.2 review decisions): made under an island's member, by a script or a native system, it is the
		// island's and leaves with it.
		JoinParentSubScene(*m_State->RuntimeScene, entity);
		return entity;
	}

	Result<Entity> PlaySession::CreateEntity(std::string_view name)
	{
		ENGINE_TRY(CheckEntityCapacity(1));
		const Entity entity = m_State->RuntimeScene->CreateEntity(name);
		m_State->RuntimeScene->GetRegistry().emplace_or_replace<InterpolationResetTag>(entity.GetHandle());
		return entity;
	}

	void PlaySession::MarkTeleported(Entity entity)
	{
		ENGINE_CORE_ASSERT(entity.IsValid() && entity.GetScene() == m_State->RuntimeScene.get(),
			"PlaySession::MarkTeleported needs an entity of the session's scene");
		m_State->RuntimeScene->GetRegistry().emplace_or_replace<InterpolationResetTag>(entity.GetHandle());
	}

	bool PlaySession::IsPaused() const
	{
		return m_State->Paused;
	}

	void PlaySession::SetPaused(bool paused)
	{
		m_State->Paused = paused;
		m_State->ApplyAudioRunState();
		// M63 (decision 3G): a session pause outside lockstep ends every rumble request, as it holds the voices.
		if (paused && !m_State->Lockstep)
			m_State->EndRumble();
	}

	double PlaySession::GetTimeScale() const
	{
		return m_State->TimeScale;
	}

	Status PlaySession::SetTimeScale(double timeScale)
	{
		if (!std::isfinite(timeScale) || timeScale < 0.0 || timeScale > MaxTimeScale)
		{
			return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("the time scale must be 0 to {} (got {})", MaxTimeScale, timeScale))
					.WithHint("1 is real time, 0.5 half speed, 0 stops time while frames keep running"));
		}
		m_State->TimeScale = timeScale;
		return {};
	}

	Status PlaySession::RequestWorldPause(bool paused, WorldPauseSounds sounds)
	{
		if (sounds != WorldPauseSounds::Pause && sounds != WorldPauseSounds::Finish)
			return MakeError(ErrorCode::InvalidArgument, "unknown world-pause sounds choice {}", std::to_underlying(sounds));
		State& state = *m_State;
		// The latest request replaces a pending one; one that asks for what is already in force leaves nothing pending, so a
		// pause and a resume in one tick change nothing.
		const bool inForce = state.WorldPaused == paused && (!paused || state.WorldPauseSoundsInForce == sounds);
		if (inForce)
			state.PendingWorldPause.reset();
		else
			state.PendingWorldPause = State::WorldPauseRequest{ .Paused = paused, .Sounds = sounds };
		state.WorldPauseUsed = state.WorldPauseUsed || paused;
		return {};
	}

	ScriptGameVersion PlaySession::GetGameVersion() const
	{
		return m_State->GetEnvironment().Game;
	}

	std::string_view PlaySession::GetLocale() const
	{
		return m_State->Locale;
	}

	std::string_view PlaySession::GetStartLocale() const
	{
		return m_State->StartLocale;
	}

	Status PlaySession::SetLocale(std::string_view locale)
	{
		if (!locale.empty() && !IsLocaleTag(locale))
			return MakeError(ErrorCode::InvalidArgument, "the session's locale must be empty or a locale tag (got '{}')", locale);
		State& state = *m_State;
		state.Locale = std::string(locale);
		if (state.Scripts != nullptr)
			state.Scripts->SetLocale(state.Locale);
		return {};
	}

	bool PlaySession::IsWorldPaused() const
	{
		const State& state = *m_State;
		return state.PendingWorldPause.has_value() ? state.PendingWorldPause->Paused : state.WorldPaused;
	}

	WorldPauseSounds PlaySession::GetWorldPauseSounds() const
	{
		const State& state = *m_State;
		return state.PendingWorldPause.has_value() && state.PendingWorldPause->Paused ? state.PendingWorldPause->Sounds : state.WorldPauseSoundsInForce;
	}

	uint64_t PlaySession::GetWorldTick() const
	{
		return m_State->WorldTick;
	}

	bool PlaySession::IsLockstep() const
	{
		return m_State->Lockstep;
	}

	ClientId PlaySession::GetLockstepOwner() const
	{
		return m_State->LockstepOwner;
	}

	void PlaySession::SetLockstep(bool lockstep, ClientId owner)
	{
		m_State->Lockstep = lockstep;
		m_State->LockstepOwner = lockstep ? owner : NoClient;
		// M12: lockstep owns the audio engine's time (§10.1), and a lockstep session's voices follow its ticks.
		m_State->ApplyAudioRunState();
	}

	bool PlaySession::IsStepping() const
	{
		return m_State->Stepping;
	}

	void PlaySession::SetStepping(bool stepping)
	{
		m_State->Stepping = stepping;
	}

	bool PlaySession::IsModified() const
	{
		return m_State->Modified;
	}

	void PlaySession::MarkModified()
	{
		if (m_State->InFixedStep || m_State->InFrameUpdate)
		{
			m_State->ModifiedPending = true;
			return;
		}
		m_State->Modified = true;
		if (m_State->Recorder != nullptr)
			m_State->Recorder->Invalidate("play scene modified externally");
	}

	void PlaySession::SetViewSize(uint32_t width, uint32_t height)
	{
		ENGINE_CORE_ASSERT(width >= 1 && height >= 1, "PlaySession::SetViewSize needs at least 1 x 1 pixels (got {} x {})", width, height);
		m_State->ViewWidth = width;
		m_State->ViewHeight = height;
	}

	glm::uvec2 PlaySession::GetViewSize() const
	{
		return { m_State->ViewWidth, m_State->ViewHeight };
	}

	void PlaySession::SetExtractionEnabled(bool enabled)
	{
		m_State->ExtractionEnabled = enabled;
	}

	bool PlaySession::IsExtractionEnabled() const
	{
		return m_State->ExtractionEnabled;
	}

	const RenderSnapshot& PlaySession::GetLastExtraction() const
	{
		return m_State->LastExtraction;
	}

	uint64_t PlaySession::GetExtractionCount() const
	{
		return m_State->ExtractionCount;
	}

	Result<RenderSnapshot> PlaySession::ExtractView(const RenderExtractionRequest& request)
	{
		m_State->RefreshViewState();
		RenderExtractionRequest view = request;
		view.Alpha = GetViewAlpha();
		view.SimulationTime = m_State->GetRenderTime(view.Alpha);
		// M22 (C22.2, decision 25): the widgets' tints follow the session's interaction state, as in its game view.
		view.UiInteraction = &m_State->Ui.GetInteraction();
		view.UiPresentation = &m_State->Ui.GetPresentationTexts();
		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3B): its photos, so a capture shows those the game view shows.
		m_State->Photos->ResolveShown(m_State->Ui.GetPresentationImages(), m_State->ShownPhotos);
		view.UiPresentationImages = &m_State->ShownPhotos;
		ENGINE_TRY_ASSIGN(auto snapshot, ExtractRenderSnapshot(*m_State->RuntimeScene, view));
		AppendRebasedDebugDraw(snapshot.DebugDraw, m_State->DebugDraw, snapshot.Origin); // M68 (decision 3C)
		return snapshot;
	}

	float PlaySession::GetViewAlpha() const
	{
		const State& state = *m_State;
		if (state.Paused || state.Lockstep || state.LastFrameFromTick)
			return 1.0f;
		return state.LastFrameAlpha;
	}

}
