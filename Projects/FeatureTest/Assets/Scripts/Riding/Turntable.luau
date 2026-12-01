--!strict
-- Riding.scene's Turntable (Docs/Decisions/0075-m55-riding-and-seating.md decision 3I): a Kinematic body turned about up
-- at Rate radians a second about where the scene places it, by MoveKinematic each fixed step.
export type Turntable = ScriptInstance & {
	Rate: number,
	Angle: number,
	Centre: vector,
}

local Turntable = {}

Turntable.Fields = {
	Rate = Field.Number(0.5),
}

function Turntable.OnCreate(self: Turntable)
	self.Angle = 0
	self.Centre = self.Entity.Transform.WorldPosition
end

function Turntable.OnFixedUpdate(self: Turntable, dt: number)
	local body = self.Entity.RigidBody
	if body == nil then
		return
	end
	self.Angle += self.Rate * dt
	body:MoveKinematic(self.Centre, Quat.AngleAxis(math.deg(self.Angle), vector.create(0, 1, 0)))
end

return Script.Define("Turntable", Turntable)
