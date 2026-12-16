#include "TestsPCH.h"

#include "Engine/Physics/PhysicsWorld.h"

#include "Engine/Core/DetMath.h"
#include "Engine/Core/Random.h"
#include "Engine/Physics/PhysicsJoint.h"
#include "Engine/Physics/PhysicsRope.h"
#include "Support/TestTimeout.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <functional>
#include <limits>
#include <map>
#include <numbers>
#include <numeric>
#include <optional>
#include <utility>
#include <vector>

// The physics world's ropes (M70, Docs/Decisions/0094-m70-ropes.md decisions 3B to 3E and 3H; Architecture §9.14): the load
// path against analytic cases (a two-body pendulum's period, a cable's stretch, a winch under load and its energy, a light
// hook under a heavy body), breaking and stalling, a free end, sleep, the cable's drag, bodies destroyed under ropes, random
// ropes and edits, priorities against creation order, the cable anchor far from the origin, contacts and wraps (a box's edge,
// an end body's fold, a Dynamic body pressed, the capstan on a table and a post, a rope wrap over another rope, ropes and a
// coil never passing through), and SetBodyMass in place. ECS-agnostic: bodies and ropes are created directly.

namespace Engine {

	namespace {

		constexpr float FixedDelta = 1.0f / 60.0f;
		constexpr float Gravity = 9.81f;
		// The load path's material excess's backstop (decision 3C): a layout's carry never leaves more than 3 % of Length.
		constexpr float RopeExcessBackstop = 0.03f;

		Scope<PhysicsWorld> CreateWorld()
		{
			Result<Scope<PhysicsWorld>> world = PhysicsWorld::Create({});
			REQUIRE_MESSAGE(world.has_value(), world.error().ToString());
			return std::move(*world);
		}

		Ref<const PhysicsShape> CreateShape(const PhysicsShapeGeometry& geometry)
		{
			Result<Ref<const PhysicsShape>> shape = PhysicsShape::Create({ .Colliders = { ColliderShapeDescription{ .Geometry = geometry } } });
			REQUIRE_MESSAGE(shape.has_value(), shape.error().ToString());
			return std::move(*shape);
		}

		// A body of `geometry` at `position` without damping or sleep (so analytic cases hold).
		BodyHandle CreateBody(PhysicsWorld& world, const glm::vec3& position, PhysicsMotionType type = PhysicsMotionType::Dynamic, float mass = 1.0f,
			const PhysicsShapeGeometry& geometry = SphereShapeGeometry{ .Radius = 0.25f }, PhysicsDofs dofs = PhysicsDofs::All, bool allowSleeping = false)
		{
			BodyDescription description;
			description.Shape = CreateShape(geometry);
			description.MotionType = type;
			description.Pose.Position = position;
			description.Mass = mass;
			description.LinearDamping = 0.0f;
			description.AngularDamping = 0.0f;
			description.AllowSleeping = allowSleeping;
			description.AllowedDofs = dofs;
			Result<BodyHandle> body = world.CreateBody(description);
			REQUIRE_MESSAGE(body.has_value(), body.error().ToString());
			return *body;
		}

		RopeHandle CreateRope(PhysicsWorld& world, const PhysicsRopeDescription& description)
		{
			Result<RopeHandle> rope = world.CreateRope(description);
			REQUIRE_MESSAGE(rope.has_value(), rope.error().ToString());
			return *rope;
		}

		// A rope from `body` to `connected` (the world point `end` when invalid), each at its origin.
		PhysicsRopeDescription MakeRope(BodyHandle body, BodyHandle connected, const PhysicsRopeSettings& settings, const glm::vec3& end = glm::vec3(0.0f))
		{
			PhysicsRopeDescription description;
			description.Body = body;
			description.End = PhysicsRopeEndDescription{ .ConnectedBody = connected, .ConnectedAnchor = end, .Attached = true };
			description.Settings = settings;
			return description;
		}

		void StepWorld(PhysicsWorld& world, uint32_t steps)
		{
			for (uint32_t step = 0; step < steps; ++step)
				REQUIRE(world.Step(FixedDelta, 1).has_value());
		}

		// The settings of a cable of `length` m that holds loads from 0 to MaxLength 200 m.
		PhysicsRopeSettings MakeSettings(float length)
		{
			PhysicsRopeSettings settings;
			settings.Length = length;
			settings.MinLength = 0.5f;
			settings.MaxLength = 200.0f;
			return settings;
		}

		// The times at which `values` (one per tick) crosses zero upward, linearly interpolated.
		std::vector<double> FindUpwardCrossings(const std::vector<float>& values)
		{
			std::vector<double> crossings;
			for (size_t tick = 1; tick < values.size(); ++tick)
			{
				if (values[tick - 1] < 0.0f && values[tick] >= 0.0f)
				{
					const double fraction = values[tick - 1] / static_cast<double>(values[tick - 1] - values[tick]);
					crossings.push_back((static_cast<double>(tick - 1) + fraction) * FixedDelta);
				}
			}
			return crossings;
		}

		// A point drawn x, then y, then z, each in [low, high) of its axis.
		glm::vec3 DrawPoint(Random& random, const glm::vec3& low, const glm::vec3& high)
		{
			const float x = static_cast<float>(random.RangeDouble(low.x, high.x));
			const float y = static_cast<float>(random.RangeDouble(low.y, high.y));
			const float z = static_cast<float>(random.RangeDouble(low.z, high.z));
			return glm::vec3(x, y, z);
		}

		float GetDistance(const glm::vec3& a, const glm::vec3& b)
		{
			return glm::length(a - b);
		}

		// The rope's points in world space less `offset`, formed in double and rounded once: a cable at home and its twin at an
		// offset give the same points whatever their cable anchors.
		std::vector<glm::vec3> GetRopePointsFrom(const PhysicsWorld& world, RopeHandle rope, const glm::vec3& offset)
		{
			const glm::dvec3 anchor = world.GetRopeCableAnchor(rope);
			std::vector<glm::vec3> points;
			for (const glm::vec3& point : world.GetRopePoints(rope))
				points.push_back(glm::vec3(anchor + glm::dvec3(point) - glm::dvec3(offset)));
			return points;
		}

		// The wound post: without gravity, a cable wound twice round a static square post (half width WoundPostHalfWidth, eight
		// right-angle bends, theta 4 pi), one end on a 1 kg body pulled away at WoundPull from 4 m out along the post's +z face,
		// the other on a 1 kg body pulled the other way at `ratio` times e^(4 pi mu) times WoundPull (mu = sqrt(0.02 x 0.5) = 0.1:
		// 3.51 times). The cable's turns lie 0.1 m apart (its diameter is 4 cm); the pulled body's allowed motion is `pulledDofs`,
		// and it and the cable's start lie `pulledZ` off the post's centre (the cable lies along the face at 0.27).
		constexpr float WoundPull = 5.0f;
		constexpr float WoundMass = 1.0f;
		constexpr float WoundPostHalfWidth = 0.25f;
		// The rail variant's pulled body: 3 cm off the cable's line along the post's face (z 0.27), and where its arrival at the
		// post's far corner begins, 0.1 m short of the corner's contact point (the cable's centreline turns the corner at the
		// half width plus its 2 cm radius), the first segment then 17 degrees off the rail.
		constexpr float WoundRailZ = 0.30f;
		constexpr float WoundArrival = WoundPostHalfWidth + 0.02f - 0.1f;
		// The wound post's helix laid tight: its corners at the half width plus the cable's radius (its 0.1 m chords then cut the
		// corners, so the first steps push them out).
		constexpr double WoundTightCorner = 0.27;
		// The helix laid loose: its corners 2 cm outside the tight lay, clear of the post (its chords' sagitta inside them).
		constexpr double WoundLooseCorner = 0.29;

		struct WoundPost
		{
			Scope<PhysicsWorld> World{};
			BodyHandle Post{};
			BodyHandle Pulled{};
			BodyHandle Held{};
			RopeHandle Rope{};
			// The held body's pull, and the ideal capstan's acceleration of the slide (F2 - E F1) / (m2 + E m1).
			float Hold = 0.0f;
			float Acceleration = 0.0f;
			float MassPerMetre = 0.0f;
		};

		WoundPost MakeWoundPost(float ratio, PhysicsDofs pulledDofs, float pulledZ, double corner, float anchorX = 0.0f)
		{
			WoundPost post;
			Result<Scope<PhysicsWorld>> created = PhysicsWorld::Create(PhysicsWorldSpecification{ .Gravity = glm::vec3(0.0f) });
			REQUIRE(created.has_value());
			post.World = std::move(*created);
			PhysicsWorld& world = *post.World;
			post.Post = CreateBody(world, glm::vec3(0.0f, 5.0f, 0.0f), PhysicsMotionType::Static, 1.0f,
				BoxShapeGeometry{ .HalfExtents = glm::vec3(WoundPostHalfWidth, 5.0f, WoundPostHalfWidth) });
			constexpr float Friction = 0.02f;
			const float capstan = DetMath::Exp(4.0f * std::numbers::pi_v<float> * std::sqrt(Friction * 0.5f));
			post.Hold = ratio * WoundPull * capstan;
			post.Acceleration = (post.Hold - capstan * WoundPull) / (WoundMass + capstan * WoundMass);
			post.Pulled = CreateBody(world, glm::vec3(-4.0f, 5.0f, pulledZ), PhysicsMotionType::Dynamic, WoundMass, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.02f) }, pulledDofs);
			post.Held = CreateBody(world, glm::vec3(2.0f, 4.8f, 0.27f), PhysicsMotionType::Dynamic, WoundMass, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.02f) });
			PhysicsRopeDescription description = MakeRope(post.Pulled, post.Held, MakeSettings(1.0f));
			description.Settings.Friction = Friction;
			description.Settings.Radius = 0.02f;
			description.Settings.SegmentLength = 0.1f;
			// Along the post's +z face, twice round its corners (0.27 off its centre) as a helix, each corner 2.5 cm below the last,
			// then out along the +z face again: its three passes along that face lie 7.5 cm apart and never cross (its diameter is
			// 4 cm; turns laid flat put the second turn's start, the face's far corner, on the first pass).
			// The pulled body's attachment `anchorX` along +x from its centre (0, inside its 4 cm box; 0.03, 1 cm off its face).
			description.Anchor = glm::vec3(anchorX, 0.0f, 0.0f);
			description.Points.push_back(glm::dvec3(-4.0 + static_cast<double>(anchorX), 5.0, static_cast<double>(pulledZ)));
			double y = 5.0;
			for (uint32_t turn = 0; turn < 2; ++turn)
			{
				for (const glm::dvec2 side : { glm::dvec2(1.0, 1.0), glm::dvec2(1.0, -1.0), glm::dvec2(-1.0, -1.0), glm::dvec2(-1.0, 1.0) })
				{
					description.Points.push_back(glm::dvec3(corner * side.x, y, corner * side.y));
					y -= 0.025;
				}
			}
			description.Points.push_back(glm::dvec3(2.0, y, 0.27));
			double length = 0.0;
			for (size_t point = 1; point < description.Points.size(); ++point)
				length += glm::length(description.Points[point] - description.Points[point - 1]);
			description.Settings.Length = static_cast<float>(length);
			post.MassPerMetre = description.Settings.MassPerMetre;
			post.Rope = CreateRope(world, description);
			return post;
		}

		// The kinetic energy of a cable whose points moved from `from` to `to` over one tick, each point carrying MassPerMetre
		// times half of each link beside it (0 when the cable was re-spaced).
		double GetCableKineticEnergy(const std::vector<glm::vec3>& from, const std::vector<glm::vec3>& to, float massPerMetre)
		{
			if (from.size() != to.size() || to.size() < 2)
				return 0.0;
			double energy = 0.0;
			for (size_t point = 0; point < to.size(); ++point)
			{
				double length = 0.0;
				if (point > 0)
					length += 0.5 * static_cast<double>(glm::length(to[point] - to[point - 1]));
				if (point + 1 < to.size())
					length += 0.5 * static_cast<double>(glm::length(to[point + 1] - to[point]));
				const glm::dvec3 velocity = (glm::dvec3(to[point]) - glm::dvec3(from[point])) / static_cast<double>(FixedDelta);
				energy += 0.5 * static_cast<double>(massPerMetre) * length * glm::dot(velocity, velocity);
			}
			return energy;
		}

		// The potential energy (J) of a cable's points in `gravity`, each point carrying MassPerMetre times half of each link beside
		// it (as GetCableKineticEnergy), from the origin.
		double GetCablePotentialEnergy(const std::vector<glm::vec3>& points, float massPerMetre, const glm::vec3& gravity)
		{
			double energy = 0.0;
			for (size_t point = 0; point < points.size(); ++point)
			{
				double length = 0.0;
				if (point > 0)
					length += 0.5 * static_cast<double>(glm::length(points[point] - points[point - 1]));
				if (point + 1 < points.size())
					length += 0.5 * static_cast<double>(glm::length(points[point + 1] - points[point]));
				energy -= static_cast<double>(massPerMetre) * length * static_cast<double>(glm::dot(gravity, points[point]));
			}
			return energy;
		}

		// One tick of the wound post's two pulls.
		void StepWoundPost(WoundPost& post)
		{
			post.World->AddForce(post.Pulled, glm::vec3(-WoundPull, 0.0f, 0.0f));
			post.World->AddForce(post.Held, glm::vec3(post.Hold, 0.0f, 0.0f));
			REQUIRE(post.World->Step(FixedDelta, 1).has_value());
		}

		// The FeatureTest capstan: a bar 0.8 m wide, 0.4 m deep and 1 m long (its top 5.2 m up, its friction `barFriction`, of
		// motion type `barType`) above a ground, and two 10 kg boxes (0.3 m, linear damping 1) hanging from a 3 m cable over it
		// (radius 1 cm, spacing 0.1 m, friction 0.2), its start's winch at `winchSpeed` m/s.
		struct BarCapstan
		{
			Scope<PhysicsWorld> World;
			BodyHandle Bar{};
			std::array<BodyHandle, 2> Loads{};
			RopeHandle Rope{};
		};

		BarCapstan MakeBarCapstan(float barFriction, PhysicsMotionType barType = PhysicsMotionType::Static, float winchSpeed = 0.0f)
		{
			BarCapstan capstan;
			capstan.World = CreateWorld();
			PhysicsWorld& world = *capstan.World;
			CreateBody(world, glm::vec3(0.0f, -0.5f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(50.0f, 0.5f, 50.0f) });
			BodyDescription bar;
			bar.Shape = CreateShape(BoxShapeGeometry{ .HalfExtents = glm::vec3(0.4f, 0.2f, 0.5f) });
			bar.MotionType = barType;
			bar.Pose.Position = glm::vec3(0.0f, 5.0f, 0.0f);
			bar.Friction = barFriction;
			Result<BodyHandle> created = world.CreateBody(bar);
			REQUIRE_MESSAGE(created.has_value(), created.error().ToString());
			capstan.Bar = *created;
			const auto createLoad = [&world](float x)
			{
				BodyDescription description;
				description.Shape = CreateShape(BoxShapeGeometry{ .HalfExtents = glm::vec3(0.15f) });
				description.Pose.Position = glm::vec3(x, 5.3f, 0.0f);
				description.Mass = 10.0f;
				description.LinearDamping = 1.0f;
				Result<BodyHandle> body = world.CreateBody(description);
				REQUIRE_MESSAGE(body.has_value(), body.error().ToString());
				return *body;
			};
			const BodyHandle left = createLoad(-1.65f);
			const BodyHandle right = createLoad(1.65f);
			capstan.Loads = { left, right };
			PhysicsRopeSettings settings = MakeSettings(3.0f);
			settings.Radius = 0.01f;
			settings.SegmentLength = 0.1f;
			settings.Friction = 0.2f;
			settings.WinchSpeed = winchSpeed;
			PhysicsRopeDescription description = MakeRope(left, right, settings);
			description.Anchor = glm::vec3(0.15f, 0.0f, 0.0f);
			description.End.ConnectedAnchor = glm::vec3(-0.15f, 0.0f, 0.0f);
			capstan.Rope = CreateRope(world, description);
			return capstan;
		}

		// The capstan in a crosswind: the bar Static, settled for 300 ticks, then the air blowing at `wind` m/s along the bar (+Z)
		// at every point while the start's winch steps each tick at `winchSpeed` m/s. The largest distance from the bar's middle
		// along Z of a cable point on the bar's top (within 0.3 m of its middle across it) over the 1,200 windy ticks.
		float BlowAcrossBar(float wind, float barFriction, float winchSpeed = 0.0f)
		{
			BarCapstan capstan = MakeBarCapstan(barFriction, PhysicsMotionType::Static, winchSpeed);
			PhysicsWorld& world = *capstan.World;
			const RopeHandle rope = capstan.Rope;
			StepWorld(world, 300);
			float farthest = 0.0f;
			for (uint32_t tick = 0; tick < 1200; ++tick)
			{
				REQUIRE(world.SetRopeAir(rope, std::vector<glm::vec3>(world.GetRopePoints(rope).size(), glm::vec3(0.0f, 0.0f, wind))).has_value());
				if (winchSpeed != 0.0f)
					REQUIRE(world.StepRopeWinch(rope, FixedDelta).has_value());
				REQUIRE(world.Step(FixedDelta, 1).has_value());
				for (const glm::vec3& point : GetRopePointsFrom(world, rope, glm::vec3(0.0f)))
				{
					if (std::abs(point.x) < 0.3f && point.y > 5.1f)
						farthest = std::max(farthest, std::abs(point.z));
				}
			}
			return farthest;
		}

		// A hover's 90 m cable over an overhanging ledge (Perf's ropes scene, W70.4): a static 3 x 1.5 x 3 m hover at (hoverX, 100,
		// 0), the cable from its underside's middle over the edge (X 2, 40.5 m up, along Z) of a static 12 x 1 x 40 m slab
		// (friction `ledgeFriction`; without the slab when `ledge` is false) to a 300 kg, 0.6 m box hanging under the edge at X
		// 2.3, formed through the edge at `crossingZ` (the cable's friction `ropeFriction`).
		struct LedgeHoist
		{
			Scope<PhysicsWorld> World;
			BodyHandle Ledge{};
			BodyHandle Load{};
			RopeHandle Rope{};
		};

		LedgeHoist HangOverLedge(float hoverX, bool ledge, float ledgeFriction, float ropeFriction, float crossingZ)
		{
			constexpr float Length = 90.0f;
			LedgeHoist hoist;
			hoist.World = CreateWorld();
			PhysicsWorld& world = *hoist.World;
			const BodyHandle hover = CreateBody(world, glm::vec3(hoverX, 100.0f, 0.0f), PhysicsMotionType::Static, 1.0f,
				BoxShapeGeometry{ .HalfExtents = glm::vec3(1.5f, 0.75f, 1.5f) });
			const glm::dvec3 start(static_cast<double>(hoverX), 99.25, 0.0);
			const glm::dvec3 crossing(2.0, 40.505, static_cast<double>(crossingZ));
			if (ledge)
			{
				BodyDescription slab;
				slab.Shape = CreateShape(BoxShapeGeometry{ .HalfExtents = glm::vec3(6.0f, 0.5f, 20.0f) });
				slab.MotionType = PhysicsMotionType::Static;
				slab.Pose.Position = glm::vec3(-4.0f, 40.0f, 0.0f);
				slab.Friction = ledgeFriction;
				Result<BodyHandle> created = world.CreateBody(slab);
				REQUIRE_MESSAGE(created.has_value(), created.error().ToString());
				hoist.Ledge = *created;
			}
			// The load's top under the rest of the cable, from the crossing (or the hover).
			const glm::dvec3 from = ledge ? crossing : start;
			const double rest = static_cast<double>(Length) - (ledge ? glm::length(crossing - start) : 0.0);
			const double across = glm::length(glm::dvec2(2.3 - from.x, from.z));
			const glm::dvec3 top(2.3, from.y - std::sqrt(rest * rest - across * across), 0.0);
			hoist.Load = CreateBody(world, glm::vec3(top) - glm::vec3(0.0f, 0.3f, 0.0f), PhysicsMotionType::Dynamic, 300.0f,
				BoxShapeGeometry{ .HalfExtents = glm::vec3(0.3f) });
			PhysicsRopeSettings settings = MakeSettings(Length);
			settings.Friction = ropeFriction;
			PhysicsRopeDescription description = MakeRope(hover, hoist.Load, settings);
			description.Anchor = glm::vec3(0.0f, -0.75f, 0.0f);
			description.End.ConnectedAnchor = glm::vec3(0.0f, 0.3f, 0.0f);
			// Its points along the polyline at about the cable's spacing.
			std::vector<glm::dvec3> corners{ start };
			if (ledge)
				corners.push_back(crossing);
			corners.push_back(top);
			description.Points.push_back(start);
			for (size_t corner = 1; corner < corners.size(); ++corner)
			{
				const glm::dvec3 span = corners[corner] - corners[corner - 1];
				const auto pieces = static_cast<uint32_t>(std::ceil(glm::length(span) / static_cast<double>(settings.SegmentLength)));
				for (uint32_t piece = 1; piece <= pieces; ++piece)
					description.Points.push_back(corners[corner - 1] + span * (static_cast<double>(piece) / static_cast<double>(pieces)));
			}
			hoist.Rope = CreateRope(world, description);
			return hoist;
		}

		// The mean Z of the cable's contacts with `body` that wrap it (0 with none).
		float GetWrapZ(const PhysicsWorld& world, RopeHandle rope, BodyHandle body)
		{
			float sum = 0.0f;
			uint32_t count = 0;
			for (const PhysicsRopeContact& contact : world.GetRopeState(rope).Contacts)
			{
				if (contact.Body == body && contact.Wrap)
				{
					sum += contact.Point.z;
					++count;
				}
			}
			return count > 0 ? sum / static_cast<float>(count) : 0.0f;
		}

		// The load's energy (J): its kinetic and its potential from y 0.
		double GetLoadEnergy(const PhysicsWorld& world, BodyHandle load)
		{
			const glm::dvec3 velocity(world.GetLinearVelocity(load));
			return 300.0 * (0.5 * glm::dot(velocity, velocity) + static_cast<double>(Gravity) * static_cast<double>(world.GetPose(load).Position.y));
		}

		// A hover's cable in a crosswind of `wind` m/s along Z at every point, from its formation: 600 ticks to settle, then the
		// load's Z and energy over the next 1,440 (sampled after each tick): two of the ledge case's 12 s swings along the edge.
		struct CrosswindRun
		{
			std::vector<float> Z{};
			std::vector<double> Energy{};
		};

		CrosswindRun BlowOverLedge(LedgeHoist& hoist, float wind)
		{
			PhysicsWorld& world = *hoist.World;
			CrosswindRun run;
			for (uint32_t tick = 0; tick < 2040; ++tick)
			{
				REQUIRE(world.SetRopeAir(hoist.Rope, std::vector<glm::vec3>(world.GetRopePoints(hoist.Rope).size(), glm::vec3(0.0f, 0.0f, wind))).has_value());
				REQUIRE(world.Step(FixedDelta, 1).has_value());
				if (tick >= 600)
				{
					run.Z.push_back(world.GetPose(hoist.Load).Position.z);
					run.Energy.push_back(GetLoadEnergy(world, hoist.Load));
				}
			}
			return run;
		}

	}

	TEST_SUITE("Physics")
	{
		TEST_CASE("PhysicsWorldRopes: a 60 m line under a 2,250 kg body swings a 300 kg load at the pendulum's period")
		{
			// The top body is free horizontally (its vertical motion and rotation locked, which holds its weight and the load's):
			// the two-body pendulum's period 2 pi sqrt(L M / (g (M + m))), 6.1 % under the simple 2 pi sqrt(L / g).
			constexpr float Top = 2250.0f;
			constexpr float Load = 300.0f;
			constexpr float Length = 60.0f;
			for (const bool underside : { true, false })
			{
				CAPTURE(underside);
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 100.0f, 0.0f), PhysicsMotionType::Dynamic, Top, BoxShapeGeometry{ .HalfExtents = glm::vec3(1.0f) },
					PhysicsDofs::TranslationX | PhysicsDofs::TranslationZ);
				// Swung 3 m sideways at the line's length (attaching never yanks: a farther load would lengthen it); its weight then
				// stretches the line by T L / EA. Hung from the top's underside, and (the W70.1 setup, kept by the W70.2 review's
				// finding 6) from its origin, the line's first links inside the top's shape.
				const float pivot = underside ? 99.0f : 100.0f;
				const BodyHandle load = CreateBody(*world, glm::vec3(3.0f, pivot - std::sqrt(Length * Length - 9.0f), 0.0f), PhysicsMotionType::Dynamic, Load);
				PhysicsRopeDescription description = MakeRope(top, load, MakeSettings(Length));
				description.Anchor = glm::vec3(0.0f, pivot - 100.0f, 0.0f);
				const RopeHandle rope = CreateRope(*world, description);
				CHECK(world->GetRopeState(rope).Length == doctest::Approx(Length));
				const float stretched = Length * (1.0f + Load * Gravity / 1.0e6f);

				std::vector<float> offsets;
				for (uint32_t tick = 0; tick < 1200; ++tick)
				{
					REQUIRE(world->Step(FixedDelta, 1).has_value());
					offsets.push_back(world->GetPose(load).Position.x - world->GetPose(top).Position.x);
				}
				std::vector<float> negated(offsets.size());
				std::transform(offsets.begin(), offsets.end(), negated.begin(), [](float value)
				{
					return -value;
				});
				const std::vector<double> downward = FindUpwardCrossings(negated);
				const std::vector<double> upward = FindUpwardCrossings(offsets);
				REQUIRE(downward.size() >= 1);
				REQUIRE(upward.size() >= 1);
				// From the first downward crossing (a quarter period in) to the next, and from the upward one to its successor or
				// twice the half period between them.
				const double half = upward.front() - downward.front();
				REQUIRE(half > 0.0);
				const double period = 2.0 * half;
				const double expected = 2.0 * std::numbers::pi * std::sqrt(static_cast<double>(stretched) * Top / (Gravity * (Top + Load)));
				CHECK(period == doctest::Approx(expected).epsilon(0.02));
				// The top swings against the load: the system's centre of mass stays (no horizontal force acts on it).
				const float centre = (Top * world->GetPose(top).Position.x + Load * world->GetPose(load).Position.x) / (Top + Load);
				CHECK(centre == doctest::Approx(Load * 3.0f / (Top + Load)).epsilon(0.05));
			}
		}

		TEST_CASE("PhysicsWorldRopes: a loaded cable stretches by T L / EA")
		{
			for (const float load : { 300.0f, 700.0f })
			{
				CAPTURE(load);
				constexpr float Length = 90.0f;
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 100.0f, 0.0f), PhysicsMotionType::Static);
				const BodyHandle hung = CreateBody(*world, glm::vec3(0.0f, 100.0f - Length, 0.0f), PhysicsMotionType::Dynamic, load);
				PhysicsRopeSettings settings = MakeSettings(Length);
				const RopeHandle rope = CreateRope(*world, MakeRope(top, hung, settings));
				StepWorld(*world, 900);

				// The start holds the load and the cable; the load path carries the line's mean tension, which stretches it.
				const PhysicsRopeState state = world->GetRopeState(rope);
				const float cable = settings.MassPerMetre * Length * Gravity;
				CHECK(state.Tension == doctest::Approx(load * Gravity + cable).epsilon(0.02));
				CHECK(state.MaxTension == doctest::Approx(load * Gravity + 0.5f * cable).epsilon(0.02));
				const float stretch = GetDistance(world->GetPose(top).Position, world->GetPose(hung).Position) - Length;
				CHECK(stretch == doctest::Approx(state.MaxTension * Length / settings.Stiffness).epsilon(0.02));
				CHECK(state.PathLength == doctest::Approx(Length + stretch).epsilon(1.0e-4));
			}
		}

		TEST_CASE("PhysicsWorldRopes: the winch reels at its speed under load with no step in position")
		{
			constexpr float Load = 300.0f;
			for (const float speed : { 0.5f, 1.0f, 2.0f })
			{
				CAPTURE(speed);
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 100.0f, 0.0f), PhysicsMotionType::Static);
				const BodyHandle load = CreateBody(*world, glm::vec3(0.0f, 100.0f - 40.0f, 0.0f), PhysicsMotionType::Dynamic, Load);
				PhysicsRopeSettings settings = MakeSettings(40.0f);
				const RopeHandle rope = CreateRope(*world, MakeRope(top, load, settings));
				StepWorld(*world, 120);

				settings.WinchSpeed = -speed;
				REQUIRE(world->SetRopeSettings(rope, settings).has_value());
				const uint32_t ramp = static_cast<uint32_t>(std::ceil(speed / settings.WinchAcceleration / FixedDelta));
				float last = world->GetPose(load).Position.y;
				std::optional<float> lastMove;
				float largestJerk = 0.0f;
				float speedSum = 0.0f;
				float tensionSum = 0.0f;
				float expectedSum = 0.0f;
				uint32_t samples = 0;
				for (uint32_t tick = 0; tick < ramp + 360; ++tick)
				{
					REQUIRE(world->StepRopeWinch(rope, FixedDelta).has_value());
					REQUIRE(world->Step(FixedDelta, 1).has_value());
					const float y = world->GetPose(load).Position.y;
					const float move = y - last;
					if (lastMove.has_value())
						largestJerk = std::max(largestJerk, std::abs(move - *lastMove));
					lastMove = move;
					last = y;
					if (tick >= ramp + 180)
					{
						speedSum += world->GetLinearVelocity(load).y;
						const PhysicsRopeState state = world->GetRopeState(rope);
						tensionSum += state.Tension;
						expectedSum += (Load + settings.MassPerMetre * state.Length) * Gravity;
						++samples;
					}
				}
				CHECK(world->GetRopeState(rope).WinchSpeed == doctest::Approx(-speed));
				CHECK(speedSum / static_cast<float>(samples) == doctest::Approx(speed).epsilon(0.05));
				// At a steady speed the start holds the load's weight and the cable's.
				CHECK(tensionSum / static_cast<float>(samples) == doctest::Approx(expectedSum / static_cast<float>(samples)).epsilon(0.05));
				// No step: the tick's move never changes by more than the winch's move in a tick.
				CHECK(largestJerk <= speed * FixedDelta);
			}
		}

		TEST_CASE("PhysicsWorldRopes: winching never adds energy")
		{
			constexpr float Load = 300.0f;
			constexpr float Length = 30.0f;
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 100.0f, 0.0f), PhysicsMotionType::Static);
			const BodyHandle load = CreateBody(*world, glm::vec3(0.0f, 100.0f - Length, 0.0f), PhysicsMotionType::Dynamic, Load);
			// The load path's energy alone: the lightest cable, whose own weight (the cable's, half of it on each end) does no
			// measurable work.
			PhysicsRopeSettings settings = MakeSettings(Length);
			settings.MassPerMetre = MinRopeMassPerMetre;
			const RopeHandle rope = CreateRope(*world, MakeRope(top, load, settings));
			StepWorld(*world, 300);

			// The load's mechanical energy (kinetic, potential and the span's elastic energy) less the winch's work.
			const auto energy = [&world, load, rope, &settings]()
			{
				const glm::vec3 velocity = world->GetLinearVelocity(load);
				const float y = world->GetPose(load).Position.y;
				const PhysicsRopeState state = world->GetRopeState(rope);
				const double stretch = std::max(0.0, static_cast<double>(state.PathLength) - state.Length);
				const double spring = 0.5 * settings.Stiffness / state.Length * stretch * stretch;
				return 0.5 * Load * glm::dot(velocity, velocity) + static_cast<double>(Load) * Gravity * y + spring;
			};
			// The winch's work: the drum moves stretched cable, (1 + T / EA) metres of it for each metre of material; the material
			// it winds in takes its strain energy (T^2 / 2 EA a metre) onto the drum, and what it pays out brings it back.
			double work = 0.0;
			double drum = 0.0;
			double lowest = energy();
			const double tolerance = 0.001 * Load * Gravity * Length;
			for (uint32_t tick = 0; tick < 1200; ++tick)
			{
				// Reeling in at 2 m/s, then out, then in again.
				settings.WinchSpeed = tick < 400 ? -2.0f : (tick < 800 ? 2.0f : -1.0f);
				REQUIRE(world->SetRopeSettings(rope, settings).has_value());
				const float before = world->GetRopeState(rope).Length;
				const Result<float> after = world->StepRopeWinch(rope, FixedDelta);
				REQUIRE(after.has_value());
				settings.Length = *after;
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				const double tension = world->GetRopeState(rope).Tension;
				work += tension * (1.0 + tension / settings.Stiffness) * (before - *after);
				drum += 0.5 * tension * tension / settings.Stiffness * (before - *after);
				const double balance = energy() + drum - work;
				CHECK(balance <= lowest + tolerance);
				lowest = std::min(lowest, balance);
			}
		}

		TEST_CASE("PhysicsWorldRopes: a 10 kg hook under a 2,250 kg body holds its length")
		{
			constexpr float Top = 2250.0f;
			constexpr float Hook = 10.0f;
			constexpr float Length = 20.0f;
			for (const bool underside : { true, false })
			{
				CAPTURE(underside);
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 100.0f, 0.0f), PhysicsMotionType::Dynamic, Top, BoxShapeGeometry{ .HalfExtents = glm::vec3(1.0f) },
					PhysicsDofs::TranslationX | PhysicsDofs::TranslationY | PhysicsDofs::TranslationZ);
				// Hung from the top's underside, and (the W70.1 setup, kept by the W70.2 review's finding 6) from its origin.
				const float drop = underside ? 1.0f : 0.0f;
				const BodyHandle hook = CreateBody(*world, glm::vec3(0.0f, 100.0f - drop - Length, 0.0f), PhysicsMotionType::Dynamic, Hook);
				const PhysicsRopeSettings settings = MakeSettings(Length);
				PhysicsRopeDescription description = MakeRope(top, hook, settings);
				description.Anchor = glm::vec3(0.0f, -drop, 0.0f);
				const RopeHandle rope = CreateRope(*world, description);
				const float cable = settings.MassPerMetre * Length;
				for (uint32_t tick = 0; tick < 600; ++tick)
				{
					// A hover holding all of it, and a drift sideways back and forth for the middle half.
					const float side = tick >= 150 && tick < 450 ? 3000.0f * DetMath::Sin(static_cast<float>(tick) * 0.05f) : 0.0f;
					world->AddForce(top, glm::vec3(side, (Top + Hook + cable) * Gravity, 0.0f));
					REQUIRE(world->Step(FixedDelta, 1).has_value());
					const float distance = GetDistance(world->GetPose(top).Position - glm::vec3(0.0f, drop, 0.0f), world->GetPose(hook).Position);
					CHECK(std::abs(distance - Length) <= 0.01f);
				}
				CHECK(world->GetRopeState(rope).Tension == doctest::Approx(Hook * Gravity + cable * Gravity).epsilon(0.25));
			}
		}

		TEST_CASE("PhysicsWorldRopes: a rope breaks at its connected end above its BreakForce and holds below it")
		{
			constexpr float Load = 300.0f;
			for (const bool breaks : { false, true })
			{
				CAPTURE(breaks);
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 100.0f, 0.0f), PhysicsMotionType::Static);
				const float hang = 20.0f;
				const BodyHandle hung = CreateBody(*world, glm::vec3(0.0f, 100.0f - hang, 0.0f), PhysicsMotionType::Dynamic, Load);
				PhysicsRopeSettings settings = MakeSettings(20.0f);
				// Hung at the rope's length, the load drops onto its stretch: up to twice its weight at first.
				settings.BreakForce = (breaks ? 0.8f : 2.5f) * Load * Gravity;
				const RopeHandle rope = CreateRope(*world, MakeRope(top, hung, settings));
				uint32_t breakCount = 0;
				for (uint32_t tick = 0; tick < 300; ++tick)
				{
					REQUIRE(world->Step(FixedDelta, 1).has_value());
					const PhysicsRopeState state = world->GetRopeState(rope);
					if (state.Broke)
					{
						++breakCount;
						CHECK(state.BreakTension > settings.BreakForce);
						CHECK_FALSE(state.Attached);
					}
				}
				const PhysicsRopeState state = world->GetRopeState(rope);
				CHECK(breakCount == (breaks ? 1u : 0u));
				CHECK(state.Attached == !breaks);
				CHECK(world->IsRopeValid(rope));
				if (breaks)
				{
					// The load fell away; the cable hangs from its start, its free end below it.
					CHECK(world->GetPose(hung).Position.y < 100.0f - hang - 10.0f);
					const std::vector<glm::vec3> points = world->GetRopePoints(rope);
					const glm::dvec3 anchor = world->GetRopeCableAnchor(rope);
					const glm::vec3 first = glm::vec3(anchor + glm::dvec3(points.front()));
					const glm::vec3 last = glm::vec3(anchor + glm::dvec3(points.back()));
					CHECK(GetDistance(first, glm::vec3(0.0f, 100.0f, 0.0f)) < 1.0e-3f);
					CHECK(last.y < first.y - 15.0f);
					CHECK(state.Tension == 0.0f);
				}
			}
		}

		TEST_CASE("PhysicsWorldRopes: reeling in stalls while the tension exceeds WinchMaxForce")
		{
			constexpr float Load = 300.0f;
			for (const bool stalls : { true, false })
			{
				CAPTURE(stalls);
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 100.0f, 0.0f), PhysicsMotionType::Static);
				const BodyHandle hung = CreateBody(*world, glm::vec3(0.0f, 100.0f - 20.0f, 0.0f), PhysicsMotionType::Dynamic, Load);
				PhysicsRopeSettings settings = MakeSettings(20.0f);
				settings.WinchSpeed = -1.0f;
				// Above the start's tension when it reels in at the ramp's 2 m/s^2 (m (g + a)), or below its weight.
				settings.WinchMaxForce = (stalls ? 0.8f : 1.5f) * Load * Gravity;
				const RopeHandle rope = CreateRope(*world, MakeRope(top, hung, settings));
				StepWorld(*world, 120);
				for (uint32_t tick = 0; tick < 240; ++tick)
				{
					REQUIRE(world->StepRopeWinch(rope, FixedDelta).has_value());
					REQUIRE(world->Step(FixedDelta, 1).has_value());
				}
				const PhysicsRopeState state = world->GetRopeState(rope);
				if (stalls)
				{
					CHECK(state.Length == doctest::Approx(20.0f));
					CHECK(state.WinchSpeed == 0.0f);
				}
				else
				{
					CHECK(state.Length < 17.0f);
					CHECK(state.WinchSpeed == doctest::Approx(-1.0f));
				}
			}

			{
				// A heavy cable: the start holds a 250 kg load and 90 m of 1 kg/m (3,335 N), the load path its mean (2,894 N). A
				// WinchMaxForce of 3,000 N between them stalls the winch: the stall reads the start's tension.
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 100.0f, 0.0f), PhysicsMotionType::Static);
				const BodyHandle hung = CreateBody(*world, glm::vec3(0.0f, 10.0f, 0.0f), PhysicsMotionType::Dynamic, 250.0f);
				PhysicsRopeSettings settings = MakeSettings(90.0f);
				settings.MassPerMetre = 1.0f;
				settings.WinchSpeed = -1.0f;
				settings.WinchMaxForce = 3000.0f;
				const RopeHandle rope = CreateRope(*world, MakeRope(top, hung, settings));
				StepWorld(*world, 900);
				CHECK(world->GetRopeState(rope).MaxTension < settings.WinchMaxForce);
				CHECK(world->GetRopeState(rope).Tension > settings.WinchMaxForce);
				for (uint32_t tick = 0; tick < 240; ++tick)
				{
					REQUIRE(world->StepRopeWinch(rope, FixedDelta).has_value());
					REQUIRE(world->Step(FixedDelta, 1).has_value());
				}
				CHECK(world->GetRopeState(rope).Length == 90.0f);
				CHECK(world->GetRopeState(rope).WinchSpeed == 0.0f);
			}
			{
				// A running winch stalls when its load grows: reeling in at 1 m/s under 1.3 times the load's weight, the load made
				// 1.5 times heavier stops the drum and holds it; made light again, it reels in again. It starts at 0.5 m/s^2: a start
				// at a overshoots a hanging load's tension by up to about 1.7 m a at the default damping, which at 2 m/s^2 would pass
				// 1.3 times its weight and stall the winch as it starts.
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 100.0f, 0.0f), PhysicsMotionType::Static);
				const BodyHandle hung = CreateBody(*world, glm::vec3(0.0f, 100.0f - 20.0f, 0.0f), PhysicsMotionType::Dynamic, Load);
				PhysicsRopeSettings settings = MakeSettings(20.0f);
				settings.WinchSpeed = -1.0f;
				settings.WinchAcceleration = 0.5f;
				settings.WinchMaxForce = 1.3f * Load * Gravity;
				const RopeHandle rope = CreateRope(*world, MakeRope(top, hung, settings));
				StepWorld(*world, 120);
				const auto winch = [&world, rope]()
				{
					REQUIRE(world->StepRopeWinch(rope, FixedDelta).has_value());
					REQUIRE(world->Step(FixedDelta, 1).has_value());
				};
				const uint32_t ramp = static_cast<uint32_t>(std::ceil(1.0f / settings.WinchAcceleration / FixedDelta));
				for (uint32_t tick = 0; tick < ramp + 60; ++tick)
					winch();
				CHECK(world->GetRopeState(rope).WinchSpeed == doctest::Approx(-1.0f));
				REQUIRE(world->SetBodyMass(hung, 1.5f * Load, PhysicsMassOverride{}).has_value());
				uint32_t stopping = 0;
				while (world->GetRopeState(rope).WinchSpeed != 0.0f && stopping < 360)
				{
					winch();
					++stopping;
				}
				REQUIRE(world->GetRopeState(rope).WinchSpeed == 0.0f);
				const float held = world->GetRopeState(rope).Length;
				for (uint32_t tick = 0; tick < 120; ++tick)
				{
					winch();
					CHECK(std::abs(world->GetRopeState(rope).Length - held) <= 0.01f);
				}
				CHECK(world->GetRopeState(rope).WinchSpeed == 0.0f);
				REQUIRE(world->SetBodyMass(hung, Load, PhysicsMassOverride{}).has_value());
				StepWorld(*world, 120);
				for (uint32_t tick = 0; tick < 60; ++tick)
					winch();
				CHECK(world->GetRopeState(rope).WinchSpeed < 0.0f);
				CHECK(world->GetRopeState(rope).Length < held - 0.05f);
			}
		}

		TEST_CASE("PhysicsWorldRopes: a free end hangs from its start")
		{
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle top = CreateBody(*world, glm::vec3(2.0f, 50.0f, -3.0f), PhysicsMotionType::Static);
			// Heavy drag, so its swing settles.
			PhysicsRopeSettings settings = MakeSettings(12.0f);
			settings.DragCoefficient = MaxRopeDragCoefficient;
			PhysicsRopeDescription description = MakeRope(top, BodyHandle(), settings);
			description.End.Attached = false;
			// Formed sideways, so it swings down to hang.
			for (uint32_t point = 0; point <= 24; ++point)
				description.Points.push_back(glm::dvec3(2.0 + 0.5 * point, 50.0, -3.0));
			const RopeHandle rope = CreateRope(*world, description);
			StepWorld(*world, 1800);

			const PhysicsRopeState state = world->GetRopeState(rope);
			CHECK_FALSE(state.Attached);
			CHECK(state.Tension == 0.0f);
			const std::vector<glm::vec3> points = world->GetRopePoints(rope);
			const glm::dvec3 anchor = world->GetRopeCableAnchor(rope);
			const glm::vec3 last = glm::vec3(anchor + glm::dvec3(points.back()));
			CHECK(std::abs(last.x - 2.0f) < 0.5f);
			CHECK(std::abs(last.z + 3.0f) < 0.5f);
			CHECK(last.y == doctest::Approx(50.0f - 12.0f).epsilon(0.01));
			CHECK(state.End.Position.y == doctest::Approx(last.y));
		}

		TEST_CASE("PhysicsWorldRopes: a cable at rest sleeps and wakes with an end, the air or a setting")
		{
			// A load hung from a static beam: once it and the cable are still, both sleep.
			constexpr float Load = 20.0f;
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 50.0f, 0.0f), PhysicsMotionType::Static);
			const BodyHandle load = CreateBody(*world, glm::vec3(0.0f, 50.0f - 8.0f, 0.0f), PhysicsMotionType::Dynamic, Load, SphereShapeGeometry{ .Radius = 0.25f },
				PhysicsDofs::All, true);
			PhysicsRopeSettings settings = MakeSettings(8.0f);
			const RopeHandle rope = CreateRope(*world, MakeRope(top, load, settings));
			// The ends' forces in the tick before the cable last fell asleep.
			glm::vec3 startForce(0.0f);
			glm::vec3 endForce(0.0f);
			const auto settle = [&world, rope, load, &startForce, &endForce]()
			{
				for (uint32_t tick = 0; tick < 1200 && !world->GetRopeState(rope).Sleeping; ++tick)
				{
					startForce = world->GetRopeState(rope).Start.Force;
					endForce = world->GetRopeState(rope).End.Force;
					REQUIRE(world->Step(FixedDelta, 1).has_value());
				}
				const std::vector<glm::vec3> points = world->GetRopePoints(rope);
				const std::vector<glm::vec3> previous = world->GetRopePreviousPoints(rope);
				float fastest = 0.0f;
				for (size_t point = 0; point < std::min(points.size(), previous.size()); ++point)
					fastest = std::max(fastest, glm::length(points[point] - previous[point]) / FixedDelta);
				INFO("the cable's fastest point ", fastest, " m/s; the load asleep: ", world->IsSleeping(load));
				CHECK(world->GetRopeState(rope).Sleeping);
				return world->GetRopeState(rope).Sleeping;
			};
			REQUIRE(settle());
			CHECK(world->IsSleeping(load));
			// Asleep, its ends still read the load and the cable's weight they held awake.
			StepWorld(*world, 5);
			REQUIRE(world->GetRopeState(rope).Sleeping);
			CHECK(glm::length(startForce) > 0.9f * Load * Gravity);
			CHECK(glm::length(world->GetRopeState(rope).Start.Force - startForce) <= 0.01f * glm::length(startForce));
			CHECK(glm::length(world->GetRopeState(rope).End.Force - endForce) <= 0.01f * glm::length(endForce));
			CHECK(world->GetRopeState(rope).Tension == doctest::Approx(glm::length(startForce)).epsilon(0.01));

			std::vector<glm::vec3> air(world->GetRopePoints(rope).size(), glm::vec3(0.0f));

			// The air.
			std::fill(air.begin(), air.end(), glm::vec3(5.0f, 0.0f, 0.0f));
			REQUIRE(world->SetRopeAir(rope, air).has_value());
			StepWorld(*world, 1);
			CHECK_FALSE(world->GetRopeState(rope).Sleeping);
			std::fill(air.begin(), air.end(), glm::vec3(0.0f));
			REQUIRE(world->SetRopeAir(rope, air).has_value());
			REQUIRE(settle());
			// The same air again changes nothing.
			REQUIRE(world->SetRopeAir(rope, air).has_value());
			StepWorld(*world, 1);
			CHECK(world->GetRopeState(rope).Sleeping);

			// A setting.
			settings.DragCoefficient = 2.0f;
			REQUIRE(world->SetRopeSettings(rope, settings).has_value());
			CHECK_FALSE(world->GetRopeState(rope).Sleeping);
			REQUIRE(settle());

			// An end: the load pushed.
			const glm::vec3 before = world->GetRopePoints(rope).back();
			world->AddImpulse(load, glm::vec3(Load * 2.0f, 0.0f, 0.0f));
			StepWorld(*world, 2);
			CHECK_FALSE(world->GetRopeState(rope).Sleeping);
			CHECK(world->GetRopePoints(rope).back().x > before.x + 0.03f);

			// A woken cable counts its still ticks again: without gravity a slack cable between two static posts sleeps, and an air
			// too slight to move it wakes it for RopeSleepTicks ticks, not one.
			Result<Scope<PhysicsWorld>> created = PhysicsWorld::Create(PhysicsWorldSpecification{ .Gravity = glm::vec3(0.0f) });
			REQUIRE(created.has_value());
			Scope<PhysicsWorld> still = std::move(*created);
			const BodyHandle left = CreateBody(*still, glm::vec3(0.0f, 10.0f, 0.0f), PhysicsMotionType::Static);
			const BodyHandle right = CreateBody(*still, glm::vec3(5.0f, 10.0f, 0.0f), PhysicsMotionType::Static);
			const RopeHandle slack = CreateRope(*still, MakeRope(left, right, MakeSettings(6.0f)));
			StepWorld(*still, RopeSleepTicks + 5);
			REQUIRE(still->GetRopeState(slack).Sleeping);
			const std::vector<glm::vec3> breath(still->GetRopePoints(slack).size(), glm::vec3(1.0e-4f, 0.0f, 0.0f));
			REQUIRE(still->SetRopeAir(slack, breath).has_value());
			StepWorld(*still, 1);
			CHECK_FALSE(still->GetRopeState(slack).Sleeping);
		}

		TEST_CASE("PhysicsWorldRopes: the cable's drag pulls each point toward its air")
		{
			// A free cable hanging in a uniform 10 m/s horizontal air leans at the angle where the drag across it balances its
			// weight's part across it: q d U^2 cos^2 theta = w sin theta (cross-flow drag; a straight line, its tension growing
			// up from the free end).
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 50.0f, 0.0f), PhysicsMotionType::Static);
			const PhysicsRopeSettings settings = MakeSettings(10.0f);
			PhysicsRopeDescription description = MakeRope(top, BodyHandle(), settings);
			description.End.Attached = false;
			const RopeHandle rope = CreateRope(*world, description);
			for (uint32_t tick = 0; tick < 900; ++tick)
			{
				const std::vector<glm::vec3> air(world->GetRopePoints(rope).size(), glm::vec3(10.0f, 0.0f, 0.0f));
				REQUIRE(world->SetRopeAir(rope, air).has_value());
				REQUIRE(world->Step(FixedDelta, 1).has_value());
			}
			const std::vector<glm::vec3> points = world->GetRopePoints(rope);
			const glm::vec3 lean = points.back() - points.front();
			const double angle = DetMath::ATan2(static_cast<double>(lean.x), static_cast<double>(-lean.y));
			const double drag = 0.5 * RopeAirDensity * settings.DragCoefficient * 2.0 * settings.Radius * 100.0;
			const double weight = settings.MassPerMetre * Gravity;
			// drag (1 - s^2) = weight s, s = sin theta.
			const double sine = (-weight + std::sqrt(weight * weight + 4.0 * drag * drag)) / (2.0 * drag);
			const double expected = DetMath::ASin(sine);
			CHECK(angle == doctest::Approx(expected).epsilon(0.02));

			// A swing decays faster with drag: a cable released sideways swings, and its free end's peak speed over its last swings
			// falls further below its first.
			const auto decay = [](float coefficient)
			{
				Scope<PhysicsWorld> still = CreateWorld();
				const BodyHandle hold = CreateBody(*still, glm::vec3(0.0f, 50.0f, 0.0f), PhysicsMotionType::Static);
				PhysicsRopeSettings swingSettings = MakeSettings(10.0f);
				swingSettings.DragCoefficient = coefficient;
				PhysicsRopeDescription swinging = MakeRope(hold, BodyHandle(), swingSettings);
				swinging.End.Attached = false;
				for (uint32_t point = 0; point <= 20; ++point)
					swinging.Points.push_back(glm::dvec3(0.5 * point, 50.0, 0.0));
				const RopeHandle swung = CreateRope(*still, swinging);
				float first = 0.0f;
				float last = 0.0f;
				for (uint32_t tick = 0; tick < 600; ++tick)
				{
					StepWorld(*still, 1);
					const float speed = glm::length(still->GetRopeState(swung).End.Velocity);
					if (tick < 150)
						first = std::max(first, speed);
					if (tick >= 450)
						last = std::max(last, speed);
				}
				REQUIRE(first > 0.0f);
				return last / first;
			};
			const float limp = decay(0.0f);
			CAPTURE(limp);
			CHECK(decay(2.0f) < limp);
		}

		TEST_CASE("PhysicsWorldRopes: destroying a body frees its ropes' ends, and the world removes ropes before bodies")
		{
			{
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 50.0f, 0.0f), PhysicsMotionType::Dynamic, 50.0f);
				const BodyHandle hung = CreateBody(*world, glm::vec3(0.0f, 40.0f, 0.0f), PhysicsMotionType::Dynamic, 5.0f);
				const BodyHandle other = CreateBody(*world, glm::vec3(5.0f, 50.0f, 0.0f), PhysicsMotionType::Static);
				const RopeHandle rope = CreateRope(*world, MakeRope(top, hung, MakeSettings(10.0f)));
				StepWorld(*world, 10);

				world->DestroyBody(hung);
				CHECK(world->IsRopeValid(rope));
				CHECK_FALSE(world->GetRopeState(rope).Attached);
				StepWorld(*world, 10);
				CHECK(world->GetRopeState(rope).Tension == 0.0f);

				// The start's body: the cable is kept, waiting for its new start.
				world->DestroyBody(top);
				CHECK(world->IsRopeValid(rope));
				StepWorld(*world, 10);
				const std::vector<glm::vec3> points = world->GetRopePoints(rope);
				REQUIRE(points.size() >= 2);
				REQUIRE(world->SetRopeStart(rope, other, glm::vec3(0.0f)).has_value());
				StepWorld(*world, 10);
				const glm::dvec3 anchor = world->GetRopeCableAnchor(rope);
				CHECK(GetDistance(glm::vec3(anchor + glm::dvec3(world->GetRopePoints(rope).front())), glm::vec3(5.0f, 50.0f, 0.0f)) < 1.0e-3f);
			}
			{
				// A freed start re-targeted 30 m from a 10 m rope's world end forms the cable again under the attach rule: the rope
				// grows to the path, and its new start falls freely instead of being yanked.
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle first = CreateBody(*world, glm::vec3(5.0f, 30.0f, 0.0f), PhysicsMotionType::Static);
				const BodyHandle second = CreateBody(*world, glm::vec3(5.0f, 50.0f, 0.0f), PhysicsMotionType::Dynamic, 50.0f);
				const RopeHandle rope = CreateRope(*world, MakeRope(first, BodyHandle(), MakeSettings(10.0f), glm::vec3(5.0f, 20.0f, 0.0f)));
				StepWorld(*world, 5);
				world->DestroyBody(first);
				REQUIRE(world->SetRopeStart(rope, second, glm::vec3(0.0f)).has_value());
				CHECK(world->GetRopeState(rope).Length == doctest::Approx(world->GetPose(second).Position.y - 20.0f));
				CHECK(world->GetRopeState(rope).Length > 29.0f);
				StepWorld(*world, 1);
				CHECK(world->GetRopeState(rope).MaxTension < 1.0f);
				CHECK(glm::length(world->GetLinearVelocity(second)) < 1.0f);
			}
			{
				// A world destroyed with ropes between live bodies removes them first (Jolt holds their bodies' pointers).
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle a = CreateBody(*world, glm::vec3(0.0f, 50.0f, 0.0f), PhysicsMotionType::Dynamic, 50.0f);
				const BodyHandle b = CreateBody(*world, glm::vec3(0.0f, 40.0f, 0.0f), PhysicsMotionType::Dynamic, 5.0f);
				CreateRope(*world, MakeRope(a, b, MakeSettings(10.0f)));
				CreateRope(*world, MakeRope(b, BodyHandle(), MakeSettings(10.0f), glm::vec3(3.0f, 45.0f, 0.0f)));
				StepWorld(*world, 5);
				CHECK(world->GetRopeCount() == 2u);
				world.reset();
			}
		}

		TEST_CASE("PhysicsWorldRopes: random ropes and edits never reach a Jolt assert")
		{
			// Valid and invalid ropes, settings, ends, air and body edits in a seeded mix, stepped under Jolt's asserts and (in
			// Debug) its floating-point traps: every refusal is an error, every state finite. The W70.2 review's finding 13: a third
			// of the bodies are boxes of any motion type with any friction, ropes are laid over them (and along a kinematic skid's
			// top, and over another rope's span), the ropes' Friction, Collide and CollideRopes are drawn, and DestroyBody, SetBodyMass
			// with a centre-of-mass offset and SetPose aim at the bodies the cables wrap; the mix had runs, slides, folds and nodes.
			Test::SetTestCaseTimeLimit(240.0);
			Random random(0x70A1u);
			Scope<PhysicsWorld> world = CreateWorld();
			std::vector<BodyHandle> bodies;
			std::vector<RopeHandle> ropes;
			uint32_t created = 0;
			uint32_t refused = 0;
			struct LaidBox
			{
				BodyHandle Body{};
				glm::vec3 Position = glm::vec3(0.0f);
				glm::vec3 HalfExtents = glm::vec3(0.0f);
			};
			std::vector<LaidBox> boxes;
			// Each body's friction and each rope's ends and friction, to tell its wraps apart.
			std::map<uint32_t, float> frictions;
			struct RopeEnds
			{
				BodyHandle Start{};
				BodyHandle End{};
				float Friction = 0.0f;
			};
			std::map<uint32_t, RopeEnds> ends;
			uint32_t laid = 0;
			uint32_t runs = 0;
			uint32_t slides = 0;
			uint32_t folds = 0;
			uint32_t nodes = 0;
			const auto createBox = [&](PhysicsMotionType type, const glm::vec3& position, const glm::vec3& halfExtents, float friction)
			{
				BodyDescription box;
				box.Shape = CreateShape(BoxShapeGeometry{ .HalfExtents = halfExtents });
				box.MotionType = type;
				box.Pose.Position = position;
				box.Mass = static_cast<float>(random.RangeDouble(1.0, 500.0));
				box.Friction = friction;
				Result<BodyHandle> made = world->CreateBody(box);
				REQUIRE(made.has_value());
				bodies.push_back(*made);
				frictions[made->GetValue()] = friction;
				boxes.push_back(LaidBox{ .Body = *made, .Position = position, .HalfExtents = halfExtents });
				return *made;
			};
			const auto addRope = [&](const PhysicsRopeDescription& description)
			{
				Result<RopeHandle> rope = world->CreateRope(description);
				if (!rope.has_value())
				{
					++refused;
					CHECK(rope.error().GetCode() == ErrorCode::InvalidArgument);
					return;
				}
				ropes.push_back(*rope);
				ends[rope->GetValue()] = RopeEnds{ .Start = description.Body,
					.End = description.End.Attached ? description.End.ConnectedBody : BodyHandle(),
					.Friction = description.Settings.Friction };
				++created;
			};
			const auto drawFriction = [&random]()
			{
				return random.NextBool(0.3) ? 0.0f : static_cast<float>(random.RangeDouble(0.0, static_cast<double>(MaxPhysicsFriction)));
			};
			// A skid (a kinematic box with a cable along its top and over its edge to a load) and a cable over a line's span, so the
			// mix has a fold and a node to drive.
			{
				const BodyHandle skid = createBox(PhysicsMotionType::Kinematic, glm::vec3(30.0f, 10.0f, 0.0f), glm::vec3(1.0f, 0.25f, 0.5f), 0.5f);
				const BodyHandle load = CreateBody(*world, glm::vec3(31.1f, 4.0f, 0.0f), PhysicsMotionType::Dynamic, 40.0f);
				bodies.push_back(load);
				PhysicsRopeDescription folded = MakeRope(skid, load, MakeSettings(7.0f));
				folded.Settings.Friction = 0.0f;
				folded.Settings.Radius = 0.02f;
				folded.Settings.SegmentLength = 0.1f;
				folded.Anchor = glm::vec3(0.0f, 0.27f, 0.0f);
				folded.Points = { glm::dvec3(30.0, 10.27, 0.0), glm::dvec3(31.02, 10.27, 0.0), glm::dvec3(31.1, 4.0, 0.0) };
				addRope(folded);
				const BodyHandle post = CreateBody(*world, glm::vec3(-35.0f, 10.0f, 0.0f), PhysicsMotionType::Static);
				const BodyHandle holder = CreateBody(*world, glm::vec3(-25.0f, 10.0f, 0.0f), PhysicsMotionType::Static);
				bodies.push_back(post);
				bodies.push_back(holder);
				PhysicsRopeDescription line = MakeRope(post, holder, MakeSettings(10.0f));
				line.Settings.Radius = 0.02f;
				line.Settings.SegmentLength = 0.2f;
				addRope(line);
				const BodyHandle top = CreateBody(*world, glm::vec3(-30.0f, 12.0f, -3.0f), PhysicsMotionType::Static);
				const BodyHandle hung = CreateBody(*world, glm::vec3(-30.0f, 6.0f, 0.3f), PhysicsMotionType::Dynamic, 60.0f);
				bodies.push_back(top);
				bodies.push_back(hung);
				PhysicsRopeDescription over = MakeRope(top, hung, MakeSettings(7.7f));
				over.Settings.Radius = 0.02f;
				over.Settings.SegmentLength = 0.2f;
				over.Points = { glm::dvec3(-30.0, 12.0, -3.0), glm::dvec3(-30.0, 10.15, 0.0), glm::dvec3(-30.0, 6.0, 0.3) };
				addRope(over);
			}
			// Every call either succeeds or is refused as an invalid argument.
			const auto count = [&refused](const auto& result)
			{
				if (result.has_value())
					return;
				++refused;
				CHECK(result.error().GetCode() == ErrorCode::InvalidArgument);
			};
			const auto pick = [&random](auto& values)
			{
				return values[static_cast<size_t>(random.RangeInt(0, static_cast<int64_t>(values.size()) - 1))];
			};
			const auto randomSettings = [&random]()
			{
				PhysicsRopeSettings settings;
				settings.MinLength = static_cast<float>(random.RangeDouble(0.0, 5.0));
				settings.MaxLength = static_cast<float>(random.RangeDouble(1.0, 60.0));
				settings.Length = static_cast<float>(random.RangeDouble(0.0, 70.0));
				settings.WinchSpeed = static_cast<float>(random.RangeDouble(-25.0, 25.0));
				settings.WinchAcceleration = static_cast<float>(random.RangeDouble(0.0, 50.0));
				settings.WinchMaxForce = static_cast<float>(random.RangeDouble(0.0, 5000.0));
				settings.MassPerMetre = static_cast<float>(random.RangeDouble(0.0005, 5.0));
				settings.Stiffness = static_cast<float>(random.NextBool(0.1) ? 1.0e10 : random.RangeDouble(0.5, 1.0e8));
				settings.Damping = static_cast<float>(random.RangeDouble(0.0, 11.0));
				settings.BendStiffness = static_cast<float>(random.RangeDouble(0.0, 1.1));
				settings.Radius = static_cast<float>(random.RangeDouble(0.0005, 0.3));
				settings.SegmentLength = static_cast<float>(random.RangeDouble(0.03, 3.0));
				settings.DragCoefficient = static_cast<float>(random.RangeDouble(0.0, 11.0));
				settings.BreakForce = static_cast<float>(random.NextBool(0.3) ? random.RangeDouble(0.0, 3000.0) : 0.0);
				settings.CollideConnected = random.NextBool();
				settings.VelocitySteps = static_cast<uint32_t>(random.RangeInt(0, 300));
				settings.Friction = random.NextBool(0.3) ? 0.0f : static_cast<float>(random.RangeDouble(0.0, static_cast<double>(MaxPhysicsFriction)));
				settings.Collide = random.NextBool(0.8);
				settings.CollideRopes = random.NextBool(0.8);
				return settings;
			};
			// The bodies the ropes' cables wrap now (their wrap contacts on bodies).
			const auto wrapped = [&world, &ropes]()
			{
				std::vector<BodyHandle> found;
				for (const RopeHandle rope : ropes)
				{
					for (const PhysicsRopeContact& contact : world->GetRopeState(rope).Contacts)
					{
						if (contact.Wrap && contact.Body.IsValid() && std::find(found.begin(), found.end(), contact.Body) == found.end())
							found.push_back(contact.Body);
					}
				}
				return found;
			};
			for (uint32_t round = 0; round < 400; ++round)
			{
				const int64_t action = random.RangeInt(0, 13);
				if (action == 0 || bodies.size() < 3)
				{
					const auto type = static_cast<PhysicsMotionType>(random.RangeInt(0, 2));
					const glm::vec3 position = DrawPoint(random, glm::vec3(-20.0f, 0.0f, -20.0f), glm::vec3(20.0f, 40.0f, 20.0f));
					const float mass = static_cast<float>(random.RangeDouble(0.5, 3000.0));
					if (random.NextBool(1.0 / 3.0))
						static_cast<void>(createBox(type, position, DrawPoint(random, glm::vec3(0.3f), glm::vec3(2.0f)), drawFriction()));
					else
						bodies.push_back(CreateBody(*world, position, type, mass));
				}
				else if (action == 11 && !boxes.empty() && laid < 8)
				{
					++laid;
					// A cable laid from above one side of a box over its top corner and down past its far edge to a load.
					const LaidBox& box = pick(boxes);
					const glm::vec3 corner = box.Position + glm::vec3(box.HalfExtents.x, box.HalfExtents.y + 0.03f, 0.0f);
					const glm::vec3 from = box.Position + glm::vec3(-box.HalfExtents.x - 2.0f, box.HalfExtents.y + 1.0f, 0.0f);
					const glm::vec3 to = corner + glm::vec3(0.1f, -4.0f, 0.0f);
					const BodyHandle start = CreateBody(*world, from, random.NextBool() ? PhysicsMotionType::Static : PhysicsMotionType::Kinematic);
					const BodyHandle load = CreateBody(*world, to, PhysicsMotionType::Dynamic, static_cast<float>(random.RangeDouble(1.0, 300.0)));
					bodies.push_back(start);
					bodies.push_back(load);
					PhysicsRopeDescription description = MakeRope(start, load, MakeSettings(GetDistance(from, corner) + GetDistance(corner, to)));
					description.Settings.Friction = drawFriction();
					description.Settings.Radius = 0.02f;
					description.Settings.SegmentLength = 0.25f;
					description.Points = { glm::dvec3(from), glm::dvec3(corner), glm::dvec3(to) };
					addRope(description);
				}
				else if (action == 12)
				{
					// An edit aimed at a body a cable wraps: destroyed, its centre of mass moved, or teleported.
					const std::vector<BodyHandle> targets = wrapped();
					if (!targets.empty())
					{
						const BodyHandle target = pick(targets);
						const int64_t edit = random.RangeInt(0, 2);
						if (edit == 0)
						{
							world->DestroyBody(target);
							std::erase(bodies, target);
							std::erase_if(boxes, [target](const LaidBox& box)
							{
								return box.Body == target;
							});
						}
						else if (edit == 1 && world->GetMotionType(target) == PhysicsMotionType::Dynamic)
						{
							const PhysicsMassOverride offset{ .CenterOfMassOffset = DrawPoint(random, glm::vec3(-0.3f), glm::vec3(0.3f)) };
							count(world->SetBodyMass(target, static_cast<float>(random.RangeDouble(1.0, 500.0)), offset));
						}
						else
						{
							world->SetPose(target, PhysicsPose{ .Position = DrawPoint(random, glm::vec3(-20.0f, 0.0f, 0.0f), glm::vec3(20.0f, 40.0f, 0.0f)) }, true);
						}
					}
				}
				else if (action <= 2)
				{
					PhysicsRopeDescription description;
					description.Body = pick(bodies);
					description.End.Attached = random.NextBool(0.8);
					description.End.ConnectedBody = random.NextBool(0.7) ? pick(bodies) : BodyHandle();
					description.End.ConnectedAnchor = DrawPoint(random, glm::vec3(-30.0f, 0.0f, -30.0f), glm::vec3(30.0f, 50.0f, 30.0f));
					description.Anchor = DrawPoint(random, glm::vec3(-1.0f), glm::vec3(1.0f));
					description.Settings = randomSettings();
					description.Priority = random.NextU32();
					Result<RopeHandle> rope = world->CreateRope(description);
					count(rope);
					if (rope.has_value())
					{
						ropes.push_back(*rope);
						++created;
					}
				}
				else if (action == 3 && !ropes.empty())
					count(world->SetRopeSettings(pick(ropes), randomSettings()));
				else if (action == 4 && !ropes.empty())
				{
					const PhysicsRopeEndDescription end{ .ConnectedBody = random.NextBool() ? pick(bodies) : BodyHandle(),
						.ConnectedAnchor = DrawPoint(random, glm::vec3(-10.0f, 0.0f, 0.0f), glm::vec3(10.0f, 50.0f, 0.0f)),
						.Attached = random.NextBool(0.7) };
					count(world->SetRopeEnd(pick(ropes), end));
				}
				else if (action == 5 && !ropes.empty())
					count(world->StepRopeWinch(pick(ropes), FixedDelta));
				else if (action == 6 && !ropes.empty())
				{
					const RopeHandle rope = pick(ropes);
					std::vector<glm::vec3> air(world->GetRopePoints(rope).size() + (random.NextBool(0.2) ? 1 : 0),
						DrawPoint(random, glm::vec3(-30.0f, -5.0f, -30.0f), glm::vec3(30.0f, 5.0f, 30.0f)));
					count(world->SetRopeAir(rope, air));
				}
				else if (action == 7 && bodies.size() > 3)
				{
					const size_t index = static_cast<size_t>(random.RangeInt(0, static_cast<int64_t>(bodies.size()) - 1));
					world->DestroyBody(bodies[index]);
					bodies.erase(bodies.begin() + static_cast<std::ptrdiff_t>(index));
				}
				else if (action == 8 && !ropes.empty())
				{
					const RopeHandle rope = pick(ropes);
					if (random.NextBool(0.3))
					{
						world->DestroyRope(rope);
						std::erase(ropes, rope);
					}
					else
						count(world->SetRopeStart(rope, pick(bodies), glm::vec3(0.0f)));
				}
				else if (action == 9)
				{
					const BodyHandle body = pick(bodies);
					world->SetPose(body, PhysicsPose{ .Position = DrawPoint(random, glm::vec3(-20.0f, 0.0f, 0.0f), glm::vec3(20.0f, 40.0f, 0.0f)) }, true);
				}
				else if (action == 10)
				{
					const BodyHandle body = pick(bodies);
					if (world->GetMotionType(body) == PhysicsMotionType::Dynamic)
						count(world->SetBodyMass(body, static_cast<float>(random.RangeDouble(-1.0, 5000.0)), PhysicsMassOverride{}));
				}
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				// Every body stays finite on every step (the transients commit; the ropes' points below too).
				for (const BodyHandle body : bodies)
				{
					const glm::vec3 position = world->GetPose(body).Position;
					const glm::vec3 velocity = world->GetLinearVelocity(body);
					REQUIRE((std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z)));
					REQUIRE((std::isfinite(velocity.x) && std::isfinite(velocity.y) && std::isfinite(velocity.z)));
				}
				bool hadRun = false;
				bool hadSlide = false;
				bool hadFold = false;
				bool hadNode = false;
				for (const RopeHandle rope : ropes)
				{
					const PhysicsRopeState state = world->GetRopeState(rope);
					REQUIRE(std::isfinite(state.Tension));
					REQUIRE(std::isfinite(state.PathLength));
					for (const glm::vec3& point : world->GetRopePoints(rope))
						REQUIRE((std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z)));
					const RopeEnds& endsOf = ends[rope.GetValue()];
					for (const PhysicsRopeContact& contact : state.Contacts)
					{
						if (!contact.Wrap)
							continue;
						if (contact.Rope.IsValid())
						{
							hadNode = true;
							continue;
						}
						const bool endBody = contact.Body == endsOf.Start || contact.Body == endsOf.End;
						hadFold = hadFold || endBody;
						hadRun = hadRun || !endBody;
						// A frictionless wrap always slides.
						const auto friction = frictions.find(contact.Body.GetValue());
						hadSlide = hadSlide || endsOf.Friction == 0.0f || (friction != frictions.end() && friction->second == 0.0f);
					}
				}
				runs += hadRun ? 1u : 0u;
				slides += hadSlide ? 1u : 0u;
				folds += hadFold ? 1u : 0u;
				nodes += hadNode ? 1u : 0u;
			}
			// The mix made ropes, had calls refused, and drove runs, slides, folds and nodes.
			CHECK(created > 0u);
			CHECK(refused > 0u);
			MESSAGE("steps with a run ", runs, ", a slide ", slides, ", a fold ", folds, ", a node ", nodes);
			CHECK(runs > 0u);
			CHECK(slides > 0u);
			CHECK(folds > 0u);
			CHECK(nodes > 0u);
		}

		TEST_CASE("PhysicsWorldRopes: ropes given the same priorities step identically whatever order they were created in")
		{
			// `swapped`: created with each other's priorities, then given their own by SetRopePriority.
			const auto run = [](bool reversed, bool swapped)
			{
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 30.0f, 0.0f), PhysicsMotionType::Dynamic, 500.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(1.0f) });
				const BodyHandle left = CreateBody(*world, glm::vec3(-3.0f, 20.0f, 0.0f), PhysicsMotionType::Dynamic, 40.0f);
				const BodyHandle right = CreateBody(*world, glm::vec3(4.0f, 22.0f, 1.0f), PhysicsMotionType::Dynamic, 70.0f);
				PhysicsRopeDescription first = MakeRope(top, left, MakeSettings(11.0f));
				first.Priority = swapped ? 3 : 7;
				PhysicsRopeDescription second = MakeRope(top, right, MakeSettings(9.0f));
				second.Anchor = glm::vec3(0.5f, -1.0f, 0.0f);
				second.Priority = swapped ? 7 : 3;
				RopeHandle a;
				RopeHandle b;
				if (reversed)
				{
					b = CreateRope(*world, second);
					a = CreateRope(*world, first);
				}
				else
				{
					a = CreateRope(*world, first);
					b = CreateRope(*world, second);
				}
				if (swapped)
				{
					world->SetRopePriority(a, 7);
					world->SetRopePriority(b, 3);
				}
				for (uint32_t tick = 0; tick < 300; ++tick)
				{
					world->AddForce(top, glm::vec3(0.0f, 600.0f * Gravity, 0.0f));
					REQUIRE(world->Step(FixedDelta, 1).has_value());
				}
				std::vector<std::byte> bytes;
				world->AppendRopeState(a, bytes);
				world->AppendRopeState(b, bytes);
				for (const BodyHandle body : { top, left, right })
				{
					const PhysicsPose pose = world->GetPose(body);
					for (const float value : { pose.Position.x, pose.Position.y, pose.Position.z, pose.Rotation.x, pose.Rotation.w })
					{
						const auto bits = std::bit_cast<std::array<std::byte, 4>>(value);
						bytes.insert(bytes.end(), bits.begin(), bits.end());
					}
				}
				return bytes;
			};
			const std::vector<std::byte> forward = run(false, false);
			const std::vector<std::byte> backward = run(true, false);
			CHECK(forward.size() > 100u);
			CHECK(forward == backward);
			CHECK(run(false, true) == forward);

			// The cable's air is state: a world given new air after its last step hashes apart from its twin.
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 30.0f, 0.0f), PhysicsMotionType::Static);
			PhysicsRopeDescription hanging = MakeRope(top, BodyHandle(), MakeSettings(5.0f));
			hanging.End.Attached = false;
			const RopeHandle rope = CreateRope(*world, hanging);
			StepWorld(*world, 10);
			std::vector<std::byte> still;
			world->AppendRopeState(rope, still);
			const std::vector<glm::vec3> air(world->GetRopePoints(rope).size(), glm::vec3(3.0f, 0.0f, 0.0f));
			REQUIRE(world->SetRopeAir(rope, air).has_value());
			std::vector<std::byte> windy;
			world->AppendRopeState(rope, windy);
			CHECK(still != windy);
		}

		TEST_CASE("PhysicsWorldRopes: a rope between kinematic ends at (24,576, 50, 24,576) swings, sags and slides as at home")
		{
			// The same rope between kinematic ends at home and at the map's corner (each end and the ledge under it exact in float at
			// both), started sideways so it swings, sags onto the ledge and slides on it, its start drifting up at 0.05 m/s: its
			// points less the offset stay within 0.1 mm of home's. The drift is vertical at y = 50, where world floats keep 4 um;
			// the slow motion on a far axis is the swing's decay in z and the slide on the ledge, which world-space float points at
			// the corner (a 2 mm step) would freeze and jump.
			const auto run = [](const glm::vec3& offset)
			{
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle start = CreateBody(*world, offset + glm::vec3(-5.0f, 50.0f, 0.0f), PhysicsMotionType::Kinematic);
				const BodyHandle end = CreateBody(*world, offset + glm::vec3(5.0f, 50.0f, 0.0f), PhysicsMotionType::Kinematic);
				CreateBody(*world, offset + glm::vec3(0.0f, 47.5f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(1.0f, 0.5f, 3.0f) });
				PhysicsRopeDescription description = MakeRope(start, end, MakeSettings(12.0f));
				// A shape sideways from the line between the ends.
				for (uint32_t point = 0; point <= 24; ++point)
				{
					const double along = -5.0 + 10.0 * point / 24.0;
					const double out = 2.0 * DetMath::Sin(std::numbers::pi * point / 24.0);
					description.Points.push_back(glm::dvec3(offset) + glm::dvec3(along, 50.0, out));
				}
				const RopeHandle rope = CreateRope(*world, description);
				std::vector<std::vector<glm::vec3>> frames;
				for (uint32_t tick = 0; tick < 600; ++tick)
				{
					const float rise = 0.05f * static_cast<float>(tick + 1) * FixedDelta;
					world->MoveKinematic(start, PhysicsPose{ .Position = offset + glm::vec3(-5.0f, 50.0f + rise, 0.0f) }, FixedDelta);
					REQUIRE(world->Step(FixedDelta, 1).has_value());
					frames.push_back(GetRopePointsFrom(*world, rope, offset));
				}
				CHECK(world->GetRopeCableAnchor(rope) == glm::dvec3(offset.x, 0.0, offset.z));
				// It came to lie on the ledge.
				const PhysicsRopeState state = world->GetRopeState(rope);
				CHECK(std::any_of(state.Contacts.begin(), state.Contacts.end(), [](const PhysicsRopeContact& contact)
				{
					return contact.Body.IsValid();
				}));
				return frames;
			};
			const std::vector<std::vector<glm::vec3>> home = run(glm::vec3(0.0f));
			const std::vector<std::vector<glm::vec3>> corner = run(glm::vec3(24576.0f, 0.0f, 24576.0f));
			REQUIRE(home.size() == corner.size());
			float largest = 0.0f;
			float travel = 0.0f;
			for (size_t frame = 0; frame < home.size(); ++frame)
			{
				REQUIRE(home[frame].size() == corner[frame].size());
				for (size_t point = 0; point < home[frame].size(); ++point)
					largest = std::max(largest, GetDistance(home[frame][point], corner[frame][point]));
			}
			for (size_t point = 0; point < home.front().size(); ++point)
				travel = std::max(travel, GetDistance(home.front()[point], home.back()[point]));
			CHECK(largest <= 1.0e-4f);
			// It did move: it swung down from the side.
			CHECK(travel > 0.5f);
		}

		TEST_CASE("PhysicsWorldRopes: a start leaving its grid cell moves the cable anchor by whole steps and the cable steps on unchanged")
		{
			// A cable hanging from a kinematic start lifted from y = 40 past y = 256 (its anchor steps from 0 to 256 on y) against a
			// twin 128 m lower whose start never leaves its cell (its anchor stays 0), each start on exact float positions (a speed
			// ramped over 64 ticks to 1/4 m a tick): their world points stay within a float step at 512 m of each other.
			const auto run = [](float offset, glm::dvec3& anchor)
			{
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle start = CreateBody(*world, glm::vec3(0.0f, offset + 40.0f, 0.0f), PhysicsMotionType::Kinematic);
				PhysicsRopeDescription description = MakeRope(start, BodyHandle(), MakeSettings(6.0f));
				description.End.Attached = false;
				const RopeHandle rope = CreateRope(*world, description);
				float lifted = 0.0f;
				for (uint32_t tick = 0; lifted < 220.0f; ++tick)
				{
					lifted += static_cast<float>(std::min(tick + 1, 64u)) / 256.0f;
					world->MoveKinematic(start, PhysicsPose{ .Position = glm::vec3(0.0f, offset + 40.0f + lifted, 0.0f) }, FixedDelta);
					REQUIRE(world->Step(FixedDelta, 1).has_value());
				}
				anchor = world->GetRopeCableAnchor(rope);
				std::vector<glm::dvec3> points;
				for (const glm::vec3& point : world->GetRopePoints(rope))
					points.push_back(anchor + glm::dvec3(point));
				return points;
			};
			glm::dvec3 movedAnchor(0.0);
			glm::dvec3 twinAnchor(0.0);
			const std::vector<glm::dvec3> moved = run(0.0f, movedAnchor);
			const std::vector<glm::dvec3> twin = run(-128.0f, twinAnchor);
			CHECK(movedAnchor == glm::dvec3(0.0, 256.0, 0.0));
			CHECK(twinAnchor == glm::dvec3(0.0));
			REQUIRE(moved.size() == twin.size());
			const double step = 512.0 * 0x1.0p-23;
			double largest = 0.0;
			for (size_t point = 0; point < moved.size(); ++point)
			{
				largest = std::max(largest, std::abs(moved[point].x - twin[point].x));
				largest = std::max(largest, std::abs(moved[point].y - 128.0 - twin[point].y));
				largest = std::max(largest, std::abs(moved[point].z - twin[point].z));
			}
			CAPTURE(largest);
			CHECK(largest <= step);
		}

		TEST_CASE("PhysicsWorldRopes: rope descriptions, settings, ends, air and winch steps Jolt would assert on are refused, and nothing changes")
		{
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 30.0f, 0.0f), PhysicsMotionType::Static);
			const BodyHandle load = CreateBody(*world, glm::vec3(0.0f, 20.0f, 0.0f), PhysicsMotionType::Dynamic, 10.0f);
			const BodyHandle other = CreateBody(*world, glm::vec3(4.0f, 20.0f, 0.0f), PhysicsMotionType::Dynamic, 10.0f);
			const BodyHandle dead = CreateBody(*world, glm::vec3(8.0f, 20.0f, 0.0f), PhysicsMotionType::Dynamic, 10.0f);
			world->DestroyBody(dead);
			const PhysicsRopeDescription valid = MakeRope(top, load, MakeSettings(10.0f));
			const RopeHandle rope = CreateRope(*world, valid);
			StepWorld(*world, 10);
			const RopeHandle gone(rope.GetValue() + 100);

			// Everything a refusal must leave as it was: the rope count and the live rope's hash bytes, points and reading.
			const auto capture = [&world, rope]()
			{
				std::vector<std::byte> bytes;
				world->AppendRopeState(rope, bytes);
				const PhysicsRopeState state = world->GetRopeState(rope);
				std::vector<float> values = { static_cast<float>(world->GetRopeCount()), state.Length, state.Attached ? 1.0f : 0.0f, state.End.Position.x,
					state.End.Position.y, state.End.Position.z, static_cast<float>(world->GetRopeCableAnchor(rope).y) };
				for (const glm::vec3& point : world->GetRopePoints(rope))
					values.insert(values.end(), { point.x, point.y, point.z });
				for (const float value : values)
				{
					const auto valueBytes = std::bit_cast<std::array<std::byte, 4>>(value);
					bytes.insert(bytes.end(), valueBytes.begin(), valueBytes.end());
				}
				return bytes;
			};
			const std::vector<std::byte> before = capture();
			uint32_t refusals = 0;
			const auto refused = [&capture, &before, &refusals](const char* what, const auto& result)
			{
				INFO(what);
				++refusals;
				REQUIRE_FALSE(result.has_value());
				CHECK(result.error().GetCode() == ErrorCode::InvalidArgument);
				CHECK(capture() == before);
			};

			const float nan = std::numeric_limits<float>::quiet_NaN();
			const float far = 2.0f * MaxPhysicsCoordinate;
			// Settings out of their ranges, refused by CreateRope and SetRopeSettings.
			const std::vector<std::pair<const char*, std::function<void(PhysicsRopeSettings&)>>> settingsEdits = {
				{ "MinLength above MaxLength", [](PhysicsRopeSettings& s)
			{
				s.MinLength = 50.0f;
				s.MaxLength = 40.0f;
				s.Length = 45.0f;
			} },
				{ "Length below MinLength", [](PhysicsRopeSettings& s)
			{
				s.Length = 0.2f;
			} },
				{ "Length above MaxLength", [](PhysicsRopeSettings& s)
			{
				s.Length = 300.0f;
			} },
				{ "a Length not finite", [nan](PhysicsRopeSettings& s)
			{
				s.Length = nan;
			} },
				{ "MinLength below its range", [](PhysicsRopeSettings& s)
			{
				s.MinLength = 0.5f * MinRopeLength;
			} },
				{ "MaxLength above its range", [](PhysicsRopeSettings& s)
			{
				s.MaxLength = 2.0f * MaxRopeLength;
			} },
				{ "WinchSpeed", [](PhysicsRopeSettings& s)
			{
				s.WinchSpeed = -2.0f * MaxRopeWinchSpeed;
			} },
				{ "WinchAcceleration", [](PhysicsRopeSettings& s)
			{
				s.WinchAcceleration = 0.0f;
			} },
				{ "WinchMaxForce", [](PhysicsRopeSettings& s)
			{
				s.WinchMaxForce = -1.0f;
			} },
				{ "MassPerMetre", [](PhysicsRopeSettings& s)
			{
				s.MassPerMetre = 0.0f;
			} },
				{ "Stiffness", [](PhysicsRopeSettings& s)
			{
				s.Stiffness = 0.5f * MinRopeStiffness;
			} },
				{ "Damping", [](PhysicsRopeSettings& s)
			{
				s.Damping = 2.0f * MaxRopeDamping;
			} },
				{ "BendStiffness", [](PhysicsRopeSettings& s)
			{
				s.BendStiffness = 1.5f;
			} },
				{ "Radius", [](PhysicsRopeSettings& s)
			{
				s.Radius = 0.0f;
			} },
				{ "SegmentLength", [](PhysicsRopeSettings& s)
			{
				s.SegmentLength = 0.5f * MinRopeSegmentLength;
			} },
				{ "DragCoefficient", [nan](PhysicsRopeSettings& s)
			{
				s.DragCoefficient = nan;
			} },
				{ "Friction", [](PhysicsRopeSettings& s)
			{
				s.Friction = -1.0f;
			} },
				{ "BreakForce", [](PhysicsRopeSettings& s)
			{
				s.BreakForce = 2.0f * MaxRopeForce;
			} },
				{ "VelocitySteps", [](PhysicsRopeSettings& s)
			{
				s.VelocitySteps = MaxRopeSolverSteps + 1;
			} },
				{ "PositionSteps", [](PhysicsRopeSettings& s)
			{
				s.PositionSteps = MaxRopeSolverSteps + 1;
			} },
				{ "a layer beyond the table", [](PhysicsRopeSettings& s)
			{
				s.Layer = 1000;
			} },
			};
			for (const auto& [what, edit] : settingsEdits)
			{
				PhysicsRopeDescription description = valid;
				edit(description.Settings);
				refused(what, world->CreateRope(description));
				refused(what, world->SetRopeSettings(rope, description.Settings));
			}
			refused("SetRopeSettings on a dead rope", world->SetRopeSettings(gone, valid.Settings));

			// Descriptions with a bad body, end or cable.
			std::vector<glm::dvec3> tooMany(MaxRopePoints + 1, glm::dvec3(0.0, 25.0, 0.0));
			const std::vector<std::pair<const char*, std::function<void(PhysicsRopeDescription&)>>> descriptionEdits = {
				{ "no body", [](PhysicsRopeDescription& d)
			{
				d.Body = BodyHandle();
			} },
				{ "a dead body", [dead](PhysicsRopeDescription& d)
			{
				d.Body = dead;
			} },
				{ "an anchor not finite", [nan](PhysicsRopeDescription& d)
			{
				d.Anchor.x = nan;
			} },
				{ "an anchor beyond MaxPhysicsCoordinate", [far](PhysicsRopeDescription& d)
			{
				d.Anchor.y = far;
			} },
				{ "a connected anchor not finite", [nan](PhysicsRopeDescription& d)
			{
				d.End.ConnectedAnchor.z = nan;
			} },
				{ "a connected anchor beyond MaxPhysicsCoordinate", [far](PhysicsRopeDescription& d)
			{
				d.End.ConnectedAnchor.x = far;
			} },
				{ "a dead connected body", [dead](PhysicsRopeDescription& d)
			{
				d.End.ConnectedBody = dead;
			} },
				{ "both ends on one body", [top](PhysicsRopeDescription& d)
			{
				d.End.ConnectedBody = top;
			} },
				{ "one point", [](PhysicsRopeDescription& d)
			{
				d.Points = { glm::dvec3(0.0, 30.0, 0.0) };
			} },
				{ "more than MaxRopePoints points", [&tooMany](PhysicsRopeDescription& d)
			{
				d.Points = tooMany;
			} },
				{ "a point not finite", [](PhysicsRopeDescription& d)
			{
				d.Points = { glm::dvec3(0.0, 30.0, 0.0), glm::dvec3(std::numeric_limits<double>::infinity(), 20.0, 0.0) };
			} },
				{ "a point beyond MaxPhysicsCoordinate", [far](PhysicsRopeDescription& d)
			{
				d.Points = { glm::dvec3(0.0, 30.0, 0.0), glm::dvec3(0.0, 2.0 * far, 0.0) };
			} },
			};
			for (const auto& [what, edit] : descriptionEdits)
			{
				PhysicsRopeDescription description = valid;
				edit(description);
				refused(what, world->CreateRope(description));
			}

			// Ends: SetRopeEnd and SetRopeStart.
			refused("SetRopeEnd on a dead rope", world->SetRopeEnd(gone, valid.End));
			refused("SetRopeEnd to a dead body", world->SetRopeEnd(rope, PhysicsRopeEndDescription{ .ConnectedBody = dead }));
			refused("SetRopeEnd to the start's body", world->SetRopeEnd(rope, PhysicsRopeEndDescription{ .ConnectedBody = top }));
			refused("SetRopeEnd to an anchor not finite", world->SetRopeEnd(rope, PhysicsRopeEndDescription{ .ConnectedBody = other, .ConnectedAnchor = glm::vec3(nan) }));
			refused("SetRopeEnd to a point beyond MaxPhysicsCoordinate", world->SetRopeEnd(rope, PhysicsRopeEndDescription{ .ConnectedAnchor = glm::vec3(far, 0.0f, 0.0f) }));
			refused("SetRopeStart on a dead rope", world->SetRopeStart(gone, other, glm::vec3(0.0f)));
			refused("SetRopeStart to no body", world->SetRopeStart(rope, BodyHandle(), glm::vec3(0.0f)));
			refused("SetRopeStart to a dead body", world->SetRopeStart(rope, dead, glm::vec3(0.0f)));
			refused("SetRopeStart to the end's body", world->SetRopeStart(rope, load, glm::vec3(0.0f)));
			refused("SetRopeStart to an anchor not finite", world->SetRopeStart(rope, other, glm::vec3(0.0f, nan, 0.0f)));
			refused("SetRopeStart to an anchor beyond MaxPhysicsCoordinate", world->SetRopeStart(rope, other, glm::vec3(0.0f, 0.0f, far)));

			// Air and the winch.
			const size_t points = world->GetRopePoints(rope).size();
			refused("SetRopeAir on a dead rope", world->SetRopeAir(gone, std::vector<glm::vec3>(points, glm::vec3(1.0f))));
			refused("SetRopeAir with a point too many", world->SetRopeAir(rope, std::vector<glm::vec3>(points + 1, glm::vec3(1.0f))));
			refused("SetRopeAir with none", world->SetRopeAir(rope, std::vector<glm::vec3>()));
			refused("SetRopeAir with a velocity not finite", world->SetRopeAir(rope, std::vector<glm::vec3>(points, glm::vec3(nan))));
			refused("SetRopeAir with a velocity beyond MaxPhysicsCoordinate", world->SetRopeAir(rope, std::vector<glm::vec3>(points, glm::vec3(far))));
			refused("StepRopeWinch on a dead rope", world->StepRopeWinch(gone, FixedDelta));
			refused("StepRopeWinch over no time", world->StepRopeWinch(rope, 0.0f));
			refused("StepRopeWinch over a negative time", world->StepRopeWinch(rope, -FixedDelta));
			refused("StepRopeWinch over a time not finite", world->StepRopeWinch(rope, std::numeric_limits<float>::infinity()));
			CHECK(refusals == 2 * settingsEdits.size() + descriptionEdits.size() + 21);

			// The live rope still steps.
			StepWorld(*world, 10);
			CHECK(world->GetRopeState(rope).Attached);
		}

		TEST_CASE("PhysicsWorldRopes: a rope from a body turning about its centre of mass at the map's corner moves as at home")
		{
			// A kinematic start turning about its centre of mass at 0.01 rad/s, its rope's anchor 2 m off it (a sheave 0.33 mm a
			// tick), the end a world point: its points less the offset stay within 0.1 mm of home's. An attachment
			// summed in world floats at the corner (a 2 mm step) would hold still for ticks and then jump.
			const auto run = [](const glm::vec3& offset)
			{
				Scope<PhysicsWorld> world = CreateWorld();
				const glm::vec3 centre = offset + glm::vec3(-4.0f, 50.0f, 0.0f);
				const BodyHandle start = CreateBody(*world, centre, PhysicsMotionType::Kinematic);
				PhysicsRopeDescription description = MakeRope(start, BodyHandle(), MakeSettings(10.0f), offset + glm::vec3(4.0f, 46.0f, 0.0f));
				description.Anchor = glm::vec3(2.0f, 0.0f, 0.0f);
				const RopeHandle rope = CreateRope(*world, description);
				std::vector<std::vector<glm::vec3>> frames;
				for (uint32_t tick = 0; tick < 600; ++tick)
				{
					const float half = 0.5f * 0.01f * static_cast<float>(tick + 1) * FixedDelta;
					const glm::quat turn(DetMath::Cos(half), 0.0f, DetMath::Sin(half), 0.0f);
					world->MoveKinematic(start, PhysicsPose{ .Position = centre, .Rotation = turn }, FixedDelta);
					REQUIRE(world->Step(FixedDelta, 1).has_value());
					frames.push_back(GetRopePointsFrom(*world, rope, offset));
				}
				return frames;
			};
			const std::vector<std::vector<glm::vec3>> home = run(glm::vec3(0.0f));
			const std::vector<std::vector<glm::vec3>> corner = run(glm::vec3(24576.0f, 0.0f, 24576.0f));
			REQUIRE(home.size() == corner.size());
			float largest = 0.0f;
			for (size_t frame = 0; frame < home.size(); ++frame)
			{
				REQUIRE(home[frame].size() == corner[frame].size());
				for (size_t point = 0; point < home[frame].size(); ++point)
					largest = std::max(largest, GetDistance(home[frame][point], corner[frame][point]));
			}
			CAPTURE(largest);
			CHECK(largest <= 1.0e-4f);
			// The start's attachment did move: its arc over the 600 ticks is 0.2 m.
			CHECK(GetDistance(home.front().front(), home.back().front()) > 0.1f);
		}

		TEST_CASE("PhysicsWorldRopes: a new SegmentLength re-spaces the cable without moving it")
		{
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 30.0f, 0.0f), PhysicsMotionType::Static);
			PhysicsRopeSettings settings = MakeSettings(10.0f);
			PhysicsRopeDescription description = MakeRope(top, BodyHandle(), settings);
			description.End.Attached = false;
			const RopeHandle rope = CreateRope(*world, description);
			StepWorld(*world, 120);
			const glm::vec3 end = world->GetRopePoints(rope).back();
			for (const float spacing : { 0.55f, 0.45f })
			{
				CAPTURE(spacing);
				settings.SegmentLength = spacing;
				REQUIRE(world->SetRopeSettings(rope, settings).has_value());
				const std::vector<glm::vec3> respaced = world->GetRopePoints(rope);
				CHECK(respaced.size() == static_cast<size_t>(std::floor(10.0f / spacing + 0.5f)) + 1);
				CHECK(GetDistance(respaced.back(), end) <= 1.0e-3f);
				StepWorld(*world, 1);
				const std::vector<glm::vec3> stepped = world->GetRopePoints(rope);
				REQUIRE(stepped.size() == respaced.size());
				float largest = 0.0f;
				for (size_t point = 0; point < stepped.size(); ++point)
					largest = std::max(largest, GetDistance(stepped[point], respaced[point]));
				CAPTURE(largest);
				CHECK(largest <= 1.0e-3f);
			}
		}

		TEST_CASE("PhysicsWorldRopes: CollideConnected false keeps a rope's end bodies apart until it is set back")
		{
			// A box hung by a 1 m rope inside the beam it hangs from: they never touch, until the rope lets them.
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle beam = CreateBody(*world, glm::vec3(0.0f, 10.0f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(1.0f) });
			const BodyHandle box = CreateBody(*world, glm::vec3(0.0f, 9.0f, 0.0f), PhysicsMotionType::Dynamic, 5.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.5f) });
			PhysicsRopeSettings settings = MakeSettings(1.0f);
			settings.CollideConnected = false;
			const RopeHandle rope = CreateRope(*world, MakeRope(beam, box, settings));
			const auto touched = [&world, beam, box](uint32_t ticks)
			{
				bool any = false;
				for (uint32_t tick = 0; tick < ticks; ++tick)
				{
					REQUIRE(world->Step(FixedDelta, 1).has_value());
					for (const ContactEvent& contact : world->DrainContactEvents())
						any = any || (contact.BodyA == beam && contact.BodyB == box) || (contact.BodyA == box && contact.BodyB == beam);
				}
				return any;
			};
			CHECK_FALSE(touched(60));
			settings.CollideConnected = true;
			REQUIRE(world->SetRopeSettings(rope, settings).has_value());
			CHECK(touched(60));
		}

		TEST_CASE("PhysicsWorldRopes: SetShape and SetBodyMass moving a centre of mass keep a rope's attachment and path")
		{
			// A load hung from its top: a collider moved down and then a centre-of-mass offset move its centre of mass along the
			// rope's line; the attachment stays at the body's origin plus its anchor, and the path keeps its length.
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 20.0f, 0.0f), PhysicsMotionType::Static);
			const BodyHandle load = CreateBody(*world, glm::vec3(0.0f, 10.0f, 0.0f), PhysicsMotionType::Dynamic, 50.0f);
			const glm::vec3 anchor(0.0f, 0.25f, 0.0f);
			PhysicsRopeDescription description = MakeRope(top, load, MakeSettings(9.75f));
			description.End.ConnectedAnchor = anchor;
			const RopeHandle rope = CreateRope(*world, description);
			StepWorld(*world, 300);
			const float settled = world->GetRopeState(rope).PathLength;
			const auto check = [&world, rope, load, &anchor, settled]()
			{
				StepWorld(*world, 1);
				const PhysicsRopeState state = world->GetRopeState(rope);
				const PhysicsPose pose = world->GetPose(load);
				CHECK(GetDistance(state.End.Position, pose.Position + pose.Rotation * anchor) <= 1.0e-4f);
				CHECK(std::abs(state.PathLength - settled) <= 2.0e-3f);
			};
			const Result<Ref<const PhysicsShape>> lowered = PhysicsShape::Create({ .Colliders = { ColliderShapeDescription{ .Geometry = SphereShapeGeometry{ .Radius = 0.25f },
																					   .Position = glm::vec3(0.0f, -0.3f, 0.0f) } } });
			REQUIRE(lowered.has_value());
			REQUIRE(world->SetShape(load, *lowered).has_value());
			check();
			REQUIRE(world->SetBodyMass(load, 50.0f, PhysicsMassOverride{ .CenterOfMassOffset = glm::vec3(0.0f, 0.2f, 0.0f) }).has_value());
			check();
		}

		TEST_CASE("PhysicsWorldRopes: an end teleported forms the cable again at rest between its ends")
		{
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 30.0f, 0.0f), PhysicsMotionType::Static);
			const BodyHandle load = CreateBody(*world, glm::vec3(0.0f, 20.0f, 0.0f), PhysicsMotionType::Dynamic, 20.0f);
			const RopeHandle rope = CreateRope(*world, MakeRope(top, load, MakeSettings(10.0f)));
			world->SetLinearVelocity(load, glm::vec3(6.0f, 0.0f, 0.0f));
			// The cable's fastest point over the last step.
			const auto fastest = [&world, rope]()
			{
				const std::vector<glm::vec3> points = world->GetRopePoints(rope);
				const std::vector<glm::vec3> previous = world->GetRopePreviousPoints(rope);
				float speed = 0.0f;
				for (size_t point = 0; point < points.size(); ++point)
					speed = std::max(speed, GetDistance(points[point], previous[point]) / FixedDelta);
				return speed;
			};
			StepWorld(*world, 30);
			CHECK(fastest() > 2.0f);
			world->SetPose(load, PhysicsPose{ .Position = glm::vec3(4.0f, 21.0f, 0.0f) }, true);
			world->SetLinearVelocity(load, glm::vec3(0.0f));
			world->SetAngularVelocity(load, glm::vec3(0.0f));
			StepWorld(*world, 1);
			CHECK(fastest() < 0.3f);
			const glm::dvec3 cableAnchor = world->GetRopeCableAnchor(rope);
			CHECK(GetDistance(glm::vec3(cableAnchor + glm::dvec3(world->GetRopePoints(rope).back())), world->GetRopeState(rope).End.Position) <= 1.0e-3f);
		}

		TEST_CASE("PhysicsWorldRopes: re-targeting an end or a start keeps a cable in place, forms it again elsewhere and never yanks")
		{
			for (const bool start : { false, true })
			{
				CAPTURE(start);
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 30.0f, 0.0f), PhysicsMotionType::Static);
				const BodyHandle load = CreateBody(*world, glm::vec3(0.0f, 20.0f, 0.0f), PhysicsMotionType::Dynamic, 20.0f);
				const glm::vec3 near = start ? glm::vec3(1.0f, 30.0f, 0.0f) : glm::vec3(1.0f, 20.0f, 0.0f);
				const BodyHandle nearBody = CreateBody(*world, near, PhysicsMotionType::Static);
				const BodyHandle farBody = CreateBody(*world, glm::vec3(150.0f, 30.0f, 0.0f), PhysicsMotionType::Static);
				PhysicsRopeSettings settings = MakeSettings(10.0f);
				settings.MaxLength = 100.0f;
				const RopeHandle rope = CreateRope(*world, MakeRope(top, load, settings));
				StepWorld(*world, 60);
				const auto worldPoint = [&world, rope](bool first)
				{
					const std::vector<glm::vec3> points = world->GetRopePoints(rope);
					return glm::vec3(world->GetRopeCableAnchor(rope) + glm::dvec3(first ? points.front() : points.back()));
				};

				// The same place keeps the cable.
				const std::vector<glm::vec3> kept = world->GetRopePoints(rope);
				if (start)
					REQUIRE(world->SetRopeStart(rope, top, glm::vec3(0.0f)).has_value());
				else
					REQUIRE(world->SetRopeEnd(rope, PhysicsRopeEndDescription{ .ConnectedBody = load }).has_value());
				CHECK(world->GetRopePoints(rope) == kept);

				// A place 1 m off forms it again there.
				if (start)
					REQUIRE(world->SetRopeStart(rope, nearBody, glm::vec3(0.0f)).has_value());
				else
					REQUIRE(world->SetRopeEnd(rope, PhysicsRopeEndDescription{ .ConnectedBody = nearBody }).has_value());
				CHECK(GetDistance(worldPoint(start), near) <= 1.0e-3f);

				// A place 150 m off pays out to the drum's capacity.
				if (start)
					REQUIRE(world->SetRopeStart(rope, farBody, glm::vec3(0.0f)).has_value());
				else
					REQUIRE(world->SetRopeEnd(rope, PhysicsRopeEndDescription{ .ConnectedAnchor = glm::vec3(150.0f, 30.0f, 0.0f) }).has_value());
				CHECK(world->GetRopeState(rope).Length == settings.MaxLength);
			}
		}

		TEST_CASE("PhysicsWorldRopes: a stiff cable bends less than a limp one")
		{
			// A free 5 m cable released horizontally from its start: after a quarter second, its largest distance from the chord
			// between its ends.
			const auto bend = [](float stiffness)
			{
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 30.0f, 0.0f), PhysicsMotionType::Static);
				PhysicsRopeSettings settings = MakeSettings(5.0f);
				settings.BendStiffness = stiffness;
				PhysicsRopeDescription description = MakeRope(top, BodyHandle(), settings);
				description.End.Attached = false;
				for (uint32_t point = 0; point <= 10; ++point)
					description.Points.push_back(glm::dvec3(0.5 * point, 30.0, 0.0));
				const RopeHandle rope = CreateRope(*world, description);
				StepWorld(*world, 15);
				const std::vector<glm::vec3> points = world->GetRopePoints(rope);
				const glm::vec3 axis = glm::normalize(points.back() - points.front());
				float largest = 0.0f;
				for (const glm::vec3& point : points)
				{
					const glm::vec3 offset = point - points.front();
					largest = std::max(largest, glm::length(offset - glm::dot(offset, axis) * axis));
				}
				return largest;
			};
			// The field grades (the W70.2 review's finding 16): limp, half and stiff bend less in turn.
			const float limp = bend(0.0f);
			const float half = bend(0.5f);
			const float stiff = bend(1.0f);
			MESSAGE("bend distances: limp ", limp, ", half ", half, ", stiff ", stiff);
			CHECK(half < limp);
			CHECK(stiff < half);
			CHECK(stiff < 0.1f * limp);
		}

		// The body holding a pinned end touches nothing on the half of a link nearer it (decision 3D's body contacts): a load
		// sliding sideways under a hoist, its cable's end on its top face, meets the cable's last link where the end was at the
		// step's start. Carried through the link's lever to its free point, that contact's push over the free point's tiny share
		// flung the point metres and the cable then launched the load over the hoist (the session's teleport case found it,
		// W70.3).
		TEST_CASE("PhysicsWorldRopes: a contact beside a pinned end never flings the cable")
		{
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle hoist = CreateBody(*world, glm::vec3(0.0f, 20.0f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(1.0f, 0.5f, 1.0f) });
			const BodyHandle load = CreateBody(*world, glm::vec3(0.0f, 9.25f, 0.0f), PhysicsMotionType::Dynamic, 50.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.25f) });
			PhysicsRopeSettings settings = MakeSettings(10.0f);
			settings.MassPerMetre = 0.5f;
			PhysicsRopeDescription description = MakeRope(hoist, load, settings, glm::vec3(0.0f, 0.25f, 0.0f));
			description.Anchor = glm::vec3(0.0f, -0.5f, 0.0f);
			const RopeHandle rope = CreateRope(*world, description);
			world->SetLinearVelocity(load, glm::vec3(3.0f, 0.0f, 0.0f));
			const auto worldPoints = [&world, rope]()
			{
				std::vector<glm::dvec3> points;
				for (const glm::vec3& point : world->GetRopePoints(rope))
					points.push_back(world->GetRopeCableAnchor(rope) + glm::dvec3(point));
				return points;
			};
			std::vector<glm::dvec3> before = worldPoints();
			double largest = 0.0;
			for (uint32_t tick = 0; tick < 45; ++tick)
			{
				StepWorld(*world, 1);
				const std::vector<glm::dvec3> after = worldPoints();
				REQUIRE(after.size() == before.size());
				for (size_t index = 0; index < after.size(); ++index)
					largest = std::max(largest, glm::length(after[index] - before[index]));
				before = after;
				// Its swing rises at most v^2 / 2g, 0.46 m.
				CHECK(world->GetPose(load).Position.y < 9.8f);
			}
			// The cable swings with its load (about 5 cm a tick at its end), never jumping.
			CAPTURE(largest);
			CHECK(largest < 0.2);
		}

		// The W70.3 physics review's finding 1: dropping a wrapped body keeps the other spans' strains, also when another run
		// formed in the step before (it reads Continues false until the next step). A damped 100 kg load hangs on a 10 m cable at
		// a Stiffness of 10^7 N from a static beam. A kinematic bump 0.5 m below the beam bends the cable by about 1.5 degrees,
		// and a kinematic block 5 m below the beam pushes the cable 0.4 m aside and withdraws, leaving a material excess of -2.9
		// cm (the model's geometric error, which a stiff taut cable keeps; at least 1 cm, checked). In the step after the block's
		// run forms again on its way back, the bump is destroyed. Over the next 120 ticks End.Force moves by at most a quarter of
		// the load's weight in a tick (0.12 times measured: the bump's own removal straightens the path by about 0.2 mm), and the
		// excess through the drop and the step after it moves by no more than a millimetre, the most the return moves it in a
		// step (0.08 mm measured). Re-based on the cable's material (a new layout while the new run read Continues false), the
		// path dropped the whole excess at once: the cable went slack, End.Force moved by 3.1 times the weight in a tick and the
		// excess by 2.9 cm.
		TEST_CASE("PhysicsWorldRopes: dropping a wrapped body keeps the other spans' strains")
		{
			constexpr float Load = 100.0f;
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle beam = CreateBody(*world, glm::vec3(0.0f, 10.0f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.2f) });
			BodyDescription loadDescription;
			loadDescription.Shape = CreateShape(SphereShapeGeometry{ .Radius = 0.2f });
			loadDescription.MotionType = PhysicsMotionType::Dynamic;
			loadDescription.Mass = Load;
			loadDescription.LinearDamping = 1.0f;
			loadDescription.AngularDamping = 1.0f;
			loadDescription.AllowSleeping = false;
			Result<BodyHandle> created = world->CreateBody(loadDescription);
			REQUIRE(created.has_value());
			const BodyHandle load = *created;
			constexpr float BumpY = 9.5f;
			constexpr float BumpTo = -0.108f;
			const BodyHandle bump = CreateBody(*world, glm::vec3(-1.0f, BumpY, 0.0f), PhysicsMotionType::Kinematic, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.1f, 0.1f, 0.5f) });
			constexpr float PushY = 5.0f;
			constexpr float PushTo = -0.3f;
			constexpr uint32_t Half = 120;
			const BodyHandle pusher = CreateBody(*world, glm::vec3(1.0f, PushY, 0.0f), PhysicsMotionType::Kinematic, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.1f, 0.1f, 0.5f) });
			PhysicsRopeSettings settings = MakeSettings(10.0f);
			settings.Stiffness = 1.0e7f;
			settings.Friction = 0.0f;
			settings.Radius = 0.02f;
			settings.SegmentLength = 0.25f;
			const RopeHandle rope = CreateRope(*world, MakeRope(beam, load, settings));
			const float weight = Load * 9.81f;
			bool dropped = false;
			uint32_t droppedAt = 0;
			float pushX = 1.0f;
			float force = 0.0f;
			float largestChange = 0.0f;
			float excessBefore = 0.0f;
			float excessMove = 0.0f;
			for (uint32_t tick = 0; tick < 180 + 3 * Half + 240; ++tick)
			{
				// The bump moves in over the first second; from tick 180 the block pushes in and out, then comes back.
				if (!dropped)
					world->MoveKinematic(bump, PhysicsPose{ .Position = glm::vec3(std::min(-1.0f + static_cast<float>(tick + 1) / 60.0f, BumpTo), BumpY, 0.0f) }, FixedDelta);
				if (!dropped && tick >= 180)
				{
					const uint32_t phase = (tick - 179) % (2 * Half);
					const float in = static_cast<float>(phase <= Half ? phase : 2 * Half - phase) / static_cast<float>(Half);
					pushX = 1.0f + (PushTo - 1.0f) * in;
				}
				world->MoveKinematic(pusher, PhysicsPose{ .Position = glm::vec3(pushX, PushY, 0.0f) }, FixedDelta);
				const uint32_t wrapsBefore = world->GetRopeState(rope).Wraps;
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				const PhysicsRopeState state = world->GetRopeState(rope);
				const float now = glm::length(state.End.Force);
				if (dropped && tick <= droppedAt + 120)
					largestChange = std::max(largestChange, std::abs(now - force));
				if (dropped && tick == droppedAt + 1)
					excessMove = std::max(excessMove, std::abs(state.MaterialExcess - excessBefore));
				force = now;
				if (!dropped && tick >= 180 + 2 * Half && state.Wraps > wrapsBefore)
				{
					excessBefore = state.MaterialExcess;
					world->DestroyBody(bump);
					dropped = true;
					droppedAt = tick;
					excessMove = std::abs(world->GetRopeState(rope).MaterialExcess - excessBefore);
				}
			}
			REQUIRE(dropped);
			CAPTURE(excessBefore);
			CHECK(std::abs(excessBefore) >= 0.01f);
			CHECK(largestChange <= 0.25f * weight);
			CHECK(excessMove <= 0.001f);
		}

		// The W70.3 physics review's finding 2: the material excess returns only while Jolt solves the load path. A 100 kg load
		// hangs on a 10 m cable at a Stiffness of 10^7 N from a static beam. A kinematic block pushes the cable sideways and
		// withdraws, so its run forms and goes and leaves a material excess (-6.0 mm measured; at least 2 mm, checked), and the
		// load sleeps. Over 600 more steps the start's Tension and MaxTension stay within 1 % of the load's weight of what they
		// read when it slept (no change measured), and a 1 cm/s nudge wakes it with End.Force within twice its weight (0.98 times
		// measured). Returned while it slept, the excess read as a falling spring pull: 272 N over the 600 steps.
		TEST_CASE("PhysicsWorldRopes: a sleeping load's rope reads its weight while its material excess waits")
		{
			constexpr float Load = 100.0f;
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle beam = CreateBody(*world, glm::vec3(0.0f, 10.0f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.2f) });
			BodyDescription loadDescription;
			loadDescription.Shape = CreateShape(SphereShapeGeometry{ .Radius = 0.2f });
			loadDescription.MotionType = PhysicsMotionType::Dynamic;
			loadDescription.Mass = Load;
			loadDescription.LinearDamping = 1.0f;
			loadDescription.AngularDamping = 1.0f;
			Result<BodyHandle> created = world->CreateBody(loadDescription);
			REQUIRE(created.has_value());
			const BodyHandle load = *created;
			const BodyHandle pusher = CreateBody(*world, glm::vec3(1.0f, 5.0f, 0.0f), PhysicsMotionType::Kinematic, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.1f, 0.1f, 0.5f) });
			PhysicsRopeSettings settings = MakeSettings(10.0f);
			settings.Stiffness = 1.0e7f;
			settings.Friction = 0.0f;
			settings.Radius = 0.02f;
			settings.SegmentLength = 0.25f;
			const RopeHandle rope = CreateRope(*world, MakeRope(beam, load, settings));
			uint32_t wrapped = 0;
			for (uint32_t tick = 0; tick < 240; ++tick)
			{
				const float x = tick < 120 ? 1.0f - 1.1f * static_cast<float>(tick + 1) / 120.0f : -0.1f + 1.1f * static_cast<float>(tick - 119) / 120.0f;
				world->MoveKinematic(pusher, PhysicsPose{ .Position = glm::vec3(x, 5.0f, 0.0f) }, FixedDelta);
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				wrapped = std::max(wrapped, world->GetRopeState(rope).Wraps);
			}
			REQUIRE(wrapped >= 1);
			uint32_t settled = 0;
			while (!world->IsSleeping(load) && settled < 1200)
			{
				StepWorld(*world, 1);
				++settled;
			}
			REQUIRE(world->IsSleeping(load));
			const PhysicsRopeState asleep = world->GetRopeState(rope);
			CAPTURE(asleep.MaterialExcess);
			CHECK(std::abs(asleep.MaterialExcess) >= 0.002f);
			float drift = 0.0f;
			for (uint32_t tick = 0; tick < 600; ++tick)
			{
				StepWorld(*world, 1);
				const PhysicsRopeState state = world->GetRopeState(rope);
				drift = std::max({ drift, std::abs(state.Tension - asleep.Tension), std::abs(state.MaxTension - asleep.MaxTension) });
			}
			const float weight = Load * 9.81f;
			world->SetLinearVelocity(load, glm::vec3(0.01f, 0.0f, 0.0f));
			float strongest = 0.0f;
			for (uint32_t tick = 0; tick < 120; ++tick)
			{
				StepWorld(*world, 1);
				strongest = std::max(strongest, glm::length(world->GetRopeState(rope).End.Force));
			}
			CHECK(drift <= 0.01f * weight);
			CHECK(strongest <= 2.0f * weight);
		}

		// The W70.3 self-review's finding 2, tested again: a cable that lies over an edge a few centimetres from its pinned end
		// keeps clear of it. A 10 kg load hangs from a cable up a static box's left side, across its top and over its right edge
		// to an end pinned 2.5 cm past and 2 cm below that edge, on a small static body beside the box: the edge lies on the last
		// link, two thirds of it from the free point. Over 300 ticks, from the first, the cable's centreline never comes within
		// three quarters of its radius of the edge (1.85 cm of its 2 cm measured). Two rules dropped the edge: the contact on a
		// link's pinned half acted on nothing (alone, the cable lay 7 mm from the edge), and the box, its edge cutting the last
		// link deeper than a radius, read as a body holding the cable's end inside it, so its contacts with the last links were
		// dropped and they fell through its top (alone, 7.4 mm, the last two points 3 to 4 cm inside the box).
		TEST_CASE("PhysicsWorldRopes: a cable over an edge beside its pinned end keeps clear of the edge")
		{
			Scope<PhysicsWorld> world = CreateWorld();
			CreateBody(*world, glm::vec3(-0.5f, -0.5f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.5f) });
			const BodyHandle holder = CreateBody(*world, glm::vec3(0.025f, -0.02f, 0.0f), PhysicsMotionType::Static, 1.0f, SphereShapeGeometry{ .Radius = 0.002f });
			const BodyHandle load = CreateBody(*world, glm::vec3(-1.05f, -3.0f, 0.0f), PhysicsMotionType::Dynamic, 10.0f, SphereShapeGeometry{ .Radius = 0.02f });
			const std::vector<glm::dvec3> laid = { glm::dvec3(-1.05, -3.0, 0.0), glm::dvec3(-1.02, 0.02, 0.0), glm::dvec3(0.0, 0.02, 0.0), glm::dvec3(0.025, -0.02, 0.0) };
			double length = 0.0;
			for (size_t point = 1; point < laid.size(); ++point)
				length += glm::length(laid[point] - laid[point - 1]);
			PhysicsRopeSettings settings = MakeSettings(static_cast<float>(length));
			settings.Radius = 0.02f;
			settings.SegmentLength = 0.1f;
			PhysicsRopeDescription description = MakeRope(load, holder, settings);
			description.Points = laid;
			const RopeHandle rope = CreateRope(*world, description);
			// The edge runs along z through (0, 0): a link's distance from it in the xy plane.
			const auto distanceFromEdge = [](const glm::vec3& a, const glm::vec3& b)
			{
				const glm::vec2 p(a.x, a.y);
				const glm::vec2 q(b.x, b.y);
				const glm::vec2 d = q - p;
				const float t = glm::dot(d, d) > 0.0f ? std::clamp(-glm::dot(p, d) / glm::dot(d, d), 0.0f, 1.0f) : 0.0f;
				return glm::length(p + d * t);
			};
			float nearest = std::numeric_limits<float>::max();
			for (uint32_t tick = 0; tick < 300; ++tick)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				const std::vector<glm::vec3> points = GetRopePointsFrom(*world, rope, glm::vec3(0.0f));
				for (size_t point = 1; point < points.size(); ++point)
					nearest = std::min(nearest, distanceFromEdge(points[point - 1], points[point]));
			}
			CAPTURE(nearest);
			CHECK(nearest >= 0.75f * settings.Radius);
		}

		TEST_CASE("PhysicsWorldRopes: a taut hoist's start holds its load and the cable's weight, its end the load's")
		{
			constexpr float Load = 300.0f;
			constexpr float Length = 90.0f;
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 100.0f, 0.0f), PhysicsMotionType::Static);
			const BodyHandle hung = CreateBody(*world, glm::vec3(0.0f, 100.0f - Length, 0.0f), PhysicsMotionType::Dynamic, Load);
			PhysicsRopeSettings settings = MakeSettings(Length);
			settings.MassPerMetre = 1.0f;
			const RopeHandle rope = CreateRope(*world, MakeRope(top, hung, settings));
			StepWorld(*world, 900);
			const PhysicsRopeState state = world->GetRopeState(rope);
			const float cable = settings.MassPerMetre * Length * Gravity;
			CHECK(glm::length(state.Start.Force) == doctest::Approx(Load * Gravity + cable).epsilon(0.02));
			CHECK(glm::length(state.End.Force) == doctest::Approx(Load * Gravity).epsilon(0.02));
			CHECK(state.Tension == doctest::Approx(glm::length(state.Start.Force)));
			CHECK(state.MaxTension == doctest::Approx(Load * Gravity + 0.5f * cable).epsilon(0.02));
		}

		TEST_CASE("PhysicsWorldRopes: a cable laid over a box edge carries its load along the wrapped path and slides as its anchor passes")
		{
			// A kinematic start above a static ledge's top, its load hanging past the ledge's edge: the taut cable bends over the
			// edge, the load path runs along it (its length the two segments' within 1 %), and as the start moves away the cable
			// slides over the edge, the load rising, no point ever deeper in the ledge than the cable's radius.
			constexpr float Load = 50.0f;
			Scope<PhysicsWorld> world = CreateWorld();
			CreateBody(*world, glm::vec3(0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(2.0f, 1.0f, 2.0f) });
			const BodyHandle start = CreateBody(*world, glm::vec3(-1.0f, 2.0f, 0.0f), PhysicsMotionType::Kinematic);
			const glm::vec3 edge(2.0f, 1.0f, 0.0f);
			const BodyHandle hung = CreateBody(*world, glm::vec3(2.3f, -4.0f, 0.0f), PhysicsMotionType::Dynamic, Load);
			PhysicsRopeSettings settings = MakeSettings(glm::length(edge - glm::vec3(-1.0f, 2.0f, 0.0f)) + glm::length(glm::vec3(2.3f, -4.0f, 0.0f) - edge));
			settings.Friction = 0.0f;
			settings.Radius = 0.02f;
			settings.SegmentLength = 0.1f;
			PhysicsRopeDescription description = MakeRope(start, hung, settings);
			description.Points = { glm::dvec3(-1.0, 2.0, 0.0), glm::dvec3(2.0, 1.02, 0.0), glm::dvec3(2.3, -4.0, 0.0) };
			const RopeHandle rope = CreateRope(*world, description);
			StepWorld(*world, 300);

			PhysicsRopeState state = world->GetRopeState(rope);
			CHECK(state.Wraps == 1u);
			const glm::vec3 load = world->GetPose(hung).Position;
			const float wrapped = glm::length(edge - glm::vec3(-1.0f, 2.0f, 0.0f)) + glm::length(load - edge);
			CHECK(state.PathLength == doctest::Approx(wrapped).epsilon(0.01));
			const auto touchesLedge = [&state]()
			{
				return std::any_of(state.Contacts.begin(), state.Contacts.end(), [](const PhysicsRopeContact& contact)
				{
					return contact.Body.IsValid() && contact.Wrap;
				});
			};
			CHECK(touchesLedge());

			// The start moves 3 m away from the edge: the cable slides over it and the load rises by about as much.
			const float before = load.y;
			float deepest = 0.0f;
			for (uint32_t tick = 0; tick < 240; ++tick)
			{
				const float x = -1.0f - 3.0f * std::min(1.0f, static_cast<float>(tick + 1) / 180.0f);
				world->MoveKinematic(start, PhysicsPose{ .Position = glm::vec3(x, 2.0f, 0.0f) }, FixedDelta);
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				const glm::dvec3 anchor = world->GetRopeCableAnchor(rope);
				for (const glm::vec3& point : world->GetRopePoints(rope))
				{
					const glm::vec3 at = glm::vec3(anchor + glm::dvec3(point));
					if (std::abs(at.x) < 2.0f && std::abs(at.z) < 2.0f && at.y < 1.0f && at.y > -1.0f)
						deepest = std::max(deepest, std::min({ 2.0f - std::abs(at.x), 1.0f - at.y, 2.0f - std::abs(at.z) }));
				}
			}
			StepWorld(*world, 120);
			state = world->GetRopeState(rope);
			CHECK(deepest <= settings.Radius);
			CHECK(world->GetPose(hung).Position.y > before + 2.5f);
			CHECK(touchesLedge());
		}

		TEST_CASE("PhysicsWorldRopes: a wrap on an end body folds into its attachment")
		{
			// A skid: the cable leaves its start over the edge of the start's own body (a kinematic box), then hangs to a load. The
			// run on the start's body folds into the attachment: the load path starts at the edge, the cable from the anchor to
			// it off the path, so the load hangs below the edge by the rest of the length.
			constexpr float Load = 40.0f;
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle skid = CreateBody(*world, glm::vec3(0.0f, 10.0f, 0.0f), PhysicsMotionType::Kinematic, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(1.0f, 0.25f, 0.5f) });
			const BodyHandle hung = CreateBody(*world, glm::vec3(1.1f, 4.0f, 0.0f), PhysicsMotionType::Dynamic, Load);
			PhysicsRopeSettings settings = MakeSettings(7.0f);
			settings.Friction = 0.0f;
			settings.Radius = 0.02f;
			settings.SegmentLength = 0.1f;
			PhysicsRopeDescription description = MakeRope(skid, hung, settings);
			// The anchor on the skid's top, 1 m in from its edge.
			description.Anchor = glm::vec3(0.0f, 0.27f, 0.0f);
			description.Points = { glm::dvec3(0.0, 10.27, 0.0), glm::dvec3(1.02, 10.27, 0.0), glm::dvec3(1.1, 4.0, 0.0) };
			const RopeHandle rope = CreateRope(*world, description);
			StepWorld(*world, 300);

			const PhysicsRopeState state = world->GetRopeState(rope);
			CHECK(state.Wraps == 1u);
			// The path holds the fold (the 1 m along the top) and runs from the edge (1, 10.25) to the load: the length less that
			// 1 m.
			const glm::vec3 load = world->GetPose(hung).Position;
			const glm::vec3 edge(1.0f, 10.25f, 0.0f);
			CHECK(state.PathLength == doctest::Approx(glm::length(load - edge) + 1.0f).epsilon(0.02));
			CHECK(glm::length(load - edge) == doctest::Approx(state.Length - 1.0f).epsilon(0.02));
		}

		TEST_CASE("PhysicsWorldRopes: a wrap on an end body folds into an attachment on its face")
		{
			// The W70.4 physics review's finding 8: the skid's twin with its anchor on the skid's top face (y 0.25) instead of 2 cm
			// above it. An attachment lies inside its body only when its own point lies deeper than 0.1 mm, so one on the face folds
			// as one above it does: one wrap, and the path holds the fold's 1 m. Counted inside (Shape::CollidePoint holds a point on
			// a box's face), the anchor made no fold, and the path ran from it through the skid.
			constexpr float Load = 40.0f;
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle skid = CreateBody(*world, glm::vec3(0.0f, 10.0f, 0.0f), PhysicsMotionType::Kinematic, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(1.0f, 0.25f, 0.5f) });
			const BodyHandle hung = CreateBody(*world, glm::vec3(1.1f, 4.0f, 0.0f), PhysicsMotionType::Dynamic, Load);
			PhysicsRopeSettings settings = MakeSettings(7.0f);
			settings.Friction = 0.0f;
			settings.Radius = 0.02f;
			settings.SegmentLength = 0.1f;
			PhysicsRopeDescription description = MakeRope(skid, hung, settings);
			description.Anchor = glm::vec3(0.0f, 0.25f, 0.0f);
			description.Points = { glm::dvec3(0.0, 10.25, 0.0), glm::dvec3(1.02, 10.27, 0.0), glm::dvec3(1.1, 4.0, 0.0) };
			const RopeHandle rope = CreateRope(*world, description);
			StepWorld(*world, 300);

			const PhysicsRopeState state = world->GetRopeState(rope);
			CHECK(state.Wraps == 1u);
			const glm::vec3 load = world->GetPose(hung).Position;
			const glm::vec3 edge(1.0f, 10.25f, 0.0f);
			CHECK(state.PathLength == doctest::Approx(glm::length(load - edge) + 1.0f).epsilon(0.02));
			CHECK(glm::length(load - edge) == doctest::Approx(state.Length - 1.0f).epsilon(0.02));
		}

		TEST_CASE("PhysicsWorldRopes: a cable bent over a Dynamic body presses it with T (u_in - u_out)")
		{
			// A frictionless cable from a static anchor over a Dynamic box's top edge to a hanging load: the box, held by a fixed
			// joint to the world, takes the load path's pull at the bend, T (u_out - u_in) toward the inside of the bend, which the
			// joint holds with the box's weight.
			constexpr float Load = 100.0f;
			constexpr float Box = 20.0f;
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle anchor = CreateBody(*world, glm::vec3(-5.0f, 1.5f, 0.0f), PhysicsMotionType::Static);
			const BodyHandle box = CreateBody(*world, glm::vec3(0.0f), PhysicsMotionType::Dynamic, Box, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.5f) });
			PhysicsJointDescription joint;
			joint.Type = PhysicsJointType::Fixed;
			joint.Body = box;
			const Result<JointHandle> held = world->CreateJoint(joint);
			REQUIRE(held.has_value());
			const BodyHandle hung = CreateBody(*world, glm::vec3(0.52f, -5.0f, 0.0f), PhysicsMotionType::Dynamic, Load);
			PhysicsRopeSettings settings = MakeSettings(5.6f + 5.5f);
			settings.Friction = 0.0f;
			settings.Radius = 0.02f;
			settings.SegmentLength = 0.1f;
			PhysicsRopeDescription description = MakeRope(anchor, hung, settings);
			description.Points = { glm::dvec3(-5.0, 1.5, 0.0), glm::dvec3(0.52, 0.52, 0.0), glm::dvec3(0.52, -5.0, 0.0) };
			const RopeHandle rope = CreateRope(*world, description);
			StepWorld(*world, 300);

			const PhysicsRopeState state = world->GetRopeState(rope);
			REQUIRE(state.Wraps == 1u);
			const glm::vec3 corner(0.5f, 0.5f, 0.0f);
			const glm::vec3 in = glm::normalize(corner - glm::vec3(-5.0f, 1.5f, 0.0f));
			const glm::vec3 out = glm::normalize(world->GetPose(hung).Position - corner);
			// The load path's tension at the bend (one frictionless span: the same on both sides).
			const glm::vec3 press = state.MaxTension * (out - in);
			const glm::vec3 holding = press + glm::vec3(0.0f, -Box * Gravity, 0.0f);
			CHECK(state.Tension == doctest::Approx(Load * Gravity).epsilon(0.03));
			CHECK(world->GetJointState(*held).Force == doctest::Approx(glm::length(holding)).epsilon(0.05));
		}

		TEST_CASE("PhysicsWorldRopes: a wrap holds until its sides' tensions part by e^(mu theta), then slips")
		{
			// A cable over a static table from a 100 kg load on its left, across its top, to a load on its right whose mass grows
			// by 0.1 % a tick from rest: the run over both edges (theta pi) holds while the right's weight is under e^(mu pi) times
			// the left's and slips past it, within 2 %; with Friction 0 it slides as one span at once. A slip shows as the right
			// load sinking at 5 mm/s: a slide's acceleration grows with the mass's excess, about 1 % of it after 11 ticks. (The
			// cable's own 0.9 kg, half of it on each end, puts the loads' ratio at the slip 0.4 % above its sides' tensions'.)
			constexpr float Load = 100.0f;
			const auto slipRatio = [](float friction)
			{
				Scope<PhysicsWorld> world = CreateWorld();
				CreateBody(*world, glm::vec3(0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(1.0f, 0.5f, 1.0f) });
				const BodyHandle left = CreateBody(*world, glm::vec3(-1.05f, -3.0f, 0.0f), PhysicsMotionType::Dynamic, Load, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.02f) });
				const BodyHandle right = CreateBody(*world, glm::vec3(1.05f, -3.0f, 0.0f), PhysicsMotionType::Dynamic, Load, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.02f) });
				PhysicsRopeSettings settings = MakeSettings(3.5f + 2.1f + 3.5f);
				settings.Friction = friction;
				settings.Radius = 0.02f;
				settings.SegmentLength = 0.1f;
				PhysicsRopeDescription description = MakeRope(left, right, settings);
				// Laid over the table: up the left side, across the top, down the right.
				description.Points = { glm::dvec3(-1.05, -3.0, 0.0), glm::dvec3(-1.03, 0.52, 0.0), glm::dvec3(0.0, 0.52, 0.0), glm::dvec3(1.03, 0.52, 0.0),
					glm::dvec3(1.05, -3.0, 0.0) };
				CreateRope(*world, description);
				StepWorld(*world, 240);
				// From rest: the settling's last drift (a frictionless span's loads balance anywhere) set to zero.
				for (const BodyHandle load : { left, right })
				{
					world->SetLinearVelocity(load, glm::vec3(0.0f));
					world->SetAngularVelocity(load, glm::vec3(0.0f));
				}
				float mass = Load;
				for (uint32_t tick = 0; tick < 6000; ++tick)
				{
					if (world->GetLinearVelocity(right).y < -0.005f)
						return mass / Load;
					mass *= 1.001f;
					REQUIRE(world->SetBodyMass(right, mass, PhysicsMassOverride{}).has_value());
					REQUIRE(world->Step(FixedDelta, 1).has_value());
				}
				return 0.0f;
			};
			// mu = sqrt(0.5 x 0.5) on the table's default friction.
			const float expected = DetMath::Exp(0.5f * std::numbers::pi_v<float>);
			CHECK(slipRatio(0.5f) == doctest::Approx(expected).epsilon(0.02));
			CHECK(slipRatio(0.0f) < 1.02f);
		}

		// The rail variant's run through tick 600: the wound post (MakeWoundPost) at `ratio` times its hold, its pulled body on a
		// rail along the post's face (translation X only, WoundRailZ), its helix's corners `corner` off the post's centre.
		struct WoundSlide
		{
			bool Holds = false;
			std::vector<float> Positions{};
			bool Slack = false;
			float Expected = 0.0f;
			float Fastest = 0.0f;
			float Strongest = 0.0f;
			float TakeUp = -1.0f;
			bool Arrived = false;
			float HeldDrift = 0.0f;
			uint32_t Wraps = 0;
			// The bodies' kinetic energy less the pulls' work so far, largest; with the cable's from tick 30; the bodies' through
			// the arrival less their energy when it began and the pulls' work since; the bodies' gain in one tick less the pulls'
			// work in it; the bodies' and the cable's from tick 0.
			double BodiesExcess = -std::numeric_limits<double>::max();
			double SystemExcess = -std::numeric_limits<double>::max();
			double ArrivalExcess = -std::numeric_limits<double>::max();
			double TickGain = -std::numeric_limits<double>::max();
			double WholeExcess = -std::numeric_limits<double>::max();
			// The load path's material excess: its largest size and its largest move in a tick; the rope's Length.
			float LargestExcess = 0.0f;
			float LargestChange = 0.0f;
			float Length = 0.0f;
		};

		WoundSlide SlideWoundPost(float ratio, double corner)
		{
			WoundSlide slide;
			WoundPost post = MakeWoundPost(ratio, PhysicsDofs::TranslationX, WoundRailZ, corner);
			PhysicsWorld& world = *post.World;
			slide.Expected = post.Acceleration;
			float settled = 0.0f;
			float pulledFrom = world.GetPose(post.Pulled).Position.x;
			float heldFrom = world.GetPose(post.Held).Position.x;
			std::vector<glm::vec3> cableFrom = GetRopePointsFrom(world, post.Rope, glm::vec3(0.0f));
			double work = 0.0;
			double arrivalEnergy = 0.0;
			double arrivalWork = 0.0;
			double bodiesBefore = 0.0;
			float materialExcess = 0.0f;
			for (uint32_t tick = 0; tick < 600; ++tick)
			{
				if (tick == 300)
					settled = world.GetPose(post.Held).Position.x;
				StepWoundPost(post);
				slide.Positions.push_back(world.GetPose(post.Held).Position.x);
				// The pulls' work, the bodies' kinetic energy and the cable's.
				const float pulledAt = world.GetPose(post.Pulled).Position.x;
				const float heldAt = world.GetPose(post.Held).Position.x;
				const double tickWork = static_cast<double>(-WoundPull * (pulledAt - pulledFrom)) + static_cast<double>(post.Hold * (heldAt - heldFrom));
				work += tickWork;
				pulledFrom = pulledAt;
				heldFrom = heldAt;
				const glm::vec3 pulledVelocity = world.GetLinearVelocity(post.Pulled);
				const glm::vec3 heldVelocity = world.GetLinearVelocity(post.Held);
				const double bodies = 0.5 * static_cast<double>(WoundMass)
					* (static_cast<double>(glm::dot(pulledVelocity, pulledVelocity)) + static_cast<double>(glm::dot(heldVelocity, heldVelocity)));
				const std::vector<glm::vec3> cableAt = GetRopePointsFrom(world, post.Rope, glm::vec3(0.0f));
				const double cable = GetCableKineticEnergy(cableFrom, cableAt, post.MassPerMetre);
				cableFrom = cableAt;
				slide.BodiesExcess = std::max(slide.BodiesExcess, bodies - work);
				slide.TickGain = std::max(slide.TickGain, bodies - bodiesBefore - tickWork);
				bodiesBefore = bodies;
				slide.WholeExcess = std::max(slide.WholeExcess, bodies + cable - work);
				if (tick >= 30)
					slide.SystemExcess = std::max(slide.SystemExcess, bodies + cable - work);

				const PhysicsRopeState state = world.GetRopeState(post.Rope);
				slide.LargestChange = std::max(slide.LargestChange, std::abs(state.MaterialExcess - materialExcess));
				materialExcess = state.MaterialExcess;
				slide.LargestExcess = std::max(slide.LargestExcess, std::abs(state.MaterialExcess));
				if (tick >= 60 && tick <= 180 && (state.Tension <= 0.0f || glm::length(state.End.Force) < 0.5f * WoundPull))
					slide.Slack = true;
				const float time = static_cast<float>(tick + 1) * FixedDelta;
				const float fastest = std::max(glm::length(pulledVelocity), glm::length(heldVelocity));
				if (tick >= 60)
					slide.Fastest = std::max(slide.Fastest, fastest / (post.Acceleration * time));
				else
					slide.TakeUp = std::max(slide.TakeUp, fastest - 1.2f * post.Acceleration * time);
				if (!slide.Arrived && pulledAt >= WoundArrival)
				{
					slide.Arrived = true;
					arrivalEnergy = bodies;
					arrivalWork = work;
				}
				if (slide.Arrived)
					slide.ArrivalExcess = std::max(slide.ArrivalExcess, bodies - arrivalEnergy - (work - arrivalWork));
				else if (tick >= 60)
					slide.Strongest = std::max(slide.Strongest, glm::length(state.End.Force) / post.Hold);
			}
			slide.Wraps = world.GetRopeState(post.Rope).Wraps;
			slide.Length = world.GetRopeState(post.Rope).Length;
			slide.HeldDrift = std::abs(slide.Positions[599] - slide.Positions[499]);
			// Holding: once the cable has taken up its first pull, the held body stays within 5 cm over the last 300 ticks.
			slide.Holds = std::abs(world.GetPose(post.Held).Position.x - settled) < 0.05f;
			return slide;
		}

		TEST_CASE("PhysicsWorldRopes: a cable wound twice round a post holds e^(4 pi mu) times its free end's pull")
		{
			// The wound post (MakeWoundPost), its pulled body on a rail along the post's face (translation X only), so it reaches
			// the post's corner and stops there: the cable stays wound by design (the free body swings round the post and unwinds
			// it, the case after this). The rail runs 3 cm off the cable's line, its body 3 cm clear of the face: at 1 cm, inside
			// Jolt's speculative contact distance (2 cm), the body passing the post's near corner edge met a contact whose normal
			// pointed off that edge, which took 0.48 m/s off it and off the held body through the cable (2.47 times the heavy pull),
			// though the two never touch. It holds while the harder pull is under e^(4 pi mu) times the free end's, and slips above
			// it. Both pulls start at once on a cable laid without tension, so it takes up its first pull by sliding a little; the
			// hold is read over the last 300 of 600 ticks. Above it the slide runs smoothly (the W70.2 review's finding 2: decision
			// 3C's amended row keeps a sliding span's material, and the run sticks again only when its flow stops): the held body
			// moves on every tick from tick 60 to 180, at the ideal capstan's acceleration (F2 - E F1) / (m2 + E m1) within 20 %
			// (the bodies' masses: a taut cable gives its ends its weight and drag, not its inertia, decision 3D), and neither end's
			// pull ever drops to nothing (the start's tension above 0, the end's force above half the light pull, its drag a few
			// hundredths of a newton). Read through tick 600 (the transients commit), the pulled body reaching the corner: no body
			// is faster than 1.2 a t + 0.01 m/s while the cable takes up its pull (ticks 0 to 59, 0.009 m/s over measured) nor than
			// the slide's 1.2 a t after it; the end's force stays within 1.2 times the heavy pull on every tick until the arrival
			// (1.04 times measured), which begins when the pulled body comes within 0.1 m of the corner's contact point, the first
			// segment then 17 degrees off the rail. From there the cable's turn round the corner slows its flow (the held body
			// follows at the pulled body's speed times the cosine of that angle), so the cable decelerates the held body: 1.32 to
			// 4.1 times the heavy pull over ticks 275 to 278, the kinematics of the arrival rather than a step of the model, which
			// the energy bounds prove: the bodies' kinetic energy never passes the pulls' work by more than 0.01 J over the whole
			// run, nor, through the arrival, their kinetic energy when it began plus the pulls' work since; with the cable's own
			// kinetic energy from tick 30 neither (7 mJ measured, holding). Before tick 30 the cable carries what the helix laid
			// tight gives it (WoundTightCorner): its links' chords cut the post's corners inside the cable's radius, its first
			// substeps push them out without velocity (decision 3D's projections), and its links then pull it back to its length,
			// 0.285 J over the pulls' work at tick 0, under 0.01 J from tick 30. The fixture's start is not a resting state, so the
			// window starts at the first tick from which the bound holds with a margin. At tick 600 the cable is still wound and the
			// held body at rest.
			const auto holds = [](float ratio)
			{
				return SlideWoundPost(ratio, WoundTightCorner);
			};
			const WoundSlide holding = holds(0.9f);
			CHECK(holding.Holds);
			CHECK(holding.Wraps >= 1u);
			const WoundSlide slipping = holds(1.1f);
			// It slid until the pulled body reached the post's corner (and so held over the last 300 ticks, stopped there).
			CHECK(slipping.Arrived);
			for (uint32_t tick = 61; tick <= 180; ++tick)
			{
				CAPTURE(tick);
				CHECK(slipping.Positions[tick] > slipping.Positions[tick - 1]);
			}
			const float interval = 60.0f * FixedDelta;
			const float acceleration = (slipping.Positions[180] - 2.0f * slipping.Positions[120] + slipping.Positions[60]) / (interval * interval);
			CAPTURE(acceleration);
			CAPTURE(slipping.Expected);
			CHECK(acceleration == doctest::Approx(slipping.Expected).epsilon(0.2));
			CHECK_FALSE(slipping.Slack);
			CHECK(slipping.TakeUp <= 0.01f);
			CHECK(slipping.Fastest <= 1.2f);
			CHECK(slipping.Strongest <= 1.2f);
			CHECK(slipping.Wraps >= 1u);
			CHECK(slipping.HeldDrift < 0.01f);
			for (const WoundSlide* slide : { &holding, &slipping })
			{
				CHECK(slide->BodiesExcess <= 0.01);
				CHECK(slide->SystemExcess <= 0.01);
				CHECK(slide->TickGain <= 0.5);
			}
			CHECK(slipping.ArrivalExcess <= 0.01);
		}

		TEST_CASE("PhysicsWorldRopes: a slack span stays slack as a sticking run's edge hops")
		{
			// The W70.3 physics review's finding 4, in the rail variant at 1.1 times its hold with its helix laid loose
			// (WoundLooseCorner: the cable 1.9 cm off the post's faces, longer than its tight wrap, so it starts slack). Its runs
			// stick while both their sides are slack, and as the pulls draw the cable onto the post a sticking run's exit hops 0.35 m
			// of material in one step (tick 3). On the same layout a slack segment keeps its slack across such a hop: following the
			// break's move along the cable, the held side read taut by most of it, and at EA 10^6 the bodies went 750 J over the
			// pulls' work, 271 J in one tick. The hop's 0.35 m goes into the load path's material excess, which the backstop holds
			// at 3 % of Length (0.319 m, on a slack segment, so no step) until the slide returns it. Read through tick 600: the
			// bodies' kinetic energy never passes the pulls' work by 0.01 J (-0.052 J measured), nor gains 0.5 J over it in a tick
			// (0.029 J); with the cable's from tick 0, by 0.15 J (0.125 J: the take-up of the loose lay, against the tight lay's
			// 0.285 J at tick 0); the excess stays within the backstop; at tick 600 the cable is still wound and the held body at
			// rest. A design where a box tilted under a slack cable made no hop at a sharp bend: an edge hops where a bend appears or
			// vanishes, so the path's error there is nearly nothing.
			const WoundSlide slide = SlideWoundPost(1.1f, WoundLooseCorner);
			CAPTURE(slide.BodiesExcess);
			CAPTURE(slide.WholeExcess);
			CAPTURE(slide.TickGain);
			CAPTURE(slide.LargestExcess);
			CHECK(slide.Arrived);
			CHECK(slide.BodiesExcess <= 0.01);
			CHECK(slide.WholeExcess <= 0.15);
			CHECK(slide.TickGain <= 0.5);
			CHECK(slide.LargestExcess <= RopeExcessBackstop * slide.Length + 1.0e-5f);
			CHECK(slide.Wraps >= 1u);
			CHECK(slide.HeldDrift < 0.01f);
		}

		// The free variant's run through tick 600: the wound post at 1.1 times its hold (MakeWoundPost), its pulled body free and
		// its attachment `anchorX` along +x from its centre. The pulled body slides toward the post, reaches its corner at about
		// 1.8 m/s and swings round it following its cable, each corner it passes unwrapping a quarter turn, so the cable comes off
		// the post (a tetherball's physics). Its layouts flip as the cable lies along the post and the body (runs splitting and
		// merging), and each keeps its spans' strains.
		struct FreeWoundRun
		{
			bool Reached = false;
			std::optional<uint32_t> Unwound{};
			// The end's force over the heavy pull, largest, and over the light pull, smallest, while the body slides to the corner:
			// over the heavy pull on the ticks Jolt adds a contact between the pulled body and the post (their count), and on the
			// others.
			float Sliding = 0.0f;
			float Slackest = std::numeric_limits<float>::max();
			float ContactSliding = 0.0f;
			uint32_t ContactTicks = 0;
			// The bodies' kinetic energy less the pulls' work so far, largest; with the cable's on slack ticks from tick 3; and the
			// bodies' gain in one tick less the pulls' work in it, largest.
			double BodiesExcess = -std::numeric_limits<double>::max();
			double SlackExcess = -std::numeric_limits<double>::max();
			double TickGain = -std::numeric_limits<double>::max();
			// The load path's material excess: its largest size, its largest move in a tick, and the ticks it moved by more than
			// the run's whip distance.
			float LargestExcess = 0.0f;
			float LargestChange = 0.0f;
			uint32_t WhipEvents = 0;
		};

		FreeWoundRun RunFreeWoundPost(float anchorX, float whip)
		{
			FreeWoundRun run;
			WoundPost post = MakeWoundPost(1.1f, PhysicsDofs::All, 0.28f, WoundTightCorner, anchorX);
			PhysicsWorld& world = *post.World;
			glm::vec3 pulledFrom = world.GetPose(post.Pulled).Position;
			glm::vec3 heldFrom = world.GetPose(post.Held).Position;
			std::vector<glm::vec3> cableFrom = GetRopePointsFrom(world, post.Rope, glm::vec3(0.0f));
			double work = 0.0;
			double bodiesBefore = 0.0;
			float materialExcess = 0.0f;
			for (uint32_t tick = 0; tick < 600; ++tick)
			{
				StepWoundPost(post);
				// Whether Jolt added a contact between the pulled body and the post in the step.
				const std::vector<ContactEvent> events = world.DrainContactEvents();
				const bool contactAdded = std::any_of(events.begin(), events.end(), [&post](const ContactEvent& event)
				{
					return event.Kind == ContactEventKind::Added
						&& ((event.BodyA == post.Pulled && event.BodyB == post.Post) || (event.BodyA == post.Post && event.BodyB == post.Pulled));
				});
				const glm::vec3 pulledAt = world.GetPose(post.Pulled).Position;
				const glm::vec3 heldAt = world.GetPose(post.Held).Position;
				const double tickWork = static_cast<double>(-WoundPull * (pulledAt.x - pulledFrom.x)) + static_cast<double>(post.Hold * (heldAt.x - heldFrom.x));
				work += tickWork;
				pulledFrom = pulledAt;
				heldFrom = heldAt;
				const glm::vec3 pulledVelocity = world.GetLinearVelocity(post.Pulled);
				const glm::vec3 heldVelocity = world.GetLinearVelocity(post.Held);
				const double bodies = 0.5 * static_cast<double>(WoundMass)
					* (static_cast<double>(glm::dot(pulledVelocity, pulledVelocity)) + static_cast<double>(glm::dot(heldVelocity, heldVelocity)));
				const std::vector<glm::vec3> cableAt = GetRopePointsFrom(world, post.Rope, glm::vec3(0.0f));
				const double cable = GetCableKineticEnergy(cableFrom, cableAt, post.MassPerMetre);
				cableFrom = cableAt;
				const PhysicsRopeState state = world.GetRopeState(post.Rope);
				run.BodiesExcess = std::max(run.BodiesExcess, bodies - work);
				run.TickGain = std::max(run.TickGain, bodies - bodiesBefore - tickWork);
				bodiesBefore = bodies;
				if (tick >= 3 && state.MaxTension <= 1.0e-3f)
					run.SlackExcess = std::max(run.SlackExcess, bodies + cable - work);
				const float change = std::abs(state.MaterialExcess - materialExcess);
				run.LargestChange = std::max(run.LargestChange, change);
				run.WhipEvents += change > whip ? 1u : 0u;
				materialExcess = state.MaterialExcess;
				run.LargestExcess = std::max(run.LargestExcess, std::abs(state.MaterialExcess));
				const float force = glm::length(state.End.Force);
				const bool onPost = std::any_of(state.Contacts.begin(), state.Contacts.end(), [&post](const PhysicsRopeContact& contact)
				{
					return contact.Wrap && contact.Body == post.Post;
				});
				if (!onPost && !run.Unwound.has_value())
					run.Unwound = tick;
				run.Reached = run.Reached || pulledAt.x >= WoundPostHalfWidth;
				if (tick >= 60 && !run.Reached)
				{
					run.Slackest = std::min(run.Slackest, force / WoundPull);
					if (contactAdded)
					{
						run.ContactSliding = std::max(run.ContactSliding, force / post.Hold);
						++run.ContactTicks;
					}
					else
						run.Sliding = std::max(run.Sliding, force / post.Hold);
				}
			}
			return run;
		}

		TEST_CASE("PhysicsWorldRopes: a light body dragged to a post by its sliding cable swings round it and unwinds it, never yanked")
		{
			// The free variant (RunFreeWoundPost), its attachments at the bodies' centres, so neither folds. Without the layouts'
			// strain carry the held body was pulled at 2 times its 19.3 N, the cable then went slack, and once round the corner the
			// end's 1,789 N threw the free body at 32 m/s (the transients commit). Read through tick 600, the cable leaving the post
			// first at tick 433:
			// - while the pulled body slides toward the corner, the end's force stays within 1.2 times the heavy pull (1.087
			//   measured) and above half the light one, but on the one tick Jolt adds a contact between the pulled body and the
			//   post (259), where it stays within 1.35 times (1.313): the body passes the post's near corner edge 1.4 cm off the
			//   face, inside Jolt's speculative contact distance (mSpeculativeContactDistance, 2 cm), and a contact whose normal
			//   points off that edge takes 0.11 m/s off it (the rail variant's at 1 cm), so the cable pulls the held body harder
			//   for the tick. It is Jolt's contact, not the rope: at a 5 mm speculative distance the same run reads 1.07 (ADR 0094's
			//   runs' edges record). The contact then holds while the body slides along the face within that distance;
			// - the bodies' kinetic energy never passes the pulls' work so far by more than 0.01 J (-0.001 J measured), nor gains
			//   more than 0.5 J over the pulls' work in any one tick (0.214 J measured). The second is the check for a yank: by the
			//   time the cable unwinds, the capstan has dissipated 58 to 76 J of the work, which hides a yank from the first (a
			//   load path whose stretch stepped by a run's lift gained 3.8 J in a tick there and passed it). The cable's own energy
			//   counts on slack ticks from tick 3 (the tight helix's take-up before); this cable never goes slack from tick 3;
			// - the load path's material excess, the model's geometric error, moves by at most 5.5 cm a tick but on its whip ticks,
			//   as the cable comes off the post, and stays within 0.25 m (0.217 m measured: after the whip it sits about 2 % of Length
			//   above the cable's until a slack or sliding phase returns it); its whip ticks, the ticks it moves by more than 5.5 cm,
			//   number at most 3, each within 0.2 m (3 measured, the largest 0.183 m), the hooked variant's structure. The bounds were
			//   5.5 cm on every tick and no whip tick (5.11 cm measured), and 4.5 cm (4.07 cm) before a sticking run's contacts held
			//   the cable across it by Coulomb's cone of its press (W70.4's lateral creep fix). A tetherball's whip is chaotic, so a
			//   single tick's bound measured its trajectory, not the model (the lead's decision at W70.4's pull): the load path's
			//   pull on its runs, 21 pulls of 0.04 to 1.2 N in the 600 ticks on a 10 to 14 N cable, moved the largest tick between
			//   5.6 and 18.3 cm across seven variants of the pull, while every energy check read as before. The energy checks stay
			//   strict and unchanged.
			const FreeWoundRun run = RunFreeWoundPost(0.0f, 0.055f);
			CAPTURE(run.Sliding);
			CAPTURE(run.ContactSliding);
			CAPTURE(run.ContactTicks);
			CAPTURE(run.BodiesExcess);
			CAPTURE(run.SlackExcess);
			CAPTURE(run.TickGain);
			CAPTURE(run.LargestExcess);
			CAPTURE(run.LargestChange);
			CAPTURE(run.WhipEvents);
			CHECK(run.Reached);
			CHECK(run.Sliding <= 1.2f);
			CHECK(run.ContactTicks <= 1u);
			CHECK(run.ContactSliding <= 1.35f);
			CHECK(run.Slackest >= 0.5f);
			CHECK(run.BodiesExcess <= 0.01);
			CHECK(run.SlackExcess <= 0.1);
			CHECK(run.TickGain <= 0.5);
			CHECK(run.LargestChange <= 0.2f);
			CHECK(run.WhipEvents <= 3u);
			CHECK(run.LargestExcess <= 0.25f);
			REQUIRE(run.Unwound.has_value());
		}

		TEST_CASE("PhysicsWorldRopes: a light body hooked 1 cm off its face and dragged round a post by its cable makes no false fold")
		{
			// The free variant (RunFreeWoundPost) with its attachment 1 cm off the pulled 4 cm box's face (a hook on a load's top):
			// outside its body, so its first link may lie on it. A fold needs two links along its body: the one link round the
			// box is the cable leaving its hook, and as a fold it toggled on and off, each toggle moving the path by up to the link
			// (without the rule the bodies and the cable passed the pulls' work by 44.3 J on slack ticks, the bodies gained 7.9 J
			// in one tick, the excess moved by more than 4.5 cm on 6 ticks and reached 0.302 m). The bounds are the free variant's,
			// but the excess's moves: in the whip, as the body swings round the post and the cable comes off it, the cable's links
			// round the post's corners are stretched far past its material (a link at a corner by 20 to 80 % through the free
			// variant's slide), its geometry and its material part by more than a run's arc can carry, and the excess moves by more
			// than 4.5 cm, up to 0.16 m, on at most 3 ticks (0.091 m the largest, on 3 measured; no link strain separates those
			// ticks from the slide's). The bound was 2 ticks (0.104 m on 2 measured) until a sticking run's contacts held the cable
			// across it by Coulomb's cone of its press (W70.4's lateral creep fix, the lead's decision): static friction holds the
			// wound turns along the post's axis while a run sticks, so the whip stretches the corner links differently. It stays
			// within 0.25 m (0.198 m measured); the bodies gain at most 0.5 J in a tick (0.193 J measured). Its slide reads 1.049
			// times the heavy pull, and 0.990 on the tick its pulled body's contact with the post forms.
			const FreeWoundRun run = RunFreeWoundPost(0.03f, 0.045f);
			CAPTURE(run.Sliding);
			CAPTURE(run.ContactSliding);
			CAPTURE(run.ContactTicks);
			CAPTURE(run.BodiesExcess);
			CAPTURE(run.SlackExcess);
			CAPTURE(run.TickGain);
			CAPTURE(run.LargestExcess);
			CAPTURE(run.LargestChange);
			CAPTURE(run.WhipEvents);
			CHECK(run.Reached);
			CHECK(run.Sliding <= 1.2f);
			CHECK(run.ContactTicks <= 1u);
			CHECK(run.ContactSliding <= 1.35f);
			CHECK(run.Slackest >= 0.5f);
			CHECK(run.BodiesExcess <= 0.01);
			CHECK(run.SlackExcess <= 0.1);
			CHECK(run.TickGain <= 0.5);
			CHECK(run.LargestChange <= 0.16f);
			CHECK(run.WhipEvents <= 3u);
			CHECK(run.LargestExcess <= 0.25f);
			REQUIRE(run.Unwound.has_value());
		}

		TEST_CASE("PhysicsWorldRopes: a slack cable between two moving ends gains no energy")
		{
			// No drive: two 2 kg bodies free in the horizontal plane (their height locked) 3 m apart, both moving at 1 m/s across the
			// line between them, a 4 m cable sagging between them at rest, its ring decay at MaxRopeDamping. The decay damps each
			// point's motion apart from the line between the ends' motions and gives the ends what it takes (the W70.3 review's
			// physics finding 6: it pulled the cable toward that line with no reaction, and the cable came up to the ends' speed for
			// free, 0.19 J). So the bodies' and the cable's free points' kinetic energy and the cable's potential energy never rise
			// above their start (the pinned end points ride with their bodies). The bodies take what a step gives the cable at the
			// next step's start, so the bound is read from tick 1 (the first step's 0.015 J is paid in the second).
			Result<Scope<PhysicsWorld>> created = PhysicsWorld::Create(PhysicsWorldSpecification{});
			REQUIRE(created.has_value());
			PhysicsWorld& world = **created;
			constexpr float Mass = 2.0f;
			const PhysicsDofs plane = PhysicsDofs::TranslationX | PhysicsDofs::TranslationZ;
			const BodyHandle first = CreateBody(world, glm::vec3(-1.5f, 5.0f, 0.0f), PhysicsMotionType::Dynamic, Mass, SphereShapeGeometry{ .Radius = 0.05f }, plane);
			const BodyHandle second = CreateBody(world, glm::vec3(1.5f, 5.0f, 0.0f), PhysicsMotionType::Dynamic, Mass, SphereShapeGeometry{ .Radius = 0.05f }, plane);
			PhysicsRopeDescription description = MakeRope(first, second, MakeSettings(4.0f));
			description.Settings.Damping = MaxRopeDamping;
			const RopeHandle rope = CreateRope(world, description);
			world.SetLinearVelocity(first, glm::vec3(0.0f, 0.0f, 1.0f));
			world.SetLinearVelocity(second, glm::vec3(0.0f, 0.0f, 1.0f));
			const glm::vec3 gravity(0.0f, -9.81f, 0.0f);
			const auto bodiesEnergy = [&world, first, second]()
			{
				const glm::vec3 a = world.GetLinearVelocity(first);
				const glm::vec3 b = world.GetLinearVelocity(second);
				return 0.5 * static_cast<double>(Mass) * (static_cast<double>(glm::dot(a, a)) + static_cast<double>(glm::dot(b, b)));
			};
			std::vector<glm::vec3> cableFrom = GetRopePointsFrom(world, rope, glm::vec3(0.0f));
			const double start = bodiesEnergy() + GetCablePotentialEnergy(cableFrom, description.Settings.MassPerMetre, gravity);
			double gain = -std::numeric_limits<double>::max();
			for (uint32_t tick = 0; tick < 75; ++tick)
			{
				REQUIRE(world.Step(FixedDelta, 1).has_value());
				const std::vector<glm::vec3> cableAt = GetRopePointsFrom(world, rope, glm::vec3(0.0f));
				// The cable's free points (its pinned ends ride with their bodies).
				double cable = GetCablePotentialEnergy(cableAt, description.Settings.MassPerMetre, gravity);
				for (size_t point = 1; point + 1 < cableAt.size(); ++point)
				{
					const double length = 0.5 * static_cast<double>(glm::length(cableAt[point] - cableAt[point - 1]) + glm::length(cableAt[point + 1] - cableAt[point]));
					const glm::dvec3 velocity = (glm::dvec3(cableAt[point]) - glm::dvec3(cableFrom[point])) / static_cast<double>(FixedDelta);
					cable += 0.5 * static_cast<double>(description.Settings.MassPerMetre) * length * glm::dot(velocity, velocity);
				}
				const double energy = bodiesEnergy() + cable;
				cableFrom = cableAt;
				if (tick >= 1)
					gain = std::max(gain, energy - start);
			}
			CAPTURE(gain);
			CHECK(world.GetRopeState(rope).Tension == 0.0f);
			CHECK(gain <= 0.001);
		}

		TEST_CASE("PhysicsWorldRopes: a cable hung over another rope's span carries its load into that rope's ends")
		{
			// A frictionless line from a static post to a body held by a fixed joint (so its load path is solved), and a cable from a
			// static post over the line's middle to a hanging load: the cable bends over the line at a rope wrap's node, which sits
			// where the two load paths' pulls balance, so the line's ends take the load (its tension rises from nothing) and the
			// node's two pulls cancel.
			constexpr float Load = 60.0f;
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle post = CreateBody(*world, glm::vec3(-5.0f, 10.0f, 0.0f), PhysicsMotionType::Static);
			const BodyHandle holder = CreateBody(*world, glm::vec3(5.0f, 10.0f, 0.0f), PhysicsMotionType::Dynamic, 10.0f);
			PhysicsJointDescription joint;
			joint.Type = PhysicsJointType::Fixed;
			joint.Body = holder;
			// Held where it is (the world frame's point is world space).
			joint.ConnectedFrame.Point = glm::vec3(5.0f, 10.0f, 0.0f);
			REQUIRE(world->CreateJoint(joint).has_value());
			PhysicsRopeSettings lineSettings = MakeSettings(10.0f);
			lineSettings.Friction = 0.0f;
			lineSettings.Radius = 0.02f;
			lineSettings.SegmentLength = 0.2f;
			const RopeHandle line = CreateRope(*world, MakeRope(post, holder, lineSettings));
			const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 12.0f, -3.0f), PhysicsMotionType::Static);
			const BodyHandle hung = CreateBody(*world, glm::vec3(0.0f, 6.0f, 0.3f), PhysicsMotionType::Dynamic, Load);
			PhysicsRopeSettings cableSettings = MakeSettings(3.7f + 4.0f);
			cableSettings.Friction = 0.0f;
			cableSettings.Radius = 0.02f;
			cableSettings.SegmentLength = 0.2f;
			PhysicsRopeDescription cable = MakeRope(top, hung, cableSettings);
			// Laid over the line with its links clear of it (a link cuts the laid corner by about 8 cm), so it drops onto the line.
			cable.Points = { glm::dvec3(0.0, 12.0, -3.0), glm::dvec3(0.0, 10.15, 0.0), glm::dvec3(0.0, 6.0, 0.3) };
			const RopeHandle hanging = CreateRope(*world, cable);
			StepWorld(*world, 600);

			const PhysicsRopeState lineState = world->GetRopeState(line);
			const PhysicsRopeState cableState = world->GetRopeState(hanging);
			CHECK(cableState.Tension == doctest::Approx(Load * Gravity).epsilon(0.05));
			CHECK(lineState.Tension > 0.5f * Load * Gravity);
			const auto node = std::find_if(cableState.Contacts.begin(), cableState.Contacts.end(), [line](const PhysicsRopeContact& contact)
			{
				return contact.Rope == line && contact.Wrap;
			});
			REQUIRE(node != cableState.Contacts.end());
			// The node's two pulls: the cable's (toward its post and its load) and the line's (toward its two ends).
			const glm::vec3 at = node->Point;
			const auto pull = [&at](float tension, const glm::vec3& a, const glm::vec3& b)
			{
				return tension * (glm::normalize(a - at) + glm::normalize(b - at));
			};
			const glm::vec3 cablePull = pull(cableState.MaxTension, glm::vec3(0.0f, 12.0f, -3.0f), world->GetPose(hung).Position);
			const glm::vec3 linePull = pull(lineState.MaxTension, glm::vec3(-5.0f, 10.0f, 0.0f), world->GetPose(holder).Position);
			CHECK(glm::length(cablePull + linePull) < 0.1f * glm::length(cablePull));
		}

		TEST_CASE("PhysicsWorldRopes: ropes and one rope's own segments never pass through each other")
		{
			// A slack cable between two kinematic ends dragged across another resting slack across its path: their segments never
			// come closer than a radius, so neither passes through the other; and a long cable dropped in a coil onto a floor piles,
			// its links more than two apart never closer than a radius.
			const auto closest = [](const std::vector<glm::vec3>& a, const glm::dvec3& anchorA, const std::vector<glm::vec3>& b, const glm::dvec3& anchorB,
									 bool same)
			{
				float nearest = std::numeric_limits<float>::max();
				const glm::vec3 offset = glm::vec3(anchorB - anchorA);
				for (size_t i = 0; i + 1 < a.size(); ++i)
				{
					for (size_t j = same ? i + 3 : 0; j + 1 < b.size(); ++j)
					{
						for (uint32_t step = 0; step <= 8; ++step)
						{
							const float t = static_cast<float>(step) / 8.0f;
							const glm::vec3 p = a[i] + (a[i + 1] - a[i]) * t;
							const glm::vec3 q0 = b[j] + offset;
							const glm::vec3 q1 = b[j + 1] + offset;
							const glm::vec3 d = q1 - q0;
							const float u = std::clamp(glm::dot(p - q0, d) / std::max(glm::dot(d, d), 1.0e-12f), 0.0f, 1.0f);
							nearest = std::min(nearest, glm::length(p - (q0 + d * u)));
						}
					}
				}
				return nearest;
			};

			// A line lying on a floor along z between two static posts, and a slack cable between two kinematic ends dragged along x
			// so the part of it lying on the floor is pulled across the line and must ride over it.
			Scope<PhysicsWorld> world = CreateWorld();
			CreateBody(*world, glm::vec3(0.0f, -0.5f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(10.0f, 0.5f, 10.0f) });
			const BodyHandle a0 = CreateBody(*world, glm::vec3(0.0f, 0.06f, -3.0f), PhysicsMotionType::Static);
			const BodyHandle a1 = CreateBody(*world, glm::vec3(0.0f, 0.06f, 3.0f), PhysicsMotionType::Static);
			const BodyHandle b0 = CreateBody(*world, glm::vec3(-4.0f, 1.0f, 0.0f), PhysicsMotionType::Kinematic);
			const BodyHandle b1 = CreateBody(*world, glm::vec3(-2.0f, 1.0f, 0.0f), PhysicsMotionType::Kinematic);
			PhysicsRopeSettings settings = MakeSettings(6.0f);
			settings.Radius = 0.05f;
			settings.SegmentLength = 0.2f;
			const RopeHandle resting = CreateRope(*world, MakeRope(a0, a1, settings));
			PhysicsRopeSettings draggedSettings = settings;
			draggedSettings.Length = 3.5f;
			const RopeHandle dragged = CreateRope(*world, MakeRope(b0, b1, draggedSettings));
			StepWorld(*world, 60);
			float nearest = std::numeric_limits<float>::max();
			for (uint32_t tick = 0; tick < 240; ++tick)
			{
				const float x = 6.0f * static_cast<float>(tick + 1) / 240.0f;
				world->MoveKinematic(b0, PhysicsPose{ .Position = glm::vec3(-4.0f + x, 1.0f, 0.0f) }, FixedDelta);
				world->MoveKinematic(b1, PhysicsPose{ .Position = glm::vec3(-2.0f + x, 1.0f, 0.0f) }, FixedDelta);
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				nearest = std::min(nearest, closest(world->GetRopePoints(resting), world->GetRopeCableAnchor(resting), world->GetRopePoints(dragged), world->GetRopeCableAnchor(dragged), false));
			}
			// Never closer than a radius: neither crossed the other, and the dragged cable is past the line.
			MESSAGE("crossing cables' nearest centrelines: ", nearest, " (two radii ", 2.0f * settings.Radius, ")");
			CHECK(nearest >= settings.Radius);
			const glm::dvec3 draggedAnchor = world->GetRopeCableAnchor(dragged);
			for (const glm::vec3& point : world->GetRopePoints(dragged))
				CHECK(draggedAnchor.x + point.x > 0.0);

			// A long cable dropped in a coil onto a floor piles without passing through itself.
			Scope<PhysicsWorld> floorWorld = CreateWorld();
			CreateBody(*floorWorld, glm::vec3(0.0f, -0.5f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(5.0f, 0.5f, 5.0f) });
			const BodyHandle hold = CreateBody(*floorWorld, glm::vec3(0.0f, 0.5f, 0.0f), PhysicsMotionType::Static);
			PhysicsRopeSettings coilSettings = MakeSettings(8.0f);
			coilSettings.Radius = 0.03f;
			coilSettings.SegmentLength = 0.1f;
			PhysicsRopeDescription coil = MakeRope(hold, BodyHandle(), coilSettings);
			coil.End.Attached = false;
			for (uint32_t point = 0; point <= 80; ++point)
			{
				const double angle = 0.25 * point;
				coil.Points.push_back(glm::dvec3(0.4 * DetMath::Cos(angle), 0.5 + 0.01 * point, 0.4 * DetMath::Sin(angle)));
			}
			const RopeHandle coiled = CreateRope(*floorWorld, coil);
			float coilNearest = std::numeric_limits<float>::max();
			for (uint32_t tick = 0; tick < 180; ++tick)
			{
				REQUIRE(floorWorld->Step(FixedDelta, 1).has_value());
				const std::vector<glm::vec3> points = floorWorld->GetRopePoints(coiled);
				const glm::dvec3 anchor = floorWorld->GetRopeCableAnchor(coiled);
				coilNearest = std::min(coilNearest, closest(points, anchor, points, anchor, true));
			}
			// The pile at rest gains no energy from its own contacts, which push its links apart whole, never restoring an overlap
			// they began a substep with as two cables' do (the lead's decision at the W70.4 physics review's finding 9): the
			// cable's kinetic energy, settled by tick 600 under 0.05 mJ (its most over ticks 500 to 599), never passes that level
			// over the next 1,200 ticks. It stays awake and walks slowly toward its hanging part's pull, by design (decision 3D,
			// ADR 0094's W70.4 rest fixes: the one-pass solve order, the floor's friction before the rope contacts in each
			// substep): from tick 600, over each 30-tick window, the centroid of the points lying on the floor (within a
			// millimetre of their radius above it at both ends of the window) moves at most 0.6 mm/s (0.53 measured), and no such
			// point moves faster than 8 mm/s relative to it (6.68 measured); the links more than two apart are never closer than
			// a radius, every 10th tick of the run. Any worsening fails.
			std::vector<glm::vec3> previous = floorWorld->GetRopePoints(coiled);
			std::vector<glm::vec3> windowStart = GetRopePointsFrom(*floorWorld, coiled, glm::vec3(0.0f));
			double settled = 0.0;
			double rested = 0.0;
			float drift = 0.0f;
			float shuffle = 0.0f;
			const auto liesOnFloor = [&coilSettings](const glm::vec3& point)
			{
				return std::abs(point.y - coilSettings.Radius) <= 1.0e-3f;
			};
			for (uint32_t tick = 180; tick < 1800; ++tick)
			{
				REQUIRE(floorWorld->Step(FixedDelta, 1).has_value());
				const std::vector<glm::vec3> points = floorWorld->GetRopePoints(coiled);
				if (tick % 10 == 0)
				{
					const glm::dvec3 anchor = floorWorld->GetRopeCableAnchor(coiled);
					coilNearest = std::min(coilNearest, closest(points, anchor, points, anchor, true));
				}
				const double energy = GetCableKineticEnergy(previous, points, coilSettings.MassPerMetre);
				previous = points;
				if (tick >= 500 && tick < 600)
					settled = std::max(settled, energy);
				else if (tick >= 600)
					rested = std::max(rested, energy);
				if (tick < 600 || (tick - 600) % 30 != 0)
					continue;
				const std::vector<glm::vec3> lying = GetRopePointsFrom(*floorWorld, coiled, glm::vec3(0.0f));
				REQUIRE(lying.size() == windowStart.size());
				if (tick > 600)
				{
					glm::dvec3 sum(0.0);
					size_t count = 0;
					for (size_t index = 0; index < lying.size(); ++index)
					{
						if (liesOnFloor(lying[index]) && liesOnFloor(windowStart[index]))
						{
							sum += glm::dvec3(lying[index] - windowStart[index]);
							++count;
						}
					}
					REQUIRE(count > 0);
					const glm::vec3 moved(sum / static_cast<double>(count));
					constexpr float Window = 30.0f * FixedDelta;
					drift = std::max(drift, glm::length(moved) / Window);
					for (size_t index = 0; index < lying.size(); ++index)
					{
						if (liesOnFloor(lying[index]) && liesOnFloor(windowStart[index]))
							shuffle = std::max(shuffle, glm::length(lying[index] - windowStart[index] - moved) / Window);
					}
				}
				windowStart = lying;
			}
			MESSAGE("the coil's nearest centrelines: ", coilNearest, " (two radii ", 2.0f * coilSettings.Radius, "); its floor centroid's drift ", drift,
				" m/s, its floor points' motion about it ", shuffle, " m/s");
			CHECK(coilNearest >= coilSettings.Radius);
			CAPTURE(settled);
			CAPTURE(rested);
			CAPTURE(drift);
			CAPTURE(shuffle);
			CHECK(settled < 5.0e-5);
			CHECK(rested <= settled);
			CHECK(drift <= 6.0e-4f);
			CHECK(shuffle <= 8.0e-3f);
		}

		TEST_CASE("PhysicsWorld: SetBodyMass changes a Dynamic body's mass in place, keeping its handle, contacts, joints and ropes")
		{
			for (const bool slackOnGround : { false, true })
			{
				CAPTURE(slackOnGround);
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle ground = CreateBody(*world, glm::vec3(0.0f, -1.0f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(20.0f, 1.0f, 20.0f) });
				const BodyHandle box = CreateBody(*world, glm::vec3(0.0f, 0.5f, 0.0f), PhysicsMotionType::Dynamic, 100.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.5f) });
				const BodyHandle post = CreateBody(*world, glm::vec3(0.0f, 10.0f, 0.0f), PhysicsMotionType::Static);
				PhysicsJointDescription joint;
				joint.Type = PhysicsJointType::Distance;
				joint.Body = box;
				joint.ConnectedBody = post;
				joint.Settings.UpperLimit = 20.0f;
				const Result<JointHandle> jointHandle = world->CreateJoint(joint);
				REQUIRE(jointHandle.has_value());
				// The line from the post to the box, nearly straight, and (the W70.1 setup, kept by the W70.2 review's finding 6) 12 m
				// with its slack on the ground beside the box.
				PhysicsRopeSettings settings = MakeSettings(slackOnGround ? 12.0f : 9.6f);
				const RopeHandle rope = CreateRope(*world, MakeRope(post, box, settings));
				StepWorld(*world, 60);
				static_cast<void>(world->DrainContactEvents());

				REQUIRE(world->SetBodyMass(box, 700.0f, PhysicsMassOverride{}).has_value());
				CHECK(world->IsBodyValid(box));
				CHECK(world->IsJointValid(*jointHandle));
				CHECK(world->IsRopeValid(rope));
				CHECK(world->GetRopeState(rope).Attached);
				StepWorld(*world, 10);
				// Its contact with the ground persists: no contact begins again.
				for (const ContactEvent& contact : world->DrainContactEvents())
					CHECK(contact.Kind != ContactEventKind::Added);
				// An impulse moves it as 700 kg.
				world->SetLinearVelocity(box, glm::vec3(0.0f));
				const glm::vec3 before = world->GetLinearVelocity(box);
				world->AddImpulse(box, glm::vec3(0.0f, 0.0f, 700.0f));
				CHECK(world->GetLinearVelocity(box).z - before.z == doctest::Approx(1.0f));

				// A centre-of-mass offset moves the centre of mass, the body's origin where it was.
				// (Within a micrometre: Jolt keeps the origin by moving the centre of mass by its rotation times the offset's change,
				// in float, so a body the slack cable has turned by a few tenths of a microradian keeps it within a few float steps.)
				const glm::vec3 origin = world->GetPose(box).Position;
				REQUIRE(world->SetBodyMass(box, 700.0f, PhysicsMassOverride{ .CenterOfMassOffset = glm::vec3(0.0f, 0.2f, 0.0f) }).has_value());
				CHECK(GetDistance(world->GetPose(box).Position, origin) <= 1.0e-6f);
				CHECK(world->GetCenterOfMassPosition(box).y == doctest::Approx(origin.y + 0.2f).epsilon(1.0e-3));

				// Its refusals, with nothing changed.
				CHECK_FALSE(world->SetBodyMass(box, 0.0f, PhysicsMassOverride{}).has_value());
				CHECK_FALSE(world->SetBodyMass(box, 2.0f * MaxPhysicsMass, PhysicsMassOverride{}).has_value());
				CHECK_FALSE(world->SetBodyMass(box, 10.0f, PhysicsMassOverride{ .InertiaScale = glm::vec3(0.0f) }).has_value());
				CHECK_FALSE(world->SetBodyMass(ground, 10.0f, PhysicsMassOverride{}).has_value());
				CHECK_FALSE(world->SetBodyMass(BodyHandle(), 10.0f, PhysicsMassOverride{}).has_value());
				world->SetLinearVelocity(box, glm::vec3(0.0f));
				world->AddImpulse(box, glm::vec3(0.0f, 0.0f, 700.0f));
				CHECK(world->GetLinearVelocity(box).z == doctest::Approx(1.0f));
			}
		}

		// The W70.2 review's finding 1: a body a load path wraps (a run on a third body) is destroyed: the world drops the run before
		// the body goes, so no load path reads the freed body, and the path runs on straight between its ends.
		TEST_CASE("PhysicsWorldRopes: destroying a body a cable wraps drops the wrap, and the load path runs on")
		{
			constexpr float Load = 100.0f;
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle anchor = CreateBody(*world, glm::vec3(-5.0f, 1.5f, 0.0f), PhysicsMotionType::Static);
			const BodyHandle box = CreateBody(*world, glm::vec3(0.0f), PhysicsMotionType::Dynamic, 20.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.5f) });
			PhysicsJointDescription joint;
			joint.Type = PhysicsJointType::Fixed;
			joint.Body = box;
			REQUIRE(world->CreateJoint(joint).has_value());
			const BodyHandle hung = CreateBody(*world, glm::vec3(0.52f, -5.0f, 0.0f), PhysicsMotionType::Dynamic, Load);
			PhysicsRopeSettings settings = MakeSettings(5.6f + 5.5f);
			settings.Friction = 0.0f;
			settings.Radius = 0.02f;
			settings.SegmentLength = 0.1f;
			PhysicsRopeDescription description = MakeRope(anchor, hung, settings);
			description.Points = { glm::dvec3(-5.0, 1.5, 0.0), glm::dvec3(0.52, 0.52, 0.0), glm::dvec3(0.52, -5.0, 0.0) };
			const RopeHandle rope = CreateRope(*world, description);
			StepWorld(*world, 120);
			REQUIRE(world->GetRopeState(rope).Wraps == 1u);

			world->DestroyBody(box);
			for (uint32_t tick = 0; tick < 30; ++tick)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				const PhysicsRopeState state = world->GetRopeState(rope);
				CHECK(state.Wraps == 0u);
				// The path runs straight between the ends.
				CHECK(state.PathLength == doctest::Approx(GetDistance(state.Start.Position, state.End.Position)).epsilon(0.01));
			}
			// It catches its load again once the load has fallen to its length, and holds it.
			StepWorld(*world, 900);
			const PhysicsRopeState held = world->GetRopeState(rope);
			CHECK(GetDistance(held.Start.Position, held.End.Position) <= settings.Length * 1.02f);
			CHECK(held.MaxTension > 0.0f);
		}

		// The W70.2 review's finding 2 (decision 3C as amended): a sliding span keeps its material, so a frictional slide over a
		// ledge runs smoothly: the box-edge case at the defaults' friction (0.5 against the ledge's 0.5), the load rising every tick
		// as the start draws the cable over the edge, its tension under 1.1 e^(mu theta) times its weight, never slack. The ledge
		// is a 0.2 m slab with the load hanging at rest below its edge (under the box-edge case's 2 m wall, a load hung 0.3 m out
		// swings into the wall and is dragged up it, its cable lying along the face).
		TEST_CASE("PhysicsWorldRopes: a cable slides over a frictional ledge as its anchor passes, smoothly")
		{
			constexpr float Load = 50.0f;
			Scope<PhysicsWorld> world = CreateWorld();
			CreateBody(*world, glm::vec3(0.0f, 0.9f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(2.0f, 0.1f, 2.0f) });
			const BodyHandle start = CreateBody(*world, glm::vec3(-1.0f, 2.0f, 0.0f), PhysicsMotionType::Kinematic);
			const glm::vec3 edge(2.0f, 1.0f, 0.0f);
			const BodyHandle hung = CreateBody(*world, glm::vec3(2.05f, -4.0f, 0.0f), PhysicsMotionType::Dynamic, Load);
			PhysicsRopeSettings settings = MakeSettings(glm::length(edge - glm::vec3(-1.0f, 2.0f, 0.0f)) + glm::length(glm::vec3(2.05f, -4.0f, 0.0f) - edge));
			settings.Friction = 0.5f;
			settings.Radius = 0.02f;
			settings.SegmentLength = 0.1f;
			PhysicsRopeDescription description = MakeRope(start, hung, settings);
			description.Points = { glm::dvec3(-1.0, 2.0, 0.0), glm::dvec3(2.0, 1.02, 0.0), glm::dvec3(2.02, 0.78, 0.0), glm::dvec3(2.05, -4.0, 0.0) };
			const RopeHandle rope = CreateRope(*world, description);
			StepWorld(*world, 300);
			REQUIRE(world->GetRopeState(rope).Wraps == 1u);

			// The start speeds up smoothly to 2/3 m/s over 2 s (a start moving at once jerks the load up, its tension ringing past
			// the bound for a few ticks), then keeps it for 2 s: 2 m in all.
			float last = world->GetPose(hung).Position.y;
			uint32_t rising = 0;
			for (uint32_t tick = 0; tick < 240; ++tick)
			{
				const float time = static_cast<float>(tick + 1) * FixedDelta;
				const float u = std::min(time / 2.0f, 1.0f);
				const float speed = 2.0f / 3.0f;
				const float x = -1.0f - (time < 2.0f ? 2.0f * speed * (u * u * u - 0.5f * u * u * u * u) : speed + speed * (time - 2.0f));
				world->MoveKinematic(start, PhysicsPose{ .Position = glm::vec3(x, 2.0f, 0.0f) }, FixedDelta);
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				const PhysicsRopeState state = world->GetRopeState(rope);
				const float y = world->GetPose(hung).Position.y;
				// The bend at the edge between the start's side and the load's.
				const glm::vec3 in = glm::normalize(edge - state.Start.Position);
				const glm::vec3 out = glm::normalize(world->GetPose(hung).Position - edge);
				const float theta = DetMath::ATan2(glm::length(glm::cross(in, out)), glm::dot(in, out));
				CAPTURE(tick);
				CHECK(state.Tension > 0.0f);
				CHECK(state.Tension < 1.1f * DetMath::Exp(0.5f * theta) * (Load + settings.MassPerMetre * settings.Length) * Gravity);
				if (tick >= 20)
				{
					CHECK(y > last);
					rising += y > last ? 1u : 0u;
				}
				last = y;
			}
			CHECK(rising == 220u);
		}

		// The W70.2 review's finding 3: a moving body's contacts start the step where it was, so a cable resting on a platform moved
		// up meets its surface, never a step ahead of it (1.7 cm at 1 m/s against a 1 cm radius) nor sunk into it.
		TEST_CASE("PhysicsWorldRopes: a cable resting on a moving platform stays on its surface")
		{
			// The post stands beside the platform and above its raised top (1.25 m), the cable's free end laid along the top (a
			// post below the raised top, as first set up, would have the platform lift the cable past its own start).
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle platform = CreateBody(*world, glm::vec3(0.0f), PhysicsMotionType::Kinematic, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(2.0f, 0.25f, 1.0f) });
			const BodyHandle post = CreateBody(*world, glm::vec3(-2.2f, 1.5f, 0.0f), PhysicsMotionType::Static);
			PhysicsRopeDescription description;
			description.Body = post;
			description.End.Attached = false;
			description.Points = { glm::dvec3(-2.2, 1.5, 0.0), glm::dvec3(-2.0, 0.26, 0.0), glm::dvec3(1.5, 0.26, 0.0) };
			description.Settings = MakeSettings(GetDistance(glm::vec3(-2.2f, 1.5f, 0.0f), glm::vec3(-2.0f, 0.26f, 0.0f)) + 3.5f);
			description.Settings.Radius = 0.01f;
			description.Settings.SegmentLength = 0.1f;
			const RopeHandle rope = CreateRope(*world, description);
			StepWorld(*world, 240);
			const float radius = description.Settings.Radius;
			float deepest = -std::numeric_limits<float>::max();
			float farthest = 0.0f;
			uint32_t carried = 0;
			for (uint32_t tick = 0; tick < 120; ++tick)
			{
				const float y = tick < 60 ? static_cast<float>(tick + 1) / 60.0f : 2.0f - static_cast<float>(tick + 1) / 60.0f;
				world->MoveKinematic(platform, PhysicsPose{ .Position = glm::vec3(0.0f, y, 0.0f) }, FixedDelta);
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				const float top = world->GetPose(platform).Position.y + 0.25f;
				const glm::dvec3 anchor = world->GetRopeCableAnchor(rope);
				for (const glm::vec3& point : world->GetRopePoints(rope))
				{
					const glm::vec3 at = glm::vec3(anchor + glm::dvec3(point));
					if (std::abs(at.x) > 1.9f || std::abs(at.z) > 0.9f || at.y < top - 0.5f)
						continue;
					deepest = std::max(deepest, top - at.y);
					// Rising, every point the platform carries lies a radius above it.
					if (tick >= 10 && tick < 60 && at.y < top + 2.0f * radius)
					{
						farthest = std::max(farthest, std::abs(at.y - top - radius));
						++carried;
					}
				}
			}
			CAPTURE(deepest);
			CAPTURE(farthest);
			CHECK(carried > 0u);
			CHECK(deepest <= radius);
			CHECK(farthest <= 0.5f * radius);
		}

		// The W70.2 review's finding 4: two bodies of one owner and pose (a Foliage's cells) are told apart by their centres of mass,
		// never by their BodyIDs, so a cable over both steps identically whatever order they were made in. Their colliders are
		// one box offset 0.3 m either way across the cable's plane, so the cable bends over both bodies' edge at once: each point
		// there meets the two bodies at one gap, and the body its run lies on is the first of them in the contacts' order.
		TEST_CASE("PhysicsWorldRopes: a cable over two bodies of one owner and origin steps identically whatever order they were created in")
		{
			const auto run = [](bool reversed)
			{
				Scope<PhysicsWorld> world = CreateWorld();
				const BodyHandle post = CreateBody(*world, glm::vec3(-4.0f, 2.0f, 0.0f), PhysicsMotionType::Static);
				std::array<glm::vec3, 2> offsets = { glm::vec3(0.0f, 0.0f, -0.3f), glm::vec3(0.0f, 0.0f, 0.3f) };
				if (reversed)
					std::swap(offsets[0], offsets[1]);
				for (const glm::vec3& offset : offsets)
				{
					Result<Ref<const PhysicsShape>> shape = PhysicsShape::Create(
						{ .Colliders = { ColliderShapeDescription{ .Geometry = BoxShapeGeometry{ .HalfExtents = glm::vec3(0.5f, 1.0f, 0.5f) }, .Position = offset } } });
					REQUIRE(shape.has_value());
					BodyDescription cell;
					cell.Shape = *shape;
					cell.MotionType = PhysicsMotionType::Static;
					cell.UserData = 0x5ca1e;
					REQUIRE(world->CreateBody(cell).has_value());
				}
				const BodyHandle hung = CreateBody(*world, glm::vec3(0.6f, -3.0f, 0.0f), PhysicsMotionType::Dynamic, 30.0f);
				PhysicsRopeSettings settings = MakeSettings(GetDistance(glm::vec3(-4.0f, 2.0f, 0.0f), glm::vec3(0.5f, 1.0f, 0.0f)) + 4.0f);
				settings.Radius = 0.02f;
				settings.SegmentLength = 0.1f;
				PhysicsRopeDescription description = MakeRope(post, hung, settings);
				description.Points = { glm::dvec3(-4.0, 2.0, 0.0), glm::dvec3(0.52, 1.02, 0.0), glm::dvec3(0.6, -3.0, 0.0) };
				const RopeHandle rope = CreateRope(*world, description);
				StepWorld(*world, 120);
				CHECK(world->GetRopeState(rope).Wraps >= 1u);
				std::vector<std::byte> bytes;
				world->AppendRopeState(rope, bytes);
				return bytes;
			};
			const std::vector<std::byte> first = run(false);
			const std::vector<std::byte> second = run(true);
			CHECK(first == second);
		}

		// The W70.2 review's finding 5: a sleeping cable wakes when a body moves near it, meets it and is pushed aside: a slack line
		// between two posts asleep, a box thrown through its sag.
		TEST_CASE("PhysicsWorldRopes: a sleeping cable wakes and is pushed aside by a body moving into it")
		{
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle left = CreateBody(*world, glm::vec3(-3.0f, 5.0f, 0.0f), PhysicsMotionType::Static);
			const BodyHandle right = CreateBody(*world, glm::vec3(3.0f, 5.0f, 0.0f), PhysicsMotionType::Static);
			PhysicsRopeSettings settings = MakeSettings(7.0f);
			settings.Radius = 0.02f;
			settings.SegmentLength = 0.25f;
			const RopeHandle rope = CreateRope(*world, MakeRope(left, right, settings));
			// The slack line's swing dies at Damping times its fundamental (about 20 s at the default 0.1), then it sleeps.
			uint32_t ticks = 0;
			while (!world->GetRopeState(rope).Sleeping && ticks < 3600)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				++ticks;
			}
			REQUIRE(world->GetRopeState(rope).Sleeping);
			const std::vector<glm::vec3> before = world->GetRopePoints(rope);
			const float sag = std::min_element(before.begin(), before.end(), [](const glm::vec3& a, const glm::vec3& b)
			{
				return a.y < b.y;
			})->y
				+ static_cast<float>(world->GetRopeCableAnchor(rope).y);

			BodyDescription thrown;
			thrown.Shape = CreateShape(BoxShapeGeometry{ .HalfExtents = glm::vec3(0.3f) });
			thrown.Pose.Position = glm::vec3(0.0f, sag + 0.2f, -3.0f);
			thrown.Mass = 50.0f;
			thrown.GravityFactor = 0.0f;
			thrown.LinearVelocity = glm::vec3(0.0f, 0.0f, 4.0f);
			const Result<BodyHandle> box = world->CreateBody(thrown);
			REQUIRE(box.has_value());
			bool woke = false;
			bool touched = false;
			for (uint32_t tick = 0; tick < 90; ++tick)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				const PhysicsRopeState state = world->GetRopeState(rope);
				woke = woke || !state.Sleeping;
				touched = touched || std::any_of(state.Contacts.begin(), state.Contacts.end(), [&box](const PhysicsRopeContact& contact)
				{
					return contact.Body == *box;
				});
			}
			CHECK(woke);
			CHECK(touched);
			const std::vector<glm::vec3> after = world->GetRopePoints(rope);
			float moved = 0.0f;
			for (size_t index = 0; index < std::min(before.size(), after.size()); ++index)
				moved = std::max(moved, glm::length(after[index] - before[index]));
			CHECK(moved > 0.1f);
		}

		// The W70.2 review's finding 6: a slack cable lying on the ground beside the load it holds (the rescuer lowered to the
		// ground, its slack line piled beside it) never moves the load.
		TEST_CASE("PhysicsWorldRopes: a slack cable lying beside its resting load never moves it")
		{
			Scope<PhysicsWorld> world = CreateWorld();
			CreateBody(*world, glm::vec3(0.0f, -1.0f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(20.0f, 1.0f, 20.0f) });
			const BodyHandle box = CreateBody(*world, glm::vec3(0.0f, 0.5f, 0.0f), PhysicsMotionType::Dynamic, 100.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.5f) },
				PhysicsDofs::All, true);
			const BodyHandle post = CreateBody(*world, glm::vec3(-2.0f, 3.0f, 0.0f), PhysicsMotionType::Static);
			const float straight = GetDistance(glm::vec3(-2.0f, 3.0f, 0.0f), glm::vec3(0.0f, 0.5f, 0.0f));
			const RopeHandle rope = CreateRope(*world, MakeRope(post, box, MakeSettings(straight + 3.0f)));
			StepWorld(*world, 120);
			const PhysicsPose rest = world->GetPose(box);
			StepWorld(*world, 300);
			const PhysicsPose now = world->GetPose(box);
			CHECK(GetDistance(now.Position, rest.Position) <= 0.001f);
			const float turned = 2.0f * DetMath::ACos(std::min(1.0f, std::abs(glm::dot(now.Rotation, rest.Rotation))));
			CHECK(turned <= 0.1f * JointDegreesToRadians);
			CHECK(world->IsRopeValid(rope));
		}

		// The W70.2 review's finding 7: a taut cable lying across a beam loads its ends with the free cable's weight only, the beam
		// taking the part it holds: a 10 kg/m cable over a Dynamic beam held by a fixed joint, a 100 kg load each side. The joint
		// holds the beam, the loads and the whole cable's weight, never more.
		TEST_CASE("PhysicsWorldRopes: a taut cable across a beam loads its ends with the free cable's weight only")
		{
			constexpr float Beam = 20.0f;
			constexpr float Load = 100.0f;
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle beam = CreateBody(*world, glm::vec3(0.0f, 10.0f, 0.0f), PhysicsMotionType::Dynamic, Beam, BoxShapeGeometry{ .HalfExtents = glm::vec3(1.0f, 0.1f, 0.1f) });
			PhysicsJointDescription joint;
			joint.Type = PhysicsJointType::Fixed;
			joint.Body = beam;
			joint.ConnectedFrame.Point = glm::vec3(0.0f, 10.0f, 0.0f);
			const Result<JointHandle> held = world->CreateJoint(joint);
			REQUIRE(held.has_value());
			const BodyHandle left = CreateBody(*world, glm::vec3(-1.2f, 5.0f, 0.0f), PhysicsMotionType::Dynamic, Load);
			const BodyHandle right = CreateBody(*world, glm::vec3(1.2f, 5.0f, 0.0f), PhysicsMotionType::Dynamic, Load);
			std::vector<glm::dvec3> points = { glm::dvec3(-1.2, 5.0, 0.0), glm::dvec3(-1.0, 10.12, 0.0), glm::dvec3(1.0, 10.12, 0.0), glm::dvec3(1.2, 5.0, 0.0) };
			double length = 0.0;
			for (size_t point = 1; point < points.size(); ++point)
				length += glm::length(points[point] - points[point - 1]);
			PhysicsRopeSettings settings = MakeSettings(static_cast<float>(length));
			settings.MassPerMetre = 10.0f;
			settings.Radius = 0.02f;
			settings.SegmentLength = 0.1f;
			PhysicsRopeDescription description = MakeRope(left, right, settings);
			description.Points = points;
			const RopeHandle rope = CreateRope(*world, description);
			StepWorld(*world, 600);
			REQUIRE(world->GetRopeState(rope).Wraps >= 1u);
			const float expected = (Beam + 2.0f * Load + settings.MassPerMetre * settings.Length) * Gravity;
			CHECK(world->GetJointState(*held).Force == doctest::Approx(expected).epsilon(0.01));
		}

		// The W70.2 review's finding 10: a rope wrap's node needs its supporter to pull: a taut cable hung over a slack line makes
		// no node, its load sinking with the line, until the line's path through the touch is as long as the line; then the line
		// takes the load: it is taut, and its pulls on the node balance the cable's (the line, a metre slack over 10 m, deflects
		// 2.3 m toward the cable's post, so it holds the cable's mostly sideways press at about 0.36 of the load's weight).
		TEST_CASE("PhysicsWorldRopes: a taut cable hung over a slack line makes no node until the line pulls, and its load sinks until then")
		{
			constexpr float Load = 60.0f;
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle post = CreateBody(*world, glm::vec3(-5.0f, 10.0f, 0.0f), PhysicsMotionType::Static);
			const BodyHandle holder = CreateBody(*world, glm::vec3(5.0f, 10.0f, 0.0f), PhysicsMotionType::Dynamic, 10.0f);
			PhysicsJointDescription joint;
			joint.Type = PhysicsJointType::Fixed;
			joint.Body = holder;
			joint.ConnectedFrame.Point = glm::vec3(5.0f, 10.0f, 0.0f);
			REQUIRE(world->CreateJoint(joint).has_value());
			PhysicsRopeSettings lineSettings = MakeSettings(11.0f);
			lineSettings.Friction = 0.0f;
			lineSettings.Radius = 0.02f;
			lineSettings.SegmentLength = 0.2f;
			// Laid straight: a metre of slack the line takes up as it sags.
			PhysicsRopeDescription lineDescription = MakeRope(post, holder, lineSettings);
			lineDescription.Points = { glm::dvec3(-5.0, 10.0, 0.0), glm::dvec3(5.0, 10.0, 0.0) };
			const RopeHandle line = CreateRope(*world, lineDescription);
			const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 12.0f, -3.0f), PhysicsMotionType::Static);
			const BodyHandle hung = CreateBody(*world, glm::vec3(0.0f, 6.0f, 0.3f), PhysicsMotionType::Dynamic, Load);
			PhysicsRopeSettings cableSettings = MakeSettings(3.7f + 4.0f);
			cableSettings.Friction = 0.0f;
			cableSettings.Radius = 0.02f;
			cableSettings.SegmentLength = 0.2f;
			PhysicsRopeDescription cable = MakeRope(top, hung, cableSettings);
			cable.Points = { glm::dvec3(0.0, 12.0, -3.0), glm::dvec3(0.0, 10.15, 0.0), glm::dvec3(0.0, 6.0, 0.3) };
			const RopeHandle hanging = CreateRope(*world, cable);
			const float start = world->GetPose(hung).Position.y;
			StepWorld(*world, 2);
			CHECK(world->GetRopeState(hanging).Wraps == 0u);
			CHECK(world->GetRopeState(line).MaxTension == 0.0f);
			// It sinks with the sagging line, past the 0.13 m it fell to meet it (a node made at the first touch held it there).
			StepWorld(*world, 20);
			CHECK(world->GetPose(hung).Position.y < start - 0.5f);
			StepWorld(*world, 600);
			const PhysicsRopeState lineState = world->GetRopeState(line);
			const PhysicsRopeState cableState = world->GetRopeState(hanging);
			CHECK(cableState.Wraps >= 1u);
			CHECK(lineState.MaxTension > 0.0f);
			CHECK(lineState.PathLength >= lineSettings.Length);
			const auto node = std::find_if(cableState.Contacts.begin(), cableState.Contacts.end(), [line](const PhysicsRopeContact& contact)
			{
				return contact.Rope == line && contact.Wrap;
			});
			REQUIRE(node != cableState.Contacts.end());
			const glm::vec3 at = node->Point;
			const auto pull = [&at](float tension, const glm::vec3& a, const glm::vec3& b)
			{
				return tension * (glm::normalize(a - at) + glm::normalize(b - at));
			};
			const glm::vec3 cablePull = pull(cableState.MaxTension, glm::vec3(0.0f, 12.0f, -3.0f), world->GetPose(hung).Position);
			const glm::vec3 linePull = pull(lineState.MaxTension, glm::vec3(-5.0f, 10.0f, 0.0f), world->GetPose(holder).Position);
			CHECK(glm::length(cablePull + linePull) < 0.1f * glm::length(cablePull));
		}

		// Decision 3C as amended by the transients commit: a layout change keeps each span's strain, so the path's material can
		// part from its cable's by the model's own length errors (the chords and corner cutting of a run growing or going), and
		// that excess returns to the cable's material through the first segment only while the cable moves along its path. Without
		// gravity, a kinematic driver circles a static post 1 m out, sweeping 210 degrees and back every 12 s, so its cable to a
		// 20 kg load pulled away at 200 N wraps the post's corner and comes off it again; the cable is frictionless, so its runs
		// always slide and its one span's tension is the same along it. The path's material excess (MaterialExcess) stays within
		// 2.5 cm in every cycle (1.40 cm measured, the load swinging round the corner as it wraps), the last cycle's largest no
		// more than 5 mm above the largest of the first three (1.40 cm against 1.29 cm), and within 1 mm once the load rests after
		// them (a hand's drag settling its swing). Without the return (the transients commit's measurement) the excess grew by
		// about a centimetre a cycle: 1.6 cm in the first, 6.7 cm in the sixth and 6 cm at rest.
		// The D-cycles run (the lead's case): no gravity; a kinematic driver circles a static post (half width 0.25 m, its surface's
		// Friction `postFriction`) 1 m out, sweeping 210 degrees and back every 12 s, and its cable (EA 10^4 N, the rope's
		// Friction `friction`) runs to a 20 kg load pulled away at 200 N: six cycles, then 300 ticks of rest, a hand's drag
		// settling the load's swing. Tied off (`tiedOff`), the cable from the driver first winds one and three quarter turns round
		// a second post riding beside it on its ray (half width 0.15 m, its surface's Friction 2), then runs to the load. Its
		// readings: each cycle's largest material excess (PhysicsRopeState::MaterialExcess, the model's geometric error) and the
		// rest's, the excess at the end, its largest move in a tick, the cycles' wraps, whether the cable stayed taut, the load's
		// fastest speed and the largest span tension.
		struct WrapCycles
		{
			std::vector<float> Largest{};
			float Rest = 0.0f;
			float LargestChange = 0.0f;
			uint32_t Wrapped = 0;
			bool Taut = true;
			float Fastest = 0.0f;
			float Strongest = 0.0f;
			float Length = 0.0f;
		};

		constexpr uint32_t WrapCycleCount = 6;

		WrapCycles RunWrapCycles(float friction, float postFriction, bool tiedOff)
		{
			WrapCycles cycles;
			Result<Scope<PhysicsWorld>> created = PhysicsWorld::Create(PhysicsWorldSpecification{ .Gravity = glm::vec3(0.0f) });
			REQUIRE(created.has_value());
			Scope<PhysicsWorld> world = std::move(*created);
			const auto createPost = [&world](const PhysicsShapeGeometry& geometry, PhysicsMotionType type, const PhysicsPose& pose, float surface)
			{
				BodyDescription post;
				post.Shape = CreateShape(geometry);
				post.MotionType = type;
				post.Pose = pose;
				post.Friction = surface;
				post.AllowSleeping = false;
				Result<BodyHandle> body = world->CreateBody(post);
				REQUIRE(body.has_value());
				return *body;
			};
			createPost(BoxShapeGeometry{ .HalfExtents = glm::vec3(0.25f, 2.0f, 0.25f) }, PhysicsMotionType::Static, PhysicsPose{}, postFriction);
			constexpr float Radius = 1.0f;
			constexpr float Pull = 200.0f;
			const auto place = [](float angle, float radius)
			{
				return glm::vec3(radius * DetMath::Cos(angle), 0.0f, radius * DetMath::Sin(angle));
			};
			constexpr float From = 0.5f * std::numbers::pi_v<float>;
			constexpr float Sweep = 210.0f / 180.0f * std::numbers::pi_v<float>;
			const BodyHandle driver = CreateBody(*world, place(From, Radius), PhysicsMotionType::Kinematic, 1.0f, SphereShapeGeometry{ .Radius = 0.02f });
			const BodyHandle load = CreateBody(*world, glm::vec3(3.0f, 0.0f, 0.0f), PhysicsMotionType::Dynamic, 20.0f, SphereShapeGeometry{ .Radius = 0.05f });
			// The tie-off's post rides with the driver: its centre TieRadius out on the driver's ray (its near corners 9 cm beyond
			// the driver), its faces along and across the ray.
			constexpr float TieHalfWidth = 0.15f;
			constexpr float TieRadius = Radius + TieHalfWidth + 0.02f + 0.09f;
			const auto tiePose = [&place](float angle)
			{
				return PhysicsPose{ .Position = place(angle, TieRadius), .Rotation = glm::angleAxis(-angle, glm::vec3(0.0f, 1.0f, 0.0f)) };
			};
			BodyHandle tie{};
			PhysicsRopeSettings settings = MakeSettings(1.0f);
			settings.Friction = friction;
			settings.Radius = 0.02f;
			settings.SegmentLength = 0.1f;
			settings.Stiffness = 1.0e4f;
			PhysicsRopeDescription description = MakeRope(driver, load, settings);
			if (tiedOff)
			{
				tie = createPost(BoxShapeGeometry{ .HalfExtents = glm::vec3(TieHalfWidth, 2.0f, TieHalfWidth) }, PhysicsMotionType::Kinematic, tiePose(From), 2.0f);
				// In the tie-off post's frame (out along the driver's ray, across it, up): from the driver, round the post's corners
				// (its half width plus the cable's radius), each 2.5 cm below the last, then out to the load.
				const glm::dvec3 centre(place(From, TieRadius));
				const glm::dvec3 out(place(From, 1.0f));
				const glm::dvec3 across(-DetMath::Sin(From), 0.0, DetMath::Cos(From));
				constexpr double Corner = static_cast<double>(TieHalfWidth) + 0.02;
				description.Points.push_back(glm::dvec3(place(From, Radius)));
				double y = 0.0;
				for (uint32_t corner = 0; corner < 7; ++corner)
				{
					constexpr std::array<glm::dvec2, 4> Sides = { glm::dvec2(-1.0, 1.0), glm::dvec2(1.0, 1.0), glm::dvec2(1.0, -1.0), glm::dvec2(-1.0, -1.0) };
					const glm::dvec2 side = Sides[corner % 4];
					description.Points.push_back(centre + Corner * side.x * out + Corner * side.y * across + glm::dvec3(0.0, y, 0.0));
					y -= 0.025;
				}
				description.Points.push_back(glm::dvec3(3.0, 0.0, 0.0));
				double length = 0.0;
				for (size_t point = 1; point < description.Points.size(); ++point)
					length += glm::length(description.Points[point] - description.Points[point - 1]);
				description.Settings.Length = static_cast<float>(length);
			}
			else
				description.Settings.Length = glm::length(glm::vec3(3.0f, 0.0f, 0.0f) - place(From, Radius));
			cycles.Length = description.Settings.Length;
			const RopeHandle rope = CreateRope(*world, description);
			constexpr uint32_t Period = 720;
			constexpr uint32_t Driven = WrapCycleCount * Period + Period / 2;
			constexpr uint32_t Rest = 300;
			constexpr float Hand = 80.0f;
			cycles.Largest.assign(WrapCycleCount + 1, 0.0f);
			uint32_t wraps = 0;
			float excess = 0.0f;
			for (uint32_t tick = 0; tick < Driven + Rest; ++tick)
			{
				const float phase = 2.0f * std::numbers::pi_v<float> * static_cast<float>(std::min(tick, Driven)) / static_cast<float>(Period);
				const float angle = From + Sweep * 0.5f * (1.0f - DetMath::Cos(phase));
				world->MoveKinematic(driver, PhysicsPose{ .Position = place(angle, Radius) }, FixedDelta);
				if (tiedOff)
					world->MoveKinematic(tie, tiePose(angle), FixedDelta);
				world->AddForce(load, glm::vec3(Pull, 0.0f, 0.0f));
				if (tick >= Driven)
					world->AddForce(load, -Hand * world->GetLinearVelocity(load));
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				const PhysicsRopeState state = world->GetRopeState(rope);
				cycles.Taut = cycles.Taut && state.MaxTension > 0.0f;
				cycles.Strongest = std::max(cycles.Strongest, state.MaxTension);
				cycles.Fastest = std::max(cycles.Fastest, glm::length(world->GetLinearVelocity(load)));
				cycles.LargestChange = std::max(cycles.LargestChange, std::abs(state.MaterialExcess - excess));
				excess = state.MaterialExcess;
				float& cycle = cycles.Largest[std::min(tick / Period, WrapCycleCount)];
				cycle = std::max(cycle, std::abs(excess));
				cycles.Wrapped += state.Wraps > wraps ? 1u : 0u;
				wraps = state.Wraps;
			}
			cycles.Rest = excess;
			return cycles;
		}

		TEST_CASE("PhysicsWorldRopes: a cable wrapped and unwrapped round a post again and again keeps its material")
		{
			const WrapCycles cycles = RunWrapCycles(0.0f, 0.5f, false);
			CHECK(cycles.Taut);
			CHECK(cycles.Wrapped >= WrapCycleCount);
			for (uint32_t cycle = 0; cycle <= WrapCycleCount; ++cycle)
			{
				CAPTURE(cycle);
				CHECK(cycles.Largest[cycle] <= 0.025f);
			}
			CHECK(cycles.Largest[WrapCycleCount - 1] <= std::max({ cycles.Largest[0], cycles.Largest[1], cycles.Largest[2] }) + 0.005f);
			CHECK(std::abs(cycles.Rest) <= 0.001f);
		}

		TEST_CASE("PhysicsWorldRopes: a span sliding round a post returns its material excess while a tie-off holds")
		{
			// The D-cycles case's twin (the W70.3 physics review's finding 3): the rope's Friction 0.5, tied off round the post
			// riding with the driver (mu 1 over about 10 radians: it sticks), its free span sliding round the frictionless post. A
			// sticking run splits the load path into spans, and each span returns its own excess while its runs slide: with the
			// rope-wide gate (nothing returned while any run sticks) the tie-off kept the free span's excess, 8.4 mm at the end of
			// the rest; per span, 0.6 mm, then 1.05 mm since the tie-off's contacts hold the cable across it by Coulomb's cone of its
			// press (W70.4's lateral creep fix; the bound, 1 mm before, became 1.1 mm by the lead's decision: static friction holds
			// the tie-off's turns along its post's axis, so its corners' geometry moves the returned excess), and 1.295 mm since the
			// load path pulls the main post's sliding run along the post's axis toward the shortest path (W70.4's pull; the bound,
			// 1.1 mm, is 1.5 mm by the lead's decision: that real motion moves the layouts' kept strains, and 1.5 mm still parts the
			// per-span return from the rope-wide gate's 8.4 mm more than fivefold). Through the cycles the excess moves by up to
			// 4.04 cm a tick (the main post's run forming and going on a cable whose tie-off's edges hop round its corners) and stays
			// within the backstop, 3 % of Length (5.1 cm measured against 16.2), and the 20 kg load never moves faster than 4.5 m/s
			// (4.0 measured; the untied frictionless run's 3.8; a yank launched the transients record's load at 18.9 m/s).
			const WrapCycles cycles = RunWrapCycles(0.5f, 0.0f, true);
			CAPTURE(cycles.Rest);
			CAPTURE(cycles.LargestChange);
			CAPTURE(cycles.Fastest);
			CHECK(cycles.Wrapped >= WrapCycleCount);
			for (uint32_t cycle = 0; cycle <= WrapCycleCount; ++cycle)
			{
				CAPTURE(cycle);
				CHECK(cycles.Largest[cycle] <= RopeExcessBackstop * cycles.Length);
			}
			CHECK(cycles.LargestChange <= 0.045f);
			CHECK(cycles.Fastest <= 4.5f);
			CHECK(std::abs(cycles.Rest) <= 0.0015f);
		}

		TEST_CASE("PhysicsWorldRopes: a short rope swung over an edge keeps its material excess within its backstop")
		{
			// A 1 kg ball on a 1.02 m frictionless rope (0.1 m spacing) from a table's top over its edge, swung out at 3 m/s: the
			// cable wraps and unwraps the edge as the ball swings, and each layout leaves its few millimetres of the model's error
			// in the load path's material excess. On so short a rope they pass the backstop, 3 % of Length (3.06 cm): without it the
			// excess reaches 3.14 cm. With it the excess reaches the backstop within a millimetre (81 ticks) and never passes it.
			// What passes the backstop steps the stretch (the path less Length and the excess): on a tick at the backstop the
			// stretch moves by no more than an ordinary tick's largest move plus the excess's largest move in a tick, the most that
			// can pass it (3.9 mm measured, against 7.1 and 7.8 mm), and the ball never gains 0.5 J of energy in a tick (0.05 J).
			Scope<PhysicsWorld> world = CreateWorld();
			CreateBody(*world, glm::vec3(0.0f, 0.9f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.3f, 0.1f, 0.3f) });
			const BodyHandle start = CreateBody(*world, glm::vec3(0.0f, 1.02f, 0.0f), PhysicsMotionType::Static, 1.0f, SphereShapeGeometry{ .Radius = 0.01f });
			constexpr float Mass = 1.0f;
			const BodyHandle ball = CreateBody(*world, glm::vec3(0.3f, 0.3f, 0.0f), PhysicsMotionType::Dynamic, Mass, SphereShapeGeometry{ .Radius = 0.05f });
			PhysicsRopeSettings settings = MakeSettings(1.0f);
			settings.Friction = 0.0f;
			settings.Radius = 0.01f;
			settings.SegmentLength = 0.1f;
			PhysicsRopeDescription description = MakeRope(start, ball, settings);
			description.Points = { glm::dvec3(0.0, 1.02, 0.0), glm::dvec3(0.31, 1.01, 0.0), glm::dvec3(0.3, 0.3, 0.0) };
			description.Settings.Length = static_cast<float>(glm::length(description.Points[1] - description.Points[0]) + glm::length(description.Points[2] - description.Points[1]));
			settings.Length = description.Settings.Length;
			const RopeHandle rope = CreateRope(*world, description);
			world->SetLinearVelocity(ball, glm::vec3(3.0f, 0.0f, 0.0f));
			const auto energy = [&world, ball]()
			{
				const glm::vec3 velocity = world->GetLinearVelocity(ball);
				return 0.5 * static_cast<double>(Mass) * static_cast<double>(glm::dot(velocity, velocity))
					+ static_cast<double>(Mass * Gravity * world->GetPose(ball).Position.y);
			};
			const float backstop = RopeExcessBackstop * settings.Length;
			float largest = 0.0f;
			float excess = 0.0f;
			float stretch = 0.0f;
			uint32_t held = 0;
			float heldStep = 0.0f;
			float freeStep = 0.0f;
			float largestChange = 0.0f;
			double ballBefore = energy();
			double tickGain = -std::numeric_limits<double>::max();
			for (uint32_t tick = 0; tick < 600; ++tick)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				const PhysicsRopeState state = world->GetRopeState(rope);
				const double ballEnergy = energy();
				tickGain = std::max(tickGain, ballEnergy - ballBefore);
				ballBefore = ballEnergy;
				largest = std::max(largest, std::abs(state.MaterialExcess));
				largestChange = std::max(largestChange, std::abs(state.MaterialExcess - excess));
				// The path's stretch over its material: the path less the cable's Length and the excess (one span: its runs slide).
				const float now = state.PathLength - state.Length - state.MaterialExcess;
				const bool atBackstop = std::abs(state.MaterialExcess) >= backstop - 1.0e-3f;
				held += atBackstop ? 1u : 0u;
				float& step = atBackstop ? heldStep : freeStep;
				if (tick > 0)
					step = std::max(step, std::abs(now - stretch));
				stretch = now;
				excess = state.MaterialExcess;
			}
			CHECK(held > 0u);
			CHECK(largest <= backstop + 1.0e-6f);
			CHECK(heldStep <= freeStep + largestChange);
			CHECK(tickGain <= 0.5);
		}

		// The W70.2 review's finding 11: a run's and a fold's points live in their body's centre-of-mass space, so a moved centre of
		// mass moves them too: a cable sticking over a Dynamic box keeps its path when the box's centre of mass moves. The cable is
		// laid at its length, so its 100 kg load, let go at rest, pulls at most twice its and the cable's weight (an undamped
		// spring's step response) on every tick from the first: the layout changes as the cable settles on the box's top and side
		// keep each span's strain (the transients commit: on 8c92e434's code they read up to 2.3 kN against this bound's 2.0 kN,
		// and with the Length 2.6 cm short of the laid cable that the case had before, 115 kN, launching the load at 18.9 m/s).
		TEST_CASE("PhysicsWorldRopes: a sticking run keeps its place on its body when the body's centre of mass moves")
		{
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle anchor = CreateBody(*world, glm::vec3(-5.0f, 1.5f, 0.0f), PhysicsMotionType::Static);
			const BodyHandle box = CreateBody(*world, glm::vec3(0.0f), PhysicsMotionType::Dynamic, 20.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.5f) });
			PhysicsJointDescription joint;
			joint.Type = PhysicsJointType::Fixed;
			joint.Body = box;
			REQUIRE(world->CreateJoint(joint).has_value());
			constexpr float Load = 100.0f;
			const BodyHandle hung = CreateBody(*world, glm::vec3(0.52f, -5.0f, 0.0f), PhysicsMotionType::Dynamic, Load);
			const std::vector<glm::dvec3> laid = { glm::dvec3(-5.0, 1.5, 0.0), glm::dvec3(0.52, 0.52, 0.0), glm::dvec3(0.52, -5.0, 0.0) };
			PhysicsRopeSettings settings = MakeSettings(static_cast<float>(glm::length(laid[1] - laid[0]) + glm::length(laid[2] - laid[1])));
			settings.Radius = 0.02f;
			settings.SegmentLength = 0.1f;
			PhysicsRopeDescription description = MakeRope(anchor, hung, settings);
			description.Points = laid;
			const RopeHandle rope = CreateRope(*world, description);
			const float bound = 2.0f * (Load + settings.MassPerMetre * settings.Length) * Gravity;
			float largest = 0.0f;
			uint32_t over = 0;
			for (uint32_t tick = 0; tick < 300; ++tick)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				const float force = glm::length(world->GetRopeState(rope).End.Force);
				largest = std::max(largest, force);
				over += force > bound ? 1u : 0u;
			}
			CAPTURE(largest);
			CAPTURE(bound);
			CHECK(over == 0u);
			REQUIRE(world->GetRopeState(rope).Wraps == 1u);
			const float path = world->GetRopeState(rope).PathLength;
			REQUIRE(world->SetBodyMass(box, 20.0f, PhysicsMassOverride{ .CenterOfMassOffset = glm::vec3(0.0f, 0.2f, 0.0f) }).has_value());
			// The first step reads the load path the change corrected; the second the one formed again from the run's points.
			for (uint32_t tick = 0; tick < 2; ++tick)
			{
				StepWorld(*world, 1);
				CAPTURE(tick);
				CHECK(world->GetRopeState(rope).PathLength == doctest::Approx(path).epsilon(0.001 / static_cast<double>(path)));
			}
		}

		// The W70.2 review's finding 14: a run over a moving kinematic body (its velocity in the load path's row): a frictionless
		// cable from a static anchor over a kinematic beam's edge, the beam raised 1 m, a 50 kg load. The beam speeds up smoothly
		// to 0.5 m/s over 2 s and keeps it for 1 s (a beam starting at 0.5 m/s at once jerks the load up at 0.24 m/s, its
		// tension ringing from 812 N down to its weight within 3 % in 11 ticks, as a cable does), so the load's acceleration
		// stays under 2 % of g and the rope's force on it (End.Force, its tension less the cable's share) is its weight.
		TEST_CASE("PhysicsWorldRopes: a cable over a moving kinematic beam follows it")
		{
			constexpr float Load = 50.0f;
			Scope<PhysicsWorld> world = CreateWorld();
			const glm::vec3 from(-4.0f, 5.0f, 0.0f);
			const BodyHandle anchor = CreateBody(*world, from, PhysicsMotionType::Static);
			const BodyHandle beam = CreateBody(*world, glm::vec3(0.0f, 2.0f, 0.0f), PhysicsMotionType::Kinematic, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.5f, 0.25f, 1.0f) });
			const BodyHandle hung = CreateBody(*world, glm::vec3(0.52f, -3.0f, 0.0f), PhysicsMotionType::Dynamic, Load);
			const glm::vec3 edge(0.5f, 2.25f, 0.0f);
			PhysicsRopeSettings settings = MakeSettings(GetDistance(from, edge) + GetDistance(edge, glm::vec3(0.52f, -3.0f, 0.0f)));
			settings.Friction = 0.0f;
			settings.Radius = 0.02f;
			settings.SegmentLength = 0.1f;
			PhysicsRopeDescription description = MakeRope(anchor, hung, settings);
			description.Points = { glm::dvec3(from), glm::dvec3(0.5, 2.27, 0.0), glm::dvec3(0.52, -3.0, 0.0) };
			const RopeHandle rope = CreateRope(*world, description);
			StepWorld(*world, 300);
			for (uint32_t tick = 0; tick < 180; ++tick)
			{
				// Over the first 2 s the beam's speed follows 0.5 (3 u^2 - 2 u^3) m/s, so it rises 0.5 m; then 0.5 m/s.
				const float time = static_cast<float>(tick + 1) * FixedDelta;
				const float u = std::min(time / 2.0f, 1.0f);
				const float y = 2.0f + (time < 2.0f ? 2.0f * 0.5f * (u * u * u - 0.5f * u * u * u * u) : 0.5f + 0.5f * (time - 2.0f));
				world->MoveKinematic(beam, PhysicsPose{ .Position = glm::vec3(0.0f, y, 0.0f) }, FixedDelta);
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				const PhysicsRopeState state = world->GetRopeState(rope);
				const glm::vec3 corner(0.5f, world->GetPose(beam).Position.y + 0.25f, 0.0f);
				CAPTURE(tick);
				CHECK(state.Wraps == 1u);
				CHECK(state.PathLength == doctest::Approx(GetDistance(from, corner) + GetDistance(corner, state.End.Position)).epsilon(0.01));
				CHECK(glm::length(state.End.Force) == doctest::Approx(Load * Gravity).epsilon(0.03));
			}
		}

		// The W70.2 review's finding 15: bending straightens toward where the line through a point's neighbours puts it by its links'
		// rest lengths, so a stiff free cable whose first link is 0.7 m (5.2 m at a 0.5 m spacing) hangs straight at its material,
		// and a winch paying out through a split moves its free end by its speed alone.
		TEST_CASE("PhysicsWorldRopes: a stiff free cable hangs at its material, and a winch's split never jumps its end")
		{
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle post = CreateBody(*world, glm::vec3(0.0f, 10.0f, 0.0f), PhysicsMotionType::Static);
			PhysicsRopeDescription description;
			description.Body = post;
			description.End.Attached = false;
			description.Settings = MakeSettings(5.2f);
			description.Settings.BendStiffness = 1.0f;
			const RopeHandle rope = CreateRope(*world, description);
			StepWorld(*world, 300);
			const glm::dvec3 anchor = world->GetRopeCableAnchor(rope);
			const std::vector<glm::vec3> points = world->GetRopePoints(rope);
			REQUIRE(points.size() == 11u);
			// Below the start, each point at its arc: the first link 0.7 m, then 0.5 m each.
			for (size_t index = 0; index < points.size(); ++index)
			{
				const float arc = index == 0 ? 0.0f : 0.7f + 0.5f * static_cast<float>(index - 1);
				CAPTURE(index);
				CHECK(GetDistance(glm::vec3(anchor + glm::dvec3(points[index])), glm::vec3(0.0f, 10.0f - arc, 0.0f)) <= 0.02f);
			}

			// At the default acceleration (2 m/s^2, under g, so the hanging cable keeps up with the drum; one at 100 m/s^2 runs out
			// cable faster than it can fall, so its end falls free for 0.1 s and is caught at 1 m/s, as a real one is).
			PhysicsRopeSettings winch = description.Settings;
			winch.WinchSpeed = 0.5f;
			winch.WinchAcceleration = 2.0f;
			REQUIRE(world->SetRopeSettings(rope, winch).has_value());
			glm::vec3 last = world->GetRopeState(rope).End.Position;
			for (uint32_t tick = 0; tick < 120; ++tick)
			{
				REQUIRE(world->StepRopeWinch(rope, FixedDelta).has_value());
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				const glm::vec3 end = world->GetRopeState(rope).End.Position;
				CAPTURE(tick);
				CHECK(GetDistance(end, last) <= 0.5f * FixedDelta + 0.01f);
				last = end;
			}
		}

		// The W70.2 review's finding 8: the rope pairs' sweep runs along the axis the links spread most on, so a hanging 256-point
		// cable (every link at one x) forms no self pair and touches nothing of its own, and one coiled on a floor still meets
		// itself (the never-pass-through case).
		TEST_CASE("PhysicsWorldRopes: a vertical cable sweeps its links along its length and touches nothing of its own")
		{
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle top = CreateBody(*world, glm::vec3(0.0f, 200.0f, 0.0f), PhysicsMotionType::Static);
			PhysicsRopeDescription description;
			description.Body = top;
			description.End.Attached = false;
			description.Settings = MakeSettings(127.5f);
			const RopeHandle rope = CreateRope(*world, description);
			REQUIRE(world->GetRopePoints(rope).size() == MaxRopePoints);
			for (uint32_t tick = 0; tick < 60; ++tick)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				for (const PhysicsRopeContact& contact : world->GetRopeState(rope).Contacts)
					CHECK_FALSE(contact.Rope.IsValid());
			}
		}

		TEST_CASE("PhysicsWorldRopes: a cable falling onto a floor beside loads pressed into it rests on the floor")
		{
			// Two static boxes (0.3 m) on a floor 1.2 m apart, a cable between them attached at the middle of each box's lower
			// inner edge, 0, 1 and 2 cm into the floor (as a load's attachment is pressed into a floor it rests on, the end of the
			// FeatureTest capstan's cable fallen from its bar), laid up and over 0.3 m above the floor and falling onto it. Only
			// the body that holds an end can hold it inside it, so the floor keeps its contacts with the links beside the ends.
			// The attachments lie on their boxes' surfaces or below them, outside (an end lies inside only deeper than 0.1 mm),
			// so the cable folds over each box's top edge while it hangs there and leaves the fold as it falls. The floor's
			// contacts at an end's own pressed point push nothing (that depth is the pinned end's, which its free neighbour never
			// undoes). So no inner point ever lies a millimetre below its radius above the floor; from tick 300 every inner point
			// lies within a millimetre of it, and the rope sleeps by tick 900. Without the end rule the floor dropped the links
			// beside an end, which sank deeper, so it dropped the next ones: the cable sank 0.35 to 0.51 m into the floor. The
			// boxes are static, so the case tests that rule alone.
			for (const float pressed : { 0.0f, 0.01f, 0.02f })
			{
				CAPTURE(pressed);
				Scope<PhysicsWorld> world = CreateWorld();
				CreateBody(*world, glm::vec3(0.0f, -0.5f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(50.0f, 0.5f, 50.0f) });
				const BodyHandle left = CreateBody(*world, glm::vec3(0.0f, 0.15f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.15f) });
				const BodyHandle right = CreateBody(*world, glm::vec3(1.5f, 0.15f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.15f) });
				PhysicsRopeSettings settings = MakeSettings(1.8f);
				settings.Radius = 0.01f;
				settings.SegmentLength = 0.1f;
				settings.Friction = 0.2f;
				PhysicsRopeDescription description = MakeRope(left, right, settings);
				description.Anchor = glm::vec3(0.15f, -0.15f - pressed, 0.0f);
				description.End.ConnectedAnchor = glm::vec3(-0.15f, -0.15f - pressed, 0.0f);
				description.Points = { glm::dvec3(0.15, -pressed, 0.0), glm::dvec3(0.15, 0.3, 0.0), glm::dvec3(1.35, 0.3, 0.0), glm::dvec3(1.35, -pressed, 0.0) };
				const RopeHandle rope = CreateRope(*world, description);
				float lowest = std::numeric_limits<float>::max();
				float worstRest = 0.0f;
				bool asleep = false;
				for (uint32_t tick = 0; tick < 900; ++tick)
				{
					REQUIRE(world->Step(FixedDelta, 1).has_value());
					const std::vector<glm::vec3> points = GetRopePointsFrom(*world, rope, glm::vec3(0.0f));
					for (size_t index = 1; index + 1 < points.size(); ++index)
					{
						lowest = std::min(lowest, points[index].y);
						if (tick >= 300)
							worstRest = std::max(worstRest, std::abs(points[index].y - settings.Radius));
					}
					asleep = world->GetRopeState(rope).Sleeping;
				}
				CAPTURE(lowest);
				CAPTURE(worstRest);
				CHECK(lowest > settings.Radius - 1.0e-3f);
				CHECK(worstRest <= 1.0e-3f);
				CHECK(asleep);
			}
		}

		TEST_CASE("PhysicsWorldRopes: a slack line between two loads on the ground forms on the floor, rests there and never drags them through")
		{
			// Two 10 kg boxes (0.3 m) on a floor 1 m thick, 1.7 m apart, joined at their facing sides' middles by a 3.4 m line: the
			// catenary it forms with dips about 1 m into the floor, beyond the floor's middle. Each point formed inside a body
			// other than its ends' own moves out of it the way the link from the point before it leaves it, so the line forms on
			// the floor: from its first step every inner point lies above the floor's top by its radius, less a millimetre, and
			// the boxes stay on the floor through 600 ticks. Formed inside, its contacts pushed the deep points out through the
			// floor's underside, and its load path dragged the boxes through the floor after them.
			Scope<PhysicsWorld> world = CreateWorld();
			CreateBody(*world, glm::vec3(0.0f, -0.5f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(50.0f, 0.5f, 50.0f) });
			const auto createLoad = [&world](float x)
			{
				BodyDescription description;
				description.Shape = CreateShape(BoxShapeGeometry{ .HalfExtents = glm::vec3(0.15f) });
				description.Pose.Position = glm::vec3(x, 0.15f, 0.0f);
				description.Mass = 10.0f;
				Result<BodyHandle> body = world->CreateBody(description);
				REQUIRE_MESSAGE(body.has_value(), body.error().ToString());
				return *body;
			};
			const BodyHandle left = createLoad(0.0f);
			const BodyHandle right = createLoad(2.0f);
			PhysicsRopeSettings settings = MakeSettings(3.4f);
			settings.Radius = 0.01f;
			settings.SegmentLength = 0.1f;
			PhysicsRopeDescription description = MakeRope(left, right, settings);
			description.Anchor = glm::vec3(0.15f, 0.0f, 0.0f);
			description.End.ConnectedAnchor = glm::vec3(-0.15f, 0.0f, 0.0f);
			const RopeHandle rope = CreateRope(*world, description);
			float lowest = std::numeric_limits<float>::max();
			float lowestLoad = std::numeric_limits<float>::max();
			for (uint32_t tick = 0; tick < 600; ++tick)
			{
				const std::vector<glm::vec3> points = GetRopePointsFrom(*world, rope, glm::vec3(0.0f));
				for (size_t index = 1; index + 1 < points.size(); ++index)
					lowest = std::min(lowest, points[index].y);
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				lowestLoad = std::min({ lowestLoad, world->GetPose(left).Position.y, world->GetPose(right).Position.y });
			}
			CHECK(lowest > settings.Radius - 1.0e-3f);
			CHECK(lowestLoad > 0.14f);
		}

		TEST_CASE("PhysicsWorldRopes: a taut cable over a bar holds against a crosswind below mu times its press")
		{
			// The capstan's cable sticks over the bar, its two sides alike, and presses it with its tension, about 96 N, over its
			// turning across the bar's two edges, about 3.2 radians: a press of about 300 N. Across the cable its contacts on the
			// bar hold by Coulomb's rule up to mu times that, about 95 N at mu = sqrt(0.2 x 0.5), against the 8 m/s crosswind's drag
			// on the 3 m cable, about 2.8 N (0.5 rho Cd 2r l v^2). Over 1,200 ticks no point on the bar's top moves 7 cm along it
			// (5.9 cm measured). The capstan slides along the cable in phases as its boxes swing, and a sliding run has no cone
			// across it (its side friction its own contacts', decision 3D): of the 5.9 cm, 4.3 cm came while the run slid, most of
			// it in one slide at windy ticks 906 to 923, and 1.6 cm while it stuck, at ticks 439 and 440, as points crossed into the
			// measured top (the measurement's own geometry, the pre-fix total; no creep). The bound was 5 cm (1.6 cm measured) until a
			// pressed contact whose point lies out of the surface restored nothing (the W70.4 physics review's finding 1), which
			// changed the boxes' swing so that slide came (the lead's rule: a drift while sliding sets the bound from its
			// measurement). Held only by the cable's own weight on the bar, its contacts' friction let the drag slide the cable
			// 0.48 m along the bar, nearly to its end.
			CHECK(BlowAcrossBar(8.0f, 0.5f) < 0.07f);
		}

		TEST_CASE("PhysicsWorldRopes: a taut cable over a bar slides before a crosswind above mu times its press")
		{
			// The twin: the bar's friction 0.01, so the press holds up to about 13 N across the cable (mu = sqrt(0.2 x 0.01)),
			// against a 30 m/s crosswind's drag of about 39 N: the cable slides along the bar and off its end (0.88 m measured).
			CHECK(BlowAcrossBar(30.0f, 0.01f) > 0.5f);
		}

		TEST_CASE("PhysicsWorldRopes: a load hung over a ledge in a crosswind along its edge stays near its statics")
		{
			// Perf's ropes scene in a steady 10 m/s wind along the edge: the hover 6 m in over the ledge, the 300 kg load 31 m under
			// the edge. The cable's drag (at most about 66 N on its 90 m) pushes the cable along the edge; the load path's pull
			// across the cable there (W70.4's pull, a force toward the run's statics) holds the run near its shortest path, so the
			// load sways about as far as the same load on a free 90 m cable in the same wind (the twin). Without the pull the light
			// cable alone set the run's place and the load path carried the load after it, 22.85 m along the edge in Perf's probe,
			// rising 3.9 m.
			LedgeHoist twin = HangOverLedge(2.3f, false, 0.5f, 0.5f, 0.0f);
			const CrosswindRun free = BlowOverLedge(twin, 10.0f);
			float freeSway = 0.0f;
			for (const float z : free.Z)
				freeSway = std::max(freeSway, std::abs(z));
			LedgeHoist hoist = HangOverLedge(-4.0f, true, 0.5f, 0.5f, 0.0f);
			const CrosswindRun run = BlowOverLedge(hoist, 10.0f);
			REQUIRE(hoist.World->GetRopeState(hoist.Rope).Wraps > 0);
			float sway = 0.0f;
			for (const float z : run.Z)
				sway = std::max(sway, std::abs(z));
			CAPTURE(freeSway);
			CAPTURE(sway);
			// Near the statics: no farther than the free cable's sway and a metre.
			CHECK(sway <= freeSway + 1.0f);
			// No drift: the last swing's mean Z (its last 720 ticks, a 12 s swing along the edge) within 0.25 m of the first's.
			const auto mean = [&run](size_t from)
			{
				return std::accumulate(run.Z.begin() + static_cast<std::ptrdiff_t>(from), run.Z.begin() + static_cast<std::ptrdiff_t>(from + 720), 0.0f) / 720.0f;
			};
			CAPTURE(mean(0));
			CAPTURE(mean(run.Z.size() - 720));
			CHECK(std::abs(mean(run.Z.size() - 720) - mean(0)) < 0.25f);
			// No energy from nowhere: the load's energy rises by at most the work the cable's whole drag could do along its path
			// in Z (the drag at most RopeAirDensity Cd r L v^2, along Z), and 100 J; in any one tick by at most that tick's share
			// and 1 J.
			const PhysicsRopeSettings settings = MakeSettings(90.0f);
			const double drag = static_cast<double>(RopeAirDensity * settings.DragCoefficient * settings.Radius * 90.0f * 100.0f);
			double travelled = 0.0;
			for (size_t tick = 1; tick < run.Z.size(); ++tick)
			{
				const double step = std::abs(static_cast<double>(run.Z[tick] - run.Z[tick - 1]));
				travelled += step;
				CHECK(run.Energy[tick] - run.Energy[tick - 1] <= drag * step + 1.0);
				CHECK(run.Energy[tick] - run.Energy.front() <= drag * travelled + 100.0);
			}
		}

		TEST_CASE("PhysicsWorldRopes: a run off its shortest path along a frictionless edge returns toward it, and a frictional one holds")
		{
			// No wind: the load hung over the ledge's edge settles for 300 ticks, then swings along the edge at 1 m/s. On a
			// frictionless edge the run keeps to the shortest path from the hover (at Z 0) to the swinging load, about 59/90 of the
			// load's Z (the upper span's share of the path): the run moves under the load. With friction 1 on both (mu 1) and the
			// hover 30 m in over the ledge, the cable bends about 0.5 rad over the edge, a press of about 1,500 N whose cone exceeds
			// the pull across it (under 200 N at the swing's 1 m), and the run stays where it was while the load swings about it.
			// Coverage of the pull's statics on both sides of the cone, not the pull's regression case (the crosswind case above
			// is): it passes without the pull too, since in still air a taut cable's own tension already draws its run to the
			// shortest path.
			const auto swing = [](float hoverX, float friction, std::vector<glm::vec2>& path)
			{
				LedgeHoist hoist = HangOverLedge(hoverX, true, friction, friction, 0.0f);
				StepWorld(*hoist.World, 300);
				hoist.World->SetLinearVelocity(hoist.Load, glm::vec3(0.0f, 0.0f, 1.0f));
				for (uint32_t tick = 0; tick < 300; ++tick)
				{
					StepWorld(*hoist.World, 1);
					REQUIRE(hoist.World->GetRopeState(hoist.Rope).Wraps > 0);
					path.emplace_back(hoist.World->GetPose(hoist.Load).Position.z, GetWrapZ(*hoist.World, hoist.Rope, hoist.Ledge));
				}
			};
			std::vector<glm::vec2> frictionless;
			swing(-4.0f, 0.0f, frictionless);
			const auto widest = std::max_element(frictionless.begin(), frictionless.end(), [](const glm::vec2& a, const glm::vec2& b)
			{
				return std::abs(a.x) < std::abs(b.x);
			});
			CAPTURE(widest->x);
			CAPTURE(widest->y);
			CHECK(std::abs(widest->x) > 0.5f);
			CHECK(widest->y == doctest::Approx(widest->x * 59.0f / 90.0f).epsilon(0.25));
			std::vector<glm::vec2> held;
			swing(-28.0f, 1.0f, held);
			float runMoved = 0.0f;
			float loadMoved = 0.0f;
			for (const glm::vec2& tick : held)
			{
				loadMoved = std::max(loadMoved, std::abs(tick.x));
				runMoved = std::max(runMoved, std::abs(tick.y));
			}
			CAPTURE(loadMoved);
			CAPTURE(runMoved);
			CHECK(loadMoved > 0.5f);
			CHECK(runMoved < 0.05f);
		}

		TEST_CASE("PhysicsWorldRopes: a cable over a thin bar with its loads hanging at its edges stays on the bar")
		{
			// The FeatureTest capstan over a static bar 0.8 m wide, 0.4 m deep and 1 m long whose top is 5.2 m above a ground: two
			// 10 kg boxes (0.3 m, linear damping 1) hanging from a 3 m cable laid straight 0.1 m above the bar, from the inner
			// face of one to the other's, 1.1 m beyond each edge. They swing down and hang just below the bar's edges, the cable
			// running down its side faces and below it. Over 900 ticks no cable point enters the bar or the ground (deeper than a
			// millimetre), the cable keeps touching the bar, and its path stays over it (at least the bar's width and both
			// sides' hanging lengths). The scenario of the report that found the floor fix (the scene's capstan in its wind slid off
			// the bar's end and its cable sank through the floor): it passes with and without that fix, which "a cable falling onto
			// a floor beside loads pressed into it rests on the floor" proves; it stays as the thin bar's coverage.
			constexpr glm::vec3 BarCentre(0.0f, 5.0f, 0.0f);
			constexpr glm::vec3 BarHalf(0.4f, 0.2f, 0.5f);
			Scope<PhysicsWorld> world = CreateWorld();
			CreateBody(*world, glm::vec3(0.0f, -0.5f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(50.0f, 0.5f, 50.0f) });
			const BodyHandle bar = CreateBody(*world, BarCentre, PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = BarHalf });
			const auto createLoad = [&world](float x)
			{
				BodyDescription description;
				description.Shape = CreateShape(BoxShapeGeometry{ .HalfExtents = glm::vec3(0.15f) });
				description.Pose.Position = glm::vec3(x, 5.3f, 0.0f);
				description.Mass = 10.0f;
				description.LinearDamping = 1.0f;
				Result<BodyHandle> body = world->CreateBody(description);
				REQUIRE_MESSAGE(body.has_value(), body.error().ToString());
				return *body;
			};
			const BodyHandle left = createLoad(-1.65f);
			const BodyHandle right = createLoad(1.65f);
			PhysicsRopeSettings settings = MakeSettings(3.0f);
			settings.Radius = 0.01f;
			settings.SegmentLength = 0.1f;
			settings.Friction = 0.2f;
			PhysicsRopeDescription description = MakeRope(left, right, settings);
			description.Anchor = glm::vec3(0.15f, 0.0f, 0.0f);
			description.End.ConnectedAnchor = glm::vec3(-0.15f, 0.0f, 0.0f);
			const RopeHandle rope = CreateRope(*world, description);
			uint32_t touching = 0;
			for (uint32_t tick = 0; tick < 900; ++tick)
			{
				CAPTURE(tick);
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				const std::vector<glm::vec3> points = GetRopePointsFrom(*world, rope, glm::vec3(0.0f));
				for (const glm::vec3& point : points)
				{
					const glm::vec3 inside = BarHalf - glm::abs(point - BarCentre);
					REQUIRE_FALSE(std::min({ inside.x, inside.y, inside.z }) > 1.0e-3f);
					REQUIRE(point.y > -1.0e-3f);
				}
				const PhysicsRopeState state = world->GetRopeState(rope);
				const bool onBar = std::any_of(state.Contacts.begin(), state.Contacts.end(), [bar](const PhysicsRopeContact& contact)
				{
					return contact.Body == bar;
				});
				touching += onBar ? 1u : 0u;
				if (tick >= 200)
					REQUIRE(state.PathLength > 2.0f * BarHalf.x + 1.0f);
			}
			CHECK(touching > 800);
		}

		TEST_CASE("PhysicsWorldRopes: a slack line between two loads on a terrain or a mesh floor forms above it, rests there and never drags them through")
		{
			// The W70.4 physics review's finding 3: the slack line formed into the floor (its catenary dips about 1 m below the
			// loads) on a terrain's height field and on a static triangle mesh, surfaces without an inside. Each point whose link
			// from the point before runs into the surface for more than four radii moves onto it, so from its first step every
			// inner point lies above the surface by its radius, less a millimetre, and the boxes stay on it through 600 ticks (the
			// radius and the boxes' 0.15 m measured on both). Without the fix the line lay 1.25 m (the terrain) and 1.21 m (the
			// mesh) below the surface.
			// The back ray from a point beneath the surface hit the entered triangle from behind, its chord read nothing, and the
			// line stayed below the surface, where no contact reaches it (a contact meets front faces only).
			const auto formOn = [](const PhysicsShapeGeometry& ground, const glm::vec3& groundAt)
			{
				Scope<PhysicsWorld> world = CreateWorld();
				CreateBody(*world, groundAt, PhysicsMotionType::Static, 1.0f, ground);
				const auto createLoad = [&world](float x)
				{
					BodyDescription description;
					description.Shape = CreateShape(BoxShapeGeometry{ .HalfExtents = glm::vec3(0.15f) });
					description.Pose.Position = glm::vec3(x, 0.15f, 0.0f);
					description.Mass = 10.0f;
					Result<BodyHandle> body = world->CreateBody(description);
					REQUIRE_MESSAGE(body.has_value(), body.error().ToString());
					return *body;
				};
				const BodyHandle left = createLoad(0.0f);
				const BodyHandle right = createLoad(2.0f);
				PhysicsRopeSettings settings = MakeSettings(3.4f);
				settings.Radius = 0.01f;
				settings.SegmentLength = 0.1f;
				PhysicsRopeDescription description = MakeRope(left, right, settings);
				description.Anchor = glm::vec3(0.15f, 0.0f, 0.0f);
				description.End.ConnectedAnchor = glm::vec3(-0.15f, 0.0f, 0.0f);
				const RopeHandle rope = CreateRope(*world, description);
				float lowest = std::numeric_limits<float>::max();
				float lowestLoad = std::numeric_limits<float>::max();
				for (uint32_t tick = 0; tick < 600; ++tick)
				{
					const std::vector<glm::vec3> points = GetRopePointsFrom(*world, rope, glm::vec3(0.0f));
					for (size_t index = 1; index + 1 < points.size(); ++index)
						lowest = std::min(lowest, points[index].y);
					REQUIRE(world->Step(FixedDelta, 1).has_value());
					lowestLoad = std::min({ lowestLoad, world->GetPose(left).Position.y, world->GetPose(right).Position.y });
				}
				CAPTURE(lowest);
				CAPTURE(lowestLoad);
				CHECK(lowest > settings.Radius - 1.0e-3f);
				CHECK(lowestLoad > 0.14f);
			};
			SUBCASE("a terrain's height field")
			{
				// Flat at height 0, 32 m square, centred on the loads.
				constexpr uint32_t Samples = 33;
				formOn(HeightFieldShapeGeometry{ .Heights = std::vector<float>(Samples * Samples, 0.0f), .SampleCount = Samples, .CellSize = glm::vec2(1.0f) },
					glm::vec3(-15.0f, 0.0f, -16.0f));
			}
			SUBCASE("a static mesh")
			{
				// Two triangles at height 0, 20 m square, facing up.
				formOn(MeshShapeGeometry{ .Vertices = { glm::vec3(-10.0f, 0.0f, -10.0f), glm::vec3(10.0f, 0.0f, -10.0f), glm::vec3(10.0f, 0.0f, 10.0f), glm::vec3(-10.0f, 0.0f, 10.0f) },
						   .Indices = { 0, 3, 2, 0, 2, 1 } },
					glm::vec3(0.0f));
			}
		}

		TEST_CASE("PhysicsWorldRopes: a rope between kinematic and static bodies returns its material excess")
		{
			// The W70.4 physics review's finding 4: the sleeping load's case with the load replaced by a static anchor, its start
			// a kinematic beam, its pusher reaching 0.3 m past the line and its spacing 0.5 m (a wrap's layout events leave
			// millimetres there). A kinematic pusher wraps the cable and withdraws, leaving the load path's material excess; Jolt
			// never solves a path without a Dynamic body, and the cable, still a moving one, returns the excess: within a
			// millimetre 120 ticks after the withdrawal (2.80 mm at the withdrawal, 0.84 mm after it, measured). Gated on Jolt's
			// solve, the return never ran on such a path, and the excess stayed in its spring readings for good (6.78 mm).
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle beam = CreateBody(*world, glm::vec3(0.0f, 10.0f, 0.0f), PhysicsMotionType::Kinematic, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.2f) });
			const BodyHandle anchor = CreateBody(*world, glm::vec3(0.0f, 0.0f, 0.0f), PhysicsMotionType::Static, 1.0f, SphereShapeGeometry{ .Radius = 0.2f });
			const BodyHandle pusher = CreateBody(*world, glm::vec3(1.0f, 5.0f, 0.0f), PhysicsMotionType::Kinematic, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.1f, 0.1f, 0.5f) });
			PhysicsRopeSettings settings = MakeSettings(10.0f);
			settings.Stiffness = 1.0e7f;
			settings.Friction = 0.0f;
			settings.Radius = 0.02f;
			settings.SegmentLength = 0.5f;
			const RopeHandle rope = CreateRope(*world, MakeRope(beam, anchor, settings));
			uint32_t wrapped = 0;
			for (uint32_t tick = 0; tick < 240; ++tick)
			{
				const float x = tick < 120 ? 1.0f - 1.3f * static_cast<float>(tick + 1) / 120.0f : -0.3f + 1.3f * static_cast<float>(tick - 119) / 120.0f;
				world->MoveKinematic(pusher, PhysicsPose{ .Position = glm::vec3(x, 5.0f, 0.0f) }, FixedDelta);
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				wrapped = std::max(wrapped, world->GetRopeState(rope).Wraps);
			}
			REQUIRE(wrapped >= 1);
			const float withdrawn = world->GetRopeState(rope).MaterialExcess;
			StepWorld(*world, 120);
			const float returned = world->GetRopeState(rope).MaterialExcess;
			CAPTURE(withdrawn);
			CAPTURE(returned);
			CHECK(std::abs(withdrawn) >= 0.002f);
			CHECK(std::abs(returned) <= 0.001f);
		}

		TEST_CASE("PhysicsWorldRopes: a cable let go of beside a floor, or pinned below its top, stays on the floor")
		{
			// The W70.4 physics review's finding 7. The floor case's cable (its ends 2 cm into the floor under two boxes' inner
			// edges) rests for 300 ticks; then its end is let go of, and through 600 ticks every inner point stays above the floor
			// by its radius, less a millimetre. Its twin pins the end at a world point 2 cm below the floor's top instead of on the
			// second box. Only an end's own body holds it inside: a free end's, the body it was let go from (the box, which its
			// point lies outside), and nothing an end at a world point: 0.19 mm under the radius at the lowest after the letting go,
			// none for the world point (measured). Held inside by any body, the floor dropped the links beside either end, and the
			// cable sank through it: 0.19 m and 0.62 m under the floor's top.
			const auto settle = [](bool worldPoint, bool letGo)
			{
				constexpr float Pressed = 0.02f;
				Scope<PhysicsWorld> world = CreateWorld();
				CreateBody(*world, glm::vec3(0.0f, -0.5f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(50.0f, 0.5f, 50.0f) });
				const auto createLoad = [&world](float x)
				{
					BodyDescription description;
					description.Shape = CreateShape(BoxShapeGeometry{ .HalfExtents = glm::vec3(0.15f) });
					description.Pose.Position = glm::vec3(x, 0.15f, 0.0f);
					description.Mass = 10.0f;
					description.LinearDamping = 1.0f;
					Result<BodyHandle> body = world->CreateBody(description);
					REQUIRE_MESSAGE(body.has_value(), body.error().ToString());
					return *body;
				};
				const BodyHandle left = createLoad(0.0f);
				const BodyHandle right = worldPoint ? BodyHandle() : createLoad(1.5f);
				PhysicsRopeSettings settings = MakeSettings(1.8f);
				settings.Radius = 0.01f;
				settings.SegmentLength = 0.1f;
				settings.Friction = 0.2f;
				PhysicsRopeDescription description = MakeRope(left, right, settings, glm::vec3(1.35f, -Pressed, 0.0f));
				description.Anchor = glm::vec3(0.15f, -0.15f - Pressed, 0.0f);
				if (!worldPoint)
					description.End.ConnectedAnchor = glm::vec3(-0.15f, -0.15f - Pressed, 0.0f);
				description.Points = { glm::dvec3(0.15, -Pressed, 0.0), glm::dvec3(0.15, 0.3, 0.0), glm::dvec3(1.35, 0.3, 0.0), glm::dvec3(1.35, -Pressed, 0.0) };
				const RopeHandle rope = CreateRope(*world, description);
				StepWorld(*world, 300);
				if (letGo)
					REQUIRE(world->SetRopeEnd(rope, PhysicsRopeEndDescription{ .Attached = false }).has_value());
				float lowest = std::numeric_limits<float>::max();
				for (uint32_t tick = 0; tick < 600; ++tick)
				{
					REQUIRE(world->Step(FixedDelta, 1).has_value());
					const std::vector<glm::vec3> points = GetRopePointsFrom(*world, rope, glm::vec3(0.0f));
					for (size_t index = 1; index + 1 < points.size(); ++index)
						lowest = std::min(lowest, points[index].y);
				}
				return lowest;
			};
			const float letGo = settle(false, true);
			const float pinned = settle(true, false);
			CAPTURE(letGo);
			CAPTURE(pinned);
			CHECK(letGo > 0.01f - 1.0e-3f);
			CHECK(pinned > 0.01f - 1.0e-3f);
		}

		TEST_CASE("PhysicsWorldRopes: a taut cable over a bar holds against a crosswind below mu times its press while its winch pays out")
		{
			// The W70.4 physics review's finding 6, coverage: the hold case with its start's winch paying out at 0.1 m/s through
			// the windy ticks, a new cable point every 60 ticks. The press reads each sticking run where its material lies now, as
			// the pull does (a winch's split shifts every point after the first by one): over 1,200 ticks no point on the bar's
			// top moves 5 cm along it (0.9 mm measured; 4.8 mm with the press on the old points, which this slow winch cannot tell
			// apart). Faster, the material paid out crosses the bar and its run slides: a sliding run has no cone across it, its
			// side friction its own contacts' (decision 3D), and at 0.5 m/s the cable drifts 0.63 m along the bar (0.60 m before the fix).
			CHECK(BlowAcrossBar(8.0f, 0.5f, 0.1f) < 0.05f);
		}

		TEST_CASE("PhysicsWorldRopes: a cable pressed over a bar that drops away is never thrown up from it")
		{
			// The W70.4 physics review's finding 1. The capstan's cable sticks over its bar, Kinematic here, settled for 300 ticks
			// without wind; then the bar drops at 2 m/s for 15 ticks, faster than the cable can follow it at first. Its run's
			// contacts are pressed (the load path's press holds the cable across while its points lie within a radius of the
			// surface), and the surface leaves them: no cable point that lay on the bar's top rises more than a millimetre above
			// where it lay, on any tick. Restored by its lift, into the surface, as a contact whose point is in it is, each
			// lifted pressed point was thrown off at its lift over the substep.
			BarCapstan capstan = MakeBarCapstan(0.5f, PhysicsMotionType::Kinematic);
			PhysicsWorld& world = *capstan.World;
			StepWorld(world, 300);
			REQUIRE(world.GetRopeState(capstan.Rope).Wraps > 0);
			const std::vector<glm::vec3> rested = GetRopePointsFrom(world, capstan.Rope, glm::vec3(0.0f));
			std::vector<size_t> onTop;
			for (size_t index = 0; index < rested.size(); ++index)
			{
				if (std::abs(rested[index].x) < 0.3f && rested[index].y > 5.1f)
					onTop.push_back(index);
			}
			REQUIRE(onTop.size() >= 4);
			float risen = -std::numeric_limits<float>::max();
			for (uint32_t tick = 0; tick < 15; ++tick)
			{
				world.MoveKinematic(capstan.Bar, PhysicsPose{ .Position = glm::vec3(0.0f, 5.0f - 2.0f * static_cast<float>(tick + 1) * FixedDelta, 0.0f) }, FixedDelta);
				REQUIRE(world.Step(FixedDelta, 1).has_value());
				const std::vector<glm::vec3> points = GetRopePointsFrom(world, capstan.Rope, glm::vec3(0.0f));
				REQUIRE(points.size() == rested.size());
				for (const size_t index : onTop)
					risen = std::max(risen, points[index].y - rested[index].y);
			}
			CAPTURE(risen);
			CHECK(risen <= 1.0e-3f);
		}

		TEST_CASE("PhysicsWorldRopes: two cables formed through each other part without being thrown")
		{
			// The W70.4 physics review's finding 9. Without gravity, two cables (radius 2 cm, 4.02 m between static posts 4 m apart)
			// formed straight across each other, 5 mm apart where they cross: 3.5 cm of overlap. Their rope contact pushes the
			// overlap they began the step with out without velocity, as a body contact does: after the first tick no cable point
			// moves faster than 0.25 m/s (0.125 m/s measured). Pushed out as velocity, the overlap threw the crossing points at
			// 2.84 m/s.
			Scope<PhysicsWorld> world = CreateWorld();
			REQUIRE(world->SetGravity(glm::vec3(0.0f)).has_value());
			const auto post = [&world](const glm::vec3& at)
			{
				return CreateBody(*world, at, PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.05f) });
			};
			PhysicsRopeSettings settings = MakeSettings(4.02f);
			settings.Radius = 0.02f;
			settings.SegmentLength = 0.1f;
			const auto straight = [&settings](const BodyHandle from, const BodyHandle to, const glm::dvec3& a, const glm::dvec3& b)
			{
				PhysicsRopeDescription description = MakeRope(from, to, settings);
				description.Points = { a, b };
				return description;
			};
			const BodyHandle west = post(glm::vec3(-2.0f, 0.0f, 0.0f));
			const BodyHandle east = post(glm::vec3(2.0f, 0.0f, 0.0f));
			const BodyHandle south = post(glm::vec3(0.0f, 0.005f, -2.0f));
			const BodyHandle north = post(glm::vec3(0.0f, 0.005f, 2.0f));
			const RopeHandle first = CreateRope(*world, straight(west, east, glm::dvec3(-2.0, 0.0, 0.0), glm::dvec3(2.0, 0.0, 0.0)));
			const RopeHandle second = CreateRope(*world, straight(south, north, glm::dvec3(0.0, 0.005, -2.0), glm::dvec3(0.0, 0.005, 2.0)));
			StepWorld(*world, 1);
			float fastest = 0.0f;
			for (uint32_t tick = 0; tick < 60; ++tick)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				for (const RopeHandle rope : { first, second })
				{
					const std::vector<glm::vec3> points = world->GetRopePoints(rope);
					const std::vector<glm::vec3> previous = world->GetRopePreviousPoints(rope);
					REQUIRE(points.size() == previous.size());
					for (size_t index = 0; index < points.size(); ++index)
						fastest = std::max(fastest, GetDistance(points[index], previous[index]) / FixedDelta);
				}
			}
			CAPTURE(fastest);
			CHECK(fastest < 0.25f);
		}

		TEST_CASE("PhysicsWorldRopes: a cable whose end is pinned on a floor lies on it and sleeps")
		{
			// The W70.4 physics review's finding 2. A 3 m cable (radius 1 cm, spacing 0.1 m) from 2 cm under a static post's
			// underside, 0.88 m above a static floor, to a world point on the floor's top 2 m away: it lies on the floor from its
			// end. The floor's contacts at the pinned end's own point (its depth is the end's, which moving the free neighbour never
			// changes) push nothing: from tick 300, each inner point within 0.5 m of the end lies within a millimetre of its radius
			// above the floor, the end's free neighbour moves under a millimetre in a tick, and the rope sleeps by tick 900. Pushed
			// every substep by twice the end's depth, the neighbour fluttered over the floor and the cable never slept.
			Scope<PhysicsWorld> world = CreateWorld();
			CreateBody(*world, glm::vec3(0.0f, -0.5f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(50.0f, 0.5f, 50.0f) });
			const BodyHandle post = CreateBody(*world, glm::vec3(0.0f, 1.0f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.1f) });
			constexpr glm::vec3 End(2.0f, 0.0f, 0.0f);
			PhysicsRopeSettings settings = MakeSettings(3.0f);
			settings.Radius = 0.01f;
			settings.SegmentLength = 0.1f;
			settings.Friction = 0.5f;
			PhysicsRopeDescription description = MakeRope(post, BodyHandle(), settings, End);
			description.Anchor = glm::vec3(0.0f, -0.12f, 0.0f);
			const RopeHandle rope = CreateRope(*world, description);
			float worstHeight = 0.0f;
			float fastest = 0.0f;
			bool asleep = false;
			std::vector<glm::vec3> before = GetRopePointsFrom(*world, rope, glm::vec3(0.0f));
			for (uint32_t tick = 0; tick < 900; ++tick)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				const std::vector<glm::vec3> points = GetRopePointsFrom(*world, rope, glm::vec3(0.0f));
				REQUIRE(points.size() == before.size());
				if (tick >= 300)
				{
					for (size_t index = 1; index + 1 < points.size(); ++index)
					{
						if (GetDistance(points[index], End) < 0.5f)
							worstHeight = std::max(worstHeight, std::abs(points[index].y - settings.Radius));
					}
					fastest = std::max(fastest, GetDistance(points[points.size() - 2], before[before.size() - 2]));
				}
				before = points;
				asleep = world->GetRopeState(rope).Sleeping;
			}
			CAPTURE(worstHeight);
			CAPTURE(fastest);
			CHECK(worstHeight <= 1.0e-3f);
			CHECK(fastest < 1.0e-3f);
			CHECK(asleep);
		}

		TEST_CASE("PhysicsWorldRopes: a cable from a post's centre with its first point on the post's underside comes to rest and sleeps")
		{
			// A 3 m cable (radius 1 cm, spacing 0.1 m) from a static 0.2 m post's centre, 1 m above a static floor, to the floor's
			// top 2 m away, and its mirror beside it, from the floor's top to a second post's centre. The first link's outer point
			// (the last link's inner one) is never farther from the post's centre than the post's half width, so it never lies a
			// radius clear of the post: the post touches neither it nor the links from the centre to it. Read from Jolt's contacts,
			// the link from that point read clear of the post's underside on a third of the steps, the post's contact there pushed
			// the point a radius below the face, and the first link pulled it back every substep: the cable jittered 2 cm a tick and
			// never slept. Both cables come to rest, their hanging spans' swing decaying at the slack ring's rate (decision 3D), and
			// sleep within 1,500 ticks.
			Scope<PhysicsWorld> world = CreateWorld();
			const BodyHandle floor = CreateBody(*world, glm::vec3(0.0f, -0.5f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(50.0f, 0.5f, 50.0f) });
			const BodyHandle post = CreateBody(*world, glm::vec3(0.0f, 1.0f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.1f) });
			const BodyHandle mirrorPost = CreateBody(*world, glm::vec3(0.0f, 1.0f, 1.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(0.1f) });
			PhysicsRopeSettings settings = MakeSettings(3.0f);
			settings.Radius = 0.01f;
			settings.SegmentLength = 0.1f;
			settings.Friction = 0.5f;
			const RopeHandle rope = CreateRope(*world, MakeRope(post, BodyHandle(), settings, glm::vec3(2.0f, 0.0f, 0.0f)));
			PhysicsRopeDescription mirror = MakeRope(floor, mirrorPost, settings);
			mirror.Anchor = glm::vec3(2.0f, 0.5f, 1.0f);
			const RopeHandle mirrored = CreateRope(*world, mirror);
			int32_t asleepAt = -1;
			int32_t mirrorAsleepAt = -1;
			for (uint32_t tick = 0; tick < 1500; ++tick)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				if (asleepAt < 0 && world->GetRopeState(rope).Sleeping)
					asleepAt = static_cast<int32_t>(tick);
				if (mirrorAsleepAt < 0 && world->GetRopeState(mirrored).Sleeping)
					mirrorAsleepAt = static_cast<int32_t>(tick);
			}
			CAPTURE(asleepAt);
			CAPTURE(mirrorAsleepAt);
			CHECK(world->GetRopeState(rope).Sleeping);
			CHECK(world->GetRopeState(mirrored).Sleeping);
		}

		TEST_CASE("PhysicsWorldRopes: a cable landing on a floor beside Dynamic loads never throws them")
		{
			// The W70.4 pinch fixes' backstop (ADR 0094). The floor case's scene with its loads Dynamic (10 kg boxes, linear damping 1) and their
			// attachments on their lower inner edges: the cable laid up and over 0.3 m above the floor falls onto it. As it lands,
			// sticking runs form on the floor at its bends, and a run's entry hopping three points gave its slack side the
			// material, past the 3 % cap. The backstop takes what passes the cap from the slack segments first, so it never makes
			// a segment taut where the cable is not stretched: no box rises more than 2 cm off the floor, and the boxes' energy
			// (kinetic and potential) never gains 0.5 J in a tick. Taken off the first segment whole, the excess made it taut at
			// 2 kN for a tick, and the left box was thrown 0.4 m up.
			Scope<PhysicsWorld> world = CreateWorld();
			CreateBody(*world, glm::vec3(0.0f, -0.5f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(50.0f, 0.5f, 50.0f) });
			constexpr float LoadMass = 10.0f;
			const auto createLoad = [&world](float x)
			{
				BodyDescription description;
				description.Shape = CreateShape(BoxShapeGeometry{ .HalfExtents = glm::vec3(0.15f) });
				description.Pose.Position = glm::vec3(x, 0.15f, 0.0f);
				description.Mass = LoadMass;
				description.LinearDamping = 1.0f;
				Result<BodyHandle> body = world->CreateBody(description);
				REQUIRE_MESSAGE(body.has_value(), body.error().ToString());
				return *body;
			};
			const std::array<BodyHandle, 2> loads{ createLoad(0.0f), createLoad(1.5f) };
			PhysicsRopeSettings settings = MakeSettings(1.8f);
			settings.Radius = 0.01f;
			settings.SegmentLength = 0.1f;
			settings.Friction = 0.2f;
			PhysicsRopeDescription description = MakeRope(loads[0], loads[1], settings);
			description.Anchor = glm::vec3(0.15f, -0.15f, 0.0f);
			description.End.ConnectedAnchor = glm::vec3(-0.15f, -0.15f, 0.0f);
			description.Points = { glm::dvec3(0.15, 0.0, 0.0), glm::dvec3(0.15, 0.3, 0.0), glm::dvec3(1.35, 0.3, 0.0), glm::dvec3(1.35, 0.0, 0.0) };
			static_cast<void>(CreateRope(*world, description));
			const auto energy = [&world, &loads]()
			{
				double sum = 0.0;
				for (const BodyHandle load : loads)
				{
					const glm::dvec3 velocity(world->GetLinearVelocity(load));
					sum += static_cast<double>(LoadMass)
						* (0.5 * glm::dot(velocity, velocity) + static_cast<double>(Gravity) * static_cast<double>(world->GetPose(load).Position.y));
				}
				return sum;
			};
			float highest = 0.0f;
			double tickGain = -std::numeric_limits<double>::max();
			double before = energy();
			for (uint32_t tick = 0; tick < 300; ++tick)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				for (const BodyHandle load : loads)
					highest = std::max(highest, world->GetPose(load).Position.y - 0.15f);
				const double now = energy();
				tickGain = std::max(tickGain, now - before);
				before = now;
			}
			CAPTURE(highest);
			CAPTURE(tickGain);
			CHECK(highest < 0.02f);
			CHECK(tickGain < 0.5);
		}

		TEST_CASE("PhysicsWorldRopes: a cable pinched under a resting box never pushes it")
		{
			// The W70.4 pinch fixes' squash (ADR 0094). A 2.02 m cable (radius 1 cm, spacing 0.1 m) lies asleep on a static floor
			// between a small static sphere and a world point 2 m apart; then a 10 kg box (0.3 m) is created resting on the floor
			// across its middle, its underside 2 cm through the cable. The box's and the floor's contacts hold the points under it
			// from opposite sides, so neither pushes: the cable stays where it lies, squashed, and over 600 ticks the box moves under
			// a millimetre and the rope sleeps again within 300 ticks. Pushed out by each in turn, the pinched points were pressed
			// 2 cm into the floor and kinked every tick, the kinks made runs on the floor whose path read longer than the cable, and
			// the rope never slept.
			Scope<PhysicsWorld> world = CreateWorld();
			CreateBody(*world, glm::vec3(0.0f, -0.5f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(50.0f, 0.5f, 50.0f) });
			const BodyHandle start = CreateBody(*world, glm::vec3(-1.0f, 0.01f, 0.0f), PhysicsMotionType::Static, 1.0f, SphereShapeGeometry{ .Radius = 0.005f });
			PhysicsRopeSettings settings = MakeSettings(2.02f);
			settings.Radius = 0.01f;
			settings.SegmentLength = 0.1f;
			PhysicsRopeDescription description = MakeRope(start, BodyHandle(), settings, glm::vec3(1.0f, 0.01f, 0.0f));
			description.Points = { glm::dvec3(-1.0, 0.01, 0.0), glm::dvec3(1.0, 0.01, 0.0) };
			const RopeHandle rope = CreateRope(*world, description);
			StepWorld(*world, 60);
			REQUIRE(world->GetRopeState(rope).Sleeping);
			BodyDescription box;
			box.Shape = CreateShape(BoxShapeGeometry{ .HalfExtents = glm::vec3(0.15f) });
			box.Pose.Position = glm::vec3(0.0f, 0.15f, 0.0f);
			box.Mass = 10.0f;
			Result<BodyHandle> created = world->CreateBody(box);
			REQUIRE_MESSAGE(created.has_value(), created.error().ToString());
			const glm::vec3 rested = world->GetPose(*created).Position;
			float moved = 0.0f;
			int32_t asleepAt = -1;
			for (uint32_t tick = 0; tick < 600; ++tick)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				moved = std::max(moved, GetDistance(world->GetPose(*created).Position, rested));
				if (asleepAt < 0 && world->GetRopeState(rope).Sleeping)
					asleepAt = static_cast<int32_t>(tick);
			}
			CAPTURE(moved);
			CAPTURE(asleepAt);
			CHECK(moved < 1.0e-3f);
			CHECK(asleepAt >= 0);
			CHECK(asleepAt < 300);
			CHECK(world->GetRopeState(rope).Sleeping);
		}

		TEST_CASE("PhysicsWorldRopes: a cable formed through a box in mid-air keeps its points outside the box where they formed")
		{
			// The W70.4 pinch fixes' formation (ADR 0094). A 2 m cable (radius 1 cm, spacing 0.1 m) given straight from a small
			// static sphere at (-1, 5, 0) to a world point at (1, 5, 0), through a static 0.3 m box at (0, 5, 0). A point beyond
			// the box moves only if the cable as formed comes back into the box after it, so once formed every point formed
			// outside the box lies within a centimetre of where it formed, and the three formed inside lie out of the box by their
			// radius, less a millimetre. Tested by its link from the moved point before it, every point after the box moved too,
			// piling at the box's entry face.
			Scope<PhysicsWorld> world = CreateWorld();
			const glm::vec3 centre(0.0f, 5.0f, 0.0f);
			constexpr float Half = 0.15f;
			CreateBody(*world, centre, PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(Half) });
			const BodyHandle start = CreateBody(*world, glm::vec3(-1.0f, 5.0f, 0.0f), PhysicsMotionType::Static, 1.0f, SphereShapeGeometry{ .Radius = 0.005f });
			PhysicsRopeSettings settings = MakeSettings(2.0f);
			settings.Radius = 0.01f;
			settings.SegmentLength = 0.1f;
			PhysicsRopeDescription description = MakeRope(start, BodyHandle(), settings, glm::vec3(1.0f, 5.0f, 0.0f));
			description.Points = { glm::dvec3(-1.0, 5.0, 0.0), glm::dvec3(1.0, 5.0, 0.0) };
			const RopeHandle rope = CreateRope(*world, description);
			const std::vector<glm::vec3> points = GetRopePointsFrom(*world, rope, glm::vec3(0.0f));
			REQUIRE(points.size() == 21);
			float farthest = 0.0f;
			float shallowest = std::numeric_limits<float>::max();
			uint32_t inside = 0;
			for (size_t index = 1; index + 1 < points.size(); ++index)
			{
				const glm::vec3 formed(-1.0f + 0.1f * static_cast<float>(index), 5.0f, 0.0f);
				if (std::abs(formed.x - centre.x) > Half + settings.Radius)
					farthest = std::max(farthest, GetDistance(points[index], formed));
				else
				{
					++inside;
					shallowest = std::min(shallowest, glm::length(glm::max(glm::abs(points[index] - centre) - glm::vec3(Half), glm::vec3(0.0f))));
				}
			}
			CAPTURE(farthest);
			CAPTURE(shallowest);
			CHECK(inside == 3u);
			CHECK(farthest < 0.01f);
			CHECK(shallowest > settings.Radius - 1.0e-3f);
		}

		TEST_CASE("PhysicsWorldRopes: a cable formed straight through a box resting on the floor lies under it and never pushes it")
		{
			// The W70.4 pinch fixes' formation (ADR 0094). A 10 kg box (0.3 m) rests on a static floor, and a 2.02 m cable
			// (radius 1 cm, spacing 0.1 m) is formed straight along the floor through it, from a small static sphere 1 m to one
			// side to a world point 1 m to the other. The points formed inside the box touch the floor beneath it, which pushes
			// them up as the box pushes them down: they stay where they formed, pinched, and their contacts squash them there.
			// Over 600 ticks the box moves under a millimetre, and the rope sleeps within 300 ticks. Moved onto the box's entry
			// face, they left a link 1.16 m long through the box, whose load path read 35 % stretch: 349 kN flung the box 1.78 m.
			Scope<PhysicsWorld> world = CreateWorld();
			CreateBody(*world, glm::vec3(0.0f, -0.5f, 0.0f), PhysicsMotionType::Static, 1.0f, BoxShapeGeometry{ .HalfExtents = glm::vec3(50.0f, 0.5f, 50.0f) });
			const BodyHandle start = CreateBody(*world, glm::vec3(-1.0f, 0.01f, 0.0f), PhysicsMotionType::Static, 1.0f, SphereShapeGeometry{ .Radius = 0.005f });
			BodyDescription box;
			box.Shape = CreateShape(BoxShapeGeometry{ .HalfExtents = glm::vec3(0.15f) });
			box.Pose.Position = glm::vec3(0.0f, 0.15f, 0.0f);
			box.Mass = 10.0f;
			Result<BodyHandle> created = world->CreateBody(box);
			REQUIRE_MESSAGE(created.has_value(), created.error().ToString());
			PhysicsRopeSettings settings = MakeSettings(2.02f);
			settings.Radius = 0.01f;
			settings.SegmentLength = 0.1f;
			PhysicsRopeDescription description = MakeRope(start, BodyHandle(), settings, glm::vec3(1.0f, 0.01f, 0.0f));
			description.Points = { glm::dvec3(-1.0, 0.01, 0.0), glm::dvec3(1.0, 0.01, 0.0) };
			const RopeHandle rope = CreateRope(*world, description);
			const glm::vec3 rested = world->GetPose(*created).Position;
			float moved = 0.0f;
			int32_t asleepAt = -1;
			for (uint32_t tick = 0; tick < 600; ++tick)
			{
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				moved = std::max(moved, GetDistance(world->GetPose(*created).Position, rested));
				if (asleepAt < 0 && world->GetRopeState(rope).Sleeping)
					asleepAt = static_cast<int32_t>(tick);
			}
			CAPTURE(moved);
			CAPTURE(asleepAt);
			CHECK(moved < 1.0e-3f);
			CHECK(asleepAt >= 0);
			CHECK(asleepAt < 300);
			CHECK(world->GetRopeState(rope).Sleeping);
		}

		TEST_CASE("PhysicsWorldRopes: a cable over a bar with box loads against its sides comes to rest and sleeps")
		{
			// Coverage (the lead's decision; ADR 0094's W70.4 pinch fixes): the FeatureTest capstan without wind. Its 10 kg boxes
			// hang under the bar's corners and rock about their own centres of mass, which linear damping holds still; the rocking
			// decays at Jolt's default angular damping (0.05/s) alone: the left box's angular speed fell from 2.98 rad/s at tick
			// 345 to 1.58 at tick 1,200 (0.545 over 13.3 s, against e^-0.67 = 0.51) and 0.97 at tick 1,900, the cable's tension
			// holding at 94 to 107 N about their 98 N. The cable neither pumps the rocking nor damps it: the boxes' kinetic energy's
			// peak over each 100 ticks from tick 400 never grows, and the rope and both boxes sleep within 2,400 ticks (at tick
			// 2,210 measured; its peak fell by at least 0.019 J a window) and stay asleep.
			BarCapstan capstan = MakeBarCapstan(0.5f);
			PhysicsWorld& world = *capstan.World;
			constexpr double LoadMass = 10.0;
			constexpr double LoadInertia = LoadMass * (0.3 * 0.3 + 0.3 * 0.3) / 12.0;
			const auto kinetic = [&world, &capstan]()
			{
				double sum = 0.0;
				for (const BodyHandle load : capstan.Loads)
				{
					const glm::dvec3 velocity(world.GetLinearVelocity(load));
					const glm::dvec3 spin(world.GetAngularVelocity(load));
					sum += 0.5 * LoadMass * glm::dot(velocity, velocity) + 0.5 * LoadInertia * glm::dot(spin, spin);
				}
				return sum;
			};
			const auto allAsleep = [&world, &capstan]()
			{
				return world.GetRopeState(capstan.Rope).Sleeping && world.IsSleeping(capstan.Loads[0]) && world.IsSleeping(capstan.Loads[1]);
			};
			int32_t asleepAt = -1;
			bool woke = false;
			double peak = 0.0;
			double lastPeak = std::numeric_limits<double>::max();
			double worstGrowth = -std::numeric_limits<double>::max();
			for (uint32_t tick = 0; tick < 2600; ++tick)
			{
				REQUIRE(world.Step(FixedDelta, 1).has_value());
				if (tick >= 400 && asleepAt < 0)
				{
					peak = std::max(peak, kinetic());
					if ((tick - 400) % 100 == 99)
					{
						if (lastPeak != std::numeric_limits<double>::max())
							worstGrowth = std::max(worstGrowth, peak - lastPeak);
						lastPeak = peak;
						peak = 0.0;
					}
				}
				if (asleepAt < 0 && allAsleep())
					asleepAt = static_cast<int32_t>(tick);
				else if (asleepAt >= 0 && !allAsleep())
					woke = true;
			}
			CAPTURE(asleepAt);
			CAPTURE(worstGrowth);
			CHECK(asleepAt >= 0);
			CHECK(asleepAt < 2400);
			CHECK_FALSE(woke);
			CHECK(worstGrowth <= 0.0);
		}
	}

}
