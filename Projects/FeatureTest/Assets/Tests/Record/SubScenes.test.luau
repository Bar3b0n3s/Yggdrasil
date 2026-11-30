--!strict
-- The recording suite of Assets/Tests/Replays/SubScenes.replay (Architecture §13.6 "Recording suites"; M50,
-- Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3L). Its one case only injects input and reads the scene,
-- so the replay that test.run {filter: "Record.SubScenes", record} records from it reproduces it without the suite. D takes
-- the Ferry's helm and sails it out until the Distance anchor IslandA has placed island A. Fire then asks for island B by
-- script (Ferry.luau calls SubScene:Load on IslandB). A sails the Ferry back beyond IslandA's UnloadDistance, which
-- destroys island A again. Without that input the Ferry stays on its autopilot and island B is never asked for.
-- Re-recording is the one call Scaffold/SubScenesReplay.jsonl makes.

local function anchor(name: string): SubScene
	local entity = Scene.FindByName(name)
	assert(entity, `SubScenes.scene has an entity named {name}`)
	local subScene = entity.SubScene
	assert(subScene, `{name} has a SubScene`)
	return subScene
end

return Test.Suite("Record.SubScenes", function()
	Test.Case("sail out until island A is placed, ask for island B by Fire, and sail back beyond island A's UnloadDistance", function()
		local islandA = anchor("IslandA")
		local islandB = anchor("IslandB")
		Test.WaitTicks(8)
		Test.InjectKey("D", "Down")
		Test.WaitUntil(function(): boolean
			return islandA.State == "Loaded"
		end, 600)
		Test.InjectKey("D", "Up")
		Test.WaitTicks(4)
		Test.InjectKey("F", "Tap")
		Test.WaitUntil(function(): boolean
			return islandB.State == "Loaded"
		end, 64)
		Test.InjectKey("A", "Down")
		Test.WaitUntil(function(): boolean
			return islandA.State == "Unloaded"
		end, 600)
		Test.InjectKey("A", "Up")
		Test.WaitTicks(40)
		Test.ExpectEqual(islandB.State, "Loaded", "island B stays")
		Test.Expect(Scene.FindByPath("/IslandA/Port") == nil, "island A is gone")
		Test.Expect(Scene.FindByPath("/IslandB/Totem") ~= nil, "island B's Totem stands")
	end)
end)
