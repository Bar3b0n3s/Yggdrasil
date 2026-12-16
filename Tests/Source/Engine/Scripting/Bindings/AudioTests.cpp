#include "TestsPCH.h"
#include "Engine/Scripting/ScriptApiRegistry.h"

#include "Engine/Asset/AudioClipData.h"
#include "Engine/Audio/AudioEngine.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Scene/AudioPropagation.h"
#include "Engine/Scene/AudioSystem.h"
#include "Engine/Scene/Components/AudioListenerComponent.h"
#include "Engine/Scene/Components/AudioPortalComponent.h"
#include "Engine/Scene/Components/AudioReverbZoneComponent.h"
#include "Engine/Scene/Components/AudioRoomComponent.h"
#include "Engine/Scene/Components/AudioSourceComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SessionMusic.h"
#include "Engine/Scene/TransformSystem.h"
#include "Engine/Scripting/ScriptTestHost.h"
#include "Support/AudioTestData.h"
#include "Support/ExpectLog.h"
#include "Support/PhysicsTestScene.h"
#include "Support/ScriptTestFixture.h"

#include <doctest/doctest.h>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Engine {

	namespace {

		// A test run's host for Test.GetMusic, which needs one; the music bindings use none of its services.
		class MusicTestHost final : public IScriptTestHost
		{
		public:
			void Report(const ScriptTestReport& /*report*/) override {}
			void OnScriptError(const ScriptError& /*error*/, bool /*fatal*/) override {}
			void OnExpectedScriptError(const ScriptError& /*error*/) override {}
			[[nodiscard]] Status InjectInput(const Json& /*event*/) override { return {}; }
			[[nodiscard]] Status CaptureScreenshot(std::string_view /*name*/) override { return {}; }
			[[nodiscard]] Status BeginAudioCapture(uint32_t /*ticks*/) override { return {}; }
			[[nodiscard]] bool IsAudioCaptureReady() const override { return false; }
			[[nodiscard]] Result<AudioLevels> EndAudioCapture() override { return AudioLevels{}; }
			void CancelAudioCapture() override {}
			[[nodiscard]] Status ReloadScript(AssetHandle /*script*/) override { return {}; }
			[[nodiscard]] uint64_t ComputeStateHash() const override { return 0; }
			[[nodiscard]] ScriptExtractionState GetLastExtraction() const override { return {}; }
			[[nodiscard]] std::optional<glm::vec3> GetExtractedPosition(UUID /*entity*/) const override { return std::nullopt; }
			[[nodiscard]] std::optional<glm::vec3> GetProjectedPosition(UUID /*entity*/) const override { return std::nullopt; }
			void OnDebugBreak() override {}
		};

		class AudioBindingFixture
		{
		public:
			explicit AudioBindingFixture(bool readOnly = false, RunModes mode = RunModes::Editor)
				: Script({ .Mode = mode, .TestMode = true, .ReadOnly = readOnly, .TestHost = &Host })
			{
				auto clip = CreateRef<AudioClipData>();
				clip->FrameCount = 4800;
				clip->Bytes = Test::MakeTonePcm16Bytes({});
				Script.GetAssetManager().Publish(AssetHandle(51), clip, "Assets/Tone.wav");
				// M40: an intro of the tone's format, and one of another rate.
				auto intro = CreateRef<AudioClipData>();
				intro->FrameCount = 2400;
				intro->Bytes = Test::MakeTonePcm16Bytes({ .FrameCount = 2400 });
				Script.GetAssetManager().Publish(AssetHandle(52), intro, "Assets/Intro.sfx");
				auto other = CreateRef<AudioClipData>();
				other->SampleRate = 44100;
				other->FrameCount = 4410;
				other->Bytes = Test::MakeTonePcm16Bytes({ .SampleRate = 44100, .FrameCount = 4410 });
				Script.GetAssetManager().Publish(AssetHandle(53), other, "Assets/Other.sfx");
				const auto entity = Script.GetScene().CreateEntity("Source");
				AudioSourceComponent source;
				source.Clip.SetHandle(AssetHandle(51));
				source.Spatial = false;
				source.Loop = true;
				entity.AddComponent<AudioSourceComponent>(source);
			}
			~AudioBindingFixture()
			{
				Script.Stop();
				Script.Audio = nullptr;
				Script.Music = nullptr;
			}
			Status Start()
			{
				ENGINE_TRY_ASSIGN(Audio, AudioEngine::Create({ .Device = AudioDeviceKind::None, .Decoding = AudioDecoding::Deterministic }, Vfs));
				System = CreateScope<AudioSystem>(Script.GetScene(), AudioSystemSpecification{ .Audio = Audio.get(), .Assets = Script.GetAssets() });
				System->Start();
				Script.Audio = System.get();
				// M40: the session's music, which a play session makes beside its AudioSystem.
				Music = CreateScope<SessionMusic>(SessionMusicSpecification{ .Audio = Audio.get(), .Assets = Script.GetAssets() });
				Script.Music = Music.get();
				return Script.Start();
			}
			VirtualFileSystem Vfs{};
			MusicTestHost Host{};
			Test::ScriptTestFixture Script;
			Scope<AudioEngine> Audio{};
			Scope<AudioSystem> System{};
			Scope<SessionMusic> Music{};
		};

	}

	namespace {

		// M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3I): sound through walls without an
		// audio engine. Two rooms along +Z walled at z = 4 with Door1 in the wall; the Talker (a spatial source, the inverse law
		// from 1 to 50 m) in R2 at (0, 1, 6), the Ear (the primary AudioListener) in R1 at (0, 1, 1). Each was elsewhere at the
		// last fixed step (its PreviousWorldTransform), so at the scene's interpolation alpha 0.5 both are rendered at
		// (0, 1, 3.5), in R1, and the rooms and Door1 far down +Z (the W72.2 review's finding 5), where the rooms hold neither
		// and the door joins nothing: the queries must read where they all are.
		class OcclusionBindingFixture
		{
		public:
			explicit OcclusionBindingFixture(RunModes mode = RunModes::Editor)
				: Script({ .Mode = mode, .TestMode = true })
			{
				Scene& scene = Script.GetScene();
				const auto place = [&scene](std::string_view name, const glm::vec3& position)
				{
					Entity entity = scene.CreateEntity(std::string(name));
					entity.Patch<TransformComponent>([&position](TransformComponent& transform)
					{
						transform.Translation = position;
					});
					return entity;
				};
				place("R1", glm::vec3(0.0f, 1.5f, 2.0f)).AddComponent<AudioRoomComponent>(AudioRoomComponent{ .HalfExtents = glm::vec3(5.0f, 3.0f, 2.0f) });
				place("R2", glm::vec3(0.0f, 1.5f, 6.0f)).AddComponent<AudioRoomComponent>(AudioRoomComponent{ .HalfExtents = glm::vec3(5.0f, 3.0f, 2.0f) });
				static_cast<void>(Test::AddBoxBody(scene, "Wall1", glm::vec3(0.0f, 1.5f, 4.0f), glm::vec3(5.0f, 3.0f, 0.1f), BodyType::Static));
				place("Door1", glm::vec3(0.0f, 1.0f, 4.0f)).AddComponent<AudioPortalComponent>();
				Entity talker = place("Talker", glm::vec3(0.0f, 1.0f, 6.0f));
				// The default source: spatial, the inverse law from 1 to 50 m.
				talker.AddComponent<AudioSourceComponent>();
				place("Ear", glm::vec3(0.0f, 1.0f, 1.0f)).AddComponent<AudioListenerComponent>(AudioListenerComponent{ .Primary = true });
				TransformSystem::Update(scene);
				const auto previous = [&scene](std::string_view name, const glm::vec3& position)
				{
					scene.FindEntityByPath(std::string("/") + std::string(name)).AddComponent<PreviousWorldTransformComponent>(PreviousWorldTransformComponent{ .Matrix = glm::translate(glm::mat4(1.0f), position) });
				};
				previous("Talker", glm::vec3(0.0f, 1.0f, 1.0f));
				previous("Ear", glm::vec3(0.0f, 1.0f, 6.0f));
				previous("R1", glm::vec3(0.0f, 1.5f, 42.0f));
				previous("R2", glm::vec3(0.0f, 1.5f, 46.0f));
				previous("Door1", glm::vec3(0.0f, 1.0f, 40.0f));
				scene.SetInterpolationAlpha(0.5f);
			}
			~OcclusionBindingFixture()
			{
				Script.Stop();
				Script.Physics = nullptr;
				Script.AudioOcclusion = nullptr;
			}
			Status Start()
			{
				ENGINE_TRY_ASSIGN(Physics, PhysicsSystem::Create({ .RuntimeScene = &Script.GetScene(), .Gravity = glm::vec3(0), .Assets = Script.GetAssets() }));
				Script.Physics = Physics.get();
				Script.AudioOcclusion = &Model;
				return Script.Start();
			}
			Test::ScriptTestFixture Script;
			Scope<PhysicsSystem> Physics{};
			AudioOcclusionModel Model{};
		};

	}

	static void CheckAudioBinding(Test::ScriptTestFixture& fixture, std::string_view source)
	{
		const auto result = fixture.Evaluate(source);
		if (!result)
			INFO(result.error().ToString());
		REQUIRE(result);
		CHECK(result->Value.Get() == true);
	}

	static void AudioMixerCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
	{
		AudioBindingFixture fixture(false, mode);
		REQUIRE(fixture.Start());
		CheckAudioBinding(fixture.Script, R"(
local clip = Assets.Load("Assets/Tone.wav")
assert(clip)
Audio.PlayOneShot(clip)
for _, group in {"Music", "Sfx", "Ui", "Ambience"} do
assert(Audio.GetGroupVolume(group) == 1)
Audio.SetGroupVolume(group, 0.5)
assert(Audio.GetGroupVolume(group) == 0.5)
Audio.PlayOneShot(clip, vector.create(1,2,3), 0.25, group)
end
assert(Audio.GetGroupVolume("sfx") == 0.5)
return true
)");
		const auto voices = fixture.Audio->GetVoices();
		REQUIRE(voices.size() == 5);
		CHECK(std::ranges::count_if(voices, [](const auto& voice)
		{
			return !voice.Settings.Spatial && voice.Settings.Group == AudioGroup::Sfx && voice.Settings.Volume == 1;
		}) == 1);
		CHECK(std::ranges::count_if(voices, [](const auto& voice)
		{
			return voice.Settings.Spatial && voice.Settings.Volume == 0.25f && voice.Transform.Position == glm::vec3(1, 2, 3);
		}) == 4);
		std::array<float, 1600> samples{};
		REQUIRE(fixture.Audio->ReadFrames(samples));
		CHECK(std::ranges::any_of(samples, [](float sample)
		{
			return sample != 0;
		}));
		CHECK(fixture.Audio->GetStats().DeviceKind == AudioDeviceKind::None);
		CHECK(fixture.Script.ExternalMutations.size() == 1);
		const auto coverage = fixture.Script.GetApi().GetCoverage(mode);
		REQUIRE(coverage);
		// The mixer's members; the music's are AudioMusicCoverage's.
		constexpr std::array<std::string_view, 3> MixerMembers = { "PlayOneShot", "SetGroupVolume", "GetGroupVolume" };
		for (const auto& member : coverage->Members)
			if (member.Owner == "Audio" && std::ranges::find(MixerMembers, member.Member) != MixerMembers.end())
			{
				CAPTURE(member.Member);
				CHECK(member.Calls > 0);
				for (const auto& value : member.EnumValues)
				{
					CAPTURE(value.ValueName);
					CHECK(value.Count > 0);
				}
			}
		snapshots.push_back(*coverage);
	}

	// M40 (Docs/Decisions/0057-m40-music.md decision 6): the session's music through the Audio module, and Test.GetMusic.
	static void AudioMusicCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
	{
		AudioBindingFixture fixture(false, mode);
		REQUIRE(fixture.Start());
		CheckAudioBinding(fixture.Script, R"(
local clip = Assets.Load("Assets/Tone.wav")
assert(Audio.GetMusic() == nil)
assert(Test.GetMusic() == nil)
Audio.PlayMusic(clip, { Volume = 0.5, FadeSeconds = 0.05, Loop = false })
local music = Audio.GetMusic()
assert(music.Clip == clip and music.Volume == 0.5 and music.Loop == false)
-- The same clip keeps its voice: the request follows, the voice is not restarted.
Audio.PlayMusic(clip, { Volume = 0.75 })
music = Audio.GetMusic()
assert(music.Volume == 0.75 and music.Loop == true)
Audio.StopMusic(0.025)
assert(Audio.GetMusic() == nil)
-- Asked for again while it fades out, the clip's voice is taken back rather than restarted.
Audio.PlayMusic(clip)
return true
)");
		// One voice all along: kept, faded out, reclaimed at its volume.
		const std::vector<AudioVoiceInfo> voices = fixture.Audio->GetVoices();
		REQUIRE(voices.size() == 1);
		CHECK(fixture.Audio->GetStats().StartedVoices == 1);
		const AudioVoiceInfo& voice = voices.front();
		CHECK(voice.Settings.Group == AudioGroup::Music);
		CHECK(voice.Priority == AudioSystemMusicPriority);
		CHECK(voice.Settings.Loop);
		CHECK(voice.FadeVolume == 1.0f);
		CHECK(voice.FadeEnd == AudioFadeEnd::Hold);
		// Test.GetMusic reads the snapshot of the last AudioUpdate phase.
		CheckAudioBinding(fixture.Script, "return Test.GetMusic() == nil");
		fixture.Music->Update();
		CheckAudioBinding(fixture.Script, std::format(R"(
local voice = Test.GetMusic()
assert(voice.Voice == "{:016x}", voice.Voice)
assert(voice.Clip == Assets.Load("Assets/Tone.wav"))
assert(voice.CursorFrames == 0 and voice.LengthFrames == 4800)
assert(voice.FadeVolume == 1 and voice.FadingOut == 0)
return true
)",
											  voice.Voice.GetValue()));
		CHECK(fixture.Script.ExternalMutations.size() == 1);
		const auto coverage = fixture.Script.GetApi().GetCoverage(mode);
		REQUIRE(coverage);
		for (const auto& member : coverage->Members)
			if ((member.Owner == "Audio" && member.Member.ends_with("Music")) || (member.Owner == "Test" && member.Member == "GetMusic"))
			{
				CAPTURE(member.Owner);
				CAPTURE(member.Member);
				CHECK(member.Calls > 0);
			}
		snapshots.push_back(*coverage);
	}

	static void AudioSourceCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
	{
		AudioBindingFixture fixture(false, mode);
		REQUIRE(fixture.Start());
		CheckAudioBinding(fixture.Script, R"(
local source = Scene.FindByName("Source").AudioSource
assert(not source:IsPlaying())
source:Play()
assert(source:IsPlaying())
source:Pause()
assert(not source:IsPlaying())
source:Resume()
assert(source:IsPlaying())
source:Stop()
assert(not source:IsPlaying())
return true
)");
		CHECK(fixture.Audio->GetVoices().empty());
		CHECK(fixture.Audio->GetStats().StartedVoices == 1);
		const auto coverage = fixture.Script.GetApi().GetCoverage(mode);
		REQUIRE(coverage);
		for (const auto& member : coverage->Members)
			if (member.Owner == "AudioSource" && member.Kind == ScriptApiMemberKind::Method)
			{
				CAPTURE(member.Member);
				CHECK(member.Calls > 0);
			}
		snapshots.push_back(*coverage);
	}

	// M56 (Docs/Decisions/0076-m56-audio-effects-and-ambience.md decision 3H): the group filters and sends, AudioSource:Play's
	// offset, Test.GetAudioSource and Test.GetReverb, every AudioGroup value through each mixer function.
	static void AudioEffectsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
	{
		AudioBindingFixture fixture(false, mode);
		REQUIRE(fixture.Start());
		CheckAudioBinding(fixture.Script, R"(
for _, group in {"Music", "Sfx", "Ui", "Ambience"} do
	local filter = Audio.GetGroupFilter(group)
	assert(filter.LowPass == 0 and filter.HighPass == 0)
	Audio.SetGroupFilter(group, { LowPass = 800, HighPass = 40, Seconds = 0.5 })
	filter = Audio.GetGroupFilter(group)
	assert(filter.LowPass == 800 and filter.HighPass == 40)
	Audio.SetGroupSend(group, 0.25)
	assert(Audio.GetGroupSend(group) == 0.25)
end
Audio.SetGroupFilter("Sfx", {})
assert(Audio.GetGroupFilter("Sfx").LowPass == 0)
local source = Scene.FindByName("Source")
source.AudioSource:Play(0.05)
local voice = Test.GetAudioSource(source)
assert(voice and voice.StartFrame == 2400 and voice.CursorFrames == 2400 and voice.LengthFrames == 4800)
assert(voice.LowPass == 0 and voice.HighPass == 0 and voice.Send == 1 and #voice.Voice == 16)
-- M72: an unoccluded voice (this fixture's AudioSystem has no physics): its full gain, no occlusion.
assert(voice.Gain == 1 and voice.OcclusionLowPass == 0 and voice.OcclusionDistance == 0 and voice.OcclusionPortal == nil)
local reverb = Test.GetReverb()
assert(reverb and reverb.Wet == 0)
return true
)");
		const auto coverage = fixture.Script.GetApi().GetCoverage(mode);
		REQUIRE(coverage);
		constexpr std::array<std::string_view, 4> EffectMembers = { "SetGroupFilter", "GetGroupFilter", "SetGroupSend", "GetGroupSend" };
		for (const auto& member : coverage->Members)
			if (member.Owner == "Audio" && std::ranges::find(EffectMembers, member.Member) != EffectMembers.end())
			{
				CAPTURE(member.Member);
				CHECK(member.Calls > 0);
				for (const auto& value : member.EnumValues)
				{
					CAPTURE(value.ValueName);
					CHECK(value.Count > 0);
				}
			}
		snapshots.push_back(*coverage);
	}

	// M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3I): the group pitch, every AudioGroup through
	// both functions, one-shot options and the music's pitch.
	static void AudioPitchCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
	{
		AudioBindingFixture fixture(false, mode);
		REQUIRE(fixture.Start());
		CheckAudioBinding(fixture.Script, R"(
for _, group in {"Music", "Sfx", "Ui", "Ambience"} do
	assert(Audio.GetGroupPitch(group) == 1)
	Audio.SetGroupPitch(group, 0.25, 3)
	assert(Audio.GetGroupPitch(group) == 0.25)
	Audio.SetGroupPitch(group, 0.5)
	assert(Audio.GetGroupPitch(group) == 0.5)
end
local clip = Assets.Load("Assets/Tone.wav")
Audio.PlayOneShot(clip, nil, 1, "Ui", { Pitch = 0.5, LowPass = 800, HighPass = 40, Send = 2 })
Audio.PlayMusic(clip, { Pitch = 0.75 })
assert(Audio.GetMusic().Pitch == 0.75)
local source = Scene.FindByName("Source")
source.AudioSource:Play()
assert(Test.GetAudioSource(source).Pitch == 0.5)
return true
)");
		const auto coverage = fixture.Script.GetApi().GetCoverage(mode);
		REQUIRE(coverage);
		constexpr std::array<std::string_view, 2> PitchMembers = { "SetGroupPitch", "GetGroupPitch" };
		for (const auto& member : coverage->Members)
			if (member.Owner == "Audio" && std::ranges::find(PitchMembers, member.Member) != PitchMembers.end())
			{
				CAPTURE(member.Member);
				CHECK(member.Calls > 0);
				for (const auto& value : member.EnumValues)
				{
					CAPTURE(value.ValueName);
					CHECK(value.Count > 0);
				}
			}
		snapshots.push_back(*coverage);
	}

	// M72 (decision 3I): GetPropagation and GetAudibility, each through an entity, a point and a listener point.
	static void AudioOcclusionCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
	{
		OcclusionBindingFixture fixture(mode);
		REQUIRE(fixture.Start());
		CheckAudioBinding(fixture.Script, R"(
local talker = Scene.FindByName("Talker")
local door = Scene.FindByName("Door1")
local heard = Audio.GetPropagation(talker)
assert(heard.Portal == door and not heard.Direct)
assert(Audio.GetPropagation(vector.create(0, 1, 6), vector.create(0, 1, 1)).Portal == door)
assert(math.abs(Audio.GetAudibility(talker) - 0.2) < 1e-5)
assert(math.abs(Audio.GetAudibility(vector.create(0, 1, 6), talker, vector.create(0, 1, 1)) - 0.2) < 1e-5)
return true
)");
		const auto coverage = fixture.Script.GetApi().GetCoverage(mode);
		REQUIRE(coverage);
		for (const auto& member : coverage->Members)
			if (member.Owner == "Audio" && (member.Member == "GetPropagation" || member.Member == "GetAudibility"))
			{
				CAPTURE(member.Member);
				CHECK(member.Calls > 0);
			}
		snapshots.push_back(*coverage);
	}

	namespace Test {

		void RunAudioBindingsCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
		{
			AudioMixerCoverage(mode, snapshots);
			AudioMusicCoverage(mode, snapshots);
			AudioSourceCoverage(mode, snapshots);
			AudioEffectsCoverage(mode, snapshots);
			AudioPitchCoverage(mode, snapshots);
			AudioOcclusionCoverage(mode, snapshots);
		}

	}

	TEST_SUITE("Scripting")
	{
		TEST_CASE("AudioBindings: one-shots and enum group mixing drive a device-free mixer")
		{
			std::vector<ScriptApiCoverage> snapshots;
			AudioMixerCoverage(RunModes::Editor, snapshots);
		}

		TEST_CASE("AudioBindings: source proxy controls playback pause resume and stop")
		{
			std::vector<ScriptApiCoverage> snapshots;
			AudioSourceCoverage(RunModes::Editor, snapshots);
		}

		TEST_CASE("AudioBindings: PlayMusic, StopMusic and GetMusic drive the session's music and Test.GetMusic reads its voice")
		{
			std::vector<ScriptApiCoverage> snapshots;
			AudioMusicCoverage(RunModes::Editor, snapshots);
		}

		// M40 (Docs/Decisions/0057-m40-music.md decision 12): PlayMusic's Intro plays before its clip, GetMusic reports it as
		// asked, and Test.GetMusic reports the voice's intro and whether it still plays it.
		TEST_CASE("AudioBindings: PlayMusic's intro plays before its clip and GetMusic and Test.GetMusic report it")
		{
			AudioBindingFixture fixture;
			REQUIRE(fixture.Start());
			CheckAudioBinding(fixture.Script, R"(
local clip = Assets.Load("Assets/Tone.wav")
local intro = Assets.Load("Assets/Intro.sfx")
Audio.PlayMusic(clip, { Intro = intro })
local music = Audio.GetMusic()
assert(music.Clip == clip and music.Intro == intro)
return true
)");
			const std::vector<AudioVoiceInfo> voices = fixture.Audio->GetVoices();
			REQUIRE(voices.size() == 1);
			CHECK(voices.front().ClipName == AssetHandle(52).ToString());
			CHECK(voices.front().NextClipName == AssetHandle(51).ToString());
			fixture.Music->Update();
			CheckAudioBinding(fixture.Script, R"(
local voice = Test.GetMusic()
assert(voice.Clip == Assets.Load("Assets/Tone.wav") and voice.Intro == Assets.Load("Assets/Intro.sfx"))
assert(voice.InIntro and voice.LengthFrames == 2400)
return true
)");
			// Past the intro the voice plays its clip.
			std::vector<float> frames(2 * 2600);
			REQUIRE(fixture.Audio->ReadFrames(frames));
			fixture.Music->Update();
			CheckAudioBinding(fixture.Script, R"(
local voice = Test.GetMusic()
assert(not voice.InIntro and voice.LengthFrames == 4800 and voice.CursorFrames == 200, voice.CursorFrames)
-- Without an intro, GetMusic's Intro is nil.
Audio.StopMusic()
Audio.PlayMusic(Assets.Load("Assets/Intro.sfx"))
return Audio.GetMusic().Intro == nil
)");
		}

		TEST_CASE("AudioBindings: the music calls refuse a nil clip, unknown or out-of-range options and a host without music")
		{
			AudioBindingFixture fixture;
			REQUIRE(fixture.Start());
			CheckAudioBinding(fixture.Script, R"(
local clip = Assets.Load("Assets/Tone.wav")
local function refused(fn, expected)
	local ok, message = pcall(fn)
	assert(not ok and string.find(message, expected, 1, true), message)
end
refused(function() Audio.PlayMusic(nil) end, "expected AssetRef")
refused(function() Audio.PlayMusic("Assets/Tone.wav") end, "expected AssetRef")
refused(function() Audio.PlayMusic(clip, 1) end, "expected MusicOptions table")
refused(function() Audio.PlayMusic(clip, { Volum = 1 }) end, "unknown MusicOptions key 'Volum'")
-- A key over 32 bytes is named by its length (the W40.1 review's finding 8).
refused(function() Audio.PlayMusic(clip, { [string.rep("x", 40)] = 1 }) end, "unknown MusicOptions key 'a key of 40 bytes'")
refused(function() Audio.PlayMusic(clip, { [1] = 1 }) end, "MusicOptions keys are")
refused(function() Audio.PlayMusic(clip, { Intro = 1 }) end, "options.Intro expected AssetRef")
refused(function() Audio.PlayMusic(clip, { Intro = Scene.FindByName("Source") }) end, "options.Intro expected AssetRef, got another engine value")
refused(function() Audio.PlayMusic(clip, { Intro = Assets.Load("Assets/Other.sfx") }) end, "differ")
refused(function() Audio.PlayMusic(clip, { Volume = "loud" }) end, "options.Volume expected number")
refused(function() Audio.PlayMusic(clip, { FadeSeconds = true }) end, "options.FadeSeconds expected number")
refused(function() Audio.PlayMusic(clip, { Loop = 1 }) end, "options.Loop expected boolean")
refused(function() Audio.PlayMusic(clip, { Volume = -1 }) end, "Volume must be finite and from 0 to 1")
refused(function() Audio.PlayMusic(clip, { Volume = 0/0 }) end, "Volume must be finite and from 0 to 1")
refused(function() Audio.PlayMusic(clip, { Volume = math.huge }) end, "Volume must be finite and from 0 to 1")
refused(function() Audio.PlayMusic(clip, { Volume = 1e300 }) end, "Volume must be finite and from 0 to 1")
-- The W40.2 review: a Volume above 1 is refused (the fader would clip a held level above it).
refused(function() Audio.PlayMusic(clip, { Volume = 1 + 1e-9 }) end, "Volume must be finite and from 0 to 1")
refused(function() Audio.PlayMusic(clip, { FadeSeconds = 61 }) end, "fade must be finite and from 0 to 60 seconds")
refused(function() Audio.PlayMusic(clip, { FadeSeconds = -1 }) end, "fade must be finite and from 0 to 60 seconds")
refused(function() Audio.StopMusic(-0.5) end, "fade must be finite and from 0 to 60 seconds")
refused(function() Audio.StopMusic(math.huge) end, "NaN or infinity")
assert(Audio.GetMusic() == nil)
return true
)");
			CHECK(fixture.Audio->GetVoices().empty());
			CHECK(fixture.Script.ExternalMutations.empty());

			// A read-only evaluation refuses both writes before any effect; the read stays allowed.
			AudioBindingFixture readOnly(true);
			REQUIRE(readOnly.Start());
			CheckAudioBinding(readOnly.Script, R"(
local clip = Assets.Load("Assets/Tone.wav")
assert(not pcall(Audio.PlayMusic, clip))
assert(not pcall(Audio.StopMusic))
return Audio.GetMusic() == nil
)");
			CHECK(readOnly.Audio->GetVoices().empty());

			// A host without music (outside a play session: the edit evaluation, a fixture without one) raises "audio is
			// unavailable" for every music call, Test.GetMusic's included (the W40.1 review's finding 8).
			MusicTestHost testHost;
			Test::ScriptTestFixture withoutMusic({ .TestMode = true, .TestHost = &testHost });
			REQUIRE(withoutMusic.Start());
			CheckAudioBinding(withoutMusic, R"(
for _, fn in { function() Audio.PlayMusic(nil) end, function() Audio.StopMusic() end, function() Audio.GetMusic() end,
	function() Test.GetMusic() end } do
	local ok, message = pcall(fn)
	assert(not ok and string.find(message, "audio is unavailable", 1, true), message)
end
return true
)");
		}

		// The W40.1 review's finding 7: Audio.GetMusic returns the Volume as the script asked for it, never its float.
		TEST_CASE("AudioBindings: GetMusic returns the music's Volume exactly as asked")
		{
			AudioBindingFixture fixture;
			REQUIRE(fixture.Start());
			CheckAudioBinding(fixture.Script, R"(
Audio.PlayMusic(Assets.Load("Assets/Tone.wav"), { Volume = 0.3 })
return Audio.GetMusic().Volume == 0.3
)");
		}

		TEST_CASE("AudioBindings: invalid values fail without voices mix changes or invalidation")
		{
			AudioBindingFixture fixture;
			REQUIRE(fixture.Start());
			CheckAudioBinding(fixture.Script, R"(
local clip = Assets.Load("Assets/Tone.wav")
for _, fn in {
	function() Audio.PlayOneShot("Assets/Tone.wav") end,
	function() Audio.PlayOneShot(clip, Color.New(1,1,1)) end,
	function() Audio.PlayOneShot(clip, vector.create(math.huge,0,0)) end,
	function() Audio.PlayOneShot(clip, nil, -1) end,
	function() Audio.PlayOneShot(clip, nil, 0/0) end,
	function() Audio.PlayOneShot(clip, nil, 1, "missing") end,
	function() Audio.SetGroupVolume("missing", 1) end,
	function() Audio.SetGroupVolume("Music", -1) end,
	function() Audio.SetGroupVolume("Sfx", math.huge) end,
	function() Audio.GetGroupVolume(1) end,
} do
	local ok, message = pcall(fn)
	assert(not ok and type(message) == "string")
end
assert(Audio.GetGroupVolume("Music") == 1 and Audio.GetGroupVolume("Sfx") == 1)
return true
)");
			CHECK(fixture.Audio->GetStats().StartedVoices == 0);
			CHECK(fixture.Script.ExternalMutations.empty());
		}

		TEST_CASE("AudioBindings: one-shots past the per-frame limit raise a located error")
		{
			AudioBindingFixture fixture;
			REQUIRE(fixture.Start());
			// A loop well within the watchdog budget may not grow the host's one-shot requests without bound.
			CheckAudioBinding(fixture.Script, std::format(R"(
local clip = Assets.Load("Assets/Tone.wav")
for _ = 1, {0} do Audio.PlayOneShot(clip) end
for _ = 1, 100 do
	local ok, message = pcall(function() Audio.PlayOneShot(clip) end)
	assert(not ok and string.find(message, "at most {0} one-shots start per frame", 1, true), message)
end
return true
)",
												  MaxAudioOneShotsPerFrame));
			CHECK(fixture.Audio->GetStats().StartedVoices == MaxAudioOneShotsPerFrame);
			CHECK(fixture.Audio->GetStats().LiveVoices == MaxAudioVoices);

			// Unprotected, the refusal is a located script error of the calling line.
			const Test::ExpectLog logged(LogLevel::Error, std::format("at most {} one-shots start per frame", MaxAudioOneShotsPerFrame));
			const auto refused = fixture.Script.Evaluate("local clip = Assets.Load(\"Assets/Tone.wav\")\nAudio.PlayOneShot(clip)\nreturn true");
			REQUIRE_FALSE(refused.has_value());
			CAPTURE(refused.error().ToString());
			CHECK(refused.error().ToString().find(std::format("at most {} one-shots start per frame", MaxAudioOneShotsPerFrame)) != std::string::npos);
			CHECK(refused.error().GetLocation().Line == 2);

			// The next frame admits one-shots again.
			fixture.System->Update(0.0);
			CheckAudioBinding(fixture.Script, "Audio.PlayOneShot(Assets.Load(\"Assets/Tone.wav\"))\nreturn true");
			CHECK(fixture.Audio->GetStats().StartedVoices == MaxAudioOneShotsPerFrame + 1);
		}

		TEST_CASE("AudioBindings: read-only evaluation rejects playback and mix writes before effects")
		{
			AudioBindingFixture fixture(true);
			REQUIRE(fixture.Start());
			CheckAudioBinding(fixture.Script, R"(
local source = Scene.FindByName("Source").AudioSource
local clip = Assets.Load("Assets/Tone.wav")
for _, fn in {
	function() Audio.PlayOneShot(clip) end,
	function() Audio.SetGroupVolume("Sfx", 0.5) end,
	function() source:Play() end,
	function() source:Pause() end,
	function() source:Resume() end,
	function() source:Stop() end,
} do assert(not pcall(fn)) end
assert(not source:IsPlaying() and Audio.GetGroupVolume("Sfx") == 1)
return true
)");
			CHECK(fixture.Audio->GetStats().StartedVoices == 0);
			CHECK(fixture.Script.ExternalMutations.empty());
		}

		TEST_CASE("AudioBindings: SetGroupFilter and SetGroupSend set the session's mix and the getters read the request")
		{
			std::vector<ScriptApiCoverage> snapshots;
			AudioEffectsCoverage(RunModes::Editor, snapshots);
			AudioBindingFixture fixture;
			REQUIRE(fixture.Start());
			CheckAudioBinding(fixture.Script, R"(
Audio.SetGroupFilter("Ambience", { LowPass = 1200, Seconds = 2 })
Audio.SetGroupSend("Music", 0.5)
local filter = Audio.GetGroupFilter("Ambience")
-- The request, never the ramp's progress.
assert(filter.LowPass == 1200 and filter.HighPass == 0)
return true
)");
			CHECK(fixture.Audio->GetGroupFilter(AudioGroup::Ambience) == AudioFilterSettings{ .LowPass = 1200.0f });
			CHECK(fixture.Audio->GetGroupSend(AudioGroup::Music) == 0.5f);
		}

		TEST_CASE("AudioBindings: the filter and send calls refuse unknown groups, keys and values out of range, and are checked and ignored without an engine")
		{
			AudioBindingFixture fixture;
			REQUIRE(fixture.Start());
			for (const std::string_view call : {
					 "Audio.SetGroupFilter('Wind', {})",
					 "Audio.SetGroupFilter('Sfx', { LowPass = 5 })",
					 "Audio.SetGroupFilter('Sfx', { HighPass = 20001 })",
					 "Audio.SetGroupFilter('Sfx', { LowPass = 0/0 })",
					 "Audio.SetGroupFilter('Sfx', { Seconds = -1 })",
					 "Audio.SetGroupFilter('Sfx', { Seconds = 61 })",
					 "Audio.SetGroupFilter('Sfx', { Q = 1 })",
					 "Audio.SetGroupFilter('Sfx', { LowPass = '500' })",
					 "Audio.SetGroupFilter('Sfx', 500)",
					 "Audio.SetGroupFilter('Sfx')",
					 "Audio.SetGroupSend('Sfx', -0.1)",
					 "Audio.SetGroupSend('Sfx', 1.5)",
					 "Audio.SetGroupSend('Sfx', math.huge)",
					 "Audio.SetGroupSend('Nope', 0.5)",
					 "Audio.GetGroupFilter('Nope')",
					 "Audio.GetGroupSend({})",
				 })
			{
				CAPTURE(call);
				// The refusal is a located script error naming the function.
				const Test::ExpectLog refused(LogLevel::Error, call.substr(0, call.find('(')));
				CHECK_FALSE(fixture.Script.Evaluate(call));
			}
			CHECK(fixture.Audio->GetMix() == MakeDefaultAudioMix());

			// A play session without an audio engine (a test run's discovery) checks the calls, ignores them and reads the default
			// mix.
			fixture.Script.Audio = nullptr;
			{
				const Test::ExpectLog refused(LogLevel::Error, "Audio.SetGroupFilter");
				CHECK_FALSE(fixture.Script.Evaluate("Audio.SetGroupFilter('Sfx', { LowPass = 5 })"));
			}
			CheckAudioBinding(fixture.Script, R"(
Audio.SetGroupFilter("Sfx", { LowPass = 500 })
Audio.SetGroupSend("Ui", 1)
assert(Audio.GetGroupFilter("Sfx").LowPass == 0)
assert(Audio.GetGroupSend("Ui") == 0 and Audio.GetGroupSend("Sfx") == 1 and Audio.GetGroupSend("Ambience") == 1)
return true
)");
			CHECK(fixture.Audio->GetMix() == MakeDefaultAudioMix());
		}

		TEST_CASE("AudioBindings: AudioSource:Play takes an optional offset and refuses a negative or non-finite one")
		{
			AudioBindingFixture fixture;
			REQUIRE(fixture.Start());
			for (const std::string_view call : {
					 "Scene.FindByName('Source').AudioSource:Play(-0.5)",
					 "Scene.FindByName('Source').AudioSource:Play(0/0)",
					 "Scene.FindByName('Source').AudioSource:Play(math.huge)",
					 "Scene.FindByName('Source').AudioSource:Play(3601)",
					 "Scene.FindByName('Source').AudioSource:Play('1')",
				 })
			{
				CAPTURE(call);
				const Test::ExpectLog refused(LogLevel::Error, "AudioSource:Play");
				CHECK_FALSE(fixture.Script.Evaluate(call));
			}
			CHECK(fixture.Audio->GetVoices().empty());
			CheckAudioBinding(fixture.Script, R"(
local source = Scene.FindByName("Source").AudioSource
source:Play(0.025)
return source:IsPlaying()
)");
			const std::vector<AudioVoiceInfo> voices = fixture.Audio->GetVoices();
			REQUIRE(voices.size() == 1);
			CHECK(voices.front().StartFrame == 1200);
			// A looping source takes an offset past its clip modulo the clip (0.125 s of a 0.1 s clip).
			CheckAudioBinding(fixture.Script, R"(
Scene.FindByName("Source").AudioSource:Play(0.125)
return true
)");
			REQUIRE(fixture.Audio->GetVoices().size() == 1);
			CHECK(fixture.Audio->GetVoices().front().StartFrame == 1200);
			CheckAudioBinding(fixture.Script, R"(
Scene.FindByName("Source").AudioSource:Play()
return true
)");
			CHECK(fixture.Audio->GetVoices().front().StartFrame == 0);
		}

		TEST_CASE("AudioBindings: Test.GetAudioSource and Test.GetReverb read a source's voice and the listener's reverb in a test run")
		{
			std::vector<ScriptApiCoverage> snapshots;
			AudioEffectsCoverage(RunModes::Editor, snapshots);
			AudioBindingFixture fixture;
			REQUIRE(fixture.Start());
			// Without a voice, nil (and both read nil without audio, below).
			CheckAudioBinding(fixture.Script, R"(
return Test.GetAudioSource(Scene.FindByName("Source")) == nil
)");
			Entity cave = fixture.Script.GetScene().CreateEntity("Cave");
			cave.AddComponent<AudioReverbZoneComponent>(AudioReverbZoneComponent{ .Shape = AudioZoneShape::Sphere, .Radius = 100.0f });
			fixture.System->Update(1.0 / 60.0);
			CheckAudioBinding(fixture.Script, R"(
local reverb = Test.GetReverb()
return math.abs(reverb.Wet - 0.45) < 1e-6 and math.abs(reverb.RoomSize - 0.9) < 1e-6
)");
			fixture.Script.Audio = nullptr;
			CheckAudioBinding(fixture.Script, R"(
return Test.GetReverb() == nil and Test.GetAudioSource(Scene.FindByName("Source")) == nil
)");
		}

		TEST_CASE("AudioBindings: SetGroupPitch and GetGroupPitch drive the session's pitch and read 1 without an audio engine")
		{
			std::vector<ScriptApiCoverage> snapshots;
			AudioPitchCoverage(RunModes::Editor, snapshots);
			AudioBindingFixture fixture;
			REQUIRE(fixture.Start());
			CheckAudioBinding(fixture.Script, R"(
local source = Scene.FindByName("Source")
source.AudioSource.Group = "Ambience"
source.AudioSource:Play()
Audio.SetGroupPitch("Ambience", 0.25, 3)
Audio.SetGroupPitch("Sfx", 2)
-- The request, never the ramp's progress.
assert(Audio.GetGroupPitch("Ambience") == 0.25 and Audio.GetGroupPitch("Sfx") == 2 and Audio.GetGroupPitch("Music") == 1)
return true
)");
			CHECK(fixture.Audio->GetGroupPitch(AudioGroup::Ambience) == 0.25f);
			CHECK(fixture.Audio->GetGroupPitch(AudioGroup::Sfx) == 2.0f);
			// The ramp is the engine's: three seconds of frames, so a third of it after one second. The looping Ambience source's
			// voice plays at the ramp's pitch at the last chunk's first frame (47,520 of 144,000 frames).
			std::vector<float> samples(static_cast<size_t>(48000) * AudioChannelCount);
			REQUIRE(fixture.Audio->ReadFrames(samples));
			CHECK(fixture.Audio->GetMix().Pitches[std::to_underlying(AudioGroup::Ambience)] == 0.25f);
			const std::vector<AudioVoiceInfo> voices = fixture.Audio->GetVoices();
			const auto ambience = std::ranges::find_if(voices, [](const AudioVoiceInfo& voice)
			{
				return voice.Settings.Group == AudioGroup::Ambience;
			});
			REQUIRE(ambience != voices.end());
			CHECK(ambience->EffectivePitch == doctest::Approx(1.0 - 0.75 * (47520.0 / 144000.0)).epsilon(1.0e-6));
			for (const std::string_view call : {
					 "Audio.SetGroupPitch('Wind', 1)",
					 "Audio.SetGroupPitch('Sfx', 0)",
					 "Audio.SetGroupPitch('Sfx', 0.005)",
					 "Audio.SetGroupPitch('Sfx', 16.5)",
					 "Audio.SetGroupPitch('Sfx', 0/0)",
					 "Audio.SetGroupPitch('Sfx', math.huge)",
					 "Audio.SetGroupPitch('Sfx', 1, -1)",
					 "Audio.SetGroupPitch('Sfx', 1, 61)",
					 "Audio.SetGroupPitch('Sfx', 1, 0/0)",
					 "Audio.SetGroupPitch('Sfx')",
					 "Audio.SetGroupPitch('Sfx', '1')",
					 "Audio.GetGroupPitch('Nope')",
				 })
			{
				CAPTURE(call);
				const Test::ExpectLog refused(LogLevel::Error, call.substr(0, call.find('(')));
				CHECK_FALSE(fixture.Script.Evaluate(call));
			}
			CHECK(fixture.Audio->GetGroupPitch(AudioGroup::Sfx) == 2.0f);
			// A play session without an audio engine checks the calls, ignores them and reads 1.
			fixture.Script.Audio = nullptr;
			{
				const Test::ExpectLog refused(LogLevel::Error, "Audio.SetGroupPitch");
				CHECK_FALSE(fixture.Script.Evaluate("Audio.SetGroupPitch('Sfx', 0)"));
			}
			CheckAudioBinding(fixture.Script, R"(
Audio.SetGroupPitch("Ui", 0.5, 1)
assert(Audio.GetGroupPitch("Ui") == 1 and Audio.GetGroupPitch("Ambience") == 1)
return true
)");
			CHECK(fixture.Audio->GetGroupPitch(AudioGroup::Ui) == 1.0f);
		}

		TEST_CASE("AudioBindings: PlayOneShot's options and PlayMusic's Pitch are checked before the mixer, with or without an engine")
		{
			AudioBindingFixture fixture;
			REQUIRE(fixture.Start());
			CheckAudioBinding(fixture.Script, R"(
local clip = Assets.Load("Assets/Tone.wav")
Audio.PlayOneShot(clip, vector.create(0, 0, -2), 1, "Sfx", { Pitch = 0.5, Occluded = true, LowPass = 800, HighPass = 40, Send = 2 })
Audio.PlayOneShot(clip, nil, nil, nil, { Occluded = false })
Audio.PlayMusic(clip, { Pitch = 1.5 })
local music = Audio.GetMusic()
assert(music.Pitch == 1.5)
return true
)");
			const std::vector<AudioVoiceInfo> voices = fixture.Audio->GetVoices();
			REQUIRE(voices.size() == 3);
			CHECK(voices[0].Settings.Pitch == 0.5f);
			CHECK(voices[0].Settings.Filter == AudioFilterSettings{ .LowPass = 800.0f, .HighPass = 40.0f });
			CHECK(voices[0].Settings.ReverbSend == 2.0f);
			CHECK(voices[0].Settings.Spatial);
			CHECK(voices[1].Settings.Pitch == 1.0f);
			CHECK(voices[1].Settings.ReverbSend == 1.0f);
			CHECK(voices[2].Settings.Group == AudioGroup::Music);
			CHECK(voices[2].Settings.Pitch == 1.5f);

			const auto refuseAll = [&fixture]()
			{
				for (const std::string_view call : {
						 "Audio.PlayOneShot(Assets.Load('Assets/Tone.wav'), nil, 1, 'Sfx', { Pitch = 0 })",
						 "Audio.PlayOneShot(Assets.Load('Assets/Tone.wav'), nil, 1, 'Sfx', { Pitch = 0/0 })",
						 "Audio.PlayOneShot(Assets.Load('Assets/Tone.wav'), nil, 1, 'Sfx', { Pitch = 1e300 })",
						 "Audio.PlayOneShot(Assets.Load('Assets/Tone.wav'), nil, 1, 'Sfx', { LowPass = 5 })",
						 "Audio.PlayOneShot(Assets.Load('Assets/Tone.wav'), nil, 1, 'Sfx', { HighPass = 20001 })",
						 "Audio.PlayOneShot(Assets.Load('Assets/Tone.wav'), nil, 1, 'Sfx', { Send = 4.5 })",
						 "Audio.PlayOneShot(Assets.Load('Assets/Tone.wav'), nil, 1, 'Sfx', { Send = -1 })",
						 "Audio.PlayOneShot(Assets.Load('Assets/Tone.wav'), nil, 1, 'Sfx', { Volume = 1 })",
						 "Audio.PlayOneShot(Assets.Load('Assets/Tone.wav'), nil, 1, 'Sfx', { Pitch = '1' })",
						 "Audio.PlayOneShot(Assets.Load('Assets/Tone.wav'), nil, 1, 'Sfx', { Occluded = 1 })",
						 "Audio.PlayOneShot(Assets.Load('Assets/Tone.wav'), nil, 1, 'Sfx', { Occluded = 'true' })",
						 "Audio.PlayOneShot(Assets.Load('Assets/Tone.wav'), nil, 1, 'Sfx', { [1] = 2 })",
						 "Audio.PlayOneShot(Assets.Load('Assets/Tone.wav'), nil, 1, 'Sfx', 2)",
						 "Audio.PlayMusic(Assets.Load('Assets/Tone.wav'), { Pitch = 0 })",
						 "Audio.PlayMusic(Assets.Load('Assets/Tone.wav'), { Pitch = 17 })",
						 "Audio.PlayMusic(Assets.Load('Assets/Tone.wav'), { Pitch = 0/0 })",
						 "Audio.PlayMusic(Assets.Load('Assets/Tone.wav'), { Pitch = true })",
					 })
				{
					CAPTURE(call);
					const std::string_view function = call.substr(0, call.find('('));
					const Test::ExpectLog refused(LogLevel::Error, function);
					CHECK_FALSE(fixture.Script.Evaluate(call));
				}
			};
			refuseAll();
			CHECK(fixture.Audio->GetVoices().size() == 3);
			CHECK(fixture.Music->GetState()->Pitch == 1.5);
			// Without an engine the same calls are refused alike; valid ones are checked and play nothing.
			fixture.Script.Audio = nullptr;
			refuseAll();
			CheckAudioBinding(fixture.Script, R"(
Audio.PlayOneShot(Assets.Load("Assets/Tone.wav"), nil, 1, "Sfx", { Pitch = 2 })
return true
)");
			CHECK(fixture.Audio->GetVoices().size() == 3);
		}

		// The regression case of the simulation-transform read: the rendered poses put the talker and the ear together in R1.
		TEST_CASE("AudioBindings: GetPropagation and GetAudibility read the simulation's transforms, never the interpolated ones, and work without an audio engine")
		{
			OcclusionBindingFixture fixture;
			REQUIRE(fixture.Start());
			REQUIRE(fixture.Script.Audio == nullptr);
			REQUIRE(fixture.Script.Music == nullptr);
			CheckAudioBinding(fixture.Script, R"(
local talker = Scene.FindByName("Talker")
local door = Scene.FindByName("Door1")
-- Through Door1: 3 m from the ear to the door, 2 m on; heard from the doorway's direction at the path's length.
local heard = Audio.GetPropagation(talker)
assert(not heard.Direct and heard.Portal == door and heard.Gain == 1 and heard.LowPass == 0)
assert(math.abs(heard.Distance - 5) < 1e-5 and math.abs(heard.Position.z - 6) < 1e-5 and math.abs(heard.Position.x) < 1e-5)
-- The talker's own source law: 1 / (1 + (5 - 1)).
assert(math.abs(Audio.GetAudibility(talker) - 0.2) < 1e-5)
-- A point in the ear's room, through nothing: the straight path, the default law (Inverse, 1 to 50 m).
local near = Audio.GetPropagation(vector.create(0, 1, 3))
assert(near.Direct and near.Gain == 1 and near.Portal == nil and math.abs(near.Distance - 2) < 1e-5)
assert(math.abs(Audio.GetAudibility(vector.create(0, 1, 3)) - 0.5) < 1e-5)
-- With the door closed, the wall's default material: 0.25 and 1,200 Hz.
door.AudioPortal.Openness = 0
local walled = Audio.GetPropagation(talker)
assert(walled.Direct and walled.Gain == 0.25 and walled.LowPass == 1200 and walled.Portal == nil)
assert(math.abs(Audio.GetAudibility(talker) - 0.25 / (1 + 4)) < 1e-6)
door.AudioPortal.Openness = 1
return true
)");
			// A non-spatial source is heard at 1; points out of the physics range or not finite, and an unknown entity, are refused.
			fixture.Script.GetScene().FindEntityByPath("/Talker").Patch<AudioSourceComponent>([](AudioSourceComponent& source)
			{
				source.Spatial = false;
			});
			CheckAudioBinding(fixture.Script, R"(
return Audio.GetAudibility(Scene.FindByName("Talker")) == 1
)");
			for (const std::string_view call : {
					 "Audio.GetPropagation(vector.create(0/0, 0, 0))",
					 "Audio.GetPropagation(vector.create(1e30, 0, 0))",
					 "Audio.GetPropagation(vector.zero, vector.create(0, math.huge, 0))",
					 "Audio.GetPropagation('Talker')",
					 "Audio.GetAudibility(vector.zero, 42)",
					 "Audio.GetAudibility(vector.zero, nil, 'here')",
				 })
			{
				CAPTURE(call);
				const Test::ExpectLog refused(LogLevel::Error, call.substr(0, call.find('(')));
				CHECK_FALSE(fixture.Script.Evaluate(call));
			}
			// Outside a play session (no occlusion model): "audio is unavailable".
			fixture.Script.AudioOcclusion = nullptr;
			const Test::ExpectLog unavailable(LogLevel::Error, "audio is unavailable");
			CHECK_FALSE(fixture.Script.Evaluate("Audio.GetPropagation(vector.zero)"));
		}

		// M72's W72.3 (decision 3G's per-tick lever): the queries of one tick share the listener side, built once.
		TEST_CASE("AudioBindings: GetPropagation and GetAudibility of one tick and listener build the listener side once")
		{
			OcclusionBindingFixture fixture;
			REQUIRE(fixture.Start());
			Scene& scene = fixture.Script.GetScene();
			const uint64_t before = scene.GetEntitiesVisited();
			CheckAudioBinding(fixture.Script, R"(
local talker = Scene.FindByName("Talker")
local first = Audio.GetAudibility(talker)
return Audio.GetAudibility(talker) == first and Audio.GetPropagation(talker).Gain == 1
)");
			const uint64_t once = scene.GetEntitiesVisited() - before;
			CHECK(once > 0);
			CheckAudioBinding(fixture.Script, R"(
return Audio.GetAudibility(Scene.FindByName("Talker")) > 0
)");
			CHECK(scene.GetEntitiesVisited() - before == once);
		}

		TEST_CASE("AudioBindings: GetAudibility's listener argument replaces the listener")
		{
			OcclusionBindingFixture fixture;
			REQUIRE(fixture.Start());
			CheckAudioBinding(fixture.Script, R"(
local talker = Scene.FindByName("Talker")
-- A listener point equals the propagation to that point; nil reads the selected listener (the Ear).
local point = vector.create(3, 1, 7)
local there = Audio.GetPropagation(talker, point)
assert(there.Direct and math.abs(there.Distance - math.sqrt(10)) < 1e-5)
assert(math.abs(Audio.GetAudibility(talker, nil, point) - 1 / (1 + (math.sqrt(10) - 1))) < 1e-5)
assert(Audio.GetAudibility(talker, nil, nil) == Audio.GetAudibility(talker))
assert(math.abs(Audio.GetAudibility(talker) - 0.2) < 1e-5)
-- The source argument's law over the from point's.
talker.AudioSource.Attenuation = "Linear"
assert(math.abs(Audio.GetAudibility(vector.create(0, 1, 6), talker) - (1 - 4 / 49)) < 1e-5)
assert(math.abs(Audio.GetAudibility(vector.create(0, 1, 6)) - 0.2) < 1e-5)
return true
)");
		}
	}

}
