#include "TestsPCH.h"

#include "Engine/Automation/Methods/AudioMethods.h"

#include "EditorCore/Audio/AudioPreview.h"
#include "EditorCore/EditorContext.h"
#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Audio/AudioEngine.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Support/AutomationTestClient.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <string>

// audio.stats in process, through the editor's server (Architecture §13.5; ADR 0008: "an in-process round trip for every
// method"; Docs/Decisions/0015-m12-decisions.md decision 15); the Runtime's side is tested in
// RuntimeAutomationServerTests.cpp and test_runtime.py. The fixtures' engine contexts get a device-less, deterministic
// AudioEngine.

namespace Engine {

	namespace {

		constexpr AudioEngineSpecification TestAudio{ .Device = AudioDeviceKind::None, .Decoding = AudioDecoding::Deterministic };

		// An entity named `name` with a looping AudioSource of the built-in silent clip.
		void CreateSpeaker(Test::AutomationFixture& fixture, const std::string& name, bool playOnStart)
		{
			const Json components = {
				{ "AudioSource",
					{ { "Clip", BuiltinAssetHandles::SilentClip.ToString() }, { "Loop", true }, { "PlayOnStart", playOnStart }, { "Spatial", false } } },
			};
			const Result<Json> created = fixture.Call("entity.create", Json{ { "name", name }, { "components", components } });
			REQUIRE_MESSAGE(created.has_value(), created.error().ToString());
		}

	}

	TEST_SUITE("Automation")
	{
		TEST_CASE("AudioMethods: audio.stats reports the device, the groups and no voices in Edit mode")
		{
			Test::AutomationFixture fixture("AudioStatsEdit", true, TestAudio);
			const Result<Json> stats = fixture.Call("audio.stats", Json::object());
			REQUIRE_MESSAGE(stats.has_value(), stats.error().ToString());
			CHECK((*stats)["deviceState"] == "None");
			CHECK((*stats)["deviceName"] == "");
			CHECK((*stats)["timeSource"] == "Host");
			CHECK((*stats)["sampleRate"] == 48000);
			CHECK((*stats)["masterVolume"] == 1.0);
			REQUIRE((*stats)["groups"].size() == 4);
			CHECK((*stats)["groups"][0]["group"] == "Music");
			CHECK((*stats)["groups"][1]["group"] == "Sfx");
			CHECK((*stats)["groups"][2]["group"] == "Ui");
			CHECK((*stats)["groups"][3]["group"] == "Ambience");
			CHECK((*stats)["voiceCount"] == 0);
			CHECK((*stats)["voiceCapacity"] == 64);
			CHECK((*stats)["voices"].empty());
		}

		TEST_CASE("AudioMethods: audio.stats lists a lockstep session's voices with their clip and entity")
		{
			Test::AutomationFixture fixture("AudioStatsPlay", true, TestAudio);
			CreateSpeaker(fixture, "Speaker", true);
			CreateSpeaker(fixture, "Quiet", false);
			REQUIRE(fixture.Call("play.start", Json{ { "lockstep", true } }).has_value());
			REQUIRE(fixture.Call("play.step", Json{ { "ticks", 3 } }).has_value());
			const Result<Json> stats = fixture.Call("audio.stats", Json::object());
			REQUIRE_MESSAGE(stats.has_value(), stats.error().ToString());
			CHECK((*stats)["timeSource"] == "Simulation");
			REQUIRE((*stats)["voiceCount"] == 1);
			const Json& voice = (*stats)["voices"][0];
			CHECK(JsonReader(voice["voice"]).ReadString().value_or(std::string()).size() == 16);
			CHECK(voice["clip"]["id"] == BuiltinAssetHandles::SilentClip.ToString());
			CHECK(voice["clip"]["path"] == "engine://Audio/Silence");
			CHECK(voice["clip"]["type"] == "AudioClip");
			CHECK(voice["entity"]["name"] == "Speaker");
			CHECK(voice["entity"]["path"] == "/Speaker");
			CHECK(voice["group"] == "Sfx");
			CHECK(voice["volume"] == 1.0);
			CHECK(voice["loop"] == true);
			CHECK(voice["spatial"] == false);
			CHECK(voice["position"].empty());
			CHECK(voice["paused"] == false);
			// Three lockstep ticks of the 4,800-frame looping clip.
			CHECK(voice["cursorFrames"] == 2400);
			CHECK(voice["lengthFrames"] == 4800);

			REQUIRE(fixture.Call("play.stop", Json::object()).has_value());
			const Result<Json> stopped = fixture.Call("audio.stats", Json::object());
			REQUIRE(stopped.has_value());
			CHECK((*stopped)["voiceCount"] == 0);
			CHECK((*stopped)["timeSource"] == "Host");
		}

		// M40 (Docs/Decisions/0057-m40-music.md decision 7): the session's music, which agents drive through script.eval.
		TEST_CASE("AudioMethods: audio.stats reports the session's music, its voices and their levels")
		{
			Test::AutomationFixture fixture("AudioStatsMusic", true, TestAudio);
			const Result<Json> idle = fixture.Call("audio.stats", Json::object());
			REQUIRE_MESSAGE(idle.has_value(), idle.error().ToString());
			CHECK((*idle)["music"]["clip"]["id"] == "");
			CHECK((*idle)["music"]["voice"] == "");
			CHECK((*idle)["music"]["fadingVoices"].empty());

			REQUIRE(fixture.Call("play.start", Json{ { "lockstep", true } }).has_value());
			const Json play = { { "context", "play" },
				{ "code", "Audio.PlayMusic(Assets.Load(\"engine://Audio/Silence\"), { Volume = 0.5, FadeSeconds = 0.1 })" } };
			const Result<Json> played = fixture.Call("script.eval", play);
			REQUIRE_MESSAGE(played.has_value(), played.error().ToString());
			// Three ticks of the fade's 4,800 frames: half of 0.5.
			REQUIRE(fixture.Call("play.step", Json{ { "ticks", 3 } }).has_value());
			const Result<Json> stats = fixture.Call("audio.stats", Json::object());
			REQUIRE_MESSAGE(stats.has_value(), stats.error().ToString());
			const Json& music = (*stats)["music"];
			CHECK(music["clip"]["id"] == BuiltinAssetHandles::SilentClip.ToString());
			CHECK(music["clip"]["path"] == "engine://Audio/Silence");
			CHECK(music["volume"] == 0.5);
			CHECK(music["loop"] == true);
			CHECK(music["fadingVoices"].empty());
			REQUIRE((*stats)["voiceCount"] == 1);
			const Json& voice = (*stats)["voices"][0];
			CHECK(voice["voice"] == music["voice"]);
			CHECK(voice["group"] == "Music");
			CHECK(voice["priority"] == 1);
			CHECK(voice["entity"]["id"] == "");
			CHECK(voice["volume"] == 1.0);
			CHECK(voice["fadeVolume"] == 0.25);
			CHECK(voice["next"]["id"] == "");
			CHECK(voice["inNext"] == false);
			CHECK(music["intro"]["id"] == "");

			const Json stop = { { "context", "play" }, { "code", "Audio.StopMusic(0.1)" } };
			REQUIRE(fixture.Call("script.eval", stop).has_value());
			const Result<Json> stopped = fixture.Call("audio.stats", Json::object());
			REQUIRE(stopped.has_value());
			CHECK((*stopped)["music"]["clip"]["id"] == "");
			CHECK((*stopped)["music"]["voice"] == "");
			CHECK((*stopped)["music"]["fadingVoices"] == Json::array({ music["voice"] }));
			REQUIRE(fixture.Call("play.stop", Json::object()).has_value());
			const Result<Json> ended = fixture.Call("audio.stats", Json::object());
			REQUIRE(ended.has_value());
			CHECK((*ended)["voiceCount"] == 0);
			CHECK((*ended)["music"]["fadingVoices"].empty());
		}

		// M56 (Docs/Decisions/0076-m56-audio-effects-and-ambience.md decision 3I): the fourth group, the groups' filters and sends,
		// a voice's effects and start frame, and the listener's reverb with the zones it blends.
		TEST_CASE("AudioMethods: audio.stats reports the Ambience group, the groups' and voices' effects, the start frames and the listener's reverb")
		{
			Test::AutomationFixture fixture("AudioStatsEffects", true, TestAudio);
			CreateSpeaker(fixture, "Speaker", true);
			const Json effects = { { "LowPass", 900 }, { "HighPass", 30 }, { "ReverbSend", 2 }, { "StartOffset", 0.05 } };
			REQUIRE(fixture.Call("entity.update", Json{ { "entity", "/Speaker" }, { "components", { { "AudioSourceEffects", effects } } } }).has_value());
			const Json zone = { { "AudioReverbZone", { { "Shape", "Sphere" }, { "Radius", 50 } } } };
			REQUIRE(fixture.Call("entity.create", Json{ { "name", "Cave" }, { "components", zone } }).has_value());
			REQUIRE(fixture.Call("play.start", Json{ { "lockstep", true } }).has_value());
			const Json mix = { { "context", "play" }, { "code", "Audio.SetGroupFilter(\"Ambience\", { LowPass = 500 }); Audio.SetGroupSend(\"Music\", 0.5)" } };
			REQUIRE(fixture.Call("script.eval", mix).has_value());
			REQUIRE(fixture.Call("play.step", Json{ { "ticks", 1 } }).has_value());
			const Result<Json> stats = fixture.Call("audio.stats", Json::object());
			REQUIRE_MESSAGE(stats.has_value(), stats.error().ToString());
			const Json& groups = (*stats)["groups"];
			REQUIRE(groups.size() == 4);
			CHECK(groups[0]["send"] == 0.5);
			CHECK(groups[1]["send"] == 1.0);
			CHECK(groups[2]["send"] == 0.0);
			CHECK(groups[3]["group"] == "Ambience");
			CHECK(groups[3]["lowPass"] == 500.0);
			CHECK(groups[3]["highPass"] == 0.0);
			CHECK(groups[3]["send"] == 1.0);
			REQUIRE((*stats)["voiceCount"] == 1);
			const Json& voice = (*stats)["voices"][0];
			CHECK(voice["lowPass"] == 900.0);
			CHECK(voice["highPass"] == 30.0);
			CHECK(voice["send"] == 2.0);
			// 0.05 s of the 48 kHz silent clip.
			CHECK(voice["startFrame"] == 2400);
			CHECK((*stats)["effectResets"] == 0);
			const Json& reverb = (*stats)["reverb"];
			CHECK(reverb["wet"] == static_cast<double>(0.45f));
			CHECK(reverb["roomSize"] == static_cast<double>(0.9f));
			REQUIRE(reverb["zones"].size() == 1);
			CHECK(reverb["zones"][0]["entity"]["name"] == "Cave");
			CHECK(reverb["zones"][0]["weight"] == 1.0);

			// Outside play the engine's reverb is dry and no zone is listed.
			REQUIRE(fixture.Call("play.stop", Json::object()).has_value());
			const Result<Json> stopped = fixture.Call("audio.stats", Json::object());
			REQUIRE(stopped.has_value());
			CHECK((*stopped)["reverb"]["wet"] == 0.0);
			CHECK((*stopped)["reverb"]["zones"].empty());
			CHECK((*stopped)["groups"][3]["lowPass"] == 0.0);
		}

		// M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3J).
		TEST_CASE("AudioMethods: audio.stats reports each group's pitch and each voice's effective pitch")
		{
			Test::AutomationFixture fixture("AudioStatsPitch", true, TestAudio);
			CreateSpeaker(fixture, "Speaker", true);
			REQUIRE(fixture.Call("entity.update", Json{ { "entity", "/Speaker" }, { "components", { { "AudioSource", { { "Pitch", 1.5 } } } } } }).has_value());
			REQUIRE(fixture.Call("play.start", Json{ { "lockstep", true } }).has_value());
			const Json pitch = { { "context", "play" }, { "code", "Audio.SetGroupPitch(\"Sfx\", 0.5); Audio.SetGroupPitch(\"Ambience\", 0.25, 3)" } };
			REQUIRE(fixture.Call("script.eval", pitch).has_value());
			REQUIRE(fixture.Call("play.step", Json{ { "ticks", 1 } }).has_value());
			const Result<Json> stats = fixture.Call("audio.stats", Json::object());
			REQUIRE_MESSAGE(stats.has_value(), stats.error().ToString());
			const Json& groups = (*stats)["groups"];
			REQUIRE(groups.size() == 4);
			CHECK(groups[0]["pitch"] == 1.0);
			CHECK(groups[1]["pitch"] == 0.5);
			CHECK(groups[2]["pitch"] == 1.0);
			// The request, never the ramp's progress.
			CHECK(groups[3]["pitch"] == 0.25);
			REQUIRE((*stats)["voiceCount"] == 1);
			const Json& voice = (*stats)["voices"][0];
			CHECK(voice["pitch"] == 1.5);
			CHECK(voice["effectivePitch"] == 0.75);

			// The session's end restores the editor's pitches.
			REQUIRE(fixture.Call("play.stop", Json::object()).has_value());
			const Result<Json> stopped = fixture.Call("audio.stats", Json::object());
			REQUIRE(stopped.has_value());
			CHECK((*stopped)["groups"][1]["pitch"] == 1.0);
			CHECK((*stopped)["groups"][3]["pitch"] == 1.0);
		}

		// M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3J): the occlusion fields of the session's
		// voices, with the project's switch on: a talker beyond a stone wall (a Custom occluder: half the level, 800 Hz), first
		// through it, then round through the doorway as it opens; a radio beside it opted out.
		TEST_CASE("AudioMethods: audio.stats reports each voice's occlusion gain, low-pass, distance and portal")
		{
			Test::AutomationFixture fixture("AudioStatsOcclusion", true, TestAudio);
			REQUIRE(fixture.Call("project.setSettings", Json{ { "patch", { { "Audio", { { "Occlusion", { { "Enabled", true } } } } } } } }).has_value());
			const auto create = [&fixture](const std::string& name, const Json& components)
			{
				const Result<Json> created = fixture.Call("entity.create", Json{ { "name", name }, { "components", components } });
				REQUIRE_MESSAGE(created.has_value(), created.error().ToString());
			};
			const auto at = [](double x, double y, double z)
			{
				return Json{ { "Translation", Json::array({ x, y, z }) } };
			};
			create("Ear", { { "Transform", at(0, 1, 0) }, { "AudioListener", Json::object() } });
			create("Near", { { "Transform", at(0, 1.5, 0) }, { "AudioRoom", { { "HalfExtents", Json::array({ 5, 3, 5 }) } } } });
			create("Far", { { "Transform", at(0, 1.5, 10.2) }, { "AudioRoom", { { "HalfExtents", Json::array({ 5, 3, 5 }) } } } });
			create("Wall", { { "Transform", at(0, 1.5, 5.1) }, { "BoxCollider", { { "HalfExtents", Json::array({ 5, 3, 0.1 }) } } }, { "RigidBody", { { "Type", "Static" } } }, { "AudioOccluder", { { "Material", "Custom" }, { "Transmission", 0.5 }, { "LowPass", 800 } } } });
			create("Door", { { "Transform", at(3, 1, 5.1) }, { "AudioPortal", { { "Openness", 0 } } } });
			const Json source = { { "Clip", BuiltinAssetHandles::SilentClip.ToString() }, { "Loop", true }, { "PlayOnStart", true } };
			create("Talker", { { "Transform", at(0, 1, 10) }, { "AudioSource", source } });
			create("Radio", { { "Transform", at(0, 1, 10) }, { "AudioSource", source }, { "AudioOcclusion", { { "Occluded", false } } } });
			REQUIRE(fixture.Call("play.start", Json{ { "lockstep", true } }).has_value());
			REQUIRE(fixture.Call("play.step", Json{ { "ticks", 1 } }).has_value());
			const auto voiceOf = [](const Json& stats, const std::string& name)
			{
				for (const Json& voice : stats["voices"])
				{
					if (voice["entity"]["name"] == name)
						return voice;
				}
				FAIL("no voice of " << name);
				return Json();
			};

			Result<Json> stats = fixture.Call("audio.stats", Json::object());
			REQUIRE_MESSAGE(stats.has_value(), stats.error().ToString());
			REQUIRE((*stats)["voiceCount"] == 2);
			Json talker = voiceOf(*stats, "Talker");
			CHECK(talker["occluded"] == true);
			CHECK(talker["occlusionGain"] == 0.5);
			CHECK(talker["occlusionLowPass"] == 800.0);
			CHECK(talker["occlusionDistance"] == 10.0);
			CHECK(talker["occlusionPortal"]["id"] == "");
			CHECK(talker["lowPass"] == 800.0);
			const Json radio = voiceOf(*stats, "Radio");
			CHECK(radio["occluded"] == false);
			CHECK(radio["occlusionGain"] == 1.0);
			CHECK(radio["occlusionLowPass"] == 0.0);
			CHECK(radio["occlusionDistance"] == 0.0);
			CHECK(radio["occlusionPortal"]["id"] == "");

			// The door ajar: round through it, louder than the wall, heard from it.
			const Json open = { { "context", "play" }, { "code", "Scene.FindAllByName(\"Door\")[1].AudioPortal.Openness = 0.8" } };
			REQUIRE(fixture.Call("script.eval", open).has_value());
			REQUIRE(fixture.Call("play.step", Json{ { "ticks", 1 } }).has_value());
			stats = fixture.Call("audio.stats", Json::object());
			REQUIRE(stats.has_value());
			talker = voiceOf(*stats, "Talker");
			CHECK(talker["occluded"] == true);
			CHECK(talker["occlusionGain"] == static_cast<double>(0.8f));
			CHECK(talker["occlusionLowPass"] == 0.0);
			const double length = std::sqrt(9.0 + 5.1 * 5.1) + std::sqrt(9.0 + 4.9 * 4.9);
			CHECK(JsonReader(talker["occlusionDistance"]).ReadDouble().value_or(0.0) == doctest::Approx(length).epsilon(1.0e-5));
			CHECK(talker["occlusionPortal"]["name"] == "Door");
			CHECK(talker["occlusionPortal"]["path"] == "/Door");
			REQUIRE(fixture.Call("play.stop", Json::object()).has_value());
		}

		TEST_CASE("AudioMethods: audio.stats reports an asset-browser preview without an entity")
		{
			Test::AutomationFixture fixture("AudioStatsPreview", true, TestAudio);
			AudioPreview* preview = fixture.GetEditor().GetAudioPreview();
			REQUIRE(preview != nullptr);
			REQUIRE(preview->Play(BuiltinAssetHandles::SilentClip).has_value());
			const Result<Json> stats = fixture.Call("audio.stats", Json::object());
			REQUIRE_MESSAGE(stats.has_value(), stats.error().ToString());
			REQUIRE((*stats)["voiceCount"] == 1);
			const Json& voice = (*stats)["voices"][0];
			CHECK(voice["group"] == "Ui");
			CHECK(voice["entity"]["id"] == "");
			CHECK(voice["priority"] == AudioPreviewPriority);
			preview->Stop();
		}

		TEST_CASE("AudioMethods: audio.stats is Unsupported without an audio engine and takes no params")
		{
			Test::AutomationFixture silent("AudioStatsNone");
			const Json response = silent.Request("audio.stats", Json::object());
			REQUIRE(response.contains("error"));
			CHECK(response["error"]["data"]["errorCode"] == Json("Unsupported"));

			Test::AutomationFixture fixture("AudioStatsParams", true, TestAudio);
			const Json unknown = fixture.Request("audio.stats", Json{ { "voices", true } });
			REQUIRE(unknown.contains("error"));
			CHECK(unknown["error"]["code"] == Json(-32602));
		}
	}

}
