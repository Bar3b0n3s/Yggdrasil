--!strict
-- Mechanisms (M69, Docs/Decisions/0093-m69-joints-ii.md decision 3I; Ninth Bell's N02, Updraft's U01 item 7) in
-- Mechanisms.scene (Mechanisms.jsonl, IdSeed 6601), in every run mode: the sacristy lock's crank turned by a torque sets
-- its three tumblers through five gears; a wedge stops the train and the crank, and a second wedge at another angle after
-- the first is freed holds the gear where it then stands; the funicular makes 20 round trips and stops at both stations
-- within 1 mm; the sluice's hand wheel opens and shuts its gate; the stretcher hangs level on its four-point sling; the
-- bucket swings within its bail's cone and turns freely; the pendulum stays in its cone; the drawer slides on its one free
-- axis; the mine cart laps its looping track; every field of the eight new joint components and the M37 joints' new fields
-- through the proxy; and the errors of a new joint that is not in force. Each case starts from a fresh load of the scene
-- (Isolation "Case").
local function find(path: string): Entity
	local entity = Scene.FindByPath(path)
	assert(entity, `{path} is in the scene`)
	return entity
end

local function hinge(path: string): HingeJoint
	local joint = find(path).HingeJoint
	assert(joint, `{path} has a HingeJoint`)
	return joint
end

local function slider(path: string): SliderJoint
	local joint = find(path).SliderJoint
	assert(joint, `{path} has a SliderJoint`)
	return joint
end

local function point(path: string): PointJoint
	local joint = find(path).PointJoint
	assert(joint, `{path} has a PointJoint`)
	return joint
end

local function swingTwist(path: string): SwingTwistJoint
	local joint = find(path).SwingTwistJoint
	assert(joint, `{path} has a SwingTwistJoint`)
	return joint
end

local function cone(path: string): ConeJoint
	local joint = find(path).ConeJoint
	assert(joint, `{path} has a ConeJoint`)
	return joint
end

local function sixDof(path: string): SixDofJoint
	local joint = find(path).SixDofJoint
	assert(joint, `{path} has a SixDofJoint`)
	return joint
end

local function track(path: string): PathJoint
	local joint = find(path).PathJoint
	assert(joint, `{path} has a PathJoint`)
	return joint
end

local function pulley(path: string): PulleyJoint
	local joint = find(path).PulleyJoint
	assert(joint, `{path} has a PulleyJoint`)
	return joint
end

local function gear(path: string): GearJoint
	local joint = find(path).GearJoint
	assert(joint, `{path} has a GearJoint`)
	return joint
end

local function rack(path: string): RackAndPinionJoint
	local joint = find(path).RackAndPinionJoint
	assert(joint, `{path} has a RackAndPinionJoint`)
	return joint
end

local function body(path: string): RigidBody
	local component = find(path).RigidBody
	assert(component, `{path} has a RigidBody`)
	return component
end

local function controller(): any
	local script = find("/Controller"):GetScript("MechanismController")
	assert(script, "the controller drives the mechanisms")
	return script
end

-- A hinge's angle unwrapped across ticks, in degrees: Step reads it each tick (a gear here turns far less than half a turn
-- a tick), Total is its turn since the tracker began.
type Tracker = { Step: (Tracker) -> (), Total: number, Last: number, Joint: HingeJoint }

local function tracker(path: string): Tracker
	local joint = hinge(path)
	local state: Tracker = {
		Joint = joint,
		Last = joint:GetAngle(),
		Total = 0,
		Step = function(self: Tracker)
			local now = self.Joint:GetAngle()
			local moved = now - self.Last
			if moved > 180 then
				moved -= 360
			elseif moved < -180 then
				moved += 360
			end
			self.Total += moved
			self.Last = now
		end,
	}
	return state
end

-- Waits `ticks` ticks, stepping each of `trackers` every tick.
local function waitTracking(ticks: number, trackers: { Tracker })
	for _ = 1, ticks do
		Test.WaitTicks(1)
		for _, each in trackers do
			each:Step()
		end
	end
end

-- Whether `actual` holds `expected`: a table key by key (a list item by item, its length too), anything else by ==.
local function same(actual: any, expected: any): boolean
	if type(expected) == "table" then
		if type(actual) ~= "table" or #actual ~= #expected then
			return false
		end
		for key, value in expected do
			if not same(actual[key], value) then
				return false
			end
		end
		return true
	end
	return actual == expected
end

-- Writes each {field, value} of `values` to `component` through its proxy, then reads each back.
local function roundTrip(component: any, label: string, values: { { any } })
	for _, entry in values do
		component[entry[1]] = entry[2]
	end
	for _, entry in values do
		Test.Expect(same(component[entry[1]], entry[2]), `{label}.{entry[1]} reads back what was written`)
	end
end

-- Whether calling `read` raises "entity has no joint in force".
local function notInForce(read: () -> any): boolean
	local ok, message = pcall(read)
	return not ok and string.find(tostring(message), "entity has no joint in force", 1, true) ~= nil
end

return Test.Suite("Mechanisms", function()
	Test.Case("the crank turned by a torque sets the tumblers through the gear train", function()
		Test.WaitTicks(2)
		local crank = tracker("/Lock/Crank")
		local tumblers = { tracker("/Lock/Tumbler0"), tracker("/Lock/Tumbler1"), tracker("/Lock/Tumbler2") }
		local all = { crank, tumblers[1], tumblers[2], tumblers[3] }
		Test.InjectKey("C", "Down")
		-- The train slams into the third tumbler's limit after about 40 ticks and rebounds twice before it settles against it
		-- (a jam's firmness is the solver's: the couplings give a little under the crank's torque).
		waitTracking(240, all)
		-- The third tumbler (a quarter of the crank's turn) sets at its 90 degree limit after one turn of the crank, the
		-- others where their ratios put them: 0.15 and -0.2 of the crank's turn.
		Test.ExpectNear(tumblers[3].Total, 90, 1.5, "the third tumbler sets at its limit")
		Test.ExpectNear(crank.Total, 360, 8, "the crank turns once until the lock sets")
		Test.ExpectNear(tumblers[1].Total, 0.15 * crank.Total, 1.5)
		Test.ExpectNear(tumblers[2].Total, -0.2 * crank.Total, 1.5)
		local set = crank.Total
		waitTracking(30, all)
		Test.ExpectNear(crank.Total, set, 0.5, "the set lock holds the crank against its torque")
		for index = 0, 4 do
			Test.Expect(math.abs(gear(`/Lock/Mesh{index}`):GetError()) < 0.5, `mesh {index} stays in phase`)
		end
		Test.Expect(gear("/Lock/TumblerMesh2"):GetTorque() > 0, "the set tumbler holds the train")
		Test.InjectKey("C", "Up")
		Test.Expect(controller().Cranked >= 270, "the controller turned the crank every tick C was down")
	end, { TimeoutTicks = 400 })

	Test.Case("a wedge stops the train and the crank, and a second wedge holds the gear where it then stands", function()
		local machines = controller()
		Test.WaitTicks(2)
		local crank = tracker("/Lock/Crank")
		local last = tracker("/Lock/Gear4")
		local both = { crank, last }
		Test.InjectKey("C", "Down")
		waitTracking(30, both)
		Test.InjectKey("C", "Up")
		Test.InjectKey("W", "Tap")
		waitTracking(10, both)
		Test.ExpectEqual(machines.Wedged, 1)
		local wedge = find("/Lock/Wedge").FixedJoint
		assert(wedge, "W wedged the gear")
		local firstWedge = last.Total
		local crankAtWedge = crank.Total
		Test.Expect(math.abs(firstWedge) > 30, "the gear turned before it was wedged")
		Test.InjectKey("C", "Down")
		waitTracking(120, both)
		Test.ExpectNear(last.Total, firstWedge, 0.5, "the wedge holds the gear")
		Test.ExpectNear(crank.Total, crankAtWedge, 1, "and the crank, through the train")
		Test.Expect(wedge:GetTorque() > 0, "the wedge carries the crank's torque")
		Test.InjectKey("C", "Up")
		Test.InjectKey("U", "Tap")
		waitTracking(4, both)
		Test.ExpectEqual(machines.Freed, 1)
		Test.Expect(find("/Lock/Wedge").FixedJoint == nil, "U freed the gear")
		Test.InjectKey("C", "Down")
		waitTracking(30, both)
		Test.InjectKey("C", "Up")
		Test.InjectKey("W", "Tap")
		waitTracking(10, both)
		Test.ExpectEqual(machines.Wedged, 2)
		local secondWedge = last.Total
		Test.Expect(math.abs(secondWedge - firstWedge) > 30, "the gear turned on before the second wedge")
		Test.InjectKey("C", "Down")
		waitTracking(120, both)
		Test.InjectKey("C", "Up")
		-- Held where it stood at the second wedge, not pulled back to the first's pose.
		Test.ExpectNear(last.Total, secondWedge, 0.5, "the second wedge holds the gear where it stood")
	end, { TimeoutTicks = 400 })

	Test.Case("the funicular makes 20 round trips and stops at both stations within 1 mm", function()
		local machines = controller()
		local car = slider("/Funicular/Car")
		local winch = rack("/Funicular/Winch")
		local rope = pulley("/Funicular/Counterweight")
		Test.WaitTicks(2)
		local length = rope:GetLength()
		Test.Expect(rope:GetForce() > 0, "the counterweight hangs on its rope")
		-- The first trip runs from the middle of the track up to the upper station; then 20 round trips, down and up.
		for trip = 1, 41 do
			Test.InjectKey("F", "Tap")
			Test.WaitUntil(function(): boolean
				return machines.Arrivals == trip
			end, 400)
			Test.WaitTicks(30)
			local station = if trip % 2 == 1 then car.UpperLimit else car.LowerLimit
			Test.ExpectNear(car:GetPosition(), station, 0.001, `trip {trip} stops at its station`)
			Test.ExpectNear(winch:GetError(), 0, 0.001, `the drum and the car stay in mesh on trip {trip}`)
		end
		Test.ExpectEqual(machines.Trips, 41)
		Test.Expect(winch:GetForce() > 0, "the winch holds the car")
		Test.Expect(rope:GetLength() <= length + 0.01, "the counterweight's rope keeps its length")
		Test.Expect(rope:GetForce() > 0, "and still carries the counterweight")
	end, { TimeoutTicks = 9000 })

	Test.Case("the sluice's hand wheel opens the gate and shuts it again", function()
		local machines = controller()
		local gate = slider("/Sluice/Gate")
		local wheel = rack("/Sluice/Rack")
		Test.WaitTicks(4)
		Test.ExpectNear(gate:GetPosition(), gate.LowerLimit, 0.01, "the gate starts shut")
		Test.InjectKey("G", "Down")
		Test.WaitTicks(150)
		Test.InjectKey("G", "Up")
		Test.WaitTicks(60)
		Test.ExpectNear(gate:GetPosition(), gate.UpperLimit, 0.01, "the wheel opened the gate")
		Test.Expect(math.abs(wheel:GetError()) < 0.002, "the rack stays in mesh")
		Test.Expect(wheel:GetForce() > 0, "the rack holds the open gate up on the wheel's friction")
		Test.InjectKey("H", "Down")
		Test.WaitTicks(150)
		Test.InjectKey("H", "Up")
		Test.WaitTicks(60)
		Test.ExpectNear(gate:GetPosition(), gate.LowerLimit, 0.01, "the wheel shut the gate")
		Test.ExpectEqual(machines.Turned, 300)
	end)

	Test.Case("the stretcher hangs level on its four-point sling", function()
		Test.WaitTicks(240)
		local stretcher = find("/Sling/Stretcher")
		local up = stretcher.Transform:Up()
		-- Within 3 degrees of level (cos 3 degrees).
		Test.Expect(up.y > 0.9986, `the stretcher hangs level: {up}`)
		Test.Expect(stretcher.Transform.WorldPosition.y < find("/Sling/Crane").Transform.WorldPosition.y - 2, "it hangs below the crane")
		local hook = point("/Sling/Hook"):GetForce()
		for corner = 0, 3 do
			Test.Expect(point(`/Sling/Leg{corner}`):GetForce() > 0, `leg {corner} hangs from the spreader`)
			Test.Expect(point(`/Sling/Leg{corner}/Foot`):GetForce() > 0, `leg {corner} carries the stretcher`)
			Test.Expect(hook > point(`/Sling/Leg{corner}`):GetForce(), "the hook carries the whole load")
		end
	end)

	Test.Case("the bucket swings within its bail's cone and turns freely", function()
		local bail = swingTwist("/Bail/Bucket")
		Test.WaitTicks(2)
		body("/Bail/Bucket"):AddImpulse(vector.create(6, 0, 3))
		body("/Bail/Bucket"):AddAngularImpulse(vector.create(0, 0.6, 0))
		local last = bail:GetTwistAngle()
		local turned = 0
		local widest = 0
		local torque = 0
		for _ = 1, 120 do
			Test.WaitTicks(1)
			local aboutY, aboutZ = bail:GetSwingAngles()
			widest = math.max(widest, math.sqrt(aboutY * aboutY + aboutZ * aboutZ))
			local now = bail:GetTwistAngle()
			local moved = now - last
			if moved > 180 then
				moved -= 360
			elseif moved < -180 then
				moved += 360
			end
			turned += moved
			last = now
			torque = math.max(torque, bail:GetTorque())
		end
		Test.Expect(widest <= bail.PlaneHalfConeAngle + 2, `the bucket swings within its cone: {widest}`)
		Test.Expect(widest > bail.PlaneHalfConeAngle - 5, `the kick swings it out to its cone: {widest}`)
		Test.Expect(math.abs(turned) > 180, `the bucket turns freely on its bail: {turned}`)
		Test.Expect(torque > 0, "the cone stops the swing")
		Test.Expect(bail:GetForce() > 0, "the bail carries the bucket")
	end)

	Test.Case("the pendulum swings and stays in its cone", function()
		local pendulum = cone("/Pendulum")
		local widest = 0
		local torque = 0
		for _ = 1, 120 do
			Test.WaitTicks(1)
			widest = math.max(widest, pendulum:GetAngle())
			torque = math.max(torque, pendulum:GetTorque())
		end
		Test.Expect(widest <= pendulum.HalfConeAngle + 1.5, `the pendulum stays in its cone: {widest}`)
		Test.Expect(widest > pendulum.HalfConeAngle - 3, `it swings out to its cone: {widest}`)
		Test.Expect(torque > 0, "the cone turns it back")
		Test.Expect(pendulum:GetForce() > 0, "the pivot carries it")
	end)

	Test.Case("the drawer slides on its one free axis", function()
		local drawer = sixDof("/Drawer")
		local free = drawer.TranslationZ
		Test.WaitTicks(2)
		body("/Drawer"):AddImpulse(vector.create(2, 2, 1))
		body("/Drawer"):AddAngularImpulse(vector.create(0.2, 0.2, 0.2))
		local torque = 0
		for _ = 1, 90 do
			Test.WaitTicks(1)
			local moved = drawer:GetTranslation()
			local turned = drawer:GetRotation()
			Test.Expect(math.abs(moved.x) < 0.005 and math.abs(moved.y) < 0.005, `the drawer keeps to its runners: {moved}`)
			Test.Expect(moved.z >= free.LowerLimit - 0.005 and moved.z <= free.UpperLimit + 0.005, `and within its travel: {moved}`)
			Test.Expect(vector.magnitude(turned) < 1, `and does not turn: {turned}`)
			torque = math.max(torque, drawer:GetTorque())
		end
		Test.ExpectNear(drawer:GetTranslation().z, free.UpperLimit, 0.01, "the push slid it out to its stop")
		Test.Expect(drawer:GetForce() > 0, "the cabinet holds the drawer up")
		Test.Expect(torque > 0, "and keeps it from turning")
	end)

	Test.Case("the mine cart laps its looping track", function()
		local machines = controller()
		local cart = track("/Mine/Cart")
		Test.WaitTicks(2)
		local length = cart:GetPathLength()
		Test.ExpectNear(length, 4 * math.pi, 0.1, "four quarter circles of 2 m")
		Test.InjectKey("P", "Tap")
		Test.WaitTicks(1)
		Test.Expect(machines.CartStarted, "P started the cart")
		local last = cart:GetPathPosition()
		local laps = 0
		local travelled = 0
		local torque = 0
		local facing = 1
		for _ = 1, 300 do
			Test.WaitTicks(1)
			local now = cart:GetPathPosition()
			local moved = now - last
			if moved < -length / 2 then
				moved += length
				laps += 1
			elseif moved > length / 2 then
				moved -= length
				laps += 1
			end
			travelled += moved
			last = now
			torque = math.max(torque, cart:GetTorque())
			facing = math.min(facing, find("/Mine/Cart").Transform:Right().x)
		end
		Test.Expect(laps >= 1, `the cart passed its start: {travelled} m`)
		Test.Expect(math.abs(travelled) > length, `and lapped the track: {travelled} m`)
		Test.Expect(cart:GetForce() > 0, "the track carries the cart")
		-- ToPath holds the cart's turn to the track's frame where it rides: half a lap turns it round (Jolt's rotation part
		-- keeps the cart's angular velocity at the track's and its position step turns it, so the torque it reports stays near 0).
		Test.Expect(facing < -0.9, `the track turns the cart round with it: {facing}`)
		Test.Expect(torque >= 0, "the torque is a magnitude")
	end)

	Test.Case("every new joint field reads and writes through its proxy", function()
		local crane = find("/Sling/Crane")
		local post = find("/Bail/Post")
		roundTrip(point("/Spares/PointSpare"), "PointJoint", {
			{ "ConnectedBody", post },
			{ "Anchor", vector.create(0.25, 0.5, 0) },
			{ "CollideConnected", false },
			{ "BreakForce", 2500 },
			{ "Broken", true },
			{ "VelocitySteps", 7 },
			{ "PositionSteps", 6 },
		})
		roundTrip(swingTwist("/Spares/SwingTwistSpare"), "SwingTwistJoint", {
			{ "ConnectedBody", crane },
			{ "Anchor", vector.create(0, 0.25, 0.5) },
			{ "SwingType", "Cone" },
			{ "NormalHalfConeAngle", 20 },
			{ "PlaneHalfConeAngle", 40 },
			{ "TwistMinAngle", -60 },
			{ "TwistMaxAngle", 70 },
			{ "MaxFrictionTorque", 1.5 },
			{ "SwingMotor", "Velocity" },
			{ "TwistMotor", "Position" },
			{ "MotorTargetRotation", Quat.New(0.5, 0.5, 0.5, 0.5) },
			{ "MotorTargetAngularVelocity", vector.create(0, 15, 0) },
			{ "MotorMaxTorque", 250 },
			{ "MotorFrequency", 5 },
			{ "MotorDamping", 0.75 },
			{ "CollideConnected", false },
			{ "BreakForce", 2500 },
			{ "BreakTorque", 1500 },
			{ "Broken", true },
			{ "VelocitySteps", 7 },
			{ "PositionSteps", 6 },
		})
		roundTrip(cone("/Spares/ConeSpare"), "ConeJoint", {
			{ "ConnectedBody", crane },
			{ "Anchor", vector.create(0, -0.25, 0) },
			{ "Axis", vector.create(0, 0, 1) },
			{ "HalfConeAngle", 35 },
			{ "CollideConnected", false },
			{ "BreakForce", 2500 },
			{ "BreakTorque", 1500 },
			{ "Broken", true },
			{ "VelocitySteps", 7 },
			{ "PositionSteps", 6 },
		})
		local translation = {
			Mode = "Limited",
			LowerLimit = -0.25,
			UpperLimit = 0.75,
			LimitFrequency = 8,
			LimitDamping = 0.25,
			MaxFriction = 1.5,
			Motor = "Position",
			MotorDirection = "Negative",
			MotorTargetVelocity = -0.5,
			MotorTargetPosition = 0.5,
		}
		local rotation = {
			Mode = "Limited",
			LowerAngle = -15,
			UpperAngle = 25,
			MaxFriction = 0.5,
			Motor = "Position",
			MotorDirection = "Positive",
			MotorTargetVelocity = 30,
			MotorTargetAngle = 5,
		}
		roundTrip(sixDof("/Spares/SixDofSpare"), "SixDofJoint", {
			{ "ConnectedBody", post },
			{ "Anchor", vector.create(0.5, 0, 0) },
			{ "SwingType", "Cone" },
			{ "TranslationX", translation },
			{ "TranslationY", translation },
			{ "TranslationZ", { Mode = "Fixed", LowerLimit = 0, UpperLimit = 0, LimitFrequency = 0, LimitDamping = 0, MaxFriction = 0, Motor = "Off", MotorDirection = "Both", MotorTargetVelocity = 0, MotorTargetPosition = 0 } },
			{ "RotationX", rotation },
			{ "RotationY", rotation },
			{ "RotationZ", { Mode = "Free", LowerAngle = 0, UpperAngle = 0, MaxFriction = 0, Motor = "Off", MotorDirection = "Both", MotorTargetVelocity = 0, MotorTargetAngle = 0 } },
			{ "MotorMaxForce", 750 },
			{ "MotorMaxTorque", 650 },
			{ "MotorFrequency", 6 },
			{ "MotorDamping", 0.25 },
			{ "CollideConnected", false },
			{ "BreakForce", 2500 },
			{ "BreakTorque", 1500 },
			{ "Broken", true },
			{ "VelocitySteps", 7 },
			{ "PositionSteps", 6 },
		})
		roundTrip(track("/Spares/PathSpare"), "PathJoint", {
			{ "ConnectedBody", crane },
			{ "Anchor", vector.create(0, 0, 0.25) },
			{ "Points", {
				{ Position = vector.create(0, 0, 0), Tangent = vector.create(2, 0, 0), Normal = vector.create(0, 0, 1) },
				{ Position = vector.create(2, 0, 0), Tangent = vector.create(2, 0, 0), Normal = vector.create(0, 0, 1) },
				{ Position = vector.create(2, 2, 0), Tangent = vector.create(-2, 0, 0), Normal = vector.create(0, 0, 1) },
			} },
			{ "Looping", true },
			{ "Rotation", "ToPath" },
			{ "MaxFrictionForce", 4.5 },
			{ "Motor", "Velocity" },
			{ "MotorDirection", "Positive" },
			{ "MotorTargetVelocity", 1.5 },
			{ "MotorTargetPosition", 0.75 },
			{ "MotorMaxForce", 350 },
			{ "MotorFrequency", 2.5 },
			{ "MotorDamping", 0.75 },
			{ "CollideConnected", false },
			{ "BreakForce", 2500 },
			{ "BreakTorque", 1500 },
			{ "Broken", true },
			{ "VelocitySteps", 7 },
			{ "PositionSteps", 6 },
		})
		roundTrip(pulley("/Spares/PulleySpare"), "PulleyJoint", {
			{ "ConnectedBody", crane },
			{ "Anchor", vector.create(0, 0.25, 0) },
			{ "ConnectedAnchor", vector.create(0, -0.25, 0) },
			{ "FixedPoint", vector.create(0, 3, 0) },
			{ "ConnectedFixedPoint", vector.create(1.5, 3, 0) },
			{ "Ratio", 1.5 },
			{ "MinLength", 0.25 },
			{ "MaxLength", -1 },
			{ "CollideConnected", false },
			{ "BreakForce", 2500 },
			{ "Broken", true },
			{ "VelocitySteps", 7 },
			{ "PositionSteps", 6 },
		})
		roundTrip(gear("/Spares/GearSpare"), "GearJoint", {
			{ "Hinge", find("/Lock/Gear2") },
			{ "ConnectedHinge", find("/Lock/Gear3") },
			{ "Ratio", -0.75 },
			{ "CollideConnected", false },
			{ "BreakTorque", 150 },
			{ "Broken", true },
			{ "VelocitySteps", 7 },
			{ "PositionSteps", 6 },
		})
		roundTrip(rack("/Spares/RackSpare"), "RackAndPinionJoint", {
			{ "Hinge", find("/Funicular/Drum") },
			{ "Slider", find("/Sluice/Gate") },
			{ "MetresPerTurn", 0.25 },
			{ "CollideConnected", false },
			{ "BreakForce", 750 },
			{ "Broken", true },
			{ "VelocitySteps", 7 },
			{ "PositionSteps", 6 },
		})
		-- The M37 joints' new fields (their other fields are the Joints suite's).
		roundTrip(hinge("/Spares/HingeSpare"), "HingeJoint", {
			{ "LimitFrequency", 7.5 },
			{ "LimitDamping", 0.75 },
			{ "MotorDirection", "Negative" },
			{ "VelocitySteps", 9 },
			{ "PositionSteps", 5 },
		})
		roundTrip(slider("/Spares/SliderSpare"), "SliderJoint", {
			{ "LimitFrequency", 7.5 },
			{ "LimitDamping", 0.75 },
			{ "MotorDirection", "Positive" },
			{ "VelocitySteps", 9 },
			{ "PositionSteps", 5 },
		})
		local rope = find("/Spares/DistanceSpare").DistanceJoint
		assert(rope, "the spare rope is a DistanceJoint")
		roundTrip(rope, "DistanceJoint", { { "VelocitySteps", 9 }, { "PositionSteps", 5 } })
		local weld = find("/Spares/FixedSpare").FixedJoint
		assert(weld, "the spare weld is a FixedJoint")
		roundTrip(weld, "FixedJoint", { { "VelocitySteps", 9 }, { "PositionSteps", 5 } })
		-- The registry's ranges hold on every write path.
		Test.Expect(not pcall(function()
			gear("/Spares/GearSpare").Ratio = 0
		end), "a gear's ratio is never zero")
		Test.Expect(not pcall(function()
			rack("/Spares/RackSpare").MetresPerTurn = 0
		end), "nor a rack's metres per turn")
		Test.Expect(not pcall(function()
			swingTwist("/Spares/SwingTwistSpare").NormalHalfConeAngle = 200
		end), "a half cone angle stays within 180 degrees")
		Test.Expect(not pcall(function()
			point("/Spares/PointSpare").VelocitySteps = 256
		end), "a joint takes at most 255 velocity steps")
		Test.Expect(not pcall(function()
			pulley("/Spares/PulleySpare").Ratio = 0
		end), "a pulley's ratio is above 0")
	end)

	Test.Case("a new joint that is not in force has no reading", function()
		Test.WaitTicks(1)
		Test.Expect(notInForce(function()
			return point("/Spares/PointSpare"):GetForce()
		end), "a point joint authored broken")
		Test.Expect(notInForce(function()
			return cone("/Spares/ConeSpare"):GetAngle()
		end), "a cone joint authored broken")
		Test.Expect(notInForce(function()
			return sixDof("/Spares/SixDofSpare"):GetTranslation()
		end), "a six-DOF joint authored broken")
		Test.Expect(notInForce(function()
			return track("/Spares/PathSpare"):GetPathLength()
		end), "a path joint authored broken")
		Test.Expect(notInForce(function()
			return pulley("/Spares/PulleySpare"):GetLength()
		end), "a pulley authored broken")
		Test.Expect(notInForce(function()
			return gear("/Spares/GearSpare"):GetError()
		end), "a gear coupling authored broken")
		Test.Expect(notInForce(function()
			return rack("/Spares/RackSpare"):GetForce()
		end), "a rack and pinion authored broken")
		-- A joint in force written broken has no reading from the next physics pre-step, and mended has one again.
		local bail = swingTwist("/Bail/Bucket")
		Test.Expect(bail:GetForce() > 0, "the bail is in force")
		bail.Broken = true
		Test.WaitTicks(1)
		Test.Expect(notInForce(function()
			return bail:GetTwistAngle()
		end), "a swing-twist joint written broken")
		bail.Broken = false
		Test.WaitTicks(1)
		Test.Expect(bail:GetForce() >= 0, "mended, it is in force again")
	end)
end)
