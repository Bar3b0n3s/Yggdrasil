--!strict
-- The recording suite of Assets/Tests/Replays/Riding.replay (Architecture §13.6 "Recording suites";
-- Docs/Decisions/0075-m55-riding-and-seating.md decision 3I): its one case only injects keys and reads the scene, so the
-- replay it records with test.run {filter: "Record.Riding", record} reproduces it without the suite. The Cartographer
-- (Assets/Scripts/Riding/Cartographer.luau) walks to the buggy and sits (E), drives it up the ramp at about 14 m/s (W held
-- and let go around it) and brakes to a stop on the plateau (S), stands at the first free exit point (E), walks to the
-- cliff's edge above the hull's circle, steps off onto the circling hull's deck as it passes below, walks in across it
-- and jumps. Re-recording is the one call Scaffold/RidingReplay.jsonl makes.

local function find(path: string): Entity
	local entity = Scene.FindByPath(path)
	assert(entity, `Riding.scene has {path}`)
	return entity :: Entity
end

local held: { [string]: boolean } = {}

local function hold(key: Key, down: boolean)
	if (held[key] == true) ~= down then
		Test.InjectKey(key, if down then "Down" else "Up")
		held[key] = down
	end
end

local function tap(key: Key)
	Test.InjectKey(key, "Down")
	Test.WaitTicks(1)
	Test.InjectKey(key, "Up")
	Test.WaitTicks(1)
end

local function flat(value: vector): vector
	return vector.create(value.x, 0, value.z)
end

-- The Helm's circle (Assets/Scripts/Riding/Helm.luau's defaults) and the cliff's edge, the plateau's east face at x 0.
local CENTRE = vector.create(7.8, 0, -30)

return Test.Suite("Record.Riding", function()
	Test.Case("walk to the buggy, drive it up the ramp, stand at the exit and board the circling hull from the cliff", function()
		local cartographer = find("/Cartographer")
		local buggy = find("/Buggy")
		local vehicle = buggy.WheeledVehicle :: WheeledVehicle
		local hull = find("/Hull")
		Test.WaitTicks(8)

		-- To the buggy's right side, and in.
		hold("A", true)
		for _ = 1, 4 * 64 do
			Test.WaitTicks(1)
			if vector.magnitude(flat(find("/Buggy/Seat").Transform.WorldPosition - cartographer.Transform.WorldPosition)) < 2 then
				break
			end
		end
		hold("A", false)
		tap("E")
		assert(cartographer.CharacterController == nil, "the cartographer sits in the buggy")

		-- Up the ramp at about 14 m/s, then the brake on the plateau until the buggy stops.
		for _ = 1, 25 * 64 do
			local along = buggy.Transform.WorldPosition.z
			local speed = vehicle:GetSpeed()
			if along < -8 then
				hold("W", false)
				hold("S", true)
				if math.abs(speed) < 0.05 then
					break
				end
			elseif speed < 13.8 then
				hold("W", true)
			elseif speed > 14.2 then
				hold("W", false)
			end
			Test.WaitTicks(1)
		end
		hold("S", false)
		tap("E")
		assert(cartographer.CharacterController ~= nil, "the cartographer stands beside the buggy")

		-- To the cliff's edge level with the circle's centre.
		for _ = 1, 15 * 64 do
			local at = cartographer.Transform.WorldPosition
			hold("D", at.x < -0.6)
			hold("W", at.z > CENTRE.z + 0.1)
			hold("S", at.z < CENTRE.z - 0.1)
			if at.x >= -0.6 and math.abs(at.z - CENTRE.z) <= 0.1 then
				break
			end
			Test.WaitTicks(1)
		end
		hold("D", false)
		hold("W", false)
		hold("S", false)
		Test.WaitTicks(4)

		-- Off the edge as the hull comes round towards the circle's west point (its angle pi), so it lands on the deck.
		for _ = 1, 10 * 64 do
			local offset = hull.Transform.WorldPosition - CENTRE
			local angle = math.atan2(-offset.z, offset.x)
			if angle > math.pi - 1.0 and angle < math.pi - 0.85 then
				break
			end
			Test.WaitTicks(1)
		end
		hold("D", true)
		local controller = cartographer.CharacterController :: CharacterController
		for _ = 1, 3 * 64 do
			Test.WaitTicks(1)
			if controller:IsGrounded() and controller:GetGroundCollider() == hull then
				break
			end
		end
		-- In across the deck, away from its outer side, then the jump.
		for _ = 1, 2 * 64 do
			local inverse = hull.Transform.WorldRotation:Inverse()
			if (inverse * (cartographer.Transform.WorldPosition - hull.Transform.WorldPosition)).x < -0.5 then
				break
			end
			Test.WaitTicks(1)
		end
		hold("D", false)
		Test.WaitTicks(32)
		tap("Space")
		Test.WaitUntil(function(): boolean
			return controller:IsGrounded()
		end, 2 * 64)
		Test.WaitTicks(32)
		Test.Expect(controller:GetRideBody() == hull, "the cartographer rides the hull")
	end, { TimeoutTicks = 4800 })
end)
