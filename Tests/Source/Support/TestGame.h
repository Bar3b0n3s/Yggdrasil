#pragma once

#include "Engine/Asset/AssetHandle.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/UUID.h"
#include "Engine/Project/ProjectSettings.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

// A game laid out the way project.export packages one (Architecture §14.1; EditorCore/Export/Exporter.h), written by the
// Tests themselves, so the Runtime's tests run against exported data without the editor: Game.json, Data/Engine.pak and
// Data/Game.pak in one directory, the Runtime run on it with --manifest (Runtime/RuntimeApp.h).

namespace Engine {

	class Scene;

	namespace Test {

		struct TestGameSpecification
		{
			// The manifest's and the project's Name: the user-data folder of the run.
			std::string Name = "RuntimeTestGame";
			// The window (the game view's size headless).
			uint32_t Width = 160;
			uint32_t Height = 90;
			uint32_t FixedHz = 60;
			uint32_t Seed = 7; // the project half of the session seed
			// Engine.pak with this configuration's compiled shaders (every .spv and .refl.json of ENGINE_SHADER_DIRECTORY under
			// "Shaders/", as the exporter writes them), for runs that render; without, a pak with no files.
			bool Shaders = false;
			// The project's Testing.Suites, one entry per script path (no scene). The pak holds no script, so a --feature-test
			// run of such a game cannot begin: its runner does not find the suites' scripts.
			std::vector<std::string> TestSuiteScripts{};
			// M38: Testing.Suites entries appended after TestSuiteScripts' (their scripts among Scripts), and scripts compiled
			// (LoadTimeVm::Extract, no requires) and cooked into Game.pak at their paths with their handles.
			std::vector<TestSuiteSettings> TestSuites{};
			struct Script
			{
				AssetHandle Handle{};
				std::string Path{};
				std::string Source{};
			};
			std::vector<Script> Scripts{};
			// Localization.Locale of the project.
			std::string Locale{};
			// M63 (Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 8): the project's Input settings, its actions.
			InputSettings Input{};
			// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3A): further scenes cooked into Game.pak at their
			// paths with their handles (an island an anchor of the start scene names), each built by its function on an empty
			// scene; default materials cooked likewise; and a function that adds to the start scene after its camera, sun and
			// cube (an island's anchor). None by default.
			struct ExtraScene
			{
				AssetHandle Handle{};
				std::string Path{};
				std::function<void(Scene&)> Build{};
			};
			std::vector<ExtraScene> Scenes{};
			struct Material
			{
				AssetHandle Handle{};
				std::string Path{};
			};
			std::vector<Material> Materials{};
			std::function<void(Scene&)> ExtendStartScene{};
		};

		// The start scene of a test game: "Main", a primary perspective camera at (0, 1.5, 5), a directional light and the
		// built-in cube.
		inline constexpr UUID TestGameStartScene{ 0x5ce9e00000000001ULL };

		// Writes the test game into `directory` (created): Game.pak holds the cooked start scene (CookDocument of its canonical
		// document) and the project's settings in its Metadata ({"Project": ...}); Engine.pak per `specification`; Game.json
		// names both with their XXH64. Returns the manifest's path. Errors: those of the writes.
		[[nodiscard]] Result<std::filesystem::path> WriteTestGame(const std::filesystem::path& directory, const TestGameSpecification& specification = {});

	}

}
