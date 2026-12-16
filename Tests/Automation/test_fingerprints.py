"""M71's entity fingerprints through automation (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md
decision 3D): play.state {fingerprints} in a lockstep session, by path and by id, in request order; the component
filter honoured; a value that moves after an entity.update of a component it covers and not of an excluded one; the
errors at their pointers; and Edit's refusal of a non-empty request."""

from __future__ import annotations

import re
import unittest

from harness import AutomationTestCase, engine_client

HEX = re.compile(r"^[0-9a-f]{16}$")


class FingerprintTests(AutomationTestCase):
    def build_scene(self, client: engine_client.EngineClient) -> str:
        """A citizen (a root with a tinted part) and a crate; returns the crate's id."""
        client.call("entity.create", {"name": "Citizen", "components": {"Transform": {"Translation": [0, 0, 0]}}})
        client.call("entity.create", {"name": "Part", "parent": "/Citizen", "components": {
            "Transform": {"Translation": [0, 1, 0]}, "MeshRenderer": {}, "MaterialParameters": {}}})
        crate = client.call("entity.create", {"name": "Crate", "components": {"Transform": {"Translation": [3, 0, 0]}}})
        client.call("scene.save")
        return crate["entity"]["id"]

    def fingerprints(self, client: engine_client.EngineClient, request: dict) -> list[dict]:
        return client.call("play.state", {"fingerprints": request})["fingerprints"]

    def test_play_state_returns_fingerprints_in_request_order_with_the_filter(self) -> None:
        client, _ = self.open_editor_with_scene()
        crate_id = self.build_scene(client)
        # In Edit an empty call is unchanged and a request is refused.
        self.assertEqual(client.call("play.state")["fingerprints"], [])
        with self.assertRaises(engine_client.EngineError) as refused:
            client.call("play.state", {"fingerprints": {"entities": ["/Crate"]}})
        self.assert_engine_error(refused.exception, engine_client.INVALID_STATE)

        # play.start's result, which play.state's shares, never carries fingerprints.
        self.assertEqual(client.call("play.start", {"lockstep": True})["fingerprints"], [])
        client.call("play.step", {"ticks": 1, "render": "none"})
        self.assertEqual(client.call("play.state")["fingerprints"], [])
        listed = self.fingerprints(client, {"entities": ["/Crate", "/Citizen", crate_id]})
        self.assertEqual([entry["entity"] for entry in listed][0], crate_id)
        self.assertEqual([entry["path"] for entry in listed], ["/Crate", "/Citizen", "/Crate"])
        for entry in listed:
            self.assertRegex(entry["fingerprint"], HEX)
        # By path and by id the same entity has one fingerprint.
        self.assertEqual(listed[0]["fingerprint"], listed[2]["fingerprint"])
        self.assertNotEqual(listed[0]["fingerprint"], listed[1]["fingerprint"])

        lens = {"entities": ["/Citizen"], "subtree": True, "exclude": ["MaterialParameters"], "body": "Pose"}
        whole = {"entities": ["/Citizen"], "subtree": True}
        before_lens = self.fingerprints(client, lens)[0]["fingerprint"]
        before_whole = self.fingerprints(client, whole)[0]["fingerprint"]
        self.assertNotEqual(before_lens, before_whole)
        # A tint (an excluded component) moves only the unfiltered value.
        # The play scene: a mutation addresses the edit scene unless it names its target.
        client.call("entity.update", {"entity": "/Citizen/Part", "target": "play",
                                      "components": {"MaterialParameters": {"Opacity": 0.5}}})
        self.assertEqual(self.fingerprints(client, lens)[0]["fingerprint"], before_lens)
        tinted = self.fingerprints(client, whole)[0]["fingerprint"]
        self.assertNotEqual(tinted, before_whole)
        # A covered component moves both.
        client.call("entity.update", {"entity": "/Citizen/Part", "target": "play",
                                      "components": {"Transform": {"Translation": [0, 2, 0]}}})
        self.assertNotEqual(self.fingerprints(client, lens)[0]["fingerprint"], before_lens)
        self.assertNotEqual(self.fingerprints(client, whole)[0]["fingerprint"], tinted)
        # Members false and include: the crate's Transform alone, under any name.
        bare = {"entities": ["/Crate"], "include": ["Transform"], "members": False, "body": "None"}
        crate = self.fingerprints(client, bare)[0]["fingerprint"]
        client.call("entity.update", {"entity": "/Crate", "target": "play", "name": "Box"})
        self.assertEqual(self.fingerprints(client, {**bare, "entities": ["/Box"]})[0]["fingerprint"], crate)
        client.call("play.stop")

    def test_play_state_fingerprints_refuse_unknown_entities_and_components_at_their_pointers(self) -> None:
        client, _ = self.open_editor_with_scene()
        self.build_scene(client)
        client.call("play.start", {"lockstep": True})
        client.call("play.step", {"ticks": 1, "render": "none"})
        with self.assertRaises(engine_client.EngineError) as missing:
            self.fingerprints(client, {"entities": ["/Crate", "/Crat"]})
        self.assert_engine_error(missing.exception, engine_client.NOT_FOUND)
        self.assertEqual(missing.exception.issues[0]["pointer"], "/fingerprints/entities/1")
        with self.assertRaises(engine_client.EngineError) as unknown:
            self.fingerprints(client, {"entities": ["/Crate"], "exclude": ["Transform", "MaterialParameter"]})
        self.assert_engine_error(unknown.exception, engine_client.INVALID_PARAMS)
        self.assertEqual(unknown.exception.issues[0]["pointer"], "/fingerprints/exclude/1")
        self.assertIn("MaterialParameters", unknown.exception.issues[0].get("suggestions", []))
        with self.assertRaises(engine_client.EngineError) as included:
            self.fingerprints(client, {"entities": ["/Crate"], "include": ["Nope"]})
        self.assertEqual(included.exception.issues[0]["pointer"], "/fingerprints/include/0")
        with self.assertRaises(engine_client.EngineError) as too_many:
            self.fingerprints(client, {"entities": ["/Crate"] * 4097})
        self.assert_engine_error(too_many.exception, engine_client.INVALID_PARAMS)
        with self.assertRaises(engine_client.EngineError) as body:
            self.fingerprints(client, {"entities": ["/Crate"], "body": "Velocity"})
        self.assert_engine_error(body.exception, engine_client.INVALID_PARAMS)
        client.call("play.stop")


if __name__ == "__main__":
    unittest.main()
