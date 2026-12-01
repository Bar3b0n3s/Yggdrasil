--!strict
-- UI rotation and masks in every run mode (M58; Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3J;
-- UiRotationMasks.jsonl, IdSeed 5501). UiRotationMasks.scene's Hud canvas (a UiRecorder; DefaultFocus Start) holds the
-- Turned button at 30 degrees with its label; Swing, a button turned a quarter turn about its left edge's middle, so its
-- turned centre lies straight right of Start, and Decoy, nearer Start's right than Swing's unturned centre; the Tilt panel
-- at -15 degrees holding TiltIcon at 45 (nested turns); Round, a 256 x 256 Ellipse mask over MapView (a raw image of a
-- texture zoomed by its UvRect, and a button) with MapIcon turned across the ellipse's edge and the Needle turned inside
-- it; Shape, an Image mask of MaskShape.png that hides its own graphic; the List, a ClipChildren panel turned 20 degrees
-- (an oblique clip); the Frame, an unturned panel with a Rectangle mask; and Dial, a slider turned a quarter turn. Board,
-- a World canvas turned in the world (a WorldRecorder), holds Seal, an Ellipse mask turned a quarter turn over SealButton
-- and its text. Each case starts the scene afresh (Isolation "Case"). Every point derives from the elements' laid-out
-- rectangles (Ui.GetRect, the rectangle before its turn) and the turns the scene sets, so none assumes the view's size.
local RecorderScript = require("../../Scripts/UiWidgets/UiRecorder")
local WorldRecorderScript = require("../../Scripts/UiWorld/WorldRecorder")
local WorldPointer = require("../../Scripts/UiWorld/WorldPointer")
local Support = require("../Api/Support")

-- The laid-out rectangle of `name` (its canvas's pixels) and its centre, the pivot point of the scene's turned elements.
local function Rect(name: string): UiElementRect
	local rect = Ui.GetRect(Support.Find(name))
	assert(rect ~= nil, name .. " is laid out")
	return rect
end

local function Centre(name: string): vector
	local rect = Rect(name)
	return (rect.Min + rect.Max) / 2
end

-- Inside Turned's turned rectangle (30 degrees about its centre) near its bottom-right corner, below its unturned
-- rectangle: the screen offset (61, 74) from the centre is the frame offset (89.8, 33.6) of its 200 x 80 rectangle.
local function TurnedCorner(): vector
	return Centre("Turned") + vector.create(61, 74, 0)
end

-- Its unturned rectangle's top-right corner, 6 pixels in, outside the turn.
local function UnturnedCorner(): vector
	local rect = Rect("Turned")
	return vector.create(rect.Max.x - 6, rect.Min.y + 6, 0)
end

-- The point of Dial's track `fifths` fifths of the way along: turned a quarter turn about its centre, the track runs down
-- the screen through the centre for the rectangle's width.
local function DialAt(fifths: number): vector
	local rect = Rect("Dial")
	local centre = (rect.Min + rect.Max) / 2
	local length = rect.Max.x - rect.Min.x
	return vector.create(centre.x, centre.y - length / 2 + length * fifths / 5, 0)
end

-- Seal's turned rectangle (a quarter turn about its centre, in Board's pixels): its top-left corner 8 pixels in, inside
-- the rectangle and outside the ellipse.
local function SealCorner(): vector
	local rect = Rect("Seal")
	local centre = (rect.Min + rect.Max) / 2
	local size = rect.Max - rect.Min
	return vector.create(centre.x - size.y / 2 + 8, centre.y - size.x / 2 + 8, 0)
end

local function Recorder(): RecorderScript.UiRecorder
	return Support.Find("Hud"):GetScript() :: RecorderScript.UiRecorder
end

local function WorldRecorder(): WorldRecorderScript.WorldRecorder
	return Support.Find("Board"):GetScript() :: WorldRecorderScript.WorldRecorder
end

-- A tap applies at the next tick and releases at the one after; each helper resumes once both have run.
local function TapAt(position: vector)
	Test.InjectMouse("Left", "Tap", position)
	Test.WaitTicks(2)
end

local function TapKey(key: Key)
	Test.InjectKey(key, "Tap")
	Test.WaitTicks(2)
end

return Test.Suite("UiRotationMasks", function()
	Test.Case("every UiRotation and UiMask field reads and writes through its proxy and its shortcut, every UiMaskShape value included", function()
		local turned = Support.Find("Turned")
		local rotation = turned.UiRotation :: UiRotation
		Test.ExpectEqual(Support.RoundTrip(rotation, "Angle", -75.5), 30)
		Test.Expect(not pcall(function()
			rotation.Angle = math.huge
		end), "a non-finite Angle is refused")
		Test.ExpectEqual(rotation.Angle, -75.5, "a refused Angle keeps the field")
		Test.ExpectEqual((turned:GetComponent("UiRotation") :: UiRotation).Angle, -75.5, "GetComponent reads the same component")

		local round = Support.Find("Round").UiMask :: UiMask
		Test.ExpectEqual(Support.RoundTrip(round, "Shape", "Rectangle"), "Ellipse")
		Test.ExpectEqual(Support.RoundTrip(round, "Shape", "Image"), "Rectangle")
		Test.ExpectEqual(Support.RoundTrip(round, "Shape", "Ellipse"), "Image")
		Test.ExpectEqual(Support.RoundTrip(round, "ShowGraphic", false), true)
		Test.Expect(not pcall(function()
			(round :: any).Shape = "Star"
		end), "a Shape outside UiMaskShape is refused")
		Test.ExpectEqual(round.Shape, "Ellipse", "a refused Shape keeps the field")
		local shape = Support.Find("Shape"):GetComponent("UiMask") :: UiMask
		Test.ExpectEqual(shape.Shape, "Image")
		Test.ExpectEqual(shape.ShowGraphic, false, "the Shape mask hides its own graphic")
		Test.ExpectEqual((Support.Find("Frame").UiMask :: UiMask).Shape, "Rectangle")
	end)

	Test.Case("a tap at Turned's turned corner clicks it, one at its unturned corner outside the turn reaches nothing, and Ui.GetRect stays unturned", function()
		local recorder = Recorder()
		local rect = Rect("Turned")
		Test.ExpectEqual(rect.Max - rect.Min, vector.create(200, 80, 0), "Ui.GetRect reports the rectangle before its turn")
		TapAt(TurnedCorner())
		Test.ExpectEqual(recorder.Clicks.Turned, 1, "a tap inside the turned rectangle, below the unturned one, clicks Turned")
		TapAt(UnturnedCorner())
		Test.ExpectEqual(recorder.Clicks.Turned, 1, "a tap at the unturned corner, outside the turn, does not")
		Test.Expect(not Ui.IsPointerOverUi(), "nothing catches the pointer there")
	end)

	Test.Case("Right from Start focuses Swing by its turned centre", function()
		Test.ExpectEqual(Ui.GetFocus(), nil, "nothing has focus at the start")
		TapKey("Right")
		Test.ExpectEqual(Ui.GetFocus(), Support.Find("Start"), "the first command focuses the canvas's DefaultFocus")
		TapKey("Right")
		Test.ExpectEqual(Ui.GetFocus(), Support.Find("Swing"), "Swing's turned centre lies straight right of Start; Decoy is nearer its unturned one")
	end)

	Test.Case("the quarter-turned Dial follows a drag along its turned axis", function()
		local recorder = Recorder()
		local dial = Support.Find("Dial").UiSlider :: UiSlider
		Test.InjectMouse("Left", "Down", DialAt(1))
		Test.WaitTicks(1)
		Test.ExpectEqual(dial.Value, 2, "a press a fifth of the way down the turned track sets 2")
		Test.InjectMouseMove(DialAt(4))
		Test.WaitTicks(1)
		Test.ExpectEqual(dial.Value, 8, "the drag follows the pointer down the turned track")
		Test.InjectMouseMove(DialAt(4) - vector.create(80, 0, 0))
		Test.WaitTicks(1)
		Test.ExpectEqual(dial.Value, 8, "a move across the turned track leaves the value")
		Test.InjectMouse("Left", "Up")
		Test.WaitTicks(1)
		Test.ExpectEqual(recorder.Values.Dial, 8, "the slider's last value reached the canvas")
	end)

	Test.Case("inside Round's box but outside its ellipse nothing catches the pointer, and inside it MapView is clicked", function()
		local recorder = Recorder()
		-- MapIcon's centre lies inside Round's box and outside its ellipse; 32 pixels below Round's centre, below the
		-- Needle, lies inside it.
		TapAt(Centre("MapIcon"))
		Test.Expect(not Ui.IsPointerOverUi(), "MapIcon, outside Round's ellipse, does not catch the pointer")
		Test.ExpectEqual(recorder.Clicks.MapView, nil, "nor does MapView there")
		TapAt(Centre("Round") + vector.create(0, 32, 0))
		Test.ExpectEqual(recorder.Clicks.MapView, 1, "a tap inside the ellipse clicks MapView")
	end)

	Test.Case("on the World canvas a tap through the camera clicks SealButton only inside Seal's turned ellipse", function()
		local board = Support.Find("Board")
		local recorder = WorldRecorder()
		TapAt(WorldPointer.ViewPoint(board, SealCorner()))
		Test.ExpectEqual(recorder.Clicks.SealButton, nil, "inside the turned rectangle, outside the ellipse, nothing is clicked")
		TapAt(WorldPointer.ViewPoint(board, Centre("Seal")))
		Test.ExpectEqual(recorder.Clicks.SealButton, 1, "inside the ellipse SealButton is clicked")
	end)

	Test.Case("the turned and masked UI renders", function()
		Test.WaitTicks(2)
		Test.Screenshot("UiRotationMasks")
	end)
end)
