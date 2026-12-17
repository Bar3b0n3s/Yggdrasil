--!strict
-- Ropes (M70, Docs/Decisions/0094-m70-ropes.md decision 3M; Updraft's U01) in Ropes.scene (Ropes.jsonl, IdSeed 6701), in
-- every run mode: hovers at 20 and 90 m lower a 90 kg rescuer at 1 m/s to the ground and winch them back; a 60 m line
-- swings its 300 kg load under a free aircraft at the two-body pendulum's period, decaying; a 30 m line dips its bucket into
-- the lake, fills it to 700 kg and lifts it out; a cable wraps a ledge and slides over it as its aircraft passes; a capstan
-- bar holds until one side outweighs the other by e^(mu theta); a rope dragged across another stays apart and a slack coil
-- piles; a rope breaks above its BreakForce and is mended; a power line sways in the scene's wind; every Rope and
-- RopeRenderer field through the proxy, and the errors. Each case starts from a fresh load of the scene (Isolation "Case").
local function find(path: string): Entity
	local entity = Scene.FindByPath(path)
	assert(entity, `{path} is in the scene`)
	return entity
end

local function rope(path: string): Rope
	local component = find(path).Rope
	assert(component, `{path} has a Rope`)
	return component
end

local function body(path: string): RigidBody
	local component = find(path).RigidBody
	assert(component, `{path} has a RigidBody`)
	return component
end

local function position(path: string): vector
	return find(path).Transform.WorldPosition
end

-- Whether `component`'s last step touched `entity`, wrapping it when `wrap` is set; the contact's distance along the cable.
local function touches(component: Rope, entity: Entity, wrap: boolean): (boolean, number)
	for _, contact in component:GetContacts() do
		if contact.Entity == entity and (contact.Wrap or not wrap) then
			return true, contact.Distance
		end
	end
	return false, 0
end

-- FeatureTest.eproj's gravity.
local Gravity = 10

return Test.Suite("Ropes", function()
	Test.Case("hovers at 20 and 90 m lower a rescuer to the ground at 1 m/s and winch them back", function()
		local rigs = { { Hoist = "/Rescue20", Rescuer = "/Rescuer20", Height = 20 }, { Hoist = "/Rescue90", Rescuer = "/Rescuer90", Height = 90 } }
		-- The 80 m rope's first stretch rings for a few seconds.
		Test.WaitTicks(256)
		local lengths: { number } = {}
		for index, rig in rigs do
			local line = rope(rig.Hoist)
			lengths[index] = line.Length
			Test.ExpectNear(position(rig.Hoist).y, rig.Height, 0.2)
			-- The start holds the rescuer and the cable's weight; the end the rescuer's.
			Test.ExpectNear(line:GetTension(), (90 + line.MassPerMetre * line.Length) * Gravity, 0.05 * 900, `{rig.Hoist} holds its rescuer`)
			Test.ExpectNear(line:GetEndForce().y, 90 * Gravity, 0.05 * 900, `{rig.Hoist}'s rescuer hangs on its hook`)
			Test.ExpectNear(line:GetStartPosition(), position(rig.Hoist) - vector.create(0, 0.75, 0), 0.05)
			line.WinchSpeed = 1
		end
		-- Lowered: after the ramp, the winch, the hook and the rescuer all move down at 1 m/s.
		Test.WaitTicks(192)
		for _, rig in rigs do
			local line = rope(rig.Hoist)
			Test.ExpectNear(line:GetWinchSpeed(), 1, 1e-4)
			Test.ExpectNear(line:GetEndVelocity().y, -1, 0.05, `{rig.Hoist} lowers its hook at 1 m/s`)
			Test.ExpectNear(body(rig.Rescuer):GetLinearVelocity().y, -1, 0.05, `{rig.Rescuer} goes down at 1 m/s`)
		end
		Test.WaitUntil(function()
			return position("/Rescuer20").y < 0.95 and position("/Rescuer90").y < 0.95
		end, 480)
		Test.WaitTicks(16)
		for _, rig in rigs do
			local line = rope(rig.Hoist)
			Test.Expect(line:GetTension() < 300, `{rig.Hoist}'s rope slackens once its rescuer stands`)
			Test.ExpectNear(position(rig.Hoist).y, rig.Height, 0.3)
			line.WinchSpeed = -1
		end
		-- Winched back: the slack taken up, the rescuer lifted at 1 m/s to where it started.
		Test.WaitUntil(function()
			return position("/Rescuer20").y > 3 and position("/Rescuer90").y > 3
		end, 320)
		Test.WaitTicks(32)
		for _, rig in rigs do
			Test.ExpectNear(body(rig.Rescuer):GetLinearVelocity().y, 1, 0.05, `{rig.Rescuer} comes up at 1 m/s`)
			Test.ExpectNear(rope(rig.Hoist):GetTension(), (90 + 0.1 * rope(rig.Hoist).Length) * Gravity, 0.05 * 900)
		end
		Test.WaitUntil(function()
			return rope("/Rescue20").Length <= lengths[1] and rope("/Rescue90").Length <= lengths[2]
		end, 640)
		for index, rig in rigs do
			local line = rope(rig.Hoist)
			line.WinchSpeed = 0
			Test.ExpectNear(line.Length, lengths[index], 0.15)
		end
		Test.WaitTicks(64)
		for _, rig in rigs do
			Test.ExpectNear(position(rig.Rescuer).y, 8.35, 0.25, `{rig.Rescuer} is back where it started`)
			Test.ExpectNear(position(rig.Hoist).y, rig.Height, 0.2)
		end
	end, { TimeoutTicks = 1800 })

	Test.Case("a 60 m line swings its load under a free aircraft at the two-body pendulum's period, decaying", function()
		Test.WaitTicks(16)
		local hoist = find("/Swing"):GetScript("HoistController")
		local line = rope("/Swing")
		hoist.AimX += 3
		Test.WaitTicks(160)
		Test.Expect(position("/Swing").x > 42, "the aircraft drifted toward its new aim")
		hoist.Hold = false
		-- The pendulum's length: the stretched path to the hook plus the load's half height to its centre.
		local length = line:GetPathLength() + 0.3
		local expected = 2 * math.pi * math.sqrt(length * 2250 / (Gravity * (2250 + 300)))
		local simple = 2 * math.pi * math.sqrt(length / Gravity)
		-- The load's offset from the aircraft along X each tick; its upward zero crossings (interpolated) and its extremes.
		local crossings = {}
		local extremes = {}
		local last = position("/SwingLoad").x - position("/Swing").x
		local peak = 0
		local tick = 0
		local aircraftSpeed = 0
		while #crossings < 3 and tick < 3000 do
			Test.WaitTicks(1)
			tick += 1
			local offset = position("/SwingLoad").x - position("/Swing").x
			if last < 0 and offset >= 0 then
				table.insert(crossings, tick - offset / (offset - last))
			end
			if (last < 0) ~= (offset < 0) then
				if peak ~= 0 then
					table.insert(extremes, math.abs(peak))
				end
				peak = 0
			end
			if math.abs(offset) > math.abs(peak) then
				peak = offset
			end
			last = offset
			aircraftSpeed = math.max(aircraftSpeed, math.abs(line:GetStartVelocity().x))
		end
		Test.Expect(#crossings == 3, "the load swung through two full periods")
		local period = (crossings[3] - crossings[1]) / 2 / 64
		Test.ExpectNear(period, expected, 0.03 * expected, `the period {period} s against the two-body pendulum's {expected} s`)
		Test.Expect(math.abs(period - simple) > 0.04 * simple, "the free aircraft swings faster than a fixed top would")
		Test.Expect(aircraftSpeed > 0.02, "the free aircraft swings with its load")
		-- The first extreme after the release may be a part swing: the decay is measured from the second.
		Test.Expect(#extremes >= 4, "the swing's extremes were measured")
		Test.Expect(extremes[#extremes] < extremes[2], `the swing decays ({extremes[2]} m to {extremes[#extremes]} m)`)
		Test.ExpectNear(position("/Swing").y, 70, 0.3)
	end, { TimeoutTicks = 3400 })

	Test.Case("a 30 m line dips its bucket into the lake, fills it to 700 kg and lifts it out, in force throughout", function()
		Test.WaitTicks(16)
		local line = rope("/Firefighter")
		local bucket = body("/Bucket")
		Test.Expect(position("/Bucket").y - 0.425 > 3, "the bucket starts above the lake")
		line.WinchSpeed = 1
		Test.WaitTicks(112)
		line.WinchSpeed = 0
		Test.WaitTicks(128)
		Test.Expect(line:GetTension() < 300, "the empty bucket floats on the lake")
		for step = 1, 128 do
			bucket.Mass = 100 + 600 * step / 128
			Test.WaitTicks(1)
			Test.Expect(not line.Broken and line:GetTension() >= 0, "the rope stays in force while the bucket fills")
		end
		Test.ExpectNear(bucket.Mass, 700, 1e-3)
		Test.WaitTicks(64)
		line.WinchSpeed = -1
		Test.WaitUntil(function()
			return position("/Bucket").y - 0.425 > 5
		end, 640)
		line.WinchSpeed = 0
		Test.WaitTicks(128)
		Test.ExpectNear(line:GetTension(), (700 + line.MassPerMetre * line.Length) * Gravity, 0.05 * 7000, "the full bucket hangs out of the lake")
		Test.ExpectNear(position("/Firefighter").y, 35, 0.5)
	end, { TimeoutTicks = 1400 })

	Test.Case("a cable wraps the ledge and slides over it as its aircraft passes", function()
		local hoist = find("/LedgeHoist"):GetScript("HoistController")
		local line = rope("/LedgeHoist")
		local ledge = find("/Ledge")
		Test.WaitTicks(8)
		Test.Expect(not touches(line, ledge, false), "the cable hangs clear of the ledge")
		hoist.AimX -= 6
		Test.WaitUntil(function()
			return (touches(line, ledge, true))
		end, 400)
		Test.Expect(line:IsTouching(), "the cable touches")
		Test.WaitTicks(32)
		local _, before = touches(line, ledge, true)
		Test.WaitTicks(32)
		local wrapped, after = touches(line, ledge, true)
		Test.Expect(wrapped, "the cable still wraps the ledge")
		Test.Expect(math.abs(after - before) > 0.05, `the cable slides over the ledge ({before} m to {after} m from its start)`)
		local chord = vector.magnitude(line:GetEndPosition() - line:GetStartPosition())
		Test.Expect(line:GetPathLength() > chord + 0.05, "the load hangs on the wrapped path, longer than the chord")
		hoist.AimX = 117
		Test.WaitUntil(function()
			return not touches(line, ledge, false)
		end, 900)
	end, { TimeoutTicks = 1500 })

	Test.Case("the capstan bar holds the cable until one side outweighs the other by e^(mu theta), then it slips", function()
		Test.WaitTicks(256)
		local line = rope("/CapstanLeft")
		Test.Expect((touches(line, find("/Bar"), true)), "the cable lies over the bar")
		Test.Expect(position("/CapstanLeft").y < 4.8 and position("/CapstanRight").y < 4.8, "the loads hang either side")
		-- Twice the other side's weight, under e^(mu pi) = 2.70: it holds.
		body("/CapstanRight").Mass = 20
		Test.WaitTicks(32)
		local held = position("/CapstanRight").y
		Test.WaitTicks(64)
		Test.ExpectNear(position("/CapstanRight").y, held, 0.02, "the bar holds twice the weight")
		-- Four times: it slips.
		body("/CapstanRight").Mass = 40
		Test.WaitTicks(64)
		Test.Expect(position("/CapstanRight").y < held - 0.2, "the cable slips at four times the weight")
	end, { TimeoutTicks = 600 })

	Test.Case("a rope dragged across another stays apart and loads it, and a slack coil piles", function()
		local line = rope("/CrossWest")
		local hanger = rope("/CrossHigh")
		Test.WaitTicks(32)
		Test.ExpectEqual(line:GetTension(), 0, "the line hangs slack between its posts")
		local weight = body("/CrossWeight")
		for _ = 1, 192 do
			weight:AddForce(vector.create(0, 0, 400))
			Test.WaitTicks(1)
		end
		Test.Expect((touches(hanger, find("/CrossWest"), false)), "the dragged rope meets the line")
		Test.Expect(line:GetTension() > 20, "the line, pulled taut, carries the dragged rope's load into its posts")
		-- The coil: paid out to its drum's 6 m onto the ground, piled there, never through it.
		local coil = rope("/CoilPost")
		Test.WaitUntil(function()
			return coil.Length >= 6 - 1e-3
		end, 600)
		Test.WaitTicks(64)
		Test.ExpectNear(coil:GetWinchSpeed(), 0, 1e-4)
		Test.Expect((touches(coil, find("/Ground"), false)), "the coil lies on the ground")
		for _, point in coil:GetPoints() do
			Test.Expect(point.y > -0.01, "no point of the coil sinks into the ground")
		end
	end, { TimeoutTicks = 900 })

	Test.Case("a rope breaks above its BreakForce and is mended", function()
		local line = rope("/BreakBeam")
		local load = body("/BreakLoad")
		local watcher = find("/BreakBeam"):GetScript("RopeWatcher")
		Test.WaitTicks(16)
		Test.ExpectNear(line:GetTension(), (50 + line.MassPerMetre * line.Length) * Gravity, 0.05 * 500)
		Test.ExpectEqual(watcher.Breaks, 0)
		load.Mass = 100
		Test.WaitUntil(function()
			return watcher.Breaks == 1
		end, 64)
		Test.Expect(watcher.Tension > line.BreakForce, "it broke above its BreakForce")
		Test.Expect(watcher.BrokenWhenCalled and line.Broken, "Broken is set when OnRopeBreak runs")
		Test.WaitTicks(96)
		Test.Expect(position("/BreakLoad").y < 0.3, "the load fell to the ground")
		Test.ExpectEqual(line:GetTension(), 0)
		-- Mended: attached again at the path's length, never yanking the load.
		load.Mass = 50
		line.Broken = false
		Test.WaitTicks(32)
		Test.Expect(not line.Broken, "mended")
		Test.Expect(line.Length > 7, "attaching lengthened the rope to its path")
		Test.Expect(position("/BreakLoad").y < 0.3, "the load stays on the ground")
		Test.ExpectNear(line:GetEndPosition(), position("/BreakLoad") + vector.create(0, 0.25, 0), 0.05)
		Test.ExpectEqual(watcher.Breaks, 1)
	end, { TimeoutTicks = 400 })

	Test.Case("a power line sways in the scene's wind", function()
		Test.WaitTicks(256)
		local points = rope("/PowerWest"):GetPoints()
		local middle = points[(#points + 1) // 2]
		Test.Expect(middle.z > 30.05, `the gale blows the line along +Z ({middle.z})`)
		Test.Expect(middle.y < 7.5, "the line sags between its posts")
	end, { TimeoutTicks = 400 })

	Test.Case("every Rope and RopeRenderer field reads and writes through the proxy, within its range", function()
		local spare = rope("/SparePost")
		local look = find("/SparePost").RopeRenderer
		assert(look, "the spare has a RopeRenderer")
		local ground = find("/Ground")
		spare.ConnectedBody = ground
		spare.Anchor = vector.create(2, 0.5, 0)
		spare.ConnectedAnchor = vector.create(0, 0.5, 0.25)
		spare.Attached = false
		spare.MaxLength = 50
		spare.MinLength = 1
		spare.Length = 3
		spare.WinchSpeed = 0.25
		spare.WinchAcceleration = 3
		spare.WinchMaxForce = 2000
		spare.MassPerMetre = 0.2
		spare.Stiffness = 5e5
		spare.Damping = 0.2
		spare.BendStiffness = 0.1
		spare.Radius = 0.008
		spare.SegmentLength = 0.25
		spare.DragCoefficient = 1.1
		spare.Collide = false
		spare.CollideRopes = false
		spare.CollisionLayer = "Debris"
		spare.Friction = 0.4
		spare.CollideConnected = false
		spare.BreakForce = 3000
		spare.Broken = false
		spare.VelocitySteps = 8
		spare.PositionSteps = 4
		look.Material = Assets.Load("Assets/Scenes/Components/Materials/Metal.material")
		look.MinScreenWidth = 3
		look.CastShadows = false
		look.ReceiveShadows = false
		Test.ExpectEqual(spare.ConnectedBody, ground)
		Test.ExpectEqual(spare.Anchor, vector.create(2, 0.5, 0))
		Test.ExpectEqual(spare.ConnectedAnchor, vector.create(0, 0.5, 0.25))
		Test.ExpectEqual(spare.Attached, false)
		Test.ExpectEqual(spare.MaxLength, 50)
		Test.ExpectEqual(spare.MinLength, 1)
		Test.ExpectEqual(spare.Length, 3)
		Test.ExpectEqual(spare.WinchSpeed, 0.25)
		Test.ExpectEqual(spare.WinchAcceleration, 3)
		Test.ExpectEqual(spare.WinchMaxForce, 2000)
		Test.ExpectNear(spare.MassPerMetre, 0.2, 1e-6)
		Test.ExpectEqual(spare.Stiffness, 5e5)
		Test.ExpectNear(spare.Damping, 0.2, 1e-6)
		Test.ExpectNear(spare.BendStiffness, 0.1, 1e-6)
		Test.ExpectNear(spare.Radius, 0.008, 1e-6)
		Test.ExpectEqual(spare.SegmentLength, 0.25)
		Test.ExpectNear(spare.DragCoefficient, 1.1, 1e-6)
		Test.ExpectEqual(spare.Collide, false)
		Test.ExpectEqual(spare.CollideRopes, false)
		Test.ExpectEqual(spare.CollisionLayer, "Debris")
		Test.ExpectNear(spare.Friction, 0.4, 1e-6)
		Test.ExpectEqual(spare.CollideConnected, false)
		Test.ExpectEqual(spare.BreakForce, 3000)
		Test.ExpectEqual(spare.Broken, false)
		Test.ExpectEqual(spare.VelocitySteps, 8)
		Test.ExpectEqual(spare.PositionSteps, 4)
		Test.Expect(look.Material ~= nil, "the material is set")
		Test.ExpectEqual(look.MinScreenWidth, 3)
		Test.ExpectEqual(look.CastShadows, false)
		Test.ExpectEqual(look.ReceiveShadows, false)
		-- The registry's ranges hold on every write path.
		Test.Expect(not pcall(function()
			spare.Length = 0
		end), "a length under 5 cm is refused")
		Test.Expect(not pcall(function()
			spare.Radius = 1
		end), "a radius over 0.5 m is refused")
		Test.Expect(not pcall(function()
			spare.WinchSpeed = 30
		end), "a winch over 20 m/s is refused")
		Test.Expect(not pcall(function()
			look.MinScreenWidth = 9
		end), "a minimum width over 8 pixels is refused")
		Test.WaitTicks(2)
		Test.Expect(spare:GetPathLength() > 0, "the spare, mended and free, is in force")
	end)

	Test.Case("a rope that is not in force has no reading", function()
		local post = find("/SparePost")
		local spare = rope("/SparePost")
		Test.WaitTicks(1)
		Test.Expect(spare:GetPathLength() > 0, "a rope authored broken is in force, hanging free")
		post:SetActive(false)
		Test.WaitTicks(1)
		local readings: { () -> any } = {
			function() return spare:GetContacts() end,
			function() return spare:GetEndForce() end,
			function() return spare:GetEndPosition() end,
			function() return spare:GetEndVelocity() end,
			function() return spare:GetPathLength() end,
			function() return spare:GetPoints() end,
			function() return spare:GetStartForce() end,
			function() return spare:GetStartPosition() end,
			function() return spare:GetStartVelocity() end,
			function() return spare:GetTension() end,
			function() return spare:GetWinchSpeed() end,
			function() return spare:IsTouching() end,
		}
		for index, reading in readings do
			Test.Expect(not pcall(reading), `reading {index} of a disabled rope raises`)
		end
		post:SetActive(true)
		Test.WaitTicks(1)
		Test.Expect(spare:GetPathLength() > 0, "enabled again, it is in force")
	end)
end)
