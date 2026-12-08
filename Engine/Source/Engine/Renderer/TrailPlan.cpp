#include "EnginePCH.h"
#include "Engine/Renderer/TrailPlan.h"

#include "Engine/Asset/BuiltinAssets.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

// The trails' plan (TrailPlan.h; M59, Docs/Decisions/0080-m59-decals-and-trails.md decision 3G).

namespace Engine {

	namespace Utils {

		// The clip volume's planes as dot(plane, clip) >= 0 inside (reverse-Z: 0 <= z <= w), as the particles' cull.
		constexpr std::array<glm::vec4, 5> TrailClipPlanes{
			glm::vec4(1.0f, 0.0f, 0.0f, 1.0f),
			glm::vec4(-1.0f, 0.0f, 0.0f, 1.0f),
			glm::vec4(0.0f, 1.0f, 0.0f, 1.0f),
			glm::vec4(0.0f, -1.0f, 0.0f, 1.0f),
			glm::vec4(0.0f, 0.0f, 1.0f, 0.0f),
		};

		static bool IsOutsideClipVolume(const std::array<glm::vec4, 4>& clip)
		{
			return std::ranges::any_of(TrailClipPlanes, [&clip](const glm::vec4& plane)
			{
				return std::ranges::all_of(clip, [&plane](const glm::vec4& point)
				{
					return glm::dot(plane, point) < 0.0f;
				});
			});
		}

		static bool IsFiniteVector(const glm::vec3& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		}

		static bool IsFiniteColor(const glm::vec4& value)
		{
			return std::isfinite(value.r) && std::isfinite(value.g) && std::isfinite(value.b) && std::isfinite(value.a);
		}

		// `value` normalized in double, or nullopt for one of no direction (zero or not finite).
		static bool Normalize(const glm::dvec3& value, glm::dvec3& normalized)
		{
			const double length = std::sqrt(glm::dot(value, value));
			if (!std::isfinite(length) || !(length > 0.0))
				return false;
			normalized = value / length;
			return true;
		}

		struct TrailSegment
		{
			ParticlePassQuad Quad{};
			float Depth = 0.0f; // the middle's view depth (positive in front)
		};

	}

	TrailPlanResult AppendTrailQuads(std::span<const TrailItem> trails, std::span<const TrailPointItem> points, const glm::mat4& view,
		const glm::mat4& viewProjection, uint32_t cameraLayers, ParticlePassPlan& plan)
	{
		TrailPlanResult result;
		// The camera's position and, for an orthographic projection (a clip w that does not vary with the point), its forward.
		const glm::dmat4 cameraWorld = glm::inverse(glm::dmat4(view));
		const glm::dvec3 cameraPosition(cameraWorld[3]);
		const glm::dvec3 cameraForward = -glm::dvec3(cameraWorld[2]);
		const bool orthographic = viewProjection[0][3] == 0.0f && viewProjection[1][3] == 0.0f && viewProjection[2][3] == 0.0f;
		std::vector<Utils::TrailSegment> segments;
		std::vector<std::array<glm::vec3, 2>> edges; // each point's (left, right) corners
		std::vector<uint8_t> edged;
		std::vector<size_t> earlier; // each point's nearest earlier point at another position (itself without one)
		std::vector<size_t> later;   // and nearest later one
		for (const TrailItem& trail : trails)
		{
			if ((trail.LayerMask & cameraLayers) == 0)
				continue;
			if (static_cast<uint64_t>(trail.First) + trail.Count > points.size())
			{
				if (result.Error.has_value())
				{
					result.Error = MakeError(ErrorCode::InvalidArgument, "the trail of entity {} names points [{}, {}) of the {} the snapshot holds", trail.Entity,
						trail.First, static_cast<uint64_t>(trail.First) + trail.Count, points.size());
				}
				continue;
			}
			// The W59.1 review's follow-up (b): a Tile trail needs a TileLength above 0 (a C++ write past the registry's range
			// would give its texture coordinates no number).
			if (trail.Count < 2 || (trail.TextureMode == RenderTrailTextureMode::Tile && !(trail.TileLength > 0.0f)))
				continue;
			const std::span<const TrailPointItem> run = points.subspan(trail.First, trail.Count);
			// Each point's tangent neighbours: the nearest points either side at another position (the W59.3 review), so every
			// point of a run where the entity stood still lays the same edge.
			earlier.assign(run.size(), 0);
			later.assign(run.size(), run.size() - 1);
			for (size_t index = 1; index < run.size(); ++index)
				earlier[index] = run[index - 1].Position != run[index].Position ? index - 1 : earlier[index - 1];
			for (size_t index = run.size() - 1; index-- > 0;)
				later[index] = run[index + 1].Position != run[index].Position ? index + 1 : later[index + 1];
			// Each point's edge; a point whose colour is not finite (a C++ write past the registry's range) lays none, so its
			// segments are skipped (the W59.3 review's follow-up).
			edges.assign(run.size(), {});
			edged.assign(run.size(), 0);
			for (size_t index = 0; index < run.size(); ++index)
			{
				if (!Utils::IsFiniteColor(run[index].Color))
					continue;
				const glm::dvec3 previous(run[earlier[index]].Position);
				const glm::dvec3 next(run[later[index]].Position);
				glm::dvec3 tangent(0.0);
				if (!Utils::Normalize(previous - next, tangent))
					continue;
				const glm::dvec3 point(run[index].Position);
				glm::dvec3 across(0.0);
				const glm::dvec3 facing = trail.Alignment == RenderTrailAlignment::Surface ? glm::cross(glm::dvec3(trail.SurfaceNormal), tangent)
																						   : glm::cross(tangent, orthographic ? cameraForward : point - cameraPosition);
				if (!Utils::Normalize(facing, across))
					continue;
				const glm::dvec3 half = across * (0.5 * static_cast<double>(run[index].Width));
				edges[index] = { glm::vec3(point + half), glm::vec3(point - half) };
				edged[index] = Utils::IsFiniteVector(edges[index][0]) && Utils::IsFiniteVector(edges[index][1]) ? 1 : 0;
			}
			// The texture's v at each point.
			const float length = run.back().Distance;
			const auto along = [&trail, length](const TrailPointItem& point)
			{
				if (trail.TextureMode == RenderTrailTextureMode::Tile)
					return point.Distance / trail.TileLength;
				return length > 0.0f ? point.Distance / length : 0.0f;
			};
			segments.clear();
			for (size_t index = 0; index + 1 < run.size(); ++index)
			{
				if (edged[index] == 0 || edged[index + 1] == 0 || run[index].Position == run[index + 1].Position)
					continue;
				Utils::TrailSegment segment;
				ParticlePassQuad& quad = segment.Quad;
				quad.Corners = { edges[index][0], edges[index][1], edges[index + 1][1], edges[index + 1][0] };
				quad.Color = run[index].Color;
				quad.EndColor = run[index + 1].Color;
				quad.TexCoords = glm::vec4(0.0f, along(run[index]), 1.0f, along(run[index + 1]));
				quad.NextTexCoords = quad.TexCoords;
				quad.PreviousCorners = quad.Corners;
				std::array<glm::vec4, 4> clip{};
				for (size_t corner = 0; corner < quad.Corners.size(); ++corner)
					clip[corner] = viewProjection * glm::vec4(quad.Corners[corner], 1.0f);
				if (Utils::IsOutsideClipVolume(clip))
				{
					++plan.Culled;
					continue;
				}
				const glm::vec3 middle = (run[index].Position + run[index + 1].Position) * 0.5f;
				segment.Depth = -(view * glm::vec4(middle, 1.0f)).z;
				segments.push_back(segment);
			}
			if (segments.empty())
				continue;
			if (trail.Blend == RenderParticleBlend::Alpha)
			{
				std::ranges::stable_sort(segments, [](const Utils::TrailSegment& left, const Utils::TrailSegment& right)
				{
					return left.Depth > right.Depth;
				});
			}
			const auto first = static_cast<uint32_t>(plan.Quads.size());
			for (const Utils::TrailSegment& segment : segments)
				plan.Quads.push_back(segment.Quad);
			plan.Runs.push_back(ParticlePassRun{
				.Texture = trail.Texture.IsValid() ? trail.Texture : BuiltinAssetHandles::WhiteTexture,
				.Blend = trail.Blend,
				.First = first,
				.Count = static_cast<uint32_t>(segments.size()),
				.Entity = trail.Entity,
				.Wrap = trail.TextureMode == RenderTrailTextureMode::Tile,
			});
			result.Segments += static_cast<uint32_t>(segments.size());
		}
		return result;
	}

}
