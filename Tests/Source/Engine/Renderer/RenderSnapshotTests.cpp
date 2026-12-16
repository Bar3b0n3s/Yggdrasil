#include "TestsPCH.h"

#include "Engine/Renderer/RenderSnapshot.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

// The render snapshot's reverse-Z projection (Architecture §8.3; Docs/Decisions/0012-m7-decisions.md decision 6).

namespace Engine {

	TEST_SUITE("Renderer")
	{
		TEST_CASE("RenderSnapshot: the reverse-Z projection maps the near plane to depth 1 for both projection kinds")
		{
			// §8.3: perspective m[0][0] = f / aspect, m[1][1] = f, m[2][3] = -1, m[3][2] = near, infinite far plane.
			const glm::mat4 perspective = ComputeReverseZProjection(RenderProjection::Perspective, 90.0f, 10.0f, 0.1f, 1000.0f, 200, 100);
			CHECK(perspective[0][0] == doctest::Approx(0.5f));
			CHECK(perspective[1][1] == doctest::Approx(1.0f));
			CHECK(perspective[2][3] == doctest::Approx(-1.0f));
			CHECK(perspective[3][2] == doctest::Approx(0.1f));
			CHECK(perspective[2][2] == 0.0f);
			// The near plane maps to depth 1.
			const glm::vec4 nearPoint = perspective * glm::vec4(0.0f, 0.0f, -0.1f, 1.0f);
			CHECK(nearPoint.z / nearPoint.w == doctest::Approx(1.0f));

			// Orthographic: d = (far + zView) / (far - near), 1 at the near plane, 0 at the far plane.
			const glm::mat4 orthographic = ComputeReverseZProjection(RenderProjection::Orthographic, 60.0f, 5.0f, 1.0f, 11.0f, 100, 100);
			CHECK((orthographic * glm::vec4(0.0f, 0.0f, -1.0f, 1.0f)).z == doctest::Approx(1.0f));
			CHECK((orthographic * glm::vec4(0.0f, 0.0f, -11.0f, 1.0f)).z == doctest::Approx(0.0f));
			CHECK((orthographic * glm::vec4(0.0f, 5.0f, -2.0f, 1.0f)).y == doctest::Approx(1.0f));
		}

		TEST_CASE("RenderSnapshot: perspective depth falls towards 0 with distance and the aspect ratio scales x only")
		{
			// An infinite far plane: depth is near / distance, positive for every point in front of the camera.
			const glm::mat4 perspective = ComputeReverseZProjection(RenderProjection::Perspective, 60.0f, 10.0f, 0.5f, 100.0f, 320, 180);
			const glm::vec4 far = perspective * glm::vec4(0.0f, 0.0f, -1.0e6f, 1.0f);
			CHECK(far.z / far.w == doctest::Approx(0.5e-6f));
			CHECK(far.z / far.w > 0.0f);
			const glm::vec4 middle = perspective * glm::vec4(0.0f, 0.0f, -2.0f, 1.0f);
			CHECK(middle.z / middle.w == doctest::Approx(0.25f));
			// tan(30 degrees) = 1 / sqrt(3): f = sqrt(3), divided by the aspect ratio 16:9 on x.
			CHECK(perspective[1][1] == doctest::Approx(1.7320508f));
			CHECK(perspective[0][0] == doctest::Approx(1.7320508f * 9.0f / 16.0f));
			// Clip-space +Y is up: a point above the axis has a positive clip y (NVRHI's viewport flips it, §8.3).
			CHECK((perspective * glm::vec4(0.0f, 1.0f, -2.0f, 1.0f)).y > 0.0f);

			// Orthographic: x is scaled by the half width OrthographicSize * aspect.
			const glm::mat4 orthographic = ComputeReverseZProjection(RenderProjection::Orthographic, 60.0f, 4.0f, 0.1f, 50.0f, 200, 100);
			CHECK((orthographic * glm::vec4(8.0f, 0.0f, -1.0f, 1.0f)).x == doctest::Approx(1.0f));
			CHECK((orthographic * glm::vec4(0.0f, 4.0f, -1.0f, 1.0f)).y == doctest::Approx(1.0f));
			CHECK(orthographic[3][3] == 1.0f);
		}

		TEST_CASE("RenderSnapshot: debug views have their viewport.screenshot names, parsed ignoring case")
		{
			for (const RenderDebugView view : { RenderDebugView::Lit, RenderDebugView::Albedo, RenderDebugView::Normals, RenderDebugView::Roughness,
					 RenderDebugView::Metallic, RenderDebugView::Emissive })
			{
				const std::string_view name = RenderDebugViewToString(view);
				CAPTURE(std::string(name));
				CHECK(ParseRenderDebugView(name) == view);
			}
			CHECK(RenderDebugViewToString(RenderDebugView::Albedo) == "Albedo");
			CHECK(ParseRenderDebugView("NORMALS") == RenderDebugView::Normals);
			CHECK(ParseRenderDebugView("emissive") == RenderDebugView::Emissive);
			CHECK(ParseRenderDebugView("AO") == RenderDebugView::AO);
			CHECK(ParseRenderDebugView("ShadowCascades") == RenderDebugView::ShadowCascades);
			CHECK(ParseRenderDebugView("overdraw") == RenderDebugView::Overdraw);
			CHECK_FALSE(ParseRenderDebugView("").has_value());
			CHECK_FALSE(ParseRenderDebugView("Albedo ").has_value());
		}

		TEST_CASE("RenderSnapshot: a default snapshot has no texts, no debug primitives and the Lit view")
		{
			const RenderSnapshot snapshot;
			CHECK(snapshot.Texts.empty());
			CHECK(snapshot.DebugDraw.IsEmpty());
			CHECK(snapshot.AnnotationDraw.IsEmpty());
			CHECK(snapshot.DebugView == RenderDebugView::Lit);
			const TextItem text;
			CHECK(text.Size == 32.0f);
			CHECK(text.Space == RenderTextSpace::Screen);
			CHECK(text.Alignment == RenderTextAlignment::Center);
			CHECK(text.Anchor == glm::vec2(0.5f));
			CHECK_FALSE(text.Font.IsValid());
			// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3C): a snapshot built by hand is in the render
			// space of origin 0, the meaning before M68.
			CHECK(snapshot.Origin == glm::dvec3(0.0));
			CHECK(snapshot.AnchorOrigin == glm::dvec3(0.0));
			CHECK(FoliageItem{}.Cell == glm::ivec3(0));
			CHECK(TextureViewItem{}.Snapshot == nullptr);
		}

		// M68 (decision 3B): the snap, the reach (inclusive, on every axis on its own), the hysteresis of a camera that wanders
		// back inside the reach of an origin it already moved away from, and the capture path without a previous origin. Halves
		// round away from zero; every result is an exact multiple of the grid.
		TEST_CASE("RenderSnapshot: SelectRenderOrigin keeps its origin within reach and snaps to the grid beyond it")
		{
			static_assert(RenderOriginGrid == 256.0 && RenderOriginReach == RenderOriginGrid);
			// Without a previous origin: the plain rounding (a capture, a reset, a bake).
			CHECK(SelectRenderOrigin(glm::dvec3(0.0), std::nullopt) == glm::dvec3(0.0));
			CHECK(SelectRenderOrigin(glm::dvec3(127.9, -127.9, 95.0), std::nullopt) == glm::dvec3(0.0));
			CHECK(SelectRenderOrigin(glm::dvec3(128.0, -128.0, 383.9), std::nullopt) == glm::dvec3(256.0, -256.0, 256.0));
			CHECK(SelectRenderOrigin(glm::dvec3(7900.0, 0.0, 7900.0), std::nullopt) == glm::dvec3(7936.0, 0.0, 7936.0));
			CHECK(SelectRenderOrigin(glm::dvec3(15000.0, 0.0, 15000.0), std::nullopt) == glm::dvec3(15104.0, 0.0, 15104.0));
			CHECK(SelectRenderOrigin(glm::dvec3(24576.4, 50.0, 24576.4), std::nullopt) == glm::dvec3(24576.0, 0.0, 24576.0));
			CHECK(SelectRenderOrigin(glm::dvec3(100000.0, 0.0, 0.0), std::nullopt) == glm::dvec3(100096.0, 0.0, 0.0));
			CHECK(SelectRenderOrigin(glm::dvec3(99967.0, 0.0, 0.0), std::nullopt) == glm::dvec3(99840.0, 0.0, 0.0));
			// Within reach of the previous origin on every axis (256 m included): kept.
			const glm::dvec3 origin(15104.0, 0.0, 15104.0);
			CHECK(SelectRenderOrigin(glm::dvec3(15360.0, 256.0, 14848.0), origin) == origin);
			CHECK(SelectRenderOrigin(glm::dvec3(15300.0, -200.0, 15000.0), origin) == origin);
			// Beyond it on one axis: snapped afresh, to the grid point nearest the camera.
			CHECK(SelectRenderOrigin(glm::dvec3(15360.5, 0.0, 15104.0), origin) == glm::dvec3(15360.0, 0.0, 15104.0));
			CHECK(SelectRenderOrigin(glm::dvec3(15104.0, -256.25, 15104.0), origin) == glm::dvec3(15104.0, -256.0, 15104.0));
			// Hysteresis: a camera 200 m on is still within reach of the origin it left at 128 m, which the plain rounding would
			// already have moved, so an origin moves at most once per grid step of travel.
			CHECK(SelectRenderOrigin(glm::dvec3(15304.0, 0.0, 15104.0), origin) == origin);
			CHECK(SelectRenderOrigin(glm::dvec3(15304.0, 0.0, 15104.0), std::nullopt) == glm::dvec3(15360.0, 0.0, 15104.0));
			// Every result is a multiple of the grid, exact in double far beyond the stated limit.
			const glm::dvec3 far = SelectRenderOrigin(glm::dvec3(-1234567.891, 9876.5, 31415926.5), std::nullopt);
			for (glm::length_t axis = 0; axis < 3; ++axis)
				CHECK(far[axis] / RenderOriginGrid == std::floor(far[axis] / RenderOriginGrid));
			CHECK(far == glm::dvec3(-1234688.0, 9984.0, 31415808.0));
		}

		// M68 (decision 3C, rule 2; the W68.2 review's finding 6, a bake's capture positions): a point of an entity far from the
		// world's origin is composed in double from the entity's precise translation and rounded once in render space, never at
		// its absolute magnitude; at an origin of 0 it is the float product world * local bit for bit, so a bake at home keeps
		// its bytes.
		TEST_CASE("RenderSnapshot: a point of an entity enters render space from its precise translation, and at an origin of 0 is the float product")
		{
			float largestFloatError = 0.0f;
			for (int k = 0; k < 24; ++k)
			{
				CAPTURE(k);
				glm::mat4 world = glm::mat4(glm::mat3(glm::rotate(glm::mat4(1.0f), 0.41f * static_cast<float>(k), glm::normalize(glm::vec3(0.3f, 1.0f, -0.2f)))))
					* glm::mat4(glm::mat3(glm::scale(glm::mat4(1.0f), glm::vec3(1.0f + 0.25f * static_cast<float>(k % 4), 0.5f, 2.0f))));
				const glm::dvec3 translation(99840.0 + k / 3.0, 2.0 + k / 7.0, 24576.0 + k / 5.0);
				world[3] = glm::vec4(glm::vec3(translation), 1.0f);
				const glm::dvec3 origin = SelectRenderOrigin(translation, std::nullopt);
				REQUIRE(origin == glm::dvec3(99840.0, 0.0, 24576.0));
				for (int index = 0; index < 27; ++index)
				{
					const glm::vec3 local = glm::vec3(-2.0f, -1.5f, -3.0f) + glm::vec3(2.0f, 1.5f, 3.0f) * glm::vec3(static_cast<float>(index % 3), static_cast<float>(index / 3 % 3), static_cast<float>(index / 9)) * 0.7f;
					// Far: within a rounding of the exact composition at render-space magnitudes.
					const glm::dvec3 exact = translation + glm::dmat3(glm::mat3(world)) * glm::dvec3(local) - origin;
					const glm::vec3 point = ToRenderSpacePoint(world, translation, local, origin);
					CHECK(glm::length(glm::dvec3(point) - exact) < 1e-5);
					// The float product at the absolute magnitude, the path this replaces, misses by millimetres.
					largestFloatError = std::max(largestFloatError, static_cast<float>(glm::length(glm::dvec3(ToRenderSpace(glm::vec3(world * glm::vec4(local, 1.0f)), origin)) - exact)));
					// At home: the float product, bit for bit, whatever the precise translation.
					const glm::vec3 home = ToRenderSpacePoint(world, translation, local, glm::dvec3(0.0));
					const glm::vec3 product(world * glm::vec4(local, 1.0f));
					CHECK(std::memcmp(&home, &product, sizeof(home)) == 0);
				}
			}
			CHECK(largestFloatError > 1e-3f);
		}

		// M68 (decision 3C, the one rebase point): a debug drawing's positions enter render space once, each less the origin in
		// double and rounded once, exact for float positions (a float less a grid multiple), directions, sizes, rotations and
		// remaining times unchanged (DebugDrawList::Rebase); at origin 0 the list is appended as it is.
		TEST_CASE("RenderSnapshot: a debug drawing enters the render space of its snapshot's origin exactly")
		{
			DebugDrawList source;
			const glm::quat turned = glm::normalize(glm::quat(0.9f, 0.1f, 0.3f, 0.0f));
			source.AddLine(glm::vec3(21200.5f, 3.25f, -7936.0f), glm::vec3(21201.0f, 4.0f, -7935.5f), glm::vec4(1.0f), 2.0f);
			source.AddRay(glm::vec3(21200.0f, 1.0f, -7900.0f), glm::vec3(0.0f, 0.0f, -1.0f), 3.0f, glm::vec4(1.0f), 1.0f);
			source.AddBox(glm::vec3(21250.125f, 2.0f, -7950.0f), glm::vec3(0.5f, 1.0f, 2.0f), turned, glm::vec4(1.0f), 1.0f);
			source.AddSphere(glm::vec3(21300.0f, 0.5f, -8000.0f), 0.75f, glm::vec4(1.0f), 1.0f);
			source.AddCapsule(glm::vec3(21200.0f, 0.0f, -7900.0f), glm::vec3(21200.0f, 2.0f, -7900.0f), 0.4f, glm::vec4(1.0f), 1.0f);
			source.AddArrow(glm::vec3(21210.0f, 1.0f, -7910.0f), glm::vec3(21212.0f, 1.0f, -7910.0f), 0.2f, glm::vec4(1.0f), 1.0f);
			std::array<glm::vec3, 8> corners{};
			for (size_t index = 0; index < corners.size(); ++index)
				corners[index] = glm::vec3(21200.0f + static_cast<float>(index), 1.0f, -7900.0f);
			source.AddFrustum(corners, glm::vec4(1.0f), 1.0f);
			source.AddText(glm::vec3(21199.75f, 5.0f, -7901.0f), "label", 18.0f, glm::vec4(1.0f), 1.0f);
			source.Advance(0.5f); // the line keeps 1.5 s of its 2, the rest 0.5 s of 1

			const glm::dvec3 origin(21248.0, 0.0, -7936.0); // a grid point near the drawings
			DebugDrawList target;
			AppendRebasedDebugDraw(target, source, origin);
			REQUIRE(target.GetSize() == source.GetSize());
			const auto moved = [&origin](const glm::vec3& position)
			{
				const glm::vec3 relative = ToRenderSpace(position, origin);
				CHECK(glm::dvec3(relative) == glm::dvec3(position) - origin); // exact
				return relative;
			};
			const auto commands = target.GetCommands();
			const auto original = source.GetCommands();
			const DebugLine& line = std::get<DebugLine>(commands[0].Shape);
			CHECK(line.From == moved(std::get<DebugLine>(original[0].Shape).From));
			CHECK(line.To == moved(std::get<DebugLine>(original[0].Shape).To));
			CHECK(commands[0].Duration == 2.0f);
			CHECK(commands[0].Remaining == 1.5f); // the remaining time is kept
			CHECK(commands[1].Remaining == 0.5f);
			const DebugRay& ray = std::get<DebugRay>(commands[1].Shape);
			CHECK(ray.Origin == moved(std::get<DebugRay>(original[1].Shape).Origin));
			CHECK(ray.Direction == glm::vec3(0.0f, 0.0f, -1.0f));
			CHECK(ray.Length == 3.0f);
			const DebugBox& box = std::get<DebugBox>(commands[2].Shape);
			CHECK(box.Center == moved(std::get<DebugBox>(original[2].Shape).Center));
			CHECK(box.HalfExtents == glm::vec3(0.5f, 1.0f, 2.0f));
			CHECK(box.Rotation == turned);
			CHECK(std::get<DebugSphere>(commands[3].Shape).Center == moved(std::get<DebugSphere>(original[3].Shape).Center));
			CHECK(std::get<DebugCapsule>(commands[4].Shape).Start == moved(std::get<DebugCapsule>(original[4].Shape).Start));
			CHECK(std::get<DebugCapsule>(commands[4].Shape).End == moved(std::get<DebugCapsule>(original[4].Shape).End));
			CHECK(std::get<DebugArrow>(commands[5].Shape).From == moved(std::get<DebugArrow>(original[5].Shape).From));
			CHECK(std::get<DebugArrow>(commands[5].Shape).To == moved(std::get<DebugArrow>(original[5].Shape).To));
			for (size_t index = 0; index < corners.size(); ++index)
				CHECK(std::get<DebugFrustum>(commands[6].Shape).Corners[index] == moved(corners[index]));
			const DebugText& text = std::get<DebugText>(commands[7].Shape);
			CHECK(text.Position == moved(std::get<DebugText>(original[7].Shape).Position));
			CHECK(text.Text == "label");
			CHECK(text.Size == 18.0f);

			// At origin 0: the list as it is, remaining times included.
			DebugDrawList home;
			AppendRebasedDebugDraw(home, source, glm::dvec3(0.0));
			CHECK(home == source);
			CHECK(home.GetCommands()[0].Remaining == 1.5f);
		}
	}

	TEST_SUITE("Renderer")
	{
		TEST_CASE("DebugViews: debug palettes have exact display-encoded colors")
		{
			CHECK(GetOverdrawDebugColor(0) == glm::vec3(0));
			CHECK(GetOverdrawDebugColor(1) == glm::vec3(0, 0, 1));
			CHECK(GetOverdrawDebugColor(2) == glm::vec3(0, 1, 1));
			CHECK(GetOverdrawDebugColor(3) == glm::vec3(0, 1, 0));
			CHECK(GetOverdrawDebugColor(4) == glm::vec3(1, 1, 0));
			CHECK(GetOverdrawDebugColor(5) == glm::vec3(1, 0, 0));
			CHECK(GetOverdrawDebugColor(6) == glm::vec3(1, 0, 0));
			CHECK(GetShadowCascadeDebugColor(0) == glm::vec3(1, 0, 0));
			CHECK(GetShadowCascadeDebugColor(1) == glm::vec3(0, 1, 0));
			CHECK(GetShadowCascadeDebugColor(2) == glm::vec3(0, 0, 1));
			CHECK(GetShadowCascadeDebugColor(3) == glm::vec3(1, 1, 0));
		}
	}

}
