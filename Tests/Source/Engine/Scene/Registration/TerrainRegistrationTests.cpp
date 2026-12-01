#include "TestsPCH.h"

#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Reflection/ValidationContext.h"
#include "Engine/Scene/Components/BuiltinComponents.h"
#include "Support/SceneTestFixture.h"

#include <string>
#include <string_view>

// The Terrain category (M26, C26.1, C-TERR; Docs/Decisions/0037-m26-contract.md decision 4): the contract registers the
// Terrain and the TerrainCollider (collision split from the drawing, as TilemapCollider is from TilemapRenderer), so these
// cases are live; their behaviour is frozen by the skipped cases of the terrain's import, physics, rendering and editing.

namespace Engine {

	namespace {

		const ComponentInfo& RequireTerrainComponent(const TypeRegistry& registry, std::string_view name)
		{
			const ComponentInfo* info = registry.FindComponent(name);
			REQUIRE_MESSAGE(info != nullptr, name);
			return *info;
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("TerrainRegistration: the Terrain and its collider are registered after the probes, the collider requiring the Terrain")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			// The Probes category ends with M42's PlanarReflection (Docs/Decisions/0059-m42-planar-reflections.md decision 3).
			const ComponentInfo& lastProbes = RequireTerrainComponent(*registry, "PlanarReflection");
			const ComponentInfo& terrain = RequireTerrainComponent(*registry, "Terrain");
			const ComponentInfo& collider = RequireTerrainComponent(*registry, "TerrainCollider");
			CHECK(terrain.GetIndex() == lastProbes.GetIndex() + 1);
			CHECK(collider.GetIndex() == terrain.GetIndex() + 1);
			for (const ComponentInfo* info : { &terrain, &collider })
			{
				CAPTURE(info->GetName());
				CHECK(info->GetCategory() == "Terrain");
				REQUIRE(info->GetRequires().size() == 1);
				CHECK(info->GetExcludes().empty());
			}
			// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3A): Terrain 2; the collider stays at version 1.
			CHECK(terrain.GetVersion() == 2);
			CHECK(collider.GetVersion() == 1);
			CHECK(terrain.GetRequires()[0] == registry->FindComponent("Transform"));
			CHECK(collider.GetRequires()[0] == &terrain);
			CHECK(terrain.FindField("Heightfield")->GetMeta().AssetFilter == "Heightfield");
			CHECK(terrain.FindField("SplatMap")->GetMeta().AssetFilter == "Texture");
			CHECK(terrain.FindField("SplatMap2")->GetMeta().AssetFilter == "Texture");
			CHECK(terrain.FindField("CastShadows")->GetKind() == FieldType::Bool);
			CHECK(terrain.FindField("ShadowLodOffset")->GetKind() == FieldType::UInt32);
			CHECK(terrain.FindField("TriplanarSlope")->GetMeta().Unit == "deg");
			REQUIRE(terrain.FindField("Layers") != nullptr);
			CHECK(terrain.FindField("Layers")->GetKind() == FieldType::Array);
			const StructInfo* layer = registry->FindStruct("TerrainLayer");
			REQUIRE(layer != nullptr);
			CHECK(layer->FindField("BaseColorMap")->GetMeta().AssetFilter == "Texture");
			CHECK(layer->FindField("NormalMap")->GetMeta().AssetFilter == "Texture");
			CHECK(layer->FindField("Triplanar")->GetKind() == FieldType::Bool);
			CHECK(layer->FindField("Surface")->GetKind() == FieldType::String);
			CHECK(layer->FindField("Friction")->GetKind() == FieldType::Float);
			CHECK(layer->FindField("Restitution")->GetKind() == FieldType::Float);
			CHECK(collider.FindField("Layer")->GetKind() == FieldType::String);
		}

		// M54 (decision 3A): the four-layer case, changed by Docs/Decisions/0074-m54-terrain-for-islands.md: eight layers, and
		// each layer's Surface name at most MaxTerrainSurfaceNameBytes of valid UTF-8.
		TEST_CASE("TerrainRegistration: a terrain holds at most eight layers")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const ComponentInfo& info = RequireTerrainComponent(*registry, "Terrain");
			ResolveContext resolve;
			resolve.Registry = registry.get();
			TerrainComponent terrain;
			terrain.Layers.resize(MaxTerrainLayers);
			ValidationContext valid;
			info.Validate(&terrain, resolve, valid);
			CHECK(valid.GetErrorCount() == 0);
			terrain.Layers.resize(MaxTerrainLayers + 1);
			ValidationContext invalid;
			info.Validate(&terrain, resolve, invalid);
			CHECK(invalid.GetErrorCount() == 1);

			static_assert(MaxTerrainLayers == 8);
			TerrainComponent named;
			named.Layers.resize(2);
			named.Layers[0].Surface = std::string(MaxTerrainSurfaceNameBytes, 's');
			ValidationContext longest;
			info.Validate(&named, resolve, longest);
			CHECK(longest.GetErrorCount() == 0);
			named.Layers[1].Surface = std::string(MaxTerrainSurfaceNameBytes + 1, 's');
			ValidationContext tooLong;
			info.Validate(&named, resolve, tooLong);
			CHECK(tooLong.GetErrorCount() == 1);
			named.Layers[1].Surface = std::string(1, static_cast<char>(0xFF)); // a lone continuation byte: not UTF-8
			ValidationContext malformed;
			info.Validate(&named, resolve, malformed);
			CHECK(malformed.GetErrorCount() == 1);
		}
	}

}
