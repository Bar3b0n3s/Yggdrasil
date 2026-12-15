--!strict
-- Sound through walls in every run mode (M72; Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3K;
-- AudioOcclusion.jsonl, IdSeed 6901). FeatureTest.eproj's Audio.Occlusion: the switch off (the talkers opt in with
-- AudioOcclusion), LayerMaterials {Default: 0.06, 350 Hz} (the walls, on the Default layer), Default {0.3, 1500},
-- Diffraction {0.4, 2000}, MaxDistance 60, MaxPortals 3. AudioOcclusion.scene holds:
-- - the inn: the Corridor room (x -2 to 2, z -6 to 6), the Parlour room (x 2.2 to 10.2, y -0.5 to 3, z -4 to 4) behind the
--   wall at x = 2.1 (WallNorth, WallSouth and the Lintel, on the Default layer), its doorway z -0.6 to 0.6 closed by the
--   DoorLeaf (a Custom occluder, 0.3 and 900 Hz) under the kinematic DoorHinge (Doors.luau: Target 1 swings it open over
--   32 ticks and writes the ParlourDoor portal's Openness, 0 while shut), the Tunnel room (Priority 1, y -2.6 to -0.2)
--   under the ParlourFloor (a Custom occluder, 0.2 and 700 Hz) and its Grate portal;
-- - TalkerA at (6, 1.2, 1) and TalkerB at (8, 1.2, -2) in the parlour (looping talk, the linear law from 1 to 25 m,
--   AudioOcclusion {Occluded = true}; TalkerB's own low-pass 600 Hz), the Radio at (0, 1.2, -5) in the corridor (no
--   AudioOcclusion, so unoccluded), and the Bell, striking occluded one-shots every 128 ticks;
-- - the Walker, the primary listener at its stops (Walker.luau), and the Subtitle (Subtitles.luau: TalkerA's audibility,
--   Full at 0.5 or more, Faded at 0.15, Muffled above 0.02);
-- - outdoors: the Shop between the Yard and the Street (Outdoor rooms) joined by the Corner portal; the Barn, with no room
--   on either side; the five Cells in a row walled apart and joined by Hatch1 to Hatch4; the Store, a room off every path
--   with a panel of each preset.
-- Each case starts the scene afresh (Isolation "Case").
local Support = require("../Api/Support")

local TALKER_A = vector.create(6, 1.2, 1)
local CORRIDOR_END = vector.create(0, 1.2, -4)
local DOOR_SIDE = vector.create(0, 1.2, 0)
local TUNNEL = vector.create(8, -1.4, 1.5)
local DOORWAY = vector.create(2.1, 1.1, 0)

local function near(actual: number, expected: number, epsilon: number, message: string)
	Test.ExpectNear(actual, expected, epsilon, message)
end

-- The linear law of the talkers' sources, 1 to 25 m.
local function law(distance: number): number
	return 1 - (math.clamp(distance, 1, 25) - 1) / 24
end

local function walker(): Entity
	return Support.Find("Walker")
end

-- Places the walker (the listener) and waits until the voices hear it there.
local function walkTo(position: vector)
	walker().Transform.Translation = position
	Test.WaitTicks(3)
end

-- Swings the parlour door to `target` and waits until it is there.
local function swingDoor(target: number)
	local doors = Support.Find("DoorHinge"):GetScript() :: any
	doors.Target = target
	Test.WaitTicks(40)
end

local function silenceBell()
	local bell = Support.Find("Bell"):GetScript() :: any
	bell.Period = 0
end

local function voice(name: string): TestAudioSource
	local info = Test.GetAudioSource(Support.Find(name))
	assert(info, `{name} has a voice`)
	return info
end

local function source(name: string): AudioSource
	return Support.Find(name).AudioSource :: AudioSource
end

local function energy(levels: TestAudioLevels): number
	return levels.RmsLeft * levels.RmsLeft + levels.RmsRight * levels.RmsRight
end

local function subtitle(): string
	return (Support.Find("Subtitle").UiText :: UiText).Text
end

return Test.Suite("AudioOcclusion", function()
	Test.Case("the closed door muffles the parlour through its leaf, and the wall through the layer's material", function()
		local talker = Support.Find("TalkerA")
		local leaf = Audio.GetPropagation(talker, DOOR_SIDE)
		Test.Expect(leaf.Direct and leaf.Portal == nil, "a shut door carries nothing round: straight through")
		near(leaf.Gain, 0.3, 1e-5, "the leaf's Custom transmission")
		Test.ExpectEqual(leaf.LowPass, 900, "the leaf's Custom low-pass")
		near(leaf.Distance, vector.magnitude(TALKER_A - DOOR_SIDE), 1e-4, "the straight distance")
		local wall = Audio.GetPropagation(talker, CORRIDOR_END)
		near(wall.Gain, 0.06, 1e-5, "the Default layer's material in LayerMaterials")
		Test.ExpectEqual(wall.LowPass, 350, "the layer material's low-pass")
		-- The audibility is the gain times the talker's own law; the listener argument and the walker agree.
		near(Audio.GetAudibility(talker, nil, CORRIDOR_END), 0.06 * law(vector.magnitude(TALKER_A - CORRIDOR_END)), 1e-5, "audibility")
		walkTo(CORRIDOR_END)
		near(Audio.GetAudibility(talker), Audio.GetAudibility(talker, nil, CORRIDOR_END), 1e-6, "the walker is the listener")
	end)

	Test.Case("the open door carries the talk through its portal, heard from the doorway", function()
		local talker = Support.Find("TalkerA")
		swingDoor(1)
		local portal = Support.Find("ParlourDoor").AudioPortal :: AudioPortal
		Test.ExpectEqual(portal.Openness, 1, "the swing wrote the portal's Openness")
		-- Beside the doorway the swung leaf no longer stands between: straight through, unmuffled.
		local beside = Audio.GetPropagation(talker, DOOR_SIDE)
		Test.Expect(beside.Direct and beside.Gain == 1 and beside.LowPass == 0, "nothing between")
		-- From the corridor's end the wall is between; the doorway's path is louder.
		local round = Audio.GetPropagation(talker, CORRIDOR_END)
		Test.Expect(not round.Direct and round.Portal == Support.Find("ParlourDoor"), "through the ParlourDoor")
		Test.ExpectEqual(round.Gain, 1, "an open portal's Openness")
		Test.ExpectEqual(round.LowPass, 0, "a portal path is not muffled")
		local length = vector.magnitude(DOORWAY - CORRIDOR_END) + vector.magnitude(TALKER_A - DOORWAY)
		near(round.Distance, length, 1e-4, "the path's length")
		local heard = CORRIDOR_END + vector.normalize(DOORWAY - CORRIDOR_END) * length
		near(vector.magnitude(round.Position - heard), 0, 1e-3, "heard from the doorway's direction at the path's length")
		-- Half open: the portal at half, still louder than the wall.
		swingDoor(0.5)
		near(Audio.GetPropagation(talker, CORRIDOR_END).Gain, 0.5, 1e-6, "the portal's Openness is the path's gain")
	end)

	Test.Case("the water tunnel hears the parlour through the grate, and through the floor when it is shut", function()
		local talker = Support.Find("TalkerA")
		local grate = Audio.GetPropagation(talker, TUNNEL)
		Test.Expect(not grate.Direct and grate.Portal == Support.Find("Grate"), "up through the Grate")
		Test.ExpectEqual(grate.Gain, 1, "the open grate")
		local portal = Support.Find("Grate").AudioPortal :: AudioPortal
		portal.Openness = 0
		local floor = Audio.GetPropagation(talker, TUNNEL)
		Test.Expect(floor.Direct, "the grate shut: through the floor")
		near(floor.Gain, 0.2, 1e-5, "the floor's Custom transmission")
		Test.ExpectEqual(floor.LowPass, 700, "the floor's Custom low-pass")
		portal.Openness = 1
	end)

	Test.Case("an outdoor portal carries sound round the building's corner, and the floor holds without it", function()
		local yard = vector.create(50, 1, -6)
		local street = vector.create(60, 1, 6)
		local round = Audio.GetPropagation(yard, street)
		Test.Expect(not round.Direct and round.Portal == Support.Find("Corner"), "round the Corner")
		Test.ExpectEqual(round.Gain, 1, "the open corner")
		local corner = vector.create(56, 1, -8)
		near(round.Distance, vector.magnitude(corner - street) + vector.magnitude(yard - corner), 1e-4, "the path round")
		local portal = Support.Find("Corner").AudioPortal :: AudioPortal
		portal.Openness = 0
		local floored = Audio.GetPropagation(yard, street)
		Test.Expect(floored.Direct, "through the Shop")
		near(floored.Gain, 0.4, 1e-6, "the Shop's 0.06 floored by Diffraction's 0.4")
		Test.ExpectEqual(floored.LowPass, 2000, "and its low-pass by Diffraction's, the higher")
		portal.Openness = 1
	end)

	Test.Case("between two points in no room the direct path is floored by Diffraction", function()
		local floored = Audio.GetPropagation(vector.create(44, 1, 40), vector.create(56, 1, 40))
		Test.Expect(floored.Direct and floored.Portal == nil, "straight through the Barn")
		near(floored.Gain, 0.4, 1e-6, "never below the floor")
		Test.ExpectEqual(floored.LowPass, 2000, "never duller than the floor")
		near(floored.Distance, 12, 1e-5, "the straight distance")
	end)

	Test.Case("a path takes at most MaxPortals portals", function()
		local listener = vector.create(0, 1, 80)
		local three = Audio.GetPropagation(vector.create(12.6, 1, 80), listener)
		Test.Expect(not three.Direct and three.Portal == Support.Find("Hatch1"), "three hatches: the portal path, entering by Hatch1")
		Test.ExpectEqual(three.Gain, 1, "every hatch open")
		local four = Audio.GetPropagation(vector.create(16.8, 1, 80), listener)
		Test.Expect(four.Direct and four.Portal == nil, "four hatches are one too many: through the walls")
		near(four.Gain, 0.06 ^ 4, 1e-9, "four stone walls")
	end)

	Test.Case("the presets muffle in their order: Stone, Metal, Wood, Glass, Cloth", function()
		local expected = {
			{ name = "StonePanel", gain = 0.06, lowPass = 350 },
			{ name = "MetalPanel", gain = 0.15, lowPass = 600 },
			{ name = "WoodPanel", gain = 0.35, lowPass = 1200 },
			{ name = "GlassPanel", gain = 0.5, lowPass = 3000 },
			{ name = "ClothPanel", gain = 0.7, lowPass = 5000 },
		}
		local previous = 0
		for _, panel in expected do
			local at = Support.Find(panel.name).Transform.WorldPosition
			local through = Audio.GetPropagation(at - vector.create(2, 0, 0), at + vector.create(2, 0, 0))
			near(through.Gain, panel.gain, 1e-5, `{panel.name}'s preset transmission`)
			Test.ExpectEqual(through.LowPass, panel.lowPass, `{panel.name}'s preset low-pass`)
			Test.Expect(through.Gain > previous, `{panel.name} lets more through than the one before`)
			previous = through.Gain
		end
	end)

	Test.Case("Test.GetAudioSource reports each talker's occlusion and the Radio's none", function()
		walkTo(CORRIDOR_END)
		local a = voice("TalkerA")
		near(a.Gain, 0.06, 1e-4, "TalkerA through the wall")
		Test.ExpectEqual(a.OcclusionLowPass, 350, "the wall's low-pass")
		Test.ExpectEqual(a.LowPass, 350, "the voice's filter: the lower of none and the wall's")
		near(a.OcclusionDistance, vector.magnitude(TALKER_A - CORRIDOR_END), 1e-3, "the straight path")
		Test.Expect(a.OcclusionPortal == nil, "the direct path names no portal")
		Test.ExpectEqual(voice("TalkerB").LowPass, 350, "TalkerB: the lower of its own 600 Hz and the wall's 350")
		local radio = voice("Radio")
		Test.Expect(radio.Gain == 1 and radio.OcclusionLowPass == 0 and radio.OcclusionDistance == 0 and radio.OcclusionPortal == nil,
			"the Radio has no AudioOcclusion and the switch is off")
		swingDoor(1)
		a = voice("TalkerA")
		Test.ExpectEqual(a.Gain, 1, "through the open door")
		Test.Expect(a.OcclusionPortal == Support.Find("ParlourDoor"), "heard from the ParlourDoor")
		Test.ExpectEqual(a.LowPass, 0, "unmuffled")
		Test.ExpectEqual(voice("TalkerB").LowPass, 600, "TalkerB at its own low-pass again")
	end)

	Test.Case("a talker captures a lower RMS through the closed door than through the open one and than the Radio", function()
		silenceBell()
		source("TalkerB"):Stop()
		source("Radio"):Stop()
		-- 6 m from both TalkerA and the Radio: through the wall south of the doorway, or round through the open door.
		walkTo(vector.create(0, 1.2, 1))
		Test.WaitTicks(4)
		local shut = energy(Test.CaptureAudio(10))
		swingDoor(1)
		local open = energy(Test.CaptureAudio(10))
		source("TalkerA"):Stop()
		source("Radio"):Play()
		Test.WaitTicks(4)
		local radio = energy(Test.CaptureAudio(10))
		Test.Expect(shut > 0, "the shut door lets some through")
		Test.Expect(shut < open * 0.1, `muffled behind the wall ({shut}) against the open door ({open})`)
		Test.Expect(shut < radio * 0.1, `muffled against the unoccluded Radio at the same distance ({radio})`)
	end)

	Test.Case("an occluded one-shot is quieter than the same one-shot heard unoccluded", function()
		silenceBell()
		for _, name in { "TalkerA", "TalkerB", "Radio" } do
			source(name):Stop()
		end
		walkTo(CORRIDOR_END)
		local chime = Assets.Load("Assets/Audio/AudioOcclusion/Chime.sfx")
		assert(chime, "the chime loads")
		Audio.PlayOneShot(chime, TALKER_A, 1, "Sfx", { Occluded = true })
		local muffled = energy(Test.CaptureAudio(8))
		Test.WaitTicks(40)
		Audio.PlayOneShot(chime, TALKER_A, 1, "Sfx", { Occluded = false })
		local clear = energy(Test.CaptureAudio(8))
		Test.Expect(muffled > 0, "the occluded chime sounds")
		Test.Expect(muffled < clear * 0.1, `the occluded chime ({muffled}) against the clear one ({clear})`)
	end)

	Test.Case("the subtitle follows the walker and the door", function()
		walkTo(CORRIDOR_END)
		Test.ExpectEqual(subtitle(), "[muffled voices]", "behind the wall")
		walkTo(DOOR_SIDE)
		Test.ExpectEqual(subtitle(), "(faint) The ninth bell rings at nine.", "through the shut door")
		swingDoor(1)
		Test.ExpectEqual(subtitle(), "The ninth bell rings at nine.", "the door open")
		walkTo(TUNNEL)
		Test.ExpectEqual(subtitle(), "The ninth bell rings at nine.", "the same from the water tunnel")
	end)

	Test.Case("every field of the occlusion components reads back what a script writes", function()
		local occluder = Support.Find("DoorLeaf").AudioOccluder :: AudioOccluder
		Test.ExpectEqual(Support.RoundTrip(occluder, "Material", "Wood"), "Custom", "the leaf is Custom")
		near(Support.RoundTrip(occluder, "Transmission", 0.5, 1e-6), 0.3, 1e-6, "the leaf's transmission")
		near(Support.RoundTrip(occluder, "LowPass", 2000, 1e-3), 900, 1e-3, "the leaf's low-pass")
		local room = Support.Find("Tunnel").AudioRoom :: AudioRoom
		local extents = Support.RoundTrip(room, "HalfExtents", vector.create(3, 1, 1))
		Test.ExpectEqual(extents, vector.create(4, 1.2, 1.5), "the tunnel's box")
		Test.ExpectEqual(Support.RoundTrip(room, "Priority", 7), 1, "the tunnel's priority")
		Test.ExpectEqual(Support.RoundTrip(room, "Outdoor", true), false, "the tunnel is indoors")
		local portal = Support.Find("ParlourDoor").AudioPortal :: AudioPortal
		Test.ExpectEqual(Support.RoundTrip(portal, "HalfExtents", vector.create(1, 1, 0.2)), vector.create(0.6, 1.1, 0.1), "the doorway's box")
		Test.ExpectEqual(Support.RoundTrip(portal, "Openness", 0.25), 0, "the door starts shut")
		local occlusion = Support.Find("TalkerA").AudioOcclusion :: AudioOcclusion
		Test.ExpectEqual(Support.RoundTrip(occlusion, "Occluded", false), true, "TalkerA opts in")
		-- Opted out, TalkerA plays unoccluded at the next update.
		Test.WaitTicks(2)
		Test.ExpectEqual(voice("TalkerA").Gain, 1, "opted out: unoccluded")
	end)
end)
