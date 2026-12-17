"""M13 test discovery, structured results and verified test-run recording."""

from __future__ import annotations

import json
import unittest
from pathlib import Path

from harness import AutomationTestCase, engine_client


class ScriptTestRunnerTests(AutomationTestCase):
    def configure_suite(self, client: engine_client.EngineClient, source: str) -> None:
        client.call("script.write", {"path": "Assets/Tests/Automation.test.luau", "source": source})
        client.call("scene.save")
        client.call("project.setSettings", {"patch": {"Testing": {"Suites": [{
            "Script": "Assets/Tests/Automation.test.luau", "Scene": "Assets/Scenes/Main.scene",
            "Modes": ["Editor"], "Parameters": {"level": 3}}]}}})

    def test_test_run_reports_failures_with_locations(self) -> None:
        client, _ = self.open_editor_with_scene()
        self.configure_suite(client, 'return Test.Suite("Failures", function()\n'
                             'Test.Case("two failures", function()\n'
                             'Test.Expect(false, "first")\n'
                             'Test.Expect(false, "second")\nend)\n'
                             'Test.Case("continues", function() Test.Expect(true) end)\nend)')
        listed = client.call("test.list")
        cases = listed["suites"][0]["cases"]
        self.assertEqual([case["name"] for case in cases], ["two failures", "continues"])
        self.assertEqual(cases[0]["line"], 2)
        result = engine_client.load_offloaded(client.call("test.run", timeout=120.0))
        self.assertFalse(result["passed"])
        self.assertEqual([case["status"] for case in result["cases"]], ["failed", "passed"])
        failed = result["cases"][0]
        self.assertEqual((failed["message"], failed["file"], failed["line"]),
                         ("first", "Assets/Tests/Automation.test.luau", 3))
        self.assertEqual([row["line"] for row in failed["failures"]], [3, 4])
        self.assertTrue(Path(result["jsonPath"]).is_file())
        self.assertTrue(Path(result["junitPath"]).is_file())
        saved = json.loads(Path(result["jsonPath"]).read_text(encoding="utf-8"))
        self.assertEqual(saved["cases"], result["cases"])
        self.assertIn("second", Path(result["junitPath"]).read_text(encoding="utf-8"))
        self.assertEqual(client.call("play.state")["state"], "Edit")

    def test_test_run_refuses_a_dirty_open_scene_that_a_selected_suite_uses(self) -> None:
        # Docs/Decisions/0027-m17-contract.md decision 3, A2 (M17 map GTF-04): test.run plays the saved scene file, so a
        # run while the suite's scene was open with unsaved changes silently tested what the editor no longer showed.
        client, _ = self.open_editor_with_scene()
        self.configure_suite(client, 'return Test.Suite("Dirty", function()\n'
                             'Test.Case("sees the edit", function()\n'
                             'Test.Expect(Scene.FindByName("Unsaved") ~= nil)\n'
                             'end)\n'
                             'end)')
        client.call("entity.create", {"name": "Unsaved"})
        with self.assertRaises(engine_client.EngineError) as refused:
            client.call("test.run", timeout=120.0)
        self.assert_engine_error(refused.exception, engine_client.INVALID_STATE, "InvalidState")
        self.assertIn("'Assets/Scenes/Main.scene' is open with unsaved changes", refused.exception.detail)
        self.assertIn("the selected suite 'Dirty' plays its saved file", refused.exception.detail)
        self.assertEqual(refused.exception.data["hint"], "scene.save first; test runs play the saved scene file")
        self.assertEqual(client.call("play.state")["state"], "Edit")
        # Saved, the suite plays what the editor shows.
        client.call("scene.save")
        result = engine_client.load_offloaded(client.call("test.run", timeout=120.0))
        self.assertTrue(result["passed"])
        self.assertEqual([case["status"] for case in result["cases"]], ["passed"])

    def test_a_filtered_run_resolves_only_the_suites_its_filter_selects(self) -> None:
        # ADR 0038, friction F03: test.run {filter: "Logic/"} was refused with NotFound for a scene that only a suite
        # the filter leaves out names. A filtered run resolves only the suites its filter selects; an unfiltered run, or
        # one whose filter selects the suite naming the missing scene, is still refused.
        client, _ = self.open_editor_with_scene()
        client.call("script.write", {"path": "Assets/Tests/Logic.test.luau", "source": (
            'return Test.Suite("Logic", function()\n'
            'Test.Case("adds", function() Test.Expect(1 + 1 == 2) end)\nend)')})
        client.call("script.write", {"path": "Assets/Tests/Level2.test.luau", "source": (
            'return Test.Suite("Autopilot.Level2", function()\n'
            'Test.Case("reaches the goal", function() Test.Expect(true) end)\nend)')})
        client.call("project.setSettings", {"patch": {"Testing": {"Suites": [
            {"Script": "Assets/Tests/Level2.test.luau", "Scene": "Assets/Scenes/Level2.scene", "Modes": ["Editor"]},
            {"Script": "Assets/Tests/Logic.test.luau", "Scene": "", "Modes": ["Editor"]}]}}})
        result = engine_client.load_offloaded(client.call("test.run", {"filter": "Logic/"}, timeout=120.0))
        self.assertTrue(result["passed"], result)
        self.assertEqual([(case["suite"], case["status"]) for case in result["cases"]], [("Logic", "passed")])
        for params in ({}, {"filter": "Autopilot.Level2"}):
            with self.subTest(params=params):
                with self.assertRaises(engine_client.EngineError) as refused:
                    client.call("test.run", params, timeout=120.0)
                self.assert_engine_error(refused.exception, engine_client.NOT_FOUND, "NotFound")
                self.assertIn("Assets/Scenes/Level2.scene", refused.exception.detail)
        self.assertEqual(client.call("play.state")["state"], "Edit")

    def test_test_run_returns_inline_and_names_the_failing_case(self) -> None:
        # Docs/Decisions/0026-m16-contract.md, friction S1-02: the coverage counters made every result too large to
        # send, and the offloaded summary hid the failures. Without coverage asked for, a run comes back inline.
        client, _ = self.open_editor_with_scene()
        cases = "".join(f'Test.Case("case {index}", function() Test.Expect(true) end)\n' for index in range(19))
        self.configure_suite(client, 'return Test.Suite("Inline", function()\n' + cases
                             + 'Test.Case("fails", function() Test.Expect(false, "expected failure") end)\nend)')
        result = client.call("test.run", timeout=120.0)
        self.assertNotIn("truncated", result)
        self.assertFalse(result["passed"])
        self.assertEqual(result["failedCases"], ["Inline/fails"])
        counts = result["counts"]
        self.assertEqual((counts["total"], counts["passed"], counts["failed"]), (20, 19, 1))
        self.assertEqual(result["coverage"]["counters"], [])
        report = json.loads(Path(result["jsonPath"]).read_text(encoding="utf-8"))
        self.assertTrue(report["coverage"]["counters"])
        self.assertEqual(report["cases"], result["cases"])
        covered = engine_client.load_offloaded(client.call("test.run", {"coverage": True}, timeout=120.0))
        self.assertEqual(covered["coverage"]["counters"], report["coverage"]["counters"])

    def test_reports_outlive_later_runs_and_offloaded_results(self) -> None:
        # Friction S1-03: an offloaded result once took the name of the previous run's JSON report and replaced it
        # (project:// left a .bak), and shutting down deleted the reports.
        editor = self.start_editor()
        client = self.connect(editor)
        root = self.create_project(client)
        client.call("scene.new", {"path": "Assets/Scenes/Main.scene"})
        self.configure_suite(client, 'return Test.Suite("Reports", function()\n'
                             'Test.Case("first", function() Test.Expect(true) end)\nend)')
        first = client.call("test.run", timeout=120.0)
        first_report = Path(first["jsonPath"]).read_bytes()
        discovered = client.call("rpc.discover")
        self.assertTrue(discovered["truncated"])
        second = client.call("test.run", timeout=120.0)
        names = [Path(path).name for path in (first["junitPath"], first["jsonPath"], discovered["path"],
                                               second["junitPath"], second["jsonPath"])]
        self.assertEqual(len(set(names)), 5, names)
        self.assertEqual(Path(first["jsonPath"]).read_bytes(), first_report)
        self.assertEqual(json.loads(first_report.decode("utf-8"))["cases"], first["cases"])
        out = root / "Library" / "Automation" / "Out"
        self.assertEqual(sorted(path.name for path in out.iterdir() if path.name.endswith(".bak")), [])
        client.call("session.shutdown", {"force": True})
        self.assertEqual(editor.wait(), 0)
        # The offloaded result goes with its editor; the reports stay.
        self.assertFalse(Path(discovered["path"]).exists())
        for path in (first["jsonPath"], first["junitPath"], second["jsonPath"], second["junitPath"]):
            self.assertTrue(Path(path).is_file(), path)

    def test_test_run_record_writes_replay(self) -> None:
        client, root = self.open_editor_with_scene()
        self.configure_suite(client, 'return Test.Suite("Recorded", function()\n'
                             'Test.Case("wait", function() Test.WaitTicks(3) end)\nend)')
        path = "Assets/Tests/Replays/Recorded.replay"
        result = engine_client.load_offloaded(client.call(
            "test.run", {"filter": "rEcOrDeD/wAiT", "record": path}, timeout=120.0))
        self.assertTrue(result["passed"], result)
        self.assertEqual(result["recordingPath"], path)
        self.assertTrue((root / path).is_file())
        playback = client.call("input.replay", {"path": path, "verify": True, "strictHash": True})
        self.assertTrue(playback["hashMatched"])
        self.assertEqual(playback["stateHash"], result["suites"][0]["finalStateHash"])
        # M16 friction S3-03: the recording block describes the replay written; with no input there is nothing to check,
        # and without expect it carries no expectations (Docs/Decisions/0030-m19-contract.md decision 6) and no warning.
        # M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3E): it names the divergence
        # form the replay records, a sketch by default.
        recorded = json.loads((root / path).read_text(encoding="utf-8"))
        self.assertEqual(result["recording"], {
            "path": path, "formatVersion": recorded["Version"], "ticks": recorded["FinalTick"], "events": 0,
            "checkpoints": 0, "finalStateHash": recorded["FinalStateHash"],
            "inputCheck": {"ran": False, "divergedAtTick": 0}, "expectations": 0, "warnings": [], "replaced": None,
            "divergence": "Sketch"})
        plain = engine_client.load_offloaded(client.call("test.run", {"filter": "Recorded"}, timeout=120.0))
        self.assertIsNone(plain["recording"])

    def test_record_captures_test_inject_and_parameters(self) -> None:
        client, root = self.open_editor_with_scene()
        client.call("project.setSettings", {"patch": {"Input": {"Actions": {
            "Jump": {"Type": "Button", "Bindings": ["Key.Space"]}}}}})
        # The scene reacts to the injected key, so the recording's outcome depends on its input, which the recording's
        # input check requires (M16 friction S2-01, FX-4).
        client.call("script.write", {"path": "Assets/Scripts/Hopper.luau", "source":
                    "local Hopper = {}\nfunction Hopper.OnFixedUpdate(self: any, dt: number)\n"
                    "\tif Input.IsKeyDown(\"A\") then\n\t\tself.Entity.Transform:Translate(vector.create(0, 1, 0))\n"
                    "\tend\nend\nreturn Script.Define(\"Hopper\", Hopper)\n"})
        client.call("entity.create", {"name": "Hopper", "components": {
            "Script": {"Scripts": [{"Script": "Assets/Scripts/Hopper.luau"}]}}})
        self.configure_suite(client, 'return Test.Suite("Inputs", function()\n'
                             'Test.Case("inject", function()\n'
                             'Test.ExpectEqual(Scene.GetLoadParameters().level, 3)\n'
                             'Test.InjectKey("A", "Tap")\n'
                             'Test.InjectAction("Jump", "Tap")\n'
                             'Test.WaitTicks(4)\nend)\nend)')
        path = "Assets/Tests/Replays/Inputs.replay"
        result = engine_client.load_offloaded(client.call(
            "test.run", {"record": path}, timeout=120.0))
        self.assertTrue(result["passed"], result)
        recorded = json.loads((root / path).read_text(encoding="utf-8"))
        self.assertEqual(recorded["Parameters"], {"level": 3})
        events = recorded["Events"]
        keys = [event for event in events if event["Type"] == "Key"]
        actions = [event for event in events if event["Type"] == "Action"]
        self.assertEqual([(event["Key"], event["State"]) for event in keys], [("A", "Down"), ("A", "Up")])
        self.assertEqual([(event["Name"], event["State"]) for event in actions], [("Jump", "Down"), ("Jump", "Up")])
        self.assertEqual(keys[1]["Tick"], keys[0]["Tick"] + 1)
        self.assertTrue(client.call("input.replay", {"path": path, "verify": True, "strictHash": True})["passed"])
        # M16 friction S3-03: the recording block; the run without input differed only at the final tick (no checkpoint
        # in a recording this short), where the Hopper had not moved.
        recording = result["recording"]
        self.assertEqual((recording["path"], recording["events"], recording["checkpoints"], recording["ticks"]),
                         (path, len(events), len(recorded["Checkpoints"]), recorded["FinalTick"]))
        self.assertEqual(recording["finalStateHash"], recorded["FinalStateHash"])
        self.assertEqual(recording["inputCheck"], {"ran": True, "divergedAtTick": recorded["FinalTick"]})

    def test_a_recording_reports_its_suite_tick_and_three_runs_and_a_replay_its_tick(self) -> None:
        # Skerries' brief S20: a long recording ran past the MCP bridge's fixed timeout with nothing to show it still
        # worked. test.run's $/progress names the recorded suite, its tick and which of the recording's three runs it is
        # in; each run begins in a frame of its own, so a client hears all three. input.replay's names the replay.
        client, root = self.open_editor_with_scene()
        client.call("script.write", {"path": "Assets/Scripts/Hopper.luau", "source":
                    "local Hopper = {}\nfunction Hopper.OnFixedUpdate(self: any, dt: number)\n"
                    "\tif Input.IsKeyDown(\"A\") then\n\t\tself.Entity.Transform:Translate(vector.create(0, 1, 0))\n"
                    "\tend\nend\nreturn Script.Define(\"Hopper\", Hopper)\n"})
        client.call("entity.create", {"name": "Hopper", "components": {
            "Script": {"Scripts": [{"Script": "Assets/Scripts/Hopper.luau"}]}}})
        self.configure_suite(client, 'return Test.Suite("Record.Hops", function()\n'
                             'Test.Case("hop", function()\n'
                             'Test.InjectKey("A", "Down"); Test.WaitTicks(70)\n'
                             'Test.InjectKey("A", "Up"); Test.WaitTicks(9)\nend)\nend)')
        path = "Assets/Tests/Replays/Hops.replay"
        reports: list[dict] = []
        result = engine_client.load_offloaded(client.call("test.run", {"record": path}, timeout=120.0,
                                                          progress=reports.append))
        self.assertTrue(result["passed"], result)
        stages = [report["stage"] for report in reports]
        self.assertEqual([stage for index, stage in enumerate(stages) if index == 0 or stages[index - 1] != stage],
                         ["record", "verify", "inputCheck"])
        first = reports[0]
        self.assertEqual([first[key] for key in ("method", "subject", "tick", "step", "steps", "runs")],
                         ["test.run", "Record.Hops", 0, 1, 1, 0])
        work = [report["work"] for report in reports]
        self.assertEqual(work, sorted(set(work)), "the work grows with every report")
        for report in reports[stages.index("verify"):]:
            self.assertEqual((report["subject"], report["finalTick"], report["runs"]),
                             ("Record.Hops", result["recording"]["ticks"], 3))
            self.assertTrue(report["message"])
        self.assertTrue((root / path).is_file())

        reports.clear()
        playback = client.call("input.replay", {"path": path, "verify": True, "strictHash": True},
                               progress=reports.append)
        self.assertTrue(playback["passed"])
        self.assertEqual({report["stage"] for report in reports}, {"replay"})
        self.assertEqual((reports[0]["subject"], reports[0]["tick"], reports[0]["finalTick"]),
                         (path, 0, result["recording"]["ticks"]))

    def test_record_over_an_existing_replay_reports_whether_it_equals_the_replaced_file(self) -> None:
        # ADR 0038, friction F20: re-recording gave no sign of whether the new replay differed from the file it
        # replaced; the recording block's replaced says it.
        client, root = self.open_editor_with_scene()
        client.call("script.write", {"path": "Assets/Scripts/Hopper.luau", "source":
                    "local Hopper = {}\nfunction Hopper.OnFixedUpdate(self: any, dt: number)\n"
                    "\tif Input.IsKeyDown(\"A\") then\n\t\tself.Entity.Transform:Translate(vector.create(0, 1, 0))\n"
                    "\tend\nend\nreturn Script.Define(\"Hopper\", Hopper)\n"})
        client.call("entity.create", {"name": "Hopper", "components": {
            "Script": {"Scripts": [{"Script": "Assets/Scripts/Hopper.luau"}]}}})

        def record(held: int) -> dict | None:
            self.configure_suite(client, 'return Test.Suite("Hops", function()\n'
                                 'Test.Case("hop", function()\n'
                                 f'Test.InjectKey("A", "Down"); Test.WaitTicks({held})\n'
                                 f'Test.InjectKey("A", "Up"); Test.WaitTicks({79 - held})\nend)\nend)')
            result = engine_client.load_offloaded(client.call(
                "test.run", {"record": "Assets/Tests/Replays/Hops.replay"}, timeout=120.0))
            self.assertTrue(result["passed"], result)
            self.assertEqual(result["recording"]["checkpoints"], 1)
            return result["recording"]["replaced"]

        self.assertIsNone(record(70))
        self.assertEqual(record(70), {"checkpointsEqual": True, "finalHashEqual": True})
        # The key held past the checkpoint at tick 60: the checkpoint is the same, the end is not.
        self.assertEqual(record(75), {"checkpointsEqual": True, "finalHashEqual": False})
        # The hopper starts higher: it differs at the checkpoint and at the end.
        client.call("entity.update", {"entity": "/Hopper", "components": {"Transform": {"Translation": [0, 5, 0]}}})
        self.assertEqual(record(75), {"checkpointsEqual": False, "finalHashEqual": False})
        self.assertTrue((root / "Assets/Tests/Replays/Hops.replay").is_file())

    def test_a_recording_suite_moving_the_pointer_scrolling_and_typing_records_what_input_record_records(self) -> None:
        # M22 C22.3: Test.InjectMouseMove, Test.InjectScroll and Test.InjectText queue the events a slider drag, a
        # scroll list and a text field need, so a recording suite records the UI replay that input.record records from
        # the same events planned through play.step: the same events at the same ticks and the same final state hash.
        client, root = self.open_editor_with_scene()
        client.call("edit.batch", {"label": "Ui", "ops": [
            {"method": "entity.create", "params": {"name": "Hud", "components": {"UiCanvas": {}}}},
            {"method": "ui.createWidget", "params": {"kind": "Slider", "parent": {"$ref": "0.entity.id"}}},
            {"method": "ui.createWidget", "params": {"kind": "ScrollView", "parent": {"$ref": "0.entity.id"}}},
            {"method": "ui.createWidget", "params": {"kind": "TextInput", "parent": {"$ref": "0.entity.id"}}},
        ]})
        tree = client.call("ui.tree", {"format": "Json"})["elements"]
        slider, scroll, field = (next(element for element in tree if element["widget"] == kind)["rect"]
                                 for kind in ("Slider", "ScrollView", "TextInput"))

        def centre(rect: dict) -> tuple[float, float]:
            return rect["x"] + rect["width"] / 2, rect["y"] + rect["height"] / 2

        client.call("scene.save")
        lines = [
            'return Test.Suite("Pointer", function()',
            'Test.Case("drag, scroll and type", function()',
            f'Test.InjectMouse("Left", "Down", vector.create({slider["x"] + 1}, {centre(slider)[1]}, 0))',
            "Test.WaitTicks(1)",
            f'Test.InjectMouseMove(vector.create({slider["x"] + slider["width"] - 1}, {centre(slider)[1]}, 0))',
            "Test.WaitTicks(1)",
            'Test.InjectMouse("Left", "Up")',
            f"Test.InjectMouseMove(vector.create({centre(scroll)[0]}, {centre(scroll)[1]}, 0))",
            "Test.WaitTicks(1)",
            "Test.InjectScroll(vector.create(0, -1, 0))",
            f'Test.InjectMouse("Left", "Tap", vector.create({centre(field)[0]}, {centre(field)[1]}, 0))',
            "Test.WaitTicks(2)",
            'Test.InjectText("hi")',
            "Test.WaitTicks(2)",
            "end)",
            "end)",
        ]
        self.configure_suite(client, "\n".join(lines))
        suite_path = "Assets/Tests/Replays/Pointer.replay"
        result = engine_client.load_offloaded(client.call("test.run", {"record": suite_path}, timeout=120.0))
        self.assertTrue(result["passed"], result)
        suite_replay = json.loads((root / suite_path).read_text(encoding="utf-8"))
        types = {event["Type"] for event in suite_replay["Events"]}
        self.assertTrue({"MouseMove", "Scroll", "Text"} <= types, types)

        # The same events planned through play.step, tick for tick, recorded by input.record.
        def as_input(event: dict) -> dict:
            position = {"position": event["Position"]} if "Position" in event else {}
            converted = {"MouseButton": lambda: {"type": "mouseButton", "button": event["Button"],
                                                 "state": event["State"], **position},
                         "MouseMove": lambda: {"type": "mouseMove", "position": event["Position"]},
                         "Scroll": lambda: {"type": "scroll", "delta": event["Delta"]},
                         "Text": lambda: {"type": "text", "text": event["Text"]}}
            return converted[event["Type"]]()

        by_tick: dict[int, list[dict]] = {}
        for event in suite_replay["Events"]:
            by_tick.setdefault(event["Tick"], []).append(as_input(event))
        client.call("input.record", {"action": "start"})
        for tick in range(suite_replay["FinalTick"]):
            client.call("play.step", {"ticks": 1, "render": "none", "input": by_tick.get(tick, [])})
        planned_path = "Assets/Tests/Replays/Planned.replay"
        saved = client.call("input.record", {"action": "stop", "path": planned_path})
        planned_replay = json.loads((root / planned_path).read_text(encoding="utf-8"))
        self.assertEqual(planned_replay["Events"], suite_replay["Events"])
        self.assertEqual(saved["stateHash"], suite_replay["FinalStateHash"])

    def test_test_run_record_writes_and_verifies_its_expectations(self) -> None:
        # Docs/Decisions/0030-m19-contract.md decision 6 (A-RECEXPECT; ADR 0026 friction F10): test.run {record, expect}
        # writes the expectations into the recorded replay and verifies them with the recording's input first: a false
        # one refuses the recording and writes nothing, a satisfied one is written and counted in the recording block;
        # expect needs record.
        client, root = self.open_editor_with_scene()
        client.call("script.write", {"path": "Assets/Scripts/Paddle.luau", "source":
                    "local Paddle = {}\nfunction Paddle.OnFixedUpdate(self: any, dt: number)\n"
                    "\tif Input.IsKeyDown(\"Space\") then self.Entity.Transform:Translate(vector.create(1, 0, 0)) end\n"
                    "end\nreturn Script.Define(\"Paddle\", Paddle)\n"})
        paddle = {"Script": {"Scripts": [{"Script": "Assets/Scripts/Paddle.luau"}]}}
        client.call("entity.create", {"name": "Paddle", "components": paddle})
        self.configure_suite(client, 'return Test.Suite("Paddle", function()\n'
                             'Test.Case("move", function()\n'
                             'Test.InjectKey("Space", "Down"); Test.WaitTicks(70)\n'
                             'Test.InjectKey("Space", "Up"); Test.WaitTicks(9)\nend)\nend)')
        path = "Assets/Tests/Replays/Paddle.replay"
        with self.assertRaises(engine_client.EngineError) as refused:
            client.call("test.run", {"record": path, "expect": [
                {"tick": 40, "luau": "Scene.FindByName('Paddle').Transform.Translation.x < 1"}]}, timeout=120.0)
        self.assert_engine_error(refused.exception, engine_client.VALIDATION_FAILED, "Validation")
        self.assertFalse((root / path).exists())
        held = "Scene.FindByName('Paddle').Transform.Translation.x > 30"
        result = engine_client.load_offloaded(client.call(
            "test.run", {"record": path, "expect": [{"tick": 40, "luau": held}]}, timeout=120.0))
        self.assertTrue(result["passed"], result)
        self.assertEqual(result["recording"]["expectations"], 1)
        recorded = json.loads((root / path).read_text(encoding="utf-8"))
        self.assertEqual(recorded["Expect"], [{"Tick": 40, "Luau": held}])
        self.assertTrue(client.call("input.replay", {"path": path, "verify": True, "strictHash": True})["passed"])
        with self.assertRaises(engine_client.EngineError) as unrecorded:
            client.call("test.run", {"expect": [{"tick": 1, "luau": "true"}]})
        self.assert_engine_error(unrecorded.exception, engine_client.INVALID_PARAMS, "InvalidArgument")

    def test_test_run_rejects_missing_selection_without_writing(self) -> None:
        client, root = self.open_editor_with_scene()
        self.configure_suite(client, 'return Test.Suite("Only", function() Test.Case("pass", function() end) end)')
        path = "Assets/Tests/Replays/Unwritten.replay"
        with self.assertRaises(engine_client.EngineError) as selection:
            client.call("test.run", {"filter": "no matching case", "record": path})
        self.assert_engine_error(selection.exception, engine_client.VALIDATION_FAILED, "Validation")
        self.assertFalse((root / path).exists())
        self.assertEqual(client.call("play.state")["state"], "Edit")


if __name__ == "__main__":
    unittest.main()
