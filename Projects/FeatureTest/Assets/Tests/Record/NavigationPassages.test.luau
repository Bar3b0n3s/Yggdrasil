--!strict
-- The recording suite of Assets/Tests/Replays/NavigationPassages.replay (Architecture §13.6 "Recording suites";
-- Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3K; Ninth Bell's N04, "a replay of a morning with three doors
-- locked and unlocked verifies in Debug, Release and Dist"): its one case only injects input and reads the scene, so the
-- replay it records with test.run {filter: "Record.NavigationPassages", record} reproduces it without the suite. Fire locks
-- the inn's front door before the innkeeper's errand starts, so the errand plans through the back door; Jump locks that
-- one too while the innkeeper walks to it, so the errand is unreachable and the innkeeper stands; Fire unlocks the front
-- door, and OnNavPassageChanged plans the errand again through it; Jump unlocks the back door, which the errand no longer
-- crosses; Attack opens the workshop's door, through which the stationmaster then walks, and closes it again behind him;
-- the Doors behaviour closes the shed's door at its 600th step. The doors switch only with the input, so the replay fails
-- without it. The replay is TICKS long. Re-recording is the one call Scaffold/NavigationPassagesReplay.jsonl makes.

local TICKS = 900

local function Find(path: string): Entity
	local entity = Scene.FindByPath(path)
	assert(entity, `NavigationPassages.scene has {path}`)
	return entity :: Entity
end

local function IsOpen(path: string): boolean
	return (Find(path).NavPassage :: NavPassage).Open
end

-- Taps `action` and waits `ticks` fixed steps, the tap's switch and its events among them.
local function Tap(action: string, ticks: number)
	Test.InjectAction(action, "Tap")
	Test.WaitTicks(ticks)
end

return Test.Suite("Record.NavigationPassages", function()
	Test.Case("lock and unlock the inn's and the workshop's doors through a morning while the errand plans again", function()
		local errand = Find("/Innkeeper"):GetScript("Errand")
		local front, back = Find("/Inn/FrontDoor"), Find("/Inn/BackDoor")
		local stationmaster = Find("/Stationmaster")
		Tap("Fire", 110)
		Test.Expect(not IsOpen("/Inn/FrontDoor"), "Fire locked the front door")
		Test.Expect(errand.Started and errand.Crossed[1] == back.ID, "the errand left by the back door")
		Tap("Jump", 90)
		Test.Expect(errand.Unreachable and errand.Replans == 1, "both inn doors locked: the errand is unreachable")
		Tap("Fire", 200)
		Test.Expect(not errand.Unreachable and errand.Replans == 2 and errand.Crossed[1] == front.ID, "the front door again")
		Tap("Jump", 220)
		Test.Expect(errand.Replans == 2, "the back door, no longer on the way, changed nothing")
		Test.Expect(not IsOpen("/Shed/Door"), "the Doors behaviour closed the shed")
		Tap("Attack", 180)
		Test.Expect(stationmaster.Transform.WorldPosition.z < -7, "the stationmaster walked through the opened workshop door")
		Tap("Attack", TICKS - 800)
		Test.Expect(errand.Arrived and errand.Replans == 2, "the errand arrived, late")
		Test.Expect(IsOpen("/Inn/FrontDoor") and IsOpen("/Inn/BackDoor") and not IsOpen("/Workshop/Door"), "the morning's doors")
		Test.ExpectEqual(Find("/Town"):GetScript("PassageLog").Count, 7, "seven switches, one event each")
	end, { TimeoutTicks = TICKS + 20 })
end)
