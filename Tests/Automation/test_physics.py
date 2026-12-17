"""Physics through automation (Docs/Architecture.md §5.6 Simulate, §9, §13.5 "physics.bodyInfo", §13.7
PHYSICS_ADJACENT_STATIC_BODIES; Roadmap M11 acceptance): a Simulate session drops a ball, physics.bodyInfo reports its
velocity, sleeping state and contacts, and project.validate reports adjacent implicit static bodies and fixes them with
a Static RigidBody on their common parent. test_simulate_mode_ball_falls, test_body_info_reports_contacts and
test_validate_reports_adjacent_static_bodies_and_fix_adds_parent_body are the Roadmap acceptance tests;
test_body_info_needs_a_play_session_and_a_body covers physics.bodyInfo's errors.
test_belt_carries_a_character_that_reports_its_ground_collider covers M36's ColliderSurface (Docs/Decisions/
0053-m36-contact-surfaces.md): physics.bodyInfo's groundCollider, a surface velocity written through entity.update, and
PHYSICS_SURFACE_UNUSED; test_body_info_reports_a_squeezed_character covers its W36.2 squeeze (physics.bodyInfo's
squeezed and squeezedBy). test_joint_info_reads_a_joint_in_play reads physics.jointInfo (M37,
Docs/Decisions/0054-m37-joints.md decision 10) and its errors. test_vehicle_info_reads_a_vehicle_in_play reads
physics.vehicleInfo (M44, Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3), through a vehicle and a wheel,
and its errors. test_body_info_reports_buoyancy reads M47's buoyancy block (Docs/Decisions/0065-m47-water.md
decision 3). test_body_info_reports_a_characters_last_move reads physics.bodyInfo's lastMove after a
CharacterController:MoveFree (M48, Docs/Decisions/0066-m48-characters-off-the-ground-and-on-light-bodies.md decision 3).
test_body_info_reports_a_riding_characters_ride_body_and_air_momentum reads physics.bodyInfo's rideBody and airMomentum
on a character riding a Kinematic platform, then in the air after a jump (M55,
Docs/Decisions/0075-m55-riding-and-seating.md decision 3G). test_joint_info_reads_a_gear_and_a_pulley_in_play reads
M69's members of physics.jointInfo (Docs/Decisions/0093-m69-joints-ii.md decision 3J): the new type values, a gear's
error and torque, a pulley's length and a six-DOF joint's translation and rotation. test_rope_info_reads_a_rope_in_play
reads physics.ropeInfo (M70, Docs/Decisions/0094-m70-ropes.md decision 3I): a hoist's rope holding a box, its winch
paying out, and the method's errors.
"""

from __future__ import annotations

import unittest

from harness import AutomationTestCase, engine_client


class PhysicsTests(AutomationTestCase):
    """Bodies, contacts and physics diagnostics of a headless editor."""

    def create_ground_and_ball(self, client: engine_client.EngineClient, height: float = 5.0) -> None:
        """A static ground box whose top face is at y = 0, and a dynamic ball of radius 0.5 above it."""
        client.call("entity.create", {"name": "Ground", "components": {
            "Transform": {"Translation": [0, -0.5, 0]}, "RigidBody": {"Type": "Static"},
            "BoxCollider": {"HalfExtents": [50, 0.5, 50]}}})
        client.call("entity.create", {"name": "Ball", "components": {
            "Transform": {"Translation": [0, height, 0]}, "RigidBody": {"Type": "Dynamic"},
            "SphereCollider": {"Radius": 0.5}}})

    def ball_height(self, client: engine_client.EngineClient, target: str = "play") -> float:
        """The ball's world height in the `target` scene."""
        entity = client.call("entity.get", {"entity": "/Ball", "components": ["Transform"], "target": target})["entity"]
        return float(entity["components"]["Transform"]["Translation"][1])

    def test_simulate_mode_ball_falls(self) -> None:
        client, _ = self.open_editor_with_scene()
        self.create_ground_and_ball(client)
        started = client.call("play.start", {"mode": "simulate", "lockstep": True})
        self.assertEqual(started["state"], "Simulate")
        self.assertEqual(started["mode"], "Simulate")
        start_height = self.ball_height(client)
        self.assertAlmostEqual(start_height, 5.0, places=4)

        # Half a second of free fall: 0.5 * 9.81 * 0.5^2 ~= 1.23 m.
        client.call("play.step", {"ticks": 30, "render": "none"})
        falling = self.ball_height(client)
        self.assertLess(falling, start_height - 1.0)
        # Then it lands and rests on the ground (radius 0.5, minus the penetration slop).
        stepped = client.call("play.step", {"ticks": 150, "render": "none"})
        self.assertRegex(stepped["stateHash"], r"^[0-9a-f]{16}$")
        self.assertAlmostEqual(self.ball_height(client), 0.5, delta=0.05)

        # Simulate never touched the edit scene (§5.6), and stopping returns to it unchanged.
        self.assertAlmostEqual(self.ball_height(client, "edit"), 5.0, places=4)
        client.call("play.stop")
        self.assertEqual(client.call("play.state")["state"], "Edit")

    def test_body_info_reports_contacts(self) -> None:
        client, _ = self.open_editor_with_scene()
        self.create_ground_and_ball(client, height=1.0)
        client.call("play.start", {"lockstep": True, "seed": 5})

        # A fifth of a second in, the ball falls (about 2 m/s), awake and touching nothing.
        client.call("play.step", {"ticks": 12, "render": "none"})
        falling = client.call("physics.bodyInfo", {"entity": "/Ball"})
        self.assertLess(falling["linearVelocity"][1], -1.0)
        self.assertFalse(falling["sleeping"])
        self.assertEqual(falling["contacts"], [])

        client.call("play.step", {"ticks": 48, "render": "none"})

        info = client.call("physics.bodyInfo", {"entity": "/Ball"})
        self.assertEqual(info["entity"]["name"], "Ball")
        self.assertEqual(info["body"]["id"], info["entity"]["id"])
        self.assertEqual(info["type"], "Dynamic")
        self.assertEqual(info["origin"], "RigidBody")
        self.assertEqual(info["layer"], "Default")
        # At rest on the ground.
        for axis in range(3):
            self.assertLess(abs(info["linearVelocity"][axis]), 0.05)
            self.assertLess(abs(info["angularVelocity"][axis]), 0.05)
        self.assertEqual(len(info["contacts"]), 1)
        contact = info["contacts"][0]
        self.assertEqual(contact["other"]["name"], "Ground")
        self.assertFalse(contact["isTrigger"])
        self.assertLessEqual(contact["sinceTick"], 60)

        # Resting long enough, it falls asleep and keeps its contact (sleeping never ends a pair).
        client.call("play.step", {"ticks": 120, "render": "none"})
        asleep = client.call("physics.bodyInfo", {"entity": "/Ball"})
        self.assertTrue(asleep["sleeping"])
        self.assertEqual([pair["other"]["name"] for pair in asleep["contacts"]], ["Ground"])

        # The ground's side of the same pair.
        ground = client.call("physics.bodyInfo", {"entity": "/Ground"})
        self.assertEqual(ground["type"], "Static")
        self.assertEqual([pair["other"]["name"] for pair in ground["contacts"]], ["Ball"])

        # Errors: an entity without a body, and Edit mode.
        client.call("entity.create", {"name": "Empty", "target": "play"})
        with self.assertRaises(engine_client.EngineError) as no_body:
            client.call("physics.bodyInfo", {"entity": "/Empty"})
        self.assert_engine_error(no_body.exception, engine_client.NOT_FOUND, "NotFound")
        client.call("play.stop")
        with self.assertRaises(engine_client.EngineError) as not_playing:
            client.call("physics.bodyInfo", {"entity": "/Ball"})
        self.assert_engine_error(not_playing.exception, engine_client.INVALID_STATE, "InvalidState")

    def test_validate_reports_adjacent_static_bodies_and_fix_adds_parent_body(self) -> None:
        client, _ = self.open_editor_with_scene()
        client.call("entity.create", {"name": "Track"})
        for x in (0, 1):
            client.call("entity.create", {"name": "Piece", "parent": "/Track", "components": {
                "Transform": {"Translation": [x, 0, 0]}, "BoxCollider": {}}})

        report = client.call("project.validate", {"scope": "scene"})
        adjacent = [item for item in report["diagnostics"] if item["code"] == "PHYSICS_ADJACENT_STATIC_BODIES"]
        self.assertEqual(len(adjacent), 1, report["diagnostics"])
        self.assertEqual(adjacent[0]["severity"], "Warning")
        self.assertTrue(adjacent[0]["autoFixable"])

        fixed = client.call("project.validate", {"scope": "scene", "fix": [adjacent[0]["id"]]})
        self.assertEqual(fixed["fixed"], [adjacent[0]["id"]])
        self.assertNotIn("PHYSICS_ADJACENT_STATIC_BODIES", [item["code"] for item in fixed["diagnostics"]])
        track = client.call("entity.get", {"entity": "/Track", "components": ["RigidBody"]})["entity"]
        self.assertEqual(track["components"]["RigidBody"]["Type"], "Static")

        # One undo step takes the fix back, and the warning returns.
        client.call("edit.undo")
        track = client.call("entity.get", {"entity": "/Track", "components": "all"})["entity"]
        self.assertNotIn("RigidBody", track["components"])
        again = client.call("project.validate", {"scope": "scene"})
        self.assertIn("PHYSICS_ADJACENT_STATIC_BODIES", [item["code"] for item in again["diagnostics"]])

    def test_body_info_needs_a_play_session_and_a_body(self) -> None:
        client, _ = self.open_editor_with_scene()
        client.call("entity.create", {"name": "Empty"})

        # Bodies exist only in a play session; the hint names Simulate, which needs no scripts.
        with self.assertRaises(engine_client.EngineError) as not_playing:
            client.call("physics.bodyInfo", {"entity": "/Empty"})
        self.assert_engine_error(not_playing.exception, engine_client.INVALID_STATE, "InvalidState")
        self.assertIn("simulate", str(not_playing.exception.data.get("hint", "")))

        started = client.call("play.start", {"mode": "simulate", "lockstep": True})
        self.assertEqual(started["state"], "Simulate")
        self.assertEqual(started["mode"], "Simulate")
        # An entity without a collider owns no body.
        with self.assertRaises(engine_client.EngineError) as no_body:
            client.call("physics.bodyInfo", {"entity": "/Empty"})
        self.assert_engine_error(no_body.exception, engine_client.NOT_FOUND, "NotFound")
        self.assertEqual(no_body.exception.issues[0]["pointer"], "/entity")
        with self.assertRaises(engine_client.EngineError) as missing:
            client.call("physics.bodyInfo", {"entity": "/Nobody"})
        self.assert_engine_error(missing.exception, engine_client.NOT_FOUND, "NotFound")
        with self.assertRaises(engine_client.EngineError) as no_entity:
            client.call("physics.bodyInfo", {})
        self.assert_engine_error(no_entity.exception, engine_client.INVALID_PARAMS)
        client.call("play.stop")

    def test_belt_carries_a_character_that_reports_its_ground_collider(self) -> None:
        client, _ = self.open_editor_with_scene()
        # One static compound: a marble slab and a belt beside it, the belt's surface moving along +X.
        client.call("entity.create", {"name": "Level", "components": {"RigidBody": {"Type": "Static"}}})
        client.call("entity.create", {"name": "Marble", "parent": "/Level", "components": {
            "Transform": {"Translation": [0, -0.5, -3]}, "BoxCollider": {"HalfExtents": [10, 0.5, 1.5]}}})
        client.call("entity.create", {"name": "Belt", "parent": "/Level", "components": {
            "Transform": {"Translation": [0, -0.5, 0]}, "BoxCollider": {"HalfExtents": [10, 0.5, 1.5]},
            "ColliderSurface": {"Friction": 0.8, "SurfaceVelocity": [2, 0, 0]}}})
        client.call("entity.create", {"name": "Walker", "components": {
            "Transform": {"Translation": [-5, 0.05, 0]}, "CharacterController": {}}})

        # A surface on an entity without a collider applies to nothing.
        client.call("entity.create", {"name": "Loose", "components": {"ColliderSurface": {}}})
        report = client.call("project.validate", {"scope": "scene"})
        unused = [item for item in report["diagnostics"] if item["code"] == "PHYSICS_SURFACE_UNUSED"]
        self.assertEqual(len(unused), 1, report["diagnostics"])
        self.assertEqual(unused[0]["severity"], "Warning")
        self.assertFalse(unused[0]["autoFixable"])

        # Simulate: no script moves the character, and the belt carries it about 2 m in a second.
        client.call("play.start", {"mode": "simulate", "lockstep": True})
        client.call("play.step", {"ticks": 70, "render": "none"})
        walker = client.call("physics.bodyInfo", {"entity": "/Walker"})
        self.assertTrue(walker["grounded"])
        self.assertEqual(walker["groundCollider"]["path"], "/Level/Belt")
        self.assertGreater(walker["position"][0], -3.5)
        level = client.call("physics.bodyInfo", {"entity": "/Level/Belt"})
        self.assertEqual(level["groundCollider"]["id"], "")

        # The belt stops through entity.update in the play scene: the character stops with it, still on the belt.
        client.call("entity.update", {"entity": "/Level/Belt", "target": "play", "components": {
            "ColliderSurface": {"SurfaceVelocity": [0, 0, 0]}}})
        client.call("play.step", {"ticks": 2, "render": "none"})
        stopped = client.call("physics.bodyInfo", {"entity": "/Walker"})["position"][0]
        client.call("play.step", {"ticks": 30, "render": "none"})
        still = client.call("physics.bodyInfo", {"entity": "/Walker"})["position"][0]
        self.assertAlmostEqual(still, stopped, delta=0.01)
        client.call("play.stop")

    def test_body_info_reports_a_squeezed_character(self) -> None:
        client, _ = self.open_editor_with_scene()
        client.call("entity.create", {"name": "Floor", "components": {
            "Transform": {"Translation": [0, -0.5, 0]}, "RigidBody": {"Type": "Static"},
            "BoxCollider": {"HalfExtents": [10, 0.5, 10]}}})
        client.call("entity.create", {"name": "Pinned", "components": {
            "Transform": {"Translation": [0, 0.02, 0]}, "CharacterController": {}}})
        client.call("entity.create", {"name": "Press", "components": {
            "Transform": {"Translation": [0, 2.35, 0]}, "RigidBody": {"Type": "Kinematic"},
            "BoxCollider": {"HalfExtents": [1, 0.25, 1]}}})
        client.call("play.start", {"mode": "simulate", "lockstep": True})
        client.call("play.step", {"ticks": 10, "render": "none"})
        standing = client.call("physics.bodyInfo", {"entity": "/Pinned"})
        self.assertFalse(standing["squeezed"])
        self.assertEqual(standing["squeezedBy"]["id"], "")

        # The press comes down at 1 m/s, a tick at a time, until it holds the character against the floor.
        squeezed = None
        for tick in range(40):
            client.call("entity.update", {"entity": "/Press", "target": "play", "components": {
                "Transform": {"Translation": [0, 2.35 - (tick + 1) / 60, 0]}}})
            client.call("play.step", {"ticks": 1, "render": "none"})
            info = client.call("physics.bodyInfo", {"entity": "/Pinned"})
            if info["squeezed"]:
                squeezed = info
                break
        self.assertIsNotNone(squeezed)
        assert squeezed is not None
        self.assertEqual(squeezed["squeezedBy"]["path"], "/Press")
        client.call("play.stop")

    def test_body_info_reports_a_characters_last_move(self) -> None:
        client, _ = self.open_editor_with_scene()
        # A swimmer in open air with nothing under it, and a ball, which is no character.
        client.call("entity.create", {"name": "Swimmer", "components": {
            "Transform": {"Translation": [0, 10, 0]}, "CharacterController": {}}})
        client.call("entity.create", {"name": "Ball", "components": {
            "Transform": {"Translation": [5, 10, 0]}, "RigidBody": {"Type": "Dynamic"},
            "SphereCollider": {"Radius": 0.5}}})
        client.call("play.start", {"lockstep": True})
        client.call("play.step", {"ticks": 1, "render": "none"})
        self.assertEqual(client.call("physics.bodyInfo", {"entity": "/Swimmer"})["lastMove"], "Walk")

        # A free move in the air, consumed by the next step: the swimmer rises at the velocity it asked for, with no
        # gravity.
        client.call("script.eval", {"context": "play", "code":
                                    "Scene.FindByName('Swimmer').CharacterController:MoveFree(vector.create(0, 1, 0))"})
        client.call("play.step", {"ticks": 1, "render": "none"})
        swimmer = client.call("physics.bodyInfo", {"entity": "/Swimmer"})
        self.assertEqual(swimmer["lastMove"], "Free")
        self.assertAlmostEqual(swimmer["linearVelocity"][1], 1.0, places=4)

        # Without another call the next update walks: the swimmer falls on from the velocity it had.
        client.call("play.step", {"ticks": 1, "render": "none"})
        walked = client.call("physics.bodyInfo", {"entity": "/Swimmer"})
        self.assertEqual(walked["lastMove"], "Walk")
        self.assertLess(walked["linearVelocity"][1], 1.0)
        self.assertEqual(client.call("physics.bodyInfo", {"entity": "/Ball"})["lastMove"], "")
        client.call("play.stop")

    def test_body_info_reports_a_riding_characters_ride_body_and_air_momentum(self) -> None:
        client, _ = self.open_editor_with_scene()
        # A Kinematic platform whose top is at y = 0, sailing along +X at 2 m/s, and a riding character on it.
        client.call("entity.create", {"name": "Platform", "components": {
            "Transform": {"Translation": [0, -0.25, 0]}, "RigidBody": {"Type": "Kinematic"},
            "BoxCollider": {"HalfExtents": [3, 0.25, 3]}}})
        client.call("entity.create", {"name": "Rider", "components": {
            "Transform": {"Translation": [0, 0.02, 0]}, "CharacterController": {"RideGround": True}}})
        # Play, not Simulate: script.eval in the play context needs the Play VM.
        client.call("play.start", {"lockstep": True})
        ticks = 0

        def sail(count: int) -> None:
            nonlocal ticks
            for _ in range(count):
                ticks += 1
                client.call("script.eval", {"context": "play", "code":
                                            "Scene.FindByName('Platform').RigidBody:MoveKinematic("
                                            f"vector.create({2.0 * ticks / 60.0!r}, -0.25, 0), Quat.Identity())"})
                client.call("play.step", {"ticks": 1, "render": "none"})

        sail(20)
        riding = client.call("physics.bodyInfo", {"entity": "/Rider"})
        self.assertEqual(riding["rideBody"]["path"], "/Platform")
        self.assertEqual(riding["airMomentum"], [0, 0, 0])
        # The ride moves the rider with the platform: it has come along at 2 m/s for the ticks after it landed on it
        # (16 of the 20: 0.53 m), where a character that does not ride would have stayed at x 0.
        self.assertGreater(riding["position"][0], 0.4)

        # A jump: the take-off tick still rides the platform and keeps its velocity as the air momentum, which the next
        # tick in the air holds with no ride.
        client.call("script.eval", {"context": "play", "code":
                                    "Scene.FindByName('Rider').CharacterController:Move(vector.create(0, 4, 0))"})
        sail(1)
        taking_off = client.call("physics.bodyInfo", {"entity": "/Rider"})
        self.assertEqual(taking_off["rideBody"]["path"], "/Platform")
        self.assertAlmostEqual(taking_off["airMomentum"][0], 2.0, delta=0.01)
        sail(1)
        flying = client.call("physics.bodyInfo", {"entity": "/Rider"})
        self.assertEqual(flying["rideBody"]["id"], "")
        self.assertAlmostEqual(flying["airMomentum"][0], 2.0, delta=0.01)
        self.assertAlmostEqual(flying["airMomentum"][1], 0.0, delta=1e-6)
        self.assertGreater(flying["linearVelocity"][0], 1.9)

        # Another body reports neither.
        platform = client.call("physics.bodyInfo", {"entity": "/Platform"})
        self.assertEqual(platform["rideBody"]["id"], "")
        self.assertEqual(platform["airMomentum"], [0, 0, 0])
        client.call("play.stop")

    def test_joint_info_reads_a_joint_in_play(self) -> None:
        client, _ = self.open_editor_with_scene()
        client.call("edit.batch", {"label": "Joints", "ops": [
            {"method": "entity.create", "params": {"name": "Post", "components": {
                "Transform": {"Translation": [0, 5, 0]}, "RigidBody": {"Type": "Static"},
                "BoxCollider": {"HalfExtents": [0.1, 0.1, 0.1]}}}},
            {"method": "entity.create", "params": {"name": "Bob", "components": {
                "Transform": {"Translation": [0, 3, 0]}, "RigidBody": {"Type": "Dynamic"},
                "SphereCollider": {"Radius": 0.1},
                "DistanceJoint": {"ConnectedBody": "/Post", "MinDistance": 0, "MaxDistance": 2}}}},
            {"method": "entity.create", "params": {"name": "Plain"}}]})

        # Joints exist only in a play session.
        with self.assertRaises(engine_client.EngineError) as not_playing:
            client.call("physics.jointInfo", {"entity": "/Bob"})
        self.assert_engine_error(not_playing.exception, engine_client.INVALID_STATE, "InvalidState")

        client.call("play.start", {"mode": "simulate", "lockstep": True})
        client.call("play.step", {"ticks": 30, "render": "none"})
        info = client.call("physics.jointInfo", {"entity": "/Bob"})
        self.assertEqual(info["entity"]["name"], "Bob")
        self.assertEqual(info["type"], "Distance")
        self.assertEqual(info["body"]["name"], "Bob")
        self.assertEqual(info["connectedBody"]["name"], "Post")
        self.assertTrue(info["created"])
        self.assertFalse(info["broken"])
        self.assertAlmostEqual(info["distance"], 2.0, delta=0.05)
        self.assertGreater(info["force"], 1.0)
        self.assertEqual(info["motor"], "Off")
        self.assertEqual(info["tick"], 30)

        # An entity without a joint component holds no joint.
        with self.assertRaises(engine_client.EngineError) as no_joint:
            client.call("physics.jointInfo", {"entity": "/Plain"})
        self.assert_engine_error(no_joint.exception, engine_client.NOT_FOUND, "NotFound")
        self.assertEqual(no_joint.exception.issues[0]["pointer"], "/entity")
        client.call("play.stop")

    def test_joint_info_reads_a_gear_and_a_pulley_in_play(self) -> None:
        client, _ = self.open_editor_with_scene()
        # A motored gear turning a pendulum arm's gear at ratio -1, two equal weights on a pulley over two fixed points
        # 2 m above them, and a slab on a six-DOF joint driven along X at 1 m/s with every other axis fixed.
        fixed = {"Mode": "Fixed"}
        client.call("edit.batch", {"label": "Mechanisms", "ops": [
            {"method": "entity.create", "params": {"name": "Driver", "components": {
                "Transform": {"Translation": [0, 2, 0]}, "RigidBody": {"Type": "Dynamic"},
                "SphereCollider": {"Radius": 0.2},
                "HingeJoint": {"Axis": [0, 0, 1], "Motor": "Velocity", "MotorTargetVelocity": 90}}}},
            {"method": "entity.create", "params": {"name": "Driven", "components": {
                "Transform": {"Translation": [1.3, 2, 0]}, "RigidBody": {"Type": "Dynamic"},
                "BoxCollider": {"HalfExtents": [0.3, 0.05, 0.05]},
                "HingeJoint": {"Anchor": [-0.3, 0, 0], "Axis": [0, 0, 1]}}}},
            {"method": "entity.create", "params": {"name": "Mesh", "components": {
                "GearJoint": {"Hinge": "/Driver", "ConnectedHinge": "/Driven", "Ratio": -1}}}},
            {"method": "entity.create", "params": {"name": "Counterweight", "components": {
                "Transform": {"Translation": [7, 2, 0]}, "RigidBody": {"Type": "Dynamic"},
                "BoxCollider": {"HalfExtents": [0.2, 0.2, 0.2]}}}},
            {"method": "entity.create", "params": {"name": "Load", "components": {
                "Transform": {"Translation": [5, 2, 0]}, "RigidBody": {"Type": "Dynamic"},
                "BoxCollider": {"HalfExtents": [0.2, 0.2, 0.2]},
                "PulleyJoint": {"ConnectedBody": "/Counterweight", "FixedPoint": [0, 2, 0],
                                "ConnectedFixedPoint": [2, 2, 0]}}}},
            {"method": "entity.create", "params": {"name": "Slab", "components": {
                "Transform": {"Translation": [10.5, 2, 0]}, "RigidBody": {"Type": "Dynamic"},
                "BoxCollider": {"HalfExtents": [0.5, 0.05, 0.25]},
                "SixDofJoint": {"Anchor": [-0.5, 0, 0], "TranslationX": {"Motor": "Velocity", "MotorTargetVelocity": 1},
                                "TranslationY": fixed, "TranslationZ": fixed, "RotationX": fixed, "RotationY": fixed,
                                "RotationZ": fixed}}}}]})

        client.call("play.start", {"mode": "simulate", "lockstep": True})
        client.call("play.step", {"ticks": 30, "render": "none"})
        mesh = client.call("physics.jointInfo", {"entity": "/Mesh"})
        self.assertEqual(mesh["type"], "Gear")
        self.assertTrue(mesh["created"])
        self.assertIsNone(mesh["body"])
        self.assertLess(abs(mesh["error"]), 1.0)
        self.assertGreater(mesh["torque"], 0.0)
        self.assertEqual(mesh["length"], 0.0)

        load = client.call("physics.jointInfo", {"entity": "/Load"})
        self.assertEqual(load["type"], "Pulley")
        self.assertAlmostEqual(load["length"], 4.0, delta=0.05)
        self.assertGreater(load["force"], 1.0)
        self.assertEqual(load["error"], 0.0)

        slab = client.call("physics.jointInfo", {"entity": "/Slab"})
        self.assertEqual(slab["type"], "SixDof")
        self.assertAlmostEqual(slab["translation"][0], 0.5, delta=0.1)
        self.assertLess(abs(slab["translation"][1]), 0.01)
        self.assertLess(abs(slab["translation"][2]), 0.01)
        for angle in slab["rotation"]:
            self.assertLess(abs(angle), 1.0)
        self.assertEqual(slab["twist"], 0.0)
        self.assertEqual(slab["swing"], [0.0, 0.0])
        client.call("play.stop")

    def test_vehicle_info_reads_a_vehicle_in_play(self) -> None:
        client, _ = self.open_editor_with_scene()
        wheels = {"FL": [-0.9, -0.5, -1.4], "FR": [0.9, -0.5, -1.4], "RL": [-0.9, -0.5, 1.4], "RR": [0.9, -0.5, 1.4]}
        ops = [
            {"method": "entity.create", "params": {"name": "Ground", "components": {
                "Transform": {"Translation": [0, -0.5, 0]}, "RigidBody": {"Type": "Static"},
                "BoxCollider": {"HalfExtents": [100, 0.5, 100]}}}},
            {"method": "entity.create", "params": {"name": "Buggy", "components": {
                "Transform": {"Translation": [0, 1, 0]}, "RigidBody": {"Type": "Dynamic", "Mass": 1200},
                "BoxCollider": {"HalfExtents": [0.9, 0.25, 2]}}}},
        ]
        for name, position in wheels.items():
            ops.append({"method": "entity.create", "params": {"name": name, "parent": "/Buggy", "components": {
                "Transform": {"Translation": position},
                "VehicleWheel": {"Radius": 0.4, "Width": 0.3, "MaxSteerAngle": 35 if name.startswith("F") else 0}}}})
        # Full throttle with half a right lock, the rear wheels driven.
        ops.append({"method": "entity.update", "params": {"entity": "/Buggy", "components": {"WheeledVehicle": {
            "Throttle": 1, "Steering": 0.5,
            "Differentials": [{"LeftWheel": "/Buggy/RL", "RightWheel": "/Buggy/RR"}]}}}})
        ops.append({"method": "entity.create", "params": {"name": "Plain"}})
        client.call("edit.batch", {"label": "Vehicles", "ops": ops})

        # Vehicles are in force only in a play session.
        with self.assertRaises(engine_client.EngineError) as not_playing:
            client.call("physics.vehicleInfo", {"entity": "/Buggy"})
        self.assert_engine_error(not_playing.exception, engine_client.INVALID_STATE, "InvalidState")

        client.call("play.start", {"mode": "simulate", "lockstep": True})
        client.call("play.step", {"ticks": 90, "render": "none"})
        info = client.call("physics.vehicleInfo", {"entity": "/Buggy"})
        self.assertEqual(info["entity"]["name"], "Buggy")
        self.assertEqual(info["body"]["name"], "Buggy")
        self.assertTrue(info["created"])
        self.assertGreater(info["speed"], 1.0)
        self.assertGreaterEqual(info["engineRpm"], 1000.0)
        self.assertGreaterEqual(info["gear"], 1)
        self.assertGreaterEqual(info["clutch"], 0.0)
        self.assertLessEqual(info["clutch"], 1.0)
        self.assertIsInstance(info["shifting"], bool)
        self.assertEqual(info["tick"], 90)
        self.assertEqual([wheel["entity"]["name"] for wheel in info["wheels"]], list(wheels))
        for wheel in info["wheels"]:
            self.assertTrue(wheel["touching"])
            self.assertAlmostEqual(wheel["point"][1], 0.0, delta=0.05)
            self.assertGreater(wheel["normal"][1], 0.99)
            self.assertEqual(wheel["collider"]["name"], "Ground")
            self.assertLess(wheel["suspensionLength"], 0.5)
            self.assertGreater(wheel["suspensionForce"], 1000.0)
            self.assertGreaterEqual(wheel["rotation"], 0.0)
            self.assertLess(wheel["rotation"], 360.0)
            self.assertGreater(wheel["angularVelocity"], 0.0)
            self.assertGreaterEqual(wheel["longitudinalSlip"], 0.0)
            self.assertGreaterEqual(wheel["lateralSlip"], 0.0)
        # The steer reads positive to the right, as Steering does.
        self.assertAlmostEqual(info["wheels"][0]["steerAngle"], 17.5, delta=0.01)
        self.assertEqual(info["wheels"][2]["steerAngle"], 0.0)

        # A wheel names its vehicle.
        by_wheel = client.call("physics.vehicleInfo", {"entity": "/Buggy/RR"})
        self.assertEqual(by_wheel["entity"]["name"], "Buggy")

        # An entity that is neither a vehicle nor a wheel has no vehicle.
        with self.assertRaises(engine_client.EngineError) as no_vehicle:
            client.call("physics.vehicleInfo", {"entity": "/Plain"})
        self.assert_engine_error(no_vehicle.exception, engine_client.NOT_FOUND, "NotFound")
        self.assertEqual(no_vehicle.exception.issues[0]["pointer"], "/entity")
        client.call("play.stop")

    def test_body_info_reports_buoyancy(self) -> None:
        """M47 (Docs/Decisions/0065-m47-water.md decision 3): a floating body reports its water and its volumes; the
        others report null."""
        client, _ = self.open_editor_with_scene()
        client.call("entity.create", {"name": "Sea", "components": {"Water": {}}})
        client.call("entity.create", {"name": "Crate", "components": {
            "Transform": {"Translation": [70, 0.25, 0]}, "RigidBody": {"Type": "Dynamic", "Mass": 250},
            "BoxCollider": {"HalfExtents": [0.5, 0.5, 0.5]}, "Buoyancy": {}}})
        self.create_ground_and_ball(client, height=40.0)
        client.call("play.start", {"mode": "simulate", "lockstep": True})
        client.call("play.step", {"ticks": 120, "render": "none"})
        crate = client.call("physics.bodyInfo", {"entity": "/Crate"})["buoyancy"]
        self.assertEqual(crate["water"]["path"], "/Sea")
        self.assertAlmostEqual(crate["totalVolume"], 1.0, places=3)
        self.assertAlmostEqual(crate["submergedVolume"], 0.25, delta=0.05)
        self.assertIsNone(client.call("physics.bodyInfo", {"entity": "/Ball"})["buoyancy"])
        client.call("play.stop")

    def test_rope_info_reads_a_rope_in_play(self) -> None:
        """M70 (Docs/Decisions/0094-m70-ropes.md decision 3N): a rope made through edit.batch from a Kinematic hoist
        to a 20 kg box 10 m below it; physics.ropeInfo's fields after play.step, the winch moving length, and the
        errors."""
        client, _ = self.open_editor_with_scene()
        client.call("edit.batch", {"label": "Ropes", "ops": [
            {"method": "entity.create", "params": {"name": "Box", "components": {
                "Transform": {"Translation": [0, 9.25, 0]}, "RigidBody": {"Type": "Dynamic", "Mass": 20},
                "BoxCollider": {"HalfExtents": [0.25, 0.25, 0.25]}}}},
            {"method": "entity.create", "params": {"name": "Hoist", "components": {
                "Transform": {"Translation": [0, 20, 0]}, "RigidBody": {"Type": "Kinematic"},
                "BoxCollider": {"HalfExtents": [1, 0.5, 1]},
                "Rope": {"ConnectedBody": "/Box", "Anchor": [0, -0.5, 0], "ConnectedAnchor": [0, 0.25, 0], "Length": 10,
                         "MaxLength": 12}}}},
            {"method": "entity.create", "params": {"name": "Plain"}}]})

        # Ropes are in force only in a play session.
        with self.assertRaises(engine_client.EngineError) as not_playing:
            client.call("physics.ropeInfo", {"entity": "/Hoist"})
        self.assert_engine_error(not_playing.exception, engine_client.INVALID_STATE, "InvalidState")

        client.call("play.start", {"mode": "simulate", "lockstep": True})
        client.call("play.step", {"ticks": 60, "render": "none"})
        info = client.call("physics.ropeInfo", {"entity": "/Hoist"})
        self.assertEqual(info["entity"]["name"], "Hoist")
        self.assertEqual(info["body"]["name"], "Hoist")
        self.assertEqual(info["connectedBody"]["name"], "Box")
        self.assertTrue(info["created"])
        self.assertFalse(info["broken"])
        self.assertTrue(info["attached"])
        self.assertAlmostEqual(info["length"], 10.0, places=4)
        self.assertAlmostEqual(info["pathLength"], 10.0, delta=0.1)
        # The box's weight (196 N) and the cable's on the start, pulling it down; the end pulled up.
        self.assertGreater(info["tension"], 150.0)
        self.assertEqual(info["winchSpeed"], 0.0)
        # A straight hanging cable has formed no wrap, so its path holds the cable's material.
        self.assertIsInstance(info["materialExcess"], float)
        self.assertLess(abs(info["materialExcess"]), 1.0e-3)
        self.assertAlmostEqual(info["start"]["position"][1], 19.5, delta=0.02)
        self.assertLess(info["start"]["force"][1], 0.0)
        self.assertGreater(info["end"]["force"][1], 0.0)
        self.assertEqual(len(info["end"]["velocity"]), 3)
        self.assertGreaterEqual(len(info["points"]), 2)
        self.assertEqual(info["contacts"], [])
        self.assertEqual(info["wraps"], 0)
        self.assertIsInstance(info["sleeping"], bool)
        self.assertEqual(info["tick"], 60)

        # The winch pays out at 1 m/s once the play scene's WinchSpeed is written: length grows with the steps.
        client.call("entity.update", {"entity": "/Hoist", "target": "play", "components": {"Rope": {"WinchSpeed": 1}}})
        client.call("play.step", {"ticks": 30, "render": "none"})
        paid = client.call("physics.ropeInfo", {"entity": "/Hoist"})
        self.assertGreater(paid["length"], 10.1)
        self.assertGreater(paid["winchSpeed"], 0.0)

        # An entity without a Rope holds no rope; a missing entity is the resolver's error.
        with self.assertRaises(engine_client.EngineError) as no_rope:
            client.call("physics.ropeInfo", {"entity": "/Plain"})
        self.assert_engine_error(no_rope.exception, engine_client.NOT_FOUND, "NotFound")
        self.assertEqual(no_rope.exception.issues[0]["pointer"], "/entity")
        with self.assertRaises(engine_client.EngineError) as missing:
            client.call("physics.ropeInfo", {"entity": "/Nobody"})
        self.assert_engine_error(missing.exception, engine_client.NOT_FOUND)
        client.call("play.stop")


if __name__ == "__main__":
    unittest.main()
