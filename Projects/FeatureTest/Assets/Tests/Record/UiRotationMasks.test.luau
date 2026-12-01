--!strict
-- The recording suite of Assets/Tests/Replays/UiRotationMasks.replay (Architecture §13.6 "Recording suites";
-- Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3J): its one case only injects input and reads the scene, so
-- the replay it records with test.run {filter: "Record.UiRotationMasks", record} reproduces it without the suite. The
-- pointer taps Turned's turned corner (a click) and its unturned corner outside the turn (none), drags the quarter-turned
-- Dial down its turned track from a fifth to four fifths, then, through the primary camera (Assets/Scripts/UiWorld/
-- WorldPointer.luau), taps Board's SealButton outside Seal's turned ellipse (none) and inside it (a click). The replay is
-- TICKS long. Every point derives from the elements' laid-out rectangles (Ui.GetRect), as the UiRotationMasks suite's
-- do. Re-recording is the one call Scaffold/UiRotationMasksReplay.jsonl makes.
local WorldPointer = require("../../Scripts/UiWorld/WorldPointer")

local TICKS = 32

local function Find(name: string): Entity
	local entity = Scene.FindByName(name)
	assert(entity ~= nil, name .. " is in UiRotationMasks.scene")
	return entity
end

-- The laid-out rectangle of `name` (its canvas's pixels) and its centre.
local function Rect(name: string): UiElementRect
	local rect = Ui.GetRect(Find(name))
	assert(rect ~= nil, name .. " is laid out")
	return rect
end

local function Centre(name: string): vector
	local rect = Rect(name)
	return (rect.Min + rect.Max) / 2
end

-- The point of Dial's track `twentieths` twentieths of the way down it (turned a quarter turn about its centre).
local function DialAt(twentieths: number): vector
	local rect = Rect("Dial")
	local centre = (rect.Min + rect.Max) / 2
	local length = rect.Max.x - rect.Min.x
	return vector.create(centre.x, centre.y - length / 2 + length * twentieths / 20, 0)
end

return Test.Suite("Record.UiRotationMasks", function()
	Test.Case("tap the turned button, drag the turned Dial and tap the World canvas's masked button", function()
		local ticks = 2
		Test.WaitTicks(2)
		-- Inside Turned's turned rectangle, below its unturned one; then its unturned top-right corner, outside the turn.
		local turned = Rect("Turned")
		Test.InjectMouse("Left", "Tap", Centre("Turned") + vector.create(61, 74, 0))
		Test.WaitTicks(3)
		Test.InjectMouse("Left", "Tap", vector.create(turned.Max.x - 6, turned.Min.y + 6, 0))
		Test.WaitTicks(3)
		Test.InjectMouse("Left", "Down", DialAt(4))
		Test.WaitTicks(1)
		ticks += 7
		for _, twentieths in { 7, 10, 13, 16 } do
			Test.InjectMouseMove(DialAt(twentieths))
			Test.WaitTicks(1)
			ticks += 1
		end
		Test.InjectMouse("Left", "Up")
		Test.WaitTicks(2)
		-- Seal's turned rectangle's top-left corner, 8 pixels in (outside its ellipse), then its centre, in Board's pixels.
		local board = Find("Board")
		local seal = Rect("Seal")
		local centre = (seal.Min + seal.Max) / 2
		local size = seal.Max - seal.Min
		Test.InjectMouse("Left", "Tap", WorldPointer.ViewPoint(board, vector.create(centre.x - size.y / 2 + 8, centre.y - size.x / 2 + 8, 0)))
		Test.WaitTicks(3)
		Test.InjectMouse("Left", "Tap", WorldPointer.ViewPoint(board, centre))
		Test.WaitTicks(3)
		ticks += 8
		Test.ExpectEqual((Find("Dial").UiSlider :: UiSlider).Value, 8, "the drag ended at four fifths of the turned track")
		Test.WaitTicks(TICKS - ticks)
	end)
end)
