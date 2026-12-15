#include "TestsPCH.h"

#include "Engine/Renderer/RenderSnapshot.h"
#include "Support/GlmApprox.h"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <limits>
#include <optional>

namespace Engine {

	TEST_SUITE("Renderer")
	{
		TEST_CASE("ViewProjection: pixel centres use top-left coordinates and exact camera clip intervals")
		{
			for (const auto projection : { RenderProjection::Perspective, RenderProjection::Orthographic })
			{
				CameraData camera;
				camera.ProjectionKind = projection;
				camera.NearClip = 2;
				camera.FarClip = 20;
				camera.ViewportWidth = 5;
				camera.ViewportHeight = 3;
				camera.Projection = ComputeReverseZProjection(projection, 90, 3, 2, 20, 5, 3);
				const auto centre = ComputeViewPixelRayInterval(camera, 2, 1);
				REQUIRE(centre);
				CHECK(centre->Ray.Direction == glm::vec3(0, 0, -1));
				CHECK(centre->MinDistance == (projection == RenderProjection::Perspective ? 2.0f : 0.0f));
				CHECK(centre->MaxDistance == (projection == RenderProjection::Perspective ? 20.0f : 18.0f));
				for (const auto pixel : { glm::uvec2(0, 0), glm::uvec2(4, 2) })
				{
					const auto ray = ComputeViewPixelRayInterval(camera, pixel.x, pixel.y);
					REQUIRE(ray);
					const glm::vec3 nearPoint = ray->Ray.Origin + ray->Ray.Direction * ray->MinDistance;
					const glm::vec3 farPoint = ray->Ray.Origin + ray->Ray.Direction * ray->MaxDistance;
					CHECK(nearPoint.z == doctest::Approx(-2));
					CHECK(farPoint.z == doctest::Approx(-20));
					CHECK((nearPoint.x < 0) == (pixel.x == 0));
					CHECK((nearPoint.y > 0) == (pixel.y == 0));
					if (projection == RenderProjection::Perspective)
						CHECK(ray->MaxDistance > camera.FarClip);
					else
						CHECK(ray->Ray.Direction == centre->Ray.Direction);
					const glm::vec4 clip = camera.Projection * glm::vec4(nearPoint, 1);
					CHECK(clip.x / clip.w == doctest::Approx(2 * (static_cast<float>(pixel.x) + 0.5f) / 5 - 1));
					CHECK(clip.y / clip.w == doctest::Approx(1 - 2 * (static_cast<float>(pixel.y) + 0.5f) / 3));
				}
				camera.Position = { 10, 3, 7 };
				camera.View = glm::lookAt(camera.Position, camera.Position + glm::vec3(1, 0, 0), glm::vec3(0, 1, 0));
				const auto turned = ComputeViewPixelRayInterval(camera, 2, 1);
				REQUIRE(turned);
				CHECK(turned->Ray.Direction == glm::vec3(1, 0, 0));
				// The inverse projection reconstructs a plane from float coefficients; allow its one-ULP rounding.
				CHECK(Test::ApproxEqual(turned->Ray.Origin, camera.Position + (projection == RenderProjection::Perspective ? glm::vec3(0) : glm::vec3(2, 0, 0)), 2.0e-6f));
			}
		}
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3L): Test.GetProjectedPosition's projection. A point
		// on the ray through a pixel's centre projects to that centre at its view depth; nothing the near plane clips projects:
		// not the camera's own position, whose view depth is a rounding residual of either sign for a turned camera, nor a point
		// at half the near distance, nor one behind the camera.
		TEST_CASE("ViewProjection: a render-space point projects to the pixel whose ray holds it, and nothing nearer than the near plane")
		{
			CameraData camera;
			camera.ViewportWidth = 320;
			camera.ViewportHeight = 180;
			camera.NearClip = 0.1f;
			camera.View = glm::lookAt(glm::vec3(1.0f, 2.0f, 5.0f), glm::vec3(0.5f, 1.5f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
			camera.Position = glm::vec3(1.0f, 2.0f, 5.0f);
			camera.Projection = ComputeReverseZProjection(RenderProjection::Perspective, 60.0f, 10.0f, 0.1f, 1000.0f, 320, 180);
			const Result<RenderRay> ray = ComputeViewPixelRay(camera, 200, 40);
			REQUIRE(ray.has_value());
			const glm::vec3 point = ray->Origin + ray->Direction * 7.0f;
			const std::optional<glm::vec3> projected = ProjectRenderSpacePoint(camera, point);
			REQUIRE(projected.has_value());
			CHECK(projected->x == doctest::Approx(200.5f).epsilon(1e-4));
			CHECK(projected->y == doctest::Approx(40.5f).epsilon(1e-4));
			CHECK(projected->z == doctest::Approx(-(camera.View * glm::vec4(point, 1.0f)).z));
			CHECK_FALSE(ProjectRenderSpacePoint(camera, camera.Position).has_value());
			CHECK_FALSE(ProjectRenderSpacePoint(camera, camera.Position - ray->Direction).has_value());

			// Turned cameras at many poses: the eye and the point at half the near distance ahead never project; a point twice
			// the near distance ahead does, at the view's centre.
			for (int pose = 0; pose < 256; ++pose)
			{
				const float yaw = 0.37f * static_cast<float>(pose);
				const float pitch = 0.9f * std::sin(0.61f * static_cast<float>(pose));
				const glm::vec3 eye(1.7f * static_cast<float>(pose) - 200.0f, 3.0f + 0.11f * static_cast<float>(pose), 12.0f - 0.93f * static_cast<float>(pose));
				const glm::vec3 forward(std::cos(pitch) * std::sin(yaw), std::sin(pitch), -std::cos(pitch) * std::cos(yaw));
				camera.Position = eye;
				camera.View = glm::lookAt(eye, eye + forward, glm::vec3(0.0f, 1.0f, 0.0f));
				CAPTURE(pose);
				CHECK_FALSE(ProjectRenderSpacePoint(camera, eye).has_value());
				CHECK_FALSE(ProjectRenderSpacePoint(camera, eye + forward * (camera.NearClip * 0.5f)).has_value());
				const std::optional<glm::vec3> ahead = ProjectRenderSpacePoint(camera, eye + forward * (camera.NearClip * 2.0f));
				REQUIRE(ahead.has_value());
				CHECK(ahead->x == doctest::Approx(160.0f).epsilon(1e-3));
				CHECK(ahead->y == doctest::Approx(90.0f).epsilon(1e-3));
			}
		}

		TEST_CASE("ViewProjection: invalid pixels and nonfinite singular cameras fail")
		{
			CameraData camera;
			camera.Projection = ComputeReverseZProjection(RenderProjection::Perspective, 60, 10, 0.1f, 1000, 1, 1);
			CHECK_FALSE(ComputeViewPixelRay(camera, 1, 0));
			CHECK_FALSE(ComputeViewPixelRay(camera, 0, 1));
			camera.ViewportWidth = 0;
			CHECK_FALSE(ComputeViewPixelRay(camera, 0, 0));
			camera.ViewportWidth = 1;
			camera.NearClip = camera.FarClip;
			CHECK_FALSE(ComputeViewPixelRay(camera, 0, 0));
			camera.NearClip = 0.1f;
			camera.View = glm::mat4(0);
			CHECK_FALSE(ComputeViewPixelRay(camera, 0, 0));
			camera.View = glm::mat4(1);
			camera.Projection[0][0] = std::numeric_limits<float>::quiet_NaN();
			CHECK_FALSE(ComputeViewPixelRay(camera, 0, 0));
		}
		TEST_CASE("ViewProjection: debug palettes have stable discrete colours")
		{
			CHECK(GetOverdrawDebugColor(0) == glm::vec3(0));
			CHECK(GetOverdrawDebugColor(1) == glm::vec3(0, 0, 1));
			CHECK(GetOverdrawDebugColor(2) == glm::vec3(0, 1, 1));
			CHECK(GetOverdrawDebugColor(3) == glm::vec3(0, 1, 0));
			CHECK(GetOverdrawDebugColor(4) == glm::vec3(1, 1, 0));
			CHECK(GetOverdrawDebugColor(5) == glm::vec3(1, 0, 0));
			CHECK(GetOverdrawDebugColor(UINT32_MAX) == glm::vec3(1, 0, 0));
			CHECK(GetShadowCascadeDebugColor(0) == glm::vec3(1, 0, 0));
			CHECK(GetShadowCascadeDebugColor(1) == glm::vec3(0, 1, 0));
			CHECK(GetShadowCascadeDebugColor(2) == glm::vec3(0, 0, 1));
			CHECK(GetShadowCascadeDebugColor(3) == glm::vec3(1, 1, 0));
		}
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3K): a pixel's ray is in its camera's render space;
		// ToWorldRay adds the snapshot's origin in double. At an origin of 0 it is the ray itself, today's world ray, bit for bit;
		// far out, a camera at the render-space pose of a camera at home gives home's direction and home's origin plus the
		// render origin, rounded once.
		TEST_CASE("ViewProjection: a render-space pixel ray plus the origin is today's world ray at home")
		{
			CameraData camera;
			camera.ViewportWidth = 320;
			camera.ViewportHeight = 180;
			camera.NearClip = 0.1f;
			camera.Position = glm::vec3(1.0f, 2.0f, 5.0f);
			camera.View = glm::lookAt(camera.Position, glm::vec3(0.5f, 1.5f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
			camera.Projection = ComputeReverseZProjection(RenderProjection::Perspective, 60.0f, 10.0f, 0.1f, 1000.0f, 320, 180);
			for (const glm::uvec2 pixel : { glm::uvec2(0, 0), glm::uvec2(160, 90), glm::uvec2(319, 179), glm::uvec2(200, 40) })
			{
				CAPTURE(pixel.x);
				CAPTURE(pixel.y);
				const Result<RenderRay> ray = ComputeViewPixelRay(camera, pixel.x, pixel.y);
				REQUIRE(ray.has_value());
				const RenderRay home = ToWorldRay(*ray, glm::dvec3(0.0));
				CHECK(home.Origin == ray->Origin);
				CHECK(home.Direction == ray->Direction);
				const glm::dvec3 origin(99840.0, 0.0, -24576.0);
				const RenderRay far = ToWorldRay(*ray, origin);
				CHECK(far.Direction == ray->Direction);
				CHECK(far.Origin == glm::vec3(glm::dvec3(ray->Origin) + origin));
			}
		}
	}

}
