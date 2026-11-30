"""Compact tool schemas (Docs/Architecture.md §13.8 "Compact tool schemas", Roadmap M4)."""

from __future__ import annotations

import json
import sys
import unittest
from pathlib import Path

MCP_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(MCP_ROOT))

from engine_mcp import server  # noqa: E402

# The proxied tools of §13.8 that exist so far: M4's, M5's screenshot tools, registered at the M4/M5 merge
# (Docs/Decisions/0009-m5-decisions.md decision 33), and M6's asset, prefab and entity_bounds tools
# (Docs/Decisions/0010-m6-decisions.md decision 20), and M7's play, input and export tools
# (Docs/Decisions/0012-m7-decisions.md decisions 4, 8 and 14), plus M13's script, replay and test tools, and M16's
# project_upgrade (Docs/Decisions/0026-m16-contract.md, friction S3-09), M17's asset_get_properties
# (Docs/Decisions/0027-m17-contract.md, friction F11), M19's input_read_replay (Docs/Decisions/0030-m19-contract.md
# decision 14) and seven native tools (decision 32), M20's scene_list, scene_activate and scene_close
# (Docs/Decisions/0031-m20-contract.md decision 14), M21's tilemap_paint (Docs/Decisions/0032-m21-contract.md
# decision 26), M22's ui_tree and ui_create_widget (Docs/Decisions/0033-m22-contract.md decisions 8 and 32), M23's
# animation_preview (Docs/Decisions/0034-m23-contract.md decision 32), M24's graph tools (Docs/Decisions/
# 0035-m24-contract.md decisions 12 and 14), M26's lighting_bake, terrain_edit and terrain_import_heightmap
# (Docs/Decisions/0037-m26-contract.md decisions 8, 20 and 23), M28's savedata_get, savedata_set and savedata_clear
# (Docs/Decisions/0043-m28-game-services.md decision 8), M30's navigation_bake (Docs/Decisions/
# 0045-m30-navigation.md decision 8) and M49's foliage_edit (Docs/Decisions/0068-m49-scatter.md decision 3C).
PROXIED_TOOLS = {
    "project_create", "project_open", "project_save", "project_get_settings", "project_set_settings",
    "project_validate", "project_export", "project_upgrade",
    "scene_new", "scene_open", "scene_save", "scene_tree", "scene_query", "scene_diff", "scene_list", "scene_activate",
    "scene_close", "entity_create", "entity_get",
    "entity_update", "entity_destroy", "entity_duplicate", "entity_reparent", "entity_bounds", "component_list",
    "component_schema", "edit_batch", "edit_undo", "edit_redo", "log_read", "docs_get", "viewport_screenshot",
    "editor_screenshot", "asset_list", "asset_import", "asset_create", "asset_get_properties",
    "asset_set_properties", "asset_move",
    "asset_delete", "prefab_create", "prefab_instantiate", "prefab_apply", "play_start", "play_stop", "play_step",
    "input_inject", "input_read_replay", "input_record", "input_replay", "play_wait_for", "script_create",
    "script_read",
    "script_write", "script_check", "script_errors", "script_eval", "test_run",
    "native_build", "native_get_components", "native_load", "native_read", "native_set_components", "native_status",
    "native_write", "tilemap_paint",
    "ui_tree", "ui_create_widget",
    "animation_preview",
    "graph_create", "graph_read", "graph_nodes", "graph_add_node", "graph_remove_nodes", "graph_connect",
    "graph_disconnect", "graph_set_values", "graph_set_members", "graph_live_values",
    "lighting_bake",
    "terrain_edit", "terrain_import_heightmap",
    "savedata_get", "savedata_set", "savedata_clear",
    "navigation_bake",
    "foliage_edit",
}
MAX_SCHEMA_BYTES = 4096


def schema_keywords(value: object) -> set[str]:
    """Every member name used anywhere in a JSON value (so descriptions that mention a keyword do not count)."""
    names: set[str] = set()
    children: list[object] = []
    if isinstance(value, dict):
        names.update(str(name) for name in value)
        children = list(value.values())
    elif isinstance(value, list):
        children = value
    for child in children:
        names |= schema_keywords(child)
    return names


class SchemaTests(unittest.TestCase):
    def test_tool_schemas_are_compact(self) -> None:
        tools = server.load_catalog()
        self.assertEqual({tool.name for tool in tools}, PROXIED_TOOLS)
        for tool in tools:
            with self.subTest(tool=tool.name):
                text = json.dumps(tool.input_schema)
                keywords = schema_keywords(tool.input_schema)
                self.assertNotIn("$defs", keywords)
                self.assertNotIn("$ref", keywords)
                self.assertLess(len(text.encode("utf-8")), MAX_SCHEMA_BYTES)
                self.assertTrue(tool.description)
        entity_create = next(tool for tool in tools if tool.name == "entity_create")
        components = entity_create.input_schema["properties"]["components"]
        self.assertEqual(components["type"], "object")
        self.assertIn("component_schema", components["description"])
        for name, schema in server.local_tool_schemas().items():
            with self.subTest(tool=name):
                self.assertIn(name, server.LOCAL_TOOL_NAMES)
                self.assertEqual(schema["type"], "object")

    def test_editor_launch_offers_every_project_template_and_recovery(self) -> None:
        # editor_launch {create} is the bridge's way to create a project, so it accepts exactly project.create's
        # templates.
        tools = server.load_catalog()
        project_create = next(tool for tool in tools if tool.name == "project_create")
        templates = project_create.input_schema["properties"]["template"]["enum"]
        self.assertIn("Basic3D", templates)
        launch = server.local_tool_schemas()["editor_launch"]["properties"]
        self.assertEqual(launch["template"]["enum"], templates)
        self.assertEqual(server.local_tool_schemas(server.project_templates(tools)), server.local_tool_schemas())
        self.assertEqual(launch["recover"]["type"], "boolean")
        self.assertEqual(server.project_templates([]), ["Empty"])


if __name__ == "__main__":
    unittest.main()
