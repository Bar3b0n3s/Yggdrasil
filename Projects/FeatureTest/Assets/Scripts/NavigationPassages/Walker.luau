--!strict
-- A citizen of NavigationPassages.scene who walks straight at Goal from StartTick on (M73;
-- Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3K), its NavAgent's DesiredVelocity toward Goal at MaxSpeed,
-- without a path: the engine moves the Engine agent along the mesh under its entity's NavAccess, so a closed passage whose
-- key it lacks stops it and one whose key it holds lets it through. Within Arrive of Goal it stands for good.
export type Walker = ScriptInstance & {
	Goal: vector,
	StartTick: number,
	Arrive: number,
	Ticks: number,
	Arrived: boolean,
}

local Walker = {}

Walker.Fields = {
	Goal = Field.Vector(vector.zero, { Tooltip = "Where the citizen walks, in world space" }),
	StartTick = Field.Integer(1, { Min = 1, Max = 100000, Tooltip = "The fixed step the walk starts at" }),
	Arrive = Field.Number(0.3, { Min = 0.05, Max = 5, Tooltip = "Metres from Goal that reach it" }),
}

function Walker.OnCreate(self: Walker)
	self.Ticks = 0
	self.Arrived = false
end

function Walker.OnFixedUpdate(self: Walker, _dt: number)
	local agent = self.Entity.NavAgent
	if agent == nil or self.Arrived then
		return
	end
	self.Ticks += 1
	if self.Ticks < self.StartTick then
		return
	end
	local toward = self.Goal - self.Entity.Transform.WorldPosition
	toward = vector.create(toward.x, 0, toward.z)
	local distance = vector.magnitude(toward)
	if distance < self.Arrive then
		self.Arrived = true
		agent.DesiredVelocity = vector.zero
		return
	end
	agent.DesiredVelocity = toward * (agent.MaxSpeed / distance)
end

return Script.Define("Walker", Walker)
