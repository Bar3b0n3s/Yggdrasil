#pragma once

#include "Engine/Asset/AssetHandle.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Json/Json.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/UUID.h"
#include "Engine/Scene/LoadReport.h"

#include <entt/entity/fwd.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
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
// island's UniquePerScene components (Environment, Sky, PostProcess, Fog, VolumetricFog, Navigation, Wind, M61's Weather), an Ocean Water
// and a nested SubScene are left out, and a Camera or AudioListener whose Primary is true is placed with Primary false,
// whatever the canonical or UUID order. A successful placement then disables the anchor's Proxy (when it names an entity of
// the scene that is neither the anchor nor one of its ancestors, SUBSCENE_INVALID's case) and sets State to Loaded; its
// ActivationTick is the caller's. A failure (a document the strict read refuses, a derived id already used, the entity cap)
// creates nothing and changes nothing: the caller records it (State Failed in a session).
//
// Main thread only, like the scene.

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
	};

	struct SubSceneSystemSpecification
	{
		AssetManager* Assets = nullptr;              // the session's; null: every load fails
		const IFieldSchemaSource* Schemas = nullptr; // the session's script field schemas
		uint32_t MaxEntities = 0;                    // Simulation.MaxEntities
		// The documents that replace their scene assets' (PlaySessionSpecification::SubSceneDocuments: an editor's open island
		// tabs, so Play places them with their unsaved edits); outlives the system.
		const std::map<AssetHandle, Ref<const Json>>* Documents = nullptr;
	};

	// The play session's sub-scenes (decision 3C): the requests of SubScene:Load and SubScene:Unload, the SubScenes phase of
	// each world tick and the start islands, over the session's current scene. Its preparations (the read documents) are
	// outside the scene and so outside the state hash; what they change (State, ActivationTick, the placed entities) is scene
	// data. A scene transition makes a new system, so a pending request goes with the old scene.
	class SubSceneSystem
	{
	public:
		explicit SubSceneSystem(const SubSceneSystemSpecification& specification);

		// SubScene:Load (`load`) or SubScene:Unload of the anchor `anchor` at the world tick `worldTick` (the running tick in a
		// fixed step, the next one in the frame phase): a load of an Unloaded or Failed anchor sets Preparing and
		// ActivationTick = worldTick + ActivationDelayTicks, of an Unloading one cancels the unload (Loaded); an unload of a
		// Loaded anchor sets Unloading, of a Preparing one cancels it (Unloaded); any other request changes nothing. Errors:
		// NotFound for an anchor that is not a live entity of `scene` with a SubScene; InvalidState for an ActivationTick past
		// the UInt32 range.
		[[nodiscard]] Status Request(Scene& scene, UUID anchor, bool load, uint64_t worldTick);

		// The SubScenes phase of the world tick `worldTick` over the effectively enabled anchors in canonical order (each
		// counted in Scene::AddEntitiesVisited): Distance requests (an Unloaded anchor whose Source is within LoadDistance of
		// Center goes Preparing, a Loaded or Preparing one beyond UnloadDistance unloads or cancels; squared distances of the
		// world matrices as the phase finds them; a Failed one beyond UnloadDistance returns to Unloaded, so leaving and coming
		// back retries), then each request's first preparation (its document loaded and read; a failure sets Failed), then the
		// unloads, then the activations of the Preparing anchors whose ActivationTick has come (an anchor an earlier unload of
		// the phase destroyed is passed by). An unload restores the Proxy's state from before the load. `events` receives each
		// placement and unload, in canonical order of their anchors.
		void Step(Scene& scene, uint64_t worldTick, std::vector<SubSceneEvent>& events);

		// The start islands of a scene just loaded (a session's start document, a transition's). First every anchor's State and
		// ActivationTick return to their defaults (Unloaded, 0): they are runtime state, so a document holding others (a hand
		// edit, a scene saved from an entity.duplicate of a Loaded anchor in play) cannot block a load. Then every effectively
		// enabled anchor that is Manual with LoadOnStart, or Distance with its Source within LoadDistance (world matrices
		// current, the caller's), is prepared and placed now in canonical order, ActivationTick 0. `events` receives the
		// placements.
		void PlaceStartIslands(Scene& scene, std::vector<SubSceneEvent>& events);

		// The anchors whose State is Loaded and the entities their islands placed (counted at each placement), for the
		// performance readout (ScriptPerformanceStats' SubScenesLoaded and SubSceneEntities). Deterministic.
		[[nodiscard]] uint32_t CountLoaded(const Scene& scene) const;
		[[nodiscard]] uint32_t CountPlacedEntities(const Scene& scene) const;
	private:
		struct Prepared
		{
			AssetHandle Scene{};
			Ref<const SubSceneDocument> Document{};
		};

		// The scene asset `handle` (or its open document) read for placement, or the error that fails its load.
		[[nodiscard]] Result<Ref<const SubSceneDocument>> Prepare(const Scene& scene, AssetHandle handle) const;
		// Places `anchor`'s prepared island; State Loaded, or Failed with the error logged. True when placed, with `event` set.
		bool Activate(Scene& scene, Entity anchor, const SubSceneDocument& document, SubSceneEvent& event);
		// A failed load: State Failed, the preparation dropped, the error logged once.
		void Fail(const Scene& scene, Entity anchor, const Error& error);
	private:
		SubSceneSystemSpecification m_Specification{};
		std::map<UUID, Prepared> m_Prepared{}; // by anchor: the Preparing anchors' read documents (lookup only)
		std::map<UUID, uint32_t> m_Placed{};   // by anchor: the entities its island's placement created (lookup only)
		std::map<UUID, bool> m_ProxyActive{};  // by anchor: its Proxy's own active state before the placement (lookup only)
	};

}
