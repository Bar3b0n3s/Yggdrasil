#include "TestsPCH.h"
#include "Engine/Scene/RopeDebugDraw.h"

#include "Engine/Physics/PhysicsLayers.h"
#include "Engine/Renderer/DebugDrawList.h"
#include "Engine/Scene/Components/RopeComponent.h"
#include "Engine/Scene/Components/RopeStateComponent.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Session/PlaySession.h"
#include "Support/ExpectLog.h"
#include "Support/PhysicsTestScene.h"

#include <algorithm>
#include <array>
#include <optional>
#include <variant>
#include <vector>

// The ropes' debug view (M70, Docs/Decisions/0094-m70-ropes.md decision 3I): the colour of each state, the lines of a record,
// the records of an edit scene (the catenary between the ends, refusals included) and of a play session (the cable interpolated
// at the view's alpha, with its contacts).

namespace Engine {

	namespace {

		const RopeDebugShape* FindRopeShape(const std::vector<RopeDebugShape>& shapes, UUID entity)
		{
			const auto found = std::find_if(shapes.begin(), shapes.end(), [entity](const RopeDebugShape& shape)
			{
				return shape.Entity == entity;
			});
			return found != shapes.end() ? &*found : nullptr;
		}

		bool IsNearRopePoint(const glm::vec3& a, const glm::vec3& b, float tolerance = 1.0e-3f)
		{
			return glm::length(a - b) <= tolerance;
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("RopeDebugDraw: a rope draws its cable, runs and contacts in its state's colour")
		{
			// The four colours differ from each other.
			const std::array<RopeDebugState, 4> states = { RopeDebugState::Taut, RopeDebugState::Slack, RopeDebugState::Broken, RopeDebugState::Refused };
			for (size_t a = 0; a < states.size(); ++a)
			{
				for (size_t b = a + 1; b < states.size(); ++b)
					CHECK(GetRopeDebugColor(states[a]) != GetRopeDebugColor(states[b]));
			}

			// A record's lines: its polyline, a cross at its wrap and each contact's normal, all in its state's colour, on top.
			RopeDebugShape shape;
			shape.State = RopeDebugState::Taut;
			shape.Points = { glm::vec3(0.0f, 2.0f, 0.0f), glm::vec3(1.0f, 1.0f, 0.0f), glm::vec3(2.0f, 0.0f, 0.0f) };
			shape.Contacts = { RopeDebugContact{ .Point = glm::vec3(1.0f, 1.0f, 0.0f), .Normal = glm::vec3(0.0f, 1.0f, 0.0f), .Wrap = true },
				RopeDebugContact{ .Point = glm::vec3(2.0f, 0.0f, 0.0f), .Normal = glm::vec3(1.0f, 0.0f, 0.0f), .Wrap = false } };
			DebugDrawList list;
			AppendRopeDebugDraw(std::span<const RopeDebugShape>(&shape, 1), list);
			const auto commands = list.GetCommands();
			REQUIRE(commands.size() == 2 + 3 + 1 + 1);
			for (const DebugDrawCommand& command : commands)
			{
				REQUIRE(std::holds_alternative<DebugLine>(command.Shape));
				CHECK(command.Depth == DebugDepthMode::OnTop);
				CHECK(command.Color == GetRopeDebugColor(RopeDebugState::Taut));
			}
			CHECK(std::get<DebugLine>(commands[0].Shape) == DebugLine{ shape.Points[0], shape.Points[1] });
			CHECK(std::get<DebugLine>(commands[1].Shape) == DebugLine{ shape.Points[1], shape.Points[2] });
			CHECK(std::get<DebugLine>(commands[5].Shape) == DebugLine{ glm::vec3(1.0f, 1.0f, 0.0f), glm::vec3(1.0f, 1.0f + RopeDebugNormalLength, 0.0f) });
			CHECK(std::get<DebugLine>(commands[6].Shape) == DebugLine{ glm::vec3(2.0f, 0.0f, 0.0f), glm::vec3(2.0f + RopeDebugNormalLength, 0.0f, 0.0f) });

			// An edit scene: a taut rope (its ends 6 m apart on a 5 m rope), a slack one, a broken one and one without a body, each
			// drawn as its catenary from its start to its end.
			Test::SceneTestFixture edit;
			Scene& scene = edit.GetScene();
			Entity beam = Test::AddBoxBody(scene, "Beam", glm::vec3(0.0f, 10.0f, 0.0f), glm::vec3(4.0f, 0.1f, 0.1f), std::nullopt);
			Entity load = Test::AddBoxBody(scene, "Load", glm::vec3(0.0f, 3.75f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
			const auto addRope = [&scene, beam](std::string_view name, const RopeComponent& rope)
			{
				Entity entity = scene.CreateEntity(name, beam);
				entity.AddComponent<RopeComponent>(rope);
				return entity.GetUUID();
			};
			const RopeComponent toLoad{ .ConnectedBody = load.GetUUID(), .Anchor = glm::vec3(0.0f, -0.1f, 0.0f), .ConnectedAnchor = glm::vec3(0.0f, 0.25f, 0.0f) };
			RopeComponent tautRope = toLoad;
			tautRope.Length = 5.0f;
			RopeComponent slackRope = toLoad;
			slackRope.Length = 8.0f;
			RopeComponent brokenRope = toLoad;
			brokenRope.Broken = true;
			const UUID taut = addRope("Taut", tautRope);
			const UUID slack = addRope("Slack", slackRope);
			const UUID broken = addRope("Broken", brokenRope);
			Entity loose = scene.CreateEntity("Loose");
			loose.AddComponent<RopeComponent>();
			const std::vector<RopeDebugShape> edited = BuildRopeDebugDraw(scene, PhysicsLayerTable(), nullptr);
			REQUIRE(edited.size() == 4);
			const RopeDebugShape* tautShape = FindRopeShape(edited, taut);
			const RopeDebugShape* slackShape = FindRopeShape(edited, slack);
			const RopeDebugShape* brokenShape = FindRopeShape(edited, broken);
			const RopeDebugShape* looseShape = FindRopeShape(edited, loose.GetUUID());
			REQUIRE(tautShape != nullptr);
			REQUIRE(slackShape != nullptr);
			REQUIRE(brokenShape != nullptr);
			REQUIRE(looseShape != nullptr);
			CHECK(tautShape->State == RopeDebugState::Taut);
			CHECK(slackShape->State == RopeDebugState::Slack);
			CHECK(brokenShape->State == RopeDebugState::Broken);
			CHECK(looseShape->State == RopeDebugState::Refused);
			CHECK(IsNearRopePoint(tautShape->Points.front(), glm::vec3(0.0f, 9.9f, 0.0f)));
			CHECK(IsNearRopePoint(tautShape->Points.back(), glm::vec3(0.0f, 4.0f, 0.0f)));
			CHECK(IsNearRopePoint(slackShape->Points.back(), glm::vec3(0.0f, 4.0f, 0.0f)));
			// The slack rope's 8 m hang in a V below its ends; the broken one hangs straight down its 10 m.
			const float lowest = std::min_element(slackShape->Points.begin(), slackShape->Points.end(), [](const glm::vec3& a, const glm::vec3& b)
			{
				return a.y < b.y;
			})->y;
			CHECK(lowest < 3.9f);
			CHECK(IsNearRopePoint(brokenShape->Points.back(), glm::vec3(0.0f, -0.1f, 0.0f), 1.0e-2f));

			// In play: the cable interpolated between its last two steps at the view's alpha, taut under its load, and a line lying
			// on the ground with its contacts. The rope without a body is refused.
			Test::SceneTestFixture play;
			Scene& playScene = play.GetScene();
			static_cast<void>(Test::AddGround(playScene));
			Entity hoist = Test::AddBoxBody(playScene, "Hoist", glm::vec3(0.0f, 20.0f, 0.0f), glm::vec3(1.0f, 0.5f, 1.0f), BodyType::Kinematic);
			Entity hung = Test::AddBoxBody(playScene, "Hung", glm::vec3(3.0f, 9.25f, 0.0f), glm::vec3(0.25f), BodyType::Dynamic);
			hoist.AddComponent<RopeComponent>(RopeComponent{ .ConnectedBody = hung.GetUUID(),
				.Anchor = glm::vec3(0.0f, -0.5f, 0.0f),
				.ConnectedAnchor = glm::vec3(0.0f, 0.25f, 0.0f),
				.Length = 10.0f });
			Entity post = Test::AddBoxBody(playScene, "Post", glm::vec3(10.0f, 1.0f, 0.0f), glm::vec3(0.1f), std::nullopt);
			post.AddComponent<RopeComponent>(RopeComponent{ .Anchor = glm::vec3(0.0f, -0.1f, 0.0f), .Attached = false, .Length = 4.0f });
			playScene.CreateEntity("Loose").AddComponent<RopeComponent>();
			const Test::ExpectLog invalid(LogLevel::Error, "PHYSICS_ROPE_INVALID");
			Result<Scope<PlaySession>> started = Test::StartPhysicsSession(play, Test::MakePhysicsSessionSpecification(play));
			REQUIRE_MESSAGE(started.has_value(), started.error().ToString());
			PlaySession& session = **started;
			const PhysicsSystem& physics = session.GetPhysics();
			const UUID hoistId = session.GetScene().FindEntityByPath("/Hoist").GetUUID();
			// Before its first step wrote its RopeStateComponent, a rope in force draws the world's cable in its state's colour, never
			// as refused.
			{
				REQUIRE_FALSE(session.GetScene().FindEntityByID(hoistId).HasComponent<RopeStateComponent>());
				const std::optional<PhysicsRopeReport> report = physics.GetRopeInfo(hoistId);
				REQUIRE(report.has_value());
				REQUIRE(report->Created);
				const std::vector<RopeDebugShape> drawn = BuildRopeDebugDraw(session.GetScene(), physics.GetLayers(), &physics);
				const RopeDebugShape* first = FindRopeShape(drawn, hoistId);
				REQUIRE(first != nullptr);
				CHECK(first->State != RopeDebugState::Refused);
				CHECK(first->Points == report->Points);
			}
			Test::RunTicks(session, 60);
			const UUID postId = session.GetScene().FindEntityByPath("/Post").GetUUID();
			const RopeStateComponent& state = session.GetScene().FindEntityByID(hoistId).GetComponent<RopeStateComponent>();
			for (const float alpha : { 0.0f, 0.5f, 1.0f })
			{
				CAPTURE(alpha);
				const std::vector<RopeDebugShape> drawn = BuildRopeDebugDraw(session.GetScene(), physics.GetLayers(), &physics, alpha);
				REQUIRE(drawn.size() == 3);
				const RopeDebugShape* swinging = FindRopeShape(drawn, hoistId);
				REQUIRE(swinging != nullptr);
				CHECK(swinging->State == RopeDebugState::Taut);
				REQUIRE(swinging->Points.size() == state.Points.size());
				for (size_t index = 0; index < state.Points.size(); ++index)
				{
					const glm::vec3 previous = glm::vec3(state.CableAnchor + glm::dvec3(state.PreviousPoints[index]));
					const glm::vec3 current = glm::vec3(state.CableAnchor + glm::dvec3(state.Points[index]));
					CHECK(IsNearRopePoint(swinging->Points[index], previous + (current - previous) * alpha, 1.0e-5f));
				}
				const RopeDebugShape* lying = FindRopeShape(drawn, postId);
				REQUIRE(lying != nullptr);
				CHECK(lying->State == RopeDebugState::Slack);
				CHECK_FALSE(lying->Contacts.empty());
				const RopeDebugShape* refused = FindRopeShape(drawn, session.GetScene().FindEntityByPath("/Loose").GetUUID());
				REQUIRE(refused != nullptr);
				CHECK(refused->State == RopeDebugState::Refused);
			}
		}
	}

}
