--!strict
-- VolumetricFog.scene (M64; Docs/Decisions/0086-m64-volumetric-light.md decision 3K; VolumetricFog.jsonl, IdSeed 6101): a lamp
-- room whose shadowed spot shines out through its mullions, a slatted roof under a low shadowed sun and three point lamps, in
-- a Fog with height fog that Mist's VolumetricFog (High, every field off its default) lights. The volume is presentation
-- only: the suite reads and writes every field through the proxy and the Entity.VolumetricFog shortcut, checks the
-- refusals, and screenshots the scene where the run renders. Each case runs on a fresh load (Isolation "Case"); the cases
-- that end with the Quality at Low, at Medium and at Ultra (M66, Docs/Decisions/0089-m66-smooth-volumetric-light.md
-- decision 3I) put, with the scene's High, every VolumetricFogQuality value in a recorded scene (gate 1b: the golden scenes
-- never count).
local Support = require("../Api/Support")

local function Volume(): VolumetricFog
	local component = Support.Find("Mist").VolumetricFog
	assert(component, "Mist has a VolumetricFog")
	return component
end

local function Screenshot(name: string)
	if Application.GetStats().RenderAvailable then
		Test.Screenshot(name)
	end
end

return Test.Suite("VolumetricFog", function()
	Test.Case("every VolumetricFog field reads and writes through the proxy, and out-of-range values are refused", function()
		local entity = Support.Find("Mist")
		Test.Expect(entity:GetComponent("VolumetricFog") ~= nil, "GetComponent finds the VolumetricFog")
		Test.Expect(entity.Fog ~= nil, "the VolumetricFog lights its entity's Fog")
		local volume = Volume()
		Test.ExpectEqual(Support.RoundTrip(volume, "Quality", "Medium"), "High")
		Test.ExpectNear(Support.RoundTrip(volume, "MaxDistance", 250, 1e-4), 90, 1e-4)
		Test.ExpectNear(Support.RoundTrip(volume, "Scattering", 0.5, 1e-6), 0.8, 1e-6)
		Test.ExpectNear(Support.RoundTrip(volume, "Anisotropy", -0.2, 1e-6), 0.5, 1e-6)
		Test.ExpectNear(Support.RoundTrip(volume, "SunIntensity", 3, 1e-6), 1.5, 1e-6)
		Test.ExpectNear(Support.RoundTrip(volume, "LightIntensity", 0.5, 1e-6), 2, 1e-6)

		Test.Expect(not pcall(function()
			volume.MaxDistance = 5
		end), "a MaxDistance below 10 m is refused")
		Test.Expect(not pcall(function()
			volume.MaxDistance = 2000
		end), "a MaxDistance above 1,000 m is refused")
		Test.Expect(not pcall(function()
			volume.Scattering = 1.5
		end), "a Scattering above 1 is refused")
		Test.Expect(not pcall(function()
			volume.Scattering = -0.1
		end), "a negative Scattering is refused")
		Test.Expect(not pcall(function()
			volume.Anisotropy = 0.95
		end), "an Anisotropy above 0.9 is refused")
		Test.Expect(not pcall(function()
			volume.Anisotropy = -0.95
		end), "an Anisotropy below -0.9 is refused")
		Test.Expect(not pcall(function()
			volume.SunIntensity = -1
		end), "a negative SunIntensity is refused")
		Test.Expect(not pcall(function()
			volume.SunIntensity = 101
		end), "a SunIntensity above 100 is refused")
		Test.Expect(not pcall(function()
			volume.LightIntensity = 101
		end), "a LightIntensity above 100 is refused")
		Test.Expect(not pcall(function()
			volume.LightIntensity = -1
		end), "a negative LightIntensity is refused")
		Test.Expect(not pcall(function()
			(volume :: any).Quality = "Extreme"
		end), "a quality VolumetricFogQuality lacks is refused")
		Test.ExpectNear(volume.LightIntensity, 0.5, 1e-6, "a refused write leaves the field")
		Test.ExpectEqual(volume.Quality, "Medium")
		-- The case ends at Medium, so a recorded scene holds Medium (gate 1b).
		Test.WaitTicks(2)
		Screenshot("VolumetricFogMedium")
	end)

	Test.Case("the volume drops to Low, the cheapest it draws, and the beam still shows", function()
		local volume = Volume()
		Test.ExpectEqual(volume.Quality, "High", "a fresh load holds the scene's High")
		volume.Quality = "Low"
		Test.ExpectEqual(volume.Quality, "Low")
		-- The case ends at Low, so a recorded scene holds Low (gate 1b).
		Test.WaitTicks(2)
		Screenshot("VolumetricFogLow")
	end)

	Test.Case("the volume rises to Ultra, the finest columns, and the beam still shows", function()
		local volume = Volume()
		Test.ExpectEqual(volume.Quality, "High", "a fresh load holds the scene's High")
		volume.Quality = "Ultra"
		Test.ExpectEqual(volume.Quality, "Ultra")
		-- The case ends at Ultra, so a recorded scene holds Ultra (gate 1b).
		Test.WaitTicks(2)
		Screenshot("VolumetricFogUltra")
	end)

	Test.Case("the scene draws its volume at High", function()
		Test.ExpectEqual(Volume().Quality, "High")
		Test.WaitTicks(2)
		Screenshot("VolumetricFogHigh")
	end)
end)
