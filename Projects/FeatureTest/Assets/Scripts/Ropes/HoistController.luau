--!strict
-- An aircraft of Ropes.scene (M70, Docs/Decisions/0094-m70-ropes.md decision 3M; Updraft's U01): a deterministic PD hover
-- of its box (2,250 kg, rotation locked) at the height it starts at, the rope's pull on it fed forward from the rope's last
-- step (Rope:GetStartForce), so a load never sinks it. Horizontally it holds a target that moves toward its aim at
-- DriftSpeed, unless Hold is cleared, which leaves it free (no horizontal force: the two-body pendulum of the swing case).
-- With Winches set, J pays the rope out at WinchRate, K reels it in and N stops the winch; with Drifts set, L moves the aim
-- DriftX along X.
-- Per tick it reads its body and its rope and adds one force: no table grows.
export type HoistController = ScriptInstance & {
	WinchRate: number,
	DriftX: number,
	DriftSpeed: number,
	Winches: boolean,
	Drifts: boolean,
	Hold: boolean,
	TargetHeight: number,
	TargetX: number,
	TargetZ: number,
	AimX: number,
}

local HoistController = {}

HoistController.Fields = {
	WinchRate = Field.Number(1, { Tooltip = "The winch's speed in metres per second on J and K" }),
	DriftX = Field.Number(0, { Tooltip = "How far along X each L moves the aim, in metres" }),
	DriftSpeed = Field.Number(1, { Tooltip = "How fast the held target follows the aim, in metres per second" }),
	Winches = Field.Bool(false, { Tooltip = "Whether J, K and N drive this aircraft's winch" }),
	Drifts = Field.Bool(false, { Tooltip = "Whether L moves this aircraft's aim" }),
	Hold = Field.Bool(true, { Tooltip = "Whether the hover holds its horizontal target; false leaves it free" }),
}

-- FeatureTest.eproj's gravity, (0, -10, 0).
local Gravity = 10
-- The hover's gains per kilogram: 2 rad/s, critically damped.
local Spring = 4
local Damper = 4

function HoistController.OnCreate(self: HoistController)
	local position = self.Entity.Transform.WorldPosition
	self.TargetHeight = position.y
	self.TargetX = position.x
	self.TargetZ = position.z
	self.AimX = position.x
end

function HoistController.OnFixedUpdate(self: HoistController, dt: number)
	local body = self.Entity.RigidBody
	local rope = self.Entity.Rope
	if body == nil or rope == nil then
		return
	end
	if self.Winches then
		if Input.IsKeyPressed("J") then
			rope.WinchSpeed = self.WinchRate
		elseif Input.IsKeyPressed("K") then
			rope.WinchSpeed = -self.WinchRate
		elseif Input.IsKeyPressed("N") then
			rope.WinchSpeed = 0
		end
	end
	if self.Drifts and Input.IsKeyPressed("L") then
		self.AimX += self.DriftX
	end
	local step = self.DriftSpeed * dt
	self.TargetX += math.clamp(self.AimX - self.TargetX, -step, step)

	local mass = body.Mass
	local position = self.Entity.Transform.WorldPosition
	local velocity = body:GetLinearVelocity()
	local pull = rope:GetStartForce()
	local stiffness = Spring * mass
	local damping = Damper * mass
	local up = mass * Gravity - pull.y + stiffness * (self.TargetHeight - position.y) - damping * velocity.y
	local sideways = 0
	local across = 0
	if self.Hold then
		sideways = -pull.x + stiffness * (self.TargetX - position.x) - damping * velocity.x
		across = -pull.z + stiffness * (self.TargetZ - position.z) - damping * velocity.z
	end
	body:AddForce(vector.create(sideways, up, across))
end

return Script.Define("HoistController", HoistController)
