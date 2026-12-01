#include "TestsPCH.h"

#include "Engine/Session/PlaySession.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/FoliageData.h"
#include "Engine/Scene/Components/BoxColliderComponent.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
#include "Engine/Scene/Components/SphereColliderComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Components/VehicleWheelComponent.h"
#include "Engine/Scene/Components/WheeledVehicleComponent.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Support/PhysicsTestScene.h"
#include "Support/SubSceneTestWorld.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

// M55's seating (Docs/Decisions/0075-m55-riding-and-seating.md decision 3F; the luau-gameplay skill's
// characters-and-input page, "Seating"): no engine state, a recipe. Sit: keep the controller's fields, remove it, parent
// the character to the seat. Stand: the first exit point with ground under it and room for the capsule
// (Physics.OverlapCapsule, triggers left out), then back to the world's root with the seat's yaw and the controller added
// with the kept fields. The recipe below is the skill's, in one behaviour.

namespace Engine {

	namespace {

		constexpr AssetHandle DriverScript{ 0x55ea7001 };
		constexpr AssetHandle TreesInstances{ 0x55ea7002 };
		constexpr std::array<std::string_view, 4> WheelNames = { "FL", "FR", "RL", "RR" };

		// The skill's recipe (characters-and-input.md, "Seating"), with a driver that sits in "Seat" at tick 30 and stands, at
		// the first free of "ExitLeft", "ExitRight" and "ExitBack", once an entity "Stop" exists.
		constexpr std::string_view DriverSource = R"(--!strict
local Seating = {}

-- The CharacterController fields a game sets, kept while the character is seated.
local FIELDS = { "Height", "Radius", "MaxSlopeAngle", "StepHeight", "Mass", "GravityFactor", "Layer", "InheritGroundVelocity", "RideGround" }
local COLLIDERS = { "BoxCollider", "SphereCollider", "CapsuleCollider", "MeshCollider" }

-- A hit names the collider entity, not which of its colliders: it is a trigger only when it is no character, terrain or
-- foliage (whose solid shapes are no collider component) and every collider it holds is one.
local function isTrigger(entity: Entity): boolean
	local proxy = entity :: any
	if proxy.CharacterController ~= nil or proxy.TerrainCollider ~= nil or proxy.Foliage ~= nil then
		return false
	end
	local found = false
	for _, name in COLLIDERS do
		local collider = (entity :: any)[name]
		if collider ~= nil then
			if not collider.IsTrigger then
				return false
			end
			found = true
		end
	end
	return found
end

function Seating.Sit(character: Entity, seat: Entity, rig: Entity?): { [string]: any }
	local controller = character.CharacterController :: any
	local kept = {}
	for _, field in FIELDS do
		kept[field] = controller[field]
	end
	local ik = if rig ~= nil then rig.AnimatorIk else nil
	if ik ~= nil then
		local placement = table.clone(ik.Ground)
		kept.GroundWeight = placement.Weight
		placement.Weight = 0
		ik.Ground = placement
	end
	character:RemoveComponent("CharacterController")
	character:SetParent(seat, false)
	character.Transform.Translation = vector.zero
	character.Transform.Rotation = Quat.Identity()
	return kept
end

function Seating.FindExit(exits: { Entity }, kept: { [string]: any }, clearance: number): vector?
	local up = vector.create(0, 1, 0)
	for _, exit in exits do
		local ground: vector? = nil
		for _, hit in Physics.RaycastAll(exit.Transform.WorldPosition + up, -up, 3) do
			if not isTrigger(hit.Entity) then
				ground = hit.Point
				break
			end
		end
		if ground ~= nil then
			local free = true
			for _, other in Physics.OverlapCapsule(ground + up * clearance, kept.Height, kept.Radius) do
				if not isTrigger(other) then
					free = false
					break
				end
			end
			if free then
				return ground
			end
		end
	end
	return nil
end

function Seating.Stand(character: Entity, exits: { Entity }, kept: { [string]: any }, clearance: number, rig: Entity?): boolean
	local ground = Seating.FindExit(exits, kept, clearance)
	if ground == nil then
		return false
	end
	local turn = character.Transform.WorldRotation
	local yaw = if math.abs(turn.y) + math.abs(turn.w) > 1e-6 then Quat.New(0, turn.y, 0, turn.w):Normalized() else Quat.Identity()
	character:SetParent(nil, false)
	character.Transform.Translation = ground + vector.create(0, clearance, 0)
	character.Transform.Rotation = yaw
	local fields = {}
	for _, field in FIELDS do
		fields[field] = kept[field]
	end
	character:AddComponent("CharacterController", fields)
	local ik = if rig ~= nil then rig.AnimatorIk else nil
	if ik ~= nil and kept.GroundWeight ~= nil then
		local placement = table.clone(ik.Ground)
		placement.Weight = kept.GroundWeight :: number
		ik.Ground = placement
	end
	return true
end

local kept: { [string]: any }? = nil
local stood = false

local Driver = {}

function Driver.OnFixedUpdate(self: ScriptInstance, dt: number)
	if Time.GetTick() == 30 then
		kept = Seating.Sit(self.Entity, Scene.FindByName("Seat") :: Entity)
	end
	if kept ~= nil and not stood and Scene.FindByName("Stop") ~= nil then
		local exits = { Scene.FindByName("ExitLeft") :: Entity, Scene.FindByName("ExitRight") :: Entity, Scene.FindByName("ExitBack") :: Entity }
		stood = Seating.Stand(self.Entity, exits, kept :: { [string]: any }, 0.05)
	end
end

return Script.Define("Driver", Driver)
)";

		// A 650 kg buggy (S13's on Ridgeback): a box chassis 1.8 m x 0.5 m x 4 m on four wheels of radius 0.4 m (the front at
		// -Z), rear drive, MaxTorque 3000 N m; its children "Seat" on the deck's rear (scaled by `seatScale`), three exit points
		// beside it at the ground's height ("ExitLeft", "ExitRight", "ExitBack"), and a door trigger over the right one.
		Entity AddBuggy(Scene& scene, const glm::vec3& position, float seatScale = 1.0f)
		{
			Entity body = Test::AddBoxBody(scene, "Buggy", position, glm::vec3(0.9f, 0.25f, 2.0f), BodyType::Dynamic);
			Test::PatchRigidBody(body, [](RigidBodyComponent& rigidBody)
			{
				rigidBody.Mass = 650.0f;
				rigidBody.AllowSleeping = false;
			});
			std::array<UUID, 4> wheels{};
			for (size_t index = 0; index < WheelNames.size(); ++index)
			{
				const bool front = index < 2;
				Entity wheel = scene.CreateEntity(WheelNames[index], body);
				wheel.Patch<TransformComponent>([index, front](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(index % 2 == 0 ? -0.9f : 0.9f, -0.5f, front ? -1.4f : 1.4f);
				});
				wheel.AddComponent<VehicleWheelComponent>(VehicleWheelComponent{ .Radius = 0.4f, .Width = 0.3f, .MaxSteerAngle = front ? 35.0f : 0.0f });
				wheels[index] = wheel.GetUUID();
			}
			WheeledVehicleComponent vehicle;
			vehicle.MaxTorque = 3000.0f;
			vehicle.Differentials = { VehicleDifferential{ .LeftWheel = wheels[2], .RightWheel = wheels[3] } };
			vehicle.AntiRollBars = { VehicleAntiRollBar{ .LeftWheel = wheels[0], .RightWheel = wheels[1] }, VehicleAntiRollBar{ .LeftWheel = wheels[2], .RightWheel = wheels[3] } };
			body.AddComponent<WheeledVehicleComponent>(vehicle);
			const auto child = [&scene, &body](std::string_view name, const glm::vec3& at)
			{
				Entity entity = scene.CreateEntity(name, body);
				entity.Patch<TransformComponent>([&at](TransformComponent& transform)
				{
					transform.Translation = at;
				});
				return entity;
			};
			child("Seat", glm::vec3(0.0f, 0.25f, 0.8f)).Patch<TransformComponent>([seatScale](TransformComponent& transform)
			{
				transform.Scale = glm::vec3(seatScale);
			});
			static_cast<void>(child("ExitLeft", glm::vec3(-1.8f, -0.6f, 0.8f)));
			static_cast<void>(child("ExitRight", glm::vec3(1.8f, -0.6f, 0.8f)));
			static_cast<void>(child("ExitBack", glm::vec3(0.0f, -0.6f, 3.2f)));
			Entity door = child("Door", glm::vec3(1.8f, 0.4f, 0.8f));
			door.AddComponent<BoxColliderComponent>(BoxColliderComponent{ .HalfExtents = glm::vec3(0.6f, 1.0f, 0.6f), .IsTrigger = true });
			return body;
		}

		// Flat ground for z in [0, 200], an 18 degree ramp rising towards -Z for 40 m, and a plateau beyond it, all of friction
		// 1 (a rear-driven buggy's tyres hold 14 m/s up the ramp on it).
		void AddClimb(Scene& scene)
		{
			const auto road = [](Entity entity)
			{
				Test::PatchRigidBody(entity, [](RigidBodyComponent& body)
				{
					body.Friction = 1.0f;
				});
				return entity;
			};
			static_cast<void>(road(Test::AddBoxBody(scene, "Flat", glm::vec3(0.0f, -0.5f, 100.0f), glm::vec3(20.0f, 0.5f, 100.0f), BodyType::Static)));
			const float slope = 18.0f * std::numbers::pi_v<float> / 180.0f;
			const glm::quat tilt = glm::angleAxis(slope, glm::vec3(1.0f, 0.0f, 0.0f));
			const glm::vec3 along = tilt * glm::vec3(0.0f, 0.0f, -1.0f);
			Entity ramp = road(Test::AddBoxBody(scene, "Ramp", along * 20.0f - tilt * glm::vec3(0.0f, 0.5f, 0.0f), glm::vec3(20.0f, 0.5f, 20.0f), BodyType::Static));
			ramp.Patch<TransformComponent>([&tilt](TransformComponent& transform)
			{
				transform.Rotation = tilt;
			});
			const glm::vec3 top = along * 40.0f;
			static_cast<void>(road(Test::AddBoxBody(scene, "Plateau", glm::vec3(0.0f, top.y - 0.5f, top.z - 100.0f), glm::vec3(20.0f, 0.5f, 100.0f), BodyType::Static)));
		}

		// Runs `action` in every FixedUpdate phase.
		class FixedActions final : public IPlaySessionObserver
		{
		public:
			explicit FixedActions(std::function<void(PlaySession&, uint64_t)> action)
				: m_Action(std::move(action))
			{
			}

			void OnPhase(PlaySession& session, PlaySessionPhase phase, uint64_t tick) override
			{
				if (phase == PlaySessionPhase::FixedUpdate)
					m_Action(session, tick);
			}
		private:
			std::function<void(PlaySession&, uint64_t)> m_Action;
		};

		glm::mat4 GetWorldMatrix(PlaySession& session, std::string_view path)
		{
			const Entity entity = session.GetScene().FindEntityByPath(path);
			REQUIRE_MESSAGE(entity.IsValid(), std::string(path));
			return TransformSystem::ComputeWorldMatrix(entity);
		}

	}

	TEST_SUITE("Session")
	{
		TEST_CASE("PlaySession: a character seated by the recipe follows its seat up an 18 degree climb at 14 m/s within 5 cm, facing the nose, and stands again at the first free exit point")
		{
			Test::SubSceneSessionWorld world;
			REQUIRE(world.Fixture.AddScript(DriverScript, "Assets/Scripts/Driver.luau", std::string(DriverSource)));
			Scene& scene = world.Fixture.GetScene();
			AddClimb(scene);
			// The seat is scaled (an imported node's 1.25), which the seated character renders with and the stand leaves
			// behind.
			static_cast<void>(AddBuggy(scene, glm::vec3(0.0f, 1.0f, 90.0f), 1.25f));
			Entity driver = scene.CreateEntity("Driver");
			driver.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(4.0f, 0.05f, 90.0f);
			});
			driver.AddComponent<CharacterControllerComponent>(CharacterControllerComponent{ .Height = 1.7f, .RideGround = true });
			driver.AddComponent<ScriptComponent>(Test::MakeSubSceneScript(DriverScript));

			// The cruise control: 14 m/s until the plateau, then the brake; once stopped, a crate on the left exit, then the
			// signal to stand.
			bool stopped = false;
			uint64_t stopTick = 0;
			FixedActions cruise([&stopped, &stopTick](PlaySession& session, uint64_t tick)
			{
				Entity buggy = session.GetScene().FindEntityByPath("/Buggy");
				const std::optional<PhysicsVehicleReport> report = session.GetPhysics().GetVehicleInfo(buggy.GetUUID());
				REQUIRE(report.has_value());
				const bool plateau = TransformSystem::ComputeWorldMatrix(buggy)[3].z < -42.0f;
				const float target = tick < 40 || plateau ? 0.0f : 14.0f;
				buggy.Patch<WheeledVehicleComponent>([&report, target](WheeledVehicleComponent& vehicle)
				{
					vehicle.Throttle = std::clamp((target - report->Speed) * 2.0f, 0.0f, 1.0f);
					vehicle.Brake = std::clamp((report->Speed - target) * 2.0f, 0.0f, 1.0f);
				});
				if (plateau && !stopped && std::abs(report->Speed) < 0.05f)
				{
					stopped = true;
					stopTick = tick;
					const glm::vec3 exit(GetWorldMatrix(session, "/Buggy/ExitLeft")[3]);
					// A crate with an interaction zone: a solid box and a trigger sphere on one entity without a RigidBody of its
					// own (an implicit static body and an implicit sensor body), so the overlap names the crate once, and it
					// still blocks the exit.
					Entity crate = Test::AddBoxBody(session.GetScene(), "Crate", exit + glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.5f, 1.0f, 0.5f), std::nullopt);
					crate.AddComponent<SphereColliderComponent>(SphereColliderComponent{ .Radius = 1.2f, .IsTrigger = true });
				}
				if (stopped && tick == stopTick + 2)
					static_cast<void>(session.GetScene().CreateEntity("Stop"));
			});
			PlaySessionSpecification specification = world.MakeSpecification();
			specification.Observer = &cruise;
			Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(specification, world.Fixture.GetScene());
			REQUIRE_MESSAGE(started.has_value(), (started ? "" : started.error().ToString()));
			PlaySession& session = **started;
			session.SetExtractionEnabled(false);

			float fastest = 0.0f;
			float farthest = 0.0f;
			float worstFacing = 1.0f;
			for (int tick = 0; tick < 1200 && !stopped; ++tick)
			{
				session.Tick();
				REQUIRE_MESSAGE(session.GetScriptErrors().GetErrors().empty(), Test::DescribeSubSceneErrors(session));
				if (tick <= 31)
					continue;
				// Seated: no controller, parented to the seat, which it follows exactly and faces as it does (the nose, -Z).
				const Entity seated = session.GetScene().FindEntityByPath("/Buggy/Seat/Driver");
				REQUIRE(seated.IsValid());
				CHECK_FALSE(seated.HasComponent<CharacterControllerComponent>());
				const glm::mat4 seat = GetWorldMatrix(session, "/Buggy/Seat");
				const glm::mat4 sitter = GetWorldMatrix(session, "/Buggy/Seat/Driver");
				farthest = std::max(farthest, glm::length(glm::vec3(sitter[3]) - glm::vec3(seat[3])));
				worstFacing = std::min(worstFacing, glm::dot(glm::normalize(-glm::vec3(sitter[2])), glm::normalize(-glm::vec3(seat[2]))));
				const std::optional<PhysicsVehicleReport> report = session.GetPhysics().GetVehicleInfo(Test::GetEntityId(session.GetScene(), "/Buggy"));
				REQUIRE(report.has_value());
				if (sitter[3].z < -2.0f && sitter[3].z > -36.0f)
					fastest = std::max(fastest, report->Speed);
			}
			REQUIRE(stopped);
			CHECK(fastest > 13.0f);
			CHECK(farthest < 0.05f);
			CHECK(worstFacing > 0.999f);

			// The stand: the left exit is blocked by the crate, the right one free but for the door's trigger.
			const glm::vec3 right(GetWorldMatrix(session, "/Buggy/ExitRight")[3]);
			const glm::vec3 nose = -glm::vec3(GetWorldMatrix(session, "/Buggy/Seat")[2]);
			Test::RunTicks(session, 60);
			REQUIRE_MESSAGE(session.GetScriptErrors().GetErrors().empty(), Test::DescribeSubSceneErrors(session));
			const Entity standing = session.GetScene().FindEntityByPath("/Driver");
			REQUIRE(standing.IsValid());
			REQUIRE(standing.HasComponent<CharacterControllerComponent>());
			const CharacterControllerComponent& controller = standing.GetComponent<CharacterControllerComponent>();
			CHECK(controller.Height == 1.7f);
			CHECK(controller.RideGround);
			// Its own scale, not the seat's.
			CHECK(standing.GetComponent<TransformComponent>().Scale == glm::vec3(1.0f));
			const glm::mat4 stood = GetWorldMatrix(session, "/Driver");
			CHECK(glm::length(glm::vec2(stood[3].x - right.x, stood[3].z - right.z)) < 0.05f);
			// Upright, facing the nose's heading.
			CHECK(glm::normalize(glm::vec3(stood[1])).y > 0.9999f);
			const glm::vec3 heading = glm::normalize(glm::vec3(nose.x, 0.0f, nose.z));
			CHECK(glm::dot(glm::normalize(-glm::vec3(stood[2])), heading) > 0.999f);
			const Result<PhysicsCharacterState> state = session.GetPhysics().GetCharacterState(standing.GetUUID());
			REQUIRE(state.has_value());
			CHECK(state->IsGrounded);
		}

		// The W55.3 review's finding 1: a hit names the collider entity, so a character carrying a trigger collider of its own
		// (a pickup radius) was left out as a trigger, and an exit point where it stood read as free. The recipe counts an
		// entity with a CharacterController or a TerrainCollider as solid: with a crate on the left exit and such a bystander
		// on the right one, the seated driver stands at the exit behind the buggy.
		TEST_CASE("PlaySession: the seating recipe counts a character that carries a trigger collider as blocking an exit point")
		{
			Test::SubSceneSessionWorld world;
			REQUIRE(world.Fixture.AddScript(DriverScript, "Assets/Scripts/Driver.luau", std::string(DriverSource)));
			Scene& scene = world.Fixture.GetScene();
			static_cast<void>(Test::AddGround(scene));
			static_cast<void>(AddBuggy(scene, glm::vec3(0.0f, 1.0f, 0.0f)));
			Entity driver = scene.CreateEntity("Driver");
			driver.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(4.0f, 0.05f, 0.0f);
			});
			driver.AddComponent<CharacterControllerComponent>(CharacterControllerComponent{ .Height = 1.7f, .RideGround = true });
			driver.AddComponent<ScriptComponent>(Test::MakeSubSceneScript(DriverScript));
			FixedActions place([](PlaySession& session, uint64_t tick)
			{
				Scene& play = session.GetScene();
				if (tick == 60)
				{
					const glm::vec3 left(GetWorldMatrix(session, "/Buggy/ExitLeft")[3]);
					static_cast<void>(Test::AddBoxBody(play, "Crate", glm::vec3(left.x, 1.0f, left.z), glm::vec3(0.5f, 1.0f, 0.5f), BodyType::Static));
					const glm::vec3 right(GetWorldMatrix(session, "/Buggy/ExitRight")[3]);
					Entity bystander = play.CreateEntity("Bystander");
					bystander.Patch<TransformComponent>([&right](TransformComponent& transform)
					{
						transform.Translation = glm::vec3(right.x, 0.05f, right.z);
					});
					bystander.AddComponent<CharacterControllerComponent>(CharacterControllerComponent{});
					bystander.AddComponent<SphereColliderComponent>(SphereColliderComponent{ .Radius = 1.0f, .IsTrigger = true });
				}
				if (tick == 70)
					static_cast<void>(play.CreateEntity("Stop"));
			});
			PlaySessionSpecification specification = world.MakeSpecification();
			specification.Observer = &place;
			Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(specification, world.Fixture.GetScene());
			REQUIRE_MESSAGE(started.has_value(), (started ? "" : started.error().ToString()));
			PlaySession& session = **started;
			session.SetExtractionEnabled(false);
			Test::RunTicks(session, 90);
			REQUIRE_MESSAGE(session.GetScriptErrors().GetErrors().empty(), Test::DescribeSubSceneErrors(session));
			const Entity standing = session.GetScene().FindEntityByPath("/Driver");
			REQUIRE(standing.IsValid());
			REQUIRE(standing.HasComponent<CharacterControllerComponent>());
			const glm::vec3 stood(GetWorldMatrix(session, "/Driver")[3]);
			const glm::vec3 back(GetWorldMatrix(session, "/Buggy/ExitBack")[3]);
			CHECK(glm::length(glm::vec2(stood.x - back.x, stood.z - back.z)) < 0.05f);
		}

		// The last-fixes recheck's finding 1 (phase 10): a foliage's solid shapes are no collider component either, and a hit on
		// a foliage cell's body names the Foliage's entity, so a terrain with a Foliage and no TerrainCollider whose entity also
		// holds a trigger zone read as a trigger, and a tree standing on an exit point left it free. The recipe counts an
		// entity with a Foliage as solid: with a crate on the left exit and such a tree on the right one, the seated driver
		// stands at the exit behind the buggy.
		TEST_CASE("PlaySession: the seating recipe counts a Foliage that carries a trigger collider as blocking an exit point")
		{
			Test::SubSceneSessionWorld world;
			REQUIRE(world.Fixture.AddScript(DriverScript, "Assets/Scripts/Driver.luau", std::string(DriverSource)));
			Scene& scene = world.Fixture.GetScene();
			static_cast<void>(Test::AddGround(scene));
			static_cast<void>(AddBuggy(scene, glm::vec3(0.0f, 1.0f, 0.0f)));
			// A tree at the right exit (the buggy's (1.8, -0.6, 0.8)): a trunk 0.5 m in radius and 4 m tall, and a trigger zone
			// round it on the Foliage's entity, a Terrain without a TerrainCollider.
			Ref<FoliageData> trees = CreateRef<FoliageData>();
			FoliageInstance tree;
			tree.Position = glm::vec3(1.8f, 0.0f, 0.8f);
			trees->Layers = { { tree } };
			CanonicalizeFoliageData(*trees);
			world.Fixture.GetAssetManager().Publish(TreesInstances, trees, "Assets/Terrain/Trees.foliage");
			Entity grove = scene.CreateEntity("Grove");
			grove.AddComponent<TerrainComponent>();
			FoliageLayer trunks;
			trunks.Mesh = TypedAssetHandle<AssetType::Mesh>(BuiltinAssetHandles::CubeMesh);
			trunks.Collider = FoliageCollider::Capsule;
			trunks.ColliderRadius = 0.5f;
			trunks.ColliderHeight = 4.0f;
			trunks.ColliderOffset = glm::vec3(0.0f, 2.0f, 0.0f);
			FoliageComponent foliage;
			foliage.Instances = TypedAssetHandle<AssetType::Foliage>(TreesInstances);
			foliage.Layers = { trunks };
			grove.AddComponent<FoliageComponent>(foliage);
			grove.AddComponent<SphereColliderComponent>(SphereColliderComponent{ .Radius = 1.0f, .Offset = glm::vec3(1.8f, 0.5f, 0.8f), .IsTrigger = true });
			Entity driver = scene.CreateEntity("Driver");
			driver.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(4.0f, 0.05f, 0.0f);
			});
			driver.AddComponent<CharacterControllerComponent>(CharacterControllerComponent{ .Height = 1.7f, .RideGround = true });
			driver.AddComponent<ScriptComponent>(Test::MakeSubSceneScript(DriverScript));
			FixedActions place([](PlaySession& session, uint64_t tick)
			{
				Scene& play = session.GetScene();
				if (tick == 60)
				{
					const glm::vec3 left(GetWorldMatrix(session, "/Buggy/ExitLeft")[3]);
					static_cast<void>(Test::AddBoxBody(play, "Crate", glm::vec3(left.x, 1.0f, left.z), glm::vec3(0.5f, 1.0f, 0.5f), BodyType::Static));
				}
				if (tick == 70)
					static_cast<void>(play.CreateEntity("Stop"));
			});
			PlaySessionSpecification specification = world.MakeSpecification();
			specification.Observer = &place;
			Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(specification, world.Fixture.GetScene());
			REQUIRE_MESSAGE(started.has_value(), (started ? "" : started.error().ToString()));
			PlaySession& session = **started;
			session.SetExtractionEnabled(false);
			Test::RunTicks(session, 90);
			REQUIRE_MESSAGE(session.GetScriptErrors().GetErrors().empty(), Test::DescribeSubSceneErrors(session));
			CHECK(session.GetPhysics().GetDiagnostics().empty());
			const Entity standing = session.GetScene().FindEntityByPath("/Driver");
			REQUIRE(standing.IsValid());
			REQUIRE(standing.HasComponent<CharacterControllerComponent>());
			const glm::vec3 stood(GetWorldMatrix(session, "/Driver")[3]);
			const glm::vec3 back(GetWorldMatrix(session, "/Buggy/ExitBack")[3]);
			CHECK(glm::length(glm::vec2(stood.x - back.x, stood.z - back.z)) < 0.05f);
		}

		// M50 moves a world entity whose parent is an island member to the world's root at its world transform when the island
		// unloads (Docs/Decisions/0069-m50-island-scenes-in-one-world.md, the W50.1 review's item 1): a seated character stays
		// where its seat last was, seated (no controller) until its script stands it.
		TEST_CASE("PlaySession: a character seated in an island's vehicle stays in the world at its seat's last pose when the island unloads")
		{
			Test::SubSceneSessionWorld world;
			world.PublishIsland(Test::SubSceneIsland, "Assets/Scenes/Harbour.scene", [](Scene& island)
			{
				Entity boat = Test::AddBoxBody(island, "Boat", glm::vec3(0.0f, -0.25f, 0.0f), glm::vec3(1.5f, 0.25f, 3.0f), BodyType::Kinematic);
				Entity seat = island.CreateEntity("Seat", boat);
				seat.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(0.0f, 0.25f, 1.0f);
				});
			});
			world.AddAnchor("Island", Test::SubSceneIsland, SubSceneComponent{ .LoadOnStart = true }, false);
			Entity driver = world.Fixture.GetScene().CreateEntity("Driver");
			driver.AddComponent<CharacterControllerComponent>(CharacterControllerComponent{});
			FixedActions sail([](PlaySession& session, uint64_t tick)
			{
				const UUID boat = Test::GetEntityId(session.GetScene(), "/Island/Boat");
				if (!boat.IsValid())
					return;
				const float time = static_cast<float>(tick + 1) / 60.0f;
				REQUIRE(session.GetPhysics()
						.MoveKinematic(boat, glm::vec3(2.0f * time, -0.25f, 0.0f), glm::angleAxis(0.5f * time, glm::vec3(0.0f, 1.0f, 0.0f)))
						.has_value());
			});
			PlaySessionSpecification specification = world.MakeSpecification();
			specification.Observer = &sail;
			Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(specification, world.Fixture.GetScene());
			REQUIRE_MESSAGE(started.has_value(), (started ? "" : started.error().ToString()));
			PlaySession& session = **started;
			session.SetExtractionEnabled(false);
			Test::RunTicks(session, 10);

			// The recipe's sit, from C++: the controller removed, the character under the seat at its pose.
			Scene& scene = session.GetScene();
			Entity seated = scene.FindEntityByPath("/Driver");
			seated.RemoveComponent<CharacterControllerComponent>();
			REQUIRE(scene.SetParent(seated, scene.FindEntityByPath("/Island/Boat/Seat"), std::nullopt, false).has_value());
			seated.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f);
				transform.Rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
			});
			Test::RunTicks(session, 60);
			const glm::mat4 seat = GetWorldMatrix(session, "/Island/Boat/Seat");
			CHECK(glm::length(glm::vec3(seat[3]) - glm::vec3(GetWorldMatrix(session, "/Island/Boat/Seat/Driver")[3])) < 1.0e-5f);

			Test::EvaluateInSubSceneSession(session, R"(Scene.FindByPath("/Island").SubScene:Unload())");
			Test::RunTicks(session, 1);
			REQUIRE(Test::GetSessionSubScene(session, "/Island").State == SubSceneState::Unloaded);
			const Entity left = session.GetScene().FindEntityByPath("/Driver");
			REQUIRE(left.IsValid());
			CHECK_FALSE(left.GetParent().IsValid());
			CHECK_FALSE(left.HasComponent<CharacterControllerComponent>());
			const glm::mat4 kept = GetWorldMatrix(session, "/Driver");
			CHECK(glm::length(glm::vec3(kept[3]) - glm::vec3(seat[3])) < 1.0e-4f);
			CHECK(glm::length(glm::vec3(kept[2]) - glm::vec3(seat[2])) < 1.0e-4f);
		}

		// Seating changes the hierarchy, so the next PreStep recomposes the scene; a passenger without colliders changes no
		// input of the vehicle's body, which keeps its handle, its pose and its drive: a run that seats the passenger under the
		// buggy's seat and one that parents it under an unrelated marker at the same tick drive the buggy bit for bit alike.
		TEST_CASE("PhysicsSystem: seating a character under a vehicle keeps the vehicle's body and its drive")
		{
			struct Drive
			{
				PhysicsPose Pose{};
				glm::vec3 Velocity = glm::vec3(0.0f);
				float Speed = 0.0f;
			};
			const auto drive = [](bool seat)
			{
				Test::SceneTestFixture fixture;
				Scene& scene = fixture.GetScene();
				static_cast<void>(Test::AddGround(scene));
				Entity buggy = AddBuggy(scene, glm::vec3(0.0f, 1.0f, 30.0f));
				buggy.Patch<WheeledVehicleComponent>([](WheeledVehicleComponent& vehicle)
				{
					vehicle.Throttle = 0.6f;
				});
				static_cast<void>(scene.CreateEntity("Marker"));
				Entity passenger = scene.CreateEntity("Passenger");
				passenger.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(30.0f, 0.05f, -30.0f);
				});
				passenger.AddComponent<CharacterControllerComponent>(CharacterControllerComponent{});
				FixedActions sit([seat](PlaySession& session, uint64_t tick)
				{
					if (tick != 60)
						return;
					Scene& play = session.GetScene();
					Entity rider = play.FindEntityByPath("/Passenger");
					rider.RemoveComponent<CharacterControllerComponent>();
					REQUIRE(play.SetParent(rider, play.FindEntityByPath(seat ? "/Buggy/Seat" : "/Marker"), std::nullopt, false).has_value());
				});
				PlaySessionSpecification specification = Test::MakePhysicsSessionSpecification(fixture);
				specification.Observer = &sit;
				Result<Scope<PlaySession>> session = Test::StartPhysicsSession(fixture, specification);
				REQUIRE_MESSAGE(session.has_value(), session.error().ToString());
				Test::RunTicks(**session, 120);
				const UUID id = Test::GetEntityId((*session)->GetScene(), "/Buggy");
				const std::optional<PhysicsBodyReport> report = (*session)->GetPhysics().GetBodyInfo(id);
				REQUIRE(report.has_value());
				const std::optional<PhysicsVehicleReport> vehicle = (*session)->GetPhysics().GetVehicleInfo(id);
				REQUIRE(vehicle.has_value());
				CHECK(vehicle->Created);
				return Drive{ .Pose = report->Pose, .Velocity = report->LinearVelocity, .Speed = vehicle->Speed };
			};
			const Drive seated = drive(true);
			const Drive elsewhere = drive(false);
			CHECK(seated.Speed > 3.0f);
			CHECK(seated.Pose.Position == elsewhere.Pose.Position);
			CHECK(seated.Pose.Rotation == elsewhere.Pose.Rotation);
			CHECK(seated.Velocity == elsewhere.Velocity);
		}
	}

}
