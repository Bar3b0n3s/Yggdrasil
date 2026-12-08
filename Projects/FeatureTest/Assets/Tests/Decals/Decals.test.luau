--!strict
-- M59's decals and trails in every run mode (Docs/Decisions/0080-m59-decals-and-trails.md decision 3L; Skerries' S10;
-- Decals.jsonl, IdSeed 5601). Decals.scene holds a Terrain, a Static crate and a dynamic barrel; two Decals (Scorch with
-- every numeric field off its default, Moss) and two DecalSets (Tracks with every field off its default, Prints), the four
-- Affect flags off on one of each; a Statue tagged NoDecals with a mesh child in Moss's box; and two Trails: Dust, moved
-- along +X by its TrailRunner (Distance spacing, Age keys, Stretch, Camera alignment), and Wake (not Emitting, Time
-- spacing, Length keys, a Tile texture, Surface alignment, Additive), together every TrailSpacing, TrailCurveAxis,
-- TrailTextureMode and TrailAlignment value. The placements and points are runtime state outside the state hash, so no
-- replay drives the scene; the digests, committed from the Editor run, prove them equal in the Release and Dist runs.
-- Each case runs on a fresh load of the scene (Isolation "Case").
local Support = require("../Api/Support")
local TrailRunner = require("../../Scripts/Decals/TrailRunner")

-- Test.GetDecalSetDigest and Test.GetTrailDigest after the digest case's placements and DIGEST_TICKS ticks, committed from
-- the Editor run.
local DIGEST_TICKS = 64
local TRACKS_DIGEST = "eafaf6d8d5438926"
local DUST_DIGEST = "f8dcc911d4d3459b"

local function decal(name: string): Decal
	local component = Support.Find(name).Decal
	assert(component, `{name} has a Decal`)
	return component
end

local function decalSet(name: string): DecalSet
	local component = Support.Find(name).DecalSet
	assert(component, `{name} has a DecalSet`)
	return component
end

local function trail(name: string): Trail
	local component = Support.Find(name).Trail
	assert(component, `{name} has a Trail`)
	return component
end

local function refused(write: () -> (), message: string)
	Test.Expect(not pcall(write), message)
end

return Test.Suite("Decals", function()
	Test.Case("every Decal, DecalSet and Trail field reads and writes through the proxies, and their rules refuse what breaks them", function()
		local track = Assets.Load("Assets/Materials/Decals/Track.material")
		local moss = Assets.Load("Assets/Materials/Decals/Moss.material")

		local scorch = decal("Scorch")
		Test.ExpectEqual(Support.RoundTrip(scorch, "Material", moss), track, "the scene's material")
		Test.ExpectNear(Support.RoundTrip(scorch, "Size", vector.create(1, 1, 1), 1e-6), vector.create(2, 0.5, 3), 1e-6)
		Test.ExpectNear(Support.RoundTrip(scorch, "Opacity", 0.5, 1e-6), 0.75, 1e-6)
		Test.ExpectNear(Support.RoundTrip(scorch, "AngleFadeStart", 30, 1e-6), 45, 1e-6)
		Test.ExpectNear(Support.RoundTrip(scorch, "AngleFadeEnd", 75, 1e-6), 70, 1e-6)
		Test.ExpectNear(Support.RoundTrip(scorch, "FadeDistanceStart", 10, 1e-6), 20, 1e-6)
		Test.ExpectNear(Support.RoundTrip(scorch, "FadeDistanceEnd", 50, 1e-6), 40, 1e-6)
		Test.ExpectEqual(Support.RoundTrip(scorch, "SortOrder", -5), 3)
		Test.ExpectEqual(Support.RoundTrip(scorch, "AffectBaseColor", false), true)
		Test.ExpectEqual(Support.RoundTrip(scorch, "AffectNormal", true), false)
		Test.ExpectEqual(Support.RoundTrip(scorch, "AffectRoughness", false), true)
		Test.ExpectEqual(Support.RoundTrip(scorch, "AffectEmissive", true), false)
		refused(function()
			scorch.AngleFadeStart = 80
		end, "an angle fade that starts past its end is refused")
		refused(function()
			scorch.FadeDistanceStart = 60
		end, "a distance fade that starts past its end is refused")
		refused(function()
			scorch.Opacity = 2
		end, "an opacity above 1 is refused")
		refused(function()
			scorch.Size = vector.create(0, 1, 1)
		end, "a box below the smallest size is refused")
		Test.ExpectNear(scorch.AngleFadeStart, 30, 1e-6, "a refused write leaves the field")

		local tracks = decalSet("Tracks")
		Test.ExpectEqual(Support.RoundTrip(tracks, "Material", moss), track)
		Test.ExpectEqual(Support.RoundTrip(tracks, "Capacity", 16), 4)
		Test.ExpectNear(Support.RoundTrip(tracks, "Size", vector.create(1, 1, 1), 1e-6), vector.create(0.4, 0.25, 0.6), 1e-6)
		Test.ExpectNear(Support.RoundTrip(tracks, "Opacity", 0.5, 1e-6), 0.9, 1e-6)
		Test.ExpectNear(Support.RoundTrip(tracks, "Lifetime", 5, 1e-6), 2, 1e-6)
		Test.ExpectNear(Support.RoundTrip(tracks, "FadeInTime", 0.25, 1e-6), 0.1, 1e-6)
		Test.ExpectNear(Support.RoundTrip(tracks, "FadeOutTime", 2, 1e-6), 0.5, 1e-6)
		Test.ExpectNear(Support.RoundTrip(tracks, "RecycleFade", 0.2, 1e-6), 0.5, 1e-6)
		Test.ExpectNear(Support.RoundTrip(tracks, "AngleFadeStart", 40, 1e-6), 50, 1e-6)
		Test.ExpectNear(Support.RoundTrip(tracks, "AngleFadeEnd", 80, 1e-6), 85, 1e-6)
		Test.ExpectNear(Support.RoundTrip(tracks, "FadeDistanceStart", 5, 1e-6), 10, 1e-6)
		Test.ExpectNear(Support.RoundTrip(tracks, "FadeDistanceEnd", 30, 1e-6), 60, 1e-6)
		Test.ExpectEqual(Support.RoundTrip(tracks, "SortOrder", 7), -2)
		Test.ExpectEqual(Support.RoundTrip(tracks, "AffectBaseColor", false), true)
		Test.ExpectEqual(Support.RoundTrip(tracks, "AffectNormal", true), false)
		Test.ExpectEqual(Support.RoundTrip(tracks, "AffectRoughness", false), true)
		Test.ExpectEqual(Support.RoundTrip(tracks, "AffectEmissive", true), false)
		for _, capacity in { 0, 4097 } do
			refused(function()
				tracks.Capacity = capacity
			end, `a Capacity of {capacity} is refused`)
		end
		refused(function()
			tracks.RecycleFade = 1.5
		end, "a RecycleFade above 1 is refused")

		local wake = trail("Wake")
		Test.ExpectEqual(Support.RoundTrip(wake, "Emitting", true), false)
		Test.ExpectNear(Support.RoundTrip(wake, "Lifetime", 1, 1e-6), 3, 1e-6)
		Test.ExpectEqual(Support.RoundTrip(wake, "Spacing", "Distance"), "Time")
		Test.ExpectNear(Support.RoundTrip(wake, "Interval", 0.5, 1e-6), 0.1, 1e-6)
		Test.ExpectEqual(Support.RoundTrip(wake, "MaxPoints", 64), 128)
		Test.ExpectNear(Support.RoundTrip(wake, "Width", 0.75, 1e-6), 1.5, 1e-6)
		Test.ExpectEqual(Support.RoundTrip(wake, "CurveAxis", "Age"), "Length")
		Test.ExpectNear(Support.RoundTrip(wake, "Intensity", 2, 1e-6), 1.5, 1e-6)
		Test.ExpectEqual(Support.RoundTrip(wake, "Texture", nil), Assets.Load("Assets/Textures/Decals/DecalTrack.png"))
		Test.ExpectEqual(Support.RoundTrip(wake, "TextureMode", "Stretch"), "Tile")
		Test.ExpectNear(Support.RoundTrip(wake, "TileLength", 0.5, 1e-6), 2, 1e-6)
		Test.ExpectEqual(Support.RoundTrip(wake, "Alignment", "Camera"), "Surface")
		Test.ExpectNear(Support.RoundTrip(wake, "SurfaceNormal", vector.create(0, 0, 1), 1e-6), vector.create(0.1, 1, 0), 1e-6)
		Test.ExpectEqual(Support.RoundTrip(wake, "Blend", "Alpha"), "Additive")
		local color = wake.Color
		Support.ExpectColorNear(color, Color.New(0.9, 0.95, 1, 0.8), 1e-6, "the authored colour")
		wake.Color = Color.New(1, 0.5, 0.25, 1)
		Support.ExpectColorNear(wake.Color, Color.New(1, 0.5, 0.25, 1), 1e-6, "Color reads back what was written")
		local widths = wake.WidthKeys
		Test.ExpectEqual(#widths, 2)
		Test.ExpectEqual(widths[2].Size, 2)
		wake.WidthKeys = { { Time = 0.25, Size = 3 }, { Time = 0.75, Size = 0.5 } }
		Test.ExpectEqual(#wake.WidthKeys, 2)
		Test.ExpectEqual(wake.WidthKeys[1].Size, 3)
		local colors = wake.ColorKeys
		Test.ExpectEqual(#colors, 2)
		Support.ExpectColorNear(colors[2].Color, Color.New(1, 1, 1, 0), 1e-6, "the authored last colour key")
		wake.ColorKeys = { { Time = 0.5, Color = Color.New(1, 0.25, 0, 1) } }
		Test.ExpectEqual(#wake.ColorKeys, 1)
		Test.ExpectEqual(wake.ColorKeys[1].Time, 0.5)
		refused(function()
			wake.WidthKeys = { { Time = 0.5, Size = 1 }, { Time = 0.25, Size = 1 } }
		end, "width keys out of order are refused")
		refused(function()
			wake.SurfaceNormal = vector.create(0, 0, 0)
		end, "a zero surface normal is refused")
		refused(function()
			wake.MaxPoints = 1
		end, "fewer than two points is refused")
		refused(function()
			(wake :: any).Alignment = "Ground"
		end, "an alignment TrailAlignment lacks is refused")
		Test.ExpectEqual(#wake.WidthKeys, 2, "a refused write leaves the field")
	end)

	Test.Case("Place returns ascending serials and recycles the oldest at Capacity, and GetCount counts the live placements across Lifetime, a world pause and Clear", function()
		local tracks = decalSet("Tracks")
		Test.ExpectEqual(tracks:GetCount(), 0, "a set holds no placement before its first Place")
		for index = 1, 6 do
			Test.ExpectEqual(tracks:Place(vector.create(index, 0.1, 2)), index, "serials ascend from 1")
		end
		Test.ExpectEqual(tracks:GetCount(), 4, "the ring holds Capacity placements: the fifth and sixth recycled the oldest two")
		Test.ExpectEqual(tracks:Place(vector.create(0, 0.1, 0), Quat.FromEuler(0, 90, 0), vector.create(1, 0.5, 1), 0.5), 7)
		refused(function()
			tracks:Place(vector.create(0 / 0, 0, 0))
		end, "a position that is not finite is refused")
		refused(function()
			tracks:Place(vector.create(0, 0, 0), nil, vector.create(0, 1, 1))
		end, "a size below the smallest is refused")
		refused(function()
			tracks:Place(vector.create(0, 0, 0), nil, nil, 2)
		end, "an opacity above 1 is refused")
		Test.WaitTicks(64)
		Test.ExpectEqual(tracks:GetCount(), 4, "a second into their two-second Lifetime every placement is live")
		Time.PauseWorld()
		Test.WaitTicks(128)
		Test.ExpectEqual(tracks:GetCount(), 4, "the world's pause holds their ages")
		Time.ResumeWorld()
		Test.WaitTicks(100)
		Test.ExpectEqual(tracks:GetCount(), 0, "past their Lifetime on the world's clock none is live")
		Test.ExpectEqual(tracks:Place(vector.create(1, 0.1, 2)), 8, "serials go on after the refused placements")
		Test.ExpectEqual(tracks:GetCount(), 1)
		tracks:Clear()
		Test.ExpectEqual(tracks:GetCount(), 0, "Clear empties the ring")
		Test.ExpectEqual(tracks:Place(vector.create(1, 0.1, 2)), 9, "and serials go on from the last")
	end)

	Test.Case("a moving trail records points the frame phase reads and the fixed step cannot, and Clear drops them", function()
		local dust = trail("Dust")
		Test.WaitTicks(64)
		local count = dust:GetPointCount()
		Test.Expect(count > 4, `a trail moving 4 m/s records a point every 0.25 m ({count})`)
		local runner = Support.Find("Dust"):GetScript("TrailRunner") :: TrailRunner.TrailRunner
		Test.ExpectEqual(runner.FixedRefused, true, "the fixed step cannot read a trail's points")
		Test.Expect(runner.FramePoints > 0, "the frame phase reads them")
		dust:Clear()
		Test.ExpectEqual(dust:GetPointCount(), 0, "Clear drops the points")
		Test.WaitTicks(8)
		Test.Expect(dust:GetPointCount() > 0, "and the trail records again")
		local wake = trail("Wake")
		Test.WaitTicks(4)
		Test.ExpectEqual(wake:GetPointCount(), 0, "a trail that is not Emitting records none")
		wake.Emitting = true
		Test.WaitTicks(32)
		Test.Expect(wake:GetPointCount() > 2, "Time spacing records a still trail every Interval seconds")
	end)

	Test.Case("a set's placements and a trail's points hash to their committed digests in every run mode", function()
		Test.WaitTicks(2)
		local tracks = decalSet("Tracks")
		tracks:Place(vector.create(-1, 0.1, 2))
		tracks:Place(vector.create(0, 0.1, 2.5), Quat.FromEuler(0, 30, 0), vector.create(0.5, 0.25, 0.8), 0.75)
		Test.WaitTicks(DIGEST_TICKS)
		Test.ExpectEqual(Test.GetDecalSetDigest(Support.Find("Tracks")), TRACKS_DIGEST, "the placements' poses, times and serials")
		Test.ExpectEqual(Test.GetTrailDigest(Support.Find("Dust")), DUST_DIGEST, "the runner's points")
		Test.ExpectEqual(Test.GetDecalSetDigest(Support.Find("Prints")), nil, "a set never placed has no digest")
		Test.ExpectEqual(Test.GetTrailDigest(Support.Find("Camera")), nil, "an entity without a Trail has no digest")
		if Application.GetStats().RenderAvailable then
			Test.Screenshot("Decals")
		end
	end)
end)
