#include "EditorPCH.h"
#include "EditorCore/Automation/EditorMethodContext.h"

#include "EditorCore/Automation/AutomationServer.h"
#include "EditorCore/Automation/Private/AssetMethodSupport.h"
#include "EditorCore/Automation/Private/MethodSupport.h"
#include "EditorCore/Automation/Private/ProjectReplaySource.h"
#include "EditorCore/EditorContext.h"
#include "EditorCore/Play/EditorPlayController.h"
#include "EditorCore/Project/ProjectManager.h"
#include "Engine/App/EngineContext.h"
#include "Engine/Asset/AssetRegistry.h"
#include "Engine/Asset/ScriptData.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Audio/AudioEngine.h"
#include "Engine/Automation/Methods/SceneMethods.h"
#include "Engine/Automation/Methods/SessionMethods.h"
#include "Engine/Automation/Methods/SharedMethodSupport.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Random.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Reflection/EnumInfo.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Renderer/ViewportCapture.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Prefab.h"
#include "Engine/Scene/PrefabAsset.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Session/PlaySession.h"

#include <map>
#include <vector>

namespace Engine {

	namespace Utils {

		// The indices of the slot entries of the Script component params `script` that are objects without a Script member, an
		// empty one included (World Tree's brief 19): each patches the slot at its index (CompleteBorrowingScriptSlot), whose
		// Script handle its values resolve against (CompleteParameterOwners). An entry with a Script, null included, describes
		// its whole slot, so a whole-list write (the inspector's reorder and remove) keeps exactly what it gives.
		static std::vector<size_t> FindBorrowingScriptSlots(const Json& script)
		{
			std::vector<size_t> borrowing;
			const auto slots = script.find("Scripts");
			if (slots == script.end() || !slots->is_array())
				return borrowing;
			for (size_t slot = 0; slot < slots->size(); ++slot)
			{
				const Json& entry = (*slots)[slot];
				if (entry.is_object() && !entry.contains("Script"))
					borrowing.push_back(slot);
			}
			return borrowing;
		}

		// Completes `entry`, a slot entry of FindBorrowingScriptSlots, from `owner`, the JSON of the slot at its index that its
		// list replaces (Docs/Decisions/0031-m20-contract.md decision 17; the milestone review, S2 and S3; World Tree's brief
		// 19): the entry takes each member of the slot that it omits (Script, ExecutionOrder, Fields), and a Fields object it
		// gives becomes the slot's with the entry's applied as a key patch (RFC 7386: a key it gives replaces the slot's, a
		// null removes it). So the entry is a patch of the slot, an empty one leaving it unchanged, and a prefab instance
		// records the changed keys only (decision 19). A Fields value that is not an object stays as given, for the params'
		// validation to refuse at its pointer; nothing changes for an owner that is not an object.
		static void CompleteBorrowingScriptSlot(Json& entry, const Json& owner)
		{
			if (!owner.is_object())
				return;
			if (const auto patch = entry.find("Fields"); patch != entry.end() && patch->is_object())
			{
				const auto stored = owner.find("Fields");
				Json fields = stored != owner.end() && stored->is_object() ? *stored : Json::object();
				for (auto member = patch->begin(); member != patch->end(); ++member)
				{
					if (member->is_null())
						fields.erase(member.key());
					else
						fields[member.key()] = *member;
				}
				*patch = std::move(fields);
			}
			for (const char* member : { "Script", "ExecutionOrder", "Fields" })
			{
				const auto kept = owner.find(member);
				if (kept != owner.end() && !entry.contains(member))
					entry[member] = *kept;
			}
		}

	}

	namespace {

		class EditScriptHost final : public IScriptHost
		{
		public:
			explicit EditScriptHost(EditorContext& editor)
				: m_Editor(editor)
			{
			}
			Status Initialize()
			{
				std::map<AssetHandle, AssetRef<ScriptData>> scripts;
				for (UUID id : GetScene().GetCanonicalOrder())
				{
					const auto* component = GetScene().FindEntityByID(id).TryGetComponent<ScriptComponent>();
					if (component == nullptr)
						continue;
					for (const ScriptSlot& slot : component->Scripts)
					{
						if (!slot.Script.IsValid())
							continue;
						// A dangling, failed or non-script reference must not make every evaluation fail: leave it out of the
						// schema snapshot, and its instance creation reports the problem for that entity only.
						const auto asset = m_Editor.GetAssets().Load(slot.Script.GetHandle());
						const auto script = asset ? AssetCast<ScriptData>(*asset) : AssetRef<ScriptData>{};
						if (script)
							scripts.emplace(slot.Script.GetHandle(), script);
					}
				}
				ENGINE_TRY_ASSIGN(m_Schemas, ScriptFieldSchemaSource::Create(std::move(scripts)));
				return {};
			}
			Scene& GetScene() override { return m_Editor.GetScene(); }
			const TypeRegistry& GetTypes() const override { return m_Editor.GetTypeRegistry(); }
			AssetManager* GetAssets() override { return &m_Editor.GetAssets(); }
			const IFieldSchemaSource* GetFieldSchemas() const override { return m_Schemas.get(); }
			PhysicsSystem* GetPhysics() override { return nullptr; }
			AudioSystem* GetAudio() override { return nullptr; }
			DebugDrawList* GetDebugDraw() override { return nullptr; }
			Random& GetRandom() override { return m_Random; }
			const InputState& GetInput() const override { return m_Input; }
			ScriptFrameState GetFrameState() const override { return {}; }
			ScriptEnvironment GetEnvironment() const override { return m_Editor.GetPlay().GetScriptEnvironment(); }
			uint64_t GetSceneGeneration() const override { return 1; }
			const Json& GetLoadParameters() const override { return m_Parameters; }
			Result<ScriptActionState> GetAction(std::string_view name) const override
			{
				if (!m_Editor.GetProject().GetSettings().Input.Actions.contains(std::string(name)))
					return MakeError(ErrorCode::InvalidArgument, "INPUT_UNKNOWN_ACTION: '{}'", name);
				return ScriptActionState{};
			}
			Result<UUID> CreateEntity(std::string_view, UUID) override { return ReadOnly(); }
			Result<UUID> Instantiate(AssetHandle, const std::optional<glm::vec3>&, const std::optional<glm::quat>&, UUID) override { return ReadOnly(); }
			void MarkTeleported(UUID) override {}
			Status SetTimeScale(double) override { return ReadOnly(); }
			Status SetCursorMode(CursorMode) override { return ReadOnly(); }
			CursorMode GetCursorMode() const override { return CursorMode::Normal; }
			Status RequestSceneLoad(AssetHandle, Json) override { return ReadOnly(); }
			Status RequestSceneReload(std::optional<Json>) override { return ReadOnly(); }
			// M20 Scene.GetCurrent in edit evaluations (Docs/Decisions/0031-m20-contract.md decision 5): the open scene's asset,
			// none for a scene never saved or not imported yet.
			AssetHandle GetCurrentScene() const override
			{
				const std::optional<VfsPath>& path = m_Editor.GetScenePath();
				if (!path.has_value())
					return AssetHandle();
				const AssetRecord* record = m_Editor.GetAssets().GetRegistry().FindBySourcePath(*path);
				return record != nullptr ? record->Metadata.Handle : AssetHandle();
			}
			void RequestQuit(int32_t) override {}
			void RequestPause() override {}
			void OnScriptError(const ScriptError& error, bool /*fatal*/) override
			{
				const ScriptError& retained = m_Editor.GetPlay().GetScriptErrors().Add(error);
				m_Editor.AppendEvent({ .Tick = retained.Tick, .Type = EngineEventType::ScriptErrorRaised, .Id = retained.Entity, .Path = retained.Script, .Name = {}, .Message = retained.Message });
			}
			void OnExternalMutation(std::string_view) override {}
			bool IsReloadDeferred() const override { return true; }
		private:
			static std::unexpected<Error> ReadOnly() { return MakeError(ErrorCode::InvalidState, "Edit evaluation is read-only"); }
			EditorContext& m_Editor; // borrowed during one synchronous edit evaluation
			Ref<const ScriptFieldSchemaSource> m_Schemas{};
			Random m_Random{ 0 };
			InputState m_Input{};
			Json m_Parameters = Json::object();
		};

		// EditorMethodContext::GetEntityReferenceResolver: the request's EntityRef values in component data resolve in the
		// scene its params address (Docs/Decisions/0030-m19-contract.md decision 7), looked up at each reference, so a batch's
		// op sees the entities its earlier ops created.
		class RequestEntityReferenceResolver final : public IEntityReferenceResolver
		{
		public:
			explicit RequestEntityReferenceResolver(const EditorMethodContext& context)
				: m_Context(&context)
			{
			}

			[[nodiscard]] Result<UUID> ResolveEntityReference(std::string_view reference, std::string_view pointer) override
			{
				ENGINE_TRY_ASSIGN(Scene * scene, m_Context->ResolveRequestScene());
				return Utils::SceneEntityReferenceResolver(*scene).ResolveEntityReference(reference, pointer);
			}
		private:
			const EditorMethodContext* m_Context = nullptr; // documented back-reference: the context owns this resolver
		};

	}

	EditorMethodContext::EditorMethodContext(EditorContext& editor, AutomationServer& server, MethodRequest request)
		: AutomationMethodContext(TypeKeyOf<EditorMethodContext>(), std::move(request)), m_Editor(&editor), m_Server(&server), m_EntityReferences(CreateScope<RequestEntityReferenceResolver>(*this))
	{
	}

	Scope<MethodContext> EditorMethodContext::CreateNested(MethodRequest request) const
	{
		// The batch's attribution and dry-run sandbox live on the EditorContext for the whole batch (the server set them for
		// the parent request), so an op's context needs only the same editor and server.
		return CreateScope<EditorMethodContext>(*m_Editor, *m_Server, std::move(request));
	}

	const ProjectSettings* EditorMethodContext::GetProjectSettings() const
	{
		return m_Editor->HasProject() ? &m_Editor->GetProject().GetSettings() : nullptr;
	}

	std::vector<UUID> EditorMethodContext::GetSelectedEntities(const Scene& scene) const
	{
		// The selection refers to its target's scene only (EditorContext::GetSelectionTarget), as the scene view's outline does.
		PlaySession* session = m_Editor->GetPlay().GetSession();
		const Scene* selected = m_Editor->GetSelectionTarget() == SceneTarget::Play ? (session != nullptr ? &session->GetScene() : nullptr)
			: m_Editor->HasScene()                                                  ? &m_Editor->GetScene()
																					: nullptr;
		if (selected != &scene)
			return {};
		const auto selection = m_Editor->GetSelection();
		return { selection.begin(), selection.end() };
	}

	Result<StatsGetResult> EditorMethodContext::GetHostStatistics() const
	{
		if (!m_Editor->HasProject())
			return MakeError(ErrorCode::InvalidState, "statistics require an open project");
		const auto& read = m_Server->GetSpecification().ReadHostStatistics;
		StatsGetResult result = read ? read() : StatsGetResult{};
		if (result.Views.empty())
			result.Views = { StatsViewSummary{ .Name = "scene" }, StatsViewSummary{ .Name = "game" } };
		if (const PlaySession* session = GetPlaySession())
		{
			result.Entities = static_cast<uint32_t>(session->GetScene().GetEntityCount());
			result.Bodies = session->GetPhysics().GetStats().BodyCount;
		}
		else
			result.Entities = m_Editor->HasScene() ? static_cast<uint32_t>(m_Editor->GetScene().GetEntityCount()) : 0;
		if (const AudioEngine* audio = GetAudioEngine())
			result.Voices = audio->GetStats().LiveVoices;
		if (const GraphicsDevice* device = m_Editor->GetEngine().GetGraphicsDevice())
		{
			result.MemoryAllocationCount = device->GetMemoryAllocationCount();
			result.MaxMemoryAllocationCount = device->GetInfo().MaxMemoryAllocationCount;
		}
		return result;
	}

	IAssetReferenceResolver* EditorMethodContext::GetAssetReferenceResolver() const
	{
		return &m_Server->GetAssetReferenceResolver();
	}

	IEntityReferenceResolver* EditorMethodContext::GetEntityReferenceResolver() const
	{
		return m_EntityReferences.get();
	}

	Result<Ref<const IFieldSchemaSource>> EditorMethodContext::GetFieldSchemaSnapshot()
	{
		if (!m_FieldSchemas)
		{
			if (!m_Editor->HasProject())
				return MakeError(ErrorCode::InvalidState, "script field schemas require an open project");
			ENGINE_TRY_ASSIGN(m_FieldSchemas, m_Editor->GetScriptSchemaSnapshot());
		}
		return m_FieldSchemas;
	}

	Status EditorMethodContext::CompleteParameterOwners(Json& params)
	{
		const std::string& method = GetRequest().Method;
		if (method != "entity.update" && method != "prefab.instantiate")
			return {};
		const auto components = params.find("components");
		if (components == params.end() || !components->is_object())
			return {};
		const auto script = components->find("Script");
		if (script == components->end() || !script->is_object())
			return {};
		// The slot entries without a Script patch the slot at their index, borrowing its handle and every member they omit
		// (Docs/Decisions/0031-m20-contract.md decision 17; World Tree's brief 19).
		const std::vector<size_t> borrowing = Utils::FindBorrowingScriptSlots(*script);
		if (borrowing.empty())
			return {};
		if (method == "prefab.instantiate")
			return CompletePrefabScriptOwner(params, *script);
		if (const auto removed = params.find("removeComponents"); removed != params.end() && removed->is_array())
		{
			for (const auto& name : *removed)
				if (name == Json("Script"))
					return {}; // The handler removes it before applying the new component's fields.
		}

		// Malformed structural params remain for the registry's normal located, aggregate validation.
		const JsonReader reader(params);
		const auto entity = reader.FindMember("entity");
		if (!entity)
			return {};
		const auto reference = entity->ReadString();
		if (!reference)
			return {};
		const std::optional<SceneTarget> target = ReadTargetParam(params);
		if (params.contains("target") && !target.has_value())
			return {};
		ENGINE_TRY_ASSIGN(Scene * scene, ResolveTargetScene(target.value_or(SceneTarget::Edit), target.has_value(), true));
		ENGINE_TRY_ASSIGN(const Entity owner, ResolveEntity(*scene, *reference, "/entity"));
		const auto* existing = owner.TryGetComponent<ScriptComponent>();
		for (const size_t slot : borrowing)
		{
			// An entry past the end of the entity's list has no slot to patch: it describes a new slot.
			if (existing == nullptr || slot >= existing->Scripts.size())
				continue;
			const ScriptSlot& stored = existing->Scripts[slot];
			Json fields = Json::object();
			for (const auto& [name, value] : stored.Fields)
				fields[name] = value.Get();
			const Json handle = stored.Script.IsValid() ? Json(stored.Script.GetHandle().ToString()) : Json();
			const Json slotJson{ { "Script", handle }, { "Fields", std::move(fields) }, { "ExecutionOrder", stored.ExecutionOrder } };
			Utils::CompleteBorrowingScriptSlot((*script)["Scripts"][slot], slotJson);
		}
		return {};
	}

	Status EditorMethodContext::CompletePrefabScriptOwner(const Json& params, Json& script)
	{
		// A malformed prefab param remains for the registry's located validation; a prefab that cannot be loaded is the
		// handler's error, located at /prefab, which no later step could report once the fields fail to resolve.
		const auto prefabJson = JsonReader(params).FindMember("prefab");
		if (!prefabJson)
			return {};
		const auto reference = prefabJson->ReadString();
		if (!reference)
			return {};
		ENGINE_TRY_ASSIGN(const AssetHandle handle, Utils::ResolveAssetParam(*this, *reference, "/prefab"));
		// Only the root's Script slots are read here; the request's validation checks the field values against their scripts.
		LoadReport report;
		Result<Prefab> prefab = LoadPrefabAsset(m_Editor->GetAssets(), handle, m_Editor->GetTypeRegistry(), nullptr, report);
		if (!prefab)
			return std::unexpected(Utils::LocateAtParam(prefab.error(), "/prefab"));
		const std::string root = prefab->GetRootID().ToString();
		for (const Json& entity : prefab->GetEntities())
		{
			const auto id = entity.find("ID");
			if (id == entity.end() || *id != Json(root))
				continue;
			const Json* component = nullptr;
			if (const auto components = entity.find("Components"); components != entity.end() && components->is_object())
			{
				if (const auto found = components->find("Script"); found != components->end() && found->is_object())
					component = &*found;
			}
			const auto slots = component != nullptr ? component->find("Scripts") : Json::const_iterator();
			if (component == nullptr || slots == component->end() || !slots->is_array())
				return {};
			for (const size_t slot : Utils::FindBorrowingScriptSlots(script))
			{
				if (slot < slots->size())
					Utils::CompleteBorrowingScriptSlot(script["Scripts"][slot], (*slots)[slot]);
			}
			return {};
		}
		return {};
	}

	Result<Scene*> EditorMethodContext::ResolveTargetScene(SceneTarget target, bool given, bool mutation) const
	{
		// Reads default to the play scene while playing and mutations to the edit scene (§13.4); an explicit "play" needs a
		// running session. M20 (decision 16): a scene target naming an open scene the session did not start from leaves the
		// session out, since that scene is not playing; without a scene target the session is reached whatever tab is active.
		PlaySession* session = m_Editor->GetPlay().GetSession();
		const OpenSceneId played = m_Editor->GetPlay().GetPlayedScene();
		const bool targetsAnotherScene = GetOptions().Scene.has_value() && (played == NoOpenScene || played != m_Editor->GetAddressedSceneId());
		if (given && target == SceneTarget::Play)
		{
			if (session == nullptr)
			{
				return std::unexpected(Utils::MakeParamError(ErrorCode::InvalidState, "/target", "not playing: there is no play scene",
					"start play mode first, or omit target to use the edit scene"));
			}
			if (targetsAnotherScene)
			{
				return std::unexpected(Utils::MakeParamError(ErrorCode::InvalidArgument, "/scene", "the scene this request names is not the scene being played",
					"name the played scene, or omit scene to reach the play session from any tab, or omit target to read this scene's edit scene"));
			}
			return &session->GetScene();
		}
		if (!given && !mutation && session != nullptr && !targetsAnotherScene)
			return &session->GetScene();
		if (!m_Editor->HasScene())
		{
			return std::unexpected(Error(ErrorCode::InvalidState, "no scene open").WithHint("open one with scene.open {path} or create one with scene.new {path}"));
		}
		return &m_Editor->GetScene();
	}

	Result<OpenSceneId> EditorMethodContext::ResolveSceneTarget() const
	{
		const std::optional<SceneTargetReference>& target = GetOptions().Scene;
		if (!target.has_value())
		{
			const OpenSceneId active = m_Editor->GetActiveSceneId();
			if (active == NoOpenScene)
				return std::unexpected(Error(ErrorCode::InvalidState, "no scene open").WithHint("open one with scene.open {path} or create one with scene.new {path}"));
			return active;
		}

		OpenSceneId id = NoOpenScene;
		std::string named;
		if (!target->Path.empty())
		{
			ENGINE_TRY_ASSIGN(const VfsPath path, ResolveProjectPath(target->Path, "/scene", ".scene"));
			id = m_Editor->FindOpenScene(path);
			named = std::format("'{}'", target->Path);
		}
		else if (m_Editor->FindScene(target->Id) != nullptr)
		{
			id = target->Id;
		}
		else
		{
			named = std::format("the id {}", target->Id);
		}
		if (id != NoOpenScene)
			return id;

		// The hint lists what the request could have named, as scene.list reports it.
		std::string open;
		for (const OpenSceneId scene : m_Editor->GetOpenScenes())
		{
			const Result<OpenSceneInfo> info = m_Editor->DescribeOpenScene(scene);
			if (!info.has_value())
				continue;
			const std::string path = info->Path.has_value() ? Utils::ToProjectRelative(*info->Path) : std::format("unsaved '{}'", info->Name);
			open += std::format("{}{} ({})", open.empty() ? "" : ", ", path, scene);
		}
		std::string hint = open.empty() ? std::string("no scene is open: open one with scene.open {path} or scene.new {path}")
										: std::format("the open scenes, by path and id: {}", open);
		return std::unexpected(Utils::MakeParamError(ErrorCode::NotFound, "/scene", std::format("{} names no open scene", named), std::move(hint)));
	}

	Result<Scene*> EditorMethodContext::ResolveRequestScene() const
	{
		const std::optional<SceneTarget> target = ReadTargetParam(GetParams());
		return ResolveTargetScene(target.value_or(SceneTarget::Edit), target.has_value(), GetMethod().Specification.Mutates);
	}

	std::optional<SceneTarget> EditorMethodContext::ReadTargetParam(const Json& params) const
	{
		const auto member = JsonReader(params).FindMember("target");
		if (!member)
			return std::nullopt;
		const auto text = member->ReadString();
		if (!text)
			return std::nullopt;
		const EnumInfo* type = m_Editor->GetTypeRegistry().FindEnumByKey(TypeKeyOf<SceneTarget>());
		const EnumEntry* entry = type != nullptr ? type->FindByName(*text) : nullptr;
		if (entry == nullptr)
			return std::nullopt;
		return static_cast<SceneTarget>(entry->Value);
	}

	Result<Entity> EditorMethodContext::ResolveEntity(Scene& scene, std::string_view reference, std::string_view pointer) const
	{
		return Utils::ResolveEntityReference(scene, reference, pointer);
	}

	Result<VfsPath> EditorMethodContext::ResolveProjectPath(std::string_view path, std::string_view pointer, std::string_view extension) const
	{
		if (!m_Editor->HasProject())
			return MakeError(ErrorCode::InvalidState, "no project open; call project.create or project.open");
		if (path.empty())
		{
			return std::unexpected(Utils::MakeParamError(ErrorCode::InvalidArgument, pointer, "a path must not be empty",
				"give a project-relative path such as \"Assets/Scenes/Main.scene\""));
		}

		constexpr std::string_view SchemeSeparator = "://";
		Result<VfsPath> parsed = path.find(SchemeSeparator) != std::string_view::npos ? VfsPath::Parse(path) : VfsPath::Create("project", path);
		if (!parsed)
		{
			return std::unexpected(Utils::MakeParamError(ErrorCode::InvalidArgument, pointer,
				std::format("'{}' is not a valid project path: {}", path, parsed.error().GetMessageText()),
				"give a project-relative path with '/' separators, such as \"Assets/Scenes/Main.scene\""));
		}
		if (parsed->GetScheme() != "project")
		{
			return std::unexpected(Utils::MakeParamError(ErrorCode::InvalidArgument, pointer,
				std::format("'{}' is outside the project: only project:// paths are accepted", path),
				"give a project-relative path such as \"Assets/Scenes/Main.scene\""));
		}
		if (parsed->IsRoot())
			return std::unexpected(Utils::MakeParamError(ErrorCode::InvalidArgument, pointer, "the path names the project root, not a file"));
		if (!extension.empty() && parsed->GetExtension() != extension)
		{
			return std::unexpected(Utils::MakeParamError(ErrorCode::InvalidArgument, pointer, std::format("'{}' does not end with '{}'", path, extension),
				std::format("name a '{}' file", extension)));
		}
		return std::move(*parsed);
	}

	EntitySummary EditorMethodContext::MakeEntitySummary(ConstEntity entity) const
	{
		return Utils::SummarizeEntity(entity);
	}

	PlaySession* EditorMethodContext::GetPlaySession() const
	{
		return m_Editor->GetPlay().GetSession();
	}

	Status EditorMethodContext::StartPlay(const PlayStartOptions& options)
	{
		// play.start refreshes the project's assets first, as input.record does (StartRecordingSession), so a scene file
		// written since the last refresh plays with its scene asset (Scene.GetCurrent, the play scene's summary; ADR 0043
		// decision 2). Only a start the controller would admit refreshes: a refused start (a session or test run active, no
		// project) changes nothing.
		EditorPlayController& play = m_Editor->GetPlay();
		if (m_Editor->HasProject() && !play.IsPlaying() && !play.IsTestRunActive())
			ENGINE_TRY(Utils::RefreshAssets(*m_Editor));
		return play.Start(options);
	}

	Status EditorMethodContext::StopPlay()
	{
		return m_Editor->GetPlay().Stop();
	}

	Status EditorMethodContext::StartRecordingSession(const PlayStartOptions& options, bool restart)
	{
		ENGINE_TRY(Utils::RefreshAssets(*m_Editor));
		return m_Editor->GetPlay().StartRecording(options, restart);
	}

	Status EditorMethodContext::RestartForReplay(const ReplayHeader& header)
	{
		return m_Editor->GetPlay().StartReplay(header, GetRequest().Client);
	}
	void EditorMethodContext::ReleaseReplayInput(uint64_t serial)
	{
		m_Editor->GetPlay().ReleaseReplayInput(serial);
	}
	Result<ReplayHeader> EditorMethodContext::DescribeReplayHeader() const
	{
		return m_Editor->GetPlay().DescribeReplayHeader();
	}
	ScriptErrorStream* EditorMethodContext::GetScriptErrors() const
	{
		return &m_Editor->GetPlay().GetScriptErrors();
	}

	Result<AssetRef<ReplayData>> EditorMethodContext::LoadReplay(std::string_view path)
	{
		ENGINE_TRY_ASSIGN(const VfsPath canonical, Utils::ResolveAssetsPath(*this, path, "/path", ".replay"));
		ENGINE_TRY_ASSIGN(const AssetHandle handle, Utils::ResolveAssetParam(*this, canonical.GetPath(), "/path"));
		ENGINE_TRY_ASSIGN(const AssetRef<Asset> loaded, m_Editor->GetAssets().Load(handle));
		const auto replay = AssetCast<ReplayData>(loaded);
		if (!replay)
			return MakeError(ErrorCode::Validation, "the requested asset is not a cooked replay");
		return replay;
	}

	Result<std::string> EditorMethodContext::ValidateReplayOutput(std::string_view path) const
	{
		ENGINE_TRY_ASSIGN(const VfsPath canonical, Utils::ResolveAssetsPath(*this, path, "/path", ".replay"));
		if (m_Editor->IsReadOnly())
			return MakeError(ErrorCode::PermissionDenied, "the project is read-only");
		if (m_Editor->AreAgentMutationsDenied() && m_Editor->GetCommandOrigin() == CommandOrigin::Agent)
			return MakeError(ErrorCode::PermissionDenied, "agent mutations are disabled by the editor automation policy");
		return canonical.ToString();
	}

	Result<std::string> EditorMethodContext::WriteReplay(std::string_view path, const ReplayDocument& document)
	{
		ENGINE_TRY_ASSIGN(const std::string canonical, ValidateReplayOutput(path));
		ENGINE_TRY_ASSIGN(const VfsPath output, VfsPath::Parse(canonical));
		ENGINE_TRY_ASSIGN(const std::string text, ReplayToText(document));
		ENGINE_TRY(m_Editor->WriteProjectFile(output, AsBytes(text)));
		ENGINE_TRY(Utils::RefreshAssets(*m_Editor));
		return std::string(output.GetPath());
	}

	Result<ScriptEvaluation> EditorMethodContext::EvalInEdit(std::string_view code, std::string_view reference, std::string_view behaviour, std::optional<ScriptError>& failure)
	{
		if (!m_Editor->HasScene())
			return MakeError(ErrorCode::InvalidState, "no edit scene is open");
		std::optional<UUID> entity;
		if (!reference.empty())
		{
			ENGINE_TRY_ASSIGN(const Entity resolved, ResolveEntity(m_Editor->GetScene(), reference, "/entity"));
			entity = resolved.GetUUID();
		}
		EditScriptHost host(*m_Editor);
		ENGINE_TRY(host.Initialize());
		ENGINE_TRY_ASSIGN(ScriptApiRegistry * api, m_Editor->GetPlay().GetScriptApi());
		// M22 (Docs/Decisions/0033-m22-contract.md decisions 11 and 17): the project's locale, as a play session's VM reads it.
		ENGINE_TRY_ASSIGN(auto engine, ScriptEngine::Create({ .Host = &host, .Api = api, .Settings = m_Editor->GetProject().GetSettings().Scripting, .Mode = RunModes::Editor, .ReadOnly = true, .Locale = m_Editor->GetProject().GetSettings().Localization.Locale }));
		ENGINE_TRY(engine->InitializeInstances());
		return engine->Evaluate(code, VfsPath{}, entity, behaviour, &failure);
	}

	std::string EditorMethodContext::GetClientName(ClientId client) const
	{
		for (const AutomationClientInfo& info : m_Server->GetClients())
		{
			if (info.Id == client)
				return info.Name;
		}
		return {};
	}

	EventLog& EditorMethodContext::GetEventLog() const
	{
		return m_Editor->GetEngine().GetEventLog();
	}

	Result<Image> EditorMethodContext::CaptureView(const RenderSnapshot& snapshot, const ViewportScreenshotRequest& request)
	{
		const ScreenshotCaptures& captures = m_Server->GetSpecification().Screenshots;
		if (!captures.View)
			return MakeError(ErrorCode::Unsupported, "the editor renders no views with --renderer none: start the editor without --renderer none");
		return captures.View(snapshot, request);
	}

	std::optional<ExplicitRenderCamera> EditorMethodContext::GetSceneViewCamera() const
	{
		return m_Editor->GetSceneViewCamera();
	}

	Result<std::string> EditorMethodContext::WriteOutputFile(std::string_view extension, std::span<const std::byte> bytes)
	{
		return m_Server->WriteOutputFile(extension, bytes);
	}

	Result<std::string> EditorMethodContext::WriteKeptFile(std::string_view extension, std::span<const std::byte> bytes)
	{
		return m_Server->WriteKeptFile(extension, bytes);
	}

	Result<ReplayDocument> EditorMethodContext::ReadReplayDocument(std::string_view path, ReplayLoadReport& report, std::string& canonicalPath) const
	{
		return Utils::ReadProjectReplay(*m_Editor, path, report, canonicalPath);
	}

	SessionHostDescription EditorMethodContext::DescribeSession() const
	{
		const AutomationServerSpecification& specification = m_Server->GetSpecification();
		SessionHostDescription host;
		host.Capabilities = { "dryRun", "ifRevision", "batch", "pendingOperations", "offload" };
		if (specification.TestHooks)
			host.Capabilities.emplace_back("testHooks");
		if (m_Editor->HasProject())
		{
			host.Project.Open = true;
			host.Project.Name = m_Editor->GetProject().GetSettings().Name;
			host.Project.ProjectFile = FileSystem::PathToUtf8(m_Editor->GetProject().GetProjectFile());
			host.Project.ReadOnly = m_Editor->IsReadOnly();
			// M71 (decision 3I): the open project's version, a development build without a label.
			host.Project.Version = m_Editor->GetProject().GetSettings().Export.Version;
			host.Project.Development = true;
		}
		host.Renderer = specification.RendererName;
		host.ReadOnly = m_Editor->HasProject() && m_Editor->IsReadOnly();
		host.Headless = specification.Headless;
		host.HeadlessGameView = specification.HeadlessGameView;
		for (const AutomationClientInfo& client : m_Server->GetClients())
		{
			host.Clients.push_back(
				SessionClientSummary{ .Id = client.Id, .Name = client.Name, .Version = client.Version, .InProcess = client.InProcess });
		}
		// The edit scene, also while playing (M16 friction S2-03): opening a project opens none.
		if (m_Editor->HasScene())
			host.Scene = Utils::MakeSceneSummary(*m_Editor);
		return host;
	}

	Result<SessionShutdownResult> EditorMethodContext::Shutdown(const SessionShutdownParams& params)
	{
		// Every open scene with unsaved changes is saved, or its changes dropped with force, or the request is refused naming
		// each one (Docs/Decisions/0031-m20-contract.md decision 14).
		EditorContext& editor = *m_Editor;
		SessionShutdownResult result;
		if (params.Save)
		{
			ENGINE_TRY_ASSIGN(result.SavedFiles, Utils::SaveDirtyOpenScenes(editor));
			result.Saved = !result.SavedFiles.empty();
		}
		else if (!params.Force)
		{
			ENGINE_TRY(Utils::CheckNoDirtyOpenScenes(editor, "pass save: true to save the changes first, or force: true to drop them"));
		}
		editor.RequestShutdown(0);
		return result;
	}

	SceneSummary EditorMethodContext::MakeSceneSummary(const Scene& scene) const
	{
		if (m_Editor->HasScene() && &m_Editor->GetScene() == &scene)
			return Utils::MakeSceneSummary(*m_Editor);
		// The play scene: the revision of the open scene the session belongs to (the one it was played from, M20 decision
		// 16, else the addressed one, as before M20), its own name, and never dirty, because it is never saved. Its file is
		// the one its current scene came from (ADR 0038, friction F25): the source of the session's current scene asset
		// (play.start's scene or the played open scene's file, until a Scene.Load names another), else, for a scene without
		// a registered asset, that open scene's file.
		SceneSummary summary;
		// NotFound for NoOpenScene, a session that belongs to no open scene.
		const Result<OpenSceneInfo> source = m_Editor->DescribeOpenScene(m_Editor->GetPlay().GetPlayedScene());
		if (source.has_value())
		{
			summary.Path = source->Path.has_value() ? Utils::ToProjectRelative(*source->Path) : std::string();
			summary.Revision = ToAutomationCounter(source->Revision);
		}
		else
		{
			summary.Path = m_Editor->GetScenePath().has_value() ? Utils::ToProjectRelative(*m_Editor->GetScenePath()) : std::string();
			summary.Revision = ToAutomationCounter(m_Editor->GetRevision());
		}
		// The ordinary session or a test run's, whichever reads reach (EditorPlayController::GetSession).
		const PlaySession* session = m_Editor->GetPlay().GetSession();
		if (session != nullptr && &session->GetScene() == &scene)
		{
			if (const AssetRecord* record = m_Editor->GetAssets().GetRegistry().Find(session->GetCurrentSceneAsset()))
				summary.Path = Utils::ToProjectRelative(record->SourcePath);
		}
		summary.Name = scene.GetName();
		summary.Dirty = false;
		summary.EntityCount = ToAutomationCounter(scene.GetEntityCount());
		return summary;
	}

	AssetManager* EditorMethodContext::GetAssets() const
	{
		return &m_Editor->GetAssets();
	}

	std::chrono::steady_clock::time_point EditorMethodContext::GetWallClockTime() const
	{
		const AutomationServerSpecification& specification = m_Server->GetSpecification();
		return specification.WallClock ? specification.WallClock() : std::chrono::steady_clock::now();
	}

	AudioEngine* EditorMethodContext::GetAudioEngine() const
	{
		return m_Editor->GetEngine().GetAudioEngine();
	}

}
