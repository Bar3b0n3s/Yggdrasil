--!strict
-- The breaking rope's behaviour in Ropes.scene (M70, Docs/Decisions/0094-m70-ropes.md decision 3M): B doubles the mass of
-- the load its rope holds, past its BreakForce; OnRopeBreak records the break (the count, the tick, the tension it broke at
-- and whether Broken was already set), which the Ropes suite and replay read.
export type RopeWatcher = ScriptInstance & {
	Breaks: number,
	BrokeAt: number,
	Tension: number,
	BrokenWhenCalled: boolean,
}

local RopeWatcher = {}

function RopeWatcher.OnCreate(self: RopeWatcher)
	self.Breaks = 0
	self.BrokeAt = -1
	self.Tension = 0
	self.BrokenWhenCalled = false
end

function RopeWatcher.OnFixedUpdate(self: RopeWatcher, dt: number)
	if not Input.IsKeyPressed("B") then
		return
	end
	local rope = self.Entity.Rope
	local load = if rope ~= nil and rope.ConnectedBody ~= nil then rope.ConnectedBody.RigidBody else nil
	if load ~= nil then
		load.Mass *= 2
	end
end

function RopeWatcher.OnRopeBreak(self: RopeWatcher, tension: number)
	self.Breaks += 1
	self.BrokeAt = Time.GetTick()
	self.Tension = tension
	local rope = self.Entity.Rope
	self.BrokenWhenCalled = rope ~= nil and rope.Broken
end

return Script.Define("RopeWatcher", RopeWatcher)
