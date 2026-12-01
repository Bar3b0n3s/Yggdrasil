--!strict
-- Riding a moving ground and the seating recipe in every run mode (M55; Docs/Decisions/0075-m55-riding-and-seating.md
-- decision 3I; Riding.jsonl, IdSeed 5201; Skerries' brief S13). Riding.scene holds a calm Ocean, the Sea, with a swell
-- to switch on (WaveScale); a 400 kg buoyant Hull that its Helm sails round a 10 m circle at 5 m/s off the plateau's cliff,
-- with a Rider, a Walker and a Jumper on its deck; a Kinematic Turntable with its Spinner; a 650 kg Buggy with a Seat, three
-- exit points (ExitLeft, ExitRight, ExitBack) and a trigger at each door, on the flat 85 m before an 18 degree Ramp up
-- to the Plateau, where Crates line the left of its road; the Cartographer beside the buggy; a loose 60 kg Raft afloat off the
-- beach, with its Boarder ashore, and a 5 kg floating Barrel with its Pusher. Every character has RideGround and the
-- Character layer, which does not collide with itself. Each case starts the scene afresh (Isolation "Case").
local Support = require("../Api/Support")
local Seating = require("../../Scripts/Riding/Seating")

-- The fixed steps in a second of world time (64 in FeatureTest).
local function TicksPerSecond(): number
	return math.round(1 / Time.GetFixedDeltaTime())
end

local function Controller(name: string): CharacterController
	local controller = Support.Find(name).CharacterController
	if controller == nil then
		error(name .. " has no CharacterController", 2)
	end
	return controller :: CharacterController
end

-- Where `entity` stands in `frame`'s own axes (unscaled) and which way it faces there (its -Z).
local function InFrame(frame: Entity, entity: Entity): (vector, vector)
	local inverse = frame.Transform.WorldRotation:Inverse()
	local place = inverse * (entity.Transform.WorldPosition - frame.Transform.WorldPosition)
	local facing = inverse * (entity.Transform.WorldRotation * vector.create(0, 0, -1))
	return place, facing
end

local function Flat(value: vector): vector
	return vector.create(value.x, 0, value.z)
end

-- The Helm's circle (Assets/Scripts/Riding/Helm.luau's defaults).
local CIRCLE_CENTRE = vector.create(7.8, 0, -30)
local CIRCLE_RADIUS = 5

return Test.Suite("Riding", function()
	Test.Case("a rider stays within 5 cm of its place on the circling hull's deck and faces the same way relative to it over 10 s", function()
		local hull = Support.Find("Hull")
		local rider = Support.Find("Rider")
		local controller = Controller("Rider")
		Test.WaitTicks(16)
		Test.Expect(controller:IsGrounded() and controller:GetRideBody() == hull, "the rider stands on the hull and rides it")
		local place, facing = InFrame(hull, rider)
		local farthest: number, turned: number, offCourse: number, unridden: number = 0, 1, 0, 0
		local slowest: number, fastest: number = math.huge, 0
		local heading = hull.Transform:Forward()
		local swept = 0
		for _ = 1, 10 * TicksPerSecond() do
			Test.WaitTicks(1)
			local now, faces = InFrame(hull, rider)
			farthest = math.max(farthest, vector.magnitude(now - place))
			turned = math.min(turned, vector.dot(faces, facing))
			if controller:GetRideBody() ~= hull then
				unridden += 1
			end
			offCourse = math.max(offCourse, math.abs(vector.magnitude(Flat(hull.Transform.WorldPosition - CIRCLE_CENTRE)) - CIRCLE_RADIUS))
			local speed = vector.magnitude(Flat((hull.RigidBody :: RigidBody):GetLinearVelocity()))
			slowest = math.min(slowest, speed)
			fastest = math.max(fastest, speed)
			local bow = hull.Transform:Forward()
			swept += math.acos(math.clamp(vector.dot(vector.normalize(Flat(bow)), vector.normalize(Flat(heading))), -1, 1))
			heading = bow
		end
		-- The hull sailed its circle: on it within 20 cm, at 5 m/s, through ten radians (1 rad/s).
		Test.Expect(offCourse < 0.2, `the hull keeps to its 10 m circle (at most {offCourse} m off)`)
		Test.Expect(slowest > 4.75 and fastest < 5.25, `the hull sails at 5 m/s ({slowest} to {fastest})`)
		Test.Expect(swept > 9.5, `the hull turned through {swept} radians`)
		Test.ExpectEqual(unridden, 0, "the rider rode the hull in every step")
		Test.Expect(farthest < 0.05, `the rider stays within 5 cm of its deck place (at most {farthest} m off)`)
		Test.Expect(turned > 0.9999, `the rider faces the same way relative to the hull (cosine {turned})`)
	end, { TimeoutTicks = 800 })

	Test.Case("a walker crosses the deck pitching on the swell, never more than 3 cm into it and never off it", function()
		local sea = Support.Find("Sea").Water :: Water
		sea.WaveScale = 1
		local hull = Support.Find("Hull")
		local walker = Support.Find("Walker")
		local controller = Controller("Walker")
		Test.WaitTicks(2 * TicksPerSecond())
		Test.Expect(controller:GetRideBody() == hull, "the walker rides the hull")
		local deepest: number, unridden: number, crossings: number, direction: number = -math.huge, 0, 0, 1
		local lowPitch: number, highPitch: number = math.huge, -math.huge
		for _ = 1, 6 * TicksPerSecond() do
			local place = InFrame(hull, walker)
			if direction > 0 and place.x > 1 or direction < 0 and place.x < -1 then
				direction = -direction
				crossings += 1
			end
			local across = hull.Transform:TransformDirection(vector.create(direction, 0, 0))
			controller:Move(vector.normalize(Flat(across)) * 1.5)
			Test.WaitTicks(1)
			if not controller:IsGrounded() or controller:GetRideBody() ~= hull then
				unridden += 1
			end
			-- How far the walker's base lies below the deck's top face (the hull is 0.5 m tall).
			local top = hull.Transform:TransformPoint(vector.create(0, 0.25, 0))
			local up = hull.Transform:TransformDirection(vector.create(0, 1, 0))
			deepest = math.max(deepest, -vector.dot(walker.Transform.WorldPosition - top, up))
			local pitch = math.deg(math.asin(math.clamp(hull.Transform:Forward().y, -1, 1)))
			lowPitch = math.min(lowPitch, pitch)
			highPitch = math.max(highPitch, pitch)
		end
		Test.Expect(highPitch - lowPitch > 2, `the deck pitches on the swell ({lowPitch} to {highPitch} degrees)`)
		Test.Expect(crossings >= 2, `the walker crossed the deck and back ({crossings} turns)`)
		Test.ExpectEqual(unridden, 0, "the walker stood on the deck and rode it in every step")
		Test.Expect(deepest < 0.03, `never more than 3 cm into the deck ({deepest} m)`)
	end, { TimeoutTicks = 640 })

	Test.Case("a jump from the circling deck keeps the deck's velocity in the air and lands back on it", function()
		local hull = Support.Find("Hull")
		local jumper = Support.Find("Jumper")
		local controller = Controller("Jumper")
		Test.WaitTicks(16)
		Test.Expect(controller:GetRideBody() == hull, "the jumper rides the hull")
		controller:Move(vector.create(0, 3, 0))
		Test.WaitTicks(8)
		Test.Expect(not controller:IsGrounded(), "it is in the air")
		local carried = vector.magnitude(Flat(controller:GetVelocity()))
		Test.Expect(carried > 4, `in the air it keeps the deck's velocity ({carried} m/s)`)
		Test.WaitUntil(function(): boolean
			return controller:IsGrounded()
		end, 2 * TicksPerSecond())
		Test.WaitTicks(2)
		Test.ExpectEqual(controller:GetGroundCollider(), hull, "it lands on the deck")
		Test.ExpectEqual(controller:GetRideBody(), hull, "and rides it again")
		local place = InFrame(hull, jumper)
		Test.Expect(math.abs(place.x) < 1.5 and math.abs(place.z) < 3, `on the deck ({place})`)
	end)

	Test.Case("a rider turns with the Kinematic turntable, and GetRideBody names what each character rides", function()
		local turntable = Support.Find("Turntable")
		local spinner = Support.Find("Spinner")
		local controller = Controller("Spinner")
		Test.WaitTicks(16)
		local place, facing = InFrame(turntable, spinner)
		local start = spinner.Transform:Forward()
		local farthest: number, turned: number = 0, 1
		for _ = 1, 2 * TicksPerSecond() do
			Test.WaitTicks(1)
			local now, faces = InFrame(turntable, spinner)
			farthest = math.max(farthest, vector.magnitude(now - place))
			turned = math.min(turned, vector.dot(faces, facing))
		end
		Test.Expect(farthest < 0.01, `the spinner keeps its place on the turntable (at most {farthest} m off)`)
		Test.Expect(turned > 0.9999, `and turns with it (cosine {turned})`)
		-- Two seconds at 0.5 rad/s: a turn of one radian.
		Test.ExpectNear(vector.dot(spinner.Transform:Forward(), start), math.cos(1), 0.01, "the spinner turned with the table")
		Test.ExpectEqual(controller:GetRideBody(), turntable)
		Test.ExpectEqual(Controller("Rider"):GetRideBody(), Support.Find("Hull"))
		Test.ExpectEqual(Controller("Boarder"):GetRideBody(), nil, "static ground is never ridden")
		Test.ExpectEqual(Controller("Cartographer"):GetRideBody(), nil)
	end)

	Test.Case("the seat recipe carries the cartographer up the 18 degree ramp at 14 m/s within 5 cm of the seat, facing the nose, and stands it at the first free exit point", function()
		local buggy = Support.Find("Buggy")
		local vehicle = buggy.WheeledVehicle :: WheeledVehicle
		local cartographer = Support.Find("Cartographer")
		local seat = Scene.FindByPath("/Buggy/Seat") :: Entity
		Test.WaitTicks(8)
		local kept = Seating.Sit(cartographer, seat)
		Test.WaitTicks(1)
		Test.ExpectEqual(cartographer.CharacterController, nil, "seated, it has no controller")
		Test.Expect(Scene.FindByPath("/Buggy/Seat/Cartographer") == cartographer, "seated, it is the seat's child")
		-- A cruise control at 14 m/s up the ramp (from z 5 to -3.3), braking to a stop on the plateau beyond it.
		local fastest: number, farthest: number, facing: number, stopped: boolean = 0, 0, 1, false
		for _ = 1, 25 * TicksPerSecond() do
			local along = buggy.Transform.WorldPosition.z
			local speed = vehicle:GetSpeed()
			local target = if along < -8 then 0 else 14
			vehicle.Throttle = math.clamp((target - speed) * 2, 0, 1)
			vehicle.Brake = math.clamp((speed - target) * 2, 0, 1)
			Test.WaitTicks(1)
			farthest = math.max(farthest, vector.magnitude(cartographer.Transform.WorldPosition - seat.Transform.WorldPosition))
			facing = math.min(facing, vector.dot(cartographer.Transform:Forward(), seat.Transform:Forward()))
			local at = seat.Transform.WorldPosition.z
			if at < 5 and at > -3.3 then
				fastest = math.max(fastest, vehicle:GetSpeed())
			end
			if along < -8 and math.abs(vehicle:GetSpeed()) < 0.05 then
				stopped = true
				break
			end
		end
		Test.Expect(stopped, "the buggy stops on the plateau")
		Test.Expect(fastest > 13, `the buggy climbs the ramp at 14 m/s ({fastest})`)
		Test.Expect(farthest < 0.05, `the cartographer stays within 5 cm of the seat ({farthest} m)`)
		Test.Expect(facing > 0.999, `facing the nose (cosine {facing})`)
		-- The left exit's room holds the crates; the right one's only the door's trigger.
		local left = Scene.FindByPath("/Buggy/ExitLeft") :: Entity
		local right = Scene.FindByPath("/Buggy/ExitRight") :: Entity
		local back = Scene.FindByPath("/Buggy/ExitBack") :: Entity
		local function room(exit: Entity): { Entity }
			local at = exit.Transform.WorldPosition
			return Physics.OverlapCapsule(vector.create(at.x, 2.95, at.z), kept.Height, kept.Radius)
		end
		Test.Expect(table.find(room(left), Support.Find("Crates")) ~= nil, "the crates block the left exit")
		Test.Expect(table.find(room(right), Scene.FindByPath("/Buggy/DoorRight") :: Entity) ~= nil, "the door's trigger is at the right exit")
		local nose = seat.Transform:Forward()
		Test.Expect(Seating.Stand(cartographer, { left, right, back }, kept, 0.05), "a free exit point is found")
		Test.WaitTicks(8)
		Test.Expect(Scene.FindByPath("/Cartographer") == cartographer, "standing, it is back at the scene's root")
		local controller = Controller("Cartographer")
		Test.Expect(controller:IsGrounded(), "it stands on the plateau")
		Test.ExpectEqual(controller.Height, Support.F32(1.7), "its kept height")
		Test.Expect(controller.RideGround, "its kept RideGround")
		local stood = cartographer.Transform.WorldPosition
		local exit = right.Transform.WorldPosition
		Test.Expect(vector.magnitude(Flat(stood - exit)) < 0.05, "at the right exit, the first free one")
		Test.Expect(cartographer.Transform:Up().y > 0.9999, "upright")
		Test.Expect(vector.dot(cartographer.Transform:Forward(), vector.normalize(Flat(nose))) > 0.999, "facing the nose's heading")
	end, { TimeoutTicks = 1700 })

	Test.Case("a character steps from the beach onto the loose raft the water holds, walks across it and rides it", function()
		local raft = Support.Find("Raft")
		local boarder = Support.Find("Boarder")
		local controller = Controller("Boarder")
		Test.WaitTicks(32)
		local stoodOn = false
		for _ = 1, 3 * TicksPerSecond() do
			local onRaft = controller:IsGrounded() and controller:GetGroundCollider() == raft
			stoodOn = stoodOn or onRaft
			if onRaft and InFrame(raft, boarder).x > 0.4 then
				break
			end
			local walking = onRaft or boarder.Transform.WorldPosition.x < -0.05
			controller:Move(if walking then vector.create(2, 0, 0) else vector.zero)
			Test.WaitTicks(1)
		end
		Test.Expect(stoodOn, "the boarder stepped onto the raft")
		Test.WaitTicks(8)
		Test.ExpectEqual(controller:GetRideBody(), raft, "it rides the raft")
		-- The raft drifts off with it aboard.
		local place = InFrame(raft, boarder)
		local start = raft.Transform.WorldPosition
		local body = raft.RigidBody :: RigidBody
		body:SetLinearVelocity(vector.create(0.5, 0, 1))
		local farthest = 0
		for _ = 1, TicksPerSecond() do
			Test.WaitTicks(1)
			farthest = math.max(farthest, vector.magnitude(InFrame(raft, boarder) - place))
		end
		local drift = vector.magnitude(raft.Transform.WorldPosition - start)
		Test.Expect(drift > 0.3, `the raft drifts ({drift} m)`)
		Test.Expect(farthest < 0.05, `and carries the boarder at its place (at most {farthest} m off)`)
		Test.ExpectEqual(controller:GetRideBody(), raft)
	end)

	Test.Case("a floating barrel too small to hold a character up is pushed aside, never stood on", function()
		local barrel = Support.Find("Barrel")
		local pusher = Support.Find("Pusher")
		local controller = Controller("Pusher")
		Test.WaitTicks(32)
		local start = barrel.Transform.WorldPosition
		local stoodOn = false
		for _ = 1, 2 * TicksPerSecond() do
			controller:Move(if pusher.Transform.WorldPosition.x < -0.05 then vector.create(2, 0, 0) else vector.zero)
			Test.WaitTicks(1)
			stoodOn = stoodOn or controller:GetGroundCollider() == barrel or controller:GetRideBody() == barrel
		end
		local pushed = barrel.Transform.WorldPosition.x - start.x
		Test.Expect(pushed > 0.15, `the barrel is pushed aside ({pushed} m)`)
		Test.Expect(not stoodOn, "the pusher never stood on it")
		Test.ExpectEqual(controller:GetGroundCollider(), Support.Find("Shore"), "the pusher stays on the beach")
	end)
end)
