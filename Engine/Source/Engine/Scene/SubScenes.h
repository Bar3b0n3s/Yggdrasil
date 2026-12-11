#pragma once

#include "Engine/Asset/Asset.h"
#include "Engine/Asset/AssetHandle.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Jobs/JobSystem.h"
#include "Engine/Core/Json/Json.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/UUID.h"
#include "Engine/Scene/LoadReport.h"
#include "Engine/Scene/PhysicsComposition.h"

#include <entt/entity/fwd.hpp>

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Sub-scenes (Architecture §5.5 "Sub-scenes", §5.7; M50, Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3): a
// SubScene anchor of a world scene (Scene/Components/SubSceneComponent.h) and its island, another scene, which a placement
// creates in the world's one scene under the anchor. The placement and the unload are pure scene operations with no session
// state, so the world's navigation bake places islands in a bake-only copy too (phase 9's ledger, M51); SubSceneSystem is the
// play session's SubScenes phase over them.
//
// The placement (decision 3B). The island's document is read as a strict FromJson reads it (SceneSerializer::ReadDocument),
// then each of its entities is created in document (canonical) order through the serializer's single-entity path with the
// id DeriveSubSceneEntityID(anchor, its id), so the same island under the same anchor has the same ids in every session and
// a world script's UUID of an island entity resolves again after a reload; two anchors may place one scene. Every reference
// inside the island (EntityRef values, nested structures, Entity script fields) is remapped to the placed ids by the prefab
// instantiator's remapper, and references out of it are kept. A placed PrefabLink's InstanceRoot names the placed instance
// root, its prefab-local ids kept: a placement never rebuilds a prefab instance. The island's roots become the anchor's last
// children, in the document's root order, with their local transforms as written (an island is authored in world space under
// an identity anchor, and the anchor's transform moves it as a parent's does). Every placed entity carries the runtime-only
// SubSceneMemberTag, its roots marked Root. The scene settings are the world's (decision 3D, GetSubSceneSettingRule): the
// island's UniquePerScene components (Environment, Sky, PostProcess, Fog, VolumetricFog, Navigation, Wind, M61's Weather), an
// Ocean Water and a nested SubScene are left out, and a Camera or AudioListener whose Primary is true is placed with Primary
// false, whatever the canonical or UUID order. A successful placement then disables the anchor's Proxy (when it names an
// entity of the scene that is neither the anchor nor one of its ancestors, SUBSCENE_INVALID's case) and sets State to Loaded;
// its ActivationTick is the caller's. A failure (a document the strict read refuses, a derived id already used, the entity
// cap) creates nothing and changes nothing: the caller records it (State Failed in a session).
//
// Main thread only, like the scene; M65's preparations run their reads and shapes on jobs (SubSceneSystem).

namespace Engine {

	class AssetManager;
	class ComponentInfo;
	class Entity;
	class Error;
	class IFieldSchemaSource;
	class Scene;
	class TypeRegistry;

	// What a placement does with one component of an island entity (decision 3D).
	enum class SubSceneSettingRule : uint8_t
	{
		Kept,    // placed as written
		LeftOut, // the world's: a UniquePerScene component, an Ocean Water, a nested SubScene
		Demoted  // placed with Primary false: a primary Camera or AudioListener
	};

	// The rule for the island component `component` whose canonical JSON is `value` (the "Components" member of an entity
	// object). Pure.
	[[nodiscard]] SubSceneSettingRule GetSubSceneSettingRule(const ComponentInfo& component, const Json& value);

	// The scene assets the SubScenes of the scene document `document` name (its entities' "Components"."SubScene"."Scene"), each
	// once, in document order; a document that is not one gives none. Pure.
	[[nodiscard]] std::vector<AssetHandle> FindSubSceneAssets(const Json& document);

	// The id the island entity `islandEntity` gets under the anchor `anchor`: UUID(Hash64(anchor, islandEntity)), the prefab
	// rule (PrefabInstantiator::DeriveInstanceID). Pure.
	[[nodiscard]] UUID DeriveSubSceneEntityID(UUID anchor, UUID islandEntity);

	// An island's document as a placement reads it (ReadSubSceneDocument): shared and immutable, so a session prepares it once
	// and places it at the activation tick.
	struct SubSceneDocument
	{
		Ref<const Json> Validated{}; // SceneSerializer::ReadDocument's result: migrated, "Entities" in canonical order
		std::string SourcePath{};    // the island's path in diagnostics; empty for none
		size_t EntityCount = 0;      // the entities a placement creates
	};

	// The read of a placement (decision 3B): `document` read strictly as SceneSerializer::ReadDocument reads it, with the script
	// field schemas `schemas` (null: none) and `sourcePath` locating its errors. Errors: as SceneSerializer::FromJson. Pure.
	[[nodiscard]] Result<Ref<const SubSceneDocument>> ReadSubSceneDocument(const TypeRegistry& registry, const Json& document,
		const IFieldSchemaSource* schemas, std::string_view sourcePath, LoadReport& report);

	struct SubScenePlacementOptions
	{
		const IFieldSchemaSource* Schemas = nullptr; // the script field schemas of Entity script fields; null: none
		std::string SourcePath{};                    // the island's path in diagnostics
		// A play session's Simulation.MaxEntities, checked before any entity is made as PlaySession::CheckEntityCapacity checks
		// a creation (the live entities, and the live, new and pending-destroy ones within twice the cap); 0 checks none.
		uint32_t MaxEntities = 0;
	};

	// What a placement created.
	struct SubScenePlacement
	{
		std::vector<UUID> Entities{}; // every placed entity, in the island's canonical order (its roots' subtrees in turn)
		std::vector<UUID> Roots{};    // the island's roots, now the anchor's last children, in root order
		// The Proxy's own active state before the placement disabled it (Entity::IsActiveSelf); nullopt without a Proxy. A
		// session restores it at the unload.
		std::optional<bool> ProxyWasActive{};
	};

	// Places the island `document` (an island scene's document as the export loads it, read here) under `anchor`, an entity of
	// `scene` with a SubScene component. `report` receives the read's diagnostics. Errors, with nothing changed:
	// InvalidArgument for an anchor that is not a valid entity of `scene` or has no SubScene; the read's errors (Validation,
	// UnsupportedVersion); InvalidState for a derived id already used in `scene` and for the entity cap.
	[[nodiscard]] Result<SubScenePlacement> PlaceSubScene(Scene& scene, Entity anchor, const Json& document, const SubScenePlacementOptions& options,
		LoadReport& report);
	// The same with a document ReadSubSceneDocument read already (a session's preparation); options.SourcePath is unused.
	[[nodiscard]] Result<SubScenePlacement> PlaceSubScene(Scene& scene, Entity anchor, const SubSceneDocument& document,
		const SubScenePlacementOptions& options, LoadReport& report);

	// The live members (`rootsOnly`: the roots) of the island placed under `anchor` (SubSceneMemberTag), wherever scripts moved
	// them since, in canonical order: `members` replaced.
	void CollectSubSceneMembers(const Scene& scene, UUID anchor, bool rootsOnly, std::vector<entt::entity>& members);
	void CollectSubSceneRoots(const Scene& scene, UUID anchor, std::vector<entt::entity>& roots);

	// The unload (decision 3C step 3; the lead's W50.1 review, finding 1, and W50.2 review, finding 2). First every island
	// whose anchor is a member of `anchor`'s island is unloaded the same way, innermost first, in canonical order, so a nested
	// island's entities go with its anchor. A world entity never dies with an island: then each entity that is not a member of
	// `anchor`'s island but whose parent is one (the player standing on an island's raft, a world object a script parented under
	// an island entity) moves to the world's root, keeping its world transform (its local one when the root cannot hold it), in
	// canonical order. Then every member goes (Scene::DestroyEntity, so in a runtime scene at the next flush, with OnDisable,
	// OnDestroy, bodies and voices): the roots in canonical order with their subtrees, then each member a script moved out of
	// them, so a reload never finds its derived ids in use; to keep an island's entity, a script instantiates a copy. Then the
	// Proxy's active state is set back to the state it had before the load (`proxyStates`' entry for the anchor, which the session
	// keeps; enabled without one) and State to Unloaded. `anchor` is a valid entity of `scene` with a SubScene (asserted).
	// Returns the entities destroyed (each with its subtree), the nested islands' included.
	size_t UnloadSubScene(Scene& scene, Entity anchor, const std::map<UUID, bool>& proxyStates = {});

	// The lead's W50.2 review decisions: `entity` (a live entity of `scene`, just created with its subtree: by a script's
	// Scene.CreateEntity or Scene.Instantiate, a native system's CreateEntity, or entity.create in the play scene) joins the
	// island of its parent when the parent is an island's member: each entity of its subtree gets the parent's
	// SubSceneMemberTag Anchor, never Root, so what is made inside an island leaves with it at its unload. An entity created at
	// the world's root or under a world entity stays the world's, and an edit scene, which holds no member, is unchanged.
	// Main thread.
	void JoinParentSubScene(Scene& scene, Entity entity);

	// One anchor's change in a SubScenes phase or a start (SubSceneSystem): an island placed (Loaded, with the entities it
	// created, for the scripts' OnCreate) or destroyed (Unloaded).
	struct SubSceneEvent
	{
		UUID Anchor{};
		bool Loaded = false;
		std::vector<UUID> Created{};
		// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3E): a placement's terrain and mesh shapes its preparation
		// built, which the session hands its physics (PhysicsSystem::AddPlacedIsland); none for an unload or an inline start.
		std::vector<PreparedPhysicsShape> Shapes{};
	};

	class SubSceneSystem;

	// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3A, ADR 0087 decision 3G amended): the owner record of
	// the island assets one asset manager's live sessions stream: the live SubSceneSystems over that manager (a host's play,
	// record, replay, test and scratch sessions, and each session's current and pending scenes' systems), each owning its
	// ledger. A system joins at its construction and leaves at its ReleaseAll or its destruction. Through it a system releases a
	// streamed asset only when no live system's placed, unloading or preparing island references it and no live system's world
	// document keeps it (rule 1), and passes an asset another live system's island references to that system's ledger instead
	// (rule 2: the first such system in the order they joined), so ownership follows use across overlapping sessions: a
	// replacement prepared before the old session ends inherits what its islands use, and a suspended play session keeps what
	// it owns while a test run's sessions come and go. A host keeps one beside its AssetManager (EditorPlayController's,
	// RuntimeApp's) and hands it to every session through PlaySessionSpecification::SubSceneOwners; a session without one keeps
	// its own. The systems of one record share their type registry. Main thread only; outlives every system that joined it.
	class SubSceneAssetOwners
	{
	public:
		SubSceneAssetOwners() = default;
		~SubSceneAssetOwners();

		SubSceneAssetOwners(const SubSceneAssetOwners&) = delete;
		SubSceneAssetOwners& operator=(const SubSceneAssetOwners&) = delete;

		// The live systems that joined and have not left.
		[[nodiscard]] size_t GetSystemCount() const { return m_Systems.size(); }
		// The assets the ledgers ended since the last call released (SubSceneSystem::ReleaseAll without an heir): a host adds
		// them to its safe point's condition for dropping the released assets' mirrors (GpuResourceCache::CollectReleased).
		[[nodiscard]] uint32_t TakeEndReleases();
	private:
		friend class SubSceneSystem;
		std::vector<SubSceneSystem*> m_Systems{}; // in the order they joined; not owned
		uint32_t m_EndReleases = 0;
	};

	struct SubSceneSystemSpecification
	{
		AssetManager* Assets = nullptr; // the session's; null: every load fails
		// The session's script field schemas, shared, so a preparation's read on a job keeps them while it runs.
		Ref<const IFieldSchemaSource> Schemas{};
		uint32_t MaxEntities = 0; // Simulation.MaxEntities
		// The documents that replace their scene assets' (PlaySessionSpecification::SubSceneDocuments: an editor's open island
		// tabs, so Play places them with their unsaved edits); outlives the system.
		const std::map<AssetHandle, Ref<const Json>>* Documents = nullptr;
		// M65 (decision 3D): the jobs a preparation reads its document and builds its shapes on (PlaySessionSpecification::Jobs),
		// outliving the system; null: each preparation completes inline at its start, its loads synchronous (M50's behaviour).
		JobSystem* Jobs = nullptr;
		// M65: called on the main thread when the SubScenes phase's activation of `anchor` begins a wait, before it blocks: test
		// instrumentation (IPlaySessionObserver::OnSubSceneWait), which may let a held job go; never for a start island's wait
		// (PlaceStartIslands: at the session's creation or a transition, before the anchor is the session's scene's); empty:
		// none.
		std::function<void(UUID anchor)> OnWait{};
		// M65 (decision 3G): the document the system's scene started from (a session's start document, a transition's), whose
		// asset references (CollectDocumentAssetReferences, read at the first release) are never released; null: none.
		Ref<const Json> WorldDocument{};
		// M67 (decision 3A): the owner record of the asset manager's live systems (PlaySessionSpecification::SubSceneOwners, or
		// the session's own), which the system joins at its construction and which outlives it; null: a system alone, whose
		// releases consider its own islands and world only.
		SubSceneAssetOwners* Owners = nullptr;
	};

	// M65 (decision 3D): the preparations and activation waits of one system (SubSceneSystem::GetStreamingStats). Preparing is
	// scene state; the rest is progress and wall time, outside the state hash.
	struct SubSceneStreamingStats
	{
		uint32_t Preparing = 0;             // the anchors Preparing
		uint32_t Prepared = 0;              // of them, those whose preparation is complete
		uint32_t Releasing = 0;             // cancelled preparations whose jobs still run (released as they end)
		uint64_t Stalls = 0;                // the activations whose preparation was not complete when their wait began
		double LastStallMilliseconds = 0.0; // the last such wait's wall time
		double MaxStallMilliseconds = 0.0;  // the longest
	};

	// M65 (decision 3D): what a preparation's read gives: the document as a placement reads it (ReadSubSceneDocument) and the
	// assets the components a placement keeps reference (CollectDocumentAssetReferences, the world's settings left out:
	// GetSubSceneSettingRule), sorted and unique.
	struct SubSceneRead
	{
		Ref<const SubSceneDocument> Document{};
		std::vector<AssetHandle> Assets{};
	};

	// M65: the read of a preparation, on a job: `document` read strictly (ReadSubSceneDocument's errors) and its references.
	// Pure.
	[[nodiscard]] Result<SubSceneRead> ReadSubScenePreparation(const TypeRegistry& registry, const Json& document, const IFieldSchemaSource* schemas,
		std::string_view sourcePath);

	// The play session's sub-scenes (decision 3C): the requests of SubScene:Load and SubScene:Unload, the SubScenes phase of
	// each world tick and the start islands, over the session's current scene. Its preparations are outside the scene and so
	// outside the state hash; what they change (State, ActivationTick, the placed entities) is scene data. A scene transition
	// makes a new system, so a pending request goes with the old scene; M67: the old system's ledger passes to the new one's
	// (ReleaseAll with an heir).
	//
	// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3D): a preparation runs between its request and its activation
	// tick in stages, each on the main thread when the one before it is done: its document (an open tab's, or its scene asset's
	// AssetManager::LoadAsync), read on a job (ReadSubScenePreparation), then each asset the document references loaded with
	// LoadAsync, then its terrain and mesh collider shapes built on a job (PreparePhysicsShapes, at the anchor's world matrix at
	// the start). Readiness never reaches the simulation: the activation tick waits for the preparation, so it reads the same
	// document, assets and shapes whenever the jobs ended. A cancelled preparation keeps its jobs' handles until they end, and
	// their results are taken and released on the main thread; the destructor waits for them.
	class SubSceneSystem
	{
	public:
		// M67: joins the specification's owner record (Owners).
		explicit SubSceneSystem(const SubSceneSystemSpecification& specification);
		// Waits for every preparation's jobs, cancelled ones included, and releases their results; leaves the owner record. It
		// releases no asset: a session's end and a scene transition end the ledger first (ReleaseAll).
		~SubSceneSystem();

		SubSceneSystem(const SubSceneSystem&) = delete;
		SubSceneSystem& operator=(const SubSceneSystem&) = delete;

		// SubScene:Load (`load`) or SubScene:Unload of the anchor `anchor` at the world tick `worldTick` (the running tick in a
		// fixed step, the next one in the frame phase): a load of an Unloaded or Failed anchor sets Preparing and
		// ActivationTick = worldTick + ActivationDelayTicks, of an Unloading one cancels the unload (Loaded); an unload of a
		// Loaded anchor sets Unloading, of a Preparing one cancels it (Unloaded, its preparation released when its jobs end); any
		// other request changes nothing. Errors: NotFound for an anchor that is not a live entity of `scene` with a SubScene;
		// InvalidState for an ActivationTick past the UInt32 range.
		[[nodiscard]] Status Request(Scene& scene, UUID anchor, bool load, uint64_t worldTick);

		// The SubScenes phase of the world tick `worldTick` over the effectively enabled anchors in canonical order (each
		// counted in Scene::AddEntitiesVisited), after Poll: Distance requests (an Unloaded anchor whose Source is within
		// LoadDistance of Center goes Preparing, a Loaded or Preparing one beyond UnloadDistance unloads or cancels; squared
		// distances of the world matrices as the phase finds them; a Failed one beyond UnloadDistance returns to Unloaded, so
		// leaving and coming back retries), then each request's start (M65: a null Scene, an unknown asset or one that is not a
		// Scene sets Failed now; otherwise its preparation starts, zone SubScenes::Prepare, and nothing else changes; a Scene
		// changed while Preparing starts another), then the unloads, then the activations of the Preparing anchors whose
		// ActivationTick has come (an anchor an earlier unload of the phase destroyed is passed by): each waits until its
		// preparation is complete (zone SubScenes::Wait: on its own jobs, then AssetManager::WaitFor its loads, which drains the
		// main-thread queue), then a failure the preparation found sets Failed, logged, or the island is placed. An unload
		// restores the Proxy's state from before the load. `events` receives each placement (with its prepared shapes) and
		// unload, in canonical order of their anchors.
		void Step(Scene& scene, uint64_t worldTick, std::vector<SubSceneEvent>& events);

		// The start islands of a scene just loaded (a session's start document, a transition's). First every anchor's State and
		// ActivationTick return to their defaults (Unloaded, 0): they are runtime state, so a document holding others (a hand
		// edit, a scene saved from an entity.duplicate of a Loaded anchor in play) cannot block a load. Then every effectively
		// enabled anchor that is Manual with LoadOnStart, or Distance with its Source within LoadDistance (world matrices
		// current, the caller's), is prepared (its shapes left to the session's setup), waited for and placed now in canonical
		// order, ActivationTick 0. `events` receives the placements.
		void PlaceStartIslands(Scene& scene, std::vector<SubSceneEvent>& events);

		// M65: advances every preparation's stages as far as their jobs have come and releases the results of the cancelled ones
		// whose jobs ended, on the main thread; changes nothing in the scene. Step runs it first; the session runs it in the
		// ticks the world pause holds the phase, so a running preparation runs on.
		void Poll();

		// M65: the preparations and the activation waits (SubSceneStreamingStats).
		[[nodiscard]] SubSceneStreamingStats GetStreamingStats(const Scene& scene) const;
		// M65: whether `anchor`'s preparation is complete (progress: never read by the simulation).
		[[nodiscard]] bool IsPrepared(UUID anchor) const;

		// M65 (decision 3F): the assets each preparation loaded once its loads are done (GpuResourceCache::QueuePrefetch's
		// handles), each taken once: the preparations in canonical order of their anchors, each one's in handle order. Progress,
		// for the host's GPU prefetch: never read by the simulation.
		[[nodiscard]] std::vector<AssetHandle> TakePrefetch(const Scene& scene);

		// M65 (decision 3G, the ledger): the streamed assets are those a preparation found Unloaded or Loading when its round
		// started and loaded. An island's unload, a cancelled or failed preparation and an anchor gone queue the streamed
		// assets they reference for release; this releases (AssetManager::Release) each queued asset that no Loaded,
		// Unloading or Preparing island references (a preparation's once its document is read), that the world's start
		// document (WorldDocument) does not list and that is no render dependency of a listed asset loaded now (a mesh's
		// slots' default materials, a material's textures), in handle order, and drops the others from the queue (an island
		// that references one releases it at its own unload). An asset still Loading, or whose release is refused for now
		// (InvalidState: its source importing, its last import failed, a dry run), stays queued for the next call. Returns the
		// assets released. The host calls it through PlaySession::ReleaseStreamedAssets at its safe point, between
		// frames; it changes the asset manager only (a released asset loads again at its version), never the scene.
		// M67 (decision 3A): the islands and worlds are those of every live system of the owner record (Owners), read with
		// `scene`'s type registry: a queued asset another live system's island references passes to that system's ledger
		// (rule 2), and one another live system's world keeps is dropped as the system's own world's is.
		[[nodiscard]] uint32_t ReleaseAssets(const Scene& scene);
		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3A, ADR 0087 decision 3G amended): ends the
		// ledger, at a session's end (PlaySession::ReleaseAllStreamedAssets) and at a scene transition; `scene` is the system's
		// scene. Every preparation ends (its streamed assets join the ledger, as a cancellation's do) and no island of the
		// system counts as a user from then on.
		// - Without an heir: it waits for its preparations' jobs and its streamed assets' loads (AssetManager::WaitFor), then
		//   each streamed asset another live system's island references passes to that system's ledger (rule 2), one a live
		//   system's world keeps is dropped, and every other is released now, in handle order; a release refused for now
		//   (InvalidState: its source importing, a dry run) leaves that asset loaded, in no ledger. Returns the assets released,
		//   which the owner record also counts for the host (SubSceneAssetOwners::TakeEndReleases).
		// - With an heir (a scene transition's incoming system, or a cancelled transition's current one): the whole ledger
		//   passes to the heir's, queued for release at the heir's next ReleaseAssets (the host's next safe point), which keeps
		//   what the heir's islands use and its world lists and releases the rest; it waits for nothing (the destructor takes the
		//   running jobs) and returns 0.
		// Then the system leaves its owner record. Main thread; changes the asset manager only, never the scene.
		[[nodiscard]] uint32_t ReleaseAll(const Scene& scene, SubSceneSystem* heir = nullptr);

		// The anchors whose State is Loaded and the entities their islands placed (counted at each placement), for the
		// performance readout (ScriptPerformanceStats' SubScenesLoaded and SubSceneEntities). Deterministic.
		[[nodiscard]] uint32_t CountLoaded(const Scene& scene) const;
		[[nodiscard]] uint32_t CountPlacedEntities(const Scene& scene) const;
	private:
		enum class PreparationStage : uint8_t
		{
			Document, // the scene asset's load
			Read,     // the read on a job
			Assets,   // the referenced assets' loads
			Shapes,   // the shapes on a job
			Done      // complete: Document (and Shapes) or Failure
		};

		// One anchor's preparation (decision 3D). A handle is valid while its result is not taken.
		struct Preparation
		{
			AssetHandle Scene{};
			std::string SourcePath{};
			const TypeRegistry* Registry = nullptr; // the scene's, frozen and outliving every job
			glm::mat4 AnchorWorld = glm::mat4(1.0f);
			glm::bvec3 AnchorMirror = glm::bvec3(false);
			bool BuildShapes = true; // false for the start islands, whose shapes the session's setup builds
			PreparationStage Stage = PreparationStage::Document;
			JobHandle<AssetRef<Asset>> DocumentLoad{};
			JobHandle<SubSceneRead> Read{};
			// The referenced assets, in handle order: the document's, then (M65, W65.3) their render dependencies, a mesh's slots'
			// default materials and a material's textures, loaded in rounds until a round adds none.
			std::vector<AssetHandle> Assets{};
			std::vector<AssetHandle> Round{}; // the handles of Loads, the current round's
			std::vector<JobHandle<AssetRef<Asset>>> Loads{};
			std::vector<AssetHandle> Streamed{}; // of Assets and Scene, those found Unloaded when this preparation loaded them
			std::vector<AssetHandle> Prefetch{}; // Assets loaded, until TakePrefetch takes them
			JobHandle<std::vector<PreparedPhysicsShape>> ShapesJob{};
			// The results.
			Ref<const SubSceneDocument> Document{};
			std::map<AssetHandle, AssetRef<Asset>> Loaded{}; // lookups only
			std::vector<PreparedPhysicsShape> Shapes{};
			std::optional<Error> Failure{};
		};

		// Starts `anchor`'s preparation of the scene asset `handle` (zone SubScenes::Prepare); inline without jobs. Errors, with
		// nothing started: InvalidArgument for the null handle; InvalidState without an asset manager (and no open document);
		// NotFound for an unknown asset; Validation for an asset that is not a Scene.
		[[nodiscard]] Status Start(Entity anchor, AssetHandle handle, bool buildShapes);
		// The stages of `preparation` run inline (no job system).
		void PrepareInline(Preparation& preparation) const;
		// Moves `preparation` on as far as its jobs have come; true once it is Done.
		bool Advance(Preparation& preparation) const;
		// M65 (W65.3): starts `preparation`'s round of loads of `handles` (LoadAsync each, in order), noting the streamed ones.
		void StartLoadRound(Preparation& preparation, std::span<const AssetHandle> handles) const;
		// Blocks until the job of `preparation`'s current stage has ended.
		static void WaitForStage(const Preparation& preparation);
		// Waits until `anchor`'s preparation is complete and its loads are published (zone SubScenes::Wait); `activation`
		// counts a wait that blocked as a stall.
		void Wait(UUID anchor, Preparation& preparation, bool activation);
		// Drops `anchor`'s preparation: kept among the cancelled ones while a job of it runs.
		void Abandon(UUID anchor);
		// Places `anchor`'s prepared island; State Loaded, or Failed with the error logged. True when placed, with `event` set.
		bool Activate(Scene& scene, Entity anchor, Preparation& preparation, SubSceneEvent& event);
		// A failed load: State Failed, the preparation dropped, the error logged once.
		void Fail(const Scene& scene, Entity anchor, const Error& error);
		// M65 (decision 3G): `preparation`'s streamed assets join the session's, and with `release` its references are queued.
		void NoteStreamed(Preparation& preparation, bool release);
		// M65: queues the streamed assets of `references` for release (ReleaseAssets).
		void QueueReleases(std::span<const AssetHandle> references);
		// M67: blocks until every job `preparation` started has ended, and takes their results.
		static void TakeJobs(Preparation& preparation);
		// M67: the world start document's references (sorted, read once with `registry`).
		const std::vector<AssetHandle>& ReadWorldAssets(const TypeRegistry& registry);
		// M67 (decision 3A): applies the release queue: rule 1 over the owner record's live systems (this one's islands count
		// as users unless `ended`), rule 2's hand-offs; returns the assets released.
		[[nodiscard]] uint32_t ApplyReleases(const Scene& scene, bool ended);
		// M67: leaves the owner record, if it joined one.
		void LeaveOwners();
	private:
		SubSceneSystemSpecification m_Specification{};
		std::map<UUID, Preparation> m_Prepared{}; // by anchor: the Preparing anchors' preparations (lookup only)
		std::vector<Preparation> m_Abandoned{};   // cancelled preparations whose jobs still run
		std::map<UUID, uint32_t> m_Placed{};      // by anchor: the entities its island's placement created (lookup only)
		std::map<UUID, bool> m_ProxyActive{};     // by anchor: its Proxy's own active state before the placement (lookup only)
		SubSceneStreamingStats m_Streaming{};     // the stalls (Preparing and Prepared are counted when asked)
		// M65 (decision 3G): the streamed assets not released yet, each placed island's references (its preparation's Assets and
		// Scene) by anchor (lookup only), the release queue, and the world's start document's references (sorted, read once).
		std::set<AssetHandle> m_Streamed{};
		std::map<UUID, std::vector<AssetHandle>> m_IslandAssets{};
		std::set<AssetHandle> m_Releases{};
		std::optional<std::vector<AssetHandle>> m_WorldAssets{};
	};

}
