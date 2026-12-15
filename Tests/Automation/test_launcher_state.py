"""The launcher state (Docs/Architecture.md §12.1, Roadmap M4): an editor without --project offers only session.*,
rpc.discover, docs.get, project.create and project.open."""

from __future__ import annotations

import unittest

from harness import AutomationTestCase, engine_client

LAUNCHER_METHODS = ("docs.get", "project.create", "project.open", "rpc.discover", "session.hello", "session.info",
                    "session.shutdown")


class LauncherStateTests(AutomationTestCase):
    def test_launcher_state_allows_only_project_methods(self) -> None:
        editor = self.start_editor()
        client = self.connect(editor)
        self.assertFalse(client.hello["project"]["open"])
        # M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3I): no project, no version.
        self.assertEqual({key: client.hello["project"][key] for key in ("version", "label", "development")},
                         {"version": "", "label": "", "development": False})
        client.call("session.info")
        client.call("docs.get")
        # The whole catalogue is over the offload threshold, so it arrives as a file (§13.4 bounded output).
        methods = engine_client.load_offloaded(client.call("rpc.discover"))["methods"]
        for method in methods:
            name = method["name"]
            self.assertEqual(method["availableInLauncher"], name in LAUNCHER_METHODS, name)
        for name in ("scene.tree", "entity.create", "project.info", "component.list", "log.read", "edit.undo",
                     "debug.stall"):
            with self.assertRaises(engine_client.EngineError, msg=name) as raised:
                client.call(name, {})
            self.assert_engine_error(raised.exception, engine_client.INVALID_STATE, "InvalidState")
            self.assertIn("no project open", raised.exception.detail)
        self.create_project(client)
        self.assertTrue(client.call("project.info")["project"]["name"])
        project = client.call("session.info")["project"]
        self.assertTrue(project["open"])
        # M71 (decision 3I): the editor names the open project's Export.Version as a development build, without a label.
        self.assertEqual((project["version"], project["label"], project["development"]), ("1.0.0", "", True))
        # An edit evaluation (of the open scene) reads the open project's version too, as it stands after
        # project.setSettings (decision 3G).
        client.call("scene.new", {"path": "Assets/Scenes/Main.scene"})
        read = ("local g = Application.GetGameVersion() "
                "return {g.Version, g.Label, g.Development, g.Major, g.Minor, g.Patch}")
        self.assertEqual(client.call("script.eval", {"context": "edit", "code": read})["value"],
                         ["1.0.0", "", True, 1, 0, 0])
        client.call("project.setSettings", {"patch": {"Export": {"Version": "0.3.0"}}})
        self.assertEqual(client.call("script.eval", {"context": "edit", "code": read})["value"],
                         ["0.3.0", "", True, 0, 3, 0])


if __name__ == "__main__":
    unittest.main()
