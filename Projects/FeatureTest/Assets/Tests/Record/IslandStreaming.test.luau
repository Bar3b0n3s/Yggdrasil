--!strict
-- The recording suite of Assets/Tests/Replays/IslandStreaming.replay (Architecture §13.6 "Recording suites"; M65,
-- Docs/Decisions/0087-m65-island-streaming.md decision 3K). Its one case only injects input and reads the scene, so the replay that
-- test.run {filter: "Record.IslandStreaming", record} records from it reproduces it without the suite. D sails the Boat
-- east, Fire asks for both islands (IslandPilot.luau loads Skerry and Reef) and A sails it back west, while the Cycler
-- lets Skerry's island go 100 ticks into each of its 125-tick periods and asks for it again at the next (ticks 100, 125,
-- 225 and 250) and the Toggler turns its entities off and on every tick. Without that input the Boat stays at its mooring
-- and Reef's island is never asked for. Re-recording is the one call Scaffold/IslandStreamingReplay.jsonl makes.

local function anchor(name: string): SubScene
	local entity = Scene.FindByName(name)
	assert(entity, `IslandStreaming.scene has an entity named {name}`)
	local subScene = entity.SubScene
	assert(subScene, `{name} has a SubScene`)
	return subScene
end

return Test.Suite("Record.IslandStreaming", function()
	Test.Case("sail east, ask for both islands by Fire, sail back, and let the cycler take Skerry's island round", function()
		local skerry = anchor("Skerry")
		local reef = anchor("Reef")
		Test.WaitTicks(8)
		Test.InjectKey("D", "Down")
		Test.WaitTicks(40)
		Test.InjectKey("D", "Up")
		Test.InjectKey("F", "Tap")
		Test.WaitUntil(function(): boolean
			return skerry.State == "Loaded" and reef.State == "Loaded"
		end, 64)
		Test.InjectKey("A", "Down")
		Test.WaitTicks(60)
		Test.InjectKey("A", "Up")
		Test.WaitUntil(function(): boolean
			return skerry.State == "Unloaded"
		end, 200)
		Test.WaitUntil(function(): boolean
			return skerry.State == "Loaded"
		end, 100)
		Test.WaitTicks(16)
		Test.ExpectEqual(reef.State, "Loaded", "Reef's island stays")
		Test.Expect(Scene.FindByPath("/Skerry/Shore") ~= nil, "Skerry's island stands again")
	end)
end)
