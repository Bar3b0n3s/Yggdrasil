--!strict
-- The recording suite of Assets/Tests/Replays/NavigationCrowd.replay (Architecture §13.6 "Recording suites";
-- Docs/Decisions/0083-m62-wildlife-crowds.md decision 3J): its one case only injects input and reads the scene, so the
-- replay it records with test.run {filter: "Record.NavigationCrowd", record} reproduces it without the suite. MoveX walks
-- the Cartographer along the strand through the sixty crabs, which scatter from it, then MoveY turns it toward -Z, while
-- the herd walks round the parked Buggy to its goals. The crabs move only with the input, so the replay fails without
-- it. The replay is TICKS long. Re-recording is the one call Scaffold/NavigationCrowdReplay.jsonl makes.

local TICKS = 700

local function Find(path: string): Entity
	local entity = Scene.FindByPath(path)
	assert(entity, `NavigationCrowd.scene has {path}`)
	return entity :: Entity
end

return Test.Suite("Record.NavigationCrowd", function()
	Test.Case("walk the Cartographer through the crabs while the herd goes round the Buggy", function()
		local cartographer = Find("/Cartographer")
		local start = cartographer.Transform.WorldPosition
		Test.WaitTicks(10)
		Test.InjectAction("MoveX", nil, 1)
		Test.WaitTicks(400)
		Test.InjectAction("MoveY", nil, 1)
		Test.WaitTicks(60)
		Test.InjectAction("MoveX", nil, 0)
		Test.InjectAction("MoveY", nil, 0)
		Test.WaitTicks(TICKS - 470)
		Test.Expect(cartographer.Transform.WorldPosition.x > start.x + 18, "the Cartographer walked the strand")
		Test.Expect(cartographer.Transform.WorldPosition.z < start.z - 1, "then turned toward -Z")
		Test.Expect(Find("/Herd/Goat"):GetScript("HerdGoat").Arrived, "the goat went round the Buggy")
	end, { TimeoutTicks = TICKS + 20 })
end)
