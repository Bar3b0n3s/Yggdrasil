--!strict
-- Group pitch, one-shot options and the music's pitch in every run mode (M72; Docs/Decisions/0096-m72-sound-through-walls-
-- and-group-pitch.md decision 3K; AudioPitch.jsonl, IdSeed 6903): Ninth Bell's ninth bell, every group sinking to a
-- quarter over three seconds as the world winds down, the bell's last stroke slow and low. Test runs pull the mix by
-- simulation time, 48000 / 64 = 750 frames per tick, so a group's pitch ramp follows the ticks (each pull chunk of at
-- most 480 frames at the ramp's pitch at its first frame), and Test.GetAudioSource reads a source's voice now. Bound to
-- Audio.scene with the suite's isolation: its cases share one session, so the last case reads what a Scene.Reload kept;
-- each case sets its groups back to 1.
local GROUPS: { AudioGroup } = { "Music", "Sfx", "Ui", "Ambience" }
local FRAMES_PER_TICK = 750
-- A 1 s sine bell and a 4 s sine hum (AudioPitch.jsonl's sound effects, 48 kHz).
local BELL = "Assets/Audio/AudioPitch/Bell.sfx"
local HUM = "Assets/Audio/AudioPitch/Hum.sfx"

local function load(path: string): AssetRef
	local asset = Assets.Load(path)
	assert(asset, `{path} loads`)
	return asset
end

local function refused(call: () -> (), expected: string)
	local ok, message = pcall(call)
	Test.Expect(not ok and string.find(tostring(message), expected, 1, true) ~= nil, `refused with "{expected}": {message}`)
end

-- The suite's Ambience source: a looping, non-spatial hum at `pitch`, playing.
local function hum(pitch: number): Entity
	local entity = Scene.CreateEntity("Hum")
	entity:AddComponent("AudioSource", { Clip = load(HUM), Group = "Ambience", Loop = true, Spatial = false, PlayOnStart = false, Pitch = pitch })
	local source = entity.AudioSource
	assert(source, "the Hum has an AudioSource")
	source:Play()
	return entity
end

local function voice(entity: Entity): TestAudioSource
	local source = Test.GetAudioSource(entity)
	assert(source, `{entity.Name} has a voice`)
	return source
end

local function resetPitches()
	for _, group in GROUPS do
		Audio.SetGroupPitch(group, 1)
	end
end

return Test.Suite("AudioPitch", function()
	Test.Case("every group sinks to a quarter over three seconds: the ninth bell", function()
		local entity = hum(1)
		Test.WaitTicks(1)
		for _, group in GROUPS do
			Test.ExpectEqual(Audio.GetGroupPitch(group), 1, `{group} starts at 1`)
			Audio.SetGroupPitch(group, 0.25, 3)
			Test.ExpectEqual(Audio.GetGroupPitch(group), 0.25, `{group} reads its target at once, never the ramp's progress`)
		end
		-- One second of the three: a third of the way down.
		Test.WaitTicks(64)
		Test.ExpectNear(voice(entity).Pitch, 0.75, 0.01)
		Test.WaitTicks(130)
		Test.ExpectEqual(voice(entity).Pitch, 0.25, "the ramp ends exactly at a quarter")
		entity:Destroy()
		resetPitches()
	end)

	Test.Case("a source's cursor advances at its pitch times its group's", function()
		Audio.SetGroupPitch("Ambience", 0.5)
		local entity = hum(1.5)
		Test.WaitTicks(1)
		local before = voice(entity).CursorFrames
		Test.WaitTicks(64)
		local advanced = voice(entity).CursorFrames - before
		local expected = 64 * FRAMES_PER_TICK * 0.75
		Test.ExpectNear(advanced, expected, expected * 0.01)
		Test.ExpectEqual(voice(entity).Pitch, 0.75)
		entity:Destroy()
		resetPitches()
	end)

	Test.Case("out-of-range pitches and unknown options raise and change nothing", function()
		local bell = load(BELL)
		refused(function() Audio.SetGroupPitch("Sfx", 0) end, "pitch")
		refused(function() Audio.SetGroupPitch("Sfx", 17) end, "pitch")
		refused(function() Audio.SetGroupPitch("Sfx", 1, 61) end, "ramp")
		refused(function() Audio.SetGroupPitch("Wind" :: any, 1) end, "")
		refused(function() Audio.PlayOneShot(bell, nil, 1, "Sfx", { Pitch = 0 }) end, "pitch")
		refused(function() Audio.PlayOneShot(bell, nil, 1, "Sfx", { LowPass = 5 }) end, "low-pass")
		refused(function() Audio.PlayOneShot(bell, nil, 1, "Sfx", { Volume = 1 } :: any) end, "OneShotOptions")
		refused(function() Audio.PlayMusic(bell, { Pitch = 0 }) end, "Pitch")
		Test.ExpectEqual(Audio.GetGroupPitch("Sfx"), 1, "a refused call changes nothing")
		Test.ExpectEqual(Audio.GetMusic(), nil, "a refused PlayMusic starts no music")
	end)

	Test.Case("a one-shot of a 1 s clip at pitch 0.5 still sounds in its second second", function()
		local bell = load(BELL)
		Audio.PlayOneShot(bell, nil, 1, "Sfx", { Pitch = 0.5, LowPass = 8000, HighPass = 20, Send = 0 })
		Test.WaitTicks(80)
		local late = Test.CaptureAudio(8)
		Test.Expect(late.Peak > 0.05, `the slowed bell still sounds 1.25 s after it started (peak {late.Peak})`)
		Test.WaitTicks(56)
		Test.ExpectEqual(Test.CaptureAudio(4).Peak, 0, "and ends at twice its length")
		Audio.PlayOneShot(bell)
		Test.WaitTicks(80)
		Test.ExpectEqual(Test.CaptureAudio(8).Peak, 0, "at pitch 1 the bell has ended by then")
	end)

	Test.Case("PlayMusic plays at its Pitch and GetMusic reports it", function()
		local track = load(HUM)
		Audio.PlayMusic(track, { Pitch = 0.5 })
		local music = Audio.GetMusic()
		assert(music, "the session has music")
		Test.ExpectEqual(music.Pitch, 0.5)
		Test.WaitTicks(1)
		local first = Test.GetMusic()
		assert(first, "the music has a voice")
		Test.WaitTicks(16)
		local later = Test.GetMusic()
		assert(later, "the music still plays")
		Test.ExpectNear(later.CursorFrames - first.CursorFrames, 16 * FRAMES_PER_TICK * 0.5, 16)
		-- The music already playing takes a new pitch at once, its voice kept.
		Audio.PlayMusic(track, { Pitch = 1 })
		Test.WaitTicks(1)
		local kept = Test.GetMusic()
		assert(kept, "the music still plays")
		Test.ExpectEqual(kept.Voice, later.Voice, "the same voice")
		Test.WaitTicks(8)
		local faster = Test.GetMusic()
		assert(faster, "the music still plays")
		Test.ExpectNear(faster.CursorFrames - kept.CursorFrames, 8 * FRAMES_PER_TICK, 16)
		Audio.StopMusic()
	end)

	Test.Case("a group's pitch, a ramp in progress included, is the session's: Scene.Reload keeps it", function()
		Audio.SetGroupPitch("Music", 0.5)
		Audio.SetGroupPitch("Ambience", 0.25, 3)
		Scene.Reload()
	end)

	Test.Case("after the reload the groups keep their pitches and the ramp goes on", function()
		Test.ExpectEqual(Audio.GetGroupPitch("Music"), 0.5)
		Test.ExpectEqual(Audio.GetGroupPitch("Ambience"), 0.25)
		local entity = hum(1)
		Test.WaitTicks(1)
		local pitch = voice(entity).Pitch
		Test.Expect(pitch > 0.25 and pitch < 1, `the ramp is under way after the reload ({pitch})`)
		entity:Destroy()
		resetPitches()
	end)
end)
