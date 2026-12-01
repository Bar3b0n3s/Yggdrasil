--!strict
-- Audio effects and ambience in every run mode (M56; Docs/Decisions/0076-m56-audio-effects-and-ambience.md decision 3M;
-- AudioEffects.jsonl, IdSeed 5301). AudioEffects.scene holds:
-- - the Walker, the primary camera and listener (Walker.luau: on autopilot it walks along X between -30 and 30 m at
--   4 m/s from the beach at the origin) and the Source of the Distance anchor Grotto;
-- - the Cave zone, a Cave Box of half extents 8 m at (30, 0, 0) with a BlendDistance of 4 m: the walker, 1 m up on the X
--   axis, hears none of it at x = 22, half at x = 24 and all of it from x = 26; five zones far off the walk, one of each
--   other preset and both shapes, the Custom one with every field set;
-- - three Surf loops in the Ambience group with RandomStartOffset on the beach, a Drip in the cave with every
--   AudioSourceEffects field set, a Radio with ReverbSend 0 and a Chime, a non-spatial 5 kHz tone in the Sfx group;
-- - the Grotto, a Distance anchor (Center (-28, 0, 0), LoadDistance 6, UnloadDistance 8, ActivationDelayTicks 8) whose
--   island (AudioEffects/Grotto.scene) holds the View, a primary camera that placement demotes, the Chamber, a Cave Box
--   of half extents (12, 8, 8) around the Center with a BlendDistance of 1 m, and the Seep, a looping drip with
--   RandomStartOffset.
-- Each case starts the scene afresh (Isolation "Case"). Test runs pull the mix by simulation time, 48000 / 64 = 750 frames
-- per tick, and Test.GetAudioSource reads a source's voice now: right after a start, at its start frame.
local Support = require("../Api/Support")

local FRAMES_PER_TICK = 750
-- The Cave preset's reverb (Scene/AudioReverbZones.cpp).
local CAVE_WET = 0.45
local CAVE_ROOM_SIZE = 0.9
local CAVE_DAMPING = 0.2
local DRIP = "Assets/Audio/AudioEffects/Drip.sfx"

local function load(path: string): AssetRef
	local asset = Assets.Load(path)
	assert(asset, `{path} loads`)
	return asset
end

local function At(path: string): Entity
	local entity = Scene.FindByPath(path)
	if entity == nil then
		error(path .. " is not in the scene", 2)
	end
	return entity
end

-- The voice of `entity`'s AudioSource now; fails the case without one.
local function voice(entity: Entity): TestAudioSource
	local info = Test.GetAudioSource(entity)
	assert(info, "the source has a voice")
	return info
end

-- The listener's reverb as the last AudioUpdate phase blended it; fails the case without audio.
local function reverb(): TestReverb
	local blended = Test.GetReverb()
	assert(blended, "the session has audio")
	return blended
end

local function source(name: string): AudioSource
	return Support.Find(name).AudioSource :: AudioSource
end

-- Takes the walker off its autopilot, so that the case places it.
local function TakeWalker(): Entity
	local walker = Support.Find("Walker")
	local legs = walker:GetScript() :: any
	legs.Autopilot = false
	return walker
end

-- Places the walker on the X axis and waits until the listener is heard there (its rendered pose).
local function WalkTo(walker: Entity, x: number)
	walker.Transform.Translation = vector.create(x, 1, 0)
	Test.WaitTicks(2)
end

local function refused(call: () -> (), expected: string)
	local ok, message = pcall(call)
	Test.Expect(not ok and string.find(tostring(message), expected, 1, true) ~= nil, `refused with "{expected}": {message}`)
end

return Test.Suite("AudioEffects", function()
	Test.Case("every group's filter and send are the session's, read back as scripts asked for them", function()
		local groups: { AudioGroup } = { "Music", "Sfx", "Ui", "Ambience" }
		local defaultSends: { [string]: number } = { Music = 0, Sfx = 1, Ui = 0, Ambience = 1 }
		for _, group in groups do
			local open = Audio.GetGroupFilter(group)
			Test.ExpectEqual(open.LowPass, 0, `{group} starts unfiltered`)
			Test.ExpectEqual(open.HighPass, 0, `{group} starts unfiltered`)
			Test.ExpectEqual(Audio.GetGroupSend(group), defaultSends[group], `{group}'s default send`)
			Audio.SetGroupFilter(group, { LowPass = 3000, HighPass = 120, Seconds = 0.5 })
			Audio.SetGroupSend(group, 0.25)
			local filter = Audio.GetGroupFilter(group)
			Test.ExpectEqual(filter.LowPass, 3000, `{group}'s low-pass as asked for, never the ramp's progress`)
			Test.ExpectEqual(filter.HighPass, 120, `{group}'s high-pass`)
			Test.ExpectEqual(Audio.GetGroupSend(group), 0.25, `{group}'s send`)
		end
		-- nil and 0 turn a section off.
		Audio.SetGroupFilter("Sfx", { HighPass = 0 })
		Test.ExpectEqual(Audio.GetGroupFilter("Sfx").LowPass, 0)
		Test.ExpectEqual(Audio.GetGroupFilter("Sfx").HighPass, 0)
		refused(function()
			Audio.SetGroupFilter("Sfx", { LowPass = 5 })
		end, "filter.LowPass must be 0 (off)")
		refused(function()
			Audio.SetGroupFilter("Sfx", { Q = 2 } :: any)
		end, "unknown AudioFilterOptions key")
		refused(function()
			Audio.SetGroupSend("Ambience", 2)
		end, "reverb send must be 0 to 1")
	end)

	Test.Case("AudioSource:Play(offset) starts the chime that far into its clip, its cursor read through Test.GetAudioSource", function()
		local chime = Support.Find("Chime")
		local player = source("Chime")
		player:Play(0.5)
		local started = voice(chime)
		Test.ExpectEqual(started.LengthFrames, 48000, "a 1 s clip at 48 kHz")
		Test.ExpectEqual(started.StartFrame, 24000, "0.5 s into it")
		Test.ExpectEqual(started.CursorFrames, 24000, "its cursor starts there")
		Test.WaitTicks(1)
		local playing = voice(chime)
		Test.WaitTicks(4)
		local later = voice(chime)
		Test.ExpectEqual(later.Voice, playing.Voice)
		Test.ExpectEqual(later.CursorFrames, (playing.CursorFrames + 4 * FRAMES_PER_TICK) % later.LengthFrames, "four ticks of frames")
		player:Play(1.25)
		Test.ExpectEqual(voice(chime).StartFrame, 12000, "a looping clip's offset wraps")
		refused(function()
			player:Play(-1)
		end, "offset must be 0 to")
	end)

	Test.Case("the three Surf copies of one loop start at distinct frames of it", function()
		local frames = {}
		for index = 1, 3 do
			local surf = voice(Support.Find(`Surf{index}`))
			Test.Expect(surf.StartFrame < surf.LengthFrames, `Surf{index} starts inside its clip ({surf.StartFrame})`)
			frames[index] = surf.StartFrame
		end
		Test.Expect(frames[1] ~= frames[2] and frames[2] ~= frames[3] and frames[1] ~= frames[3],
			`each copy at its own phase: {frames[1]}, {frames[2]}, {frames[3]}`)
		Test.ExpectEqual(source("Surf1").Group, "Ambience")
	end)

	Test.Case("the walker hears the Cave zone's reverb across its blend and none on the beach", function()
		local walker = TakeWalker()
		Test.ExpectEqual(reverb().Wet, 0, "the walk starts on the beach, outside every zone")
		WalkTo(walker, 24)
		local blend = reverb()
		Test.ExpectNear(blend.Wet, CAVE_WET / 2, 1e-5, "half of the Cave's wet at the blend's midpoint")
		Test.ExpectNear(blend.RoomSize, CAVE_ROOM_SIZE, 1e-5, "in the Cave's room")
		Test.ExpectNear(blend.Damping, CAVE_DAMPING, 1e-5)
		WalkTo(walker, 30)
		Test.ExpectNear(reverb().Wet, CAVE_WET, 1e-5, "all of it inside")
		WalkTo(walker, 0)
		Test.ExpectEqual(reverb().Wet, 0, "and none back on the beach")
	end)

	Test.Case("a low-pass on the Sfx group cuts the chime's 5 kHz tone", function()
		TakeWalker()
		Audio.SetGroupVolume("Ambience", 0)
		source("Radio"):Stop()
		Test.WaitTicks(2)
		local open = Test.CaptureAudio(8).RmsLeft
		Test.Expect(open > 0.1, `the chime plays ({open})`)
		Audio.SetGroupFilter("Sfx", { LowPass = 500 })
		Test.WaitTicks(2)
		local muffled = Test.CaptureAudio(8).RmsLeft
		Test.Expect(muffled < open * 0.1, `a 500 Hz low-pass cuts it by more than 20 dB ({open} to {muffled})`)
	end)

	Test.Case("PauseWorld Finish lets the ambience play on under a low-pass and Pause holds it", function()
		TakeWalker()
		-- Two ticks for the walker to stand still where it is drawn, so no Doppler shift moves the spatial surf's cursor.
		Test.WaitTicks(2)
		local surf = Support.Find("Surf1")
		Time.PauseWorld("Finish")
		Audio.SetGroupFilter("Ambience", { LowPass = 800, Seconds = 0.25 })
		Test.WaitTicks(1)
		local before = voice(surf)
		Test.WaitTicks(4)
		local after = voice(surf)
		Test.ExpectEqual(after.Voice, before.Voice)
		Test.ExpectEqual(after.CursorFrames, (before.CursorFrames + 4 * FRAMES_PER_TICK) % after.LengthFrames, "the loop plays on")
		Test.ExpectEqual(Audio.GetGroupFilter("Ambience").LowPass, 800, "muffled while the world is paused")
		Time.PauseWorld("Pause")
		Test.WaitTicks(1)
		local held = voice(surf)
		Test.WaitTicks(4)
		Test.ExpectEqual(voice(surf).CursorFrames, held.CursorFrames, "Pause holds the Ambience group's loops")
		Time.ResumeWorld()
		Test.WaitTicks(2)
		Test.Expect(voice(surf).CursorFrames ~= held.CursorFrames, "and they play on after the resume")
	end)

	Test.Case("the Ambience group has its own volume, and its one-shots take it", function()
		TakeWalker()
		source("Radio"):Stop()
		Audio.SetGroupVolume("Ambience", 0)
		Test.ExpectEqual(Audio.GetGroupVolume("Ambience"), 0)
		Test.ExpectEqual(Audio.GetGroupVolume("Sfx"), 1, "the other groups keep their volumes")
		Test.WaitTicks(1)
		Test.Expect(Test.CaptureAudio(4).Peak > 0, "the Sfx chime plays on with the Ambience group muted")
		source("Chime"):Stop()
		Test.WaitTicks(1)
		Test.ExpectEqual(Test.CaptureAudio(4).Peak, 0, "the Ambience volume silences the surf and the drip")
		Audio.PlayOneShot(load(DRIP), nil, 1, "Ambience")
		Test.ExpectEqual(Test.CaptureAudio(4).Peak, 0, "and an Ambience one-shot")
		Audio.SetGroupVolume("Ambience", 1)
		Test.WaitTicks(1)
		Test.Expect(Test.CaptureAudio(4).Peak > 0, "the slider brings it back")
	end)

	Test.Case("AudioSourceEffects and AudioReverbZone fields reach the voice and the reverb through their proxies", function()
		local walker = TakeWalker()
		local drip = Support.Find("Drip")
		local effects = drip.AudioSourceEffects :: AudioSourceEffects
		Test.ExpectEqual(effects.LowPass, 6000)
		Test.ExpectEqual(effects.HighPass, 150)
		Test.ExpectEqual(effects.ReverbSend, 2)
		Test.ExpectEqual(effects.StartOffset, 0.25)
		Test.ExpectEqual(effects.RandomStartOffset, true)
		local authored = voice(drip)
		Test.ExpectEqual(authored.LowPass, 6000, "the authored filter reaches the voice")
		Test.ExpectEqual(authored.HighPass, 150)
		Test.ExpectEqual(authored.Send, 2)
		Test.ExpectEqual(voice(Support.Find("Radio")).Send, 0, "the Radio sends nothing to the reverb")
		effects.LowPass = 2500
		effects.HighPass = 300
		effects.ReverbSend = 0.5
		effects.StartOffset = 0.125
		effects.RandomStartOffset = false
		Test.WaitTicks(1)
		local changed = voice(drip)
		Test.ExpectEqual(changed.LowPass, 2500, "a script's filter reaches the voice at the next update")
		Test.ExpectEqual(changed.HighPass, 300)
		Test.ExpectEqual(changed.Send, 0.5)
		source("Drip"):Play()
		Test.ExpectEqual(voice(drip).StartFrame, 6000, "a restart starts at StartOffset once RandomStartOffset is off")

		local cave = Support.Find("Cave").AudioReverbZone :: AudioReverbZone
		Test.ExpectEqual(cave.Shape, "Box")
		Test.ExpectEqual(cave.Preset, "Cave")
		Test.ExpectEqual(cave.HalfExtents, vector.create(8, 8, 8))
		Test.ExpectEqual(cave.BlendDistance, 4)
		WalkTo(walker, 30)
		Test.ExpectNear(reverb().Wet, CAVE_WET, 1e-5, "inside the Cave")
		cave.Preset = "Custom"
		cave.RoomSize = 0.25
		cave.Damping = 0.75
		cave.Width = 0.5
		cave.Wet = 0.375
		cave.Priority = 3
		cave.HalfExtents = vector.create(9, 9, 9)
		cave.Radius = 4
		cave.BlendDistance = 1
		-- A sphere of 4 m: the walker 1 m from its centre is 3 m deep, past its 1 m blend.
		cave.Shape = "Sphere"
		Test.WaitTicks(1)
		local custom = reverb()
		Test.ExpectNear(custom.Wet, 0.375, 1e-5, "the zone's own reverb once it is Custom")
		Test.ExpectNear(custom.RoomSize, 0.25, 1e-5)
		Test.ExpectNear(custom.Damping, 0.75, 1e-5)
		Test.ExpectNear(custom.Width, 0.5, 1e-5)
		Test.ExpectEqual(cave.Shape, "Sphere")
		Test.ExpectEqual(cave.Radius, 4)
		Test.ExpectEqual(cave.HalfExtents, vector.create(9, 9, 9))
		Test.ExpectEqual(cave.BlendDistance, 1)
		Test.ExpectEqual(cave.Priority, 3)
		Test.ExpectEqual(cave.RoomSize, 0.25)
		Test.ExpectEqual(cave.Damping, 0.75)
		Test.ExpectEqual(cave.Width, 0.5)
		Test.ExpectEqual(cave.Wet, 0.375)
		cave.Radius = 0.5
		Test.WaitTicks(1)
		Test.ExpectEqual(reverb().Wet, 0, "a sphere the walker is outside adds nothing")

		local zone = Support.Find("Custom").AudioReverbZone :: AudioReverbZone
		Test.ExpectEqual(zone.Preset, "Custom", "the Custom zone off the walk keeps its own fields")
		Test.ExpectEqual(zone.Shape, "Sphere")
		Test.ExpectEqual(zone.Priority, 5)
	end)

	Test.Case("the Grotto's Cave zone joins the reverb at its island's activation and leaves at its unload", function()
		local walker = TakeWalker()
		local anchor = Support.Find("Grotto").SubScene :: SubScene
		-- 9 m from the Center, past UnloadDistance, and inside where the island's Chamber stands once it is placed.
		WalkTo(walker, -19)
		Test.ExpectEqual(anchor.State, "Unloaded")
		Test.ExpectEqual(reverb().Wet, 0, "no zone while the island is away")
		walker.Transform.Translation = vector.create(-26, 1, 0)
		Test.WaitUntil(function(): boolean
			return anchor.State == "Loaded"
		end, 32)
		Test.WaitTicks(2)
		Test.ExpectNear(reverb().Wet, CAVE_WET, 1e-5, "the Chamber's Cave once the island is placed")
		local seep = voice(At("/Grotto/Seep"))
		Test.Expect(seep.StartFrame < seep.LengthFrames, `the Seep starts inside its clip ({seep.StartFrame})`)
		walker.Transform.Translation = vector.create(-19, 1, 0)
		Test.WaitUntil(function(): boolean
			return anchor.State == "Unloaded"
		end, 32)
		Test.WaitTicks(2)
		Test.ExpectEqual(reverb().Wet, 0, "the Chamber left the blend with its island")
		Test.ExpectEqual(Scene.FindByPath("/Grotto/Seep"), nil)
		-- Placed again, the island's entities take the same derived ids, so the Seep starts at the same frame.
		walker.Transform.Translation = vector.create(-26, 1, 0)
		Test.WaitUntil(function(): boolean
			return anchor.State == "Loaded"
		end, 32)
		Test.WaitTicks(2)
		Test.ExpectEqual(voice(At("/Grotto/Seep")).StartFrame, seep.StartFrame, "a RandomStartOffset of the Seep's derived id")
	end)
end)
