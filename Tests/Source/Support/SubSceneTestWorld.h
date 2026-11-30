#pragma once

#include "Engine/Asset/AssetHandle.h"
#include "Engine/Asset/DocumentData.h"
#include "Engine/Core/UUIDGenerator.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Scripting/ScriptError.h"
#include "Engine/Session/PlaySession.h"
#include "Support/PhysicsTestScene.h"
#include "Support/ScriptTestFixture.h"

#include <doctest/doctest.h>

#include <format>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// A world with sub-scene islands in a real play session, shared by the Session and Scripting suites' sub-scene cases (M50,
// Docs/Decisions/0069-m50-island-scenes-in-one-world.md; Engine/Session/PlaySessionSubScenesTests.cpp and
// Engine/Scripting/Bindings/SubScenesTests.cpp): the trace behaviour that records each lifecycle callback as a root entity, the
// islands published as scene assets, the anchors, and the session started from the world.

namespace Engine {

	namespace Test {

		constexpr AssetHandle SubSceneIsland{ 0x50b5ce1001 };
		constexpr AssetHandle SubSceneSecondIsland{ 0x50b5ce1002 };
		constexpr AssetHandle SubSceneSecondWorld{ 0x50b5ce1003 };
		constexpr AssetHandle SubSceneTraceScript{ 0x50b5ce1004 };
		constexpr AssetHandle SubSceneAnchorScript{ 0x50b5ce1005 };

		// Records each lifecycle callback as a root "Trace:<entity>:<callback>@<tick>" entity, in the order they run.
		constexpr std::string_view SubSceneTraceSource = R"(
local T = {}
local function record(self, what)
	Scene.CreateEntity("Trace:" .. self.Entity.Name .. ":" .. what .. "@" .. Time.GetTick())
end
function T:OnCreate() record(self, "create") end
function T:OnStart() record(self, "start") end
function T:OnDestroy() record(self, "destroy") end
function T:OnSubSceneLoaded()
	assert(self.Entity.SubScene.State == "Loaded")
	local quay = Physics.Raycast(vector.create(0, 10, 0), vector.create(0, -1, 0), 50)
	record(self, "loaded:" .. (if quay then "hit" else "miss"))
end
function T:OnSubSceneUnloaded() record(self, "unloaded") end
return Script.Define("Trace", T)
)";

		inline std::vector<std::string> ReadSubSceneTrace(const Scene& scene)
		{
			std::vector<std::string> trace;
			for (const UUID id : scene.GetCanonicalOrder())
			{
				const ConstEntity entity = scene.FindEntityByID(id);
				if (entity.IsValid() && entity.GetName().starts_with("Trace:"))
					trace.push_back(entity.GetName().substr(6));
			}
			return trace;
		}

		inline std::string DescribeSubSceneErrors(const PlaySession& session)
		{
			std::string text;
			for (const ScriptError& error : session.GetScriptErrors().GetErrors())
				text += std::format("{}:{} {} {}\n", error.Script, error.Line, error.Callback, error.Message);
			return text;
		}

		inline ScriptComponent MakeSubSceneScript(AssetHandle handle)
		{
			ScriptSlot slot{};
			slot.Script.SetHandle(handle);
			return ScriptComponent{ { slot } };
		}

		// The world: a script fixture whose edit scene holds the anchors, with the trace behaviour and islands published.
		struct SubSceneSessionWorld
		{
			Test::ScriptTestFixture Fixture{ { .Mode = RunModes::Editor, .TestMode = true } };

			SubSceneSessionWorld()
			{
				REQUIRE(Fixture.AddScript(SubSceneTraceScript, "Assets/Scripts/Trace.luau", std::string(SubSceneTraceSource)));
			}

			// Publishes the island `build` makes as the scene `handle`.
			void PublishIsland(AssetHandle handle, std::string path, const std::function<void(Scene&)>& build)
			{
				UUIDGenerator ids = UUIDGenerator::CreateDeterministic(handle.GetValue());
				const Scope<Scene> island = Scene::Create({ .Name = "Island", .Seed = 0, .Registry = &Fixture.GetTypes(), .IdGenerator = &ids, .Runtime = false });
				build(*island);
				Result<Json> document = SceneSerializer::ToJson(*island);
				REQUIRE(document.has_value());
				const Ref<SceneData> data = CreateRef<SceneData>();
				data->Document = CreateRef<const Json>(std::move(*document));
				Fixture.GetAssetManager().Publish(handle, data, std::move(path));
			}

			Entity AddAnchor(std::string_view name, AssetHandle island, SubSceneComponent subScene = {}, bool traced = true)
			{
				const Entity anchor = Fixture.GetScene().CreateEntity(name);
				subScene.Scene.SetHandle(island);
				anchor.AddComponent<SubSceneComponent>(subScene);
				if (traced)
					anchor.AddComponent<ScriptComponent>(MakeSubSceneScript(SubSceneTraceScript));
				return anchor;
			}

			[[nodiscard]] PlaySessionSpecification MakeSpecification()
			{
				PlaySessionSpecification specification{};
				specification.Registry = &Fixture.GetTypes();
				specification.Assets = &Fixture.GetAssetManager();
				specification.Seed = 23;
				specification.ScriptSchemas = Fixture.GetSchemaSnapshot();
				specification.TestMode = true;
				return specification;
			}

			[[nodiscard]] Scope<PlaySession> Start()
			{
				Result<Scope<PlaySession>> started = PlaySession::CreateFromScene(MakeSpecification(), Fixture.GetScene());
				REQUIRE_MESSAGE(started.has_value(), (started ? "" : started.error().ToString()));
				(*started)->SetExtractionEnabled(false);
				return std::move(*started);
			}
		};

		// A quay with a static collider under the trace behaviour, and a gull with the trace behaviour.
		inline void BuildSubSceneQuay(Scene& island)
		{
			Entity quay = Test::AddBoxBody(island, "Quay", glm::vec3(0.0f), glm::vec3(5.0f, 0.5f, 5.0f), BodyType::Static);
			quay.AddComponent<ScriptComponent>(MakeSubSceneScript(SubSceneTraceScript));
			island.CreateEntity("Gull").AddComponent<ScriptComponent>(MakeSubSceneScript(SubSceneTraceScript));
		}

		inline void EvaluateInSubSceneSession(PlaySession& session, std::string_view source)
		{
			const Result<ScriptEvaluation> evaluated = session.GetScripts()->Evaluate(source, {});
			REQUIRE_MESSAGE(evaluated.has_value(), (evaluated ? "" : evaluated.error().ToString()));
		}

		inline const SubSceneComponent& GetSessionSubScene(PlaySession& session, std::string_view path)
		{
			const Entity anchor = session.GetScene().FindEntityByPath(path);
			REQUIRE(anchor.IsValid());
			return anchor.GetComponent<SubSceneComponent>();
		}

	}

}
