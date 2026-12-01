#include "TestsPCH.h"

#include "Engine/Scripting/ScriptEngine.h"

#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Asset/TerrainGeometry.h"
#include "Engine/Asset/TextureData.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Engine/Scripting/ScriptApiRegistry.h"
#include "Support/ScriptTestFixture.h"

#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The terrain script surface (M26, C-TERR; Docs/Decisions/0037-m26-contract.md decision 26, stream T-B): Terrain:SampleHeight
// and SampleNormal read the surface under a world point by Asset/TerrainGeometry.h's rule, through the terrain entity's world
// matrix: its XZ in the terrain's local space, the local surface there, and back to world space.

namespace Engine {

	namespace {

		constexpr AssetHandle HillHandle{ 0x7e44a1u };
		constexpr AssetHandle MissingHandle{ 0x7e44a2u };
		constexpr AssetHandle HoledHandle{ 0x7e44a3u };
		constexpr AssetHandle SplatHandle{ 0x7e44a4u };
		constexpr AssetHandle Splat2Handle{ 0x7e44a5u };

		// M54: a raw 8 x 8 RGBA8 splat map, one texel a cell of a 9 x 9 heightfield, every texel `texel` but cell (5, 5)'s, which
		// is `marked`.
		Ref<TextureData> MakeSplat(std::array<uint8_t, 4> texel, std::array<uint8_t, 4> marked)
		{
			Ref<TextureData> texture = CreateRef<TextureData>();
			texture->Format = TextureFormat::RGBA8Unorm;
			texture->Width = 8;
			texture->Height = 8;
			texture->Mips = { TextureMip{ .Width = 8, .Height = 8, .Offset = 0, .Size = 8 * 8 * 4 } };
			texture->Pixels.resize(8 * 8 * 4);
			for (uint32_t index = 0; index < 64; ++index)
			{
				const std::array<uint8_t, 4>& value = index == 5 + 8 * 5 ? marked : texel;
				for (uint32_t channel = 0; channel < 4; ++channel)
					texture->Pixels[index * 4 + channel] = static_cast<std::byte>(value[channel]);
			}
			return texture;
		}

		// 9 x 9 samples rising along +X to 32,000, with sample (4, 4) raised by 12,000.
		Ref<HeightfieldData> MakeHill()
		{
			Ref<HeightfieldData> heightfield = CreateRef<HeightfieldData>(MakeFlatHeightfield(9));
			for (uint32_t z = 0; z < 9; ++z)
			{
				for (uint32_t x = 0; x < 9; ++x)
					heightfield->Heights[x + 9 * z] = static_cast<uint16_t>(x * 4000u + (x == 4 && z == 4 ? 12000u : 0u));
			}
			return heightfield;
		}

		// M54: the hill with sample (6, 2) a hole.
		Ref<HeightfieldData> MakeHoledHill()
		{
			Ref<HeightfieldData> heightfield = CreateRef<HeightfieldData>(*MakeHill());
			heightfield->Holes.assign(81, 0);
			heightfield->Holes[6 + 9 * 2] = 1;
			return heightfield;
		}

		// An entity `name` with a Terrain of `heightfield` over 8 x 8 metres, 6 m high, moved, turned a quarter about +Y and
		// scaled non-uniformly, so every part of its world matrix enters the sampling.
		Entity AddTerrain(Scene& scene, std::string_view name, AssetHandle heightfield)
		{
			Entity entity = scene.CreateEntity(name);
			entity.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(3.0f, -2.0f, 1.0f);
				transform.Rotation = glm::quat(0.70710677f, 0.0f, 0.70710677f, 0.0f); // a quarter turn about +Y
				transform.Scale = glm::vec3(2.0f, 0.5f, 1.5f);
			});
			TerrainComponent terrain;
			terrain.Heightfield.SetHandle(heightfield);
			terrain.Size = glm::vec2(8.0f);
			terrain.HeightScale = 6.0f;
			entity.AddComponent<TerrainComponent>(terrain);
			return entity;
		}

		// The world point over the local point (x, z) of `entity`'s terrain, its surface's world height and its world unit
		// normal there, from the local surface and the entity's world matrix.
		struct ExpectedSurface
		{
			glm::vec3 Query = glm::vec3(0.0f);
			float Height = 0.0f;
			glm::vec3 Normal = glm::vec3(0.0f, 1.0f, 0.0f);
		};

		ExpectedSurface GetExpectedSurface(ConstEntity entity, const HeightfieldData& heightfield, glm::vec2 local)
		{
			const TerrainComponent& terrain = entity.GetComponent<TerrainComponent>();
			const TerrainExtent extent{ .Size = terrain.Size, .HeightScale = terrain.HeightScale };
			const std::optional<float> height = SampleTerrainHeight(heightfield, extent, local);
			const std::optional<glm::vec3> normal = SampleTerrainNormal(heightfield, extent, local);
			REQUIRE(height.has_value());
			REQUIRE(normal.has_value());
			const glm::mat4 world = TransformSystem::ComputeWorldMatrix(entity);
			// A query point 10 m above the local plane: only its XZ in the terrain's space matters.
			return ExpectedSurface{ .Query = glm::vec3(world * glm::vec4(local.x, 10.0f, local.y, 1.0f)),
				.Height = glm::vec3(world * glm::vec4(local.x, *height, local.y, 1.0f)).y,
				.Normal = glm::normalize(glm::inverseTranspose(glm::mat3(world)) * *normal) };
		}

		std::string FormatVector(const glm::vec3& value)
		{
			return std::format("vector.create({}, {}, {})", value.x, value.y, value.z);
		}

		void CheckTerrainScript(Test::ScriptTestFixture& fixture, std::string_view source)
		{
			const Result<ScriptEvaluation> result = fixture.Evaluate(source);
			REQUIRE_MESSAGE(result.has_value(), (result ? std::string() : result.error().ToString()));
			CHECK(result->Value.Get() == Json(true));
		}

		// The acceptance case's work in `mode`, whose API coverage it adds to `snapshots` ("ScriptApi: every registered
		// function, method, property, operator and constructor has a test").
		void TerrainCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
		{
			Test::ScriptTestFixture fixture({ .Mode = mode, .TestMode = true });
			const Ref<HeightfieldData> hill = MakeHill();
			fixture.GetAssetManager().Publish(HillHandle, hill, "Assets/Terrain/Hill.heightfield");
			Scene& scene = fixture.GetScene();
			const Entity terrain = AddTerrain(scene, "Hill", HillHandle);
			static_cast<void>(AddTerrain(scene, "Bare", AssetHandle()));
			static_cast<void>(AddTerrain(scene, "Broken", MissingHandle));
			REQUIRE(fixture.Start());
			const uint64_t revision = scene.GetRevision();

			// On the raised sample's triangle (local (3.7, 3.4), above the cell's diagonal) and on the plain ramp (local (6.2,
			// 0.9)); outside the terrain (local (-0.5, 2) and (2, 8.5)) nothing.
			const ExpectedSurface bump = GetExpectedSurface(terrain, *hill, glm::vec2(3.7f, 3.4f));
			const ExpectedSurface ramp = GetExpectedSurface(terrain, *hill, glm::vec2(6.2f, 0.9f));
			const glm::mat4 world = TransformSystem::ComputeWorldMatrix(terrain);
			const glm::vec3 west(world * glm::vec4(-0.5f, 0.0f, 2.0f, 1.0f));
			const glm::vec3 north(world * glm::vec4(2.0f, 0.0f, 8.5f, 1.0f));
			CheckTerrainScript(fixture, std::format(R"(
local hill = Scene.FindByName("Hill").Terrain
local function near(a, b) return math.abs(a - b) < 1e-4 end
local function nearVector(a, b) return vector.magnitude(a - b) < 1e-4 end
for _, case in {{ {{{}, {}, {}}}, {{{}, {}, {}}} }} do
	local query, height, normal = case[1], case[2], case[3]
	assert(near(hill:SampleHeight(query), height))
	assert(nearVector(hill:SampleNormal(query), normal))
	assert(near(vector.magnitude(hill:SampleNormal(query)), 1))
end
assert(hill:SampleHeight({}) == nil and hill:SampleNormal({}) == nil)
assert(hill:SampleHeight({}) == nil and hill:SampleNormal({}) == nil)
local bare = Scene.FindByName("Bare").Terrain
assert(bare:SampleHeight(vector.zero) == nil and bare:SampleNormal(vector.zero) == nil)
local broken = Scene.FindByName("Broken").Terrain
assert(broken:SampleHeight(vector.create(3, 0, 1)) == nil and broken:SampleNormal(vector.create(3, 0, 1)) == nil)
assert(not pcall(function() return hill:SampleHeight(vector.create(0 / 0, 0, 0)) end))
assert(hill:SampleLayer({}) == 1 and hill:SampleLayer({}) == nil and bare:SampleLayer(vector.zero) == nil)
return true
)",
											FormatVector(bump.Query), bump.Height, FormatVector(bump.Normal), FormatVector(ramp.Query), ramp.Height, FormatVector(ramp.Normal), FormatVector(west), FormatVector(west), FormatVector(north), FormatVector(north), FormatVector(ramp.Query), FormatVector(west)));
			// Reads only.
			CHECK(scene.GetRevision() == revision);
			CHECK(fixture.ExternalMutations.empty());
			CHECK(fixture.Errors.empty());
			const auto coverage = fixture.GetApi().GetCoverage(mode);
			REQUIRE(coverage);
			snapshots.push_back(*coverage);
		}

	}

	namespace Test {

		void RunTerrainBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
		{
			TerrainCoverage(mode, snapshots);
		}

	}

	TEST_SUITE("Scripting")
	{
		TEST_CASE("ScriptTerrain: SampleHeight and SampleNormal read the surface under a world point, nil outside it or without a heightfield")
		{
			std::vector<ScriptApiCoverage> snapshots;
			TerrainCoverage(RunModes::Editor, snapshots);
		}

		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3I): a hole triangle has no surface, so SampleHeight,
		// SampleNormal and SampleLayer are nil over it, and SampleLayer names the cell's layer, 1-based, by Asset/TerrainLayers.h's
		// rule (the largest of the eight weights at the cell's texel, SplatMap2's layers 5 to 8 included); a splat map that is
		// not raw gives no layer.
		TEST_CASE("ScriptTerrain: SampleHeight, SampleNormal and SampleLayer are nil over a hole, and SampleLayer names the cell's layer")
		{
			Test::ScriptTestFixture fixture;
			const Ref<HeightfieldData> holed = MakeHoledHill();
			fixture.GetAssetManager().Publish(HoledHandle, holed, "Assets/Terrain/Holed.heightfield");
			// Green (layer 2) everywhere, blue (layer 3) in cell (5, 5); the second map's alpha (layer 8) outweighs it at cell (5, 5)
			// alone... and nowhere else.
			fixture.GetAssetManager().Publish(SplatHandle, MakeSplat({ 0, 255, 0, 0 }, { 0, 55, 200, 0 }), "Assets/Terrain/Holed.splat.png");
			fixture.GetAssetManager().Publish(Splat2Handle, MakeSplat({ 0, 0, 0, 0 }, { 0, 0, 0, 230 }), "Assets/Terrain/Holed.splat2.png");
			Entity terrain = AddTerrain(fixture.GetScene(), "Holed", HoledHandle);
			terrain.Patch<TerrainComponent>([](TerrainComponent& component)
			{
				component.SplatMap.SetHandle(SplatHandle);
				component.Layers.resize(8);
			});
			REQUIRE(fixture.Start());
			const glm::mat4 world = TransformSystem::ComputeWorldMatrix(terrain);
			// Local (6.2, 2.3) lies in cell (6, 2)'s upper triangle, which holds the hole sample; (1.5, 1.5) and (5.5, 5.5) do not.
			const glm::vec3 hole(world * glm::vec4(6.2f, 0.0f, 2.3f, 1.0f));
			const glm::vec3 green(world * glm::vec4(1.5f, 0.0f, 1.5f, 1.0f));
			const glm::vec3 marked(world * glm::vec4(5.5f, 0.0f, 5.5f, 1.0f));
			CheckTerrainScript(fixture, std::format(R"(
local holed = Scene.FindByName("Holed").Terrain
local hole, green, marked = {}, {}, {}
assert(holed:SampleHeight(hole) == nil and holed:SampleNormal(hole) == nil and holed:SampleLayer(hole) == nil)
assert(holed:SampleHeight(green) ~= nil and holed:SampleNormal(green) ~= nil)
assert(holed:SampleLayer(green) == 2)
assert(holed:SampleLayer(marked) == 3)
return true
)",
											FormatVector(hole), FormatVector(green), FormatVector(marked)));
			// With the second map, its alpha is layer 8 at the marked cell.
			terrain.Patch<TerrainComponent>([](TerrainComponent& component)
			{
				component.SplatMap2.SetHandle(Splat2Handle);
			});
			CheckTerrainScript(fixture, std::format(R"(
local holed = Scene.FindByName("Holed").Terrain
assert(holed:SampleLayer({}) == 8)
assert(holed:SampleLayer({}) == 2)
return true
)",
											FormatVector(marked), FormatVector(green)));
			// A colour (sRGB) map is not raw: no layer.
			Ref<TextureData> colour = MakeSplat({ 0, 255, 0, 0 }, { 0, 55, 200, 0 });
			colour->Format = TextureFormat::RGBA8Srgb;
			fixture.GetAssetManager().Publish(SplatHandle, colour, "Assets/Terrain/Holed.splat.png");
			CheckTerrainScript(fixture, std::format(R"(
assert(Scene.FindByName("Holed").Terrain:SampleLayer({}) == nil)
return true
)",
											FormatVector(green)));
			CHECK(fixture.Errors.empty());
		}

		// Reads only: a read-only evaluation (an edit scene's, script.eval outside play) samples the terrain too.
		TEST_CASE("ScriptTerrain: a read-only evaluation samples the terrain")
		{
			Test::ScriptTestFixture fixture({ .ReadOnly = true });
			const Ref<HeightfieldData> hill = MakeHill();
			fixture.GetAssetManager().Publish(HillHandle, hill, "Assets/Terrain/Hill.heightfield");
			const Entity terrain = AddTerrain(fixture.GetScene(), "Hill", HillHandle);
			REQUIRE(fixture.Start());
			const ExpectedSurface ramp = GetExpectedSurface(terrain, *hill, glm::vec2(6.2f, 0.9f));
			CheckTerrainScript(fixture, std::format(R"(
local hill = Scene.FindByName("Hill").Terrain
assert(math.abs(hill:SampleHeight({}) - {}) < 1e-4)
assert(hill:SampleNormal({}) ~= nil)
return true
)",
											FormatVector(ramp.Query), ramp.Height, FormatVector(ramp.Query)));
		}
	}

}
