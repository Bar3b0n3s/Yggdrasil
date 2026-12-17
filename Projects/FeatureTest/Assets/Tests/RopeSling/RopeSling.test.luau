--!strict
-- RopeSling (M70 at the landing, Docs/Decisions/0094-m70-ropes.md decision 3M; Updraft's U01) in RopeSling.scene
-- (RopeSling.jsonl, IdSeed 6704), in every run mode: a 90 m hover lowers a stretcher with its 70 kg patient (90 kg) at
-- 1 m/s to the ground and winches it back up, the stretcher hung from the rope's ring by four straps, each a light capsule
-- body held by one of M69's PointJoints at either end (VelocitySteps 16, the ring far lighter than its load). Every tick
-- the stretcher stays within 5 degrees of level and every strap within 2 cm of its length (the ring's centre to its
-- corner of the stretcher's top face).
local function find(path: string): Entity
	local entity = Scene.FindByPath(path)
	assert(entity, `{path} is in the scene`)
	return entity
end

-- The straps' corners of the stretcher, in its own (scaled) space: the top face's corners, in the straps' order.
local Corners = {
	vector.create(-0.5, 0.5, -0.5),
	vector.create(0.5, 0.5, -0.5),
	vector.create(-0.5, 0.5, 0.5),
	vector.create(0.5, 0.5, 0.5),
}
-- A strap's length (the scaffold's: from its corner to the ring's centre), FeatureTest.eproj's gravity and the sling's
-- mass (the stretcher's 90 kg, the straps' 4 and the ring's 5).
local StrapLength = 1.520691
local Gravity = 10
local SlingMass = 99
local Level = math.cos(math.rad(5))

return Test.Suite("RopeSling", function()
	Test.Case("a 90 m hover lowers a slung stretcher at 1 m/s and winches it back, level on whole straps", function()
		local hover = find("/Hover")
		local line = hover.Rope
		assert(line, "/Hover has a Rope")
		local stretcher = find("/Sling/Stretcher")
		local body = stretcher.RigidBody
		assert(body, "/Sling/Stretcher has a RigidBody")
		local ring = find("/Sling/Ring")
		-- The least cosine of the stretcher's tilt and the largest error of a strap's span seen, every tick from here.
		local least = 1
		local worst = 0
		local function watch(): boolean
			local transform = stretcher.Transform
			least = math.min(least, transform:Up().y)
			for _, corner in Corners do
				local span = vector.magnitude(transform:TransformPoint(corner) - ring.Transform.WorldPosition)
				worst = math.max(worst, math.abs(span - StrapLength))
			end
			return false
		end
		local function follow(ticks: number)
			for _ = 1, ticks do
				Test.WaitTicks(1)
				watch()
			end
		end
		watch()
		-- The 80 m rope's first stretch rings for a few seconds.
		follow(256)
		local length = line.Length
		Test.ExpectNear(hover.Transform.WorldPosition.y, 90, 0.2)
		Test.ExpectNear(line:GetTension(), (SlingMass + line.MassPerMetre * line.Length) * Gravity, 0.05 * SlingMass * Gravity,
			"the hover holds the sling and the cable")
		Test.ExpectNear(line:GetEndForce().y, SlingMass * Gravity, 0.05 * SlingMass * Gravity, "the sling hangs on the ring")
		line.WinchSpeed = 1
		-- Lowered: after the ramp, the stretcher comes down at 1 m/s.
		follow(192)
		Test.ExpectNear(line:GetWinchSpeed(), 1, 1e-4)
		Test.ExpectNear(body:GetLinearVelocity().y, -1, 0.05, "the stretcher goes down at 1 m/s")
		Test.WaitUntil(function()
			watch()
			return stretcher.Transform.WorldPosition.y < 0.2
		end, 480)
		follow(16)
		Test.Expect(line:GetTension() < 300, "the rope slackens once the stretcher rests on the ground")
		line.WinchSpeed = -1
		-- Winched back: the slack taken up, the stretcher lifted at 1 m/s to where it started.
		Test.WaitUntil(function()
			watch()
			return stretcher.Transform.WorldPosition.y > 3
		end, 400)
		follow(32)
		Test.ExpectNear(body:GetLinearVelocity().y, 1, 0.05, "the stretcher comes up at 1 m/s")
		Test.WaitUntil(function()
			watch()
			return line.Length <= length
		end, 640)
		line.WinchSpeed = 0
		Test.ExpectNear(line.Length, length, 0.15)
		follow(64)
		Test.ExpectNear(stretcher.Transform.WorldPosition.y, 7.99, 0.25, "the stretcher is back where it started")
		Test.ExpectNear(hover.Transform.WorldPosition.y, 90, 0.2)
		Test.Expect(least >= Level, `the stretcher stays within 5 degrees of level (its up's height {least})`)
		Test.Expect(worst <= 0.02, `every strap stays within 2 cm of its length (worst {worst} m)`)
	end, { TimeoutTicks = 2400 })
end)
