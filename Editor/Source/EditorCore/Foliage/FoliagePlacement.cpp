#include "EditorPCH.h"
#include "EditorCore/Foliage/FoliagePlacement.h"

#include "Engine/Core/Assert.h"
#include "Engine/Core/DetMath.h"
#include "Engine/Core/Hash.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <format>
#include <iterator>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <string>
#include <utility>

// Foliage placement (FoliagePlacement.h; Docs/Decisions/0068-m49-scatter.md decision 3C). Every value is computed in double
// with IEEE-exact operations, sqrt and DetMath, and every random draw is a field of a seeded XXH64, so the bytes a stroke
// writes are the same in every configuration.

namespace Engine {

	namespace Utils {

		// The hashes' seeds, one per draw, so the jitter, the keep test, the yaw and scale, Place's draws and Erase's draw
		// never correlate.
		constexpr uint64_t FoliageGridSeed = 0x466f6c4772696431ull;  // "FolGrid1"
		constexpr uint64_t FoliageShapeSeed = 0x466f6c5368617031ull; // "FolShap1"
		constexpr uint64_t FoliagePlaceSeed = 0x466f6c506c616331ull; // "FolPlac1"
		constexpr uint64_t FoliageEraseSeed = 0x466f6c4572617331ull; // "FolEras1"
		// A 24-bit draw's scale and a 16-bit draw's.
		constexpr double Draw24 = 16777216.0;
		constexpr double Draw16 = 65536.0;
		constexpr uint64_t Mask24 = 0xffffffull;
		constexpr double DegreesToRadians = std::numbers::pi / 180.0;
		// How far Snap lets an instance's up axis stray from its lean direction before it re-tilts it: past the int16 rotation's
		// rounding (about 1e-4), so snapping an unchanged surface rewrites no byte.
		constexpr double SnapTiltTolerance = 1.0e-3;
		constexpr size_t SplatChannels = 4;

		// A local point's grid cell index along one axis: floor(coordinate / spacing).
		[[nodiscard]] static int64_t GetGridIndex(double coordinate, double spacing)
		{
			return static_cast<int64_t>(std::floor(coordinate / spacing));
		}

		// XXH64 of the little-endian words of `words` with `seed`.
		template<size_t N>
		[[nodiscard]] static uint64_t HashWords(const std::array<uint32_t, N>& words, uint64_t seed)
		{
			std::array<std::byte, N * sizeof(uint32_t)> bytes{};
			for (size_t index = 0; index < N; ++index)
			{
				for (size_t shift = 0; shift < sizeof(uint32_t); ++shift)
					bytes[index * sizeof(uint32_t) + shift] = static_cast<std::byte>((words[index] >> (8 * shift)) & 0xffu);
			}
			return XXH64(bytes, seed);
		}

		// The hash of grid cell (i, j) of layer `layerIndex` under `seed`.
		[[nodiscard]] static uint64_t HashGridCell(uint32_t seed, uint32_t layerIndex, int64_t i, int64_t j, uint64_t hashSeed)
		{
			return HashWords(std::array<uint32_t, 4>{ seed, layerIndex, static_cast<uint32_t>(i), static_cast<uint32_t>(j) }, hashSeed);
		}

		// An instance's own hash: of its 24 bytes as the payload writes them.
		[[nodiscard]] static uint64_t HashInstance(const FoliageInstance& instance)
		{
			const auto pack = [](int16_t low, int16_t high)
			{
				return static_cast<uint32_t>(static_cast<uint16_t>(low)) | (static_cast<uint32_t>(static_cast<uint16_t>(high)) << 16);
			};
			return HashWords(std::array<uint32_t, 6>{ std::bit_cast<uint32_t>(instance.Position.x), std::bit_cast<uint32_t>(instance.Position.y),
								 std::bit_cast<uint32_t>(instance.Position.z), pack(instance.Rotation[0], instance.Rotation[1]),
								 pack(instance.Rotation[2], instance.Rotation[3]), std::bit_cast<uint32_t>(instance.Scale) },
				FoliageEraseSeed);
		}

		// Hamilton's product left x right, (w, x, y, z), written out so every configuration evaluates the same operations.
		[[nodiscard]] static glm::dquat Multiply(const glm::dquat& left, const glm::dquat& right)
		{
			const double w = left.w * right.w - left.x * right.x - left.y * right.y - left.z * right.z;
			const double x = left.w * right.x + left.x * right.w + left.y * right.z - left.z * right.y;
			const double y = left.w * right.y - left.x * right.z + left.y * right.w + left.z * right.x;
			const double z = left.w * right.z + left.x * right.y - left.y * right.x + left.z * right.w;
			return glm::dquat(w, x, y, z);
		}

		// The rotation of the up axis (0, 1, 0) by `rotation`: its second column.
		[[nodiscard]] static glm::dvec3 RotateUp(const glm::dquat& q)
		{
			return glm::dvec3(2.0 * (q.x * q.y - q.w * q.z), 1.0 - 2.0 * (q.x * q.x + q.z * q.z), 2.0 * (q.y * q.z + q.w * q.x));
		}

		// The shortest arc turning the up axis onto the unit direction `direction` (never straight down for a terrain's normal):
		// normalize(1 + up . d, up x d).
		[[nodiscard]] static glm::dquat GetTilt(const glm::dvec3& direction)
		{
			const double w = 1.0 + direction.y;
			const double x = direction.z;
			const double z = -direction.x;
			const double length = std::sqrt(w * w + x * x + z * z);
			if (!(length > 0.0))
				return glm::dquat(1.0, 0.0, 0.0, 0.0);
			return glm::dquat(w / length, x / length, 0.0, z / length);
		}

		// The direction the up axis leans to: normalize(up + align (normal - up)).
		[[nodiscard]] static glm::dvec3 GetLeanDirection(glm::vec3 normal, float align)
		{
			const double a = static_cast<double>(align);
			const glm::dvec3 n(normal);
			const glm::dvec3 lean(a * n.x, 1.0 + a * (n.y - 1.0), a * n.z);
			const double length = std::sqrt(lean.x * lean.x + lean.y * lean.y + lean.z * lean.z);
			if (!(length > 0.0))
				return glm::dvec3(0.0, 1.0, 0.0);
			return lean / length;
		}

		// The yaw by `turn` of a full turn (in [0, 1)).
		[[nodiscard]] static glm::dquat GetYaw(double turn)
		{
			const SinCosResult<double> half = DetMath::SinCos(turn * std::numbers::pi);
			return glm::dquat(half.Cos, 0.0, half.Sin, 0.0);
		}

		// An instance at `local` on `sample`: its base, its rotation tilt x yaw by `yawDraw` and its scale by `scaleDraw` (both
		// in [0, 1)).
		[[nodiscard]] static FoliageInstance MakeInstance(const FoliageLayer& layer, glm::vec2 local, const FoliageTerrainSample& sample, double yawDraw,
			double scaleDraw)
		{
			const glm::dquat yaw = layer.RandomYaw ? GetYaw(2.0 * yawDraw) : glm::dquat(1.0, 0.0, 0.0, 0.0);
			const glm::dquat tilt = GetTilt(GetLeanDirection(sample.Normal, layer.AlignToNormal));
			const double minScale = static_cast<double>(layer.MinScale);
			const double scale = minScale + scaleDraw * (static_cast<double>(layer.MaxScale) - minScale);
			FoliageInstance instance;
			instance.Position = glm::vec3(local.x, static_cast<float>(static_cast<double>(sample.Height) - static_cast<double>(layer.SinkDepth)), local.y);
			instance.Rotation = EncodeFoliageRotation(Multiply(tilt, yaw));
			instance.Scale = std::clamp(static_cast<float>(scale), 0.001f, MaxFoliageScale);
			return instance;
		}

		// One texel channel of a splat map, over 255, its coordinates clamped to the map.
		[[nodiscard]] static double GetSplatChannel(const TerrainSplatImage& map, int64_t x, int64_t y, size_t channel)
		{
			const int64_t clampedX = std::clamp<int64_t>(x, 0, static_cast<int64_t>(map.Width) - 1);
			const int64_t clampedY = std::clamp<int64_t>(y, 0, static_cast<int64_t>(map.Height) - 1);
			const size_t offset = (static_cast<size_t>(clampedX) + static_cast<size_t>(map.Width) * static_cast<size_t>(clampedY)) * SplatChannels + channel;
			return static_cast<double>(map.Texels[offset]) / 255.0;
		}

		// Whether (x, z) lies inside the dab at `centre` of `radius`.
		[[nodiscard]] static bool IsInsideDab(glm::vec2 centre, double radius, double x, double z)
		{
			const double dx = x - static_cast<double>(centre.x);
			const double dz = z - static_cast<double>(centre.y);
			return dx * dx + dz * dz <= radius * radius;
		}

		// The dabs of a stroke by square bucket of twice its radius, so a point is tested against the dabs near it alone: a dab
		// that reaches a point lies in one of the at most 2 x 2 buckets the point's own square of the radius meets. A dab
		// farther than MaxFoliageCoordinate plus the radius from the origin on an axis reaches no instance (ValidateFoliageData
		// bounds them), and is left out, so every bucket index stays far inside int64's range. Identical dabs count once.
		struct DabIndex
		{
			double Radius = 0.0;
			double Bucket = 1.0;
			std::map<std::pair<int64_t, int64_t>, std::vector<glm::vec2>> Buckets{};
		};

		[[nodiscard]] static DabIndex MakeDabIndex(const FoliageStroke& stroke)
		{
			DabIndex index;
			index.Radius = static_cast<double>(stroke.Radius);
			// A radius outside the stroke's range (EditFoliage refuses one) reaches nothing: below MinFoliageBrushRadius, a
			// bucket index of a far instance would pass int64's range (the W49.2 CPU review's finding 7).
			if (!(index.Radius >= static_cast<double>(MinFoliageBrushRadius) && index.Radius <= static_cast<double>(MaxFoliageCoordinate)))
				return index;
			index.Bucket = 2.0 * index.Radius;
			const double reach = static_cast<double>(MaxFoliageCoordinate) + index.Radius;
			for (const glm::vec2 point : stroke.Points)
			{
				if (!(std::abs(static_cast<double>(point.x)) <= reach && std::abs(static_cast<double>(point.y)) <= reach))
					continue;
				const std::pair key(static_cast<int64_t>(std::floor(static_cast<double>(point.x) / index.Bucket)),
					static_cast<int64_t>(std::floor(static_cast<double>(point.y) / index.Bucket)));
				index.Buckets[key].push_back(point);
			}
			for (auto& [key, points] : index.Buckets)
			{
				static_cast<void>(key);
				std::ranges::sort(points, [](glm::vec2 a, glm::vec2 b)
				{
					return std::pair(a.x, a.y) < std::pair(b.x, b.y);
				});
				const auto [first, last] = std::ranges::unique(points);
				points.erase(first, last);
			}
			return index;
		}

		// Whether an instance's base (x, z), within MaxFoliageCoordinate, lies inside a dab of `index`; `tests` counts the
		// distance tests made.
		[[nodiscard]] static bool IsInsideDabs(const DabIndex& index, double x, double z, uint64_t& tests)
		{
			if (index.Buckets.empty())
				return false;
			const int64_t firstX = static_cast<int64_t>(std::floor((x - index.Radius) / index.Bucket));
			const int64_t lastX = static_cast<int64_t>(std::floor((x + index.Radius) / index.Bucket));
			const int64_t firstZ = static_cast<int64_t>(std::floor((z - index.Radius) / index.Bucket));
			const int64_t lastZ = static_cast<int64_t>(std::floor((z + index.Radius) / index.Bucket));
			for (int64_t bucketZ = firstZ; bucketZ <= lastZ; ++bucketZ)
			{
				for (int64_t bucketX = firstX; bucketX <= lastX; ++bucketX)
				{
					const auto found = index.Buckets.find({ bucketX, bucketZ });
					if (found == index.Buckets.end())
						continue;
					for (const glm::vec2 centre : found->second)
					{
						++tests;
						if (IsInsideDab(centre, index.Radius, x, z))
							return true;
					}
				}
			}
			return false;
		}

		// The grid cells under one dab's square, clamped to the grid; nullopt for a square wholly off it. The floors stay in
		// double until they are clamped, so a far-off finite point never converts out of int64's range.
		struct DabCells
		{
			glm::vec2 Centre{ 0.0f };
			int64_t FirstI = 0;
			int64_t LastI = -1;
			int64_t FirstJ = 0;
			int64_t LastJ = -1;
		};

		[[nodiscard]] static std::optional<DabCells> GetDabCells(glm::vec2 centre, double radius, double spacing, int64_t countX, int64_t countZ)
		{
			const auto axis = [radius, spacing](double coordinate, int64_t count) -> std::optional<std::pair<int64_t, int64_t>>
			{
				const double first = std::max(std::floor((coordinate - radius) / spacing), 0.0);
				const double last = std::min(std::floor((coordinate + radius) / spacing), static_cast<double>(count - 1));
				if (!(first <= last))
					return std::nullopt;
				return std::pair(static_cast<int64_t>(first), static_cast<int64_t>(last));
			};
			const std::optional<std::pair<int64_t, int64_t>> alongX = axis(static_cast<double>(centre.x), countX);
			const std::optional<std::pair<int64_t, int64_t>> alongZ = axis(static_cast<double>(centre.y), countZ);
			if (!alongX.has_value() || !alongZ.has_value())
				return std::nullopt;
			return DabCells{ .Centre = centre, .FirstI = alongX->first, .LastI = alongX->second, .FirstJ = alongZ->first, .LastJ = alongZ->second };
		}

		// The grid's extent along one axis: ceil(size / spacing) cells.
		[[nodiscard]] static int64_t GetGridCount(float size, float spacing)
		{
			return static_cast<int64_t>(std::ceil(static_cast<double>(size) / static_cast<double>(spacing)));
		}

		// Grid cell (i, j)'s kept candidate, or nullopt (outside the dab of `radius` at `*dab` when one is given, off the terrain, or
		// not kept at density x Strength).
		[[nodiscard]] static std::optional<FoliageInstance> MakeGridCandidate(const FoliageLayer& layer, uint32_t layerIndex, const FoliageTerrainInputs& terrain,
			double strength, int64_t i, int64_t j, const glm::vec2* dab, double radius)
		{
			const double spacing = static_cast<double>(layer.Spacing);
			const uint64_t grid = HashGridCell(layer.Seed, layerIndex, i, j, FoliageGridSeed);
			const double u = static_cast<double>(grid & Mask24) / Draw24;
			const double v = static_cast<double>((grid >> 24) & Mask24) / Draw24;
			const double keep = static_cast<double>(grid >> 48) / Draw16;
			const double x = (static_cast<double>(i) + u) * spacing;
			const double z = (static_cast<double>(j) + v) * spacing;
			if (dab != nullptr && !IsInsideDab(*dab, radius, x, z))
				return std::nullopt;
			const glm::vec2 local(static_cast<float>(x), static_cast<float>(z));
			const std::optional<FoliageTerrainSample> sample = SampleFoliageTerrain(terrain, local);
			if (!sample.has_value())
				return std::nullopt;
			if (!(keep < GetFoliageDensity(layer, *sample) * strength))
				return std::nullopt;
			const uint64_t shape = HashGridCell(layer.Seed, layerIndex, i, j, FoliageShapeSeed);
			return MakeInstance(layer, local, *sample, static_cast<double>(shape & Mask24) / Draw24, static_cast<double>((shape >> 24) & Mask24) / Draw24);
		}

		[[nodiscard]] static Error MakeCandidateLimitError(uint64_t candidates)
		{
			return Error(ErrorCode::InvalidArgument,
				std::format("the stroke visits {} grid cells, more than the {} one stroke may visit", candidates, MaxFoliageStrokeCandidates))
				.WithHint("raise the layer's Spacing, or paint the terrain in smaller strokes");
		}

		[[nodiscard]] static Error MakeDabTestLimitError()
		{
			return Error(ErrorCode::InvalidArgument,
				std::format("the stroke's dabs overlap the layer's instances more than the {} tests one stroke may make", MaxFoliageStrokeCandidates))
				.WithHint("use fewer, wider dabs, or erase and snap in smaller strokes");
		}

		// The refusal of a stroke whose layer would pass `maxInstances` (EditFoliage's limit, checked as candidates are made).
		[[nodiscard]] static Error MakeInstanceLimitError(uint32_t layerIndex, size_t maxInstances)
		{
			return Error(ErrorCode::InvalidArgument,
				std::format("the stroke would leave layer {} with more than the {} instances it may hold beside the other layers ({} in one asset)", layerIndex,
					maxInstances, MaxFoliageInstances))
				.WithHint("raise the layer's Spacing, lower its LayerDensities, or split the scatter over several terrains");
		}

		// The instances of `from` that `in` lacks (both canonical, compared by value).
		[[nodiscard]] static uint32_t CountMissing(const std::vector<FoliageInstance>& from, const std::vector<FoliageInstance>& in)
		{
			std::vector<FoliageInstance> difference;
			std::ranges::set_difference(from, in, std::back_inserter(difference), &IsFoliageInstanceBefore);
			return static_cast<uint32_t>(difference.size());
		}

		[[nodiscard]] static Result<std::vector<FoliageInstance>> Fill(const FoliageLayer& layer, uint32_t layerIndex, const FoliageTerrainInputs& terrain,
			double strength, size_t maxInstances)
		{
			const int64_t countX = GetGridCount(terrain.Extent.Size.x, layer.Spacing);
			const int64_t countZ = GetGridCount(terrain.Extent.Size.y, layer.Spacing);
			const uint64_t candidates = static_cast<uint64_t>(countX) * static_cast<uint64_t>(countZ);
			if (candidates > MaxFoliageStrokeCandidates)
				return std::unexpected(MakeCandidateLimitError(candidates));
			std::vector<FoliageInstance> filled;
			for (int64_t j = 0; j < countZ; ++j)
			{
				for (int64_t i = 0; i < countX; ++i)
				{
					const std::optional<FoliageInstance> candidate = MakeGridCandidate(layer, layerIndex, terrain, strength, i, j, nullptr, 0.0);
					if (!candidate.has_value())
						continue;
					if (filled.size() >= maxInstances)
						return std::unexpected(MakeInstanceLimitError(layerIndex, maxInstances));
					filled.push_back(*candidate);
				}
			}
			return filled;
		}

		[[nodiscard]] static Status Paint(std::vector<FoliageInstance>& instances, const FoliageLayer& layer, const FoliageTerrainInputs& terrain,
			const FoliageStroke& stroke, size_t maxInstances)
		{
			const double spacing = static_cast<double>(layer.Spacing);
			const double radius = static_cast<double>(stroke.Radius);
			const int64_t countX = GetGridCount(terrain.Extent.Size.x, layer.Spacing);
			const int64_t countZ = GetGridCount(terrain.Extent.Size.y, layer.Spacing);
			// The grid cells under each dab's square (a dab wholly off the terrain has none), bounded before any is visited.
			std::vector<DabCells> ranges;
			ranges.reserve(stroke.Points.size());
			uint64_t visited = 0;
			for (const glm::vec2 point : stroke.Points)
			{
				const std::optional<DabCells> range = GetDabCells(point, radius, spacing, countX, countZ);
				if (!range.has_value())
					continue;
				visited += static_cast<uint64_t>(range->LastI - range->FirstI + 1) * static_cast<uint64_t>(range->LastJ - range->FirstJ + 1);
				if (visited > MaxFoliageStrokeCandidates)
					return std::unexpected(MakeCandidateLimitError(visited));
				ranges.push_back(*range);
			}
			// A grid cell is occupied when an instance's base, as stored, lies in it: the layer's instances and those this stroke
			// adds. A candidate is tested by its own stored base, so a candidate that rounds into the next cell is found there
			// again by a later stroke, and painting twice adds nothing. Each dab's cells are visited in (j, i) order, each
			// candidate tested against that dab alone (one inside another dab is inside that dab's square, so that dab's visit
			// finds it); a cell under several dabs gives the same candidate each time, which the first visit that keeps it adds.
			const auto cellOf = [spacing](const FoliageInstance& instance)
			{
				return std::pair(GetGridIndex(static_cast<double>(instance.Position.z), spacing), GetGridIndex(static_cast<double>(instance.Position.x), spacing));
			};
			std::set<std::pair<int64_t, int64_t>> occupied;
			for (const FoliageInstance& instance : instances)
				occupied.insert(cellOf(instance));
			const double strength = static_cast<double>(stroke.Strength);
			std::vector<FoliageInstance> painted = instances;
			for (const DabCells& range : ranges)
			{
				for (int64_t j = range.FirstJ; j <= range.LastJ; ++j)
				{
					for (int64_t i = range.FirstI; i <= range.LastI; ++i)
					{
						const std::optional<FoliageInstance> candidate = MakeGridCandidate(layer, stroke.Layer, terrain, strength, i, j, &range.Centre, radius);
						if (!candidate.has_value() || !occupied.insert(cellOf(*candidate)).second)
							continue;
						if (painted.size() >= maxInstances)
							return std::unexpected(MakeInstanceLimitError(stroke.Layer, maxInstances));
						painted.push_back(*candidate);
					}
				}
			}
			instances = std::move(painted);
			return {};
		}

		[[nodiscard]] static Status Place(std::vector<FoliageInstance>& instances, const FoliageLayer& layer, const FoliageTerrainInputs& terrain,
			const FoliageStroke& stroke, size_t maxInstances)
		{
			std::vector<FoliageInstance> placed = instances;
			for (size_t index = 0; index < stroke.Points.size(); ++index)
			{
				const glm::vec2 point = stroke.Points[index];
				const std::optional<FoliageTerrainSample> sample = SampleFoliageTerrain(terrain, point);
				if (!sample.has_value())
				{
					ErrorLocation location;
					location.JsonPointer = std::format("/points/{}", index);
					return std::unexpected(Error(ErrorCode::InvalidArgument,
						std::format("point {} of the stroke, ({}, {}) in the terrain's local XZ plane, is off its {} x {} m surface", index, point.x, point.y,
							terrain.Extent.Size.x, terrain.Extent.Size.y))
							.WithLocation(std::move(location))
							.WithHint("place instances on the terrain"));
				}
				const uint64_t hash = HashWords(std::array<uint32_t, 4>{ layer.Seed, stroke.Layer, std::bit_cast<uint32_t>(point.x), std::bit_cast<uint32_t>(point.y) },
					FoliagePlaceSeed);
				if (placed.size() >= maxInstances)
					return std::unexpected(MakeInstanceLimitError(stroke.Layer, maxInstances));
				placed.push_back(MakeInstance(layer, point, *sample, static_cast<double>(hash & Mask24) / Draw24, static_cast<double>((hash >> 24) & Mask24) / Draw24));
			}
			instances = std::move(placed);
			return {};
		}

		// Which of `instances` lie inside a dab of `stroke` (none for a stroke without points), at most MaxFoliageStrokeCandidates
		// dab tests.
		[[nodiscard]] static Result<std::vector<bool>> FindInsideDabs(const std::vector<FoliageInstance>& instances, const FoliageStroke& stroke)
		{
			std::vector<bool> inside(instances.size(), false);
			if (stroke.Points.empty())
				return inside;
			const DabIndex dabs = MakeDabIndex(stroke);
			uint64_t tests = 0;
			for (size_t index = 0; index < instances.size(); ++index)
			{
				inside[index] = IsInsideDabs(dabs, static_cast<double>(instances[index].Position.x), static_cast<double>(instances[index].Position.z), tests);
				if (tests > MaxFoliageStrokeCandidates)
					return std::unexpected(MakeDabTestLimitError());
			}
			return inside;
		}

		[[nodiscard]] static Status Erase(std::vector<FoliageInstance>& instances, const FoliageStroke& stroke)
		{
			ENGINE_TRY_ASSIGN(const std::vector<bool> inside, FindInsideDabs(instances, stroke));
			const double strength = static_cast<double>(stroke.Strength);
			std::vector<FoliageInstance> kept;
			kept.reserve(instances.size());
			for (size_t index = 0; index < instances.size(); ++index)
			{
				const double draw = static_cast<double>((HashInstance(instances[index]) >> 40) & Mask24) / Draw24;
				if (!inside[index] || !(draw < strength))
					kept.push_back(instances[index]);
			}
			instances = std::move(kept);
			return {};
		}

		[[nodiscard]] static Result<uint32_t> Snap(std::vector<FoliageInstance>& instances, const FoliageLayer& layer, const FoliageTerrainInputs& terrain,
			const FoliageStroke& stroke)
		{
			// Without points, every instance.
			ENGINE_TRY_ASSIGN(const std::vector<bool> inside, FindInsideDabs(instances, stroke));
			uint32_t moved = 0;
			for (size_t index = 0; index < instances.size(); ++index)
			{
				if (!stroke.Points.empty() && !inside[index])
					continue;
				FoliageInstance& instance = instances[index];
				const glm::vec2 local(instance.Position.x, instance.Position.z);
				const std::optional<FoliageTerrainSample> sample = SampleFoliageTerrain(terrain, local);
				if (!sample.has_value())
					continue;
				FoliageInstance snapped = instance;
				snapped.Position.y = static_cast<float>(static_cast<double>(sample->Height) - static_cast<double>(layer.SinkDepth));
				// Re-tilted only when its up axis strays from the lean the surface now gives, keeping its yaw: its rotation with
				// the tilt of its own up axis taken off.
				const glm::dquat rotation = DecodeFoliageRotation(instance.Rotation);
				const glm::dvec3 up = RotateUp(rotation);
				const glm::dvec3 lean = GetLeanDirection(sample->Normal, layer.AlignToNormal);
				const glm::dvec3 stray = up - lean;
				if (std::sqrt(stray.x * stray.x + stray.y * stray.y + stray.z * stray.z) > SnapTiltTolerance)
				{
					const glm::dquat oldTilt = GetTilt(up);
					const glm::dquat yaw = Multiply(glm::dquat(oldTilt.w, -oldTilt.x, -oldTilt.y, -oldTilt.z), rotation);
					snapped.Rotation = EncodeFoliageRotation(Multiply(GetTilt(lean), yaw));
				}
				if (!(snapped == instance))
				{
					instance = snapped;
					++moved;
				}
			}
			return moved;
		}

	}

	std::optional<FoliageTerrainSample> SampleFoliageTerrain(const FoliageTerrainInputs& terrain, glm::vec2 local)
	{
		ENGINE_CORE_ASSERT(terrain.Heightfield != nullptr, "SampleFoliageTerrain needs a heightfield");
		const std::optional<float> height = SampleTerrainHeight(*terrain.Heightfield, terrain.Extent, local);
		const std::optional<glm::vec3> normal = SampleTerrainNormal(*terrain.Heightfield, terrain.Extent, local);
		if (!height.has_value() || !normal.has_value())
			return std::nullopt;
		FoliageTerrainSample sample;
		sample.Height = *height;
		sample.Normal = *normal;
		double sum = 0.0;
		for (size_t map = 0; map < terrain.SplatMaps.size(); ++map)
		{
			const TerrainSplatImage& image = terrain.SplatMaps[map];
			if (image.Width == 0 || image.Height == 0 || image.Texels.size() != static_cast<size_t>(image.Width) * image.Height * Utils::SplatChannels)
				continue;
			// Texel (x, y) is centred at ((x + 0.5) Size.x / W, (y + 0.5) Size.y / H).
			const double u = static_cast<double>(local.x) / static_cast<double>(terrain.Extent.Size.x) * static_cast<double>(image.Width) - 0.5;
			const double v = static_cast<double>(local.y) / static_cast<double>(terrain.Extent.Size.y) * static_cast<double>(image.Height) - 0.5;
			const double floorU = std::floor(u);
			const double floorV = std::floor(v);
			const double fu = u - floorU;
			const double fv = v - floorV;
			const int64_t x = static_cast<int64_t>(floorU);
			const int64_t y = static_cast<int64_t>(floorV);
			for (size_t channel = 0; channel < Utils::SplatChannels; ++channel)
			{
				const size_t layer = map * Utils::SplatChannels + channel;
				if (layer >= MaxTerrainLayers || layer >= terrain.LayerCount)
					continue;
				const double top = Utils::GetSplatChannel(image, x, y, channel) * (1.0 - fu) + Utils::GetSplatChannel(image, x + 1, y, channel) * fu;
				const double bottom = Utils::GetSplatChannel(image, x, y + 1, channel) * (1.0 - fu) + Utils::GetSplatChannel(image, x + 1, y + 1, channel) * fu;
				sample.Weights[layer] = top * (1.0 - fv) + bottom * fv;
				sum += sample.Weights[layer];
			}
		}
		if (sum > 0.0)
		{
			for (double& weight : sample.Weights)
				weight /= sum;
		}
		else
		{
			sample.Weights.fill(0.0);
			sample.Weights[0] = 1.0;
		}
		return sample;
	}

	double GetFoliageDensity(const FoliageLayer& layer, const FoliageTerrainSample& sample)
	{
		const double height = static_cast<double>(sample.Height);
		if (height < static_cast<double>(layer.MinHeight) || height > static_cast<double>(layer.MaxHeight))
			return 0.0;
		// The slope's bounds as bounds of the normal's up component: slope <= MaxSlope where up >= cos(MaxSlope).
		const double up = static_cast<double>(sample.Normal.y);
		if (layer.MinSlope > 0.0f && up > DetMath::Cos(static_cast<double>(layer.MinSlope) * Utils::DegreesToRadians))
			return 0.0;
		if (up < DetMath::Cos(static_cast<double>(layer.MaxSlope) * Utils::DegreesToRadians))
			return 0.0;
		double density = 0.0;
		for (size_t index = 0; index < sample.Weights.size() && index < layer.LayerDensities.size(); ++index)
			density += sample.Weights[index] * static_cast<double>(layer.LayerDensities[index]);
		return std::clamp(density, 0.0, 1.0);
	}

	Result<FoliageStrokeCounts> ApplyFoliageStroke(std::vector<FoliageInstance>& instances, const FoliageLayer& layer, const FoliageTerrainInputs& terrain,
		const FoliageStroke& stroke, size_t maxInstances)
	{
		ENGINE_CORE_ASSERT(terrain.Heightfield != nullptr, "ApplyFoliageStroke needs a heightfield");
		const std::vector<FoliageInstance> before = instances;
		FoliageStrokeCounts counts;
		switch (stroke.Tool)
		{
			case FoliageTool::Fill:
			{
				ENGINE_TRY_ASSIGN(instances, Utils::Fill(layer, stroke.Layer, terrain, static_cast<double>(stroke.Strength), maxInstances));
				break;
			}
			case FoliageTool::Paint: ENGINE_TRY(Utils::Paint(instances, layer, terrain, stroke, maxInstances)); break;
			case FoliageTool::Place: ENGINE_TRY(Utils::Place(instances, layer, terrain, stroke, maxInstances)); break;
			case FoliageTool::Erase: ENGINE_TRY(Utils::Erase(instances, stroke)); break;
			case FoliageTool::Snap:
			{
				ENGINE_TRY_ASSIGN(counts.Moved, Utils::Snap(instances, layer, terrain, stroke));
				break;
			}
			case FoliageTool::Clear: instances.clear(); break;
		}
		std::ranges::sort(instances, &IsFoliageInstanceBefore);
		if (stroke.Tool != FoliageTool::Snap)
		{
			counts.Added = Utils::CountMissing(instances, before);
			counts.Removed = Utils::CountMissing(before, instances);
		}
		return counts;
	}

}
