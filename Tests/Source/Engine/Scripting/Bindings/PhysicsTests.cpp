#include "TestsPCH.h"
#include "Engine/Scripting/ScriptApiRegistry.h"

#include "Engine/Asset/HeightfieldData.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/ColliderSurfaceComponent.h"
#include "Engine/Scene/Components/TerrainColliderComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Session/PlaySession.h"
#include "Support/InMemoryAssetManager.h"
#include "Support/PhysicsTestScene.h"
#include "Support/ScriptTestFixture.h"
#include "Support/TerrainTestData.h"

#include <doctest/doctest.h>

#include <string>
#include <string_view>

namespace Engine {

	namespace {

		class PhysicsBindingFixture
		{
		public:
			explicit PhysicsBindingFixture(bool readOnly = false, RunModes mode = RunModes::Editor)
				: Script({ .Mode = mode, .TestMode = true, .ReadOnly = readOnly })
			{
				Test::AddBoxBody(Script.GetScene(), "Near", glm::vec3(0, 0, 0), glm::vec3(0.5f), BodyType::Static);
				Entity far = Test::AddBoxBody(Script.GetScene(), "Far", glm::vec3(0, 0, -4), glm::vec3(0.5f), BodyType::Static);
				// M36: a turned belt, its surface velocity along its own +X, so world -Z.
				far.Patch<TransformComponent>([](auto& transform)
				{
					transform.Rotation = glm::normalize(glm::quat(0.70710678f, 0.0f, 0.70710678f, 0.0f));
				});
				far.AddComponent<ColliderSurfaceComponent>(ColliderSurfaceComponent{ .Friction = 0.02f, .Restitution = 0.25f, .SurfaceVelocity = glm::vec3(2, 0, 0) });
				Test::AddBoxBody(Script.GetScene(), "Dynamic", glm::vec3(10, 0, 0), glm::vec3(0.5f), BodyType::Dynamic);
				Test::AddBoxBody(Script.GetScene(), "Kinematic", glm::vec3(20, 0, 0), glm::vec3(0.5f), BodyType::Kinematic);
				const auto character = Script.GetScene().CreateEntity("Character");
				character.Patch<TransformComponent>([](auto& transform)
				{
					transform.Translation = glm::vec3(30, 0, 0);
				});
				character.AddComponent<CharacterControllerComponent>();
			}
			~PhysicsBindingFixture()
			{
				Script.Stop();
				Script.Physics = nullptr;
			}
			Status Start()
			{
				ENGINE_TRY_ASSIGN(System, PhysicsSystem::Create({ .RuntimeScene = &Script.GetScene(), .Gravity = glm::vec3(0), .Assets = Script.GetAssets() }));
				Script.Physics = System.get();
				return Script.Start();
			}
			Test::ScriptTestFixture Script;
			Scope<PhysicsSystem> System{};
		};

	}

	static void CheckPhysicsBinding(Test::ScriptTestFixture& fixture, std::string_view source)
	{
		const auto result = fixture.Evaluate(source);
		if (!result)
			INFO(result.error().ToString());
		REQUIRE(result);
		CHECK(result->Value.Get() == true);
	}

	static void PhysicsQueryCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
	{
		PhysicsBindingFixture fixture(false, mode);
		REQUIRE(fixture.Start());
		CheckPhysicsBinding(fixture.Script, R"(
local near, far = Scene.FindByName("Near"), Scene.FindByName("Far")
local origin, direction = vector.create(0,0,3), vector.create(0,0,-10)
local mask = Physics.LayerMask("Default")
assert(mask ~= 0 and Physics.LayerMask() == 0)
local hit = Physics.Raycast(origin, direction, 10, mask)
assert(hit.Entity == near and hit.Body == near)
assert(math.abs(hit.Distance - 2.5) < 0.001)
assert(hit.Point == vector.create(0,0,0.5) and hit.Normal == vector.create(0,0,1))
local hits = Physics.RaycastAll(origin, direction, 10)
assert(#hits == 2 and hits[1].Entity == near and hits[2].Entity == far)
assert(hits[1].Distance < hits[2].Distance)
assert(Physics.Raycast(origin, direction, 10, 0) == nil)
assert(#Physics.RaycastAll(origin, direction, 10, 0) == 0)
assert(Physics.Raycast(origin, vector.create(0,1,0), 10) == nil)
local sphere = Physics.SphereCast(origin, 0.25, direction, 10)
assert(sphere and sphere.Entity == near and sphere.Body == near and sphere.Distance < hit.Distance)
local overlap = Physics.OverlapSphere(vector.zero, 0.6)
assert(#overlap == 1 and overlap[1] == near)
local box = Physics.OverlapBox(vector.create(0,0,-2), vector.create(1,1,3), Quat.New(0,0,0,2), mask)
assert(#box == 2 and box[1].ID < box[2].ID)
assert(#Physics.OverlapBox(vector.zero, vector.one, nil, 0) == 0)
-- M55: the capsule query (PhysicsBindings: Physics.OverlapCapsule ... covers the rest).
assert(#Physics.OverlapCapsule(vector.create(0,-0.5,0), 1.8, 0.3) == 1 and #Physics.OverlapCapsule(vector.zero, 1.8, 0.3, nil, 0) == 0)
local lo, hi = Physics.GetBodyBounds(near)
local clo, chi = Physics.GetColliderBounds(near)
assert(lo == vector.create(-0.5,-0.5,-0.5) and hi == vector.create(0.5,0.5,0.5))
assert(clo == lo and chi == hi)
local empty = Scene.CreateEntity("Empty")
assert(Physics.GetBodyBounds(empty) == nil and Physics.GetColliderBounds(empty) == nil)
local belt = Physics.GetSurface(far)
assert(belt and math.abs(belt.Friction - 0.02) < 1e-6 and belt.Restitution == 0.25)
assert(vector.magnitude(belt.SurfaceVelocity - vector.create(0,0,-2)) < 1e-5)
local stone = Physics.GetSurface(near)
assert(stone and stone.Friction == 0.5 and stone.Restitution == 0 and stone.SurfaceVelocity == vector.zero)
assert(Physics.GetSurface(empty) == nil and Physics.GetSurface(Scene.FindByName("Character")) == nil)
assert(Physics.GetSurface(nil) == nil)
-- M47 (Docs/Decisions/0065-m47-water.md decision 3): a scene without water samples none (Bindings/WaterTests.cpp covers the rest).
assert(Physics.SampleWater(vector.zero) == nil)
assert(Physics.GetGravity() == vector.zero)
Physics.SetGravity(vector.create(0,-2,0))
assert(Physics.GetGravity() == vector.create(0,-2,0))
return true
)");
		CHECK(fixture.System->GetGravity() == glm::vec3(0, -2, 0));
		const auto coverage = fixture.Script.GetApi().GetCoverage(mode);
		REQUIRE(coverage);
		for (const auto& member : coverage->Members)
			if (member.Owner == "Physics")
			{
				CAPTURE(member.Member);
				CHECK(member.Calls > 0);
			}
		snapshots.push_back(*coverage);
	}

	static void PhysicsBodyCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
	{
		PhysicsBindingFixture fixture(false, mode);
		REQUIRE(fixture.Start());
		CheckPhysicsBinding(fixture.Script, R"(
local dynamic = Scene.FindByName("Dynamic").RigidBody
dynamic:AddForce(vector.create(1,0,0))
dynamic:AddForceAtPosition(vector.create(0,1,0), vector.create(10,0,0))
dynamic:AddTorque(vector.create(0,0,1))
dynamic:AddImpulse(vector.create(1,0,0))
dynamic:AddAngularImpulse(vector.create(0,1,0))
dynamic:SetLinearVelocity(vector.create(1,2,3))
dynamic:SetAngularVelocity(vector.create(0,1,0))
assert(dynamic:GetLinearVelocity() == vector.create(1,2,3))
assert(dynamic:GetAngularVelocity() == vector.create(0,1,0))
assert(type(dynamic:IsSleeping()) == "boolean")
dynamic:WakeUp()
assert(not dynamic:IsSleeping())
dynamic:Teleport(vector.create(11,0,0), Quat.Identity())
assert(Scene.FindByName("Dynamic").Transform.WorldPosition == vector.create(11,0,0))
Scene.FindByName("Kinematic").RigidBody:MoveKinematic(vector.create(21,0,0), Quat.Identity())
local character = Scene.FindByName("Character").CharacterController
assert(type(character:IsGrounded()) == "boolean")
assert(typeof(character:GetGroundNormal()) == "vector" and typeof(character:GetVelocity()) == "vector")
assert(character:GetGroundCollider() == nil)
assert(Physics.GetSurface(character:GetGroundCollider()) == nil)
assert(character:GetGroundSurface() == nil)
assert(character:IsSqueezed() == false and character:GetSqueezingBody() == nil)
assert(character:GetRideBody() == nil)
character:Move(vector.create(1,0,0))
character:MoveFree(vector.create(0,1,0))
return true
)");
		const auto step = SimStep::FromTick(0, 1.0 / 60.0);
		fixture.System->PreStep(step);
		fixture.System->Step(step);
		fixture.System->PostStep(step);
		CHECK(fixture.System->GetDiagnostics().empty());
		const auto coverage = fixture.Script.GetApi().GetCoverage(mode);
		REQUIRE(coverage);
		for (const auto& member : coverage->Members)
			if ((member.Owner == "RigidBody" || member.Owner == "CharacterController") && member.Kind == ScriptApiMemberKind::Method)
			{
				CAPTURE(member.Owner);
				CAPTURE(member.Member);
				CHECK(member.Calls > 0);
			}
		snapshots.push_back(*coverage);
	}

	namespace Test {

		void RunPhysicsBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
		{
			PhysicsQueryCoverage(mode, snapshots);
			PhysicsBodyCoverage(mode, snapshots);
		}

	}

	TEST_SUITE("Scripting")
	{
		TEST_CASE("PhysicsBindings: real queries preserve hit identity ordering masks and bounds")
		{
			std::vector<ScriptApiCoverage> snapshots;
			PhysicsQueryCoverage(RunModes::Editor, snapshots);
		}

		TEST_CASE("PhysicsBindings: body and character proxies dispatch to the real systems")
		{
			std::vector<ScriptApiCoverage> snapshots;
			PhysicsBodyCoverage(RunModes::Editor, snapshots);
		}

		TEST_CASE("PhysicsBindings: malformed ranges and wrong motion types fail before mutation")
		{
			PhysicsBindingFixture fixture;
			REQUIRE(fixture.Start());
			CheckPhysicsBinding(fixture.Script, R"(
local zero, up = vector.zero, vector.create(0,1,0)
local dynamic = Scene.FindByName("Dynamic").RigidBody
local fixed = Scene.FindByName("Near").RigidBody
for _, fn in {
	function() Physics.Raycast(zero,zero,10) end,
	function() Physics.Raycast(zero,up,-1) end,
	function() Physics.Raycast(zero,up,10,-1) end,
	function() Physics.Raycast(zero,up,10,1.5) end,
	function() Physics.Raycast(vector.create(1e30,0,0),up,10) end,
	function() Physics.SphereCast(zero,-1,up,10) end,
	function() Physics.OverlapSphere(zero,0) end,
	function() Physics.OverlapBox(zero,vector.create(-1,1,1)) end,
	function() Physics.LayerMask("Missing") end,
	function() Physics.GetBodyBounds(Color.New(1,1,1)) end,
	function() Physics.SetGravity(vector.create(math.huge,0,0)) end,
	function() Physics.SetGravity(vector.create(1e30,0,0)) end,
	function() dynamic:AddForce(vector.create(1e30,0,0)) end,
	function() dynamic:SetLinearVelocity(vector.create(0/0,0,0)) end,
	function() dynamic:MoveKinematic(zero,Quat.Identity()) end,
	function() fixed:AddImpulse(up) end,
	function() fixed:SetAngularVelocity(up) end,
	function() dynamic:Teleport(vector.create(1e30,0,0)) end,
	function() Scene.FindByName("Character").CharacterController:Move(vector.create(1e30,0,0)) end,
	function() Scene.FindByName("Character").CharacterController:MoveFree(vector.create(1e30,0,0)) end,
} do
	local ok, message = pcall(fn)
	assert(not ok and type(message) == "string")
end
assert(dynamic:GetLinearVelocity() == zero and Physics.GetGravity() == zero)
return true
)");
			CHECK(fixture.Script.ExternalMutations.empty());
			CHECK(fixture.System->GetDiagnostics().empty());
		}

		// M48 (Docs/Decisions/0066-m48-characters-off-the-ground-and-on-light-bodies.md decision 3): MoveFree shares Move's
		// check, and its velocity reaches the next update with the Free mode.
		TEST_CASE("PhysicsBindings: CharacterController:MoveFree reaches the next update as a free move and refuses what Move refuses")
		{
			PhysicsBindingFixture fixture;
			REQUIRE(fixture.Start());
			CheckPhysicsBinding(fixture.Script, R"(
local character = Scene.FindByName("Character").CharacterController
for _, value in { vector.create(1e30,0,0), vector.create(0,501,0), vector.create(0/0,0,0), vector.create(0,0,-math.huge), "fast", 42, Color.New(1,1,1) } do
	local moved, moveError = pcall(function() character:Move(value :: any) end)
	local freed, freeError = pcall(function() character:MoveFree(value :: any) end)
	assert(not moved and not freed and type(moveError) == "string" and type(freeError) == "string")
end
assert(not pcall(function() (character :: any):MoveFree() end))
return true
)");
			CHECK(fixture.Script.ExternalMutations.empty());
			const UUID character = fixture.Script.GetScene().FindEntityByPath("/Character").GetUUID();
			const auto step = [&fixture](uint64_t tick)
			{
				const auto simStep = SimStep::FromTick(tick, 1.0 / 60.0);
				fixture.System->PreStep(simStep);
				fixture.System->Step(simStep);
				fixture.System->PostStep(simStep);
			};
			// Nothing reached the update: it walks, with no gravity in the fixture's world.
			step(0);
			Result<PhysicsCharacterState> state = fixture.System->GetCharacterState(character);
			REQUIRE(state.has_value());
			CHECK(state->LastMove == CharacterMoveMode::Walk);
			CHECK(state->Velocity == glm::vec3(0.0f));

			CheckPhysicsBinding(fixture.Script, R"(
Scene.FindByName("Character").CharacterController:MoveFree(vector.create(0,2,1))
return true
)");
			step(1);
			state = fixture.System->GetCharacterState(character);
			REQUIRE(state.has_value());
			CHECK(state->LastMove == CharacterMoveMode::Free);
			CHECK(state->Velocity == glm::vec3(0.0f, 2.0f, 1.0f));
			CHECK(fixture.System->GetDiagnostics().empty());
		}

		TEST_CASE("PhysicsBindings: read-only evaluation allows queries and blocks every host write")
		{
			PhysicsBindingFixture fixture(true);
			REQUIRE(fixture.Start());
			CheckPhysicsBinding(fixture.Script, R"(
assert(Physics.Raycast(vector.create(0,0,3),vector.create(0,0,-1),10))
local body = Scene.FindByName("Dynamic").RigidBody
for _, fn in {
	function() Physics.SetGravity(vector.zero) end,
	function() body:AddForce(vector.one) end,
	function() body:AddForceAtPosition(vector.one,vector.zero) end,
	function() body:AddTorque(vector.one) end,
	function() body:AddImpulse(vector.one) end,
	function() body:AddAngularImpulse(vector.one) end,
	function() body:SetLinearVelocity(vector.one) end,
	function() body:SetAngularVelocity(vector.one) end,
	function() body:Teleport(vector.zero) end,
	function() body:WakeUp() end,
	function() Scene.FindByName("Kinematic").RigidBody:MoveKinematic(vector.zero,Quat.Identity()) end,
	function() Scene.FindByName("Character").CharacterController:Move(vector.one) end,
	function() Scene.FindByName("Character").CharacterController:MoveFree(vector.one) end,
} do assert(not pcall(fn)) end
assert(body:GetLinearVelocity() == vector.zero)
return true
)");
			CHECK(fixture.Script.ExternalMutations.empty());
			CHECK(fixture.System->GetGravity() == glm::vec3(0));
		}

		// M55 (Docs/Decisions/0075-m55-riding-and-seating.md decision 3D): the capsule query and the ridden body, over a world
		// with gravity, the character standing with RideGround on the fixture's Kinematic box (at rest: a ride moves it by
		// nothing, and still names the body).
		TEST_CASE("PhysicsBindings: Physics.OverlapCapsule and CharacterController:GetRideBody reach the real systems")
		{
			PhysicsBindingFixture fixture;
			Entity character = fixture.Script.GetScene().FindEntityByPath("/Character");
			character.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(20.0f, 0.55f, 0.0f);
			});
			character.Patch<CharacterControllerComponent>([](CharacterControllerComponent& controller)
			{
				controller.RideGround = true;
			});
			Result<Scope<PhysicsSystem>> system = PhysicsSystem::Create(
				{ .RuntimeScene = &fixture.Script.GetScene(), .Gravity = glm::vec3(0.0f, -9.81f, 0.0f), .Assets = fixture.Script.GetAssets() });
			REQUIRE_MESSAGE(system.has_value(), system.error().ToString());
			fixture.System = std::move(*system);
			fixture.Script.Physics = fixture.System.get();
			REQUIRE(fixture.Script.Start());
			const auto step = [&fixture](uint64_t tick)
			{
				const auto simStep = SimStep::FromTick(tick, 1.0 / 60.0);
				fixture.System->PreStep(simStep);
				fixture.System->Step(simStep);
				fixture.System->PostStep(simStep);
			};
			// A new character is not grounded in its first update: no ride yet.
			step(0);
			CheckPhysicsBinding(fixture.Script, R"(
assert(Scene.FindByName("Character").CharacterController:GetRideBody() == nil)
return true
)");
			for (uint64_t tick = 1; tick < 30; ++tick)
				step(tick);
			CheckPhysicsBinding(fixture.Script, R"(
local near = Scene.FindByName("Near")
assert(Scene.FindByName("Character").CharacterController:GetRideBody() == Scene.FindByName("Kinematic"))
local standing = Physics.OverlapCapsule(vector.create(0,-0.5,0), 1.8, 0.3)
assert(#standing == 1 and standing[1] == near)
assert(#Physics.OverlapCapsule(vector.create(0,-0.5,0), 1.8, 0.3, nil, 0) == 0)
-- From (0, 0, -2): standing it meets nothing; laid along +Z (a quarter turn about X) it reaches Near.
assert(#Physics.OverlapCapsule(vector.create(0,0,-2), 1.8, 0.3) == 0)
local lying = Physics.OverlapCapsule(vector.create(0,0,-2), 1.8, 0.3, Quat.AngleAxis(90, vector.create(1,0,0)), Physics.LayerMask("Default"))
assert(#lying == 1 and lying[1] == near)
assert(not pcall(function() Physics.OverlapCapsule(vector.zero, 0.6, 0.3) end))
assert(not pcall(function() Physics.OverlapCapsule(vector.zero, 1.8, -0.3) end))
assert(not pcall(function() Physics.OverlapCapsule(vector.create(0/0,0,0), 1.8, 0.3) end))
assert(not pcall(function() (Physics :: any).OverlapCapsule(vector.zero, "tall", 0.3) end))
return true
)");
			CHECK(fixture.Script.ExternalMutations.empty());
		}

		// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decisions 3H and 3I; the W54.1 review's findings 1 and 2): on a
		// 32 m island of a sand layer (friction 0.1) and a rock layer (1.0, restitution 0.25) for z < 24 and an unnamed layer
		// beyond, a script reads a cell's SurfaceInfo, its Layer 1-based and its Name, through Physics.GetSurface's point and a
		// character's GetGroundSurface; a layer the script names in play reaches the character's ground at the next step.
		TEST_CASE("PhysicsBindings: a terrain cell's layer surface reads through GetSurface's point and a character's ground, a layer named in play included")
		{
			constexpr AssetHandle FieldHandle{ 0x5e54000000000011ull };
			constexpr AssetHandle SplatHandle{ 0x5e54000000000012ull };
			Test::ScriptTestFixture script({ .TestMode = true });
			Scene& scene = script.GetScene();
			script.GetAssetManager().Publish(FieldHandle, CreateRef<HeightfieldData>(MakeFlatHeightfield(17)), "Assets/Terrain/Island.heightfield");
			script.GetAssetManager().Publish(SplatHandle, Test::MakeSplatTexture(16, 16, [](uint32_t x, uint32_t y)
			{
				if (y >= 12)
					return Test::SplatTexel{ 0, 0, 255, 0 };
				return x < 8 ? Test::SplatTexel{ 255, 0, 0, 0 } : Test::SplatTexel{ 0, 255, 0, 0 };
			}),
				"Assets/Terrain/Island.splat.png");
			Entity island = scene.CreateEntity("Island");
			TerrainComponent terrain;
			terrain.Heightfield.SetHandle(FieldHandle);
			terrain.SplatMap.SetHandle(SplatHandle);
			terrain.Size = glm::vec2(32.0f);
			terrain.HeightScale = 4.0f;
			terrain.Layers.resize(3);
			terrain.Layers[0].Surface = "sand";
			terrain.Layers[0].Friction = 0.1f;
			terrain.Layers[1].Surface = "rock";
			terrain.Layers[1].Friction = 1.0f;
			terrain.Layers[1].Restitution = 0.25f;
			island.AddComponent<TerrainComponent>(terrain);
			island.AddComponent<TerrainColliderComponent>(TerrainColliderComponent{ .Friction = 0.5f });
			for (const auto& [name, position] : { std::pair{ "Climber", glm::vec3(22.0f, 0.05f, 6.0f) }, std::pair{ "Wanderer", glm::vec3(6.0f, 0.05f, 28.0f) } })
			{
				Entity character = scene.CreateEntity(name);
				character.Patch<TransformComponent>([&position](TransformComponent& transform)
				{
					transform.Translation = position;
				});
				character.AddComponent<CharacterControllerComponent>();
			}
			Result<Scope<PhysicsSystem>> system = PhysicsSystem::Create({ .RuntimeScene = &scene, .Gravity = glm::vec3(0.0f, -9.81f, 0.0f), .Assets = script.GetAssets() });
			REQUIRE_MESSAGE(system.has_value(), system.error().ToString());
			script.Physics = system->get();
			REQUIRE(script.Start());
			uint64_t tick = 0;
			const auto step = [&system, &tick](uint64_t ticks)
			{
				for (uint64_t index = 0; index < ticks; ++index)
				{
					const SimStep simStep = SimStep::FromTick(tick++, 1.0 / 60.0);
					(*system)->PreStep(simStep);
					(*system)->Step(simStep);
					(*system)->PostStep(simStep);
				}
			};
			step(30);
			CheckPhysicsBinding(script, R"(
local island = Scene.FindByName("Island")
local rock = Physics.GetSurface(island, vector.create(22, 0, 4))
assert(rock ~= nil and rock.Layer == 2 and rock.Name == "rock" and rock.Friction == 1 and rock.Restitution == 0.25, "the rock cell")
local sand = Physics.GetSurface(island, vector.create(6, 3, 4))
assert(sand ~= nil and sand.Layer == 1 and sand.Name == "sand" and math.abs(sand.Friction - 0.1) < 1e-6, "the sand cell")
local plain = Physics.GetSurface(island, vector.create(6, 0, 28))
assert(plain ~= nil and plain.Layer == 3 and plain.Name == nil and plain.Friction == 0.5, "the unnamed layer's cell")
assert(Physics.GetSurface(island, vector.create(40, 0, 4)) == nil, "off the terrain")
local collider = Physics.GetSurface(island)
assert(collider ~= nil and collider.Layer == nil and collider.Name == nil and collider.Friction == 0.5, "the collider without a point")
local climber = Scene.FindByName("Climber").CharacterController:GetGroundSurface()
assert(climber ~= nil and climber.Layer == 2 and climber.Name == "rock" and climber.Friction == 1, "the climber stands on the rock")
local wanderer = Scene.FindByName("Wanderer").CharacterController:GetGroundSurface()
assert(wanderer ~= nil and wanderer.Layer == 3 and wanderer.Name == nil and wanderer.Friction == 0.5, "the wanderer on the unnamed layer")
-- The script names the third layer in play.
local layers = island.Terrain.Layers
layers[3].Surface = "moss"
layers[3].Friction = 0.25
island.Terrain.Layers = layers
return true
)");
			step(2);
			CheckPhysicsBinding(script, R"(
local wanderer = Scene.FindByName("Wanderer").CharacterController:GetGroundSurface()
assert(wanderer ~= nil and wanderer.Layer == 3 and wanderer.Name == "moss" and wanderer.Friction == 0.25, "the named layer reaches the ground")
local moss = Physics.GetSurface(Scene.FindByName("Island"), vector.create(6, 0, 28))
assert(moss ~= nil and moss.Layer == 3 and moss.Name == "moss", "and the point")
return true
)");
			CHECK((*system)->GetDiagnostics().empty());
			script.Stop();
			script.Physics = nullptr;
		}

		// M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision 3D; S13's first finding, the seating recipe's stand): a
		// behaviour that adds a CharacterController in OnFixedUpdate asks it at once, before the tick's PreStep makes its
		// character. Before M62 IsGrounded, GetGroundNormal and Move raised "has no character"; now the controller answers as a
		// character in the air and the character's first update, in the same tick, takes the move.
		TEST_CASE("PhysicsBindings: a CharacterController added in OnFixedUpdate reads IsGrounded false and takes Move in the same callback instead of raising")
		{
			constexpr std::string_view MountSource = R"(
local Mount = {}
function Mount:OnFixedUpdate()
	if Time.GetTick() ~= 3 then
		return
	end
	self.Entity:AddComponent("CharacterController")
	local controller = self.Entity.CharacterController
	assert(controller:IsGrounded() == false, "in the air")
	assert(controller:GetGroundNormal() == vector.create(0, 1, 0), "the up normal")
	assert(controller:GetVelocity() == vector.zero, "no velocity")
	assert(controller:GetGroundCollider() == nil and controller:GetRideBody() == nil, "no ground, no ride")
	assert(not controller:IsSqueezed(), "not squeezed")
	controller:Move(vector.create(2, 0, 0))
end
return Script.Define("Mount", Mount)
)";
			Test::ScriptTestFixture fixture;
			const AssetHandle mount(0x620d0001);
			REQUIRE(fixture.AddScript(mount, "Assets/Scripts/Mount.luau", std::string(MountSource)));
			Scene& scene = fixture.GetScene();
			static_cast<void>(Test::AddGround(scene));
			Entity rider = scene.CreateEntity("Rider");
			rider.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f, 0.05f, 0.0f);
			});
			ScriptSlot slot{};
			slot.Script.SetHandle(mount);
			rider.AddComponent<ScriptComponent>(ScriptComponent{ { slot } });
			PlaySessionSpecification specification{};
			specification.Registry = &fixture.GetTypes();
			specification.Assets = &fixture.GetAssetManager();
			specification.ScriptSchemas = fixture.GetSchemaSnapshot();
			specification.Seed = 62;
			Result<Scope<PlaySession>> session = PlaySession::CreateFromScene(specification, scene);
			REQUIRE_MESSAGE(session.has_value(), session.error().ToString());
			Test::RunTicks(**session, 4);
			const auto& errors = (*session)->GetScriptErrors().GetErrors();
			CHECK_MESSAGE(errors.empty(), (errors.empty() ? std::string() : errors.front().Message));
			const Result<PhysicsCharacterState> state = (*session)->GetPhysics().GetCharacterState(Test::GetEntityId((*session)->GetScene(), "/Rider"));
			REQUIRE_MESSAGE(state.has_value(), state.error().ToString());
			CHECK(state->Velocity.x == doctest::Approx(2.0f));
		}
	}

}
