--!strict
-- The recording suite of Assets/Tests/Replays/Photos.replay (Architecture §13.6 "Recording suites";
-- Docs/Decisions/0081-m60-photo-mode.md decision 3K): its one case only injects input and reads the scene, so the replay
-- it records with test.run {filter: "Record.Photos", record} reproduces it without the suite. The pointer taps the
-- journal's Shutter twice: each click takes a photo in the fixed step and names it in the Shutter's Label, and the Shutter
-- asks the Page to show it. Its editor renders nothing (the scaffold's), so the recording takes no photo and shows none:
-- the photo calls leave the hash alone, while the Label's names make the replay fail without its input. The replay is
-- TICKS long. Re-recording is the one call Scaffold/PhotosReplay.jsonl makes.
local TICKS = 40

local function Centre(name: string): vector
	local entity = Scene.FindByName(name)
	assert(entity ~= nil, name .. " is in Photos.scene")
	local rect = Ui.GetRect(entity)
	assert(rect ~= nil, name .. " is laid out")
	return (rect.Min + rect.Max) / 2
end

return Test.Suite("Record.Photos", function()
	Test.Case("tap the shutter twice", function()
		Test.WaitTicks(2)
		local shutter = Centre("Shutter")
		Test.InjectMouse("Left", "Tap", shutter)
		Test.WaitTicks(12)
		Test.InjectMouse("Left", "Tap", shutter)
		Test.WaitTicks(12)
		local label = Scene.FindByName("Label")
		assert(label ~= nil and label.UiText ~= nil, "Label is in Photos.scene")
		Test.ExpectEqual((label.UiText :: UiText).Text, "Shot2", "two clicks took two photos")
		Test.WaitTicks(TICKS - 26)
	end)
end)
