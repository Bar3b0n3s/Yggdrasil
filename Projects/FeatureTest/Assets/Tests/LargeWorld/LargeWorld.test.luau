--!strict
-- Camera-relative rendering in every run mode (M68; Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3O;
-- LargeWorld.jsonl, IdSeed 6501). LargeWorld.scene holds Golden: LargeWorld's cockpit rig 21.2 km out: the Aircraft
-- (LargeWorldPilot.luau) flies 31.25 m/s along -Z with its children, the cockpit Eye (the primary camera) and the red Panel
-- 0.7 m before it, beside its cabin, a hangar wall, a crate, a lamp's spot shadow, a decal, a skinned crew member and a low
-- sun with cascades; and the Beacon, a world-space fountain at the map's corner (24,576 m on X and Z, 34.75 km out).
-- Each case starts the world afresh (Isolation "Case"). A flight case teleports the aircraft to one of the test places and
-- reads where the panel draws over FRAMES frames of its flight (Test.GetProjectedPosition: scene pixels, projected in the
-- snapshot's render space as the vertex shader projects it): it moves under MAX_STEP pixels a frame, as at home, where
-- before M68 the float step of the panel's and the eye's world positions (2 mm at 21.2 km) moved it by about a pixel. Then
-- the aircraft stops, and the extraction places the panel and the eye (Test.GetExtractedPosition: the snapshot's render
-- origin plus their render-space positions) within one float step of their Transform.RenderPosition. The Beacon's case
-- reads its particles' digest (Test.GetParticleDigest), committed from the Editor run: they step relative to their anchor
-- at the corner, so the Release and Dist runs prove the same steps there in every configuration.
local Support = require("../Api/Support")

-- The test places of decision 3O: home, the brief's two (11.2 and 21.2 km out), the map's corner (34.75 km) and 100 km.
local PLACES: { { Name: string, Position: vector } } = {
	{ Name = "home", Position = vector.create(0, 0, 0) },
	{ Name = "11.2 km", Position = vector.create(7900, 0, 7900) },
	{ Name = "21.2 km", Position = vector.create(15000, 0, 15000) },
	{ Name = "34.75 km", Position = vector.create(24576, 0, 24576) },
	{ Name = "100 km", Position = vector.create(100000, 0, 0) },
}
-- The aircraft's height over a place; the ticks after a teleport before the first read (the render origin's snap and the
-- interpolation's reset); the frames of flight measured; the largest motion of the panel in a frame, in scene pixels; and
-- the panel's view depth before the eye, in metres.
local HEIGHT = 0.75
local SETTLE_TICKS = 2
local FRAMES = 30
local MAX_STEP = 0.02
local PANEL_DEPTH = 0.7
-- Test.GetParticleDigest of the Beacon after DIGEST_TICKS ticks of a fresh scene, committed from the Editor run.
local DIGEST_TICKS = 64
local BEACON_DIGEST = "eee75538eaeb9c5c"

-- One float step (a unit in the last place of a 32-bit float) at the largest coordinate of a position.
local function FloatStep(position: vector): number
	local largest = math.max(math.abs(position.x), math.abs(position.y), math.abs(position.z))
	local _, exponent = math.frexp(largest)
	return math.ldexp(1, exponent - 24)
end

local function ExpectExtractedAsRendered(entity: Entity, label: string, place: string)
	local extracted = Test.GetExtractedPosition(entity)
	Test.Expect(extracted ~= nil, `the {label} is in the snapshot at {place}`)
	if extracted then
		local rendered = entity.Transform.RenderPosition
		Test.ExpectNear(extracted, rendered, FloatStep(rendered), `the {label}'s extracted position at {place}`)
	end
end

return Test.Suite("LargeWorld", function()
	for _, place in PLACES do
		Test.Case(`the cockpit panel moves under 0.02 px a frame in flight at {place.Name}`, function()
			local aircraft = Support.Find("Aircraft")
			local panel = Support.Find("Panel")
			aircraft.Transform:Teleport(place.Position + vector.create(0, HEIGHT, 0))
			Test.WaitTicks(SETTLE_TICKS)
			local previous = Test.GetProjectedPosition(panel)
			Test.Expect(previous ~= nil, `the panel is drawn at {place.Name}`)
			local worst = 0
			for _ = 1, FRAMES do
				Test.WaitTicks(1)
				local projected = Test.GetProjectedPosition(panel)
				Test.Expect(projected ~= nil, `the panel stays drawn at {place.Name}`)
				if previous and projected then
					worst = math.max(worst, vector.magnitude(vector.create(projected.x - previous.x, projected.y - previous.y, 0)))
					Test.ExpectNear(projected.z, PANEL_DEPTH, 1e-3, "the panel lies 0.7 m before the eye")
				end
				previous = projected
			end
			Test.Expect(worst < MAX_STEP, `the panel moved {worst} px in a frame at {place.Name}`)
			Test.Expect(aircraft.Transform.WorldPosition.z < place.Position.z - 10, "the aircraft flew on along -Z")
			local pilot = aircraft:GetScript() :: any
			pilot.Speed = 0
			Test.WaitTicks(SETTLE_TICKS)
			ExpectExtractedAsRendered(panel, "panel", place.Name)
			ExpectExtractedAsRendered(Support.Find("Eye"), "eye", place.Name)
		end)
	end

	Test.Case("the corner's world-space fountain steps its particles as committed", function()
		Test.WaitTicks(DIGEST_TICKS)
		local beacon = Support.Find("Beacon")
		Test.ExpectEqual(Test.GetParticleDigest(beacon), BEACON_DIGEST, "the fountain at the map's corner")
		local emitter = beacon.ParticleEmitter
		assert(emitter, "the Beacon has a ParticleEmitter")
		Test.Expect(emitter:GetParticleCount() > 0, "the fountain emits at its rate")
	end)
end)
