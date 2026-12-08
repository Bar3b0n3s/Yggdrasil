--!strict
-- Weather.scene (M61; Docs/Decisions/0082-m61-weather.md decision 3K; Weather.jsonl, IdSeed 5801): a roofed gallery on a
-- holed Terrain beside an Ocean, under snow (Storm's Weather, every field off its default) and a Wind (Gale), and emitters
-- whose ParticleWorlds meet the world on the CPU: GroundDrop and HoleDrop, bursts falling on the terrain and through its hole
-- onto the plane 3 m below it; Bouncer, whose particles bounce on the terrain and sub-emit into Splash at each contact; and
-- Spray, carried by the wind over the sea and killed at the water. Every run mode pins each emitter's Test.GetParticleDigest
-- after DIGEST_TICKS ticks against digests committed from the Editor run (the collisions, bounces, sub-emits and wind are the
-- same bits in every configuration), counts the bursts through and beside the hole, and reads and writes every field of the
-- Weather, the ParticleWorld and the looks' lighting through the proxies. Each case runs on a fresh load (Isolation "Case");
-- the cases that end with the Weather's Precipitation at Rain and at None put, with the scene's Snow, every
-- WeatherPrecipitation value in a recorded scene (gate 1b: the golden scenes never count).
local Support = require("../Api/Support")

-- Test.GetParticleDigest after DIGEST_TICKS ticks of a fresh scene, committed from the Editor run.
local DIGEST_TICKS = 96
local GROUND_DROP_DIGEST = "e036492c53e603a2"
local HOLE_DROP_DIGEST = "8eac0ea67901ea54"
local BOUNCER_DIGEST = "e1c03a39f03aafb2"
local SPLASH_DIGEST = "3df4f6a71ade04d9"
local SPRAY_DIGEST = "a7574a6e54fddce6"

-- GroundDrop's and HoleDrop's bursts: BURST particles released at rest 2 m above the terrain at their first step, falling
-- under gravity, reach the terrain's height after about 41 ticks and the plane 3 m below it after about 64.
local BURST = 8

local function Emitter(name: string): ParticleEmitter
	local component = Support.Find(name).ParticleEmitter
	assert(component, `{name} has a ParticleEmitter`)
	return component
end

local function World(name: string): ParticleWorld
	local component = Support.Find(name).ParticleWorld
	assert(component, `{name} has a ParticleWorld`)
	return component
end

local function Look(name: string): ParticleLook
	local component = Support.Find(name).ParticleLook
	assert(component, `{name} has a ParticleLook`)
	return component
end

local function Storm(): Weather
	local component = Support.Find("Storm").Weather
	assert(component, "Storm has a Weather")
	return component
end

local function Screenshot(name: string)
	if Application.GetStats().RenderAvailable then
		Test.Screenshot(name)
	end
end

return Test.Suite("Weather", function()
	Test.Case("each ParticleWorld emitter's particles hash to their committed digests in every run mode", function()
		Test.WaitTicks(DIGEST_TICKS)
		Test.ExpectEqual(Test.GetParticleDigest(Support.Find("GroundDrop")), GROUND_DROP_DIGEST, "the burst killed on the terrain")
		Test.ExpectEqual(Test.GetParticleDigest(Support.Find("HoleDrop")), HOLE_DROP_DIGEST, "the burst killed at the plane below the hole")
		Test.ExpectEqual(Test.GetParticleDigest(Support.Find("Bouncer")), BOUNCER_DIGEST, "the particles bouncing on the terrain")
		Test.ExpectEqual(Test.GetParticleDigest(Support.Find("Splash")), SPLASH_DIGEST, "the splashes the bounces sub-emitted")
		Test.ExpectEqual(Test.GetParticleDigest(Support.Find("Spray")), SPRAY_DIGEST, "the spray the wind carries onto the sea")
		Test.Expect(Emitter("Bouncer"):GetParticleCount() > 0, "the bouncing particles live on")
		Test.Expect(Emitter("Splash"):GetParticleCount() > 0, "the bounces sub-emit splashes")
		Test.Expect(Emitter("Spray"):GetParticleCount() > 0, "the spray flies")
		Screenshot("Weather")
	end)

	Test.Case("a burst falls through the terrain's hole onto the plane below it, and one beside the hole dies on the ground", function()
		Test.WaitTicks(30)
		Test.ExpectEqual(Emitter("GroundDrop"):GetParticleCount(), BURST, "the burst beside the hole falls")
		Test.ExpectEqual(Emitter("HoleDrop"):GetParticleCount(), BURST, "the burst over the hole falls")
		Test.WaitTicks(22)
		Test.ExpectEqual(Emitter("GroundDrop"):GetParticleCount(), 0, "the burst beside the hole died on the terrain")
		Test.ExpectEqual(Emitter("HoleDrop"):GetParticleCount(), BURST, "the burst over the hole fell through it")
		Test.WaitTicks(28)
		Test.ExpectEqual(Emitter("HoleDrop"):GetParticleCount(), 0, "and died at the plane 3 m below the terrain")
	end)

	Test.Case("contacts sub-emit into the SubEmitter, and nothing without one", function()
		local bouncer = World("Bouncer")
		Test.ExpectEqual(bouncer.SubEmitter, Support.Find("Splash"), "the authored sub-emitter")
		bouncer.SubEmitter = nil
		Test.WaitTicks(DIGEST_TICKS)
		Test.Expect(Emitter("Bouncer"):GetParticleCount() > 0, "the particles still bounce")
		Test.ExpectEqual(Emitter("Splash"):GetParticleCount(), 0, "Splash, which emits nothing itself, stays empty")
	end)

	Test.Case("every Weather field reads and writes through the proxy, and out-of-range values are refused", function()
		local entity = Support.Find("Storm")
		Test.Expect(entity:GetComponent("Weather") ~= nil, "GetComponent finds the Weather")
		local weather = Storm()
		Test.ExpectEqual(Support.RoundTrip(weather, "Precipitation", "Rain"), "Snow")
		Test.ExpectNear(Support.RoundTrip(weather, "Rate", 0.8, 1e-6), 0.3, 1e-6)
		Test.ExpectNear(Support.RoundTrip(weather, "Area", 40, 1e-6), 20, 1e-6)
		Test.ExpectNear(Support.RoundTrip(weather, "FallSpeed", 11, 1e-6), 1.2, 1e-6)
		Test.ExpectNear(Support.RoundTrip(weather, "DropLength", 0.6, 1e-6), 0.3, 1e-6)
		Test.ExpectNear(Support.RoundTrip(weather, "DropWidth", 0.012, 1e-6), 0.02, 1e-6)
		local snowColor = weather.Color
		Support.ExpectColorNear(snowColor, Color.New(0.9, 0.92, 1, 0.6), 1e-6, "the snow's colour")
		weather.Color = Color.New(0.7, 0.75, 0.8, 0.3)
		Support.ExpectColorNear(weather.Color, Color.New(0.7, 0.75, 0.8, 0.3), 1e-6, "Color reads back what was written")
		Test.ExpectEqual(Support.RoundTrip(weather, "Splashes", true), false)
		Test.ExpectNear(Support.RoundTrip(weather, "SplashSize", 0.3, 1e-6), 0.2, 1e-6)
		Test.ExpectNear(Support.RoundTrip(weather, "Wetness", 0.9, 1e-6), 0.4, 1e-6)
		Test.ExpectEqual(Support.RoundTrip(weather, "Seed", 12345), 7)

		Test.Expect(not pcall(function()
			weather.Rate = 1.5
		end), "a Rate above 1 is refused")
		Test.Expect(not pcall(function()
			weather.Area = 2
		end), "an Area below 5 m is refused")
		Test.Expect(not pcall(function()
			weather.FallSpeed = 0
		end), "a FallSpeed below 0.1 m/s is refused")
		Test.Expect(not pcall(function()
			weather.DropWidth = 0.5
		end), "a DropWidth above 0.1 m is refused")
		Test.Expect(not pcall(function()
			weather.Wetness = -0.1
		end), "a negative Wetness is refused")
		Test.Expect(not pcall(function()
			(weather :: any).Precipitation = "Hail"
		end), "a precipitation WeatherPrecipitation lacks is refused")
		Test.ExpectNear(weather.Wetness, 0.9, 1e-6, "a refused write leaves the field")
		-- The case ends in rain, so a recorded scene holds Rain (gate 1b).
		Test.ExpectEqual(weather.Precipitation, "Rain")
		Test.WaitTicks(4)
		Screenshot("WeatherRain")
	end)

	Test.Case("the storm passes: no precipitation falls, and the ground stays wet", function()
		local weather = Storm()
		weather.Precipitation = "None"
		Test.ExpectEqual(weather.Precipitation, "None")
		Test.ExpectNear(weather.Wetness, 0.4, 1e-6, "the wetness is the Weather's own")
		-- The case ends without precipitation, so a recorded scene holds None (gate 1b).
		Test.WaitTicks(4)
		Screenshot("WeatherAfterTheStorm")
	end)

	Test.Case("every ParticleWorld field reads and writes through the proxy, and out-of-range values are refused", function()
		local entity = Support.Find("Bouncer")
		Test.Expect(entity:GetComponent("ParticleWorld") ~= nil, "GetComponent finds the ParticleWorld")
		local world = World("Bouncer")
		Test.ExpectEqual(Support.RoundTrip(world, "CollideTerrain", false), true)
		Test.ExpectEqual(Support.RoundTrip(world, "CollideWater", false), true)
		Test.ExpectEqual(Support.RoundTrip(world, "CollidePlane", true), false)
		Test.ExpectNear(Support.RoundTrip(world, "PlaneHeight", -2.5, 1e-6), 0, 1e-6)
		Test.ExpectEqual(Support.RoundTrip(world, "Response", "Kill"), "Bounce")
		Test.ExpectNear(Support.RoundTrip(world, "Bounce", 0.9, 1e-6), 0.6, 1e-6)
		Test.ExpectNear(Support.RoundTrip(world, "Friction", 0.1, 1e-6), 0.4, 1e-6)
		Test.ExpectEqual(Support.RoundTrip(world, "SubEmitter", Support.Find("Spray")), Support.Find("Splash"))
		Test.ExpectEqual(Support.RoundTrip(world, "SubEmitCount", 12), 6)
		Test.ExpectNear(Support.RoundTrip(world, "WindInfluence", 3, 1e-6), 0, 1e-6)
		Test.ExpectNear(World("Spray").WindInfluence, 2, 1e-6, "the spray follows the wind")

		Test.Expect(not pcall(function()
			world.Bounce = 1.5
		end), "a Bounce above 1 is refused")
		Test.Expect(not pcall(function()
			world.Friction = -0.1
		end), "a negative Friction is refused")
		Test.Expect(not pcall(function()
			world.SubEmitCount = 0
		end), "a SubEmitCount below 1 is refused")
		Test.Expect(not pcall(function()
			world.SubEmitCount = 65
		end), "a SubEmitCount above 64 is refused")
		Test.Expect(not pcall(function()
			world.WindInfluence = 11
		end), "a WindInfluence above 10 per second is refused")
		Test.Expect(not pcall(function()
			(world :: any).Response = "Stick"
		end), "a response ParticleCollisionResponse lacks is refused")
		Test.ExpectEqual(world.SubEmitCount, 12, "a refused write leaves the field")
	end)

	Test.Case("the looks' Lighting and Anisotropy read and write through the proxy", function()
		local spray = Look("Spray")
		Test.ExpectEqual(spray.Lighting, "Lit", "the spray takes the view's lights")
		Test.ExpectNear(spray.Anisotropy, 0.6, 1e-6, "and scatters them toward the eye")
		Test.ExpectEqual(Look("Splash").Lighting, "Lit", "the splashes take the view's lights")
		Test.ExpectNear(Look("Splash").Anisotropy, -0.3, 1e-6, "and scatter them back toward the light")
		local bouncer = Look("Bouncer")
		Test.ExpectEqual(Support.RoundTrip(bouncer, "Lighting", "Lit"), "Unlit")
		Test.ExpectNear(Support.RoundTrip(bouncer, "Anisotropy", -0.5, 1e-6), 0.2, 1e-6)
		Test.Expect(not pcall(function()
			bouncer.Anisotropy = 0.95
		end), "an Anisotropy beyond 0.9 is refused")
		Test.Expect(not pcall(function()
			(bouncer :: any).Lighting = "Glow"
		end), "a lighting ParticleLighting lacks is refused")
		Test.ExpectNear(bouncer.Anisotropy, -0.5, 1e-6, "a refused write leaves the field")
	end)
end)
