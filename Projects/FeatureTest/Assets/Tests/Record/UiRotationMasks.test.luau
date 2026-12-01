--!strict
-- The recording suite of Assets/Tests/Replays/UiRotationMasks.replay (Architecture §13.6 "Recording suites";
-- Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3J): its one case only injects input and reads the scene, so
-- the replay it records with test.run {filter: "Record.UiRotationMasks", record} reproduces it without the suite. The
-- pointer taps Turned's turned corner (a click) and its unturned corner outside the turn (none), drags the quarter-turned
-- Dial down its turned track from a fifth to four fifths, then, through the primary camera (Assets/Scripts/UiWorld/
-- WorldPointer.luau), taps Board's SealButton outside Seal's turned ellipse (none) and inside it (a click). The replay is
-- TICKS long. Re-recording is the one call Scaffold/UiRotationMasksReplay.jsonl makes.
local WorldPointer = require("../../Scripts/UiWorld/WorldPointer")

local TICKS = 32

local function Find(name: string): Entity
	local entity = Scene.FindByName(name)
	assert(entity ~= nil, name .. " is in UiRotationMasks.scene")
	return entity
end

return Test.Suite("Record.UiRotationMasks", function()
	Test.Case("tap the turned button, drag the turned Dial and tap the World canvas's masked button", function()
		local ticks = 2
		Test.WaitTicks(2)
		Test.InjectMouse("Left", "Tap", vector.create(701, 194, 0))
		Test.WaitTicks(3)
		Test.InjectMouse("Left", "Tap", vector.create(734, 86, 0))
		Test.WaitTicks(3)
		Test.InjectMouse("Left", "Down", vector.create(1180, 408, 0))
		Test.WaitTicks(1)
		ticks += 7
		for _, y in { 444, 480, 516, 552 } do
			Test.InjectMouseMove(vector.create(1180, y, 0))
			Test.WaitTicks(1)
			ticks += 1
		end
		Test.InjectMouse("Left", "Up")
		Test.WaitTicks(2)
		local board = Find("Board")
		Test.InjectMouse("Left", "Tap", WorldPointer.ViewPoint(board, vector.create(138, 8, 0)))
		Test.WaitTicks(3)
		Test.InjectMouse("Left", "Tap", WorldPointer.ViewPoint(board, vector.create(200, 120, 0)))
		Test.WaitTicks(3)
		ticks += 8
		Test.ExpectEqual((Find("Dial").UiSlider :: UiSlider).Value, 8, "the drag ended at four fifths of the turned track")
		Test.WaitTicks(TICKS - ticks)
	end)
end)
