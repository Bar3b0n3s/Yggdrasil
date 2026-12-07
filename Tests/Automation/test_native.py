"""M19 native gameplay modules (Docs/Decisions/0030-m19-contract.md decisions 26 to 35, C-NATIVE-STATIC and
C-NATIVE-DLL): the native.* methods against real builds of a small module through Scripts/BuildNative.py, on
Windows. The user's "Allow native code" preference is written into each test's own user-data directory before its
editor starts, as the games suite does: the test harness's own file, never a method (decision 29).
"""

from __future__ import annotations

import json
import sys
import unittest
from pathlib import Path

from harness import (EXIT_SUCCESS, REPOSITORY_ROOT, AutomationTestCase, app_name, automation_config, engine_client,
                     runtime_executable)

sys.path.insert(0, str(REPOSITORY_ROOT / "Scripts"))

from Lib import native_build  # noqa: E402  (Scripts/ is on sys.path above)

SPINNER_SOURCE = """#include "Engine/Native/NativeApi.h"

namespace Spinners {

	struct Spinner
	{
		static constexpr std::string_view NativeTypeName = "Spinner";
		float DegreesPerSecond = 90.0f;
		glm::vec3 Axis = glm::vec3(0.0f, 1.0f, 0.0f);
	};

	static void Spin(Engine::INativeStepContext& context)
	{
		for (const Engine::NativeEntity entity : context.Query<Spinner>())
		{
			const Spinner* spinner = context.Get<Spinner>(entity);
			Engine::NativeTransform transform{};
			if (spinner == nullptr || !context.GetTransform(entity, transform))
				continue;
			const float seconds = static_cast<float>(context.GetFixedDelta());
			const float radians = spinner->DegreesPerSecond * 0.017453292f * seconds;
			transform.Rotation = context.AngleAxis(radians, spinner->Axis) * transform.Rotation;
			static_cast<void>(context.SetTransform(entity, transform));
		}
	}

	static void Register(Engine::INativeRegistrar& registrar)
	{
		registrar.Add(Engine::NativeComponent<Spinner>("Turns its entity about an axis.")
				.Field("DegreesPerSecond", &Spinner::DegreesPerSecond, "How fast it turns.", { .Unit = "deg/s" })
				.Field("Axis", &Spinner::Axis, "The local axis it turns about."));
		registrar.AddSystem({ .Name = "Spin", .Description = "Turns every Spinner.", .Run = &Spin });
	}

}

ENGINE_NATIVE_MODULE(Spinners::Register)
"""

# The same module after a change of layout: DegreesPerSecond renamed Speed, which RenamedFrom carries.
RENAMED_SOURCE = SPINNER_SOURCE.replace(
    "float DegreesPerSecond = 90.0f;", "float Speed = 90.0f;").replace(
    "spinner->DegreesPerSecond", "spinner->Speed").replace(
    '.Field("DegreesPerSecond", &Spinner::DegreesPerSecond, "How fast it turns.", { .Unit = "deg/s" })',
    '.Field("Speed", &Spinner::Speed, "How fast it turns.", { .Unit = "deg/s", .RenamedFrom = "DegreesPerSecond" })')

# The module with one line indented a tab too far, so it is not clang-format clean (SPINNER_SOURCE is).
MISINDENTED_TEXT = "\t\tregistrar.AddSystem("
MISINDENTED_SOURCE = SPINNER_SOURCE.replace(MISINDENTED_TEXT, "\t" + MISINDENTED_TEXT)
MISINDENTED_LINE = next(number for number, line in enumerate(SPINNER_SOURCE.splitlines(), 1)
                        if line.startswith(MISINDENTED_TEXT))


class NativeModuleTests(AutomationTestCase):
    def allow_native_code(self) -> None:
        """The user's preference, written into this test's user data before the editor starts (the harness's file, in
        the format of user://Editor.json: EditorCore/EditorPreferences.h)."""
        path = self.user_data / app_name() / "Editor.json"
        path.parent.mkdir(parents=True, exist_ok=True)
        document = {"Format": "EditorPreferences", "Version": 1, "AllowNativeCode": True}
        path.write_text(json.dumps(document, indent="\t") + "\n", encoding="utf-8")

    def declared_timeout(self, client: engine_client.EngineClient, method: str) -> float:
        """The timeoutSeconds the editor declares for `method` (rpc.discover, Docs/Decisions/0026-m16-contract.md
        decision 13): native.build and project.export wait for the machine-wide build lock and then compile, which
        takes longer than the client's default 60 s on a loaded machine."""
        domain = method.partition(".")[0]
        catalogue = engine_client.load_offloaded(client.call("rpc.discover", {"domain": domain}))
        timeouts = [entry["timeoutSeconds"] for entry in catalogue["methods"] if entry["name"] == method]
        self.assertEqual(len(timeouts), 1, method)
        return float(timeouts[0])

    def build(self, client: engine_client.EngineClient) -> dict:
        """native.build, which must succeed; its result."""
        built = client.call("native.build", timeout=self.declared_timeout(client, "native.build"))
        self.assertTrue(built["succeeded"], built["diagnostics"])
        return built

    def open_native_project(self) -> tuple[engine_client.EngineClient, Path]:
        client, root = self.open_editor_with_scene("NativeGame")
        client.call("native.write", {"path": "Native/Spinners.cpp", "source": SPINNER_SOURCE})
        return client, root

    def test_build_and_load_are_refused_while_the_preference_is_off_and_no_method_sets_it(self) -> None:
        # Decision 29: native code runs only with the user's permission, which automation can neither give nor reach.
        client, _ = self.open_native_project()
        self.assertFalse(client.call("native.status")["allowed"])
        for method in ("native.build", "native.load"):
            with self.assertRaises(engine_client.EngineError) as refused:
                client.call(method)
            self.assertEqual(refused.exception.error_code, "PermissionDenied", method)
        discovered = json.dumps(client.call("rpc.discover", {}))
        self.assertNotIn("allowNativeCode", discovered)
        self.assertNotIn("AllowNativeCode", discovered)
        # The .eproj has no such member: a non-strict editor drops it and names it in its warnings (a --strict one
        # refuses it), and the project's settings never hold it.
        patched = client.call("project.setSettings", {"patch": {"AllowNativeCode": True}})
        self.assertTrue(any(warning.startswith("/patch/AllowNativeCode: ") for warning in patched["warnings"]),
                        patched["warnings"])
        self.assertNotIn("AllowNativeCode", json.dumps(client.call("project.getSettings")))
        self.assertFalse(client.call("native.status")["allowed"])
        # The editor's own writes of user://Editor.json (the recent projects) never add the preference.
        preferences = self.user_data / app_name() / "Editor.json"
        if preferences.exists():
            self.assertNotIn("AllowNativeCode", preferences.read_text(encoding="utf-8"))

    def test_module_builds_loads_and_its_systems_run_in_play(self) -> None:
        # Decisions 30 to 32: with the preference on, native.build compiles the module with the first-party settings,
        # native.load registers it, native.setComponents puts its component on an entity, and in play its system turns
        # that entity every tick; the source hash the editor reports is the one Scripts/Lib/native_build.py computes.
        self.allow_native_code()
        client, root = self.open_native_project()
        status = client.call("native.status")
        self.assertTrue(status["allowed"])
        self.assertEqual(status["sources"], ["Native/Spinners.cpp"])
        api_header = REPOSITORY_ROOT / native_build.API_HEADER
        self.assertEqual(status["sourceHash"], native_build.source_hash(root, automation_config(), api_header))
        built = self.build(client)
        self.assertTrue((root / built["library"]).is_file())
        loaded = client.call("native.load")
        self.assertEqual([component["registryName"] for component in loaded["components"]], ["Native.Spinner"])
        self.assertEqual([system["name"] for system in loaded["systems"]], ["Spin"])
        client.call("entity.create", {"name": "Wheel"})
        client.call("native.setComponents",
                    {"entity": "/Wheel", "components": {"Native.Spinner": {"DegreesPerSecond": 180}}})
        client.call("play.start", {"mode": "Play", "lockstep": True})
        before = client.call("entity.get", {"entity": "/Wheel"})["entity"]["components"]["Transform"]["Rotation"]
        client.call("play.step", {"ticks": 30})
        after = client.call("entity.get", {"entity": "/Wheel"})["entity"]["components"]["Transform"]["Rotation"]
        self.assertNotEqual(before, after)
        client.call("play.stop")

    def test_build_reports_a_source_that_is_not_clang_format_clean_as_a_warning(self) -> None:
        # Decision 35 and the native test game's friction NT-02: the repository's format check fails the gate on a
        # native source that is not clang-format clean, which a builder working through automation cannot run, so
        # native.build reports it as a NATIVE_FORMAT_WARNING at its first differing line, in the repository's style
        # although the test's project lies outside the repository, and the build still succeeds; native.status keeps it
        # with the build's other findings.
        self.allow_native_code()
        client, _ = self.open_editor_with_scene("NativeGame")
        client.call("native.write", {"path": "Native/Spinners.cpp", "source": MISINDENTED_SOURCE})
        built = self.build(client)

        def format_warnings(diagnostics: list[dict]) -> list[tuple[str, str, int]]:
            return [(diagnostic["severity"], diagnostic["file"], diagnostic["line"]) for diagnostic in diagnostics
                    if diagnostic["code"] == native_build.FORMAT_WARNING]

        expected = [("Warning", "Native/Spinners.cpp", MISINDENTED_LINE)]
        self.assertEqual(format_warnings(built["diagnostics"]), expected)
        self.assertEqual(format_warnings(client.call("native.status")["lastBuildDiagnostics"]), expected)

    def test_reload_keeps_an_unchanged_scene_and_migrates_a_changed_layout(self) -> None:
        # Decision 31 (the milestone's acceptance): reloading an unchanged module leaves the scene byte-identical, and a
        # reload with a changed layout migrates its native components by field name.
        self.allow_native_code()
        client, root = self.open_native_project()
        self.build(client)
        client.call("native.load")
        client.call("entity.create", {"name": "Wheel"})
        client.call("native.setComponents",
                    {"entity": "/Wheel", "components": {"Native.Spinner": {"DegreesPerSecond": 30}}})
        client.call("scene.save")
        saved = (root / "Assets/Scenes/Main.scene").read_bytes()
        self.build(client)
        unchanged = client.call("native.load")
        self.assertTrue(unchanged["reloaded"])
        self.assertFalse(unchanged["sceneChanged"])
        client.call("scene.save")
        self.assertEqual((root / "Assets/Scenes/Main.scene").read_bytes(), saved)

        client.call("native.write", {"path": "Native/Spinners.cpp", "source": RENAMED_SOURCE})
        self.assertFalse(client.call("native.status")["loadedCurrent"])
        self.build(client)
        changed = client.call("native.load")
        self.assertTrue(changed["layoutChanged"])
        self.assertTrue(changed["sceneChanged"])
        components = client.call("native.getComponents", {"entity": "/Wheel"})["components"]
        self.assertEqual(components["Native.Spinner"]["Speed"], 30)

    def test_scene_reads_report_native_components_as_the_scene_holds_them(self) -> None:
        # The native test game's friction NT-07: scene.tree lists an entity's Native.<Name> components after its
        # built-ins, in the entries and the outline; entity.get ("all", the default) and scene.query's select carry
        # their JSON as native.getComponents reads it; and a Native.<Name> names one in entity.get's components and in
        # scene.query's where.component and select, in the edit scene and in play.
        self.allow_native_code()
        client, _ = self.open_native_project()
        self.build(client)
        client.call("native.load")
        client.call("entity.create", {"name": "Wheel"})
        client.call("entity.create", {"name": "Plain"})
        client.call("native.setComponents",
                    {"entity": "/Wheel", "components": {"Native.Spinner": {"DegreesPerSecond": 45}}})
        spinner = client.call("native.getComponents", {"entity": "/Wheel"})["components"]["Native.Spinner"]
        self.assertEqual(spinner["DegreesPerSecond"], 45)

        entries = client.call("scene.tree", {"format": "Json"})["entities"]
        self.assertEqual({entry["name"]: entry["components"] for entry in entries},
                         {"Wheel": ["Transform", "Native.Spinner"], "Plain": ["Transform"]})
        self.assertRegex(client.call("scene.tree")["text"], r"Wheel  [0-9a-f]{8}  Transform Native\.Spinner  ")
        wheel = client.call("entity.get", {"entity": "/Wheel"})["entity"]["components"]
        self.assertEqual(sorted(wheel), ["Native.Spinner", "Transform"])
        self.assertEqual(wheel["Native.Spinner"], spinner)
        selected = client.call("entity.get", {"entity": "/Wheel", "components": ["Native.Spinner"]})
        self.assertEqual(selected["entity"]["components"], {"Native.Spinner": spinner})
        query = client.call("scene.query", {"where": {"component": "Native.Spinner"}, "select": ["Native.Spinner"]})
        self.assertEqual([(match["name"], match["components"]) for match in query["entities"]],
                         [("Wheel", {"Native.Spinner": spinner})])
        everything = client.call("scene.query", {"where": {"name": "Wheel"}, "select": ["all"]})
        self.assertEqual(everything["entities"][0]["components"], wheel)

        # In play the reads see the play scene's native data as native.getComponents does.
        client.call("play.start", {"mode": "Play", "lockstep": True})
        client.call("play.step", {"ticks": 2})
        played = client.call("native.getComponents", {"entity": "/Wheel", "target": "Play"})["components"]
        read = client.call("entity.get", {"entity": "/Wheel", "components": ["Native.Spinner"], "target": "Play"})
        self.assertEqual(read["entity"]["components"], played)
        client.call("play.stop")

    def test_native_sources_are_written_with_provenance_and_read_back(self) -> None:
        # Decisions 32 and 35: a builder writes the module's sources through automation, so the provenance audit covers
        # them like every authored file.
        client, root = self.open_native_project()
        self.assertEqual(client.call("native.read", {"path": "Native/Spinners.cpp"})["source"], SPINNER_SOURCE)
        provenance = json.loads((root / "Automation" / "Provenance.json").read_text(encoding="utf-8"))
        entries = {entry["Path"]: entry for entry in provenance["Entries"]}
        self.assertEqual(entries["Native/Spinners.cpp"]["Method"], "native.write")
        for refused in ("Assets/Spinners.cpp", "Native/Notes.txt", "Native/../Assets/Spinners.cpp"):
            with self.assertRaises(engine_client.EngineError) as invalid:
                client.call("native.write", {"path": refused, "source": ""})
            self.assertEqual(invalid.exception.error_code, "InvalidArgument", refused)

    def test_export_of_a_native_game_links_its_module_and_runs_it(self) -> None:
        # Decision 33: the export of a game with Native/ builds its Runtime with the module linked; the smoke test then
        # runs the exported game, and in the exported game's own session the module's system turns the Wheel, with no
        # library loaded (the Runtime's automation subset reads its rotation, as test_runtime.py reads an exported
        # game). The export runs in the configuration the suite's editor was built in, whose RuntimeCore and Engine
        # libraries the native Runtime links, and archives that executable's PDB and linker map below Library/.
        self.allow_native_code()
        client, root = self.open_native_project()
        self.build(client)
        client.call("native.load")
        client.call("entity.create", {"name": "Wheel"})
        client.call("native.setComponents", {"entity": "/Wheel", "components": {"Native.Spinner": {}}})
        client.call("scene.save")
        client.call("project.setSettings", {"patch": {"StartScene": "Assets/Scenes/Main.scene",
                                                      "Export": {"BuildScenes": ["Assets/Scenes/Main.scene"]}}})
        config = automation_config()
        exported = client.call("project.export", {"config": config, "smokeTest": True},
                               timeout=self.declared_timeout(client, "project.export"))
        self.assertTrue(exported["nativeModule"])
        self.assertIn("NativeBuild", [timing["phase"] for timing in exported["phaseTimings"]])
        self.assertEqual(exported["smokeTestExitCode"], 0)
        # No warning, except the one the exporter gives when bin/'s Runtime is another build of this engine version
        # than the editor (Docs/Decisions/0079-phase-11-setup-follow-ups.md, the p11s-tools record), which depends on
        # which projects were last built: exactly one when the two build ids differ.
        runtime_build = (runtime_executable(config).parent / "BuildId.txt").read_text(encoding="utf-8").strip()
        editor_build = client.call("session.info", {})["build"]
        self.assertEqual([warning for warning in exported["warnings"] if "BuildId.txt" not in warning], [])
        self.assertEqual(sum("BuildId.txt" in warning for warning in exported["warnings"]),
                         int(runtime_build != editor_build), exported["warnings"])
        symbols = root / "Library" / "Native" / "Symbols" / config
        self.assertEqual(sorted(path.name for path in symbols.iterdir()), ["Runtime.map", "Runtime.pdb"])

        arguments = ["--headless", "--automation", "--paused", "--renderer", "none"]
        game = engine_client.launch_editor(Path(exported["executable"]), arguments, self.directory / "ExportedGame",
                                           "NativeGame")
        self.editors.append(game)
        played = self.connect(game)

        def wheel_rotation() -> list[float]:
            entity = played.call("entity.get", {"entity": "/Wheel", "components": ["Transform"]})["entity"]
            return entity["components"]["Transform"]["Rotation"]

        before = wheel_rotation()
        played.call("play.step", {"ticks": 30, "render": "none"})
        self.assertNotEqual(wheel_rotation(), before)
        played.call("session.shutdown")
        self.assertEqual(game.wait(), EXIT_SUCCESS, game.output())


if __name__ == "__main__":
    unittest.main()
