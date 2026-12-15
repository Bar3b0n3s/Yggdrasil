#include "EnginePCH.h"
#include "Engine/Renderer/SceneRenderer.h"

#include "Engine/Core/Assert.h"
#include "Engine/Core/Log.h"
#include "Engine/Core/Profiler.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Renderer/GpuResourceCache.h"
#include "Engine/Renderer/MeshLod.h"
#include "Engine/Renderer/MeshWind.h"
#include "Engine/Renderer/PlanarReflections.h"
#include "Engine/Renderer/Private/ForwardPipelines.h"
#include "Engine/Renderer/Private/SceneRendererState.h"
#include "Engine/Renderer/RenderPrepare.h"
#include "Engine/Renderer/RenderStaticDraws.h"
#include "Engine/Renderer/RenderStaticSet.h"
#include "Engine/Renderer/ShadowPass.h"
#include "Shared/DrawConstants.h"
#include "Shared/InstanceRecord.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <iterator>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

// The renderer's static path (M43, Docs/Decisions/0061-m43-static-scenery.md decision 3; Architecture §8.3). A snapshot's
// static set (Renderer/RenderStaticSet.h) reaches the renderer as cells it already saw, which keep what it prepared from them,
// and cells it did not, which it prepares once: the Prepare stage acquires the set's GPU-resident records
// (GpuResourceCache::AcquireStaticRecords), prepares each new cell and each cell a changed mirror invalidates (its draws'
// keys, bounds and casters, PrepareStaticCell) and releases the cells the set no longer holds (PrepareStaticSet). Every mesh
// view then culls the cells by their boxes and the items of the cells it cuts (AppendStaticViewDraws, as PrepareViewDraws'
// part), gathers the visible static records by key and draws each key once, its instances' records read through the view's
// InstanceIndices; each shadow face does the same with the casters (PrepareStaticShadows, ShadowPass::PrepareStaticFaces).
// The tests are the dynamic path's own, so a scene renders the same pixels with its scenery static and without; only the
// order of exactly coplanar instances of one key can differ, since static instances follow cell order, then item order.
// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3E and its W46.4 record): a prepared cell holds
// each draw's keys at every level of its mesh (unfaded and fading), so a view chooses each visible item's levels as
// PrepareViewDraws does (SelectViewMeshLod) and writes its signed fade into the item's InstanceIndices entries
// (InstanceIndex::Reserved); a cell beyond every item's CullDistance is culled by distance before its items; a key carries
// its material's wind, which its draws push (DrawConstantsWind) in a render with a Wind, so the static records hold nothing
// from a material; and the casters choose their levels per face (ShadowPass::PrepareStaticFaces).

namespace Engine {

	namespace Utils {

		// The unused keys a renderer's key tables may hold beyond twice the keys in use before they start afresh.
		constexpr size_t StaticKeySlack = 256;

		// The InstanceIndices buffer's smallest capacity, in entries.
		constexpr uint64_t MinInstanceIndexCapacity = 64;

		// The world box of `bounds` (local) at `world`: ShadowPass.h's caster box as an Aabb.
		[[nodiscard]] static Aabb GetStaticWorldBox(const Aabb& bounds, const glm::mat4& world)
		{
			const ShadowBox box = ComputeShadowCasterBox(bounds, world);
			return Aabb{ .Min = box.Centre - box.HalfExtent, .Max = box.Centre + box.HalfExtent };
		}

		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3E): what orders a cell waiting for its preparation,
		// without preparing it: its items' positions grown by their meshes' bounds at their largest scale (each mesh's mirror read
		// once, its bounds and own CullDistance copied) and the items' largest resolved CullDistance (none: unlimited).
		[[nodiscard]] static Detail::SceneRendererWaitingCell MeasureWaitingStaticCell(GpuResourceCache& cache, const Ref<const RenderStaticCell>& cell)
		{
			Detail::SceneRendererWaitingCell measured{ .Cell = cell };
			float reach = 0.0f;
			std::map<AssetHandle, std::pair<float, float>> meshes; // radius, own CullDistance
			for (const MeshDrawItem& item : cell->Items)
			{
				if (!item.Mesh.IsValid() || !Detail::IsFiniteMatrix(item.World))
					continue;
				auto found = meshes.find(item.Mesh);
				if (found == meshes.end())
				{
					const GpuMesh& mesh = cache.GetMesh(item.Mesh);
					const float radius = mesh.Bounds.IsEmpty() ? 0.0f : glm::length(glm::max(glm::abs(mesh.Bounds.Min), glm::abs(mesh.Bounds.Max)));
					found = meshes.emplace(item.Mesh, std::pair(radius, mesh.CullDistance)).first;
				}
				measured.Box.Extend(glm::vec3(item.World[3]));
				const float scale = std::max({ glm::length(glm::vec3(item.World[0])), glm::length(glm::vec3(item.World[1])), glm::length(glm::vec3(item.World[2])) });
				reach = std::max(reach, scale * found->second.first);
				const float distance = ResolveMeshDrawDistance(item.Distance, found->second.second).CullDistance;
				if (distance > 0.0f)
					measured.CullDistance = std::max(measured.CullDistance, distance);
				else
					measured.Unlimited = true;
			}
			if (!measured.Box.IsEmpty())
			{
				measured.Box.Min -= glm::vec3(reach);
				measured.Box.Max += glm::vec3(reach);
			}
			return measured;
		}

		// M67 (decision 3E): where a measured waiting cell stands in the frame budget's order for a view: 0 when the view can draw
		// it (the view's frustum test, ClassifyStaticCell, its FarClip included, and within its largest CullDistance), 1 when a
		// shadow-casting light reaches it (a directional light within its ShadowDistance of the camera, a point or spot light
		// within its Range), 2 for the rest. Without a camera, only the lights.
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3E): the camera and lights are in the render space of
		// `origin`, the cell's box absolute, so the box is rebased first.
		[[nodiscard]] static uint32_t ClassifyWaitingStaticCell(const Detail::SceneRendererWaitingCell& cell, const CameraData* camera, std::span<const LightData> lights,
			const glm::dvec3& origin)
		{
			const Aabb box = ToRenderSpaceBox(cell.Box, origin);
			if (box.IsEmpty())
				return 2;
			const auto distanceTo = [&box](const glm::vec3& point)
			{
				return glm::length(glm::max(glm::max(box.Min - point, point - box.Max), glm::vec3(0.0f)));
			};
			if (camera != nullptr && ClassifyStaticCell(box, *camera) != StaticCellVisibility::Outside && (cell.Unlimited || distanceTo(camera->Position) <= cell.CullDistance))
				return 0;
			for (const LightData& light : lights)
			{
				if (!light.CastShadows)
					continue;
				if (light.Type == RenderLightType::Directional ? camera != nullptr && distanceTo(camera->Position) <= light.ShadowDistance
															   : distanceTo(light.Position) <= light.Range)
					return 1;
			}
			return 2;
		}

		// M67 (decision 3E; the W67.3 review's finding 2): where a cell of a render's set stands: a static set's cell at its key
		// (the set holds one cell a key), a Foliage item's at its entity and key (its layers' cells there share it). A renderer
		// prepares a new cell object at once, outside the frame's budget, at a place its last render drew.
		using StaticCellPlace = std::tuple<bool, UUID, int32_t, int32_t>;

		[[nodiscard]] static StaticCellPlace GetStaticCellPlace(const RenderStaticCell& cell, bool foliage)
		{
			return { foliage, foliage && !cell.PickTable.empty() ? cell.PickTable.front() : UUID(), cell.Key.x, cell.Key.y };
		}

		// M67 (decision 3E; the W67.3 review's finding 4): how a render takes a cell of its set, worked out once per cell (and
		// again after a call that trimmed): drawn from the renderer's current mapping, mapped from the cache's current
		// preparation (Shared), prepared now, or left waiting for the frame's budget. Mapping is the renderer's mapping of the
		// cell, null when it has none.
		enum class StaticCellPlan : uint8_t
		{
			Draw,
			Map,
			Prepare,
			Wait
		};

		struct PlannedStaticCell
		{
			StaticCellPlan Plan = StaticCellPlan::Prepare;
			Detail::SceneRendererStaticCellKeys* Mapping = nullptr;
			Ref<const Detail::SceneRendererStaticCell> Shared{};
		};

		// M46 (W46.4): whether every drawable item of `cell` lies at or beyond its CullDistance from `position` (the view's level
		// camera's), so SelectViewMeshLod culls each by distance: the distance from `position` to the box of their level spheres'
		// centres, in double, clears the cell's largest CullDistance by a margin above the per-item test's single-precision
		// rounding (a ten-thousandth of it and a millimetre). A cell this does not settle is measured item by item. M68
		// (decision 3E): `position` is the camera's absolute position in double (its render-space position plus the snapshot's
		// Origin), the centres being absolute; the reach grows by GetRebasedBoxPad of the centres' largest coordinate, which
		// covers their rounding at that magnitude, as the per-item test now measures from precise translations (the W68.2
		// review's finding 2).
		[[nodiscard]] static bool IsStaticCellBeyondCullDistance(const Detail::SceneRendererStaticCell& cell, const glm::dvec3& position)
		{
			if (cell.DrawableItems == 0 || !std::isfinite(cell.MaxCullDistance) || cell.Centres.IsEmpty())
				return false;
			double squared = 0.0;
			for (int axis = 0; axis < 3; ++axis)
			{
				const double value = position[axis];
				const double below = static_cast<double>(cell.Centres.Min[axis]) - value;
				const double above = value - static_cast<double>(cell.Centres.Max[axis]);
				const double gap = std::max({ below, above, 0.0 });
				squared += gap * gap;
			}
			const float magnitude = std::max({ std::abs(cell.Centres.Min.x), std::abs(cell.Centres.Min.y), std::abs(cell.Centres.Min.z),
				std::abs(cell.Centres.Max.x), std::abs(cell.Centres.Max.y), std::abs(cell.Centres.Max.z) });
			const double reach = static_cast<double>(cell.MaxCullDistance) * 1.0001 + 0.001 + static_cast<double>(GetRebasedBoxPad(magnitude));
			return squared >= reach * reach;
		}

		// M46 (the W46.4 review, finding 3): the levels `camera` draws of static item `item`: SelectViewMeshLod's, or, unmeasured,
		// level 0 unfaded for an item without levels or CullDistance, which is what SelectViewMeshLod gives such an item. M68
		// (decision 3E): at `world`, the item's matrix in the camera's render space (ToRenderSpaceWorld).
		[[nodiscard]] static MeshLodSelection SelectStaticItemLod(const Detail::SceneRendererStaticItem& item, const glm::mat4& world, const CameraData& camera)
		{
			if (item.LodCount == 0 && !(item.Distance.CullDistance > 0.0f))
				return MeshLodSelection{ .DrawCount = 1 };
			return SelectViewMeshLod(std::span<const float>(item.LodScreenSizes.data(), item.LodCount), item.MeshBounds, world, item.Distance, camera);
		}

		// Whether the mesh of mirror `mesh` deforms an item that sets no morph weight: it has morph targets with a default weight
		// that is not 0 (ResolveMorphWeights resolves an empty MorphWeights to the defaults, SceneRenderer.cpp's
		// ResolveItemDeform).
		[[nodiscard]] static bool MorphsByDefault(const GpuMesh& mesh)
		{
			return mesh.MorphTargetCount > 0 && std::ranges::any_of(mesh.DeformBounds.DefaultWeights, [](float weight)
			{
				return weight != 0.0f;
			});
		}

		// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3C): one caster of a StaticItemMemo: its level 0 key
		// (an index into the cell's caster keys), its submesh and that submesh's local bounds, whether it sways, and its M29
		// signature's tail; and its key and tail at each further level (NoStaticShadowKey where its submesh has no indices).
		struct StaticItemMemoCaster
		{
			uint32_t Key = 0;
			uint32_t Submesh = 0;
			Aabb Bounds{};
			bool Wind = false;
			ShadowSignatureTail Tail{};
			std::array<uint32_t, MaxMeshLods - 1> LevelKeys{};
			std::array<ShadowSignatureTail, MaxMeshLods - 1> LevelTails{};
		};

		// M67 (decision 3C): what the items of a cell that share their mesh, item materials, mirroring, material parameters and
		// shadow casting (the memo's key, StaticItemMemoKey) share: whether the mesh's mirror draws, its levels' switch sizes,
		// level 0 bounds, own CullDistance and default morphing, its submesh draws with their keys (indices into the cell's keys)
		// and its casters, resolved once by the first such item. The rest of each item is its world matrix's work.
		struct StaticItemMemo
		{
			bool Drawable = false;
			bool MorphsByDefault = false;
			uint32_t LodCount = 0;
			std::array<float, MaxMeshLods - 1> LodScreenSizes{};
			Aabb MeshBounds{};
			float MeshCullDistance = 0.0f;
			std::vector<Detail::SceneRendererStaticDraw> Draws{};
			std::vector<StaticItemMemoCaster> Casters{};
		};

		// M67 (decision 3C; the W67.2 review's finding 6): a memo's key, an item's mesh, mirroring, shadow casting, materials and
		// the bytes of its whole MeshMaterialParameters (the casters' signature tails read the parameters' flag, dissolve, noise
		// scale and texture-coordinate offset; their bytes, so -0.0 and +0.0 keep the signatures the per-item recipe hashes).
		// Materials views the item's own, which its cell keeps for the preparation the key lives in (no copy an item).
		struct StaticItemMemoKey
		{
			AssetHandle Mesh{};
			bool Mirrored = false;
			bool CastShadows = true;
			std::array<std::byte, sizeof(MeshMaterialParameters)> Parameters{};
			std::span<const AssetHandle> Materials{};

			[[nodiscard]] bool operator<(const StaticItemMemoKey& other) const
			{
				if (const auto order = std::tie(Mesh, Mirrored, CastShadows, Parameters) <=> std::tie(other.Mesh, other.Mirrored, other.CastShadows, other.Parameters);
					order != 0)
					return order < 0;
				return std::ranges::lexicographical_compare(Materials, other.Materials);
			}
		};
		// MeshMaterialParameters is fifteen floats without padding.
		static_assert(sizeof(MeshMaterialParameters) == 15 * sizeof(float));

		[[nodiscard]] static StaticItemMemoKey MakeStaticItemMemoKey(const MeshDrawItem& item, bool mirrored)
		{
			StaticItemMemoKey key{ .Mesh = item.Mesh, .Mirrored = mirrored, .CastShadows = item.CastShadows, .Parameters = {}, .Materials = item.Materials };
			std::memcpy(key.Parameters.data(), &item.Parameters, sizeof(MeshMaterialParameters));
			return key;
		}

	}

	void SceneRenderer::State::PrepareFoliageCells(Detail::SceneRendererFrame& frame)
	{
		// The cache's cells (decision 3L), shared with every renderer that draws the same scatter, so an unchanged one keeps its
		// cell objects, preparations and record ranges. A build is taken once a frame, known by its first cell object (the
		// cache's pointer to a build moves when it adds another): the set holds each cell once, since a cell's record range is
		// keyed by the cell (the W49.2 CPU review's finding 1).
		TakenFoliageBuilds.clear();
		for (const FoliageItem& item : frame.Snapshot->Foliage)
		{
			const std::vector<Ref<const RenderStaticCell>>* built = Cache->GetFoliageCells(item);
			if (built == nullptr || built->empty())
				continue; // reported by the cache (the scatter draws nothing), or nothing to draw
			if (std::ranges::find(TakenFoliageBuilds, built->front().get()) != TakenFoliageBuilds.end())
				continue;
			TakenFoliageBuilds.push_back(built->front().get());
			frame.FoliageCellCount += static_cast<uint32_t>(built->size());
			for (const Ref<const RenderStaticCell>& cell : *built)
				frame.FoliageInstances += static_cast<uint32_t>(cell->Items.size());
			CombinedStaticSet.Cells.insert(CombinedStaticSet.Cells.end(), built->begin(), built->end());
		}
		TakenFoliageBuilds.clear();
	}

	void SceneRenderer::State::PrepareStaticSet(Detail::SceneRendererFrame& frame)
	{
		ENGINE_PROFILE_SCOPE("SceneRenderer::PrepareStaticSet");
		frame.StaticCells.clear();
		frame.StaticInstances = nullptr;
		const RenderSnapshot& snapshot = *frame.Snapshot;
		const RenderStaticSet* staticSet = snapshot.StaticSet.get();
		const size_t staticCells = staticSet != nullptr ? staticSet->Cells.size() : 0;
		// M49 (decision 3F): the Foliage items' cells after the static set's, as one set in the renderer's storage, emptied
		// (its capacity kept) when this function returns, so no cell reference outlives the frame; a render without them hands
		// the snapshot's set on as it is.
		if (!snapshot.Foliage.empty())
		{
			if (staticSet != nullptr)
				CombinedStaticSet.Cells.assign(staticSet->Cells.begin(), staticSet->Cells.end());
			PrepareFoliageCells(frame);
		}
		const bool foliage = CombinedStaticSet.Cells.size() > staticCells;
		const RenderStaticSet* set = foliage ? &CombinedStaticSet : staticSet;
		if (set == nullptr || set->Cells.empty())
		{
			// Nothing static: the cells and the keys go, with every GPU object they hold.
			ClearStaticKeys();
			WaitingStaticCells.clear();
			CombinedStaticSet.Cells.clear();
			return;
		}
		frame.StaticCellCount = static_cast<uint32_t>(staticCells);
		for (size_t index = 0; index < staticCells; ++index)
			frame.StaticItems += static_cast<uint32_t>(set->Cells[index]->Items.size());

		// M67 (decision 3E): whether this renderer holds prepared cells, read before a key-table reset empties its mapping (a
		// reset maps the cache's preparations again and leaves the budget's rule as it was).
		const bool holdsPrepared = !StaticCells.empty();
		// M67 (decision 3E): a render that continues its view's history, of a renderer that holds prepared cells, while its host
		// gave the frame a budget (GpuResourceCache::BeginStaticPreparationFrame), prepares the cells no renderer of the cache
		// has prepared (or whose preparation a mirror's new version made stale) only while the frame's budget lasts, in the order
		// its view needs them (ClassifyWaitingStaticCell's classes, each in set order); the others wait, counted in
		// StaticCellsPending: a new one is neither drawn nor cast, a stale one draws as it was prepared. A new cell object at a
		// place the renderer's last render drew (a static cell rebuilt by a move, a hide or a new material; a Foliage's cells
		// built again by an edit) is prepared at once, outside the budget, so nothing on screen blinks out (the W67.3 review's
		// finding 2): only places the last render did not draw wait. Every other render prepares every cell at once: a
		// renderer's first, the first after a device loss (its state empty), every reset (a capture, a cut, a scene load or
		// transition: no history) and every render of a cache whose host set no budget.
		const std::optional<uint32_t> budget = Cache->GetStaticPreparationBudget();
		const bool budgeted = budget.has_value() && HistoryFrames > 0 && holdsPrepared;
		// The places of the cells the last render drew, sorted: its mapping's (StaticCells holds exactly those), taken when the
		// selection first needs them, or before a key-table reset empties the mapping.
		std::optional<std::vector<Utils::StaticCellPlace>> drawnPlaces;
		const auto collectDrawnPlaces = [this, &drawnPlaces]()
		{
			std::vector<Utils::StaticCellPlace> places;
			places.reserve(StaticCells.size());
			for (const Detail::SceneRendererStaticCellKeys& mapped : StaticCells | std::views::values)
				places.push_back(Utils::GetStaticCellPlace(*mapped.Prepared->Cell, mapped.Foliage));
			std::ranges::sort(places);
			drawnPlaces = std::move(places);
		};
		// The key tables start afresh once they hold more than twice the keys in use and the slack (cells prepared again with
		// other keys leave theirs behind, unused), every cell mapped again with them (M67: from the cache's preparations).
		if (StaticKeys.size() + StaticCasterKeys.size() > 2 * StaticKeysInUse + Utils::StaticKeySlack)
		{
			// M67 (decision 3B; the W67.2 review's finding 1): a reset, visible in a capture.
			ENGINE_PROFILE_SCOPE("SceneRenderer::ResetStaticKeys");
			if (budgeted)
				collectDrawnPlaces();
			ClearStaticKeys();
		}

		// The mirrors the cells depend on, each looked up once per render: a cell prepared from another version of one (an asset
		// reload, a placeholder replaced by its asset, a material rebuilt) is prepared again, since a reload rebuilds no cell.
		std::map<AssetHandle, std::pair<uint64_t, const nvrhi::IBuffer*>> meshes;
		std::map<AssetHandle, uint64_t> materials;
		const auto isCurrent = [this, &meshes, &materials](const Detail::SceneRendererStaticCell& cell)
		{
			for (const Detail::SceneRendererStaticAsset& asset : cell.Meshes)
			{
				auto found = meshes.find(asset.Handle);
				if (found == meshes.end())
				{
					const GpuMesh& mesh = Cache->GetMesh(asset.Handle);
					found = meshes.emplace(asset.Handle, std::pair(mesh.Version, mesh.VertexBuffer.Get())).first;
				}
				if (found->second.first != asset.Version || found->second.second != asset.Vertices.Get())
					return false;
			}
			for (const Detail::SceneRendererStaticAsset& asset : cell.MaterialGenerations)
			{
				auto found = materials.find(asset.Handle);
				if (found == materials.end())
					found = materials.emplace(asset.Handle, Cache->GetMaterial(asset.Handle).Generation).first;
				if (found->second != asset.Version)
					return false;
			}
			return true;
		};
		// M67 (decision 3E; the W67.3 review's finding 4): each cell's plan, worked out once: the renderer's own mapping if its
		// preparation is current, else the cache's preparation if current, else a preparation. A call that trims
		// (RetryAfterTrim: the records' acquisition below, a mirror's upload) lets go of mirrors and of the cache's
		// preparations, so after one the mirrors are looked up again and each cell left that is not waiting is planned again
		// (a cell a trim made stale is prepared at once, an out-of-memory path).
		const auto plan = [this, &isCurrent](const RenderStaticCell& cell)
		{
			Utils::PlannedStaticCell planned;
			if (const auto found = StaticCells.find(&cell); found != StaticCells.end())
			{
				planned.Mapping = &found->second;
				if (isCurrent(*found->second.Prepared))
				{
					planned.Plan = Utils::StaticCellPlan::Draw;
					return planned;
				}
			}
			if (Ref<const Detail::SceneRendererStaticCell> shared = Cache->FindPreparedStaticCell(cell); shared != nullptr && isCurrent(*shared))
			{
				planned.Plan = Utils::StaticCellPlan::Map;
				planned.Shared = std::move(shared);
			}
			return planned;
		};
		uint64_t trims = Cache->GetTrimCount();
		std::vector<Utils::PlannedStaticCell> plans;
		plans.reserve(set->Cells.size());
		for (const Ref<const RenderStaticCell>& cell : set->Cells)
			plans.push_back(plan(*cell));
		const auto planAgainAfterTrim = [this, set, &trims, &meshes, &materials, &plans, &plan](size_t from)
		{
			if (Cache->GetTrimCount() == trims)
				return;
			trims = Cache->GetTrimCount();
			meshes.clear();
			materials.clear();
			for (size_t index = from; index < plans.size(); ++index)
			{
				if (plans[index].Plan != Utils::StaticCellPlan::Wait)
					plans[index] = plan(*set->Cells[index]);
			}
		};
		bool anyNewWaiting = false;
		if (budgeted)
		{
			const CameraData* camera = frame.TextureView != nullptr ? &frame.TextureView->Camera : snapshot.HasCamera ? &snapshot.Camera
																													  : nullptr;
			std::vector<std::pair<uint32_t, size_t>> order; // (the cell's class, its index in the set)
			for (size_t index = 0; index < set->Cells.size(); ++index)
			{
				if (plans[index].Plan != Utils::StaticCellPlan::Prepare)
					continue;
				const Ref<const RenderStaticCell>& cell = set->Cells[index];
				// A new cell object at a place the last render drew: prepared at once.
				if (plans[index].Mapping == nullptr)
				{
					if (!drawnPlaces.has_value())
						collectDrawnPlaces();
					if (std::ranges::binary_search(*drawnPlaces, Utils::GetStaticCellPlace(*cell, index >= staticCells)))
						continue;
				}
				// Nothing left of the frame's budget (another renderer of the host spent it): every such cell waits, unclassified.
				uint32_t place = 0;
				if (*budget > 0)
				{
					auto measured = WaitingStaticCells.find(cell.get());
					if (measured == WaitingStaticCells.end() || measured->second.Cell != cell)
						measured = WaitingStaticCells.insert_or_assign(cell.get(), Utils::MeasureWaitingStaticCell(*Cache, cell)).first;
					place = Utils::ClassifyWaitingStaticCell(measured->second, camera, snapshot.Lights, snapshot.Origin);
				}
				order.emplace_back(place, index);
			}
			std::ranges::sort(order);
			uint32_t left = *budget;
			for (const auto& [place, index] : order)
			{
				if (left == 0)
				{
					plans[index].Plan = Utils::StaticCellPlan::Wait;
					anyNewWaiting = anyNewWaiting || plans[index].Mapping == nullptr;
				}
				else
					left -= std::min(left, static_cast<uint32_t>(set->Cells[index]->Items.size()));
			}
			Cache->SpendStaticPreparationBudget(*budget - left);
			// The measured cells that no longer wait (prepared now, or gone from the set) leave the renderer's record of them.
			if (!WaitingStaticCells.empty())
			{
				std::set<const RenderStaticCell*> stillWaiting;
				for (size_t index = 0; index < set->Cells.size(); ++index)
				{
					if (plans[index].Plan == Utils::StaticCellPlan::Wait)
						stillWaiting.insert(set->Cells[index].get());
				}
				std::erase_if(WaitingStaticCells, [&stillWaiting](const auto& entry)
				{
					return !stillWaiting.contains(entry.first);
				});
			}
		}
		// The records of the cells this render draws, before any mirror reference is held: their acquisition may trim
		// (RetryAfterTrim). M67 (decision 3E, the W67.3 record): a new cell that waits for the budget takes its range when it
		// is prepared, so a swap's record writes are spread with its preparation.
		const auto draws = [&plans](size_t index)
		{
			return plans[index].Plan != Utils::StaticCellPlan::Wait || plans[index].Mapping != nullptr;
		};
		std::vector<uint32_t> firsts(set->Cells.size(), 0);
		{
			RenderStaticSet drawn;
			const RenderStaticSet* acquired = set;
			if (anyNewWaiting)
			{
				drawn.Cells.reserve(set->Cells.size());
				for (size_t index = 0; index < set->Cells.size(); ++index)
				{
					if (draws(index))
						drawn.Cells.push_back(set->Cells[index]);
				}
				acquired = &drawn;
			}
			Result<std::vector<uint32_t>> acquiredFirsts = Cache->AcquireStaticRecords(*acquired, &frame.StaticRecordsWritten);
			if (!acquiredFirsts.has_value())
			{
				frame.KeepFirstError(std::unexpected(std::move(acquiredFirsts).error().WithContext(std::format("while writing the {} records of the static set's {} cells and the scatter's {} instances in {} cells; none is drawn this render", frame.StaticItems, frame.StaticCellCount, frame.FoliageInstances, frame.FoliageCellCount))));
				CombinedStaticSet.Cells.clear();
				return;
			}
			for (size_t index = 0, next = 0; index < set->Cells.size(); ++index)
			{
				if (acquired == set || draws(index))
					firsts[index] = (*acquiredFirsts)[next++];
			}
		}
		frame.StaticInstances = Cache->GetStaticRecordBuffer();

		for (Detail::SceneRendererStaticCellKeys& cell : StaticCells | std::views::values)
			cell.Used = false;
		frame.StaticCells.reserve(set->Cells.size());
		{
			ENGINE_PROFILE_SCOPE("SceneRenderer::PrepareStaticCells");
			for (size_t index = 0; index < set->Cells.size(); ++index)
			{
				planAgainAfterTrim(index);
				const Ref<const RenderStaticCell>& cell = set->Cells[index];
				Utils::PlannedStaticCell& planned = plans[index];
				Detail::SceneRendererStaticCellKeys* mapping = planned.Mapping;
				if (planned.Plan == Utils::StaticCellPlan::Wait)
				{
					++frame.StaticCellsPending;
					if (mapping == nullptr)
						continue; // not drawn this render
				}
				else if (planned.Plan != Utils::StaticCellPlan::Draw)
				{
					// M67 (decision 3D): the cache's preparation when it is current (another renderer of the cache prepared it), else
					// prepared here and left in the cache for the others; mapped before the old mapping's keys are released, so a key
					// both use keeps its objects.
					Ref<const Detail::SceneRendererStaticCell> prepared = std::move(planned.Shared);
					if (planned.Plan == Utils::StaticCellPlan::Prepare)
					{
						prepared = Detail::PrepareStaticCell(*Cache, cell);
						Cache->StorePreparedStaticCell(*cell, prepared);
						frame.StaticItemsPrepared += static_cast<uint32_t>(cell->Items.size());
					}
					Detail::SceneRendererStaticCellKeys mapped = MapStaticCell(std::move(prepared));
					mapped.Foliage = index >= staticCells;
					if (mapping == nullptr)
						mapping = &StaticCells.emplace(cell.get(), std::move(mapped)).first->second;
					else
					{
						ReleaseStaticCellKeys(*mapping);
						*mapping = std::move(mapped);
					}
					++frame.StaticCellsPrepared;
				}
				mapping->Used = true;
				frame.StaticCells.push_back({ .Prepared = mapping->Prepared.get(),
					.FirstRecord = firsts[index],
					.Foliage = index >= staticCells,
					.Keys = mapping->Keys,
					.CasterKeys = mapping->CasterKeys });
			}
		}
		{
			ENGINE_PROFILE_SCOPE("SceneRenderer::ReleaseStaticCells");
			for (auto entry = StaticCells.begin(); entry != StaticCells.end();)
			{
				if (entry->second.Used)
				{
					++entry;
					continue;
				}
				ReleaseStaticCellKeys(entry->second);
				entry = StaticCells.erase(entry);
			}
		}
		if (StaticBuckets.size() < StaticKeys.size())
			StaticBuckets.resize(StaticKeys.size());
		CombinedStaticSet.Cells.clear();
	}

	Ref<const Detail::SceneRendererStaticCell> Detail::PrepareStaticCell(GpuResourceCache& cache, const Ref<const RenderStaticCell>& cell)
	{
		const Ref<SceneRendererStaticCell> prepared = CreateRef<SceneRendererStaticCell>();
		prepared->Cell = cell;
		std::set<AssetHandle> meshesSeen;
		std::set<AssetHandle> materialsSeen;
		// The cell's keys, each once, in the order its items first use them; a key used again takes the latest contents, as a
		// renderer's table does.
		std::map<RenderStaticDrawKey, uint32_t> keyIndex;
		std::map<RenderStaticDrawKey, uint32_t> casterKeyIndex;
		const auto internKey = [&prepared, &keyIndex](const SceneRendererStaticKey& key)
		{
			const auto [found, inserted] = keyIndex.try_emplace(key.Key, static_cast<uint32_t>(prepared->Keys.size()));
			if (inserted)
				prepared->Keys.push_back(key);
			else
				prepared->Keys[found->second] = key;
			return found->second;
		};
		const auto internCasterKey = [&prepared, &casterKeyIndex](const StaticShadowKey& key)
		{
			const auto [found, inserted] = casterKeyIndex.try_emplace(key.Key, static_cast<uint32_t>(prepared->CasterKeys.size()));
			if (inserted)
				prepared->CasterKeys.push_back(key);
			else
				prepared->CasterKeys[found->second] = key;
			return found->second;
		};
		// M67 (decision 3C): the memo of the cell's items, one entry per distinct mesh, item materials, mirroring, parameters and
		// shadow casting (a foliage cell holds one layer: one entry), in first-use order, found through its key.
		std::vector<Utils::StaticItemMemo> memos;
		std::map<Utils::StaticItemMemoKey, size_t> memoIndex;
		std::vector<StaticCasterDraw> casterDraws;
		const auto makeMemo = [&cache, &prepared, &meshesSeen, &materialsSeen, &internKey, &internCasterKey, &casterDraws](const MeshDrawItem& item,
								  bool mirrored, Utils::StaticItemMemo& memo)
		{
			// The mirror is valid until the next upload (resolving materials uploads textures): what is needed is copied now.
			const GpuMesh& mirror = cache.GetMesh(item.Mesh);
			if (meshesSeen.insert(item.Mesh).second)
				prepared->Meshes.push_back({ .Handle = item.Mesh, .Version = mirror.Version, .Vertices = mirror.VertexBuffer });
			if (mirror.VertexBuffer == nullptr || mirror.AttributeBuffer == nullptr || mirror.IndexBuffer == nullptr || mirror.WindBuffer == nullptr)
				return; // not even the placeholder could be created (reported by the cache)
			const nvrhi::BufferHandle vertices = mirror.VertexBuffer;
			const nvrhi::BufferHandle attributes = mirror.AttributeBuffer;
			const nvrhi::BufferHandle indices = mirror.IndexBuffer;
			const nvrhi::BufferHandle wind = mirror.WindBuffer;
			const std::vector<GpuSubmesh> submeshes = mirror.Submeshes;
			const std::vector<AssetHandle> defaults = mirror.DefaultMaterials;
			// M46 (W46.4): what chooses an item's levels in a view, and its level sphere for the cell's distance cull.
			memo.Drawable = true;
			memo.LodCount = static_cast<uint32_t>(std::min<size_t>(mirror.LodScreenSizes.size(), memo.LodScreenSizes.size()));
			std::copy_n(mirror.LodScreenSizes.begin(), memo.LodCount, memo.LodScreenSizes.begin());
			memo.MeshBounds = mirror.Bounds;
			memo.MeshCullDistance = mirror.CullDistance;
			memo.MorphsByDefault = Utils::MorphsByDefault(mirror);
			for (uint32_t submeshIndex = 0; submeshIndex < submeshes.size(); ++submeshIndex)
			{
				const GpuSubmesh& submesh = submeshes[submeshIndex];
				if (submesh.IndexCount == 0)
					continue;
				const AssetHandle materialHandle = SelectSubmeshMaterial(item, defaults, submesh.MaterialSlot);
				const GpuMaterial& material = cache.GetMaterial(materialHandle);
				if (materialsSeen.insert(materialHandle).second)
				{
					prepared->Materials.push_back(materialHandle);
					prepared->MaterialGenerations.push_back({ .Handle = materialHandle, .Version = material.Generation });
				}
				// PrepareViewDraws' variants: M31's Mask variants for a dissolving or fading Opaque material, the cull mode of the
				// world matrix's mirroring and the material's sides. M46 (W46.4): one key per level (its index range) and per
				// fade state (a fading level of an Opaque material draws with the Mask variants), and the material's wind.
				const Utils::MeshCullMode cullMode = Utils::SelectCullMode(mirrored, material.DoubleSided);
				const bool windy = material.Wind.Enabled;
				const uint32_t windResponse = windy ? PackWindResponse(material.Wind) : 0U;
				SceneRendererStaticDraw draw{ .Levels = 1 + memo.LodCount, .Submesh = submeshIndex, .Bounds = submesh.Bounds };
				draw.Keys.fill(NoStaticDrawKey);
				draw.FadeKeys.fill(NoStaticDrawKey);
				for (uint32_t level = 0; level < draw.Levels; ++level)
				{
					const uint32_t indexOffset = level == 0 ? submesh.IndexOffset : submesh.Lods[level - 1].IndexOffset;
					const uint32_t indexCount = level == 0 ? submesh.IndexCount : submesh.Lods[level - 1].IndexCount;
					if (indexCount == 0)
						continue;
					for (const bool fading : { false, true })
					{
						const AlphaMode mode = SelectMeshAlphaMode(material.AlphaMode, item.Parameters, false, fading ? 1.0f : 0.0f);
						const bool blend = mode == AlphaMode::Blend;
						const SceneRendererStaticKey key{
							.Key = { .Pipeline = Utils::GetForwardVariant(mode, cullMode), .Material = materialHandle, .Mesh = item.Mesh, .Submesh = submeshIndex, .Lod = level },
							.VertexBuffer = vertices,
							.AttributeBuffer = attributes,
							.IndexBuffer = indices,
							.IndexOffset = indexOffset,
							.IndexCount = indexCount,
							.PrepassVariant = blend ? 0U : Utils::GetPrepassVariant(mode, cullMode),
							.Blend = blend,
							.WindBuffer = wind,
							.Wind = windy,
							.WindResponse = windResponse
						};
						(fading ? draw.FadeKeys : draw.Keys)[level] = internKey(key);
					}
				}
				memo.Draws.push_back(draw);
			}

			// The shadow casters, by PrepareCasters' rule (their keys and M29 signatures' tails fixed for the cell's version). M46
			// (W46.4): level 0's draws make the casters, each further level's draws give their submesh's caster its key and
			// signature there; a face chooses the level (ShadowPass::PrepareStaticFaces).
			for (uint32_t level = 0; level <= memo.LodCount; ++level)
			{
				casterDraws.clear();
				ShadowPass::AppendStaticItemCasters(cache, item, level, casterDraws);
				for (const StaticCasterDraw& caster : casterDraws)
				{
					const ShadowCasterDraw& draw = caster.Draw;
					const uint32_t key = internCasterKey(StaticShadowKey{ .Key = caster.Key,
						.Vertices = draw.Vertices,
						.Attributes = draw.Attributes,
						.Indices = draw.Indices,
						.IndexOffset = draw.IndexOffset,
						.IndexCount = draw.IndexCount,
						.Variant = draw.Variant,
						.ReflectedVariant = draw.ReflectedVariant,
						.MaterialConstants = draw.MaterialConstants,
						.BaseColorMap = draw.BaseColorMap,
						.Wind = draw.Wind,
						.WindCaster = caster.Wind,
						.WindResponse = caster.WindResponse });
					if (level != 0)
					{
						// The submesh's caster from level 0: a submesh casts at every level or none (its material decides), and has
						// a level-0 caster wherever it has indices there.
						const auto owner = std::ranges::find_if(memo.Casters, [&caster](const Utils::StaticItemMemoCaster& candidate)
						{
							return candidate.Submesh == caster.Key.Submesh;
						});
						ENGINE_CORE_ASSERT(owner != memo.Casters.end(), "a static caster's further level must have its level 0");
						if (owner != memo.Casters.end())
						{
							owner->LevelKeys[level - 1] = key;
							owner->LevelTails[level - 1] = caster.SignatureTail;
						}
						continue;
					}
					Utils::StaticItemMemoCaster& made = memo.Casters.emplace_back();
					made.Key = key;
					made.Submesh = caster.Key.Submesh;
					made.Bounds = draw.Bounds;
					made.Wind = caster.Wind;
					made.Tail = caster.SignatureTail;
					made.LevelKeys.fill(NoStaticShadowKey);
				}
			}
		};

		Aabb box;
		Aabb casterBox;
		for (uint32_t itemIndex = 0; itemIndex < cell->Items.size(); ++itemIndex)
		{
			const MeshDrawItem& item = cell->Items[itemIndex];
			prepared->Entities.emplace_back(item.Entity, itemIndex);
			SceneRendererStaticItem entry{ .World = item.World, .FirstDraw = static_cast<uint32_t>(prepared->Draws.size()) };
			if (!IsFiniteMatrix(item.World))
			{
				entry.Finite = false;
				if (!prepared->NonFinite.has_value())
					prepared->NonFinite = item.Entity;
				prepared->Items.push_back(entry);
				continue;
			}
			if (!item.Mesh.IsValid())
			{
				prepared->Items.push_back(entry); // a null handle draws nothing, as a dynamic item's
				continue;
			}
			const bool mirrored = glm::determinant(glm::mat3(item.World)) < 0.0f;
			const auto [found, first] = memoIndex.try_emplace(Utils::MakeStaticItemMemoKey(item, mirrored), memos.size());
			if (first)
				makeMemo(item, mirrored, memos.emplace_back());
			const Utils::StaticItemMemo* memo = &memos[found->second];
			if (!memo->Drawable)
			{
				prepared->Items.push_back(entry);
				continue;
			}
			// M46 (W46.4) and M49 (decision 3D): the item's levels and its distance resolved against its mesh's own, so the cell's
			// distance cull, the views' levels and the casters' read the same distance; a reimport changes the mirror's version,
			// which prepares the cell again.
			entry.Drawable = true;
			entry.LodCount = memo->LodCount;
			entry.LodScreenSizes = memo->LodScreenSizes;
			entry.MeshBounds = memo->MeshBounds;
			entry.Distance = ResolveMeshDrawDistance(item.Distance, memo->MeshCullDistance);
			++prepared->DrawableItems;
			prepared->Centres.Extend(ComputeMeshLodSphere(entry.MeshBounds, item.World).Center);
			if (entry.Distance.CullDistance > 0.0f)
			{
				++prepared->DistanceItems;
				prepared->MaxCullDistance = std::max(prepared->MaxCullDistance, entry.Distance.CullDistance);
			}
			else
				prepared->MaxCullDistance = std::numeric_limits<float>::infinity();
			// Decision 1's limit (the W43.2 record): the static path does not deform, and whether an item morphs depends on its
			// mesh, which extraction never reads, so an item of a mesh that morphs by its default weights draws undeformed.
			if (memo->MorphsByDefault)
				prepared->DefaultMorphs.emplace_back(item.Entity, item.Mesh);
			for (const SceneRendererStaticDraw& draw : memo->Draws)
			{
				prepared->Draws.push_back(draw);
				++prepared->SubmeshCount;
				if (draw.Bounds.IsEmpty())
					prepared->Unbounded = true;
				else
					box.Extend(Utils::GetStaticWorldBox(draw.Bounds, item.World));
			}
			entry.DrawCount = static_cast<uint32_t>(memo->Draws.size());
			prepared->Items.push_back(entry);

			// The item's shadow casters: the memo's at its world matrix, their signatures finished with it.
			for (const Utils::StaticItemMemoCaster& caster : memo->Casters)
			{
				const ShadowBox casterShadowBox = ComputeShadowCasterBox(caster.Bounds, item.World);
				StaticShadowCaster made{ .Key = caster.Key,
					.Item = itemIndex,
					.Bounds = caster.Bounds,
					.World = item.World,
					.Box = casterShadowBox,
					.Signature = ShadowPass::FinishStaticCasterSignature(item.World, caster.Tail),
					.LodScreenSizes = entry.LodScreenSizes,
					.LodCount = entry.LodCount,
					.MeshBounds = entry.MeshBounds,
					.Distance = entry.Distance,
					.Wind = caster.Wind };
				for (uint32_t level = 1; level <= entry.LodCount; ++level)
				{
					if (caster.LevelKeys[level - 1] != NoStaticShadowKey)
						made.Levels[level - 1] = { .Key = caster.LevelKeys[level - 1], .Signature = ShadowPass::FinishStaticCasterSignature(item.World, caster.LevelTails[level - 1]) };
				}
				prepared->Casters.push_back(made);
				if (caster.Bounds.IsEmpty())
					prepared->CastersUnbounded = true;
				else
					casterBox.Extend(Aabb{ .Min = casterShadowBox.Centre - casterShadowBox.HalfExtent, .Max = casterShadowBox.Centre + casterShadowBox.HalfExtent });
			}
		}
		prepared->Box = box;
		prepared->CasterBox = casterBox;
		std::ranges::sort(prepared->Entities);
		return prepared;
	}

	Detail::SceneRendererStaticCellKeys SceneRenderer::State::MapStaticCell(Ref<const Detail::SceneRendererStaticCell> prepared)
	{
		// A key interned holds the current mirrors' objects, which every cell of the key then shares, and counts one more use.
		Detail::SceneRendererStaticCellKeys mapped;
		mapped.Keys.reserve(prepared->Keys.size());
		for (const Detail::SceneRendererStaticKey& key : prepared->Keys)
		{
			const auto [found, inserted] = StaticKeyIndex.try_emplace(key.Key, static_cast<uint32_t>(StaticKeys.size()));
			if (inserted)
			{
				StaticKeys.push_back(key);
				StaticKeyUses.push_back(0);
			}
			else
				StaticKeys[found->second] = key;
			if (StaticKeyUses[found->second]++ == 0)
				++StaticKeysInUse;
			mapped.Keys.push_back(found->second);
		}
		mapped.CasterKeys.reserve(prepared->CasterKeys.size());
		for (const StaticShadowKey& key : prepared->CasterKeys)
		{
			const auto [found, inserted] = StaticCasterKeyIndex.try_emplace(key.Key, static_cast<uint32_t>(StaticCasterKeys.size()));
			if (inserted)
			{
				StaticCasterKeys.push_back(key);
				StaticCasterKeyUses.push_back(0);
			}
			else
				StaticCasterKeys[found->second] = key;
			if (StaticCasterKeyUses[found->second]++ == 0)
				++StaticKeysInUse;
			mapped.CasterKeys.push_back(found->second);
		}
		for (const auto& [entity, mesh] : prepared->DefaultMorphs)
		{
			if (StaticMorphLogged.insert(entity).second)
			{
				ENGINE_CORE_WARN("Entity {} is static scenery, but its mesh {} morphs by its default morph weights, which the static path does not apply: it "
								 "draws undeformed; give the entity Static {{Scope: NotStatic}} so it draws deformed (logged once per entity)",
					entity, mesh);
			}
		}
		mapped.Prepared = std::move(prepared);
		return mapped;
	}

	void SceneRenderer::State::ReleaseStaticCellKeys(const Detail::SceneRendererStaticCellKeys& cell)
	{
		for (const uint32_t key : cell.Keys)
		{
			if (--StaticKeyUses[key] != 0)
				continue;
			--StaticKeysInUse;
			StaticKeys[key] = { .Key = StaticKeys[key].Key };
		}
		for (const uint32_t key : cell.CasterKeys)
		{
			if (--StaticCasterKeyUses[key] != 0)
				continue;
			--StaticKeysInUse;
			StaticCasterKeys[key] = { .Key = StaticCasterKeys[key].Key };
		}
	}

	void SceneRenderer::State::ClearStaticKeys()
	{
		StaticCells.clear();
		StaticKeys.clear();
		StaticKeyIndex.clear();
		StaticKeyUses.clear();
		StaticCasterKeys.clear();
		StaticCasterKeyIndex.clear();
		StaticCasterKeyUses.clear();
		StaticKeysInUse = 0;
	}

	void SceneRenderer::State::AppendStaticViewDraws(Detail::SceneRendererFrame& frame, const CameraData& camera, const Detail::SceneRendererMirrorCull* mirror,
		std::vector<Detail::SceneRendererDraw>& opaque, std::vector<Detail::SceneRendererDraw>& transparent,
		std::map<AssetHandle, Detail::SceneRendererMaterial>& materials, std::set<AssetHandle>& culledMaterials, Status& status)
	{
		if (frame.StaticCells.empty())
			return;
		const bool main = mirror == nullptr;
		// The view's material set of each key, resolved once (null: its draws are skipped, as a dynamic draw's).
		std::vector<std::optional<nvrhi::IBindingSet*>> keySets(StaticKeys.size());
		const auto resolveKey = [this, &keySets, &materials, &status](uint32_t key) -> nvrhi::IBindingSet*
		{
			if (keySets[key].has_value())
				return *keySets[key];
			const AssetHandle handle = StaticKeys[key].Key.Material;
			auto found = materials.find(handle);
			if (found == materials.end())
			{
				// A material whose set cannot be created skips its draws; the first such error is the render's.
				Result<Detail::SceneRendererMaterial> resolved = ResolveMaterial(handle);
				if (!resolved.has_value() && status.has_value())
					status = std::unexpected(std::move(resolved).error());
				found = materials.emplace(handle, resolved.value_or(Detail::SceneRendererMaterial{})).first;
			}
			keySets[key] = found->second.Set;
			return found->second.Set;
		};
		// R-MATSET (M18): a material whose draws left the view keeps the set it has (PrepareViewDraws' rule).
		const auto keep = [this, &materials, &culledMaterials](AssetHandle handle)
		{
			if (!materials.contains(handle) && Materials.Contains(handle) && culledMaterials.insert(handle).second)
				Materials.Keep(handle, Cache->GetMaterial(handle).Generation);
		};
		const auto makeDraw = [this, &frame](uint32_t key, nvrhi::IBindingSet* set)
		{
			const Detail::SceneRendererStaticKey& data = StaticKeys[key];
			Detail::SceneRendererDraw draw;
			draw.VertexBuffer = data.VertexBuffer.Get();
			draw.AttributeBuffer = data.AttributeBuffer.Get();
			draw.IndexBuffer = data.IndexBuffer.Get();
			draw.IndexOffset = data.IndexOffset;
			draw.IndexCount = data.IndexCount;
			// M46 (W46.4): the wind stream at vertex binding 3, the key's level, and its material's wind in a render with a Wind
			// (the draw pushes it, DrawConstantsWind: a static record holds none).
			draw.WindBuffer = data.WindBuffer.Get();
			draw.Lod = data.Key.Lod;
			draw.Wind = frame.HasWind && data.Wind;
			draw.WindResponse = draw.Wind ? data.WindResponse : 0U;
			draw.Material = set;
			draw.ForwardVariant = data.Key.Pipeline;
			draw.PrepassVariant = data.PrepassVariant;
			draw.MaterialHandle = data.Key.Material;
			draw.Mesh = data.Key.Mesh;
			draw.Submesh = data.Key.Submesh;
			return draw;
		};

		// M46 (decision 3D): a view chooses levels by its own camera (a mirror view's, never its cull camera's, whose projection
		// is cropped to the glass), as PrepareViewDraws does.
		const CameraData& lodCamera = mirror != nullptr && mirror->View != nullptr ? *mirror->View : camera;
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3E; decision 4.12): the cameras are in the snapshot's
		// render space and the shared cells absolute, so the view rebases each cell's box and each item's matrix (from its precise
		// translation) by the Origin, in double, before it culls them and chooses their levels; the distance cull measures the
		// absolute centres from the camera's absolute position.
		const glm::dvec3 origin = frame.Snapshot->Origin;
		const glm::dvec3 lodPosition = glm::dvec3(lodCamera.Position) + origin;
		for (const Detail::SceneRendererStaticCellRef& reference : frame.StaticCells)
		{
			const Detail::SceneRendererStaticCell& cell = *reference.Prepared;
			// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3I): first, a cell none of whose items'
			// layers the camera draws is skipped whole (a mirror view's camera keeps its view's mask), and in a mixed cell (some of
			// whose items' layers it leaves out) each item is tested below; a cell it draws whole tests none.
			const uint32_t cellLayers = cell.Cell->LayerMask;
			if (!Detail::IsDrawnByLayers(cellLayers, camera.LayerMask))
				continue;
			const bool mixedLayers = (cellLayers & ~camera.LayerMask) != 0;
			if (cell.NonFinite.has_value() && status.has_value())
			{
				status = MakeError(ErrorCode::InvalidArgument, "the world matrix of entity {} in the render snapshot's static set is not finite; its draw is skipped",
					*cell.NonFinite);
			}
			// M46 (W46.4): a cell whose every drawable item lies beyond its CullDistance is culled by distance whole, each item
			// counted as the dynamic path counts it, before its frustum test.
			if (Utils::IsStaticCellBeyondCullDistance(cell, lodPosition))
			{
				if (main)
					Stats.DistanceCulledMeshes += cell.DrawableItems;
				continue;
			}
			// The cell against the view's frustum and FarClip and, in a mirror view, its glass's plane: its box inflated for the
			// view (InflateStaticCellBox), so the answer holds for each of its draws' own tests below.
			StaticCellVisibility visibility = StaticCellVisibility::Partial;
			if (!cell.Unbounded)
			{
				const Aabb box = InflateStaticCellBox(ToRenderSpaceBox(cell.Box, origin), camera.Position);
				visibility = ClassifyStaticCell(box, camera);
				if (mirror != nullptr && visibility != StaticCellVisibility::Outside)
				{
					const StaticCellVisibility plane = ClassifyStaticCellClipPlane(box, mirror->ClipPlane);
					if (plane != StaticCellVisibility::Inside)
						visibility = plane;
				}
			}
			if (visibility == StaticCellVisibility::Outside)
			{
				if (main)
				{
					// As the dynamic path counts them: an item beyond its CullDistance is culled by distance before its submeshes
					// meet the frustum (M46), the others' submeshes are culled.
					if (cell.DistanceItems == 0)
						Stats.CulledSubmeshes += cell.SubmeshCount;
					else
					{
						for (uint32_t itemIndex = 0; itemIndex < cell.Items.size(); ++itemIndex)
						{
							const Detail::SceneRendererStaticItem& item = cell.Items[itemIndex];
							if (!item.Finite || !item.Drawable)
								continue;
							const glm::mat4 world = ToRenderSpaceWorld(item.World, GetStaticItemTranslation(*cell.Cell, itemIndex), origin);
							if (item.Distance.CullDistance > 0.0f
								&& SelectViewMeshLod(std::span<const float>(item.LodScreenSizes.data(), item.LodCount), item.MeshBounds, world, item.Distance, lodCamera)
										.DrawCount
									== 0)
								++Stats.DistanceCulledMeshes;
							else
								Stats.CulledSubmeshes += item.DrawCount;
						}
					}
				}
				for (const AssetHandle handle : cell.Materials)
					keep(handle);
				continue;
			}
			if (main)
			{
				// M49 (decision 3K): a foliage cell counts in the scatter's counters, never the static set's.
				++(reference.Foliage ? frame.FoliageCellsVisible : frame.StaticCellsVisible);
			}
			for (uint32_t itemIndex = 0; itemIndex < cell.Items.size(); ++itemIndex)
			{
				const Detail::SceneRendererStaticItem& item = cell.Items[itemIndex];
				if (mixedLayers && !Detail::IsDrawnByLayers(cell.Cell->Items[itemIndex].LayerMask, camera.LayerMask))
					continue; // M52
				if (!item.Finite || !item.Drawable)
					continue;
				// M46 (decision 3D): the item's levels in this view; an item at or beyond its CullDistance draws nothing. M68: at its
				// render-space matrix.
				const glm::mat4 world = ToRenderSpaceWorld(item.World, GetStaticItemTranslation(*cell.Cell, itemIndex), origin);
				const MeshLodSelection lods = Utils::SelectStaticItemLod(item, world, lodCamera);
				if (lods.DrawCount == 0)
				{
					if (main)
						++Stats.DistanceCulledMeshes;
					continue;
				}
				const uint32_t record = reference.FirstRecord + itemIndex;
				bool drawn = false;
				for (uint32_t index = item.FirstDraw; index < item.FirstDraw + item.DrawCount; ++index)
				{
					const Detail::SceneRendererStaticDraw& draw = cell.Draws[index];
					if (visibility != StaticCellVisibility::Inside
						&& (IsOutsideView(draw.Bounds, world, camera)
							|| (mirror != nullptr && IsBehindPlanarReflectionClipPlane(draw.Bounds, world, mirror->ClipPlane))))
					{
						if (main)
							++Stats.CulledSubmeshes;
						keep(cell.Keys[draw.Keys[0]].Key.Material);
						continue;
					}
					// M46 (decision 3E): one draw per level the view draws, its key that level's (the fading one while it fades),
					// its fade in its InstanceIndices entry.
					for (uint32_t lodIndex = 0; lodIndex < lods.DrawCount; ++lodIndex)
					{
						const MeshLodDraw& lod = lods.Draws[lodIndex];
						const uint32_t cellKey = lod.Fade != 0.0f ? draw.FadeKeys[lod.Level] : draw.Keys[lod.Level];
						if (cellKey == Detail::NoStaticDrawKey)
							continue;
						const uint32_t key = reference.Keys[cellKey]; // M67: the renderer's key
						nvrhi::IBindingSet* set = resolveKey(key);
						if (set == nullptr)
							break; // its GPU objects are missing (reported); every level shares the material
						drawn = true;
						if (main)
							++Stats.MeshLodDraws[std::min<uint32_t>(lod.Level, static_cast<uint32_t>(Stats.MeshLodDraws.size()) - 1U)];
						if (StaticKeys[key].Blend)
						{
							// PrepareViewDraws' view depth, from the same products, so the back-to-front order is the dynamic path's.
							Detail::SceneRendererDraw transparentDraw = makeDraw(key, set);
							const glm::mat4 worldView = camera.View * world;
							const glm::vec3 centre = draw.Bounds.IsEmpty() ? glm::vec3(0.0f) : (draw.Bounds.Min + draw.Bounds.Max) * 0.5f;
							transparentDraw.ViewDepth = -(worldView * glm::vec4(centre, 1.0f)).z;
							transparentDraw.Entity = cell.Cell->Items[itemIndex].Entity;
							transparentDraw.Bounds = draw.Bounds;
							transparentDraw.Instance = record; // its InstanceIndices entry once PrepareViewDraws has sorted the view's draws
							transparentDraw.LodFade = lod.Fade;
							transparentDraw.StaticInstances = 1;
							transparent.push_back(transparentDraw);
							continue;
						}
						std::vector<InstanceIndex>& bucket = StaticBuckets[key];
						if (bucket.empty())
							StaticTouched.push_back(key);
						bucket.push_back({ .Record = record, .Reserved = std::bit_cast<uint32_t>(lod.Fade) });
					}
				}
				if (drawn && main)
				{
					++(reference.Foliage ? frame.FoliageInstancesVisible : frame.StaticVisibleItems);
					if (lods.CrossFade)
						++Stats.LodCrossFades;
				}
			}
		}

		// One opaque draw per key the view sees, its instances in cell order then item order.
		for (const uint32_t key : StaticTouched)
		{
			std::vector<InstanceIndex>& bucket = StaticBuckets[key];
			Detail::SceneRendererDraw draw = makeDraw(key, *keySets[key]);
			draw.Instance = static_cast<uint32_t>(InstanceIndices.size());
			draw.StaticInstances = static_cast<uint32_t>(bucket.size());
			InstanceIndices.insert(InstanceIndices.end(), bucket.begin(), bucket.end());
			opaque.push_back(draw);
			bucket.clear();
		}
		StaticTouched.clear();
	}

	void SceneRenderer::State::PrepareStaticShadows(Detail::SceneRendererFrame& frame, const ShadowCasterView& view)
	{
		frame.StaticShadowCells.clear();
		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3I; the lead's answer of 2026-11-30): the
		// casters of the items whose layers the camera draws, before the faces' buckets, so a face's M29 signature hashes only the
		// casters it draws. A cell it draws whole keeps its prepared casters (no copy: every scene without layers); a cell it
		// draws none of is left out; a mixed cell's drawn casters are copied, by value (no pointer into the cell), into a list
		// the frame owns for the render, which outlives the Shadows stage's recording. The lists are filled first, then the
		// cells borrow them, so no span points into a list that grows.
		const uint32_t layerMask = frame.Camera.LayerMask;
		const auto isMixed = [layerMask](const Detail::SceneRendererStaticCell& cell)
		{
			return (cell.Cell->LayerMask & ~layerMask) != 0 && Detail::IsDrawnByLayers(cell.Cell->LayerMask, layerMask);
		};
		frame.StaticShadowCasterLists.clear();
		for (const Detail::SceneRendererStaticCellRef& reference : frame.StaticCells)
		{
			const Detail::SceneRendererStaticCell& cell = *reference.Prepared;
			if (cell.Casters.empty() || !isMixed(cell))
				continue;
			std::vector<StaticShadowCaster>& drawn = frame.StaticShadowCasterLists.emplace_back();
			std::ranges::copy_if(cell.Casters, std::back_inserter(drawn), [&cell, layerMask](const StaticShadowCaster& caster)
			{
				return Detail::IsDrawnByLayers(cell.Cell->Items[caster.Item].LayerMask, layerMask);
			});
		}
		size_t list = 0;
		for (const Detail::SceneRendererStaticCellRef& reference : frame.StaticCells)
		{
			const Detail::SceneRendererStaticCell& cell = *reference.Prepared;
			if (cell.Casters.empty() || !Detail::IsDrawnByLayers(cell.Cell->LayerMask, layerMask))
				continue;
			std::span<const StaticShadowCaster> casters = cell.Casters;
			if (isMixed(cell))
			{
				casters = frame.StaticShadowCasterLists[list++];
				if (casters.empty())
					continue;
			}
			frame.StaticShadowCells.push_back({ .Box = cell.CasterBox,
				.Unbounded = cell.CastersUnbounded,
				.FirstRecord = reference.FirstRecord,
				.Casters = casters,
				.Keys = reference.CasterKeys,
				.Translations = cell.Cell->Translations }); // M68 (decision 3E)
		}
		if (frame.StaticShadowCells.empty())
			return;
		frame.StaticShadows = ShadowPass::PrepareStaticFaces(frame.StaticShadowCells, StaticCasterKeys.size(), frame.Cascades.Count != 0 ? &frame.Cascades : nullptr,
			!frame.Spots.Tiles.empty() ? &frame.Spots : nullptr, !frame.Points.Lights.empty() ? &frame.Points : nullptr, Device->GetInfo().DepthClamp,
			StaticFaceBuckets, InstanceIndices, view, frame.PrecipitationOcclusion ? &frame.PrecipitationViewProjection : nullptr); // M61: the occlusion face
	}

	std::vector<MeshDrawItem> SceneRenderer::State::CollectSelectedStaticItems(const Detail::SceneRendererFrame& frame, std::vector<StaticRecordAnchor>& anchors) const
	{
		std::vector<MeshDrawItem> selected;
		anchors.clear();
		const RenderSnapshot& snapshot = *frame.Snapshot;
		std::vector<uint32_t> items;
		for (const Detail::SceneRendererStaticCellRef& reference : frame.StaticCells)
		{
			// M49 (decision 3F): selecting a Foliage's entity outlines none of its instances (a kept limit, Backlog §6).
			if (reference.Foliage)
				continue;
			const Detail::SceneRendererStaticCell& cell = *reference.Prepared;
			items.clear();
			for (const UUID& entity : snapshot.SelectedEntities)
			{
				const auto found = std::ranges::lower_bound(cell.Entities, std::pair(entity, uint32_t{ 0 }));
				for (auto match = found; match != cell.Entities.end() && match->first == entity; ++match)
					items.push_back(match->second);
			}
			std::ranges::sort(items);
			const auto unique = std::ranges::unique(items);
			items.erase(unique.begin(), unique.end());
			for (const uint32_t item : items)
			{
				// M68 (decision 3E): in render space, with its static record's anchor.
				const glm::dvec3 translation = GetStaticItemTranslation(*cell.Cell, item);
				selected.push_back(cell.Cell->Items[item]);
				selected.back().World[3] = glm::vec4(glm::vec3(translation - snapshot.Origin), 1.0f);
				anchors.push_back(ComputeStaticRecordAnchor(translation));
			}
		}
		return selected;
	}

	Status SceneRenderer::State::EnsureInstanceIndexBuffer(Detail::SceneRendererFrame& frame)
	{
		// At least Utils::MinInstanceIndexCapacity entries, so every set binds a buffer of InstanceIndex; grown geometrically and
		// never shrunk, as the Instances buffer.
		const uint64_t needed = std::max<uint64_t>(InstanceIndices.size(), 1);
		const uint64_t capacity = InstanceIndexBuffer != nullptr ? InstanceIndexBuffer->getDesc().byteSize / sizeof(InstanceIndex) : 0;
		if (needed <= capacity)
			return {};
		nvrhi::BufferDesc desc;
		desc.byteSize = std::max({ needed, capacity * 2, Utils::MinInstanceIndexCapacity }) * sizeof(InstanceIndex);
		desc.structStride = sizeof(InstanceIndex);
		desc.initialState = nvrhi::ResourceStates::ShaderResource;
		desc.keepInitialState = true;
		desc.debugName = "SceneRenderer.InstanceIndices";
		Result<nvrhi::BufferHandle> created = Device->CreateBuffer(desc);
		if (created.has_value())
		{
			InstanceIndexBuffer = std::move(*created);
			return {};
		}
		if (InstanceIndexBuffer == nullptr)
			return std::unexpected(std::move(created).error());
		// The earlier buffer stays bound, and the render draws nothing static.
		frame.KeepFirstError(std::unexpected(std::move(created).error().WithContext("the render's static items are not drawn")));
		DropStaticDraws(frame);
		return {};
	}

	void SceneRenderer::State::DropStaticDraws(Detail::SceneRendererFrame& frame)
	{
		const auto drop = [](std::vector<Detail::SceneRendererDraw>& draws)
		{
			// A static draw batches with static draws only (StaticVertexStream), so the dynamic draws' batches stay whole.
			std::erase_if(draws, [](const Detail::SceneRendererDraw& draw)
			{
				return draw.StaticInstances != 0;
			});
		};
		drop(OpaqueDraws);
		drop(TransparentDraws);
		for (uint32_t slot = 0; slot < frame.PlanarReflectionCount; ++slot)
		{
			drop(ReflectionSlots[slot].OpaqueDraws);
			drop(ReflectionSlots[slot].TransparentDraws);
		}
		frame.StaticShadows = {};
		frame.StaticCellsVisible = 0;
		frame.StaticVisibleItems = 0;
		frame.FoliageCellsVisible = 0;
		frame.FoliageInstancesVisible = 0;
		InstanceIndices.clear();
	}

	nvrhi::IBuffer* SceneRenderer::State::GetStaticInstancesBinding(const Detail::SceneRendererFrame& frame) const
	{
		return frame.StaticInstances != nullptr ? frame.StaticInstances.Get() : InstanceBuffer.Get();
	}

}
