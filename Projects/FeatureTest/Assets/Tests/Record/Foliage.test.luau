--!strict
-- The recording suite of Assets/Tests/Replays/Foliage.replay (Architecture §13.6 "Recording suites";
-- Docs/Decisions/0068-m49-scatter.md decision 3M): its one case only injects input and reads the scene, so the replay it
-- records with test.run {filter: "Record.Foliage", record} reproduces it without the suite. The Walker walks along +X into
-- the pine trunk the Island's Foliage placed at (-8, 20), sidesteps along +Z round it, walks into the trunk at (4, 23),
-- sidesteps back round it and walks on past both to x = 8. The replay is TICKS long, whatever the route took. Re-recording
-- is the one call Scaffold/FoliageReplay.jsonl makes.

local TICKS = 576
-- Ticks without progress along X that mean a trunk stopped the walker.
local STALL_TICKS = 8

local function position(): vector
	local walker = Scene.FindByName("Walker")
	assert(walker, "Foliage.scene has an entity named Walker")
	return walker.Transform.WorldPosition
end

return Test.Suite("Record.Foliage", function()
	Test.Case("walk into two pine trunks and round them", function()
		local ticks = 16
		Test.WaitTicks(ticks)
		Test.InjectKey("D", "Down")
		local phase = 1
		local stalled = 0
		local last = position()
		while phase <= 5 and ticks < TICKS - 32 do
			Test.WaitTicks(1)
			ticks += 1
			local at = position()
			stalled = if at.x - last.x < 0.001 then stalled + 1 else 0
			last = at
			if phase == 1 and stalled >= STALL_TICKS and at.x > -9 then
				-- Against the first trunk: round it along +Z.
				Test.InjectKey("D", "Up")
				Test.InjectKey("W", "Down")
				phase = 2
			elseif phase == 2 and at.z >= 23 then
				Test.InjectKey("W", "Up")
				Test.InjectKey("D", "Down")
				stalled = 0
				phase = 3
			elseif phase == 3 and ((stalled >= STALL_TICKS and at.x > 3) or at.x >= 4) then
				-- Against the second trunk (or past it, had it slid round): back along -Z.
				Test.InjectKey("D", "Up")
				Test.InjectKey("S", "Down")
				phase = 4
			elseif phase == 4 and at.z <= 20 then
				Test.InjectKey("S", "Up")
				Test.InjectKey("D", "Down")
				phase = 5
			elseif phase == 5 and at.x >= 8 then
				Test.InjectKey("D", "Up")
				phase = 6
			end
		end
		while ticks < TICKS do
			Test.WaitTicks(1)
			ticks += 1
		end
		local at = position()
		Test.ExpectEqual(phase, 6, "the walker went round both trunks")
		Test.Expect(at.x > 7.9 and math.abs(at.z - 20) < 0.3, `the walker is past both trunks at ({at.x}, {at.z})`)
	end)
end)
