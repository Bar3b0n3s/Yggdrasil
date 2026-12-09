#pragma once

#include "Engine/Asset/AssetHandle.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Json/Json.h"

#include <vector>

// The asset dependencies of an entity document (SceneImporter, PrefabImporter, the play session's island preparations): the
// handles its components reference (§7.5 "prefab -> meshes and materials"). M65 (Docs/Decisions/0087-m65-island-streaming.md
// decision 3D) moved it from AssetPipeline/Private to Scene, so an island's preparation loads what its document references.

namespace Engine {

	class IFieldSchemaSource;
	class TypeRegistry;

	// Every valid asset handle the components of a canonical scene or prefab document ("Entities", each with
	// "Components") reference through AssetRef fields, found through `registry` (frozen): AssetRef fields at any depth of
	// arrays, maps and structs, and Variant values whose schema resolves to an AssetRef, through `schemas` when given (a
	// Script component's Fields, typed by each slot's script, as the replay fingerprint reads them; World Tree brief 14's
	// play gate passes the editor's script field schemas) and otherwise without external schemas (a PrefabOverride's Value
	// targeting a MeshRenderer's Mesh; the importers pass none, since a scene imports without its scripts' schemas).
	// Unknown components, which have no schema, contribute nothing. Sorted and unique. Pure.
	[[nodiscard]] std::vector<AssetHandle> CollectDocumentAssetReferences(const Json& document, const TypeRegistry& registry,
		const IFieldSchemaSource* schemas = nullptr);

}
