--!strict
-- Riding.scene's Hull (Docs/Decisions/0075-m55-riding-and-seating.md decision 3I; Skerries' brief S13): sails a circle of
-- Radius metres about Centre at Speed m/s, turning to port (anticlockwise seen from above), by a thrust force that holds
-- it on its course and a rudder's torque that holds its bow along it. The scene starts it on the circle's east point,
-- heading north at Speed and turning at Speed / Radius, so each tick's course is where it would be had it sailed the
-- circle exactly since its first.
export type Helm = ScriptInstance & {
	Centre: vector,
	Radius: number,
	Speed: number,
	Ticks: number,
}

local Helm = {}

Helm.Fields = {
	Centre = Field.Vector(vector.create(7.8, 0, -30)),
	Radius = Field.Number(5, { Min = 1 }),
	Speed = Field.Number(5, { Min = 0 }),
}

-- The course's and the heading's stiffness (1/s^2) and damping (1/s): critically damped at 4 rad/s.
local STIFFNESS = 16
local DAMPING = 8
-- The hull's turning inertia about up: a 400 kg box 3 m wide and 6 m long, m (w^2 + l^2) / 12.
local TURNING_INERTIA = 1500

function Helm.OnCreate(self: Helm)
	self.Ticks = 0
end

function Helm.OnFixedUpdate(self: Helm, dt: number)
	local body = self.Entity.RigidBody
	if body == nil then
		return
	end
	local rate = self.Speed / self.Radius
	local angle = rate * self.Ticks * dt
	self.Ticks += 1
	local cosine, sine = math.cos(angle), math.sin(angle)
	-- The course: on the circle at the angle, moving along its tangent, accelerating towards its centre.
	local course = self.Centre + vector.create(cosine, 0, -sine) * self.Radius
	local along = vector.create(-sine, 0, -cosine)
	local position = self.Entity.Transform.WorldPosition
	local velocity = body:GetLinearVelocity()
	local offset = course - position
	local slip = along * self.Speed - velocity
	local towardsCentre = (self.Centre - course) * (rate * rate)
	local thrust = (towardsCentre + offset * STIFFNESS + slip * DAMPING) * body.Mass
	body:AddForce(vector.create(thrust.x, 0, thrust.z))
	-- The rudder: the bow (-Z) along the tangent, turning at the circle's rate.
	local bow = self.Entity.Transform:TransformDirection(vector.create(0, 0, -1))
	local sideways = bow.z * along.x - bow.x * along.z
	local error = math.atan2(sideways, bow.x * along.x + bow.z * along.z)
	local turn = rate - body:GetAngularVelocity().y
	body:AddTorque(vector.create(0, (error * STIFFNESS + turn * DAMPING) * TURNING_INERTIA, 0))
end

return Script.Define("Helm", Helm)
