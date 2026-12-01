--!strict
-- The recording suite of Assets/Tests/Replays/TerrainIslands.replay (Architecture §13.6 "Recording suites";
-- Docs/Decisions/0074-m54-terrain-for-islands.md decision 3M): its one case only injects input and reads the scene, so the
-- replay it records with test.run {filter: "Record.TerrainIslands", record} reproduces it without the suite. The Walker
-- walks west from x = 12 across the Island's sand and rock strips, over the cave's collar and through the hole onto the cave
-- floor 4 m below, and on to the cave's west wall. The replay is TICKS long, whatever the walk took; without its input the
-- Walker stands still on the grass. Re-recording is the one call Scaffold/TerrainIslandsReplay.jsonl makes.

local TICKS = 640
-- The walk stops here, short of the cave's west wall (its inner face at x = -22).
local WALL_X = -20.5

local function find(path: string): Entity
	local entity = Scene.FindByPath(path)
	assert(entity, `TerrainIslands.scene has {path}`)
	return entity
end

return Test.Suite("Record.TerrainIslands", function()
	Test.Case("walk west across the strips and through the hole into the cave", function()
		local walker = find("/Walker")
		local character = walker.CharacterController :: CharacterController
		local floor = find("/Cave/Floor")
		local ticks = 16
		Test.WaitTicks(ticks)
		Test.InjectKey("A", "Down")
		local landed = false
		while ticks < TICKS - 32 do
			Test.WaitTicks(1)
			ticks += 1
			if character:GetGroundCollider() == floor then
				landed = true
			end
			if landed and walker.Transform.WorldPosition.x <= WALL_X then
				break
			end
		end
		Test.InjectKey("A", "Up")
		while ticks < TICKS do
			Test.WaitTicks(1)
			ticks += 1
		end
		local at = walker.Transform.WorldPosition
		Test.Expect(landed, "the walker fell through the hole onto the cave floor")
		Test.Expect(at.y < -3.5 and at.x <= WALL_X, `the walker stands in the cave at {at}`)
	end, { TimeoutTicks = TICKS + 64 })
end)
