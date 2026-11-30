--!strict
-- Camera targets and render layers in every run mode (M52; Docs/Decisions/0071-m52-camera-targets-and-render-layers.md
-- decision 3O; CameraTargets.jsonl, IdSeed 4901). CameraTargets.scene, in FeatureTest's RenderLayers {Default, Minimap,
-- Monitor}: a Primary camera whose CameraLayers {Default, Monitor} leave out the map icons under the RenderLayer
-- "Minimap" root Icons; a top-down orthographic MinimapCamera (a 128 x 96 Simple CameraTarget at UpdateInterval 4,
-- CameraLayers {Default, Minimap}) shown on the Hud canvas by the Minimap raw image, which is also a button; a
-- SecurityCamera (a 256 x 144 Full target) shown on the World canvas Monitor, on the Monitor layer, by its Feed raw
-- image; three small target cameras (16 x 16, 32 x 24, 64 x 48) shown by raw images in the Hud's corner, so five
-- cameras are on screen, one past a view's four; the Chart, a raw image of a texture's middle (UvRect 0.25, 0.25, 0.5,
-- 0.5, Linear); and the Backdrop, a raw image of its Color alone that lets the pointer through. Where the game view
-- renders (the exported Release and Dist runs, headless) it renders or skips four texture views and drops the fifth.
-- Each case starts the scene afresh (Isolation "Case").
local MapClicksScript = require("../../Scripts/CameraTargets/MapClicks")
local Support = require("../Api/Support")

local function Target(name: string): CameraTarget
	return Support.Find(name).CameraTarget :: CameraTarget
end

local function Layers(name: string): CameraLayers
	return Support.Find(name).CameraLayers :: CameraLayers
end

local function RawImage(name: string): UiRawImage
	return Support.Find(name).UiRawImage :: UiRawImage
end

local function Centre(name: string): vector
	local rect = Ui.GetRect(Support.Find(name))
	assert(rect ~= nil, name .. " is laid out")
	return (rect.Min + rect.Max) / 2
end

local function ExpectUvRect(actual: Color, expected: Color, message: string)
	Support.ExpectColorNear(actual, expected, 1e-6, message)
end

return Test.Suite("CameraTargets", function()
	Test.Case("every CameraTarget, CameraLayers and RenderLayer field reads and writes through its proxy, out-of-range values refused", function()
		local minimap = Target("MinimapCamera")
		Test.ExpectEqual(Support.RoundTrip(minimap, "Width", 200), 128)
		Test.ExpectEqual(Support.RoundTrip(minimap, "Height", 120), 96)
		Test.ExpectEqual(Support.RoundTrip(minimap, "UpdateInterval", 2), 4)
		Test.ExpectEqual(Support.RoundTrip(minimap, "Path", "Full"), "Simple")
		Test.ExpectEqual(Target("SecurityCamera").Path, "Full")
		Test.Expect(not pcall(function()
			minimap.Width = 8
		end), "a Width below 16 is refused")
		Test.ExpectEqual(minimap.Width, 200, "a refused Width keeps the field")
		Test.Expect(not pcall(function()
			minimap.Height = 4096
		end), "a Height above 2048 is refused")
		Test.Expect(not pcall(function()
			minimap.UpdateInterval = 0
		end), "an UpdateInterval of 0 is refused")
		Test.ExpectEqual(minimap.UpdateInterval, 2, "a refused UpdateInterval keeps the field")

		local layers = Layers("MinimapCamera")
		local before = layers.Layers
		Test.ExpectEqual(#before, 2)
		Test.ExpectEqual(before[1], "Default")
		Test.ExpectEqual(before[2], "Minimap")
		layers.Layers = { "Default", "Minimap", "Monitor" }
		Test.ExpectEqual(#layers.Layers, 3, "the camera's layers read back what was written")
		Test.ExpectEqual(layers.Layers[3], "Monitor")
		local many = {}
		for index = 1, 33 do
			table.insert(many, `Layer{index}`)
		end
		Test.Expect(not pcall(function()
			layers.Layers = many
		end), "a 33rd layer is refused")
		Test.ExpectEqual(#layers.Layers, 3, "a refused list keeps the layers")
		Test.ExpectEqual(Layers("Camera").Layers[2], "Monitor")

		local icons = Support.Find("Icons").RenderLayer :: RenderLayer
		Test.ExpectEqual(Support.RoundTrip(icons, "Layer", "Monitor"), "Minimap")
		Test.ExpectEqual(Support.RoundTrip(icons, "Layer", "Minimap"), "Monitor")
	end)

	Test.Case("every UiRawImage field reads and writes through its proxy, out-of-range values refused", function()
		local chart = RawImage("Chart")
		local texture = chart.Texture
		Test.Expect(texture ~= nil, "the Chart shows a texture")
		Test.ExpectEqual(chart.Camera, nil, "and no camera")
		Test.ExpectEqual(Support.RoundTrip(chart, "Texture", nil), texture)
		chart.Texture = texture
		ExpectUvRect(chart.UvRect, Color.New(0.25, 0.25, 0.5, 0.5), "the Chart shows the texture's middle")
		chart.UvRect = Color.New(-1, 0.5, 2, 0.25)
		ExpectUvRect(chart.UvRect, Color.New(-1, 0.5, 2, 0.25), "UvRect reads back what was written")
		Test.ExpectEqual(Support.RoundTrip(chart, "Filter", "Point"), "Linear")
		Test.ExpectEqual(Support.RoundTrip(chart, "RaycastTarget", false), true)
		Test.Expect(not pcall(function()
			chart.UvRect = Color.New(0, 0, 0, 1)
		end), "a UvRect of no width is refused")
		Test.Expect(not pcall(function()
			chart.UvRect = Color.New(17, 0, 1, 1)
		end), "a UvRect corner beyond 16 is refused")
		ExpectUvRect(chart.UvRect, Color.New(-1, 0.5, 2, 0.25), "a refused UvRect keeps the field")

		local minimap = RawImage("Minimap")
		Test.ExpectEqual(minimap.Camera, Support.Find("MinimapCamera"))
		Test.ExpectEqual(minimap.Texture, nil, "the Minimap shows its camera alone")
		Test.ExpectEqual(Support.RoundTrip(minimap, "Camera", Support.Find("SecurityCamera")), Support.Find("MinimapCamera"))
		local feed = RawImage("Feed")
		Support.ExpectColorNear(Support.RoundTrip(feed, "Color", Color.New(1, 1, 1, 1)), Color.New(0.9, 0.95, 1, 1), 1e-6, "the Feed's tint")
		Test.Expect(not pcall(function()
			feed.Color = Color.New(2, 0, 0, 1)
		end), "a Color channel above 1 is refused")
		Test.ExpectEqual(RawImage("Backdrop").RaycastTarget, false)
	end)

	Test.Case("a task pans the Chart's UV rectangle a texel row at a time", function()
		local chart = RawImage("Chart")
		local panned = 0
		Task.Spawn(function()
			for _ = 1, 8 do
				local uv = chart.UvRect
				chart.UvRect = Color.New(uv.r + 0.03125, uv.g, uv.b, uv.a)
				panned += 1
				Task.WaitTicks(1)
			end
		end)
		Test.WaitTicks(8)
		Test.ExpectEqual(panned, 8, "the task panned eight times")
		ExpectUvRect(chart.UvRect, Color.New(0.5, 0.25, 0.5, 0.5), "the Chart shows the texture's right half's middle")
	end)

	Test.Case("a pointer click on the Minimap reaches its button, and the Backdrop lets the pointer through", function()
		local clicks = Support.Find("Hud"):GetScript() :: MapClicksScript.MapClicks
		Test.InjectMouse("Left", "Down", Centre("Minimap"))
		Test.WaitTicks(1)
		Test.Expect(Ui.IsPointerOverUi(), "the Minimap catches the pointer")
		Test.ExpectEqual(Ui.GetPressed(), Support.Find("Minimap"), "the press began on the Minimap")
		Test.InjectMouse("Left", "Up")
		Test.WaitTicks(1)
		Test.ExpectEqual(clicks.Clicks.Minimap, 1, "a press and release over the Minimap click its button")
		Test.InjectMouse("Left", "Tap", Centre("Backdrop"))
		Test.WaitTicks(2)
		Test.Expect(not Ui.IsPointerOverUi(), "a raw image without RaycastTarget lets the pointer through")
	end)

	Test.Case("where the game view renders, it renders or skips four texture views and drops the fifth, and none once a target is removed", function()
		Test.WaitTicks(4)
		local stats = Application.GetStats()
		if stats.RenderAvailable then
			-- The Minimap renders on every fourth render; the other three in the view's slots on every render.
			Test.Expect(stats.TextureViews >= 3 and stats.TextureViews <= 4, `three or four texture views render ({stats.TextureViews})`)
			Test.ExpectEqual(stats.DroppedTextureViews, 1, "the fifth camera on screen is past the view's four")
		else
			Test.ExpectEqual(stats.TextureViews, 0, "nothing renders without a renderer")
			Test.ExpectEqual(stats.DroppedTextureViews, 0)
		end
		Test.Screenshot("CameraTargets")
		Support.Find("Probe16Camera"):RemoveComponent("CameraTarget")
		Test.WaitTicks(4)
		local after = Application.GetStats()
		if after.RenderAvailable then
			Test.Expect(after.TextureViews >= 3 and after.TextureViews <= 4, `three or four texture views render ({after.TextureViews})`)
			Test.ExpectEqual(after.DroppedTextureViews, 0, "four cameras on screen fit the view's four")
		else
			Test.ExpectEqual(after.DroppedTextureViews, 0)
		end
	end)
end)
