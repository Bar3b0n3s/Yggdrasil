--!strict
-- Photos and the camera lens in every run mode (M60; Docs/Decisions/0081-m60-photo-mode.md decision 3K; Photos.jsonl,
-- IdSeed 5701). Photos.scene: NearProp and FarProp before the primary Camera, whose CameraLens sets every field off its
-- default (depth of field focused at 4 m, f/2, High, a 24-pixel blur, a vignette of 0.25 with a smoothness of 0.75); the
-- Viewfinder, a 256 x 144 Full camera target with a Low lens, shown by the Journal canvas's Finder raw image; Survey, a
-- third camera with a Medium lens; and the Journal canvas, whose Page raw image shows an authored texture and whose Shutter
-- button (Assets/Scripts/Photos/Shutter.luau) takes a photo in its click and asks the Page to show it. Each case starts a
-- new session (Isolation "Case"), so the second photo case reads, as a relaunched game does, what the first one saved:
-- the photo folder is the project's Library/Photos in the editor and user://Photos in the exported Release and Dist runs.
-- The second photo case needs the first (a filtered run of it alone finds no photo). A session that takes no photo (an
-- editor with --renderer none) reads Unavailable with its reason for every name, and the photo cases check that instead.
local ShutterScript = require("../../Scripts/Photos/Shutter")
local Support = require("../Api/Support")

-- A photo's write is a job: its state turns Saved at the first frame phase after the job ends. The bound only stops a case
-- whose photo never ends; nothing passes or fails by how long the write takes.
local PHOTO_TICKS = 6000
local PHOTO_CASE: TestCaseOptions = { TimeoutTicks = PHOTO_TICKS + 600 }

local function Lens(name: string): CameraLens
	return Support.Find(name).CameraLens :: CameraLens
end

local function Page(): UiRawImage
	return Support.Find("Page").UiRawImage :: UiRawImage
end

local function Shutter(): ShutterScript.Shutter
	return Support.Find("Shutter"):GetScript() :: ShutterScript.Shutter
end

local function Centre(name: string): vector
	local rect = Ui.GetRect(Support.Find(name))
	assert(rect ~= nil, name .. " is laid out")
	return (rect.Min + rect.Max) / 2
end

local function Listed(name: string): boolean
	return table.find(Photos.List(), name) ~= nil
end

local function WaitForPhoto(name: string)
	Test.WaitUntil(function(): boolean
		return Photos.GetStatus(name) ~= "Pending"
	end, PHOTO_TICKS)
end

-- What a session that takes no photo answers: Unavailable with its reason for `name`, no photo listed or deleted, and a
-- page that remembers the name it is asked to show while it keeps its authored texture.
local function ExpectUnavailable(name: string, reason: string?)
	Test.Expect(not Application.GetStats().RenderAvailable, "a session whose game view renders takes photos")
	Test.Expect(reason ~= nil and #reason > 0, "Unavailable comes with its reason")
	Test.ExpectEqual(#Photos.List(), 0, "a session that takes no photo lists none")
	Test.ExpectEqual(Photos.Delete(name), false, "a session that takes no photo deletes none")
	local page = Page()
	page:SetPresentationImage(name)
	Test.ExpectEqual(page:GetPresentationImage(), name)
end

return Test.Suite("Photos", function()
	Test.Case("every CameraLens field reads and writes through its proxy and Entity.CameraLens, every DepthOfFieldQuality value included, out-of-range and non-finite values refused", function()
		local lens = Lens("Camera")
		Test.ExpectEqual(Support.RoundTrip(lens, "DepthOfField", false), true)
		Test.ExpectEqual(Support.RoundTrip(lens, "FocusDistance", 12.5), 4)
		Test.ExpectEqual(Support.RoundTrip(lens, "FStop", 8), 2)
		Test.ExpectEqual(Support.RoundTrip(lens, "Quality", "Low"), "High")
		Test.ExpectEqual(Support.RoundTrip(lens, "Quality", "Medium"), "Low")
		Test.ExpectEqual(Support.RoundTrip(lens, "Quality", "High"), "Medium")
		Test.ExpectEqual(Support.RoundTrip(lens, "MaxBlur", 40), 24)
		Test.ExpectEqual(Support.RoundTrip(lens, "VignetteIntensity", 0.5), 0.25)
		Test.ExpectEqual(Support.RoundTrip(lens, "VignetteSmoothness", 0.25), 0.75)
		local refusals: { [string]: { any } } = {
			FocusDistance = { 0.05, 20000, math.huge, 0 / 0 },
			FStop = { 0.5, 40, -math.huge },
			Quality = { "Ultra", 2 },
			MaxBlur = { 0.5, 65 },
			VignetteIntensity = { -0.25, 1.5 },
			VignetteSmoothness = { 0, 2 },
		}
		for field, values in refusals do
			for _, value in values do
				Test.Expect(not pcall(function()
					(lens :: any)[field] = value
				end), `{field} = {tostring(value)} is refused`)
			end
		end
		Test.ExpectEqual(lens.FocusDistance, 12.5, "a refused write keeps the field")
		Test.ExpectEqual(lens.Quality, "High", "a refused Quality keeps the field")
		Test.ExpectEqual((Support.Find("Camera"):GetComponent("CameraLens") :: CameraLens).FStop, 8, "GetComponent reads the same component")
		Test.ExpectEqual(Lens("Viewfinder").Quality, "Low")
		Test.ExpectEqual(Lens("Survey").Quality, "Medium")
		Test.ExpectEqual(Support.Find("NearProp").CameraLens, nil, "an entity without a lens reads nil")
	end)

	Test.Case("Photos.Take refuses a bad name, a size outside 16 to 8192 and a camera that is not one, and nothing refused is taken", function()
		local take = Photos.Take :: any
		local function Refused(...: any): boolean
			return not pcall(take, ...)
		end
		Test.Expect(Refused(""), "an empty name is refused")
		Test.Expect(Refused(string.rep("p", 65)), "a name of 65 bytes is refused")
		Test.Expect(Refused("two words"), "a name with a space is refused")
		Test.Expect(Refused("goat.png"), "a name with a dot is refused")
		Test.Expect(Refused("Refused", { Width = 8 }), "a width of 8 is refused")
		Test.Expect(Refused("Refused", { Height = 9000 }), "a height of 9000 is refused")
		Test.Expect(Refused("Refused", { Depth = 3 }), "an unknown option is refused")
		Test.Expect(Refused("Refused", { Camera = Support.Find("NearProp") }), "an entity without a Camera is refused")
		local dead = Scene.CreateEntity("Dead")
		dead:AddComponent("Camera")
		Scene.Destroy(dead)
		Test.Expect(Refused("Refused", { Camera = dead }), "a destroyed camera is refused")
		local status = Photos.GetStatus("Refused")
		Test.Expect(status == nil or status == "Unavailable", "no refused call took a photo")
		Test.Expect(not pcall(Photos.GetStatus, "two words"), "GetStatus refuses a bad name")
	end)

	Test.Case("Photos.Take never raises for the host's state: five photos in one tick queue four, and the fifth reads Failed", function()
		local names = { "Queue1", "Queue2", "Queue3", "Queue4", "Queue5" }
		for _, name in names do
			Photos.Take(name, { Width = 64, Height = 36 })
		end
		local first, reason = Photos.GetStatus("Queue1")
		if first == "Unavailable" then
			for _, name in names do
				Test.ExpectEqual(Photos.GetStatus(name), "Unavailable", `{name} reads Unavailable`)
			end
			ExpectUnavailable("Queue1", reason)
			return
		end
		for index = 1, 4 do
			Test.ExpectEqual(Photos.GetStatus(names[index]), "Pending", `{names[index]} waits for its frame`)
		end
		local fifth, refusal = Photos.GetStatus("Queue5")
		Test.ExpectEqual(fifth, "Failed", "a fifth photo past the four waiting reads Failed")
		Test.Expect(refusal ~= nil and #refusal > 0, "Failed comes with its reason")
		for index = 1, 4 do
			WaitForPhoto(names[index])
			Test.ExpectEqual(Photos.GetStatus(names[index]), "Saved", `{names[index]} was taken, one a frame`)
			Test.ExpectEqual(Photos.Delete(names[index]), true)
		end
	end, PHOTO_CASE)

	Test.Case("a photo reads Pending, then Saved below the folder, lists, and the journal's page shows it", function()
		Photos.Take("Suite", { Width = 320, Height = 180 })
		local status, reason = Photos.GetStatus("Suite")
		if status == "Unavailable" then
			ExpectUnavailable("Suite", reason)
			return
		end
		Test.ExpectEqual(status, "Pending", "a photo waits for the end of its frame")
		WaitForPhoto("Suite")
		Test.ExpectEqual(Photos.GetStatus("Suite"), "Saved", "the photo was written below the folder")
		Test.Expect(Listed("Suite"), "List holds the saved photo")
		local page = Page()
		page:SetPresentationImage("Suite")
		Test.ExpectEqual(page:GetPresentationImage(), "Suite")
		Test.WaitTicks(2)
		Test.Screenshot("Photos")
	end, PHOTO_CASE)

	Test.Case("a new session finds the saved photo in the folder, shows it, deletes it and no longer lists it", function()
		local status, reason = Photos.GetStatus("Suite")
		if status == "Unavailable" then
			ExpectUnavailable("Suite", reason)
			return
		end
		Test.ExpectEqual(status, "Saved", "the previous session's photo is in the folder, as after a relaunch")
		Test.Expect(Listed("Suite"), "List holds the folder's photo")
		local page = Page()
		page:SetPresentationImage("Suite")
		Test.ExpectEqual(page:GetPresentationImage(), "Suite")
		Test.WaitTicks(4)
		Test.Screenshot("PhotosRelaunched")
		Test.ExpectEqual(Photos.Delete("Suite"), true, "Delete removes the saved photo")
		Test.ExpectEqual(Photos.GetStatus("Suite"), nil, "a deleted photo has no state")
		Test.Expect(not Listed("Suite"), "List no longer holds it")
		Test.ExpectEqual(Photos.Delete("Suite"), false, "a second Delete finds none")
		page:SetPresentationImage(nil)
		Test.ExpectEqual(page:GetPresentationImage(), nil, "nil clears the page's photo")
	end, PHOTO_CASE)

	Test.Case("a click on the Shutter takes a photo in the fixed step, names it in the game's state, and the page shows it", function()
		local shutter = Shutter()
		Test.InjectMouse("Left", "Tap", Centre("Shutter"))
		Test.WaitTicks(3)
		Test.ExpectEqual(shutter.Shots, 1, "the click took one photo")
		Test.ExpectEqual((Support.Find("Label").UiText :: UiText).Text, "Shot1", "the photo's name is game state")
		Test.ExpectEqual(Page():GetPresentationImage(), "Shot1", "OnUpdate asked the page to show it")
		local status, reason = Photos.GetStatus("Shot1")
		if status == "Unavailable" then
			ExpectUnavailable("Shot1", reason)
			return
		end
		WaitForPhoto("Shot1")
		Test.ExpectEqual(Photos.GetStatus("Shot1"), "Saved")
		Test.ExpectEqual(Photos.Delete("Shot1"), true)
	end, PHOTO_CASE)
end)
