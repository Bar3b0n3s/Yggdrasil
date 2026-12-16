--!strict
-- The mechanisms of Mechanisms.scene (M69, Docs/Decisions/0093-m69-joints-ii.md decision 3I; Ninth Bell's N02, Updraft's U01
-- item 7): keys drive them in the fixed step, so the Mechanisms replay plays them from planned input. C turns the sacristy
-- lock's crank by a torque while held. W wedges the lock's last gear: a FixedJoint added to the static wedge and joined to
-- the gear, whose frames form where the gear then stands; U frees it (the joint removed, its kept frames with it). F sends
-- the funicular's car to its other station: the drum's Velocity motor runs until the car reaches that station (its slider's
-- limit), pushes it onto it for a few ticks and stops. G turns the sluice's hand wheel by a torque while held, opening the
-- gate, and H the other way. P starts the mine cart's motor round its track. It counts what it did, so the replay's
-- expectations and the Mechanisms suite read it; its work each tick is a few key reads and, while the car travels, one
-- slider read.
export type MechanismController = ScriptInstance & {
	Cranked: number,
	Wedged: number,
	Freed: number,
	Trips: number,
	Arrivals: number,
	Heading: number,
	Pushed: number,
	Turned: number,
	CartStarted: boolean,
}

local MechanismController = {}

-- The crank's and the hand wheel's torques in newton metres, the drum's speed in degrees per second and the cart's in metres
-- per second.
local CrankTorque = 4
local WheelTorque = 9
local DrumSpeed = 180
local CartSpeed = 3
-- The car is at a station within ArriveDistance metres of it; the drum then pushes it on for PushTicks ticks, so it rests on
-- the station's limit, and stops.
local ArriveDistance = 0.002
local PushTicks = 6

function MechanismController.OnCreate(self: MechanismController)
	self.Cranked = 0
	self.Wedged = 0
	self.Freed = 0
	self.Trips = 0
	self.Arrivals = 0
	self.Heading = 0
	self.Pushed = 0
	self.Turned = 0
	self.CartStarted = false
end

-- The funicular's car slider and drum hinge, or nil while either is missing.
local function funicular(): (SliderJoint?, HingeJoint?)
	local car = Scene.FindByPath("/Funicular/Car")
	local drum = Scene.FindByPath("/Funicular/Drum")
	if car == nil or drum == nil then
		return nil, nil
	end
	return car.SliderJoint, drum.HingeJoint
end

function MechanismController.OnFixedUpdate(self: MechanismController, dt: number)
	if Input.IsKeyDown("C") then
		local crank = Scene.FindByPath("/Lock/Crank")
		if crank ~= nil and crank.RigidBody ~= nil then
			crank.RigidBody:AddTorque(vector.create(0, 0, CrankTorque))
			self.Cranked += 1
		end
	end

	if Input.IsKeyPressed("W") or Input.IsKeyPressed("U") then
		local wedge = Scene.FindByPath("/Lock/Wedge")
		if wedge ~= nil then
			if Input.IsKeyPressed("W") and wedge.FixedJoint == nil then
				wedge:AddComponent("FixedJoint", { ConnectedBody = Scene.FindByPath("/Lock/Gear4") })
				self.Wedged += 1
			elseif Input.IsKeyPressed("U") and wedge.FixedJoint ~= nil then
				wedge:RemoveComponent("FixedJoint")
				self.Freed += 1
			end
		end
	end

	if Input.IsKeyPressed("F") and self.Heading == 0 then
		local car, drum = funicular()
		if car ~= nil and drum ~= nil then
			-- Down from the upper station, up from anywhere else (the car starts in the middle of its track).
			self.Heading = if car:GetPosition() > (car.LowerLimit + car.UpperLimit) / 2 + 0.1 then -1 else 1
			self.Pushed = 0
			drum.MotorTargetVelocity = self.Heading * DrumSpeed
			self.Trips += 1
		end
	elseif self.Heading ~= 0 then
		local car, drum = funicular()
		if car ~= nil and drum ~= nil then
			local station = if self.Heading > 0 then car.UpperLimit else car.LowerLimit
			if math.abs(car:GetPosition() - station) <= ArriveDistance then
				self.Pushed += 1
				if self.Pushed >= PushTicks then
					drum.MotorTargetVelocity = 0
					self.Heading = 0
					self.Arrivals += 1
				end
			end
		end
	end

	local torque = if Input.IsKeyDown("G") then WheelTorque elseif Input.IsKeyDown("H") then -WheelTorque else 0
	if torque ~= 0 then
		local wheel = Scene.FindByPath("/Sluice/Wheel")
		if wheel ~= nil and wheel.RigidBody ~= nil then
			wheel.RigidBody:AddTorque(vector.create(0, 0, torque))
			self.Turned += 1
		end
	end

	if Input.IsKeyPressed("P") and not self.CartStarted then
		local cart = Scene.FindByPath("/Mine/Cart")
		if cart ~= nil and cart.PathJoint ~= nil then
			cart.PathJoint.Motor = "Velocity"
			cart.PathJoint.MotorTargetVelocity = CartSpeed
			self.CartStarted = true
		end
	end
end

return Script.Define("MechanismController", MechanismController)
