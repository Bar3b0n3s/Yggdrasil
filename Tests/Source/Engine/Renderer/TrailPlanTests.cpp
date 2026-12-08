#include "TestsPCH.h"

#include "Engine/Renderer/TrailPlan.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Renderer/ParticlePass.h"
#include "Engine/Renderer/RenderSnapshot.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cstdint>
#include <limits>
#include <vector>

// The trails' plan (M59, Docs/Decisions/0080-m59-decals-and-trails.md decision 3G): the segments' quads the Particles pass
// draws after the emitters'.

namespace Engine {

	namespace {

		// A camera at (0, 10, 10) looking at the origin: a 60-degree perspective at 64 x 64.
		struct TrailCamera
		{
			glm::mat4 View = glm::lookAt(glm::vec3(0.0f, 10.0f, 10.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
			glm::mat4 ViewProjection = ComputeReverseZProjection(RenderProjection::Perspective, 60.0f, 10.0f, 0.1f, 100.0f, 64, 64) * View;
		};

		// Points along -X from the head at x = 1: x = 1, 0, -1, each 1 m on.
		std::vector<TrailPointItem> MakePoints(float width = 0.5f)
		{
			return { TrailPointItem{ .Position = glm::vec3(1.0f, 0.0f, 0.0f), .Width = width, .Color = glm::vec4(1.0f, 0.0f, 0.0f, 1.0f), .Distance = 0.0f },
				TrailPointItem{ .Position = glm::vec3(0.0f), .Width = width, .Color = glm::vec4(0.0f, 1.0f, 0.0f, 1.0f), .Distance = 1.0f },
				TrailPointItem{ .Position = glm::vec3(-1.0f, 0.0f, 0.0f), .Width = width, .Color = glm::vec4(0.0f, 0.0f, 1.0f, 0.5f), .Distance = 2.0f } };
		}

	}

	TEST_SUITE("Renderer")
	{
		TEST_CASE("TrailPlan: a Camera trail's segments face the camera and a Surface trail's lie across its normal, joined edge to edge")
		{
			const TrailCamera camera;
			const std::vector<TrailPointItem> points = MakePoints();
			const std::vector<TrailItem> trails = { TrailItem{ .Entity = UUID(1), .First = 0, .Count = 3, .Alignment = RenderTrailAlignment::Surface },
				TrailItem{ .Entity = UUID(2), .First = 0, .Count = 3, .Blend = RenderParticleBlend::Additive, .Alignment = RenderTrailAlignment::Camera } };
			ParticlePassPlan plan;
			plan.Runs.push_back(ParticlePassRun{ .Entity = UUID(9) }); // an emitter's run, which the trails' follow
			const TrailPlanResult result = AppendTrailQuads(trails, points, camera.View, camera.ViewProjection, AllRenderLayers, plan);
			REQUIRE(result.Error.has_value());
			CHECK(result.Segments == 4);
			REQUIRE(plan.Runs.size() == 3);
			REQUIRE(plan.Quads.size() == 4);
			const ParticlePassRun& surface = plan.Runs[1];
			CHECK(surface.Entity == UUID(1));
			CHECK(surface.Texture == BuiltinAssetHandles::WhiteTexture);
			CHECK(surface.Blend == RenderParticleBlend::Alpha);
			CHECK(surface.Count == 2);
			// Surface (normal +Y): every corner lies in the plane y = 0, half the width either side across the trail (along Z).
			for (uint32_t index = surface.First; index < surface.First + surface.Count; ++index)
			{
				for (const glm::vec3& corner : plan.Quads[index].Corners)
				{
					CHECK(corner.y == 0.0f);
					CHECK(glm::abs(corner.z) == doctest::Approx(0.25));
				}
				CHECK(plan.Quads[index].PreviousCorners == plan.Quads[index].Corners);
			}
			// Camera: each edge is across the view direction, so perpendicular to the view vector to its point.
			const ParticlePassRun& facing = plan.Runs[2];
			CHECK(facing.Entity == UUID(2));
			CHECK(facing.Blend == RenderParticleBlend::Additive);
			REQUIRE(facing.Count == 2);
			const ParticlePassQuad& head = plan.Quads[facing.First];
			const ParticlePassQuad& tail = plan.Quads[facing.First + 1];
			const glm::vec3 eye(0.0f, 10.0f, 10.0f);
			const glm::vec3 edge = head.Corners[0] - head.Corners[1];
			CHECK(glm::length(edge) == doctest::Approx(0.5));
			CHECK(glm::dot(edge, glm::vec3(1.0f, 0.0f, 0.0f) - eye) == doctest::Approx(0.0).epsilon(1e-5));
			CHECK(glm::dot(edge, glm::vec3(1.0f, 0.0f, 0.0f)) == doctest::Approx(0.0).epsilon(1e-5));
			// An orthographic camera (the w row of its view-projection constant: the W59.1 review's finding 9) lays each edge
			// across its forward, not across the view vector to its point: a trail along Z at x = 3, off the view's centre, takes
			// edges along X, where a perspective view's would lean toward the camera.
			{
				const glm::mat4 orthographic = ComputeReverseZProjection(RenderProjection::Orthographic, 60.0f, 10.0f, 0.1f, 100.0f, 64, 64) * camera.View;
				const std::vector<TrailPointItem> along = { TrailPointItem{ .Position = glm::vec3(3.0f, 0.0f, 1.0f), .Width = 0.5f, .Color = glm::vec4(1.0f) },
					TrailPointItem{ .Position = glm::vec3(3.0f, 0.0f, 0.0f), .Width = 0.5f, .Color = glm::vec4(1.0f), .Distance = 1.0f },
					TrailPointItem{ .Position = glm::vec3(3.0f, 0.0f, -1.0f), .Width = 0.5f, .Color = glm::vec4(1.0f), .Distance = 2.0f } };
				const std::vector<TrailItem> facingTrails = { TrailItem{ .Entity = UUID(3), .First = 0, .Count = 3, .Alignment = RenderTrailAlignment::Camera } };
				ParticlePassPlan flat;
				const TrailPlanResult laid = AppendTrailQuads(facingTrails, along, camera.View, orthographic, AllRenderLayers, flat);
				REQUIRE(laid.Error.has_value());
				REQUIRE(flat.Quads.size() == 2);
				const glm::vec3 forward = glm::normalize(glm::vec3(0.0f) - eye);
				for (const ParticlePassQuad& quad : flat.Quads)
				{
					const glm::vec3 across = quad.Corners[0] - quad.Corners[1];
					CHECK(glm::length(across) == doctest::Approx(0.5));
					CHECK(glm::dot(across, forward) == doctest::Approx(0.0).epsilon(1e-5));
					CHECK(across.y == doctest::Approx(0.0).epsilon(1e-5));
				}
			}
			// Additive keeps segment order; adjacent segments share their edge's corners exactly.
			CHECK(head.Corners[3] == tail.Corners[0]);
			CHECK(head.Corners[2] == tail.Corners[1]);
			// The head end's colour at the top, the tail end's at the bottom.
			CHECK(head.Color == points[0].Color);
			CHECK(head.EndColor == points[1].Color);
			CHECK(tail.Color == points[1].Color);
			CHECK(tail.EndColor == points[2].Color);

			// A trail the camera's layers miss, one point, coincident points or a range past the points draw nothing.
			ParticlePassPlan none;
			std::vector<TrailPointItem> still = MakePoints();
			still[1].Position = still[0].Position;
			still[2].Position = still[0].Position;
			const std::vector<TrailItem> skipped = { TrailItem{ .First = 0, .Count = 3, .LayerMask = 2u }, TrailItem{ .First = 0, .Count = 1 } };
			CHECK(AppendTrailQuads(skipped, points, camera.View, camera.ViewProjection, 1u, none).Segments == 0);
			CHECK(AppendTrailQuads(std::vector<TrailItem>{ TrailItem{ .First = 0, .Count = 3 } }, still, camera.View, camera.ViewProjection, 1u, none).Segments == 0);
			const TrailPlanResult outside = AppendTrailQuads(std::vector<TrailItem>{ TrailItem{ .First = 2, .Count = 3 } }, points, camera.View, camera.ViewProjection, 1u, none);
			CHECK_FALSE(outside.Error.has_value());
			CHECK(none.Quads.empty());
			CHECK(none.Runs.empty());

			// The W59.3 review: where the entity stood still at a turn (a run of coincident points) every point of the run lays
			// the same edge, from the nearest points either side at another position, so the segments either side of the run
			// share their corners (an Additive Surface trail keeps the segment order).
			const std::vector<TrailPointItem> turn = {
				TrailPointItem{ .Position = glm::vec3(1.0f, 0.0f, 0.0f), .Width = 0.5f, .Distance = 0.0f },
				TrailPointItem{ .Position = glm::vec3(0.0f), .Width = 0.5f, .Distance = 1.0f },
				TrailPointItem{ .Position = glm::vec3(0.0f), .Width = 0.5f, .Distance = 1.0f },
				TrailPointItem{ .Position = glm::vec3(0.0f, 0.0f, 1.0f), .Width = 0.5f, .Distance = 2.0f }
			};
			ParticlePassPlan turned;
			const std::vector<TrailItem> turning = {
				TrailItem{ .First = 0, .Count = 4, .Blend = RenderParticleBlend::Additive, .Alignment = RenderTrailAlignment::Surface }
			};
			REQUIRE(AppendTrailQuads(turning, turn, camera.View, camera.ViewProjection, AllRenderLayers, turned).Segments == 2);
			CHECK(turned.Quads[0].Corners[3] == turned.Quads[1].Corners[0]);
			CHECK(turned.Quads[0].Corners[2] == turned.Quads[1].Corners[1]);

			// The W59.3 review's follow-up: a point whose colour is not finite (a C++ write past the registry's range) lays no
			// edge, so neither segment that meets it draws.
			std::vector<TrailPointItem> unlit = MakePoints();
			unlit[1].Color.g = std::numeric_limits<float>::quiet_NaN();
			ParticlePassPlan poisoned;
			const std::vector<TrailItem> plain = { TrailItem{ .First = 0, .Count = 3 } };
			CHECK(AppendTrailQuads(plain, unlit, camera.View, camera.ViewProjection, AllRenderLayers, poisoned).Segments == 0);
			CHECK(poisoned.Quads.empty());
		}

		TEST_CASE("TrailPlan: a trail's texture stretches over its length or tiles every TileLength, and its Alpha segments draw back to front")
		{
			const TrailCamera camera;
			const std::vector<TrailPointItem> points = MakePoints();
			ParticlePassPlan plan;
			const std::vector<TrailItem> trails = { TrailItem{ .First = 0, .Count = 3, .Texture = AssetHandle(0x7e), .TextureMode = RenderTrailTextureMode::Stretch },
				TrailItem{ .First = 0, .Count = 3, .TextureMode = RenderTrailTextureMode::Tile, .TileLength = 0.5f } };
			REQUIRE(AppendTrailQuads(trails, points, camera.View, camera.ViewProjection, AllRenderLayers, plan).Segments == 4);
			REQUIRE(plan.Runs.size() == 2);
			CHECK(plan.Runs[0].Texture == AssetHandle(0x7e));
			// Stretch: v from 0 at the head to 1 at the tail, u across. The camera's right axis is X, so the two segments' middles
			// (x = 0.5 and -0.5) lie at one view depth and the Alpha order keeps the segment order.
			const ParticlePassQuad& first = plan.Quads[plan.Runs[0].First];
			CHECK(first.TexCoords == glm::vec4(0.0f, 0.0f, 1.0f, 0.5f));
			CHECK(first.NextTexCoords == first.TexCoords);
			CHECK(plan.Quads[plan.Runs[0].First + 1].TexCoords == glm::vec4(0.0f, 0.5f, 1.0f, 1.0f));
			// Tile every 0.5 m: v is the distance over 0.5, and its run wraps v (the W59.3 review); a Stretch run does not.
			CHECK_FALSE(plan.Runs[0].Wrap);
			CHECK(plan.Runs[1].Wrap);
			CHECK(plan.Quads[plan.Runs[1].First].TexCoords == glm::vec4(0.0f, 0.0f, 1.0f, 2.0f));
			CHECK(plan.Quads[plan.Runs[1].First + 1].TexCoords == glm::vec4(0.0f, 2.0f, 1.0f, 4.0f));
			// A Tile trail whose TileLength is not above 0 (a C++ write past the registry's range) draws nothing: its texture
			// coordinates would have no number (the W59.1 review's follow-up (b)).
			ParticlePassPlan untiled;
			const std::vector<TrailItem> zeroTile{ TrailItem{ .First = 0, .Count = 3, .TextureMode = RenderTrailTextureMode::Tile, .TileLength = 0.0f } };
			const TrailPlanResult skipped = AppendTrailQuads(zeroTile, points, camera.View, camera.ViewProjection, AllRenderLayers, untiled);
			CHECK(skipped.Error.has_value());
			CHECK(skipped.Segments == 0);
			CHECK(untiled.Quads.empty());

			// Alpha back to front: a trail running toward the camera draws its far (tail) segment first.
			std::vector<TrailPointItem> toward = MakePoints();
			toward[0].Position = glm::vec3(0.0f, 0.0f, 2.0f);
			toward[1].Position = glm::vec3(0.0f, 0.0f, 0.0f);
			toward[2].Position = glm::vec3(0.0f, 0.0f, -2.0f);
			ParticlePassPlan sorted;
			REQUIRE(AppendTrailQuads(std::vector<TrailItem>{ TrailItem{ .First = 0, .Count = 3 } }, toward, camera.View, camera.ViewProjection, AllRenderLayers, sorted)
						.Segments
				== 2);
			CHECK(sorted.Quads[0].Color == toward[1].Color);
			CHECK(sorted.Quads[1].Color == toward[0].Color);
			// Additive keeps the segment order.
			ParticlePassPlan added;
			REQUIRE(AppendTrailQuads(std::vector<TrailItem>{ TrailItem{ .First = 0, .Count = 3, .Blend = RenderParticleBlend::Additive } }, toward, camera.View,
						camera.ViewProjection, AllRenderLayers, added)
						.Segments
				== 2);
			CHECK(added.Quads[0].Color == toward[0].Color);
		}
	}

}
