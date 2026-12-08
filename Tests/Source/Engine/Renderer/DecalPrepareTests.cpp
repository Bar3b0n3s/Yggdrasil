#include "TestsPCH.h"

#include "Engine/Renderer/DecalPrepare.h"

#include "Engine/Core/DetMath.h"
#include "Engine/Renderer/LightClusters.h"
#include "Engine/Renderer/RenderSnapshot.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

// The decals' preparation on the CPU (M59, Docs/Decisions/0080-m59-decals-and-trails.md decision 3E).

namespace Engine {

	namespace {

		// A 60-degree perspective camera at the origin looking down -Z, clipping at 0.1 and 100 m.
		CameraData MakeCamera()
		{
			CameraData camera;
			camera.NearClip = 0.1f;
			camera.FarClip = 100.0f;
			camera.ViewportWidth = 64;
			camera.ViewportHeight = 64;
			camera.Projection = ComputeReverseZProjection(RenderProjection::Perspective, 60.0f, 10.0f, 0.1f, 100.0f, 64, 64);
			return camera;
		}

		// A decal box of `size` metres at `at`, of entity `entity` (its low word) and serial `serial`.
		DecalItem MakeDecal(const glm::vec3& at, float size, uint64_t entity, uint64_t serial = 0, AssetHandle material = AssetHandle(0x10))
		{
			return DecalItem{ .World = glm::scale(glm::translate(glm::mat4(1.0f), at), glm::vec3(size)), .Material = material, .Entity = UUID(entity), .Serial = serial };
		}

		std::vector<uint64_t> KeptEntities(const DecalSelection& selection, const std::vector<DecalItem>& decals)
		{
			std::vector<uint64_t> entities;
			for (const uint32_t index : selection.Kept)
				entities.push_back(decals[index].Entity.GetValue());
			return entities;
		}

	}

	TEST_SUITE("Renderer")
	{
		TEST_CASE("DecalPrepare: a view keeps at most MaxDecalsPerView decals, the most important, holding last frame's by the hysteresis")
		{
			const CameraData camera = MakeCamera();
			// Importance: radius over the distance to the sphere (at least 1 m). Entity 1 the nearest, 3 the farthest.
			std::vector<DecalItem> decals = { MakeDecal(glm::vec3(0.0f, 0.0f, -10.0f), 1.0f, 1), MakeDecal(glm::vec3(0.0f, 0.0f, -20.0f), 1.0f, 2),
				MakeDecal(glm::vec3(0.0f, 0.0f, -21.0f), 1.0f, 3) };
			const DecalSelection all = SelectDecals(decals, camera, 3);
			CHECK(all.Kept.size() == 3);
			CHECK(all.Dropped == 0);
			// A cap of two keeps the two most important.
			const DecalSelection capped = SelectDecals(decals, camera, 2);
			CHECK(KeptEntities(capped, decals) == std::vector<uint64_t>{ 1, 2 });
			CHECK(capped.Dropped == 1);
			CHECK(capped.KeptKeys == std::vector<DecalKey>{ { .Entity = UUID(1) }, { .Entity = UUID(2) } });
			// Entity 3 kept last frame ranks with its importance times 1.25, which beats 2's, so it holds its place.
			const std::vector<DecalKey> previous = { { .Entity = UUID(1) }, { .Entity = UUID(3) } };
			const DecalSelection held = SelectDecals(decals, camera, 2, previous);
			CHECK(KeptEntities(held, decals) == std::vector<uint64_t>{ 1, 3 });
			// A newcomer a quarter more important takes the place: 2 moved to 10 m against 3 at 21 m.
			decals[1] = MakeDecal(glm::vec3(0.0f, 0.0f, -10.5f), 1.0f, 2);
			CHECK(KeptEntities(SelectDecals(decals, camera, 2, previous), decals) == std::vector<uint64_t>{ 1, 2 });
			// The default cap is MaxDecalsPerView.
			std::vector<DecalItem> many;
			for (uint64_t index = 0; index < MaxDecalsPerView + 5; ++index)
				many.push_back(MakeDecal(glm::vec3(0.0f, 0.0f, -10.0f), 1.0f, index + 1));
			const DecalSelection full = SelectDecals(many, camera);
			CHECK(full.Kept.size() == MaxDecalsPerView);
			CHECK(full.Dropped == 5);
		}

		TEST_CASE("DecalPrepare: the camera's layers and the frustum cull decals, and the kept ones blend in SortOrder, entity and serial order")
		{
			CameraData camera = MakeCamera();
			camera.LayerMask = 1u;
			std::vector<DecalItem> decals = { MakeDecal(glm::vec3(0.0f, 0.0f, -10.0f), 1.0f, 9, 2), MakeDecal(glm::vec3(0.0f, 0.0f, -10.0f), 1.0f, 9, 1),
				MakeDecal(glm::vec3(0.0f, 0.0f, -10.0f), 1.0f, 4), MakeDecal(glm::vec3(0.0f, 0.0f, -10.0f), 1.0f, 7) };
			decals[2].SortOrder = 5;
			decals[3].SortOrder = -1;
			// Culled: another layer, behind the camera, past the far clip, of opacity 0, of a singular box.
			DecalItem layered = MakeDecal(glm::vec3(0.0f, 0.0f, -5.0f), 1.0f, 20);
			layered.LayerMask = 2u;
			DecalItem behind = MakeDecal(glm::vec3(0.0f, 0.0f, 5.0f), 1.0f, 21);
			DecalItem far = MakeDecal(glm::vec3(0.0f, 0.0f, -500.0f), 1.0f, 22);
			DecalItem clear = MakeDecal(glm::vec3(0.0f, 0.0f, -5.0f), 1.0f, 23);
			clear.Opacity = 0.0f;
			DecalItem flat = MakeDecal(glm::vec3(0.0f, 0.0f, -5.0f), 0.0f, 24);
			for (const DecalItem& culled : { layered, behind, far, clear, flat })
				decals.push_back(culled);
			const DecalSelection selection = SelectDecals(decals, camera);
			CHECK(selection.Culled == 5);
			// SortOrder -1 (7), then 0 by entity and serial (9's 1, then 2), then 5 (4).
			CHECK(selection.Kept == std::vector<uint32_t>{ 3, 1, 0, 2 });
			CHECK(selection.Materials == std::vector<AssetHandle>{ AssetHandle(0x10) });
			CHECK(selection.MaterialSlots == std::vector<uint32_t>{ 0, 0, 0, 0 });
			camera.LayerMask = 3u;
			CHECK(SelectDecals(decals, camera).Culled == 4);
		}

		TEST_CASE("DecalPrepare: decals of a material past the sixteen layers are dropped and counted")
		{
			const CameraData camera = MakeCamera();
			// Eighteen materials, each decal nearer than the next: the sixteen most important decals' materials take the places.
			std::vector<DecalItem> decals;
			for (uint64_t index = 0; index < MaxDecalMaterials + 2; ++index)
				decals.push_back(MakeDecal(glm::vec3(0.0f, 0.0f, -10.0f - static_cast<float>(index)), 1.0f, index + 1, 0, AssetHandle(0x100 + index)));
			// A second decal of the first material shares its place.
			decals.push_back(MakeDecal(glm::vec3(0.0f, 0.0f, -40.0f), 1.0f, 99, 0, AssetHandle(0x100)));
			const DecalSelection selection = SelectDecals(decals, camera);
			CHECK(selection.Materials.size() == MaxDecalMaterials);
			CHECK(selection.MaterialDropped == 2);
			CHECK(selection.Kept.size() == MaxDecalMaterials + 1);
			CHECK(selection.Materials.front() == AssetHandle(0x100));
			CHECK(selection.Materials.back() == AssetHandle(0x100 + MaxDecalMaterials - 1));
			for (size_t index = 0; index < selection.Kept.size(); ++index)
				CHECK(selection.Materials[selection.MaterialSlots[index]] == decals[selection.Kept[index]].Material);
		}

		// The records, bounds and constants the GPU path reads.
		TEST_CASE("DecalPrepare: a decal's record, bounds and the view's constants follow its box")
		{
			DecalItem decal = MakeDecal(glm::vec3(1.0f, 2.0f, 3.0f), 2.0f, 5, 7);
			decal.Opacity = 0.5f;
			decal.AngleFadeStart = 60.0f;
			decal.AngleFadeEnd = 90.0f;
			decal.FadeDistanceStart = 10.0f;
			decal.FadeDistanceEnd = 20.0f;
			decal.Affect = static_cast<uint32_t>(DecalAffect::Normal);
			const DecalRecord record = MakeDecalRecord(decal, 3, DecalMaterialFactors{ .EmissiveFactor = glm::vec3(1.0f, 2.0f, 3.0f), .NormalScale = 0.5f, .AlphaCutoff = 0.25f });
			CHECK(record.WorldToBox == glm::inverse(decal.World));
			CHECK(record.Axis == glm::vec3(0.0f, 1.0f, 0.0f));
			CHECK(record.Opacity == 0.5f);
			CHECK(record.Fades.x == static_cast<float>(DetMath::Cos(60.0 * std::numbers::pi / 180.0)));
			CHECK(record.Fades.y == static_cast<float>(DetMath::Cos(90.0 * std::numbers::pi / 180.0)));
			CHECK(record.Fades.z == 10.0f);
			CHECK(record.Fades.w == 20.0f);
			CHECK(record.EmissiveFactor == glm::vec3(1.0f, 2.0f, 3.0f));
			CHECK(record.Layer == 3);
			CHECK(record.Affect == static_cast<uint32_t>(DecalAffect::Normal));
			CHECK(record.NormalScale == 0.5f);
			CHECK(record.AlphaCutoff == 0.25f);
			// A material without a normal map of its own blends no normal (the W59.2 review's finding 2; ADR 0067 item 7).
			decal.Affect = static_cast<uint32_t>(DecalAffect::All);
			const DecalRecord unmapped = MakeDecalRecord(decal, 3, DecalMaterialFactors{ .HasNormalMap = false });
			CHECK(unmapped.Affect == (static_cast<uint32_t>(DecalAffect::All) & ~static_cast<uint32_t>(DecalAffect::Normal)));
			// In view space (the camera 10 m along +Z): the centre at z -7, the box 2 m across, its sphere through its corners.
			const DecalBounds bounds = MakeDecalBounds(decal, glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -10.0f)));
			CHECK(bounds.Sphere == glm::vec4(1.0f, 2.0f, -7.0f, std::sqrt(3.0f)));
			CHECK(bounds.BoxMin == glm::vec4(0.0f, 1.0f, -8.0f, 0.0f));
			CHECK(bounds.BoxMax == glm::vec4(2.0f, 3.0f, -6.0f, 0.0f));
			const LightClusterGrid grid = ComputeLightClusterGrid(MakeCamera(), 64, 64, MaxDecalsPerView);
			const DecalConstants none = MakeDecalConstants(grid, 0, 0);
			CHECK(none.Grid.w == 0);
			const DecalConstants some = MakeDecalConstants(grid, 33, 2);
			CHECK(some.Grid == glm::uvec4(grid.TilesX, grid.TilesY, grid.Slices, 2));
			CHECK(some.Slicing == glm::vec4(grid.Near, grid.Far, grid.SliceScale, grid.SliceBias));
			CHECK(some.Counts == glm::uvec4(33, 2, 0, 0));
		}
	}

}
