"""Audio through automation (Docs/Architecture.md §6.6, §10, §13.5 "audio.stats" and asset.create {type: "SoundEffect"},
§13.7; Roadmap M12 acceptance): sound effects created by agents, voices in lockstep sessions, the audio validation codes
and the built-in presets.

Docs/Decisions/0015-m12-decisions.md decisions 12, 15 and 16. The editors are headless, so their AudioEngine has no
device and decodes deterministically (§10.1).
"""

from __future__ import annotations

import unittest

from harness import AutomationTestCase, engine_client

# A short sound effect: two notes, 0.15 s, plus the default 10 ms release (7,680 frames at 48 kHz).
LOCK_SOUND = {"Layers": [{"Wave": "Square", "Notes": ["A3:0.05", "E4:0.1"]}]}
LOCK_PATH = "Assets/Audio/Lock.sfx"
# Frames per lockstep tick at the default 60 Hz (§10.1).
FRAMES_PER_TICK = 800
# A one-second tone the session's music loops (M40).
MUSIC_SOUND = {"Layers": [{"Wave": "Sine", "Notes": ["C4:1.0"]}]}


class AudioTests(AutomationTestCase):
    """audio.stats, sound effects and the audio validation codes."""

    def create_speaker(self, client: engine_client.EngineClient, name: str, clip: str, **fields: object) -> None:
        """An entity `name` with a non-spatial AudioSource of `clip` that plays on start, plus `fields`."""
        source = {"Clip": clip, "PlayOnStart": True, "Spatial": False, **fields}
        client.call("entity.create", {"name": name, "components": {"AudioSource": source}})

    def test_sound_effect_create_and_play_in_lockstep(self) -> None:
        client, _ = self.open_editor_with_scene()
        created = client.call("asset.create", {"type": "SoundEffect", "path": LOCK_PATH, "values": LOCK_SOUND})
        self.assertEqual(created["asset"]["type"], "AudioClip")
        self.assertEqual(created["path"], LOCK_PATH)
        clip = created["asset"]["id"]
        self.create_speaker(client, "Speaker", LOCK_PATH)

        client.call("play.start", {"lockstep": True})
        client.call("play.step", {"ticks": 2})
        stats = client.call("audio.stats")
        self.assertEqual(stats["timeSource"], "Simulation")
        voices = [voice for voice in stats["voices"] if voice["clip"]["id"] == clip]
        self.assertEqual(len(voices), 1, stats)
        voice = voices[0]
        self.assertEqual(voice["clip"]["path"], LOCK_PATH)
        self.assertEqual(voice["entity"]["name"], "Speaker")
        self.assertEqual(voice["group"], "Sfx")
        self.assertFalse(voice["spatial"])
        # The voice advanced with simulation time: exactly two ticks of frames.
        self.assertEqual(voice["cursorFrames"], 2 * FRAMES_PER_TICK)
        self.assertEqual(voice["lengthFrames"], 7680)

        # The non-looping sound ends on its own and its voice is released.
        client.call("play.step", {"ticks": 30})
        self.assertEqual(client.call("audio.stats")["voiceCount"], 0)
        client.call("play.stop")

    def test_audio_stats_reports_a_spatial_voice_at_its_entity_position(self) -> None:
        # §13.5: audio.stats reports each voice's position; a spatial source's is its entity's world translation, and it
        # follows the entity from one tick to the next.
        client, _ = self.open_editor_with_scene()
        client.call("entity.create", {"name": "Ear", "components": {"AudioListener": {"Primary": True}}})
        client.call("entity.create", {"name": "Beacon", "components": {
            "Transform": {"Translation": [3, 0, -4]},
            "AudioSource": {"Clip": "engine://Audio/Coin", "PlayOnStart": True, "Spatial": True, "Loop": True},
        }})
        client.call("play.start", {"lockstep": True})
        client.call("play.step", {"ticks": 1})
        voices = client.call("audio.stats")["voices"]
        self.assertEqual(len(voices), 1, voices)
        self.assertEqual(voices[0]["entity"]["name"], "Beacon")
        self.assertTrue(voices[0]["spatial"])
        self.assertEqual(voices[0]["position"], [3.0, 0.0, -4.0])

        client.call("entity.update", {"entity": "/Beacon", "target": "play",
                                      "components": {"Transform": {"Translation": [-2, 1.5, 6]}}})
        client.call("play.step", {"ticks": 1})
        moved = client.call("audio.stats")["voices"]
        self.assertEqual(moved[0]["position"], [-2.0, 1.5, 6.0])
        client.call("play.stop")

    def test_audio_stats_reports_the_device_and_no_voices_in_edit_mode(self) -> None:
        client, _ = self.open_editor_with_scene()
        stats = client.call("audio.stats")
        # A headless editor's engine has no device and pulls frames itself (§10.1).
        self.assertEqual(stats["deviceState"], "None")
        self.assertEqual(stats["timeSource"], "Host")
        self.assertEqual(stats["sampleRate"], 48000)
        self.assertEqual(stats["voiceCount"], 0)
        self.assertEqual(stats["voiceCapacity"], 64)
        self.assertEqual([group["group"] for group in stats["groups"]], ["Music", "Sfx", "Ui", "Ambience"])
        self.assertEqual(stats["voices"], [])

    def test_pause_holds_session_voices_and_stop_releases_them(self) -> None:
        client, _ = self.open_editor_with_scene()
        self.create_speaker(client, "Loop", "engine://Audio/Coin", Loop=True)
        client.call("play.start", {"lockstep": True})
        client.call("play.step", {"ticks": 3})
        cursor = client.call("audio.stats")["voices"][0]["cursorFrames"]
        # The owner's play.pause leaves lockstep and pauses (ADR 0012 decision 8); the session's voices pause with it.
        client.call("play.pause")
        paused = client.call("audio.stats")
        self.assertEqual(paused["voiceCount"], 1)
        self.assertTrue(paused["voices"][0]["paused"])
        self.assertEqual(paused["voices"][0]["cursorFrames"], cursor)
        self.assertEqual(paused["timeSource"], "Host")
        client.call("play.stop")
        self.assertEqual(client.call("audio.stats")["voiceCount"], 0)

    def test_builtin_sound_effect_presets_play(self) -> None:
        client, _ = self.open_editor_with_scene()
        presets = ("Click", "Blip", "Coin", "Jump", "Hit", "Explosion", "PowerUp", "LineClear", "Win", "Lose")
        for preset in presets:
            self.create_speaker(client, preset, f"engine://Audio/{preset}")
        client.call("play.start", {"lockstep": True})
        client.call("play.step", {"ticks": 1})
        voices = client.call("audio.stats")["voices"]
        self.assertEqual(sorted(voice["clip"]["path"] for voice in voices),
                         sorted(f"engine://Audio/{preset}" for preset in presets))
        for voice in voices:
            self.assertEqual(voice["clip"]["type"], "AudioClip")
        client.call("play.stop")

    def test_sound_effect_properties_round_trip_and_undo(self) -> None:
        client, _ = self.open_editor_with_scene()
        client.call("asset.create", {"type": "SoundEffect", "path": LOCK_PATH, "values": LOCK_SOUND})
        properties = client.call("asset.getProperties", {"asset": LOCK_PATH})["values"]
        self.assertEqual(properties["Volume"], 1.0)
        self.assertEqual(properties["Layers"][0]["Notes"], ["A3:0.05", "E4:0.1"])
        patched = client.call("asset.setProperties", {"asset": LOCK_PATH, "values": {"Volume": 0.5, "Seed": 9}})
        self.assertEqual(patched["values"]["Volume"], 0.5)
        self.assertEqual(patched["values"]["Seed"], 9)
        client.call("edit.undo")
        self.assertEqual(client.call("asset.getProperties", {"asset": LOCK_PATH})["values"]["Volume"], 1.0)
        info = client.call("asset.info", {"asset": LOCK_PATH})
        self.assertEqual(info["importer"], "SoundEffect")
        self.assertEqual(info["diagnostics"], [])

    def test_sound_effect_create_rejects_invalid_values(self) -> None:
        client, _ = self.open_editor_with_scene()
        invalid = (
            ({"Layers": [{"Notes": ["H4:0.1"]}]}, "/values/Layers/0/Notes/0"),
            ({"Volume": 3, "Layers": [{"Duration": 0.1}]}, "/values/Volume"),
            ({"Layers": [{"Wave": "Sawtooth", "Duration": 0.1}]}, "/values/Layers/0/Wave"),
            ({"Layers": []}, "/values/Layers"),
        )
        for values, pointer in invalid:
            with self.subTest(values=values):
                params = {"type": "SoundEffect", "path": "Assets/Audio/Bad.sfx", "values": values}
                with self.assertRaises(engine_client.EngineError) as raised:
                    client.call("asset.create", params)
                # Invalid data, as for a material: ValidationFailed located under /values (ADR 0015 decision 28).
                self.assert_engine_error(raised.exception, engine_client.VALIDATION_FAILED, "Validation")
                self.assertEqual(raised.exception.issues[0]["pointer"], pointer)
        self.assertEqual(client.call("asset.list", {"dir": "Assets/Audio"})["assets"], [])

    def test_validate_reports_audio_listener_codes_and_fix_clears_extra_primaries(self) -> None:
        client, _ = self.open_editor_with_scene()
        client.call("entity.create", {"name": "Speaker", "components": {"AudioSource": {"Spatial": True}}})
        unheard = client.call("project.validate", {"scope": "Scene"})
        self.assertIn("AUDIO_NO_LISTENER", {diagnostic["code"] for diagnostic in unheard["diagnostics"]})

        for name in ("EarA", "EarB"):
            client.call("entity.create", {"name": name, "components": {"AudioListener": {"Primary": True}}})
        report = client.call("project.validate", {"scope": "Scene"})
        by_code = {diagnostic["code"]: diagnostic for diagnostic in report["diagnostics"]}
        self.assertNotIn("AUDIO_NO_LISTENER", by_code)
        self.assertIn("AUDIO_MULTIPLE_PRIMARY_LISTENERS", by_code)
        self.assertEqual(by_code["AUDIO_MULTIPLE_PRIMARY_LISTENERS"]["severity"], "Warning")
        self.assertTrue(by_code["AUDIO_MULTIPLE_PRIMARY_LISTENERS"]["autoFixable"])

        fixed = client.call("project.validate", {"scope": "Scene", "fix": ["AUDIO_MULTIPLE_PRIMARY_LISTENERS"]})
        remaining = {diagnostic["code"] for diagnostic in fixed["diagnostics"]}
        self.assertNotIn("AUDIO_MULTIPLE_PRIMARY_LISTENERS", remaining)
        ear_b = client.call("entity.get", {"entity": "/EarB", "components": ["AudioListener"]})
        self.assertFalse(ear_b["entity"]["components"]["AudioListener"]["Primary"])
        ear_a = client.call("entity.get", {"entity": "/EarA", "components": ["AudioListener"]})
        self.assertTrue(ear_a["entity"]["components"]["AudioListener"]["Primary"])

    def test_audio_stats_takes_no_params(self) -> None:
        # audio.stats takes the shared NoParams: any member is an unknown-member InvalidParams (MethodRegistry.h
        # convention 5).
        client, _ = self.open_editor_with_scene()
        with self.assertRaises(engine_client.EngineError) as raised:
            client.call("audio.stats", {"voices": True})
        self.assert_engine_error(raised.exception, engine_client.INVALID_PARAMS)
        self.assertEqual(raised.exception.issues[0]["pointer"], "/voices")

    def test_audio_stats_reports_the_session_music_its_fade_and_its_voices(self) -> None:
        # M40 (Docs/Decisions/0057-m40-music.md decision 7): the play session's music, which agents drive with
        # script.eval in the play context, in audio.stats' music block, with every voice's level (fadeVolume).
        client, _ = self.open_editor_with_scene()
        tracks = {}
        for name in ("TrackA", "TrackB"):
            params = {"type": "SoundEffect", "path": f"Assets/Audio/{name}.sfx", "values": MUSIC_SOUND}
            created = client.call("asset.create", params)
            tracks[name] = created["asset"]["id"]
        # Outside a Play session the block is empty.
        idle = client.call("audio.stats")["music"]
        self.assertEqual(idle["clip"]["id"], "")
        self.assertEqual(idle["voice"], "")
        self.assertEqual(idle["fadingVoices"], [])

        def evaluate(code: str) -> object:
            return client.call("script.eval", {"context": "play", "code": code})["value"]

        client.call("play.start", {"lockstep": True})
        evaluate('Audio.PlayMusic(Assets.Load("Assets/Audio/TrackA.sfx"), { Volume = 0.8, FadeSeconds = 0.5 })')
        client.call("play.step", {"ticks": 15})
        stats = client.call("audio.stats")
        music = stats["music"]
        self.assertEqual(music["clip"]["id"], tracks["TrackA"])
        self.assertEqual(music["clip"]["path"], "Assets/Audio/TrackA.sfx")
        self.assertAlmostEqual(music["volume"], 0.8, places=6)
        self.assertTrue(music["loop"])
        self.assertEqual(music["fadingVoices"], [])
        voices = {voice["voice"]: voice for voice in stats["voices"]}
        first = voices[music["voice"]]
        self.assertEqual(first["group"], "Music")
        self.assertEqual(first["priority"], 1)
        self.assertEqual(first["volume"], 1.0)
        # Halfway through its half-second fade (15 of 30 ticks): half of 0.8.
        self.assertAlmostEqual(first["fadeVolume"], 0.4, places=6)

        # A crossfade to the other track: the first voice fades out while the second fades in, then only the second
        # plays.
        evaluate('Audio.PlayMusic(Assets.Load("Assets/Audio/TrackB.sfx"), { FadeSeconds = 0.25 })')
        crossfading = client.call("audio.stats")["music"]
        self.assertEqual(crossfading["clip"]["id"], tracks["TrackB"])
        self.assertNotEqual(crossfading["voice"], music["voice"])
        self.assertEqual(crossfading["fadingVoices"], [music["voice"]])
        client.call("play.step", {"ticks": 15})
        after = client.call("audio.stats")
        self.assertEqual(after["music"]["voice"], crossfading["voice"])
        self.assertEqual(after["music"]["fadingVoices"], [])
        self.assertEqual([voice["voice"] for voice in after["voices"]], [crossfading["voice"]])
        self.assertEqual(after["voices"][0]["fadeVolume"], 1.0)

        # StopMusic ends the request; its voice fades out to its end.
        evaluate("Audio.StopMusic(0.25)")
        stopped = client.call("audio.stats")["music"]
        self.assertEqual(stopped["clip"]["id"], "")
        self.assertEqual(stopped["voice"], "")
        self.assertEqual(stopped["fadingVoices"], [crossfading["voice"]])
        client.call("play.step", {"ticks": 15})
        self.assertEqual(client.call("audio.stats")["voiceCount"], 0)
        client.call("play.stop")

    def test_audio_stats_reports_a_music_intro_and_the_section_its_voice_plays(self) -> None:
        # M40 (Docs/Decisions/0057-m40-music.md decision 12): PlayMusic's Intro plays once before its clip, as one
        # chained voice; audio.stats names the intro the music asked for, the clip that follows the voice's and whether
        # the voice plays it.
        client, _ = self.open_editor_with_scene()
        ids = {}
        for name in ("Opening", "Loop"):
            params = {"type": "SoundEffect", "path": f"Assets/Audio/{name}.sfx", "values": MUSIC_SOUND}
            ids[name] = client.call("asset.create", params)["asset"]["id"]

        def evaluate(code: str) -> object:
            return client.call("script.eval", {"context": "play", "code": code})["value"]

        client.call("play.start", {"lockstep": True})
        intro = 'Assets.Load("Assets/Audio/Opening.sfx")'
        evaluate(f'Audio.PlayMusic(Assets.Load("Assets/Audio/Loop.sfx"), {{ Intro = {intro} }})')
        client.call("play.step", {"ticks": 2})
        stats = client.call("audio.stats")
        music = stats["music"]
        self.assertEqual(music["clip"]["id"], ids["Loop"])
        self.assertEqual(music["intro"]["id"], ids["Opening"])
        self.assertEqual(music["intro"]["path"], "Assets/Audio/Opening.sfx")
        voices = {voice["voice"]: voice for voice in stats["voices"]}
        opening = voices[music["voice"]]
        self.assertEqual(opening["clip"]["id"], ids["Opening"])
        self.assertEqual(opening["next"]["id"], ids["Loop"])
        self.assertFalse(opening["inNext"])

        # Past the intro the same voice plays its loop, which loops on.
        client.call("play.step", {"ticks": 3 * 64})
        later = client.call("audio.stats")
        self.assertEqual(later["music"]["voice"], music["voice"])
        looping = {voice["voice"]: voice for voice in later["voices"]}[music["voice"]]
        self.assertTrue(looping["inNext"])
        self.assertEqual(looping["next"]["id"], ids["Loop"])
        client.call("play.stop")

    def test_audio_stats_reports_effects_the_reverb_and_ambience(self) -> None:
        # M56 (Docs/Decisions/0076-m56-audio-effects-and-ambience.md decisions 3I and 3M): in lockstep play, group
        # filters and sends set through script.eval, a zone and an AudioSourceEffects added through entity.update, then
        # audio.stats: the four groups with Ambience, each group's filter and send, the voice's own effects and start
        # frame, effectResets and the reverb with the zone's weight.
        client, _ = self.open_editor_with_scene()
        client.call("asset.create", {"type": "SoundEffect", "path": "Assets/Audio/Surf.sfx", "values": MUSIC_SOUND})
        client.call("entity.create", {"name": "Ear", "components": {"AudioListener": {"Primary": True}}})
        client.call("entity.create", {"name": "Surf", "components": {
            "Transform": {"Translation": [0, 0, -2]},
            "AudioSource": {"Clip": "Assets/Audio/Surf.sfx", "PlayOnStart": True, "Loop": True, "Group": "Ambience"},
        }})
        client.call("entity.create", {"name": "Hall", "components": {"Transform": {}}})

        def evaluate(code: str) -> object:
            return client.call("script.eval", {"context": "play", "code": code})["value"]

        client.call("play.start", {"lockstep": True})
        evaluate('Audio.SetGroupFilter("Ambience", { LowPass = 900, HighPass = 60 }); Audio.SetGroupSend("Music", 0.5)')
        # The Hall preset's default Box (half extents 5, 3 and 5 m, a 2 m blend) around the listener: all of its reverb.
        client.call("entity.update", {"entity": "/Hall", "target": "play",
                                      "components": {"AudioReverbZone": {"Preset": "Hall"}}})
        client.call("entity.update", {"entity": "/Surf", "target": "play", "components": {
            "AudioSourceEffects": {"LowPass": 2000, "HighPass": 40, "ReverbSend": 0.5, "StartOffset": 0.25}}})
        # A restart starts at StartOffset: 0.25 s of the 48 kHz clip.
        evaluate('Scene.FindByName("Surf").AudioSource:Play()')
        client.call("play.step", {"ticks": 2})
        stats = client.call("audio.stats")
        groups = {group["group"]: group for group in stats["groups"]}
        self.assertEqual(list(groups), ["Music", "Sfx", "Ui", "Ambience"])
        self.assertEqual((groups["Ambience"]["lowPass"], groups["Ambience"]["highPass"], groups["Ambience"]["send"]),
                         (900, 60, 1))
        self.assertEqual((groups["Music"]["lowPass"], groups["Music"]["send"]), (0, 0.5))
        self.assertEqual((groups["Sfx"]["highPass"], groups["Sfx"]["send"]), (0, 1))
        self.assertEqual(len(stats["voices"]), 1, stats["voices"])
        voice = stats["voices"][0]
        self.assertEqual(voice["entity"]["name"], "Surf")
        self.assertEqual(voice["group"], "Ambience")
        self.assertEqual((voice["lowPass"], voice["highPass"], voice["send"]), (2000, 40, 0.5))
        self.assertEqual(voice["startFrame"], 12000)
        self.assertEqual(stats["effectResets"], 0)
        reverb = stats["reverb"]
        for field, value in (("roomSize", 0.8), ("damping", 0.3), ("width", 1.0), ("wet", 0.3)):
            self.assertAlmostEqual(reverb[field], value, places=5, msg=field)
        self.assertEqual([(zone["entity"]["name"], zone["weight"]) for zone in reverb["zones"]], [("Hall", 1.0)])
        client.call("play.stop")

        # The session's mix is undone with it and the reverb is dry, with no zone listed outside play.
        idle = client.call("audio.stats")
        idle_groups = {group["group"]: group for group in idle["groups"]}
        self.assertEqual((idle_groups["Ambience"]["lowPass"], idle_groups["Ambience"]["highPass"]), (0, 0))
        self.assertEqual(idle_groups["Music"]["send"], 0)
        self.assertEqual(idle["reverb"]["wet"], 0)
        self.assertEqual(idle["reverb"]["zones"], [])

    def test_audio_stats_reports_group_pitch_and_each_voice_effective_pitch(self) -> None:
        # M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decisions 3A and 3L):
        # Audio.SetGroupPitch through script.eval in a lockstep session; audio.stats reports each group's pitch (the
        # request) and each voice's effective pitch (its own times its group's), a ramp's progress included, and the
        # session's end restores 1.
        client, _ = self.open_editor_with_scene()
        client.call("asset.create", {"type": "SoundEffect", "path": "Assets/Audio/Hum.sfx", "values": MUSIC_SOUND})
        self.create_speaker(client, "Hum", "Assets/Audio/Hum.sfx", Loop=True, Pitch=1.5, Group="Ambience")

        def evaluate(code: str) -> object:
            return client.call("script.eval", {"context": "play", "code": code})["value"]

        client.call("play.start", {"lockstep": True})
        evaluate('Audio.SetGroupPitch("Sfx", 0.5); Audio.SetGroupPitch("Ambience", 0.25, 1)')
        self.assertEqual(evaluate('return Audio.GetGroupPitch("Ambience")'), 0.25)
        client.call("play.step", {"ticks": 30})
        stats = client.call("audio.stats")
        groups = {group["group"]: group["pitch"] for group in stats["groups"]}
        self.assertEqual(groups, {"Music": 1, "Sfx": 0.5, "Ui": 1, "Ambience": 0.25})
        self.assertEqual(len(stats["voices"]), 1, stats["voices"])
        voice = stats["voices"][0]
        self.assertEqual(voice["pitch"], 1.5)
        # Half of the one-second ramp (30 ticks of 800 frames, each chunk at the ramp's pitch at its first frame): about
        # 1.5 x 0.625.
        self.assertAlmostEqual(voice["effectivePitch"], 1.5 * 0.625, delta=0.02)
        client.call("play.step", {"ticks": 31})
        self.assertEqual(client.call("audio.stats")["voices"][0]["effectivePitch"], 0.375)
        # Out of range: refused, nothing changes.
        with self.assertRaises(engine_client.EngineError):
            evaluate('Audio.SetGroupPitch("Sfx", 0)')
        self.assertEqual(evaluate('return Audio.GetGroupPitch("Sfx")'), 0.5)
        client.call("play.stop")
        idle = client.call("audio.stats")
        self.assertEqual([group["pitch"] for group in idle["groups"]], [1, 1, 1, 1])


    def test_audio_stats_reports_a_voice_occluded_behind_a_wall_and_one_opted_out(self) -> None:
        # M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decisions 3G and 3L): with the project's
        # Audio.Occlusion.Enabled on, a spatial source behind a box wall plays occluded (the project's Default material,
        # 0.25 and 1,200 Hz; the Hall room around them keeps them indoors, where no Diffraction floor applies), and one
        # beside it whose AudioOcclusion opts it out plays as before.
        client, _ = self.open_editor_with_scene()
        client.call("project.setSettings", {"patch": {"Audio": {"Occlusion": {"Enabled": True}}}})
        client.call("asset.create", {"type": "SoundEffect", "path": "Assets/Audio/Hum.sfx", "values": MUSIC_SOUND})
        client.call("entity.create", {"name": "Ear", "components": {"Transform": {"Translation": [0, 1, 0]},
                                                                    "AudioListener": {"Primary": True}}})
        client.call("entity.create", {"name": "Hall", "components": {"Transform": {"Translation": [0, 1.5, 5]},
                                                                     "AudioRoom": {"HalfExtents": [10, 5, 10]}}})
        client.call("entity.create", {"name": "Wall", "components": {
            "Transform": {"Translation": [0, 1.5, 5]}, "BoxCollider": {"HalfExtents": [5, 3, 0.1]},
            "RigidBody": {"Type": "Static"}}})
        source = {"Clip": "Assets/Audio/Hum.sfx", "PlayOnStart": True, "Loop": True}
        client.call("entity.create", {"name": "Talker", "components": {"Transform": {"Translation": [0, 1, 10]},
                                                                       "AudioSource": source}})
        client.call("entity.create", {"name": "Radio", "components": {"Transform": {"Translation": [1, 1, 10]},
                                                                      "AudioSource": source,
                                                                      "AudioOcclusion": {"Occluded": False}}})
        client.call("play.start", {"lockstep": True})
        client.call("play.step", {"ticks": 2})
        voices = {voice["entity"]["name"]: voice for voice in client.call("audio.stats")["voices"]}
        talker = voices["Talker"]
        self.assertTrue(talker["occluded"])
        self.assertAlmostEqual(talker["occlusionGain"], 0.25, places=6)
        self.assertEqual(talker["occlusionLowPass"], 1200)
        self.assertEqual(talker["lowPass"], 1200)
        self.assertAlmostEqual(talker["occlusionDistance"], 10, places=4)
        self.assertEqual(talker["occlusionPortal"]["id"], "")
        radio = voices["Radio"]
        self.assertFalse(radio["occluded"])
        self.assertEqual((radio["occlusionGain"], radio["occlusionLowPass"], radio["lowPass"]), (1, 0, 0))
        client.call("play.stop")

    def test_audio_occlusion_settings_round_trip_refuse_out_of_range_and_name_unknown_layers(self) -> None:
        # M72 (decisions 3E, 3H and 3L): the Audio section through project.setSettings and getSettings, a value out of
        # its range refused with nothing changed, and an occluding layer Physics.Layers does not declare reported.
        client, _ = self.open_editor_with_scene()
        occlusion = {"Enabled": True, "Layers": ["Default"], "Default": {"Transmission": 0.125, "LowPass": 900},
                     "LayerMaterials": {"Default": {"Transmission": 0.0625, "LowPass": 500}},
                     "Diffraction": {"Transmission": 0.5, "LowPass": 3000}, "MaxDistance": 80, "MaxPortals": 6}
        client.call("project.setSettings", {"patch": {"Audio": {"Occlusion": occlusion}}})
        self.assertEqual(client.call("project.getSettings")["settings"]["Audio"]["Occlusion"], occlusion)
        with self.assertRaises(engine_client.EngineError):
            client.call("project.setSettings", {"patch": {"Audio": {"Occlusion": {"MaxPortals": 9}}}})
        self.assertEqual(client.call("project.getSettings")["settings"]["Audio"]["Occlusion"]["MaxPortals"], 6)

        def unknown_layers() -> list[dict]:
            report = client.call("project.validate", {"scope": "Project"})
            return [diagnostic for diagnostic in report["diagnostics"]
                    if diagnostic["code"] == "AUDIO_OCCLUSION_UNKNOWN_LAYER"]

        self.assertEqual(unknown_layers(), [])
        client.call("project.setSettings", {"patch": {"Audio": {"Occlusion": {"Layers": ["Default", "Wals"]}}}})
        unknown = unknown_layers()
        self.assertEqual([diagnostic["field"] for diagnostic in unknown], ["Audio.Occlusion.Layers[1]"])
        self.assertEqual(unknown[0]["severity"], "Warning")
        self.assertFalse(unknown[0]["autoFixable"])


if __name__ == "__main__":
    unittest.main()
