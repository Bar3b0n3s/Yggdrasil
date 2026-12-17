#include "TestsPCH.h"
#include "Engine/Scripting/ScriptApiRegistry.h"

#include "EditorCore/Scripting/ScriptTypeChecker.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scripting/LuaHelpers.h"
#include "Engine/Scripting/RegisterBindings.h"
#include "Support/DeathTest.h"
#include "Support/SceneTestFixture.h"
#include "Support/ScriptTestFixture.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <format>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace Engine {

	namespace Test {

		void RunEntityBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunScriptBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunComponentsBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunSpritesBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunAnimationBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunReflectedFieldCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunPhysicsBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunPhysics2DBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunAudioBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunMathBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunQuatBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunColorBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunSceneBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunInputBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunTimeBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunAssetsBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunTaskBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunRandomBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunDebugBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunLogBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunApplicationBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunTestBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunBehaviourCallbacksCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunLocBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunUiBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunParticlesBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunTerrainBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunSaveDataBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		void RunNavigationBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		// M37 (Docs/Decisions/0054-m37-joints.md decision 8): the joint proxies' methods (Bindings/JointsTests.cpp).
		void RunJointsBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		// M44 (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3): the vehicle proxies' methods (Bindings/VehiclesTests.cpp).
		void RunVehiclesBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3J): the Wind proxy's Sample method
		// (ScriptWindTests.cpp).
		void RunWindBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		// M47 (Docs/Decisions/0065-m47-water.md decision 3): the Water proxy's methods and Physics.SampleWater
		// (Bindings/WaterTests.cpp).
		void RunWaterBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		// M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3E): SubScene:Load and :Unload and their callbacks
		// (Session/PlaySessionSubScenesTests.cpp).
		void RunSubSceneCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3A): the Photos module and the UiRawImage presentation methods
		// (Session/PhotoAlbumTests.cpp).
		void RunPhotosBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3I): the DecalSet and Trail proxies' methods and the two Test
		// digests (Bindings/DecalsTests.cpp).
		void RunDecalsBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);
		// M70 (Docs/Decisions/0094-m70-ropes.md decision 3I): the Rope proxy's methods (Bindings/RopesTests.cpp).
		void RunRopesBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots);

	}

	namespace {

		enum class RegistryProbeState : uint8_t
		{
			On,
			Off
		};

	}

	static std::vector<std::string> MissingApiCoverage(const ScriptApiCoverage& required, const std::vector<ScriptApiCoverage>& snapshots)
	{
		std::vector<std::string> missing;
		for (const auto& target : required.Members)
		{
			uint64_t calls = 0, reads = 0, writes = 0;
			std::vector<uint64_t> enums(target.EnumValues.size(), 0);
			for (const auto& snapshot : snapshots)
			{
				if (snapshot.Mode != required.Mode)
					continue;
				for (const auto& observed : snapshot.Members)
				{
					if (observed.Owner != target.Owner || observed.Member != target.Member || observed.Kind != target.Kind)
						continue;
					calls += observed.Calls;
					reads += observed.Reads;
					writes += observed.Writes;
					for (size_t i = 0; i < target.EnumValues.size(); ++i)
						for (const auto& value : observed.EnumValues)
							if (value.ArgumentIndex == target.EnumValues[i].ArgumentIndex && value.EnumName == target.EnumValues[i].EnumName && value.ValueName == target.EnumValues[i].ValueName)
								enums[i] += value.Count;
				}
			}
			const std::string name = target.Owner + "." + target.Member;
			if (!target.RequiresRead && !target.RequiresWrite && calls == 0)
				missing.push_back(name + " call");
			if (target.RequiresRead && reads == 0)
				missing.push_back(name + " read");
			if (target.RequiresWrite && writes == 0)
				missing.push_back(name + " write");
			for (size_t i = 0; i < target.EnumValues.size(); ++i)
				if (enums[i] == 0)
					missing.push_back(std::format("{} argument {} {}.{}", name, target.EnumValues[i].ArgumentIndex, target.EnumValues[i].EnumName, target.EnumValues[i].ValueName));
		}
		return missing;
	}

	static int RegistryProbe(ScriptCall& call)
	{
		Lua::Push(call, int32_t(7));
		return 1;
	}
	static int RegistryRejectedProbe(ScriptCall& /*call*/)
	{
		FAIL("dispatch entered a rejected native callback");
		return 0;
	}
	static int RegistryEnumProbe(ScriptCall& call)
	{
		Lua::Push(call, static_cast<int32_t>(Lua::CheckEnum(call, 1, "ProbeChoice")));
		return 1;
	}
	static void CheckRegistryScript(Test::ScriptTestFixture& fixture, std::string_view source)
	{
		const auto result = fixture.Evaluate(source);
		if (!result)
			INFO(result.error().ToString());
		REQUIRE(result);
		CHECK(result->Value.Get() == true);
	}

	ENGINE_DEATH_TEST("Scripting/DuplicateApiMember")
	{
		ScriptApiRegistry api;
		api.Module("Probe", "Probe module.").Function("Read", RegistryProbe, "() -> number", "Read.", { .Mutates = false }).Function("Read", RegistryProbe, "() -> number", "Read.", { .Mutates = false });
	}
	ENGINE_DEATH_TEST("Scripting/ShortcutCollision")
	{
		Test::SceneTestFixture fixture;
		ScriptApiRegistry api;
		api.Type("Entity", "Entity.").Property("Transform", RegistryProbe, nullptr, "number", "Colliding shortcut.");
		static_cast<void>(api.Freeze(fixture.GetRegistry()));
	}

	TEST_SUITE("Scripting")
	{
		TEST_CASE("ScriptApi: every registered function, method, property, operator and constructor has a test")
		{
			// These are assertion-bearing test programs, independent of the production registration graph. They create
			// fresh fixtures and return ONLY real dispatcher observations. No declared member-name list grants coverage,
			// no earlier doctest case needs to run, and adding an API immediately adds an unobserved requirement.
			constexpr std::array Scenarios{
				&Test::RunEntityBindingsCoverage,
				&Test::RunScriptBindingsCoverage,
				&Test::RunComponentsBindingsCoverage,
				&Test::RunSpritesBindingsCoverage,
				&Test::RunAnimationBindingsCoverage,
				&Test::RunReflectedFieldCoverage,
				&Test::RunPhysicsBindingsCoverage,
				&Test::RunPhysics2DBindingsCoverage,
				&Test::RunAudioBindingsCoverage,
				&Test::RunMathBindingsCoverage,
				&Test::RunQuatBindingsCoverage,
				&Test::RunColorBindingsCoverage,
				&Test::RunSceneBindingsCoverage,
				&Test::RunInputBindingsCoverage,
				&Test::RunTimeBindingsCoverage,
				&Test::RunAssetsBindingsCoverage,
				&Test::RunTaskBindingsCoverage,
				&Test::RunRandomBindingsCoverage,
				&Test::RunDebugBindingsCoverage,
				&Test::RunLogBindingsCoverage,
				&Test::RunApplicationBindingsCoverage,
				&Test::RunTestBindingsCoverage,
				&Test::RunBehaviourCallbacksCoverage,
				&Test::RunLocBindingsCoverage,
				&Test::RunUiBindingsCoverage,
				&Test::RunParticlesBindingsCoverage,
				&Test::RunTerrainBindingsCoverage,
				&Test::RunSaveDataBindingsCoverage,
				&Test::RunNavigationBindingsCoverage,
				&Test::RunJointsBindingsCoverage,
				&Test::RunVehiclesBindingsCoverage,
				&Test::RunWindBindingsCoverage,
				&Test::RunWaterBindingsCoverage,
				&Test::RunSubSceneCoverage,
				&Test::RunPhotosBindingsCoverage,
				&Test::RunDecalsBindingsCoverage,
				&Test::RunRopesBindingsCoverage
			};
			Test::ScriptTestFixture catalog;
			REQUIRE(catalog.Start());
			for (const auto mode : { RunModes::Editor, RunModes::Release, RunModes::Dist })
			{
				const std::string modeName = mode == RunModes::Editor ? "Editor" : mode == RunModes::Release ? "Release"
																											 : "Dist";
				CAPTURE(modeName);
				std::vector<ScriptApiCoverage> snapshots;
				for (const auto scenario : Scenarios)
					scenario(mode, snapshots);
				REQUIRE_FALSE(snapshots.empty());
				for (const auto& snapshot : snapshots)
					REQUIRE(snapshot.Mode == mode);
				const auto required = catalog.GetApi().GetCoverage(mode);
				REQUIRE(required);
				const auto missing = MissingApiCoverage(*required, snapshots);
				std::string report;
				for (const auto& member : missing)
					report += "\n" + modeName + " " + member;
				CHECK_MESSAGE(missing.empty(), "APIs have no executed test evidence:", report);
			}
		}

		TEST_CASE("ScriptApiRegistry: coverage acceptance rejects an unexecuted newly registered API")
		{
			Test::ScriptTestFixture fixture({ .TestMode = true, .ConfigureApi = [](ScriptApiRegistry& api) -> Status
			{
				api.Module("Probe", "Acceptance coverage regression.")
					.Function("Executed", RegistryProbe, "() -> number", "An executed probe.", { .Mutates = false })
					.Function("Forgotten", RegistryProbe, "() -> number", "A newly added untested probe.", { .Mutates = false });
				return {};
			} });
			REQUIRE(fixture.Start());
			auto required = fixture.GetApi().GetCoverage(RunModes::Editor);
			REQUIRE(required);
			std::erase_if(required->Members, [](const auto& member)
			{
				return member.Owner != "Probe";
			});
			const auto empty = MissingApiCoverage(*required, {});
			CHECK(empty == std::vector<std::string>{ "Probe.Executed call", "Probe.Forgotten call" });
			CheckRegistryScript(fixture, "assert(Probe.Executed() == 7); return true");
			const auto observed = fixture.GetApi().GetCoverage(RunModes::Editor);
			REQUIRE(observed);
			CHECK(MissingApiCoverage(*required, { *observed }) == std::vector<std::string>{ "Probe.Forgotten call" });
			// A snapshot from a different mode cannot certify this mode.
			required->Mode = RunModes::Release;
			CHECK(MissingApiCoverage(*required, { *observed }) == empty);
		}

		TEST_CASE("ScriptApiRegistry: coverage targets match metadata and start with zero observations")
		{
			Test::ScriptTestFixture fixture;
			REQUIRE(fixture.Start());
			for (auto mode : { RunModes::Editor, RunModes::Release, RunModes::Dist })
			{
				const auto coverage = fixture.GetApi().GetCoverage(mode);
				REQUIRE(coverage);
				std::set<std::pair<std::string, std::string>> expected;
				for (auto groups : { fixture.GetApi().GetModules(), fixture.GetApi().GetTypes() })
					for (const auto& group : groups)
						for (const auto& member : group.Members)
							if (member.Kind != ScriptApiMemberKind::Constant && HasFlag(member.Options.Modes, mode))
								expected.emplace(group.Name, member.Name);
				CHECK(expected.size() == coverage->Members.size());
				for (const auto& counter : coverage->Members)
				{
					CHECK(expected.erase({ counter.Owner, counter.Member }) == 1);
					CHECK(counter.Calls == 0);
					CHECK(counter.Reads == 0);
					CHECK(counter.Writes == 0);
				}
				CHECK(expected.empty());
			}
		}
		TEST_CASE("ScriptApiRegistry: one fluent registration supplies binding metadata and generated text")
		{
			TypeRegistry types;
			types.Freeze();
			ScriptApiRegistry api;
			api.Module("Probe", "Probe module.").Function("Read", RegistryProbe, "() -> number", "Reads the probe.", { .Mutates = false });
			api.Type("ProbeValue", "Probe value.").Method("Read", RegistryProbe, "(self: ProbeValue) -> number", "Reads a value.", { .Mutates = false }).Property("Value", RegistryProbe, RegistryProbe, "number", "The value.").Operator("__eq", RegistryProbe, "(self: ProbeValue, other: ProbeValue) -> boolean", "Compares values.").Constructor("New", RegistryProbe, "() -> ProbeValue", "Creates a value.");
			REQUIRE(api.Freeze(types));
			CHECK(api.IsFrozen());
			REQUIRE(api.GetModules().size() == 1);
			REQUIRE(api.GetTypes().size() == 1);
			CHECK(api.GetTypes()[0].Members.size() == 4);
			const auto definitions = api.GenerateDefinitions();
			const auto documentation = api.GenerateDocumentation();
			REQUIRE(definitions);
			REQUIRE(documentation);
			CHECK(definitions->find("declare extern type ProbeValue") != std::string::npos);
			CHECK(documentation->find("Reads the probe.") != std::string::npos);
			CHECK(api.Freeze(types));
			TypeRegistry other;
			other.Freeze();
			CHECK_FALSE(api.Freeze(other));
			CHECK_FALSE(api.RegisterAlias("Late", "number", "Too late."));
		}
		TEST_CASE("ScriptApiRegistry: enum parameters share the authoritative table and retain zero counters")
		{
			TypeRegistry types;
			types.Freeze();
			ScriptApiRegistry api;
			EnumInfo choice("ProbeChoice", "Probe choices.");
			choice.AddEntry({ "First", 3, "First choice." });
			choice.AddEntry({ "Second", 9, "Second choice." });
			REQUIRE(api.RegisterEnum(choice));
			api.Module("Probe", "Enum probe.").Function("Choose", RegistryEnumProbe, "(choice: ProbeChoice?) -> number", "Choose a value.", { .Mutates = false, .EnumParameters = { { 1, "ProbeChoice", true, "First" } } });
			REQUIRE(api.Freeze(types));
			const auto coverage = api.GetCoverage(RunModes::Dist);
			REQUIRE(coverage);
			REQUIRE(coverage->Members.size() == 1);
			REQUIRE(coverage->Members[0].EnumValues.size() == 2);
			CHECK(coverage->Members[0].EnumValues[0].ValueName == "First");
			CHECK(coverage->Members[0].EnumValues[1].ValueName == "Second");
			CHECK(coverage->Members[0].EnumValues[0].Count == 0);
			CHECK_FALSE(api.GetCoverage(RunModes::All));
		}
		TEST_CASE("ScriptApiRegistry: method errors use the colon prefix while functions properties and constructors use the dot")
		{
			Test::ScriptTestFixture fixture;
			REQUIRE(fixture.Start());
			CheckRegistryScript(fixture, R"(
local e = Scene.CreateEntity("Prefixed")
local function message(fn) local ok, text = pcall(fn); assert(not ok); return text end
local method = message(function() e:AddComponent(5) end)
assert(string.find(method, "Entity:AddComponent: argument #2 expected string, got number", 1, true), method)
local proxyMethod = message(function() e.Transform:Translate(5) end)
assert(string.find(proxyMethod, "Transform:Translate: argument #2", 1, true), proxyMethod)
local property = message(function() e.Name = 5 end)
assert(string.find(property, "Entity.Name: argument #2 expected string, got number", 1, true), property)
local constructor = message(function() Quat.New("x", 0, 0, 1) end)
assert(string.find(constructor, "Quat.New: argument #1 expected number, got string", 1, true), constructor)
local functionError = message(function() Scene.CreateEntity(1) end)
assert(string.find(functionError, "Scene.CreateEntity: argument #1 expected string, got number", 1, true), functionError)
return true
)");
		}
		TEST_CASE("ScriptApiRegistry: overload selectors give one slot an enum per overload with separate counters")
		{
			TypeRegistry types;
			types.Freeze();
			EnumInfo shapes("ProbeShape", "Probe shapes.");
			shapes.AddEntry({ "Round", 0, "A round shape." });
			shapes.AddEntry({ "Square", 1, "A square shape." });
			EnumInfo axes("ProbeAxis", "Probe axes.");
			axes.AddEntry({ "Horizontal", 0, "Left to right." });
			axes.AddEntry({ "Vertical", 1, "Bottom to top." });
			const auto registerProbe = [&shapes, &axes](ScriptApiRegistry& api, std::vector<ScriptEnumParameter> parameters)
			{
				REQUIRE(api.RegisterEnum(shapes));
				REQUIRE(api.RegisterEnum(axes));
				api.Module("Probe", "Overload probe.").Function("Pick", RegistryProbe, "((choice: ProbeShape, label: string) -> number) & ((choice: ProbeAxis, amount: number) -> number)", "Picks by overload.", { .Mutates = false, .EnumParameters = std::move(parameters) });
			};
			{
				ScriptApiRegistry api;
				registerProbe(api, { { .ArgumentIndex = 1, .EnumName = "ProbeShape", .SelectorIndex = 2, .Selector = ScriptArgumentType::String }, { .ArgumentIndex = 1, .EnumName = "ProbeAxis", .SelectorIndex = 2, .Selector = ScriptArgumentType::Number } });
				REQUIRE(api.Freeze(types));
				const auto coverage = api.GetCoverage(RunModes::Editor);
				REQUIRE(coverage);
				REQUIRE(coverage->Members.size() == 1);
				CHECK(coverage->Members[0].EnumValues.size() == 4);
				const auto documentation = api.GenerateDocumentation();
				REQUIRE(documentation);
				CHECK(documentation->find("Argument 1: ProbeShape when argument 2 is a string.") != std::string::npos);
				CHECK(documentation->find("Argument 1: ProbeAxis when argument 2 is a number.") != std::string::npos);
			}
			// The same slot twice for one overload, or a selector without its argument, is a registration error.
			for (const auto& invalid : std::vector<std::vector<ScriptEnumParameter>>{
					 { { .ArgumentIndex = 1, .EnumName = "ProbeShape", .SelectorIndex = 2, .Selector = ScriptArgumentType::String }, { .ArgumentIndex = 1, .EnumName = "ProbeAxis", .SelectorIndex = 2, .Selector = ScriptArgumentType::String } },
					 { { .ArgumentIndex = 1, .EnumName = "ProbeShape", .Selector = ScriptArgumentType::String } },
					 { { .ArgumentIndex = 1, .EnumName = "ProbeShape", .SelectorIndex = 2 } },
				 })
			{
				ScriptApiRegistry api;
				registerProbe(api, invalid);
				CHECK_FALSE(api.Freeze(types));
			}
			// Dispatch: each overload validates and counts its own enum before the callback.
			Test::ScriptTestFixture fixture({ .TestMode = true, .ConfigureApi = [&shapes, &axes](ScriptApiRegistry& api) -> Status
			{
				ENGINE_TRY(api.RegisterEnum(shapes));
				ENGINE_TRY(api.RegisterEnum(axes));
				api.Module("Probe", "Overload probe.").Function("Pick", RegistryProbe, "((choice: ProbeShape, label: string) -> number) & ((choice: ProbeAxis, amount: number) -> number)", "Picks by overload.", { .Mutates = false, .EnumParameters = { { .ArgumentIndex = 1, .EnumName = "ProbeShape", .SelectorIndex = 2, .Selector = ScriptArgumentType::String }, { .ArgumentIndex = 1, .EnumName = "ProbeAxis", .SelectorIndex = 2, .Selector = ScriptArgumentType::Number } } });
				return {};
			} });
			REQUIRE(fixture.Start());
			CheckRegistryScript(fixture, R"(
assert(Probe.Pick("round", "a") == 7 and Probe.Pick("Vertical", 1) == 7)
assert(not pcall(Probe.Pick, "Vertical", "a") and not pcall(Probe.Pick, "Round", 1))
return true
)");
			const auto coverage = fixture.GetApi().GetCoverage(RunModes::Editor);
			REQUIRE(coverage);
			const auto pick = std::ranges::find_if(coverage->Members, [](const ScriptApiCounter& counter)
			{
				return counter.Owner == "Probe" && counter.Member == "Pick";
			});
			REQUIRE(pick != coverage->Members.end());
			for (const auto& value : pick->EnumValues)
			{
				CAPTURE(value.EnumName);
				CAPTURE(value.ValueName);
				const bool used = (value.EnumName == "ProbeShape" && value.ValueName == "Round") || (value.EnumName == "ProbeAxis" && value.ValueName == "Vertical");
				CHECK(value.Count == (used ? 1u : 0u));
			}
		}
		TEST_CASE("ScriptApiRegistry: a keyed enum slot reads, validates and counts a table argument's member")
		{
			// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md, the W71.2 record): ScriptEnumParameter::Key, as
			// FingerprintOptions' Body uses it.
			TypeRegistry types;
			types.Freeze();
			EnumInfo shapes("ProbeShape", "Probe shapes.");
			shapes.AddEntry({ "Round", 0, "A round shape." });
			shapes.AddEntry({ "Square", 1, "A square shape." });
			const auto registerProbe = [&shapes](ScriptApiRegistry& api, std::vector<ScriptEnumParameter> parameters)
			{
				REQUIRE(api.RegisterEnum(shapes));
				api.Module("Probe", "Keyed probe.").Function("Keyed", RegistryProbe, "(options: {Shape: ProbeShape?}?) -> number", "Reads a keyed enum.", { .Mutates = false, .EnumParameters = std::move(parameters) });
			};
			{
				ScriptApiRegistry api;
				registerProbe(api, { { .ArgumentIndex = 1, .EnumName = "ProbeShape", .Optional = true, .DefaultValue = "Round", .Key = "Shape" } });
				REQUIRE(api.Freeze(types));
				const auto coverage = api.GetCoverage(RunModes::Editor);
				REQUIRE(coverage);
				REQUIRE(coverage->Members.size() == 1);
				CHECK(coverage->Members[0].EnumValues.size() == 2);
				const auto documentation = api.GenerateDocumentation();
				REQUIRE(documentation);
				CHECK(documentation->find("Argument 1's Shape: ProbeShape (optional); default Round.") != std::string::npos);
			}
			// Two slots of one argument and enum that differ only in their key, or one key twice, are registration errors: a
			// counter's id names the argument and the enum, never the key.
			for (const auto& invalid : std::vector<std::vector<ScriptEnumParameter>>{
					 { { .ArgumentIndex = 1, .EnumName = "ProbeShape", .Key = "Shape" }, { .ArgumentIndex = 1, .EnumName = "ProbeShape", .Key = "Form" } },
					 { { .ArgumentIndex = 1, .EnumName = "ProbeShape", .Key = "Shape" }, { .ArgumentIndex = 1, .EnumName = "ProbeShape", .Key = "Shape" } },
					 { { .ArgumentIndex = 1, .EnumName = "ProbeShape" }, { .ArgumentIndex = 1, .EnumName = "ProbeShape", .Key = "Shape" } },
				 })
			{
				ScriptApiRegistry api;
				registerProbe(api, invalid);
				CHECK_FALSE(api.Freeze(types));
			}
			// Dispatch: absent, nil and a table without the key take the default; a raw read (no metamethod runs); a present
			// argument that is no table, a value that is no string and an unknown name raise naming the argument and the key; a
			// slot without a default raises for a missing value.
			Test::ScriptTestFixture fixture({ .TestMode = true, .ConfigureApi = [&shapes](ScriptApiRegistry& api) -> Status
			{
				ENGINE_TRY(api.RegisterEnum(shapes));
				api.Module("Probe", "Keyed probe.")
					.Function("Keyed", RegistryProbe, "(options: {Shape: ProbeShape?}?) -> number", "Reads a keyed enum.",
						{ .Mutates = false, .EnumParameters = { { .ArgumentIndex = 1, .EnumName = "ProbeShape", .Optional = true, .DefaultValue = "Round", .Key = "Shape" } } })
					.Function("Required", RegistryProbe, "(options: {Shape: ProbeShape}) -> number", "Needs a keyed enum.",
						{ .Mutates = false, .EnumParameters = { { .ArgumentIndex = 1, .EnumName = "ProbeShape", .Key = "Shape" } } });
				return {};
			} });
			REQUIRE(fixture.Start());
			CheckRegistryScript(fixture, R"(
local function message(call: () -> ()): string
	local ok, text = pcall(call)
	assert(not ok)
	return tostring(text)
end
assert(Probe.Keyed() == 7 and Probe.Keyed(nil) == 7 and Probe.Keyed({}) == 7 and Probe.Keyed({ Shape = "square" }) == 7)
local guarded = setmetatable({}, { __index = function() error("a metamethod ran") end })
assert(Probe.Keyed(guarded) == 7)
local notTable = message(function() Probe.Keyed(5 :: any) end)
assert(string.find(notTable, "argument #1 expected table, got number", 1, true), notTable)
local notString = message(function() Probe.Keyed({ Shape = 3 } :: any) end)
assert(string.find(notString, "argument #1 field 'Shape' expected string, got number", 1, true), notString)
local unknown = message(function() Probe.Keyed({ Shape = "Hexagon" } :: any) end)
assert(string.find(unknown, "unknown ProbeShape 'Hexagon' in argument #1 field 'Shape'; expected one of Round, Square", 1, true), unknown)
local missing = message(function() Probe.Required({} :: any) end)
assert(string.find(missing, "argument #1 field 'Shape' expected string, got nil", 1, true), missing)
assert(Probe.Required({ Shape = "Round" }) == 7)
return true
)");
			const auto coverage = fixture.GetApi().GetCoverage(RunModes::Editor);
			REQUIRE(coverage);
			const auto keyed = std::ranges::find_if(coverage->Members, [](const ScriptApiCounter& counter)
			{
				return counter.Owner == "Probe" && counter.Member == "Keyed";
			});
			REQUIRE(keyed != coverage->Members.end());
			for (const auto& value : keyed->EnumValues)
			{
				CAPTURE(value.ValueName);
				CHECK(value.ArgumentIndex == 1);
				CHECK(value.Count == (value.ValueName == "Round" ? 4u : 1u));
			}
		}

		TEST_CASE("ScriptApiRegistry: a binding enum identical to a reflected enum is one enum and a different one conflicts")
		{
			for (const bool identical : { true, false })
			{
				CAPTURE(identical);
				TypeRegistry types;
				types.Enum<RegistryProbeState>("ProbeState", "Reflected probe states.").Entry(RegistryProbeState::On, "On", "On.").Entry(RegistryProbeState::Off, identical ? "Off" : "Idle", "Off.");
				types.Freeze();
				ScriptApiRegistry api;
				EnumInfo states("ProbeState", "Binding probe states.");
				states.AddEntry({ "On", 0, "On." });
				states.AddEntry({ "Off", 1, "Off." });
				REQUIRE(api.RegisterEnum(states));
				CHECK(api.Freeze(types).has_value() == identical);
				if (identical)
				{
					REQUIRE(api.FindEnum("ProbeState") != nullptr);
					CHECK(api.GetEnums().size() == 1);
				}
			}
		}
		TEST_CASE("ScriptApiRegistry: freeze rejects incomplete metadata and shortcut collisions")
		{
			for (int failure = 0; failure < 5; ++failure)
			{
				CAPTURE(failure);
				TypeRegistry types;
				types.Freeze();
				ScriptApiRegistry api;
				ScriptMemberOptions options{ .Mutates = false };
				if (failure == 4)
					options.EnumParameters.push_back({ 1, "Missing", false, {} });
				api.Module("Probe", "Probe.").Function("Read", failure == 3 ? nullptr : RegistryProbe, failure == 0 ? "number" : failure == 1 ? "() -> Missing"
																																			  : "() -> number",
					failure == 2 ? "" : "Reads a value.", options);
				CHECK_FALSE(api.Freeze(types));
				CHECK_FALSE(api.IsFrozen());
				CHECK_FALSE(api.GenerateDefinitions());
				CHECK_FALSE(api.GetCoverage(RunModes::Editor));
			}
			ENGINE_CHECK_DEATH("Scripting/DuplicateApiMember", "Duplicate script member");
			ENGINE_CHECK_DEATH("Scripting/ShortcutCollision", "Duplicate script member");
		}
		TEST_CASE("ScriptApiRegistry: signature validation traverses return packs and scopes generic names")
		{
			for (const char* signature : { "() -> (number, Missing)", "() -> {Value: Missing}", "(callback: () -> Missing) -> ()", "((<T>(value: T) -> T)) & ((value: T) -> T)", "() -> Missing..." })
			{
				CAPTURE(signature);
				TypeRegistry types;
				types.Freeze();
				ScriptApiRegistry api;
				api.Module("Probe", "Type validation probes.").Function("Read", RegistryProbe, signature, "Invalid nested or unbound type.", { .Mutates = false });
				const auto frozen = api.Freeze(types);
				CHECK_FALSE(frozen);
				CHECK_FALSE(api.IsFrozen());
			}
			TypeRegistry types;
			types.Freeze();
			ScriptApiRegistry api;
			api.Module("Probe", "Type validation probes.")
				.Function("Generic", RegistryProbe, "<T>(value: T) -> {T}", "A scoped type parameter.", { .Mutates = false })
				.Function("Pack", RegistryProbe, "<T...>(callback: (T...) -> T...) -> T...", "A scoped variadic type parameter.", { .Mutates = false });
			REQUIRE(api.Freeze(types));
		}
		TEST_CASE("ScriptApiRegistry: registration hook sees builtins before freeze and propagates failure")
		{
			Test::SceneTestFixture fixture;
			for (const bool fail : { false, true })
			{
				CAPTURE(fail);
				ScriptApiRegistry api;
				bool invoked = false;
				const auto registered = RegisterBindings(api, fixture.GetRegistry(), [&invoked, fail](ScriptApiRegistry& configuring) -> Status
				{
					invoked = true;
					CHECK_FALSE(configuring.IsFrozen());
					CHECK(std::ranges::any_of(configuring.GetTypes(), [](const auto& type)
					{
						return type.Name == "Entity";
					}));
					CHECK(std::ranges::any_of(configuring.GetModules(), [](const auto& module)
					{
						return module.Name == "Field";
					}));
					configuring.Module("Probe", "A public extension.").Function("Read", RegistryProbe, "() -> number", "Reads a custom value.", { .Mutates = false });
					if (fail)
						return MakeError(ErrorCode::Validation, "configuration rejected");
					return {};
				});
				CHECK(invoked);
				CHECK(registered.has_value() == !fail);
				CHECK(api.IsFrozen() == !fail);
				if (fail)
				{
					REQUIRE_FALSE(registered);
					CHECK(registered.error().GetMessageText() == "configuration rejected");
				}
				else
				{
					const auto definitions = api.GenerateDefinitions();
					REQUIRE(definitions);
					CHECK(definitions->find("declare Probe:") != std::string::npos);
				}
			}
		}
		TEST_CASE("ScriptApiRegistry: generated declarations preserve generics overloads constants and reflected fields")
		{
			Test::ScriptTestFixture fixture;
			REQUIRE(fixture.Start());
			const auto definitions = fixture.GetApi().GenerateDefinitions();
			REQUIRE(definitions);
			for (const char* text : { "<T>(name: string, class: T) -> T", "name: \"Transform\"", "GetScript: (self: Entity, name: string?) -> any", "GetScripts: (self: Entity) -> {any}", "WorldPosition: vector", "Pi: number", "declare extern type Quat" })
				CHECK(definitions->find(text) != std::string::npos);
			for (const char* text : { "export type ScriptInstance =", "export type Key =", "export type FieldOptions =" })
				CHECK(definitions->find(text) != std::string::npos);
			auto checker = ScriptTypeChecker::Create(fixture.GetApi());
			if (!checker)
				INFO(checker.error().ToString());
			REQUIRE(checker);
			auto path = VfsPath::Create("project", "Assets/Types.luau");
			REQUIRE(path);
			const auto diagnostics = (*checker)->CheckScript({ .Path = *path, .Source = R"(
local key: Key = "Space"
local options: FieldOptions = {Min = 0, Max = 5}
local instance: ScriptInstance? = nil
local T = {Fields = {Count = Field.Integer(1, options)}, Value = 3}
local class = Script.Define("Typed", T)
local entity: Entity? = Scene.FindByName("Typed")
if entity then
	local transform: Transform? = entity:GetComponent("Transform")
	if transform then local p: vector = transform.WorldPosition end
	local body: RigidBody? = entity:GetComponent("RigidBody")
	if body then local velocity: vector = body:GetLinearVelocity() end
	local value: any = entity:GetScript()
end
local random = Random.New(19)
local numberChoice: number = random:Choice({1, 2, 3})
local stringChoice: string = random:Choice({"one", "two"})
local shuffledNumbers: {number} = random:Shuffle({1, 2, 3})
local shuffledStrings: {string} = random:Shuffle({"one", "two"})
local q: Quat = Quat.Identity()
local v: vector = q * vector.create(Math.Pi, 0, 0)
return class
)",
				.Modules = &fixture });
			for (const auto& diagnostic : diagnostics)
			{
				INFO(diagnostic.Message);
				CHECK(diagnostic.Severity != DiagnosticSeverity::Error);
			}
		}
		// M16 friction S1-10: every Entity shortcut said "or nil when absent", although a Required component's shortcut is
		// typed as never nil and every entity has the component.
		TEST_CASE("ScriptApiRegistry: a Required component's Entity shortcut is typed and described as always present")
		{
			Test::ScriptTestFixture fixture;
			REQUIRE(fixture.Start());
			const auto types = fixture.GetApi().GetTypes();
			const auto entity = std::ranges::find(types, "Entity", &ScriptApiGroup::Name);
			REQUIRE(entity != types.end());
			const auto shortcut = [&entity](std::string_view name) -> const ScriptApiMember*
			{
				const auto found = std::ranges::find(entity->Members, name, &ScriptApiMember::Name);
				return found == entity->Members.end() ? nullptr : &*found;
			};
			const ScriptApiMember* transform = shortcut("Transform");
			REQUIRE(transform != nullptr);
			CHECK(transform->Signature == "Transform");
			CHECK(transform->Description == "The entity's Transform component, which every entity has.");
			CHECK(transform->Description.find("nil") == std::string::npos);
			const ScriptApiMember* body = shortcut("RigidBody");
			REQUIRE(body != nullptr);
			CHECK(body->Signature == "RigidBody?");
			CHECK(body->Description == "The entity's RigidBody component, or nil when absent.");
			const auto definitions = fixture.GetApi().GenerateDefinitions();
			REQUIRE(definitions);
			CHECK(definitions->find("-- The entity's Transform component, which every entity has.") != std::string::npos);
		}
		TEST_CASE("ScriptApiRegistry: binding availability is independent of run mode")
		{
			for (auto mode : { RunModes::Editor, RunModes::Release, RunModes::Dist })
			{
				Test::ScriptTestFixture fixture({ .Mode = mode });
				REQUIRE(fixture.Start());
				CheckRegistryScript(fixture, R"(local suite = Test.Suite("Pure", function() error("not executed") end); assert(suite.Name == "Pure"); local ok, message = pcall(Test.Expect, true); assert(not ok and string.find(message, "only available in test runs", 1, true)); return true)");
			}
			TypeRegistry types;
			types.Freeze();
			ScriptApiRegistry api;
			api.Module("Probe", "Availability probe.").Function("Pure", RegistryProbe, "() -> number", "Pure probe.", { .Environments = ScriptApiEnvironment::All, .Mutates = false }).Function("Host", RegistryRejectedProbe, "() -> ()", "Host probe.", { .Mutates = false });
			REQUIRE(api.Freeze(types));
			Random random(17);
			for (auto mode : { SandboxMode::LoadTime, SandboxMode::Runtime })
			{
				auto sandbox = Sandbox::Create({ .Mode = mode, .Api = &api, .RandomStream = &random });
				REQUIRE(sandbox);
				auto result = (*sandbox)->Evaluate("assert(Probe.Pure() == 7); local ok, message = pcall(Probe.Host); assert(not ok); return message", {});
				REQUIRE(result);
				CHECK(result->Value.Get().dump().find(mode == SandboxMode::LoadTime ? "not available at load time" : "requires an active script engine") != std::string::npos);
			}
			const auto coverage = api.GetCoverage(RunModes::Editor);
			REQUIRE(coverage);
			for (const auto& member : coverage->Members)
				CHECK(member.Calls == 0);
		}
		TEST_CASE("ScriptApiRegistry: read-only dispatch rejects host mutations before invoking callbacks")
		{
			Test::ScriptTestFixture fixture({ .TestMode = true, .ReadOnly = true, .ConfigureApi = [](ScriptApiRegistry& api) -> Status
			{
				api.Module("Probe", "Mutation sentinels.").Function("Write", RegistryRejectedProbe, "() -> ()", "Must be rejected before native entry.");
				return {};
			} });
			REQUIRE(fixture.Start());
			CheckRegistryScript(fixture, R"(
for _, fn in {Probe.Write, function() Scene.CreateEntity() end, function() Time.SetTimeScale(2) end, function() Random.Number() end, function() Task.Spawn(function() end) end, function() Input.SetCursorMode("Hidden") end} do assert(not pcall(fn)) end
local r = Random.New(12); local c = Color.New(0, 0, 0); c.r = r:Number(); assert(c.r >= 0 and c.r <= 1)
return true
)");
			CHECK(fixture.GetScene().GetEntityCount() == 0);
			CHECK(fixture.ExternalMutations.empty());
			const auto counters = fixture.GetApi().GetCoverage(RunModes::Editor);
			REQUIRE(counters);
			for (const auto& c : counters->Members)
				if (c.Owner == "Probe")
					CHECK(c.Calls == 0);
		}
		TEST_CASE("ScriptApiRegistry: property getters and setters have independent mutation policies")
		{
			Test::ScriptTestFixture fixture({ .TestMode = true, .ReadOnly = true });
			static_cast<void>(fixture.GetScene().CreateEntity("Original"));
			REQUIRE(fixture.Start());
			CheckRegistryScript(fixture, R"(local e = Scene.FindByName("Original"); assert(e.Name == "Original"); assert(not pcall(function() e.Name = "Changed" end)); local c = Color.New(0,0,0); c.r = 2; assert(c.r == 2); local q = Quat.Identity(); q.x = 0.25; assert(q.x == 0.25); return true)");
			const auto coverage = fixture.GetApi().GetCoverage(RunModes::Editor);
			REQUIRE(coverage);
			for (const auto& c : coverage->Members)
			{
				if (c.Owner == "Entity" && c.Member == "Name")
				{
					CHECK(c.Reads == 1);
					CHECK(c.Writes == 0);
				}
				if (c.Owner == "Color" && c.Member == "r")
				{
					CHECK(c.Reads == 1);
					CHECK(c.Writes == 1);
				}
			}
		}
		TEST_CASE("ScriptApiRegistry: coverage keeps separate mode read write and enum counters")
		{
			for (auto mode : { RunModes::Editor, RunModes::Release, RunModes::Dist })
			{
				Test::ScriptTestFixture fixture({ .Mode = mode, .TestMode = true });
				REQUIRE(fixture.AddScript(AssetHandle(77), "Assets/Counter.luau", "local T = {}; function T:OnStart() self.Started = true end; return Script.Define('Counter', T)"));
				const auto owner = fixture.GetScene().CreateEntity("Counter");
				ScriptSlot script;
				script.Script.SetHandle(AssetHandle(77));
				owner.AddComponent<ScriptComponent>(ScriptComponent{ { script } });
				REQUIRE(fixture.Start());
				CheckRegistryScript(fixture, R"(local e = Scene.FindByName("Counter"); assert(e:GetScript().Started); local t = e.Transform; t:Translate(vector.one); local p = t.Translation; t.Translation = p; return true)");
				const auto coverage = fixture.GetApi().GetCoverage(mode);
				REQUIRE(coverage);
				for (const auto& c : coverage->Members)
				{
					if (c.Owner == "Behaviour" && c.Member == "OnStart")
						CHECK(c.Calls == 1);
					if (c.Owner == "Transform" && c.Member == "Translation")
					{
						CHECK(c.Reads == 1);
						CHECK(c.Writes == 1);
					}
					if (c.Owner == "Transform" && c.Member == "Translate")
					{
						REQUIRE(c.EnumValues.size() == 2);
						CHECK(c.EnumValues[0].Count == 1);
						CHECK(c.EnumValues[1].Count == 0);
					}
				}
				for (auto other : { RunModes::Editor, RunModes::Release, RunModes::Dist })
					if (other != mode)
					{
						const auto empty = fixture.GetApi().GetCoverage(other);
						REQUIRE(empty);
						for (const auto& c : empty->Members)
						{
							CHECK(c.Calls == 0);
							CHECK(c.Reads == 0);
							CHECK(c.Writes == 0);
						}
					}
				fixture.GetApi().ResetCoverage();
				const auto reset = fixture.GetApi().GetCoverage(mode);
				REQUIRE(reset);
				for (const auto& c : reset->Members)
				{
					CHECK(c.Calls == 0);
					CHECK(c.Reads == 0);
					CHECK(c.Writes == 0);
					for (const auto& e : c.EnumValues)
						CHECK(e.Count == 0);
				}
			}
		}
		TEST_CASE("ScriptApiRegistry: enum coverage distinguishes parameters defaults and large tables")
		{
			Test::ScriptTestFixture fixture({ .TestMode = true, .ConfigureApi = [](ScriptApiRegistry& api) -> Status
			{
				EnumInfo small("ProbeChoice", "Choices.");
				small.AddEntry({ "First", 3, "First." });
				small.AddEntry({ "Second", 9, "Second." });
				ENGINE_TRY(api.RegisterEnum(small));
				EnumInfo large("LargeChoice", "Many choices.");
				for (int i = 0; i < 17; ++i)
					large.AddEntry({ "Value" + std::to_string(i), i, "A numbered value." });
				ENGINE_TRY(api.RegisterEnum(large));
				api.Module("Probe", "Enum probes.").Function("Choose", RegistryEnumProbe, "(first: ProbeChoice?, second: ProbeChoice?) -> number", "Validates two slots.", { .Mutates = false, .EnumParameters = { { 1, "ProbeChoice", true, "First" }, { 2, "ProbeChoice", true, "Second" } } }).Function("Large", RegistryProbe, "(value: LargeChoice) -> number", "Large enum probe.", { .Mutates = false, .EnumParameters = { { 1, "LargeChoice", false, {} } } });
				return {};
			} });
			REQUIRE(fixture.Start());
			CheckRegistryScript(fixture, R"(assert(Probe.Choose() == 3); assert(Probe.Choose("second", "FIRST") == 9); assert(not pcall(Probe.Choose, "First", "typo")); for i = 0,16 do assert(Probe.Large("Value" .. i) == 7) end; return true)");
			const auto coverage = fixture.GetApi().GetCoverage(RunModes::Editor);
			REQUIRE(coverage);
			for (const auto& c : coverage->Members)
				if (c.Owner == "Probe")
				{
					if (c.Member == "Choose")
					{
						CHECK(c.Calls == 2);
						REQUIRE(c.EnumValues.size() == 4);
						for (const auto& value : c.EnumValues)
							CHECK(value.Count == 1);
					}
					else
					{
						CHECK(c.Calls == 17);
						CHECK(c.EnumValues.empty());
					}
				}
		}
		TEST_CASE("ScriptApiRegistry: generated text is deterministic and uses mandatory descriptions")
		{
			TypeRegistry types;
			types.Freeze();
			ScriptApiRegistry a, b;
			for (auto* api : { &a, &b })
			{
				for (int i = 0; i < 2; ++i)
				{
					const std::string name = (api == &a ? i : 1 - i) == 0 ? "Alpha" : "Zulu";
					api->Module(name, name + " module.").Function("Read", RegistryProbe, "() -> number", "A mandatory description.", { .Mutates = false });
				}
				REQUIRE(api->Freeze(types));
			}
			const auto aDefinitions = a.GenerateDefinitions();
			const auto bDefinitions = b.GenerateDefinitions();
			const auto aDocs = a.GenerateDocumentation();
			const auto bDocs = b.GenerateDocumentation();
			REQUIRE(aDefinitions);
			REQUIRE(bDefinitions);
			REQUIRE(aDocs);
			REQUIRE(bDocs);
			CHECK(*aDefinitions == *bDefinitions);
			CHECK(*aDocs == *bDocs);
			const auto docs = a.GenerateDocumentation();
			REQUIRE(docs);
			CHECK(docs->find("pure/read") != std::string::npos);
			CHECK(docs->find("Runtime|Test") != std::string::npos);
		}
		// Docs/Decisions/0026-m16-contract.md, friction S2-05: docs.get anchors drop the '.' of "<Group>.<Member>", so
		// "Test.Suite" and the alias "TestSuite" shared an anchor, and the Script module and the Script component shared a
		// heading. A heading that would repeat another's anchor names its kind; the others stay plain.
		TEST_CASE("ScriptApiRegistry: the Script API reference names a heading's kind where its anchor would repeat another's")
		{
			TypeRegistry types;
			types.Freeze();
			ScriptApiRegistry api;
			EnumInfo alignment("TextAlignment", "Probe alignment.");
			alignment.AddEntry({ "Left", 0, "Left aligned." });
			REQUIRE(api.RegisterEnum(alignment));
			REQUIRE(api.RegisterAlias("TestSuite", "{ Name: string }", "A probe suite."));
			api.Module("Test", "Probe tests.").Function("Suite", RegistryProbe, "(name: string) -> TestSuite", "Makes a suite.", { .Mutates = false });
			api.Module("Script", "Probe script global.").Function("Define", RegistryProbe, "() -> number", "Defines.", { .Mutates = false });
			api.Module("A", "Probe A.").Function("Bc", RegistryProbe, "() -> number", "Reads A.Bc.", { .Mutates = false });
			api.Module("Ab", "Probe Ab.").Function("C", RegistryProbe, "() -> number", "Reads Ab.C.", { .Mutates = false });
			api.Type("Script", "Probe script type.").Method("Run", RegistryProbe, "(self: Script) -> number", "Runs.", { .Mutates = false });
			api.Type("Text", "Probe text.").Property("Alignment", RegistryProbe, nullptr, "TextAlignment", "The alignment.");
			REQUIRE(api.Freeze(types));
			const auto documentation = api.GenerateDocumentation();
			REQUIRE_MESSAGE(documentation.has_value(), documentation.error().ToString());

			std::vector<std::string> headings;
			size_t start = 0;
			while (start < documentation->size())
			{
				const size_t end = documentation->find('\n', start);
				const std::string line = documentation->substr(start, end == std::string::npos ? std::string::npos : end - start);
				if (line.starts_with('#'))
					headings.push_back(line);
				if (end == std::string::npos)
					break;
				start = end + 1;
			}
			CHECK(headings == std::vector<std::string>{ "# Script API", "## A", "### A.Bc", "## Ab", "### Ab.C (global)", "## Script", "### Script.Define", "## Test", "### Test.Suite", "## Script (type)", "### Script.Run", "## Text", "### Text.Alignment", "## TextAlignment (enum)", "## TestSuite (type)" });
		}

		TEST_CASE("RegisterBindings: the built-in registry covers the complete scripting surface")
		{
			Test::ScriptTestFixture fixture;
			REQUIRE(fixture.Start());
			for (const char* name :
				{ "Script", "Field", "Scene", "Input", "Time", "Physics", "Physics2D", "Audio", "Assets", "Task", "Random", "Math", "Debug", "Log",
					"Application", "Test", "Loc", "Ui" })
				CHECK(std::ranges::any_of(fixture.GetApi().GetModules(), [name](const auto& group)
				{
					return group.Name == name;
				}));
			for (const char* name : { "Entity", "Transform", "RigidBody", "RigidBody2D", "SpriteRenderer", "SpriteAnimator", "CharacterController", "AudioSource", "Camera", "MeshRenderer", "Animator", "SkinnedMesh", "Quat", "Color", "RandomGenerator", "TaskHandle", "AssetRef", "Behaviour" })
				CHECK(std::ranges::any_of(fixture.GetApi().GetTypes(), [name](const auto& group)
				{
					return group.Name == name;
				}));
			for (const auto& group : fixture.GetApi().GetTypes())
				if (group.Name == "Behaviour")
				{
					// The 13 callbacks before M21, then M21's four 2D physics callbacks (Docs/Decisions/0032-m21-contract.md decision 13),
					// then M22's six UI callbacks and C22.3's OnUiTextChanged and OnUiSubmit (Docs/Decisions/0033-m22-contract.md
					// decisions 27 and 47), then M23's OnAnimationEvent (Docs/Decisions/0034-m23-contract.md decision 31), then, in
					// phase 6's landing order, M38's OnLocaleChanged (Docs/Decisions/0055-m38-runtime-locale.md decision 2) and M37's
					// OnJointBreak (Docs/Decisions/0054-m37-joints.md decision 8), then phase 9's M50 OnSubSceneLoaded and
					// OnSubSceneUnloaded (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3E), then phase 14's M73
					// OnNavPassageChanged (Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3F) and M70's OnRopeBreak
					// (Docs/Decisions/0094-m70-ropes.md decision 3I).
					REQUIRE(group.Members.size() == 32);
					for (const auto& member : group.Members)
					{
						CHECK(member.Kind == ScriptApiMemberKind::Callback);
						CHECK(member.Options.Modes == (member.Name == "OnHotReload" ? RunModes::EditorOnly : RunModes::All));
					}
				}
		}
	}

}
