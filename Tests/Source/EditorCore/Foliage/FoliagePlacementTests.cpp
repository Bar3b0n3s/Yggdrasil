#include "TestsPCH.h"

#include "EditorCore/Foliage/FoliagePlacement.h"

#include "Engine/Asset/FoliageData.h"
#include "Engine/Core/Hash.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <vector>

// Foliage placement (M49, Docs/Decisions/0068-m49-scatter.md decision 3C): the pure rules of foliage.edit's tools on a
// terrain, and the committed checksum that pins a stroke's bytes in every configuration (the Debug and Release unit runs).

namespace Engine {

	namespace {

		// A 33 x 33 heightfield over 64 x 64 metres (2 m a cell), 16 m tall at the largest sample: level at height 0 for
		// x < 32 m, then a ramp rising 1 m a metre (45 degrees) to 16 m at x = 48 m, level beyond.
		constexpr TerrainExtent Extent{ .Size = glm::vec2(64.0f), .HeightScale = 16.0f };

		HeightfieldData MakeRamp()
		{
			HeightfieldData heightfield = MakeFlatHeightfield(33);
			for (uint32_t z = 0; z < 33; ++z)
			{
				for (uint32_t x = 0; x < 33; ++x)
				{
					const uint32_t rise = x <= 16 ? 0u : std::min(x - 16u, 8u);
					heightfield.Heights[x + 33 * z] = static_cast<uint16_t>(rise * MaxHeightfieldSample / 8u);
				}
			}
			return heightfield;
		}

		// A 16 x 16 splat map: layer 0 (red) for the rows z < 32 m, layer 1 (green) beyond.
		TerrainSplatImage MakeSplat()
		{
			TerrainSplatImage splat{ .Width = 16, .Height = 16, .Texels = {} };
			for (uint32_t y = 0; y < 16; ++y)
			{
				for (uint32_t x = 0; x < 16; ++x)
				{
					const bool red = y < 8;
					splat.Texels.insert(splat.Texels.end(), { static_cast<uint8_t>(red ? 255 : 0), static_cast<uint8_t>(red ? 0 : 255), 0, 0 });
				}
			}
			return splat;
		}

		FoliageLayer MakeLayer()
		{
			FoliageLayer layer;
			layer.Spacing = 2.0f;
			layer.LayerDensities = { 1.0f, 1.0f };
			layer.MinScale = 0.8f;
			layer.MaxScale = 1.4f;
			layer.SinkDepth = 0.1f;
			layer.Seed = 7;
			return layer;
		}

		struct Terrain
		{
			HeightfieldData Heightfield = MakeRamp();
			std::array<TerrainSplatImage, 1> Splat = { MakeSplat() };

			[[nodiscard]] FoliageTerrainInputs GetInputs() const
			{
				return FoliageTerrainInputs{ .Heightfield = &Heightfield, .Extent = Extent, .LayerCount = 2, .SplatMaps = Splat };
			}
		};

		FoliageStroke MakeStroke(FoliageTool tool, std::vector<glm::vec2> points = {}, float radius = 4.0f, float strength = 1.0f)
		{
			return FoliageStroke{ .Tool = tool, .Layer = 0, .Points = std::move(points), .Radius = radius, .Strength = strength };
		}

		std::vector<FoliageInstance> Apply(std::vector<FoliageInstance> instances, const FoliageLayer& layer, const Terrain& terrain, const FoliageStroke& stroke)
		{
			const Result<FoliageStrokeCounts> counts = ApplyFoliageStroke(instances, layer, terrain.GetInputs(), stroke);
			REQUIRE_MESSAGE(counts.has_value(), counts.error().ToString());
			return instances;
		}

		// The instances of `instances` whose base lies in [minX, maxX) x [minZ, maxZ).
		std::vector<FoliageInstance> Within(const std::vector<FoliageInstance>& instances, float minX, float maxX, float minZ, float maxZ)
		{
			std::vector<FoliageInstance> inside;
			std::ranges::copy_if(instances, std::back_inserter(inside), [=](const FoliageInstance& instance)
			{
				return instance.Position.x >= minX && instance.Position.x < maxX && instance.Position.z >= minZ && instance.Position.z < maxZ;
			});
			return inside;
		}

		// The up axis of an instance's rotation.
		glm::dvec3 GetUp(const FoliageInstance& instance)
		{
			const glm::dquat q = DecodeFoliageRotation(instance.Rotation);
			return glm::dvec3(2.0 * (q.x * q.y - q.w * q.z), 1.0 - 2.0 * (q.x * q.x + q.z * q.z), 2.0 * (q.y * q.z + q.w * q.x));
		}

		bool IsCanonical(const std::vector<FoliageInstance>& instances)
		{
			return std::ranges::is_sorted(instances, &IsFoliageInstanceBefore);
		}

	}

	TEST_SUITE("EditorCore")
	{
		// The committed checksum: XXH64 of the payload the strokes below leave, computed by this case in the Debug build and
		// confirmed in the Release build (Docs/Decisions/0068-m49-scatter.md decision 6).
		TEST_CASE("FoliagePlacement: a stroke places the same instances in every configuration")
		{
			const Terrain terrain;
			FoliageLayer layer = MakeLayer();
			layer.LayerDensities = { 0.8f, 0.3f };
			layer.MaxSlope = 40.0f;
			layer.AlignToNormal = 0.5f;
			FoliageData data;
			data.Layers.resize(1);
			std::vector<FoliageInstance>& instances = data.Layers[0];
			instances = Apply(std::move(instances), layer, terrain, MakeStroke(FoliageTool::Fill, {}, 4.0f, 0.9f));
			instances = Apply(std::move(instances), layer, terrain, MakeStroke(FoliageTool::Erase, { glm::vec2(20.0f, 20.0f), glm::vec2(24.0f, 22.0f) }, 6.0f, 0.5f));
			FoliageLayer dense = layer;
			dense.Spacing = 0.75f;
			instances = Apply(std::move(instances), dense, terrain, MakeStroke(FoliageTool::Paint, { glm::vec2(40.0f, 12.0f), glm::vec2(44.0f, 50.0f) }, 5.0f, 0.6f));
			instances = Apply(std::move(instances), layer, terrain, MakeStroke(FoliageTool::Place, { glm::vec2(3.25f, 61.5f), glm::vec2(36.125f, 7.75f) }));
			HeightfieldData raised = terrain.Heightfield;
			TerrainStroke hill;
			hill.Tool = TerrainTool::Raise;
			hill.Points = { glm::vec2(16.0f, 32.0f) };
			hill.Radius = 12.0f;
			hill.Strength = 1.0f;
			ApplyTerrainSculpt(raised, Extent, hill);
			Terrain resculpted;
			resculpted.Heightfield = raised;
			instances = Apply(std::move(instances), layer, resculpted, MakeStroke(FoliageTool::Snap));
			REQUIRE(ValidateFoliageData(data).has_value());
			REQUIRE(instances.size() > 300);
			const uint64_t checksum = XXH64(SerializeFoliagePayload(data));
			CAPTURE(instances.size());
			CHECK(std::format("{:#018x}", checksum) == "0x4a9252e2cbadc9da");
		}

		TEST_CASE("FoliagePlacement: an instance grows only where its terrain layers' density, slope and height allow it")
		{
			const Terrain terrain;
			const FoliageLayer everywhere = MakeLayer();
			const std::vector<FoliageInstance> all = Apply({}, everywhere, terrain, MakeStroke(FoliageTool::Fill));
			// Density 1 everywhere: every grid cell of the 32 x 32 grid holds one candidate on the terrain.
			CHECK(all.size() == 32u * 32u);
			CHECK(IsCanonical(all));
			for (const FoliageInstance& instance : all)
			{
				const std::optional<FoliageTerrainSample> sample = SampleFoliageTerrain(terrain.GetInputs(), glm::vec2(instance.Position.x, instance.Position.z));
				REQUIRE(sample.has_value());
				CHECK(instance.Position.y == static_cast<float>(static_cast<double>(sample->Height) - 0.1));
				CHECK(instance.Scale >= 0.8f);
				CHECK(instance.Scale <= 1.4f);
				// AlignToNormal 0: upright.
				CHECK(std::abs(GetUp(instance).y - 1.0) < 1.0e-4);
			}

			// Only the terrain layer 0 grows (the red rows): the instances on its pure rows are exactly the full fill's there, and
			// none stands where layer 1 alone covers the terrain.
			FoliageLayer redOnly = MakeLayer();
			redOnly.LayerDensities = { 1.0f };
			const std::vector<FoliageInstance> red = Apply({}, redOnly, terrain, MakeStroke(FoliageTool::Fill));
			CHECK(Within(red, 0.0f, 64.0f, 0.0f, 28.0f) == Within(all, 0.0f, 64.0f, 0.0f, 28.0f));
			CHECK(Within(red, 0.0f, 64.0f, 36.0f, 64.0f).empty());
			CHECK(std::ranges::includes(all, red, &IsFoliageInstanceBefore));

			// MaxSlope 20 degrees: nothing on the 45-degree ramp, all of the level ground.
			FoliageLayer gentle = MakeLayer();
			gentle.MaxSlope = 20.0f;
			const std::vector<FoliageInstance> level = Apply({}, gentle, terrain, MakeStroke(FoliageTool::Fill));
			CHECK(Within(level, 34.0f, 46.0f, 0.0f, 64.0f).empty());
			CHECK(Within(level, 0.0f, 30.0f, 0.0f, 64.0f) == Within(all, 0.0f, 30.0f, 0.0f, 64.0f));
			CHECK(Within(level, 50.0f, 64.0f, 0.0f, 64.0f) == Within(all, 50.0f, 64.0f, 0.0f, 64.0f));
			// MinSlope 30 degrees: only the ramp.
			FoliageLayer steep = MakeLayer();
			steep.MinSlope = 30.0f;
			const std::vector<FoliageInstance> ramp = Apply({}, steep, terrain, MakeStroke(FoliageTool::Fill));
			CHECK_FALSE(ramp.empty());
			CHECK(Within(ramp, 0.0f, 32.0f, 0.0f, 64.0f).empty());
			CHECK(Within(ramp, 48.0f, 64.0f, 0.0f, 64.0f).empty());

			// MinHeight 8 m: only the upper ramp and the plateau.
			FoliageLayer high = MakeLayer();
			high.MinHeight = 8.0f;
			const std::vector<FoliageInstance> upper = Apply({}, high, terrain, MakeStroke(FoliageTool::Fill));
			CHECK_FALSE(upper.empty());
			for (const FoliageInstance& instance : upper)
				CHECK(instance.Position.y >= 8.0f - 0.1f - 1.0e-4f);
			CHECK(Within(upper, 48.0f, 64.0f, 0.0f, 64.0f) == Within(all, 48.0f, 64.0f, 0.0f, 64.0f));

			// AlignToNormal 1: an instance on the ramp stands along its normal, (-1, 1, 0) normalized.
			FoliageLayer aligned = MakeLayer();
			aligned.AlignToNormal = 1.0f;
			const std::vector<FoliageInstance> leaning = Within(Apply({}, aligned, terrain, MakeStroke(FoliageTool::Fill)), 36.0f, 44.0f, 0.0f, 64.0f);
			REQUIRE_FALSE(leaning.empty());
			for (const FoliageInstance& instance : leaning)
			{
				const glm::dvec3 up = GetUp(instance);
				CHECK(std::abs(up.x + std::sqrt(0.5)) < 1.0e-3);
				CHECK(std::abs(up.y - std::sqrt(0.5)) < 1.0e-3);
			}

			// Strength scales the density: half the strength keeps fewer.
			const std::vector<FoliageInstance> half = Apply({}, everywhere, terrain, MakeStroke(FoliageTool::Fill, {}, 4.0f, 0.5f));
			CHECK(half.size() > all.size() / 4);
			CHECK(half.size() < all.size() * 3 / 4);
		}

		TEST_CASE("FoliagePlacement: painting a stroke twice adds nothing, and Erase thins by Strength")
		{
			const Terrain terrain;
			const FoliageLayer layer = MakeLayer();
			const std::vector<glm::vec2> path = { glm::vec2(10.0f, 10.0f), glm::vec2(14.0f, 12.0f), glm::vec2(18.0f, 14.0f) };
			std::vector<FoliageInstance> instances;
			const Result<FoliageStrokeCounts> first = ApplyFoliageStroke(instances, layer, terrain.GetInputs(), MakeStroke(FoliageTool::Paint, path, 5.0f));
			REQUIRE(first.has_value());
			CHECK(first->Added > 10);
			CHECK(first->Added == instances.size());
			CHECK(IsCanonical(instances));
			const std::vector<FoliageInstance> painted = instances;
			const Result<FoliageStrokeCounts> second = ApplyFoliageStroke(instances, layer, terrain.GetInputs(), MakeStroke(FoliageTool::Paint, path, 5.0f));
			REQUIRE(second.has_value());
			CHECK(second->Added == 0);
			CHECK(second->Removed == 0);
			CHECK(instances == painted);
			// Every painted instance lies inside a dab.
			for (const FoliageInstance& instance : painted)
			{
				CHECK(std::ranges::any_of(path, [&instance](glm::vec2 point)
				{
					return glm::distance(glm::vec2(instance.Position.x, instance.Position.z), point) <= 5.0f + 1.0e-4f;
				}));
			}
			// A wider stroke adds only the cells the first left empty, which are the full fill's there.
			const Result<FoliageStrokeCounts> wider = ApplyFoliageStroke(instances, layer, terrain.GetInputs(), MakeStroke(FoliageTool::Paint, path, 8.0f));
			REQUIRE(wider.has_value());
			CHECK(wider->Added > 0);
			CHECK(std::ranges::includes(instances, painted, &IsFoliageInstanceBefore));

			// Erase: Strength 0 removes nothing, 1 removes every instance under the brush and none outside it, and 0.5 about half.
			const std::vector<FoliageInstance> filled = Apply({}, layer, terrain, MakeStroke(FoliageTool::Fill));
			const std::vector<glm::vec2> dab = { glm::vec2(32.0f, 32.0f) };
			CHECK(Apply(filled, layer, terrain, MakeStroke(FoliageTool::Erase, dab, 14.0f, 0.0f)) == filled);
			const std::vector<FoliageInstance> cleared = Apply(filled, layer, terrain, MakeStroke(FoliageTool::Erase, dab, 14.0f, 1.0f));
			size_t inside = 0;
			for (const FoliageInstance& instance : filled)
				inside += glm::distance(glm::vec2(instance.Position.x, instance.Position.z), dab[0]) <= 14.0f ? 1 : 0;
			REQUIRE(inside > 100);
			CHECK(cleared.size() == filled.size() - inside);
			const std::vector<FoliageInstance> thinned = Apply(filled, layer, terrain, MakeStroke(FoliageTool::Erase, dab, 14.0f, 0.5f));
			const size_t erased = filled.size() - thinned.size();
			CHECK(erased > inside * 3 / 10);
			CHECK(erased < inside * 7 / 10);
			CHECK(std::ranges::includes(filled, thinned, &IsFoliageInstanceBefore));
			// Painting over the thinned dab refills exactly the erased cells' candidates: Paint is the fill's restriction.
			const std::vector<FoliageInstance> repainted = Apply(thinned, layer, terrain, MakeStroke(FoliageTool::Paint, dab, 14.0f));
			CHECK(Within(repainted, 24.0f, 40.0f, 24.0f, 40.0f) == Within(filled, 24.0f, 40.0f, 24.0f, 40.0f));
		}

		TEST_CASE("FoliagePlacement: Snap puts every instance back on a resculpted surface")
		{
			Terrain terrain;
			FoliageLayer layer = MakeLayer();
			layer.AlignToNormal = 1.0f;
			const std::vector<FoliageInstance> filled = Apply({}, layer, terrain, MakeStroke(FoliageTool::Fill));
			// Snapping on the surface they were placed on moves nothing.
			std::vector<FoliageInstance> same = filled;
			const Result<FoliageStrokeCounts> idle = ApplyFoliageStroke(same, layer, terrain.GetInputs(), MakeStroke(FoliageTool::Snap));
			REQUIRE(idle.has_value());
			CHECK(idle->Moved == 0);
			CHECK(same == filled);

			TerrainStroke hill;
			hill.Tool = TerrainTool::Raise;
			hill.Points = { glm::vec2(16.0f, 32.0f) };
			hill.Radius = 12.0f;
			hill.Strength = 1.0f;
			ApplyTerrainSculpt(terrain.Heightfield, Extent, hill);
			const auto offSurface = [&terrain, &layer](const FoliageInstance& instance)
			{
				const std::optional<FoliageTerrainSample> sample = SampleFoliageTerrain(terrain.GetInputs(), glm::vec2(instance.Position.x, instance.Position.z));
				return !sample.has_value() || instance.Position.y != static_cast<float>(static_cast<double>(sample->Height) - static_cast<double>(layer.SinkDepth));
			};
			REQUIRE(std::ranges::count_if(filled, offSurface) > 20);

			// Snap inside a dab: only the instances under it move.
			std::vector<FoliageInstance> partly = filled;
			const std::vector<glm::vec2> dab = { glm::vec2(16.0f, 32.0f) };
			const Result<FoliageStrokeCounts> local = ApplyFoliageStroke(partly, layer, terrain.GetInputs(), MakeStroke(FoliageTool::Snap, dab, 6.0f));
			REQUIRE(local.has_value());
			CHECK(local->Moved > 0);
			CHECK(std::ranges::count_if(partly, offSurface) > 0);
			CHECK(Within(partly, 0.0f, 9.0f, 0.0f, 64.0f) == Within(filled, 0.0f, 9.0f, 0.0f, 64.0f));

			// Snap without points: every instance stands on the new surface, along its new normal, with its yaw kept, and the
			// set keeps its count.
			std::vector<FoliageInstance> snapped = filled;
			const Result<FoliageStrokeCounts> all = ApplyFoliageStroke(snapped, layer, terrain.GetInputs(), MakeStroke(FoliageTool::Snap));
			REQUIRE(all.has_value());
			CHECK(all->Moved > 20);
			CHECK(all->Added == 0);
			CHECK(all->Removed == 0);
			CHECK(snapped.size() == filled.size());
			CHECK(std::ranges::count_if(snapped, offSurface) == 0);
			CHECK(IsCanonical(snapped));
			for (const FoliageInstance& instance : snapped)
			{
				const std::optional<FoliageTerrainSample> sample = SampleFoliageTerrain(terrain.GetInputs(), glm::vec2(instance.Position.x, instance.Position.z));
				REQUIRE(sample.has_value());
				const glm::dvec3 up = GetUp(instance);
				CHECK(glm::length(up - glm::dvec3(sample->Normal)) < 1.0e-3);
			}
			// Snapping again moves nothing.
			std::vector<FoliageInstance> again = snapped;
			const Result<FoliageStrokeCounts> repeat = ApplyFoliageStroke(again, layer, terrain.GetInputs(), MakeStroke(FoliageTool::Snap));
			REQUIRE(repeat.has_value());
			CHECK(repeat->Moved == 0);
			CHECK(again == snapped);
		}

		TEST_CASE("FoliagePlacement: Place puts one instance at each point, and Fill and Clear replace the layer")
		{
			const Terrain terrain;
			const FoliageLayer layer = MakeLayer();
			std::vector<FoliageInstance> instances;
			const std::vector<glm::vec2> points = { glm::vec2(5.5f, 6.25f), glm::vec2(60.0f, 2.0f), glm::vec2(40.0f, 40.0f) };
			const Result<FoliageStrokeCounts> placed = ApplyFoliageStroke(instances, layer, terrain.GetInputs(), MakeStroke(FoliageTool::Place, points));
			REQUIRE(placed.has_value());
			CHECK(placed->Added == 3);
			REQUIRE(instances.size() == 3);
			for (const glm::vec2 point : points)
			{
				CHECK(std::ranges::any_of(instances, [point](const FoliageInstance& instance)
				{
					return instance.Position.x == point.x && instance.Position.z == point.y;
				}));
			}
			// The same points place the same bytes again (their yaw and scale seeded by the point).
			std::vector<FoliageInstance> twice;
			REQUIRE(ApplyFoliageStroke(twice, layer, terrain.GetInputs(), MakeStroke(FoliageTool::Place, points)).has_value());
			CHECK(twice == instances);
			// A point off the terrain is refused at its index.
			std::vector<FoliageInstance> off;
			const Result<FoliageStrokeCounts> refused = ApplyFoliageStroke(off, layer, terrain.GetInputs(), MakeStroke(FoliageTool::Place, { glm::vec2(1.0f), glm::vec2(70.0f, 3.0f) }));
			REQUIRE_FALSE(refused.has_value());
			CHECK(refused.error().GetCode() == ErrorCode::InvalidArgument);
			CHECK(refused.error().GetLocation().JsonPointer == "/points/1");

			// Fill replaces the layer by the rules (the placed instances go unless a candidate equals them), and the same rules fill
			// the same bytes; Clear empties it.
			const std::vector<FoliageInstance> filled = Apply(instances, layer, terrain, MakeStroke(FoliageTool::Fill));
			CHECK(filled == Apply({}, layer, terrain, MakeStroke(FoliageTool::Fill)));
			std::vector<FoliageInstance> refill = filled;
			const Result<FoliageStrokeCounts> same = ApplyFoliageStroke(refill, layer, terrain.GetInputs(), MakeStroke(FoliageTool::Fill));
			REQUIRE(same.has_value());
			CHECK(same->Added == 0);
			CHECK(same->Removed == 0);
			std::vector<FoliageInstance> cleared = filled;
			const Result<FoliageStrokeCounts> clear = ApplyFoliageStroke(cleared, layer, terrain.GetInputs(), MakeStroke(FoliageTool::Clear));
			REQUIRE(clear.has_value());
			CHECK(clear->Removed == filled.size());
			CHECK(cleared.empty());

			// A Fill past MaxFoliageStrokeCandidates grid cells is refused, naming Spacing.
			FoliageLayer fine = layer;
			fine.Spacing = 0.05f;
			const TerrainExtent huge{ .Size = glm::vec2(1000.0f), .HeightScale = 16.0f };
			const FoliageTerrainInputs wide{ .Heightfield = &terrain.Heightfield, .Extent = huge, .LayerCount = 0, .SplatMaps = {} };
			std::vector<FoliageInstance> none;
			const Result<FoliageStrokeCounts> limited = ApplyFoliageStroke(none, fine, wide, MakeStroke(FoliageTool::Fill));
			REQUIRE_FALSE(limited.has_value());
			CHECK(limited.error().GetCode() == ErrorCode::InvalidArgument);
			CHECK(none.empty());
		}

		// The W49.1 review (findings 2, 3, 4 and 5): a stroke past one of its limits is refused and leaves the layer as it was,
		// and dabs a finite but far way off the terrain touch nothing.
		TEST_CASE("FoliagePlacement: a stroke past its limits changes nothing, and dabs far off the terrain touch no instance")
		{
			const Terrain terrain;
			const FoliageLayer layer = MakeLayer();
			const std::vector<FoliageInstance> filled = Apply({}, layer, terrain, MakeStroke(FoliageTool::Fill));
			REQUIRE(filled.size() > 4);

			// Far dabs: no grid index is formed for them (their floors would not fit an int64), so Paint adds nothing, and Erase
			// and Snap find no instance inside them.
			const std::vector<glm::vec2> far = { glm::vec2(1.0e30f, 1.0e30f), glm::vec2(-1.0e30f, 0.0f) };
			for (const FoliageTool tool : { FoliageTool::Paint, FoliageTool::Erase, FoliageTool::Snap })
			{
				CAPTURE(static_cast<int>(tool));
				std::vector<FoliageInstance> instances = filled;
				const Result<FoliageStrokeCounts> counts = ApplyFoliageStroke(instances, layer, terrain.GetInputs(), MakeStroke(tool, far));
				REQUIRE_MESSAGE(counts.has_value(), counts.error().ToString());
				CHECK(counts->Added == 0);
				CHECK(counts->Removed == 0);
				CHECK(counts->Moved == 0);
				CHECK(instances == filled);
			}

			// A dab without a radius, or one below MinFoliageBrushRadius (EditFoliage refuses both; the W49.2 CPU review's finding
			// 7), reaches no instance.
			for (const FoliageTool tool : { FoliageTool::Erase, FoliageTool::Snap })
			{
				for (const float radius : { 0.0f, 1.0e-20f, MinFoliageBrushRadius / 2.0f })
				{
					CAPTURE(static_cast<int>(tool));
					CAPTURE(radius);
					std::vector<FoliageInstance> instances = filled;
					REQUIRE(ApplyFoliageStroke(instances, layer, terrain.GetInputs(), MakeStroke(tool, { glm::vec2(32.0f) }, radius)).has_value());
					CHECK(instances == filled);
				}
			}

			// Paint past MaxFoliageStrokeCandidates grid cells: one dab of 1000 m at the centre of a 1000 m terrain, Spacing 0.05.
			FoliageLayer fine = layer;
			fine.Spacing = 0.05f;
			const TerrainExtent huge{ .Size = glm::vec2(1000.0f), .HeightScale = 16.0f };
			const FoliageTerrainInputs wide{ .Heightfield = &terrain.Heightfield, .Extent = huge, .LayerCount = 0, .SplatMaps = {} };
			std::vector<FoliageInstance> painted = filled;
			const Result<FoliageStrokeCounts> limited = ApplyFoliageStroke(painted, fine, wide, MakeStroke(FoliageTool::Paint, { glm::vec2(500.0f) }, 1000.0f));
			REQUIRE_FALSE(limited.has_value());
			CHECK(limited.error().GetCode() == ErrorCode::InvalidArgument);
			CHECK(painted == filled);

			// Fill, Paint and Place past the most instances the layer may hold: refused as the instance past it is made, the layer
			// unchanged; at the limit itself each succeeds.
			const auto refusedPast = [&layer, &terrain](std::vector<FoliageInstance> instances, const FoliageStroke& stroke, size_t limit)
			{
				const std::vector<FoliageInstance> before = instances;
				const Result<FoliageStrokeCounts> refused = ApplyFoliageStroke(instances, layer, terrain.GetInputs(), stroke, limit);
				REQUIRE_FALSE(refused.has_value());
				CHECK(refused.error().GetCode() == ErrorCode::InvalidArgument);
				CHECK(instances == before);
			};
			refusedPast({}, MakeStroke(FoliageTool::Fill), filled.size() - 1);
			std::vector<FoliageInstance> exact;
			REQUIRE(ApplyFoliageStroke(exact, layer, terrain.GetInputs(), MakeStroke(FoliageTool::Fill), filled.size()).has_value());
			CHECK(exact == filled);
			const std::vector<FoliageInstance> thinned = Apply(filled, layer, terrain, MakeStroke(FoliageTool::Erase, { glm::vec2(32.0f) }, 8.0f));
			REQUIRE(thinned.size() < filled.size());
			refusedPast(thinned, MakeStroke(FoliageTool::Paint, { glm::vec2(32.0f) }, 8.0f), thinned.size());
			refusedPast(filled, MakeStroke(FoliageTool::Place, { glm::vec2(5.5f, 6.25f) }), filled.size());

			// Erase and Snap past MaxFoliageStrokeCandidates dab tests: 4,096 dabs of 0.5 m along X near the origin and 16,384
			// instances 1 m beside them, each within reach of about half of the dabs' buckets and inside none.
			std::vector<glm::vec2> dabs;
			for (int index = 0; index < 4096; ++index)
				dabs.emplace_back(0.001f * static_cast<float>(index), 0.0f);
			std::vector<FoliageInstance> beside;
			for (int index = 0; index < 16384; ++index)
			{
				FoliageInstance instance;
				instance.Position = glm::vec3(0.00025f * static_cast<float>(index), 0.0f, 1.0f);
				beside.push_back(instance);
			}
			std::ranges::sort(beside, &IsFoliageInstanceBefore);
			refusedPast(beside, MakeStroke(FoliageTool::Erase, dabs, 0.5f), MaxFoliageInstances);
			refusedPast(beside, MakeStroke(FoliageTool::Snap, dabs, 0.5f), MaxFoliageInstances);
		}

		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3G): SampleFoliageTerrain weighs the eight layers of the two
		// splat maps, and a point over a hole has no surface: Fill places nothing there, and Place there is refused.
		TEST_CASE("FoliagePlacement: densities follow the second splat map's layers, and nothing is placed over a hole")
		{
			// The first map weighs layer 0 (red) on the rows z < 32 m and nothing beyond; the second weighs layer 5 (its green)
			// beyond and nothing before.
			const HeightfieldData ramp = MakeRamp();
			std::array<TerrainSplatImage, 2> maps{ TerrainSplatImage{ .Width = 16, .Height = 16, .Texels = {} },
				TerrainSplatImage{ .Width = 16, .Height = 16, .Texels = {} } };
			for (uint32_t y = 0; y < 16; ++y)
			{
				for (uint32_t x = 0; x < 16; ++x)
				{
					const bool near = y < 8;
					maps[0].Texels.insert(maps[0].Texels.end(), { static_cast<uint8_t>(near ? 255 : 0), 0, 0, 0 });
					maps[1].Texels.insert(maps[1].Texels.end(), { 0, static_cast<uint8_t>(near ? 0 : 255), 0, 0 });
				}
			}
			FoliageTerrainInputs inputs{ .Heightfield = &ramp, .Extent = Extent, .LayerCount = 6, .SplatMaps = maps };
			const std::optional<FoliageTerrainSample> beyond = SampleFoliageTerrain(inputs, glm::vec2(10.0f, 50.0f));
			REQUIRE(beyond.has_value());
			CHECK(beyond->Weights == std::array<double, MaxTerrainLayers>{ 0.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0 });
			const std::optional<FoliageTerrainSample> near = SampleFoliageTerrain(inputs, glm::vec2(10.0f, 10.0f));
			REQUIRE(near.has_value());
			CHECK(near->Weights == std::array<double, MaxTerrainLayers>{ 1.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 });

			// A layer that grows on terrain layer 5 alone fills the rows the second map weighs, as a layer growing everywhere does.
			FoliageLayer everywhere = MakeLayer();
			everywhere.LayerDensities = { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
			std::vector<FoliageInstance> all;
			REQUIRE(ApplyFoliageStroke(all, everywhere, inputs, MakeStroke(FoliageTool::Fill)).has_value());
			CHECK(all.size() == 32u * 32u);
			FoliageLayer layer5 = MakeLayer();
			layer5.LayerDensities = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f };
			std::vector<FoliageInstance> beyondOnly;
			REQUIRE(ApplyFoliageStroke(beyondOnly, layer5, inputs, MakeStroke(FoliageTool::Fill)).has_value());
			CHECK(Within(beyondOnly, 0.0f, 64.0f, 0.0f, 28.0f).empty());
			CHECK(Within(beyondOnly, 0.0f, 64.0f, 36.0f, 64.0f) == Within(all, 0.0f, 64.0f, 36.0f, 64.0f));
			// With five layers, layer 5 weighs nothing: the rows beyond fall back to layer 0 alone, and nothing grows.
			inputs.LayerCount = 5;
			std::vector<FoliageInstance> none;
			REQUIRE(ApplyFoliageStroke(none, layer5, inputs, MakeStroke(FoliageTool::Fill)).has_value());
			CHECK(none.empty());
			inputs.LayerCount = 6;

			// Hole samples x 4 to 8 and z 20 to 24 (local 8 to 16 m and 40 to 48 m): every triangle touching one is a hole, the cells
			// over [6, 18) x [38, 50) m. Fill places nothing there and the instances it places elsewhere are the holeless fill's.
			HeightfieldData holed = MakeRamp();
			holed.Holes.assign(holed.Heights.size(), 0);
			for (uint32_t z = 20; z <= 24; ++z)
			{
				for (uint32_t x = 4; x <= 8; ++x)
					holed.Holes[x + 33 * z] = 1;
			}
			const FoliageTerrainInputs holedInputs{ .Heightfield = &holed, .Extent = Extent, .LayerCount = 6, .SplatMaps = maps };
			CHECK_FALSE(SampleFoliageTerrain(holedInputs, glm::vec2(12.0f, 44.0f)).has_value());
			std::vector<FoliageInstance> holedFill;
			REQUIRE(ApplyFoliageStroke(holedFill, everywhere, holedInputs, MakeStroke(FoliageTool::Fill)).has_value());
			CHECK(Within(holedFill, 6.0f, 18.0f, 38.0f, 50.0f).empty());
			CHECK_FALSE(Within(all, 6.0f, 18.0f, 38.0f, 50.0f).empty());
			const auto outside = [](const std::vector<FoliageInstance>& instances)
			{
				std::vector<FoliageInstance> kept;
				std::ranges::copy_if(instances, std::back_inserter(kept), [](const FoliageInstance& instance)
				{
					return instance.Position.x < 4.0f || instance.Position.x >= 20.0f || instance.Position.z < 36.0f || instance.Position.z >= 52.0f;
				});
				return kept;
			};
			CHECK(outside(holedFill) == outside(all));
			for (const FoliageInstance& instance : holedFill)
				CHECK(SampleFoliageTerrain(holedInputs, glm::vec2(instance.Position.x, instance.Position.z)).has_value());
			// Place over the hole is refused, the layer unchanged.
			std::vector<FoliageInstance> placed = holedFill;
			const Result<FoliageStrokeCounts> refused = ApplyFoliageStroke(placed, everywhere, holedInputs, MakeStroke(FoliageTool::Place, { glm::vec2(12.0f, 44.0f) }));
			REQUIRE_FALSE(refused.has_value());
			CHECK(refused.error().GetCode() == ErrorCode::InvalidArgument);
			CHECK(placed == holedFill);
		}
	}

}
