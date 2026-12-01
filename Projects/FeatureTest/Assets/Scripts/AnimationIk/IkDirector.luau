--!strict
-- Drives AnimationIk.scene from input (AnimationIk.replay; M57, Docs/Decisions/0077-m57-ik-and-additive-layers.md
-- decision 3M). Whatever the input, the Cart drives a loop of radius 1 m round (5, 0.25, 2.5) at 0.6 rad/s, turned along
-- it. MoveX turns the Cart's Wheel toward 30 degrees either way at 90 degrees a second (back toward 0 without input) and
-- weights the Driver's additive Lean layer by the turn (0.5 at 30 degrees); MoveY moves the Visitor along X at 1.5 m/s;
-- Jump starts the Walker's walk, which then crosses the Dune at 0.8 m/s. Written in the fixed step, each change is in
-- force at that tick's AnimationSystem phase. Without input only the Cart moves.
export type IkDirector = ScriptInstance & {
	Ticks: number,
	Steer: number,
	Walking: boolean,
}

local LOOP_CENTRE = vector.create(5, 0.25, 2.5)
local LOOP_RADIUS = 1
local LOOP_SPEED = 0.6
local MAX_STEER = 30
local STEER_SPEED = 90
local LEAN_AT_MAX_STEER = 0.5
local VISITOR_SPEED = 1.5
local WALK_SPEED = 0.8

local IkDirector = {}

function IkDirector.OnCreate(self: IkDirector)
	self.Ticks = 0
	self.Steer = 0
	self.Walking = false
end

function IkDirector.OnFixedUpdate(self: IkDirector, dt: number)
	self.Ticks += 1
	local cart = Scene.FindByPath("/Cart")
	if cart then
		local angle = self.Ticks * dt * LOOP_SPEED
		cart.Transform.Translation = LOOP_CENTRE + vector.create(math.cos(angle), 0, math.sin(angle)) * LOOP_RADIUS
		cart.Transform.Rotation = Quat.AngleAxis(-math.deg(angle), vector.create(0, 1, 0))
	end

	local goal = Input.GetAxis("MoveX") * MAX_STEER
	local step = STEER_SPEED * dt
	self.Steer = math.clamp(goal, self.Steer - step, self.Steer + step)
	local wheel = Scene.FindByPath("/Cart/Wheel")
	if wheel then
		wheel.Transform.Rotation = Quat.AngleAxis(self.Steer, vector.create(0, 0, 1))
	end
	local driver = Scene.FindByPath("/Cart/Driver/Armature")
	local animator = if driver then driver.Animator else nil
	if animator then
		animator:SetWeight(2, math.abs(self.Steer) / MAX_STEER * LEAN_AT_MAX_STEER)
	end

	local visitor = Scene.FindByPath("/Visitor")
	if visitor then
		visitor.Transform.Translation += vector.create(Input.GetAxis("MoveY") * VISITOR_SPEED * dt, 0, 0)
	end

	local walker = Scene.FindByPath("/Walker")
	if Input.IsActionPressed("Jump") and not self.Walking and walker then
		self.Walking = true
		local rig = Scene.FindByPath("/Walker/Rig/Armature")
		local legs = if rig then rig.Animator else nil
		if legs then
			legs.Playing = true
		end
	end
	local controller = if walker then walker.CharacterController else nil
	if self.Walking and controller then
		controller:Move(vector.create(WALK_SPEED, 0, 0))
	end
end

return Script.Define("IkDirector", IkDirector)
