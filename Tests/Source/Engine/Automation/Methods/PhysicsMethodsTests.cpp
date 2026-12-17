#include "TestsPCH.h"

#include "Engine/Automation/Methods/PhysicsMethods.h"

#include "EditorCore/Automation/RegisterMethods.h"
#include "Engine/Automation/Protocol/MethodRegistry.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Support/AutomationTestClient.h"
#include "Support/ExpectLog.h"
#include "Support/EditorTestFixture.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

// physics.bodyInfo (Architecture §13.5 "physics.bodyInfo {entity} (velocity, sleeping, contacts, layer)", Runtime subset;
// Docs/Decisions/0014-m11-decisions.md decision 18), in process through the editor's AutomationFixture (§15.2): a falling
// and then resting ball's velocity, sleeping state, layer, colliders and contacts, a compound child, a trigger, the errors
// and the method's flags. The Runtime's answer is tested in RuntimeAutomationServerTests.cpp.

namespace Engine {

	namespace {

		void StepPhysicsScene(Test::AutomationFixture& setup, uint32_t ticks)
		{
			const Result<Json> stepped = setup.Call("play.step", Json{ { "ticks", ticks }, { "render", "none" } });
			REQUIRE_MESSAGE(stepped.has_value(), stepped.error().ToString());
		}

		// The float at `index` of a JSON array of numbers (NaN when it is missing or not a number).
		float ReadComponent(const Json& array, size_t index)
		{
			return JsonReader(array[index]).ReadFloat().value_or(std::numeric_limits<float>::quiet_NaN());
		}

		Json ParsePhysicsMethodJson(std::string_view text)
		{
			Result<Json> json = JsonReader::Parse(text);
			REQUIRE(json.has_value());
			return std::move(*json);
		}

		// A ground (static box, top at y = 0), a level root with a Static RigidBody and two collider-only pieces, and a ball
		// that lands on the ground; then a lockstep session stepped `ticks` ticks.
		void StartPhysicsScene(Test::AutomationFixture& setup, uint32_t ticks = 90)
		{
			REQUIRE(setup.Call("edit.batch", ParsePhysicsMethodJson(R"({"label":"Physics","ops":[
				{"method":"entity.create","params":{"name":"Ground","components":{"Transform":{"Translation":[0,-0.5,0]},
					"RigidBody":{"Type":"Static"},"BoxCollider":{"HalfExtents":[50,0.5,50]}}}},
				{"method":"entity.create","params":{"name":"Level","components":{"Transform":{"Translation":[20,0,0]},"RigidBody":{"Type":"Static"}}}},
				{"method":"entity.create","params":{"name":"Piece","parent":"/Level","components":{"BoxCollider":{}}}},
				{"method":"entity.create","params":{"name":"Piece","parent":"/Level","components":{"Transform":{"Translation":[1,0,0]},"BoxCollider":{}}}},
				{"method":"entity.create","params":{"name":"Ball","components":{"Transform":{"Translation":[0,3,0]},
					"RigidBody":{"Type":"Dynamic"},"SphereCollider":{"Radius":0.5}}}}]})"))
					.has_value());
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true }, { "seed", 3 } }).has_value());
			StepPhysicsScene(setup, ticks);
		}

	}

	TEST_SUITE("Automation")
	{
		TEST_CASE("PhysicsMethods: physics.bodyInfo reports velocity, sleeping, layer, colliders and contacts")
		{
			Test::AutomationFixture setup("PhysicsBodyInfo");
			// Tick 20: the ball falls (about 3.3 m/s after a third of a second), awake and touching nothing.
			StartPhysicsScene(setup, 20);
			const Result<Json> falling = setup.Call("physics.bodyInfo", Json{ { "entity", "/Ball" } });
			REQUIRE_MESSAGE(falling.has_value(), falling.error().ToString());
			CHECK(ReadComponent((*falling)["linearVelocity"], 1) < -1.0f);
			CHECK((*falling)["sleeping"] == Json(false));
			CHECK((*falling)["contacts"].empty());

			StepPhysicsScene(setup, 70);
			const Result<Json> info = setup.Call("physics.bodyInfo", Json{ { "entity", "/Ball" } });
			REQUIRE_MESSAGE(info.has_value(), info.error().ToString());
			CHECK((*info)["entity"]["name"] == Json("Ball"));
			CHECK((*info)["body"]["id"] == (*info)["entity"]["id"]);
			CHECK((*info)["origin"] == Json("RigidBody"));
			CHECK((*info)["type"] == Json("Dynamic"));
			CHECK((*info)["layer"] == Json("Default"));
			CHECK((*info)["isSensor"] == Json(false));
			REQUIRE((*info)["colliders"].size() == 1);
			REQUIRE((*info)["linearVelocity"].size() == 3);
			REQUIRE((*info)["angularVelocity"].size() == 3);
			CHECK((*info)["tick"] == Json(90));
			// At rest on the ground.
			for (size_t axis = 0; axis < 3; ++axis)
			{
				CHECK(std::abs(ReadComponent((*info)["linearVelocity"], axis)) < 0.05f);
				CHECK(std::abs(ReadComponent((*info)["angularVelocity"], axis)) < 0.05f);
			}
			// Resting on the ground: one contact pair, whose partner is the ground.
			REQUIRE((*info)["contacts"].size() == 1);
			CHECK((*info)["contacts"][0]["other"]["name"] == Json("Ground"));
			CHECK((*info)["contacts"][0]["isTrigger"] == Json(false));
			CHECK(JsonReader((*info)["position"][1]).ReadFloat().value_or(0.0f) == doctest::Approx(0.5f).epsilon(0.05));

			// Resting long enough, it falls asleep, and keeps its contact (sleeping never ends a pair).
			StepPhysicsScene(setup, 150);
			const Result<Json> asleep = setup.Call("physics.bodyInfo", Json{ { "entity", "/Ball" } });
			REQUIRE_MESSAGE(asleep.has_value(), asleep.error().ToString());
			CHECK((*asleep)["sleeping"] == Json(true));
			CHECK((*asleep)["contacts"].size() == 1);
		}

		TEST_CASE("PhysicsMethods: physics.bodyInfo of a compound child reports the owner's body")
		{
			Test::AutomationFixture setup("PhysicsBodyInfoCompound");
			StartPhysicsScene(setup);
			const Result<Json> info = setup.Call("physics.bodyInfo", Json{ { "entity", "/Level/Piece[1]" } });
			REQUIRE_MESSAGE(info.has_value(), info.error().ToString());
			CHECK((*info)["entity"]["path"] == Json("/Level/Piece[1]"));
			CHECK((*info)["body"]["name"] == Json("Level"));
			CHECK((*info)["type"] == Json("Static"));
			CHECK((*info)["colliders"].size() == 2);
			CHECK((*info)["sleeping"] == Json(true));
			CHECK(JsonReader((*info)["boundsMax"][0]).ReadFloat().value_or(0.0f) == doctest::Approx(21.5f).epsilon(1.0e-3));
		}

		// M36 (Docs/Decisions/0053-m36-contact-surfaces.md decision 7): groundCollider, after groundNormal.
		TEST_CASE("PhysicsMethods: physics.bodyInfo of a character reports the collider it stands on")
		{
			Test::AutomationFixture setup("PhysicsBodyInfoGround");
			REQUIRE(setup.Call("entity.create", ParsePhysicsMethodJson(R"({"name":"Walker","components":{"Transform":{"Translation":[21,0.6,0]},
				"CharacterController":{}}})"))
					.has_value());
			StartPhysicsScene(setup, 60);
			const Result<Json> info = setup.Call("physics.bodyInfo", Json{ { "entity", "/Walker" } });
			REQUIRE_MESSAGE(info.has_value(), info.error().ToString());
			CHECK((*info)["origin"] == Json("Character"));
			CHECK((*info)["grounded"] == Json(true));
			CHECK((*info)["groundCollider"]["path"] == Json("/Level/Piece[1]"));
			// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3J): groundSurface is null off a terrain with named
			// layers (PhysicsSystemTerrainLayersTests.cpp has the layers; test_terrain.py the field on one).
			CHECK((*info)["groundSurface"].is_null());
			// No ground collider for a body that is no character.
			const Result<Json> ball = setup.Call("physics.bodyInfo", Json{ { "entity", "/Ball" } });
			REQUIRE_MESSAGE(ball.has_value(), ball.error().ToString());
			CHECK((*ball)["groundCollider"]["id"] == Json(""));
		}

		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3J; the W54.1 review's finding 2): on a terrain whose
		// painted cells are its named "rock" layer, physics.bodyInfo's groundSurface and physics.vehicleInfo's wheels' surface
		// read {layer, name}, the layer 0-based.
		TEST_CASE("PhysicsMethods: physics.bodyInfo's groundSurface and physics.vehicleInfo's wheel surfaces name a terrain's layer")
		{
			Test::AutomationFixture setup("PhysicsTerrainSurfaces");
			REQUIRE(setup.Call("asset.create", Json{ { "type", "Heightfield" }, { "path", "Assets/Terrain/Island.heightfield" } }).has_value());
			REQUIRE(setup.Call("edit.batch", ParsePhysicsMethodJson(R"({"label":"Island","ops":[
				{"method":"entity.create","params":{"name":"Island","components":{"Terrain":{"Heightfield":"Assets/Terrain/Island.heightfield",
					"Size":[32,32],"HeightScale":4,"Layers":[{"Surface":"sand","Friction":0.1},{"Surface":"rock","Friction":1}]},
					"TerrainCollider":{}}}},
				{"method":"entity.create","params":{"name":"Walker","components":{"Transform":{"Translation":[20,1,6]},"CharacterController":{}}}},
				{"method":"entity.create","params":{"name":"Buggy","components":{"Transform":{"Translation":[24,1,20]},
					"RigidBody":{"Type":"Dynamic","Mass":1200},"BoxCollider":{"HalfExtents":[0.9,0.25,2]}}}},
				{"method":"entity.create","params":{"name":"FL","parent":"/Buggy","components":{"Transform":{"Translation":[-0.9,-0.5,-1.4]},
					"VehicleWheel":{"Radius":0.4,"Width":0.3,"MaxSteerAngle":35}}}},
				{"method":"entity.create","params":{"name":"FR","parent":"/Buggy","components":{"Transform":{"Translation":[0.9,-0.5,-1.4]},
					"VehicleWheel":{"Radius":0.4,"Width":0.3,"MaxSteerAngle":35}}}},
				{"method":"entity.create","params":{"name":"RL","parent":"/Buggy","components":{"Transform":{"Translation":[-0.9,-0.5,1.4]},
					"VehicleWheel":{"Radius":0.4,"Width":0.3,"MaxSteerAngle":0}}}},
				{"method":"entity.create","params":{"name":"RR","parent":"/Buggy","components":{"Transform":{"Translation":[0.9,-0.5,1.4]},
					"VehicleWheel":{"Radius":0.4,"Width":0.3,"MaxSteerAngle":0}}}},
				{"method":"entity.update","params":{"entity":"/Buggy","components":{"WheeledVehicle":{
					"Differentials":[{"LeftWheel":"/Buggy/RL","RightWheel":"/Buggy/RR"}]}}}}]})"))
					.has_value());
			// The rock painted under the walker and the buggy (the rest of the island stays sand, layer 0).
			const Json points = Json::array({ Json::array({ 20, 0, 6 }), Json::array({ 24, 0, 17 }), Json::array({ 24, 0, 20 }), Json::array({ 24, 0, 23 }) });
			const Result<Json> painted = setup.Call("terrain.edit", Json{ { "entity", "/Island" }, { "tool", "Paint" }, { "layer", 1 }, { "points", points }, { "radius", 5 }, { "strength", 1 } });
			REQUIRE_MESSAGE(painted.has_value(), painted.error().ToString());
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true }, { "seed", 3 } }).has_value());
			StepPhysicsScene(setup, 90);
			const Json rock{ { "layer", 1 }, { "name", "rock" } };
			const Result<Json> walker = setup.Call("physics.bodyInfo", Json{ { "entity", "/Walker" } });
			REQUIRE_MESSAGE(walker.has_value(), walker.error().ToString());
			CHECK((*walker)["grounded"] == Json(true));
			CHECK((*walker)["groundCollider"]["path"] == Json("/Island"));
			CHECK((*walker)["groundSurface"] == rock);
			const Result<Json> buggy = setup.Call("physics.vehicleInfo", Json{ { "entity", "/Buggy" } });
			REQUIRE_MESSAGE(buggy.has_value(), buggy.error().ToString());
			const Json& wheels = (*buggy)["wheels"];
			REQUIRE(wheels.size() == 4);
			for (const Json& wheel : wheels)
			{
				CAPTURE(wheel.dump());
				CHECK(wheel["touching"] == Json(true));
				CHECK(wheel["collider"]["name"] == Json("Island"));
				CHECK(wheel["surface"] == rock);
			}
		}

		// M36 W36.2 (Docs/Decisions/0053-m36-contact-surfaces.md decision 14): squeezed and squeezedBy, after groundCollider.
		TEST_CASE("PhysicsMethods: physics.bodyInfo of a squeezed character reports it and the press")
		{
			Test::AutomationFixture setup("PhysicsBodyInfoSqueeze");
			REQUIRE(setup.Call("edit.batch", ParsePhysicsMethodJson(R"({"label":"Squeeze","ops":[
				{"method":"entity.create","params":{"name":"Floor","components":{"Transform":{"Translation":[0,-0.5,0]},
					"RigidBody":{"Type":"Static"},"BoxCollider":{"HalfExtents":[10,0.5,10]}}}},
				{"method":"entity.create","params":{"name":"Pinned","components":{"Transform":{"Translation":[0,0.02,0]},"CharacterController":{}}}},
				{"method":"entity.create","params":{"name":"Press","components":{"Transform":{"Translation":[0,2.35,0]},
					"RigidBody":{"Type":"Kinematic"},"BoxCollider":{"HalfExtents":[1,0.25,1]}}}}]})"))
					.has_value());
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true }, { "seed", 3 } }).has_value());
			StepPhysicsScene(setup, 10);
			const Result<Json> standing = setup.Call("physics.bodyInfo", Json{ { "entity", "/Pinned" } });
			REQUIRE_MESSAGE(standing.has_value(), standing.error().ToString());
			CHECK((*standing)["squeezed"] == Json(false));
			CHECK((*standing)["squeezedBy"]["id"] == Json(""));
			// The press comes down at 1 m/s through entity.update of the play scene's Transform, one tick at a time.
			bool squeezed = false;
			for (uint32_t tick = 0; tick < 40 && !squeezed; ++tick)
			{
				const double y = 2.35 - static_cast<double>(tick + 1) / 60.0;
				REQUIRE(setup.Call("entity.update", Json{ { "entity", "/Press" }, { "target", "play" }, { "components", Json{ { "Transform", Json{ { "Translation", Json::array({ 0.0, y, 0.0 }) } } } } } })
						.has_value());
				StepPhysicsScene(setup, 1);
				const Result<Json> info = setup.Call("physics.bodyInfo", Json{ { "entity", "/Pinned" } });
				REQUIRE_MESSAGE(info.has_value(), info.error().ToString());
				squeezed = (*info)["squeezed"] == Json(true);
				if (squeezed)
					CHECK((*info)["squeezedBy"]["path"] == Json("/Press"));
			}
			CHECK(squeezed);
		}

		// M48 (Docs/Decisions/0066-m48-characters-off-the-ground-and-on-light-bodies.md decision 3): lastMove, after
		// squeezedBy.
		TEST_CASE("PhysicsMethods: physics.bodyInfo reports a character's last move")
		{
			Test::AutomationFixture setup("PhysicsBodyInfoLastMove");
			REQUIRE(setup.Call("entity.create", ParsePhysicsMethodJson(R"({"name":"Swimmer","components":{"Transform":{"Translation":[0,10,0]},
				"CharacterController":{}}})"))
					.has_value());
			StartPhysicsScene(setup, 1);
			const auto lastMove = [&setup](std::string_view entity)
			{
				const Result<Json> info = setup.Call("physics.bodyInfo", Json{ { "entity", std::string(entity) } });
				REQUIRE_MESSAGE(info.has_value(), info.error().ToString());
				return (*info)["lastMove"];
			};
			CHECK(lastMove("/Swimmer") == Json("Walk"));
			// A free move in the air, which the next step consumes.
			const Result<Json> evaluated = setup.Call("script.eval",
				Json{ { "context", "play" }, { "code", "Scene.FindByName('Swimmer').CharacterController:MoveFree(vector.create(0, 1, 0))" } });
			REQUIRE_MESSAGE(evaluated.has_value(), evaluated.error().ToString());
			StepPhysicsScene(setup, 1);
			CHECK(lastMove("/Swimmer") == Json("Free"));
			// Without another call the next update walks.
			StepPhysicsScene(setup, 1);
			CHECK(lastMove("/Swimmer") == Json("Walk"));
			// Empty for a body that is no character.
			CHECK(lastMove("/Ball") == Json(""));
		}

		TEST_CASE("PhysicsMethods: physics.bodyInfo needs a play session and an entity with a body")
		{
			Test::AutomationFixture setup("PhysicsBodyInfoErrors");
			REQUIRE(setup.Call("entity.create", ParsePhysicsMethodJson(R"({"name":"Empty"})")).has_value());
			// Edit mode: bodies exist only in a session. The whole response, for the hint (Call keeps code, detail and issues).
			const Json edit = setup.Request("physics.bodyInfo", Json{ { "entity", "/Empty" } });
			CHECK(edit["error"]["code"] == Json(-32002));
			CHECK(edit["error"]["data"]["errorCode"] == Json("InvalidState"));
			const Result<std::string> hint = JsonReader(edit["error"]["data"]).ReadMember<std::string>("hint");
			REQUIRE(hint.has_value());
			CHECK(hint->contains("simulate"));
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true }, { "mode", "simulate" } }).has_value());
			const Result<Json> noBody = setup.Call("physics.bodyInfo", Json{ { "entity", "/Empty" } });
			REQUIRE_FALSE(noBody.has_value());
			CHECK(noBody.error().GetCode() == ErrorCode::NotFound);
			const Json missing = setup.Request("physics.bodyInfo", Json{ { "entity", "/Nobody" } });
			CHECK(missing["error"]["code"] == Json(-32001));
			const Json noEntity = setup.Request("physics.bodyInfo", Json::object());
			CHECK(noEntity["error"]["code"] == Json(-32602));
		}

		TEST_CASE("PhysicsMethods: physics.bodyInfo is a read-only batchable method of both hosts and no tool")
		{
			Test::EditorTestFixture fixture("PhysicsBodyInfoFlags");
			MethodRegistry methods(fixture.GetEngine().GetTypeRegistry());
			RegisterEditorMethods(methods, {});
			methods.Freeze();
			const MethodDescriptor* method = methods.Find("physics.bodyInfo");
			REQUIRE(method != nullptr);
			const MethodSpecification& specification = method->Specification;
			CHECK_FALSE(specification.Mutates);
			CHECK_FALSE(specification.SupportsDryRun);
			CHECK_FALSE(specification.ExposeAsTool);
			CHECK_FALSE(specification.AvailableInLauncher);
			CHECK(specification.AvailableInRuntime);
			CHECK(specification.AllowedInBatch);
			CHECK(specification.RequiredParams == std::vector<std::string>{ "entity" });
			CHECK_FALSE(method->Pending);
		}

		// M47 (Docs/Decisions/0065-m47-water.md decision 3): a body whose owner holds a Buoyancy reports its water and its
		// volumes; any other body reports null.
		TEST_CASE("PhysicsMethods: physics.bodyInfo reports a floating body's water and volumes")
		{
			Test::AutomationFixture setup("PhysicsBodyInfoBuoyancy");
			REQUIRE(setup.Call("edit.batch", ParsePhysicsMethodJson(R"({"label":"Float","ops":[
				{"method":"entity.create","params":{"name":"Sea","components":{"Water":{}}}},
				{"method":"entity.create","params":{"name":"Crate","components":{"Transform":{"Translation":[0,0.25,0]},
					"RigidBody":{"Type":"Dynamic","Mass":250},"BoxCollider":{"HalfExtents":[0.5,0.5,0.5]},"Buoyancy":{}}}},
				{"method":"entity.create","params":{"name":"Stone","components":{"Transform":{"Translation":[5,0.25,0]},
					"RigidBody":{"Type":"Dynamic"},"SphereCollider":{"Radius":0.5}}}}]})"))
					.has_value());
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true }, { "seed", 3 } }).has_value());
			StepPhysicsScene(setup, 240);
			const Result<Json> crate = setup.Call("physics.bodyInfo", Json{ { "entity", "/Crate" } });
			REQUIRE_MESSAGE(crate.has_value(), crate.error().ToString());
			const Json& buoyancy = (*crate)["buoyancy"];
			REQUIRE(buoyancy.is_object());
			CHECK(buoyancy["water"]["path"] == "/Sea");
			// A 1 m box of 250 kg on water of 1000 kg/m^3 floats with 0.25 m^3 submerged.
			CHECK(JsonReader(buoyancy["totalVolume"]).ReadFloat().value_or(0.0f) == doctest::Approx(1.0f).epsilon(1e-4));
			CHECK(JsonReader(buoyancy["submergedVolume"]).ReadFloat().value_or(0.0f) == doctest::Approx(0.25f).epsilon(0.08));
			const Result<Json> stone = setup.Call("physics.bodyInfo", Json{ { "entity", "/Stone" } });
			REQUIRE(stone.has_value());
			CHECK((*stone)["buoyancy"].is_null());
		}

		TEST_CASE("PhysicsMethods: physics.bodyInfo of a trigger reports a Kinematic sensor")
		{
			// A goal authored as a Static RigidBody with a trigger collider is planned Kinematic (§9.2: triggers are kinematic
			// and kept active, so they see sleeping bodies).
			Test::AutomationFixture setup("PhysicsBodyInfoTrigger");
			REQUIRE(setup.Call("edit.batch", ParsePhysicsMethodJson(R"({"label":"Goal","ops":[
				{"method":"entity.create","params":{"name":"Goal","components":{"RigidBody":{"Type":"Static"},"BoxCollider":{"IsTrigger":true}}}},
				{"method":"entity.create","params":{"name":"Checkpoint","components":{"SphereCollider":{"IsTrigger":true}}}}]})"))
					.has_value());
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true }, { "mode", "simulate" } }).has_value());
			const Result<Json> goal = setup.Call("physics.bodyInfo", Json{ { "entity", "/Goal" } });
			REQUIRE_MESSAGE(goal.has_value(), goal.error().ToString());
			CHECK((*goal)["origin"] == Json("RigidBody"));
			CHECK((*goal)["type"] == Json("Kinematic"));
			CHECK((*goal)["isSensor"] == Json(true));
			CHECK((*goal)["tick"] == Json(0));
			const Result<Json> checkpoint = setup.Call("physics.bodyInfo", Json{ { "entity", "/Checkpoint" } });
			REQUIRE_MESSAGE(checkpoint.has_value(), checkpoint.error().ToString());
			CHECK((*checkpoint)["origin"] == Json("ImplicitSensor"));
			CHECK((*checkpoint)["type"] == Json("Kinematic"));
			CHECK((*checkpoint)["isSensor"] == Json(true));
			REQUIRE((*checkpoint)["colliders"].size() == 1);
			CHECK((*checkpoint)["colliders"][0]["name"] == Json("Checkpoint"));
		}

		// M44 (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3): centerOfMass, before tick.
		TEST_CASE("PhysicsMethods: physics.bodyInfo reports the body's centre of mass")
		{
			Test::AutomationFixture setup("PhysicsBodyInfoCenterOfMass");
			REQUIRE(setup.Call("edit.batch", ParsePhysicsMethodJson(R"({"label":"Masses","ops":[
				{"method":"entity.create","params":{"name":"Buggy","components":{"Transform":{"Translation":[2,5,0]},
					"RigidBody":{"Type":"Dynamic","GravityFactor":0},"BoxCollider":{"Offset":[0,0.5,0]},
					"MassProperties":{"CenterOfMassOffset":[0,-0.75,0.25]}}}},
				{"method":"entity.create","params":{"name":"Crate","components":{"Transform":{"Translation":[-2,5,0]},
					"RigidBody":{"Type":"Dynamic","GravityFactor":0},"BoxCollider":{}}}}]})"))
					.has_value());
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true }, { "mode", "simulate" } }).has_value());
			const Result<Json> buggy = setup.Call("physics.bodyInfo", Json{ { "entity", "/Buggy" } });
			REQUIRE_MESSAGE(buggy.has_value(), buggy.error().ToString());
			// The collider's centre (0.5 m above the origin) moved by the offset, in world space.
			CHECK(ReadComponent((*buggy)["centerOfMass"], 0) == doctest::Approx(2.0f).epsilon(1.0e-4));
			CHECK(ReadComponent((*buggy)["centerOfMass"], 1) == doctest::Approx(4.75f).epsilon(1.0e-4));
			CHECK(ReadComponent((*buggy)["centerOfMass"], 2) == doctest::Approx(0.25f).epsilon(1.0e-4));
			const Result<Json> crate = setup.Call("physics.bodyInfo", Json{ { "entity", "/Crate" } });
			REQUIRE_MESSAGE(crate.has_value(), crate.error().ToString());
			CHECK(ReadComponent((*crate)["centerOfMass"], 0) == doctest::Approx(-2.0f).epsilon(1.0e-4));
			CHECK(ReadComponent((*crate)["centerOfMass"], 1) == doctest::Approx(5.0f).epsilon(1.0e-4));
		}

		TEST_CASE("PhysicsMethods: physics.jointInfo reports a joint's bodies, reading, force and motor in play")
		{
			Test::AutomationFixture setup("PhysicsJointInfo");
			REQUIRE(setup.Call("edit.batch", ParsePhysicsMethodJson(R"({"label":"Joints","ops":[
				{"method":"entity.create","params":{"name":"Post","components":{"Transform":{"Translation":[0,5,0]},
					"RigidBody":{"Type":"Static"},"BoxCollider":{"HalfExtents":[0.1,0.1,0.1]}}}},
				{"method":"entity.create","params":{"name":"Bob","components":{"Transform":{"Translation":[0,3,0]},
					"RigidBody":{"Type":"Dynamic"},"SphereCollider":{"Radius":0.1},
					"DistanceJoint":{"ConnectedBody":"/Post","MinDistance":0,"MaxDistance":2}}}},
				{"method":"entity.create","params":{"name":"Door","components":{"Transform":{"Translation":[5,2,0]},
					"RigidBody":{"Type":"Dynamic"},"BoxCollider":{"HalfExtents":[0.5,1,0.05]},
					"HingeJoint":{"Anchor":[-0.5,0,0],"Axis":[0,1,0],"Motor":"Velocity","MotorTargetVelocity":90}}}},
				{"method":"entity.create","params":{"name":"Loose","components":{"Transform":{"Translation":[10,2,0]},
					"RigidBody":{"Type":"Dynamic"},"BoxCollider":{},"FixedJoint":{"Broken":true}}}},
				{"method":"entity.create","params":{"name":"Floating","components":{"Transform":{"Translation":[15,2,0]},"HingeJoint":{}}}}]})"))
					.has_value());
			// The hinge on an entity without a RigidBody at or above it has no body: PHYSICS_JOINT_INVALID "body".
			const Test::ExpectLog invalid(LogLevel::Error, "PHYSICS_JOINT_INVALID");
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true }, { "seed", 3 } }).has_value());
			StepPhysicsScene(setup, 30);

			// The bob hangs at the end of its rope from the post, which carries its weight.
			const Result<Json> bob = setup.Call("physics.jointInfo", Json{ { "entity", "/Bob" } });
			REQUIRE_MESSAGE(bob.has_value(), bob.error().ToString());
			CHECK((*bob)["entity"]["name"] == Json("Bob"));
			CHECK((*bob)["type"] == Json("Distance"));
			CHECK((*bob)["body"]["name"] == Json("Bob"));
			CHECK((*bob)["connectedBody"]["name"] == Json("Post"));
			CHECK((*bob)["created"] == Json(true));
			CHECK((*bob)["broken"] == Json(false));
			CHECK(JsonReader((*bob)["distance"]).ReadFloat().value_or(0.0f) == doctest::Approx(2.0f).epsilon(0.02));
			CHECK(JsonReader((*bob)["force"]).ReadFloat().value_or(0.0f) > 1.0f);
			CHECK((*bob)["angle"] == Json(0.0));
			CHECK((*bob)["position"] == Json(0.0));
			CHECK((*bob)["motor"] == Json("Off"));
			CHECK((*bob)["tick"] == Json(30));

			// The door turns on its motor, about a vertical hinge to the world.
			const Result<Json> door = setup.Call("physics.jointInfo", Json{ { "entity", "/Door" } });
			REQUIRE_MESSAGE(door.has_value(), door.error().ToString());
			CHECK((*door)["type"] == Json("Hinge"));
			CHECK((*door)["connectedBody"].is_null());
			CHECK((*door)["created"] == Json(true));
			CHECK(JsonReader((*door)["angle"]).ReadFloat().value_or(0.0f) > 10.0f);
			CHECK((*door)["distance"] == Json(0.0));
			CHECK((*door)["motor"] == Json("Velocity"));

			// A joint authored broken is not in force and carries nothing.
			const Result<Json> loose = setup.Call("physics.jointInfo", Json{ { "entity", "/Loose" } });
			REQUIRE_MESSAGE(loose.has_value(), loose.error().ToString());
			CHECK((*loose)["type"] == Json("Fixed"));
			CHECK((*loose)["created"] == Json(false));
			CHECK((*loose)["broken"] == Json(true));
			CHECK((*loose)["force"] == Json(0.0));
			CHECK((*loose)["torque"] == Json(0.0));

			// A joint without a body: body is null, and it is not in force.
			const Result<Json> floating = setup.Call("physics.jointInfo", Json{ { "entity", "/Floating" } });
			REQUIRE_MESSAGE(floating.has_value(), floating.error().ToString());
			CHECK((*floating)["type"] == Json("Hinge"));
			CHECK((*floating)["body"].is_null());
			CHECK((*floating)["connectedBody"].is_null());
			CHECK((*floating)["created"] == Json(false));
			CHECK(invalid.GetMatchCount() >= 1);
		}

		TEST_CASE("PhysicsMethods: physics.jointInfo reports a gear's error, a pulley's length and a six-DOF joint's translation and rotation in play")
		{
			// M69 (Docs/Decisions/0093-m69-joints-ii.md decision 3G): a motored gear turning a pendulum arm's gear at ratio -1, two
			// equal weights on a pulley over two fixed points 2 m above them, a slab on a six-DOF joint driven along X at 1 m/s with
			// every other axis fixed, an arm on a swing-twist joint twisted by its motor at 90 deg/s, a rod fallen into its 30 degree
			// cone, and a cart driven along a straight path at 1 m/s.
			Test::AutomationFixture setup("PhysicsJointInfoNew");
			REQUIRE(setup.Call("edit.batch", ParsePhysicsMethodJson(R"({"label":"Joints","ops":[
				{"method":"entity.create","params":{"name":"Driver","components":{"Transform":{"Translation":[0,2,0]},
					"RigidBody":{"Type":"Dynamic"},"SphereCollider":{"Radius":0.2},
					"HingeJoint":{"Axis":[0,0,1],"Motor":"Velocity","MotorTargetVelocity":90}}}},
				{"method":"entity.create","params":{"name":"Driven","components":{"Transform":{"Translation":[1.3,2,0]},
					"RigidBody":{"Type":"Dynamic"},"BoxCollider":{"HalfExtents":[0.3,0.05,0.05]},
					"HingeJoint":{"Anchor":[-0.3,0,0],"Axis":[0,0,1]}}}},
				{"method":"entity.create","params":{"name":"Mesh","components":{"GearJoint":{"Hinge":"/Driver","ConnectedHinge":"/Driven","Ratio":-1}}}},
				{"method":"entity.create","params":{"name":"Counterweight","components":{"Transform":{"Translation":[7,2,0]},
					"RigidBody":{"Type":"Dynamic"},"BoxCollider":{"HalfExtents":[0.2,0.2,0.2]}}}},
				{"method":"entity.create","params":{"name":"Load","components":{"Transform":{"Translation":[5,2,0]},
					"RigidBody":{"Type":"Dynamic"},"BoxCollider":{"HalfExtents":[0.2,0.2,0.2]},
					"PulleyJoint":{"ConnectedBody":"/Counterweight","FixedPoint":[0,2,0],"ConnectedFixedPoint":[2,2,0]}}}},
				{"method":"entity.create","params":{"name":"Slab","components":{"Transform":{"Translation":[10.5,2,0]},
					"RigidBody":{"Type":"Dynamic"},"BoxCollider":{"HalfExtents":[0.5,0.05,0.25]},
					"SixDofJoint":{"Anchor":[-0.5,0,0],"TranslationX":{"Motor":"Velocity","MotorTargetVelocity":1},
						"TranslationY":{"Mode":"Fixed"},"TranslationZ":{"Mode":"Fixed"},"RotationX":{"Mode":"Fixed"},
						"RotationY":{"Mode":"Fixed"},"RotationZ":{"Mode":"Fixed"}}}}},
				{"method":"entity.create","params":{"name":"Arm","components":{"Transform":{"Translation":[15.5,2,0]},
					"RigidBody":{"Type":"Dynamic"},"BoxCollider":{"HalfExtents":[0.5,0.05,0.05]},
					"SwingTwistJoint":{"Anchor":[-0.5,0,0],"NormalHalfConeAngle":5,"PlaneHalfConeAngle":5,"TwistMinAngle":-90,"TwistMaxAngle":90,
						"TwistMotor":"Velocity","MotorTargetAngularVelocity":[90,0,0]}}}},
				{"method":"entity.create","params":{"name":"Rod","components":{"Transform":{"Translation":[20.5,2,0]},
					"RigidBody":{"Type":"Dynamic"},"BoxCollider":{"HalfExtents":[0.5,0.05,0.05]},
					"ConeJoint":{"Anchor":[-0.5,0,0],"HalfConeAngle":30}}}},
				{"method":"entity.create","params":{"name":"Cart","components":{"Transform":{"Translation":[25,2,0]},
					"RigidBody":{"Type":"Dynamic","GravityFactor":0},"BoxCollider":{"HalfExtents":[0.2,0.2,0.2]},
					"PathJoint":{"Points":[{"Position":[0,0,0],"Tangent":[4,0,0]},{"Position":[4,0,0],"Tangent":[4,0,0]}],
						"Motor":"Velocity","MotorTargetVelocity":1}}}}]})"))
					.has_value());
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true }, { "seed", 3 } }).has_value());
			StepPhysicsScene(setup, 30);
			const auto read = [&setup](std::string_view path)
			{
				Result<Json> info = setup.Call("physics.jointInfo", Json{ { "entity", path } });
				REQUIRE_MESSAGE(info.has_value(), info.error().ToString());
				CHECK((*info)["created"] == Json(true));
				return std::move(*info);
			};
			const auto number = [](const Json& value)
			{
				return JsonReader(value).ReadFloat().value_or(std::numeric_limits<float>::quiet_NaN());
			};

			// The gear meshes, carrying the arm's weight to the driver; a coupling has no body of its own; the other types'
			// members stay 0.
			const Json mesh = read("/Mesh");
			CHECK(mesh["type"] == Json("Gear"));
			CHECK(mesh["body"].is_null());
			CHECK(mesh["connectedBody"].is_null());
			CHECK(std::abs(number(mesh["error"])) < 1.0f);
			CHECK(number(mesh["torque"]) > 0.0f);
			CHECK(mesh["length"] == Json(0.0));
			CHECK(mesh["translation"] == Json::array({ 0.0, 0.0, 0.0 }));
			CHECK(mesh["motor"] == Json("Off"));
			// The pulley's rope keeps the length it was formed at, first segment plus Ratio times the second.
			const Json load = read("/Load");
			CHECK(load["type"] == Json("Pulley"));
			CHECK(number(load["length"]) == doctest::Approx(4.0f).epsilon(0.01));
			CHECK(number(load["force"]) > 1.0f);
			CHECK(load["error"] == Json(0.0));
			// Half a second at 1 m/s along X, every other axis held.
			const Json slab = read("/Slab");
			CHECK(slab["type"] == Json("SixDof"));
			CHECK(number(slab["translation"][0]) == doctest::Approx(0.5f).epsilon(0.2));
			CHECK(std::abs(number(slab["translation"][1])) < 0.01f);
			CHECK(std::abs(number(slab["translation"][2])) < 0.01f);
			for (size_t axis = 0; axis < 3; ++axis)
				CHECK(std::abs(number(slab["rotation"][axis])) < 1.0f);
			CHECK(number(slab["torque"]) > 0.0f);
			// The swing-twist arm's twist and swings, the cone's angle, the cart's place along its path.
			const Json arm = read("/Arm");
			CHECK(arm["type"] == Json("SwingTwist"));
			CHECK(std::abs(number(arm["twist"])) == doctest::Approx(45.0f).epsilon(0.33));
			CHECK(std::abs(number(arm["swing"][0])) < 7.0f);
			CHECK(std::abs(number(arm["swing"][1])) < 7.0f);
			const Json rod = read("/Rod");
			CHECK(rod["type"] == Json("Cone"));
			CHECK(number(rod["angle"]) == doctest::Approx(30.0f).epsilon(0.17));
			const Json cart = read("/Cart");
			CHECK(cart["type"] == Json("Path"));
			CHECK(number(cart["pathPosition"]) == doctest::Approx(0.5f).epsilon(0.2));
			CHECK(cart["motor"] == Json("Velocity"));
		}

		TEST_CASE("PhysicsMethods: physics.jointInfo needs a play session and an entity with a joint")
		{
			Test::AutomationFixture setup("PhysicsJointInfoErrors");
			REQUIRE(setup.Call("entity.create", ParsePhysicsMethodJson(R"({"name":"Empty"})")).has_value());
			const Json edit = setup.Request("physics.jointInfo", Json{ { "entity", "/Empty" } });
			CHECK(edit["error"]["data"]["errorCode"] == Json("InvalidState"));
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true }, { "mode", "simulate" } }).has_value());
			const Result<Json> noJoint = setup.Call("physics.jointInfo", Json{ { "entity", "/Empty" } });
			REQUIRE_FALSE(noJoint.has_value());
			CHECK(noJoint.error().GetCode() == ErrorCode::NotFound);
			const Json missing = setup.Request("physics.jointInfo", Json{ { "entity", "/Nobody" } });
			CHECK(missing["error"]["code"] == Json(-32001));
			const Json noEntity = setup.Request("physics.jointInfo", Json::object());
			CHECK(noEntity["error"]["code"] == Json(-32602));
		}

		TEST_CASE("PhysicsMethods: physics.jointInfo is a read-only batchable method of both hosts and no tool")
		{
			Test::EditorTestFixture fixture("PhysicsJointInfoFlags");
			MethodRegistry methods(fixture.GetEngine().GetTypeRegistry());
			RegisterEditorMethods(methods, {});
			methods.Freeze();
			const MethodDescriptor* method = methods.Find("physics.jointInfo");
			REQUIRE(method != nullptr);
			const MethodSpecification& specification = method->Specification;
			CHECK_FALSE(specification.Mutates);
			CHECK_FALSE(specification.SupportsDryRun);
			CHECK_FALSE(specification.ExposeAsTool);
			CHECK_FALSE(specification.AvailableInLauncher);
			CHECK(specification.AvailableInRuntime);
			CHECK(specification.AllowedInBatch);
			CHECK(specification.RequiredParams == std::vector<std::string>{ "entity" });
			CHECK_FALSE(method->Pending);
		}

		// M44 (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3): a buggy driving at full throttle with half a right lock, read
		// through itself and a wheel, and a sled refused for its missing differential.
		TEST_CASE("PhysicsMethods: physics.vehicleInfo reports a vehicle's drivetrain and wheels in play")
		{
			Test::AutomationFixture setup("PhysicsVehicleInfo");
			REQUIRE(setup.Call("edit.batch", ParsePhysicsMethodJson(R"({"label":"Vehicles","ops":[
				{"method":"entity.create","params":{"name":"Ground","components":{"Transform":{"Translation":[0,-0.5,0]},
					"RigidBody":{"Type":"Static"},"BoxCollider":{"HalfExtents":[100,0.5,100]}}}},
				{"method":"entity.create","params":{"name":"Buggy","components":{"Transform":{"Translation":[0,1,0]},
					"RigidBody":{"Type":"Dynamic","Mass":1200},"BoxCollider":{"HalfExtents":[0.9,0.25,2]}}}},
				{"method":"entity.create","params":{"name":"FL","parent":"/Buggy","components":{"Transform":{"Translation":[-0.9,-0.5,-1.4]},
					"VehicleWheel":{"Radius":0.4,"Width":0.3,"MaxSteerAngle":35}}}},
				{"method":"entity.create","params":{"name":"FR","parent":"/Buggy","components":{"Transform":{"Translation":[0.9,-0.5,-1.4]},
					"VehicleWheel":{"Radius":0.4,"Width":0.3,"MaxSteerAngle":35}}}},
				{"method":"entity.create","params":{"name":"RL","parent":"/Buggy","components":{"Transform":{"Translation":[-0.9,-0.5,1.4]},
					"VehicleWheel":{"Radius":0.4,"Width":0.3,"MaxSteerAngle":0}}}},
				{"method":"entity.create","params":{"name":"RR","parent":"/Buggy","components":{"Transform":{"Translation":[0.9,-0.5,1.4]},
					"VehicleWheel":{"Radius":0.4,"Width":0.3,"MaxSteerAngle":0}}}},
				{"method":"entity.update","params":{"entity":"/Buggy","components":{"WheeledVehicle":{"Throttle":1,"Steering":0.5,
					"Differentials":[{"LeftWheel":"/Buggy/RL","RightWheel":"/Buggy/RR"}]}}}},
				{"method":"entity.create","params":{"name":"Sled","components":{"Transform":{"Translation":[20,1,0]},
					"RigidBody":{"Type":"Dynamic"},"BoxCollider":{"HalfExtents":[0.5,0.25,1]}}}},
				{"method":"entity.create","params":{"name":"Runner","parent":"/Sled","components":{"Transform":{"Translation":[0,-0.5,0]},
					"VehicleWheel":{}}}},
				{"method":"entity.update","params":{"entity":"/Sled","components":{"WheeledVehicle":{}}}},
				{"method":"entity.create","params":{"name":"Plinth","components":{"Transform":{"Translation":[-20,1,0]},
					"RigidBody":{"Type":"Static"},"BoxCollider":{},"WheeledVehicle":{}}}}]})"))
					.has_value());
			// The sled names no differential: PHYSICS_VEHICLE_INVALID "differential".
			const Test::ExpectLog invalid(LogLevel::Error, "PHYSICS_VEHICLE_INVALID");
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true }, { "seed", 3 } }).has_value());
			StepPhysicsScene(setup, 90);

			const Result<Json> buggy = setup.Call("physics.vehicleInfo", Json{ { "entity", "/Buggy" } });
			REQUIRE_MESSAGE(buggy.has_value(), buggy.error().ToString());
			CHECK((*buggy)["entity"]["name"] == Json("Buggy"));
			CHECK((*buggy)["body"]["name"] == Json("Buggy"));
			CHECK((*buggy)["created"] == Json(true));
			CHECK(JsonReader((*buggy)["speed"]).ReadFloat().value_or(0.0f) > 1.0f);
			const float rpm = JsonReader((*buggy)["engineRpm"]).ReadFloat().value_or(0.0f);
			CHECK(rpm >= 1000.0f);
			CHECK(rpm <= 6000.0f);
			CHECK(JsonReader((*buggy)["gear"]).ReadInt32().value_or(0) >= 1);
			const float clutch = JsonReader((*buggy)["clutch"]).ReadFloat().value_or(-1.0f);
			CHECK(clutch >= 0.0f);
			CHECK(clutch <= 1.0f);
			CHECK((*buggy)["shifting"].is_boolean());
			CHECK((*buggy)["tick"] == Json(90));
			const Json& wheels = (*buggy)["wheels"];
			REQUIRE(wheels.size() == 4);
			CHECK(wheels[0]["entity"]["path"] == Json("/Buggy/FL"));
			CHECK(wheels[3]["entity"]["path"] == Json("/Buggy/RR"));
			for (const Json& wheel : wheels)
			{
				CAPTURE(wheel.dump());
				CHECK(wheel["touching"] == Json(true));
				CHECK(std::abs(ReadComponent(wheel["point"], 1)) < 0.05f);
				CHECK(ReadComponent(wheel["normal"], 1) > 0.99f);
				CHECK(wheel["collider"]["name"] == Json("Ground"));
				CHECK(JsonReader(wheel["suspensionLength"]).ReadFloat().value_or(1.0f) < 0.5f);
				CHECK(JsonReader(wheel["suspensionForce"]).ReadFloat().value_or(0.0f) > 1000.0f);
				const float rotation = JsonReader(wheel["rotation"]).ReadFloat().value_or(-1.0f);
				CHECK(rotation >= 0.0f);
				CHECK(rotation < 360.0f);
				CHECK(JsonReader(wheel["angularVelocity"]).ReadFloat().value_or(0.0f) > 0.0f);
				CHECK(JsonReader(wheel["longitudinalSlip"]).ReadFloat().value_or(-1.0f) >= 0.0f);
				CHECK(JsonReader(wheel["lateralSlip"]).ReadFloat().value_or(-1.0f) >= 0.0f);
				// M54: no terrain layer on a box.
				CHECK(wheel["surface"].is_null());
			}
			// Half a right lock of 35 degrees, positive to the right.
			CHECK(JsonReader(wheels[0]["steerAngle"]).ReadFloat().value_or(0.0f) == doctest::Approx(17.5f).epsilon(1.0e-3));
			CHECK(wheels[2]["steerAngle"] == Json(0.0));

			// A wheel names its vehicle, which reads the same.
			const Result<Json> byWheel = setup.Call("physics.vehicleInfo", Json{ { "entity", "/Buggy/RL" } });
			REQUIRE_MESSAGE(byWheel.has_value(), byWheel.error().ToString());
			CHECK((*byWheel)["entity"]["name"] == Json("Buggy"));
			CHECK((*byWheel)["wheels"] == wheels);

			// The refused sled is not in force: its readings are zero and its wheel stands nowhere.
			const Result<Json> sled = setup.Call("physics.vehicleInfo", Json{ { "entity", "/Sled" } });
			REQUIRE_MESSAGE(sled.has_value(), sled.error().ToString());
			CHECK((*sled)["body"]["name"] == Json("Sled"));
			CHECK((*sled)["created"] == Json(false));
			CHECK((*sled)["engineRpm"] == Json(0.0));
			REQUIRE((*sled)["wheels"].size() == 1);
			CHECK((*sled)["wheels"][0]["entity"]["name"] == Json("Runner"));
			CHECK((*sled)["wheels"][0]["touching"] == Json(false));
			CHECK((*sled)["wheels"][0]["collider"].is_null());
			// A vehicle on a Static body has no body to drive (the W44.3 review's nit 5): body is null.
			const Result<Json> plinth = setup.Call("physics.vehicleInfo", Json{ { "entity", "/Plinth" } });
			REQUIRE_MESSAGE(plinth.has_value(), plinth.error().ToString());
			CHECK((*plinth)["entity"]["name"] == Json("Plinth"));
			CHECK((*plinth)["body"].is_null());
			CHECK((*plinth)["created"] == Json(false));
			CHECK((*plinth)["wheels"].empty());
			CHECK(invalid.GetMatchCount() >= 1);
		}

		TEST_CASE("PhysicsMethods: physics.vehicleInfo needs a play session and an entity that is a vehicle or a wheel")
		{
			Test::AutomationFixture setup("PhysicsVehicleInfoErrors");
			REQUIRE(setup.Call("entity.create", ParsePhysicsMethodJson(R"({"name":"Empty"})")).has_value());
			const Json edit = setup.Request("physics.vehicleInfo", Json{ { "entity", "/Empty" } });
			CHECK(edit["error"]["data"]["errorCode"] == Json("InvalidState"));
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true }, { "mode", "simulate" } }).has_value());
			const Result<Json> noVehicle = setup.Call("physics.vehicleInfo", Json{ { "entity", "/Empty" } });
			REQUIRE_FALSE(noVehicle.has_value());
			CHECK(noVehicle.error().GetCode() == ErrorCode::NotFound);
			const Json missing = setup.Request("physics.vehicleInfo", Json{ { "entity", "/Nobody" } });
			CHECK(missing["error"]["code"] == Json(-32001));
			const Json noEntity = setup.Request("physics.vehicleInfo", Json::object());
			CHECK(noEntity["error"]["code"] == Json(-32602));
		}

		TEST_CASE("PhysicsMethods: physics.vehicleInfo is a read-only batchable method of both hosts and no tool")
		{
			Test::EditorTestFixture fixture("PhysicsVehicleInfoFlags");
			MethodRegistry methods(fixture.GetEngine().GetTypeRegistry());
			RegisterEditorMethods(methods, {});
			methods.Freeze();
			const MethodDescriptor* method = methods.Find("physics.vehicleInfo");
			REQUIRE(method != nullptr);
			const MethodSpecification& specification = method->Specification;
			CHECK_FALSE(specification.Mutates);
			CHECK_FALSE(specification.SupportsDryRun);
			CHECK_FALSE(specification.ExposeAsTool);
			CHECK_FALSE(specification.AvailableInLauncher);
			CHECK(specification.AvailableInRuntime);
			CHECK(specification.AllowedInBatch);
			CHECK(specification.RequiredParams == std::vector<std::string>{ "entity" });
			CHECK_FALSE(method->Pending);
		}

		// M55 (Docs/Decisions/0075-m55-riding-and-seating.md decision 3G): rideBody and airMomentum, after lastMove. A 500 kg deck
		// sliding at 3 m/s with no gravity of its own and its height locked, a character with RideGround on it.
		TEST_CASE("PhysicsMethods: physics.bodyInfo reports a riding character's rideBody and airMomentum")
		{
			Test::AutomationFixture setup("PhysicsBodyInfoRide");
			REQUIRE(setup.Call("edit.batch", ParsePhysicsMethodJson(R"({"label":"Ride","ops":[
				{"method":"entity.create","params":{"name":"Deck","components":{"Transform":{"Translation":[40,5,0]},
					"RigidBody":{"Type":"Dynamic","Mass":500,"LinearDamping":0,"GravityFactor":0,"AllowSleeping":false,
						"LockTranslation":[false,true,false],"LockRotation":[true,true,true],"InitialLinearVelocity":[3,0,0]},
					"BoxCollider":{"HalfExtents":[4,0.25,4]}}}},
				{"method":"entity.create","params":{"name":"Rider","components":{"Transform":{"Translation":[40,5.3,0]},
					"CharacterController":{"RideGround":true}}}}]})"))
					.has_value());
			StartPhysicsScene(setup, 60);
			const auto read = [&setup](std::string_view entity)
			{
				const Result<Json> info = setup.Call("physics.bodyInfo", Json{ { "entity", std::string(entity) } });
				REQUIRE_MESSAGE(info.has_value(), info.error().ToString());
				return *info;
			};
			Json rider = read("/Rider");
			CHECK(rider["rideBody"]["path"] == Json("/Deck"));
			CHECK(ReadComponent(rider["airMomentum"], 0) == 0.0f);
			// A jump: the take-off keeps the deck's velocity as the air momentum, and the step after it rides nothing.
			const Result<Json> jumped = setup.Call("script.eval",
				Json{ { "context", "play" }, { "code", "Scene.FindByName('Rider').CharacterController:Move(vector.create(0, 5, 0))" } });
			REQUIRE_MESSAGE(jumped.has_value(), jumped.error().ToString());
			StepPhysicsScene(setup, 1);
			rider = read("/Rider");
			CHECK(rider["rideBody"]["path"] == Json("/Deck"));
			CHECK(ReadComponent(rider["airMomentum"], 0) == doctest::Approx(3.0f).epsilon(1.0e-3));
			StepPhysicsScene(setup, 1);
			rider = read("/Rider");
			CHECK(rider["rideBody"]["id"] == Json(""));
			CHECK(ReadComponent(rider["airMomentum"], 0) == doctest::Approx(3.0f).epsilon(1.0e-3));
			CHECK(ReadComponent(rider["airMomentum"], 1) == 0.0f);
			// Empty and zero for a body that is no character.
			const Json deck = read("/Deck");
			CHECK(deck["rideBody"]["id"] == Json(""));
			CHECK(ReadComponent(deck["airMomentum"], 0) == 0.0f);
		}

		// M70 (Docs/Decisions/0094-m70-ropes.md decision 3I): a hoist's rope holding a box, a free line lying on the ground, and a
		// rope without a body; then the winch moving length, and the errors.
		TEST_CASE("PhysicsMethods: physics.ropeInfo reports a rope in play")
		{
			Test::AutomationFixture setup("PhysicsRopeInfo");
			REQUIRE(setup.Call("edit.batch", ParsePhysicsMethodJson(R"({"label":"Ropes","ops":[
				{"method":"entity.create","params":{"name":"Ground","components":{"Transform":{"Translation":[0,-0.5,0]},
					"RigidBody":{"Type":"Static"},"BoxCollider":{"HalfExtents":[50,0.5,50]}}}},
				{"method":"entity.create","params":{"name":"Box","components":{"Transform":{"Translation":[0,9.25,0]},
					"RigidBody":{"Type":"Dynamic","Mass":20},"BoxCollider":{"HalfExtents":[0.25,0.25,0.25]}}}},
				{"method":"entity.create","params":{"name":"Hoist","components":{"Transform":{"Translation":[0,20,0]},
					"RigidBody":{"Type":"Kinematic"},"BoxCollider":{"HalfExtents":[1,0.5,1]},
					"Rope":{"ConnectedBody":"/Box","Anchor":[0,-0.5,0],"ConnectedAnchor":[0,0.25,0],"Length":10,"MaxLength":12}}}},
				{"method":"entity.create","params":{"name":"Post","components":{"Transform":{"Translation":[10,1,0]},
					"BoxCollider":{"HalfExtents":[0.1,0.1,0.1]},"Rope":{"Attached":false,"Length":4,"Anchor":[0,-0.1,0]}}}},
				{"method":"entity.create","params":{"name":"Floating","components":{"Transform":{"Translation":[20,2,0]},"Rope":{}}}}]})"))
					.has_value());
			// The rope on an entity without a body: PHYSICS_ROPE_INVALID "body".
			const Test::ExpectLog invalid(LogLevel::Error, "PHYSICS_ROPE_INVALID");
			REQUIRE(setup.Call("play.start", Json{ { "lockstep", true }, { "seed", 3 } }).has_value());
			StepPhysicsScene(setup, 60);

			// The box hangs 10 m under the hoist, the rope carrying its weight and the cable's.
			const Result<Json> hoist = setup.Call("physics.ropeInfo", Json{ { "entity", "/Hoist" } });
			REQUIRE_MESSAGE(hoist.has_value(), hoist.error().ToString());
			CHECK((*hoist)["entity"]["name"] == Json("Hoist"));
			CHECK((*hoist)["body"]["name"] == Json("Hoist"));
			CHECK((*hoist)["connectedBody"]["name"] == Json("Box"));
			CHECK((*hoist)["created"] == Json(true));
			CHECK((*hoist)["broken"] == Json(false));
			CHECK((*hoist)["attached"] == Json(true));
			CHECK(JsonReader((*hoist)["length"]).ReadFloat().value_or(0.0f) == doctest::Approx(10.0f));
			CHECK(JsonReader((*hoist)["pathLength"]).ReadFloat().value_or(0.0f) == doctest::Approx(10.0f).epsilon(0.01));
			CHECK(JsonReader((*hoist)["tension"]).ReadFloat().value_or(0.0f) > 150.0f);
			CHECK((*hoist)["winchSpeed"] == Json(0.0));
			// A straight hanging cable has formed no wrap, so its path holds the cable's material.
			REQUIRE(JsonReader((*hoist)["materialExcess"]).ReadFloat().has_value());
			CHECK(std::abs(*JsonReader((*hoist)["materialExcess"]).ReadFloat()) < 1.0e-3f);
			CHECK(JsonReader((*hoist)["start"]["position"][1]).ReadFloat().value_or(0.0f) == doctest::Approx(19.5f).epsilon(1.0e-3));
			CHECK(JsonReader((*hoist)["start"]["force"][1]).ReadFloat().value_or(0.0f) < 0.0f);
			CHECK(JsonReader((*hoist)["end"]["force"][1]).ReadFloat().value_or(0.0f) > 0.0f);
			CHECK((*hoist)["end"].contains("velocity"));
			CHECK((*hoist)["points"].size() >= 2);
			CHECK((*hoist)["contacts"].empty());
			CHECK((*hoist)["wraps"] == Json(0));
			CHECK((*hoist)["tick"] == Json(60));

			// The free line lies on the ground, touching it.
			const Result<Json> post = setup.Call("physics.ropeInfo", Json{ { "entity", "/Post" } });
			REQUIRE_MESSAGE(post.has_value(), post.error().ToString());
			CHECK((*post)["body"]["name"] == Json("Post"));
			CHECK((*post)["connectedBody"].is_null());
			CHECK((*post)["attached"] == Json(false));
			CHECK((*post)["tension"] == Json(0.0));
			REQUIRE_FALSE((*post)["contacts"].empty());
			CHECK((*post)["contacts"][0]["entity"]["name"] == Json("Ground"));
			CHECK((*post)["contacts"][0].contains("normal"));
			CHECK((*post)["contacts"][0].contains("distance"));
			CHECK((*post)["contacts"][0].contains("wrap"));

			// A rope without a body: body null, not in force.
			const Result<Json> floating = setup.Call("physics.ropeInfo", Json{ { "entity", "/Floating" } });
			REQUIRE_MESSAGE(floating.has_value(), floating.error().ToString());
			CHECK((*floating)["body"].is_null());
			CHECK((*floating)["created"] == Json(false));
			CHECK((*floating)["tension"] == Json(0.0));
			CHECK(invalid.GetMatchCount() >= 1);

			// The winch pays out: the play scene's WinchSpeed written, length moves with the steps.
			REQUIRE(setup.Call("entity.update", ParsePhysicsMethodJson(R"({"entity":"/Hoist","target":"play","components":{"Rope":{"WinchSpeed":1}}})")).has_value());
			StepPhysicsScene(setup, 30);
			const Result<Json> paid = setup.Call("physics.ropeInfo", Json{ { "entity", "/Hoist" } });
			REQUIRE_MESSAGE(paid.has_value(), paid.error().ToString());
			CHECK(JsonReader((*paid)["length"]).ReadFloat().value_or(0.0f) > 10.1f);
			CHECK(JsonReader((*paid)["winchSpeed"]).ReadFloat().value_or(0.0f) > 0.0f);

			// The errors: an entity without a rope, a missing entity, no entity.
			const Result<Json> noRope = setup.Call("physics.ropeInfo", Json{ { "entity", "/Ground" } });
			REQUIRE_FALSE(noRope.has_value());
			CHECK(noRope.error().GetCode() == ErrorCode::NotFound);
			const Json missing = setup.Request("physics.ropeInfo", Json{ { "entity", "/Nobody" } });
			CHECK(missing["error"]["code"] == Json(-32001));
			const Json noEntity = setup.Request("physics.ropeInfo", Json::object());
			CHECK(noEntity["error"]["code"] == Json(-32602));
			REQUIRE(setup.Call("play.stop", Json::object()).has_value());
			const Json edit = setup.Request("physics.ropeInfo", Json{ { "entity", "/Hoist" } });
			CHECK(edit["error"]["data"]["errorCode"] == Json("InvalidState"));

			Test::EditorTestFixture fixture("PhysicsRopeInfoFlags");
			MethodRegistry methods(fixture.GetEngine().GetTypeRegistry());
			RegisterEditorMethods(methods, {});
			methods.Freeze();
			const MethodDescriptor* method = methods.Find("physics.ropeInfo");
			REQUIRE(method != nullptr);
			CHECK_FALSE(method->Specification.Mutates);
			CHECK_FALSE(method->Specification.ExposeAsTool);
			CHECK(method->Specification.AvailableInRuntime);
			CHECK(method->Specification.AllowedInBatch);
			CHECK(method->Specification.RequiredParams == std::vector<std::string>{ "entity" });
		}
	}

}
