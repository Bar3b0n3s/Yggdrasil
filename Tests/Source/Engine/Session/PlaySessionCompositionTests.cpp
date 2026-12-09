#include "TestsPCH.h"
#include "Engine/Session/PlaySession.h"

#include "Engine/Core/Profiler.h"
#include "Engine/Scene/Components/BoxColliderComponent.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/MeshRendererComponent.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Support/PhysicsTestScene.h"
#include "Support/ScriptTestFixture.h"

#include <doctest/doctest.h>
#include <glm/glm.hpp>

#include <cstddef>
#include <string_view>
#include <vector>

// M65 (Docs/Decisions/0087-m65-island-streaming.md decisions 3A and 3C; Skerries' S06, "Found, minor"): a script that turns
// an entity off and on, and writes physics fields and a name with the values they hold, every tick, composes nothing and
// rebuilds no index. The name is the Roadmap's M65 acceptance, verbatim.

namespace Engine {

	TEST_SUITE("Session")
	{
		TEST_CASE("PlaySession: a world whose scripts turn an entity off and on and write unchanged physics fields every tick composes physics and rebuilds the name index only at its start")
		{
			Test::ScriptTestFixture fixture;
			const AssetHandle script(0x650001);
			REQUIRE(fixture.AddScript(script, "Assets/Scripts/Toggler.luau", R"(
local Toggler = {}
function Toggler:OnFixedUpdate()
	-- Hide every prompt, show the nearest: the same one, off and on again within the tick.
	local prompt = Scene.FindByName("Prompt")
	prompt:SetActive(false)
	prompt:SetActive(true)
	-- Physics fields written with the values they hold, a field no composition reads, and the crate's own name.
	local crate = Scene.FindByName("Crate")
	local box = crate.BoxCollider
	box.HalfExtents = box.HalfExtents
	local body = crate.RigidBody
	body.Mass = body.Mass
	local renderer = crate.MeshRenderer
	renderer.CastShadows = renderer.CastShadows
	local walker = Scene.FindByName("Walker").CharacterController
	walker.Height = walker.Height
	walker.GravityFactor = walker.GravityFactor
	crate.Name = "Crate"
	-- A lookup after the writes, as the next tick's first one is.
	assert(Scene.FindByTag("Hud") ~= nil)
end
return Script.Define("Toggler", Toggler)
)"));
			Scene& scene = fixture.GetScene();
			static_cast<void>(Test::AddGround(scene));
			Entity crate = Test::AddBoxBody(scene, "Crate", glm::vec3(0.0f, 0.5f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic);
			crate.AddComponent<MeshRendererComponent>();
			Entity walker = scene.CreateEntity("Walker");
			walker.AddComponent<CharacterControllerComponent>();
			Entity hud = scene.CreateEntity("Hud");
			hud.AddTag("Hud");
			Entity prompt = scene.CreateEntity("Prompt", hud);
			static_cast<void>(Test::AddBoxBody(scene, "Sensor", glm::vec3(0.0f), glm::vec3(1.0f), std::nullopt, prompt));
			ScriptSlot slot{};
			slot.Script.SetHandle(script);
			scene.CreateEntity("Toggler").AddComponent<ScriptComponent>(ScriptComponent{ { slot } });

			PlaySessionSpecification specification{};
			specification.Registry = &fixture.GetTypes();
			specification.Assets = &fixture.GetAssetManager();
			specification.ScriptSchemas = fixture.GetSchemaSnapshot();
			specification.Seed = 65;
			auto created = PlaySession::CreateFromScene(specification, scene);
			REQUIRE(created);
			auto session = std::move(*created);
			session->SetExtractionEnabled(false);
			REQUIRE(session->GetScripts() != nullptr);

			// The start: the setup's composition, and the index built by the first tick's first lookup.
			session->Tick();
			const PhysicsCompositionStats start = session->GetPhysics().GetCompositionStats();
			CHECK(start.Compositions == 1);
			CHECK(session->GetScripts()->GetLookupStats().Rebuilds == 1);

			// Sixty more ticks: no composition, no rebuild, and no PhysicsSystem::Rebuild or RebuildSceneLookup zone.
			REQUIRE(Profiler::IsInitialized());
			const uint64_t since = Profiler::GetTimeNs();
			for (int tick = 0; tick < 60; ++tick)
				session->Tick();
			const std::vector<ProfileZone> zones = Profiler::CollectZones(since);
			const auto count = [&zones](std::string_view name)
			{
				return static_cast<size_t>(std::ranges::count_if(zones, [name](const ProfileZone& zone)
				{
					return zone.Name == name;
				}));
			};
			CHECK(count("PhysicsSystem::Rebuild") == 0);
			CHECK(count("ScriptEngine::RebuildSceneLookup") == 0);
			const PhysicsCompositionStats& after = session->GetPhysics().GetCompositionStats();
			CHECK(after.Compositions == start.Compositions);
			// The crate's and the walker's marks, each tick.
			CHECK(after.WritesIgnored >= start.WritesIgnored + 120);
			CHECK(after.LastIgnored.Entity == walker.GetUUID());
			CHECK(session->GetScripts()->GetLookupStats().Rebuilds == 1);
			CHECK(session->GetPhysics().GetBodyInfo(crate.GetUUID()).has_value());
			CHECK(session->GetScriptErrors().GetErrors().empty());
		}
	}

}
