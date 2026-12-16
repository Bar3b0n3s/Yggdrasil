#include "TestsPCH.h"

#include "Engine/Scripting/ScriptEngine.h"

#include "Engine/Scene/Components/DecalSetComponent.h"
#include "Engine/Scene/Components/DecalSetStateComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Components/TrailComponent.h"
#include "Engine/Scene/Components/TrailStateComponent.h"
#include "Engine/Scene/DecalSets.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/ParticleSystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TrailSystem.h"
#include "Engine/Scripting/ScriptApiRegistry.h"
#include "Support/ScriptTestFixture.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The decal-set and trail script surface (M59, Docs/Decisions/0080-m59-decals-and-trails.md decision 3I): DecalSet:Place,
// Clear and GetCount on the set's runtime ring, Trail:Clear and GetPointCount on the trail's runtime points, and
// Test.GetDecalSetDigest and Test.GetTrailDigest, the hashes a suite compares across runs. GetPointCount is refused on the
// fixed step, as ParticleEmitter:GetParticleCount is.

namespace Engine {

	namespace {

		void CheckDecalScript(Test::ScriptTestFixture& fixture, std::string_view source)
		{
			const Result<ScriptEvaluation> result = fixture.Evaluate(source);
			REQUIRE_MESSAGE(result.has_value(), (result ? std::string() : result.error().ToString()));
			CHECK(result->Value.Get() == Json(true));
		}

		// The acceptance cases' work in `mode`, whose API coverage it adds to `snapshots` ("ScriptApi: every registered function,
		// method, property, operator and constructor has a test").
		void DecalsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
		{
			Test::ScriptTestFixture fixture({ .Mode = mode, .TestMode = true });
			Scene& scene = fixture.GetScene();
			Entity tracks = scene.CreateEntity("Tracks");
			tracks.AddComponent<DecalSetComponent>(DecalSetComponent{ .Capacity = 3, .Size = glm::vec3(0.25f, 0.5f, 0.75f), .Lifetime = 1.0f });
			Entity wake = scene.CreateEntity("Wake");
			wake.AddComponent<TrailComponent>(TrailComponent{ .Interval = 0.0f });
			wake.AddComponent<WorldTransformComponent>(
				WorldTransformComponent{ .Matrix = glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 0.0f, 0.0f)), .Translation = glm::dvec3(1.0, 0.0, 0.0) });
			static_cast<void>(scene.CreateEntity("Plain"));
			REQUIRE(fixture.Start());
			const uint64_t revision = scene.GetRevision();
			// The world's time: tick 30 of 1/60 s.
			fixture.Frame.Tick = 30;
			fixture.Frame.Phase = InputPhase::Frame;

			// Place: ascending serials from 1, the set's Size and opacity 1 by default; past Capacity the oldest recycles; bad
			// inputs raise and place nothing.
			CheckDecalScript(fixture, R"(
local entity = Scene.FindByName("Tracks")
local tracks = entity.DecalSet
assert(tracks:GetCount() == 0)
assert(Test.GetDecalSetDigest(entity) == nil)
assert(Test.GetDecalSetDigest(Scene.FindByName("Plain")) == nil)
assert(tracks:Place(vector.create(1, 0, 0)) == 1)
assert(tracks:Place(vector.create(2, 0, 0), Quat.FromEuler(0, 90, 0)) == 2)
assert(tracks:Place(vector.create(3, 0, 0), nil, vector.create(1, 1, 1), 0.5) == 3)
assert(tracks:Place(vector.create(4, 0, 0)) == 4)
for _, bad in {function() tracks:Place(vector.create(0/0, 0, 0)) end, function() tracks:Place(vector.zero, nil, vector.create(0, 1, 1)) end,
	function() tracks:Place(vector.zero, nil, nil, 2) end, function() tracks:Place(vector.zero, nil, nil, -1) end} do
	assert(not pcall(bad))
end
assert(tracks:GetCount() == 3)
assert(Test.GetDecalSetDigest(entity) ~= nil)
return true
)");
			REQUIRE(tracks.HasComponent<DecalSetStateComponent>());
			const DecalSetStateComponent& ring = tracks.GetComponent<DecalSetStateComponent>();
			CHECK(ring.LastSerial == 4);
			CHECK(ring.Ring.size() == 3);
			std::vector<DecalPlacement> held;
			ForEachDecalPlacement(ring, 3, [&held](const DecalPlacement& placement, uint32_t /*rank*/)
			{
				held.push_back(placement);
			});
			REQUIRE(held.size() == 3);
			CHECK(held[0].Serial == 2);
			CHECK(held[1].Size == glm::vec3(1.0f));
			CHECK(held[1].Opacity == 0.5f);
			CHECK(held[2].Size == glm::vec3(0.25f, 0.5f, 0.75f));
			CHECK(held[2].Time == 0.5);
			const std::optional<uint64_t> digest = FindDecalSetDigest(tracks);
			REQUIRE(digest.has_value());
			// Presentation only: no simulated state changed, so neither the revision nor an external mutation is reported.
			CHECK(scene.GetRevision() == revision);
			CHECK(fixture.ExternalMutations.empty());

			// The count is live at the world's time (Lifetime 1 s): at tick 120 (2 s) none is alive. Clear empties the ring.
			fixture.Frame.Tick = 120;
			CheckDecalScript(fixture, std::format(R"(
local entity = Scene.FindByName("Tracks")
assert(Test.GetDecalSetDigest(entity) == "{:016x}")
assert(entity.DecalSet:GetCount() == 0)
entity.DecalSet:Clear()
assert(entity.DecalSet:Place(vector.zero) == 5)
assert(entity.DecalSet:GetCount() == 1)
entity.DecalSet:Clear()
assert(entity.DecalSet:GetCount() == 0)
return true
)",
										  *digest));

			// The trail: no state before its first phase; the phase records, the count and digest read it, Clear drops it.
			CheckDecalScript(fixture, R"(
local entity = Scene.FindByName("Wake")
assert(entity.Trail:GetPointCount() == 0)
assert(Test.GetTrailDigest(entity) == nil)
assert(Test.GetTrailDigest(Scene.FindByName("Plain")) == nil)
return true
)");
			ParticleSystem system(1.0f / 60.0f);
			system.Step(scene, 120);
			const std::optional<uint64_t> trail = FindTrailDigest(wake);
			REQUIRE(trail.has_value());
			CheckDecalScript(fixture, std::format(R"(
local entity = Scene.FindByName("Wake")
assert(entity.Trail:GetPointCount() == 1)
assert(Test.GetTrailDigest(entity) == "{:016x}")
entity.Trail:Clear()
assert(entity.Trail:GetPointCount() == 0)
return true
)",
										  *trail));
			CHECK(fixture.Errors.empty());
			const auto coverage = fixture.GetApi().GetCoverage(mode);
			REQUIRE(coverage);
			snapshots.push_back(*coverage);
		}

	}

	namespace Test {

		void RunDecalsBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
		{
			DecalsCoverage(mode, snapshots);
		}

	}

	TEST_SUITE("Scripting")
	{
		TEST_CASE("DecalBindings: DecalSet:Place returns ascending serials, and Clear and GetCount reach the set's ring")
		{
			std::vector<ScriptApiCoverage> snapshots;
			DecalsCoverage(RunModes::Editor, snapshots);

			// A read-only evaluation (an edit scene's) refuses Place and Clear, so edit scenes never hold a ring; it reads the count.
			Test::ScriptTestFixture fixture({ .ReadOnly = true });
			Entity tracks = fixture.GetScene().CreateEntity("Tracks");
			tracks.AddComponent<DecalSetComponent>();
			Entity wake = fixture.GetScene().CreateEntity("Wake");
			wake.AddComponent<TrailComponent>();
			REQUIRE(fixture.Start());
			CheckDecalScript(fixture, R"(
local tracks = Scene.FindByName("Tracks").DecalSet
assert(not pcall(function() tracks:Place(vector.zero) end))
assert(not pcall(function() tracks:Clear() end))
assert(not pcall(function() Scene.FindByName("Wake").Trail:Clear() end))
assert(tracks:GetCount() == 0)
assert(not pcall(function() tracks.Place(Scene.FindByName("Wake").Trail, vector.zero) end))
return true
)");
			CHECK_FALSE(tracks.HasComponent<DecalSetStateComponent>());
		}

		// As ParticleEmitter:GetParticleCount (W26.1's review): the Particles phase records the points in the frame phase, so the
		// count read on the fixed step would depend on frame pacing. It raises in OnFixedUpdate and reads in OnUpdate.
		TEST_CASE("TrailBindings: Trail:GetPointCount raises in a fixed-step callback, and Clear drops the points")
		{
			Test::ScriptTestFixture fixture({ .TestMode = true });
			const AssetHandle reader(0x590001);
			REQUIRE(fixture.AddScript(reader, "Assets/Scripts/Reader.luau", R"(local T = {}
local function Read(self, phase)
	local ok, result = pcall(function() return self.Entity.Trail:GetPointCount() end)
	if ok then
		table.insert(self.Reads, phase .. ":" .. tostring(result))
	elseif string.find(tostring(result), "OnUpdate", 1, true) then
		table.insert(self.Reads, phase .. ":refused")
	else
		table.insert(self.Reads, phase .. ":" .. tostring(result))
	end
end
function T:OnStart() self.Reads = {} end
function T:OnFixedUpdate() Read(self, "fixed") end
function T:OnUpdate()
	Read(self, "update")
	self.Entity.Trail:Clear()
	Read(self, "cleared")
end
return Script.Define("Reader", T))"));
			Scene& scene = fixture.GetScene();
			Entity wake = scene.CreateEntity("Wake");
			wake.AddComponent<TrailComponent>(TrailComponent{ .Interval = 0.0f });
			ScriptSlot slot{};
			slot.Script.SetHandle(reader);
			wake.AddComponent<ScriptComponent>(ScriptComponent{ { slot } });
			REQUIRE(fixture.Start());
			ParticleSystem system(1.0f / 60.0f);
			system.Step(scene, 1);
			REQUIRE(CountTrailPoints(wake) == 1);

			ScriptEngine& engine = *fixture.GetEngine();
			fixture.Frame.Phase = InputPhase::Step;
			fixture.Frame.Tick = 1;
			engine.FixedUpdate();
			fixture.Frame.Phase = InputPhase::Frame;
			engine.Update();
			const Result<ScriptEvaluation> reads = fixture.Evaluate("return self.Reads", wake.GetUUID());
			REQUIRE_MESSAGE(reads.has_value(), (reads ? std::string() : reads.error().ToString()));
			CHECK(reads->Value.Get() == Json::array({ "fixed:refused", "update:1", "cleared:0" }));
			CHECK(CountTrailPoints(wake) == 0);
			REQUIRE(wake.HasComponent<TrailStateComponent>());
			CHECK(wake.GetComponent<TrailStateComponent>().LastTick == std::optional<uint64_t>(1));
			CHECK(fixture.Errors.empty());
		}
	}

}
