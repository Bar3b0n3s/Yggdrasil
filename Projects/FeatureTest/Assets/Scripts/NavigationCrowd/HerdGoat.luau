--!strict
-- A goat of NavigationCrowd.scene's herd (M62; Docs/Decisions/0083-m62-wildlife-crowds.md decision 3J): every
-- RepathTicks fixed steps until it arrives, it finds a path to Goal with Navigation.FindPath {AroundObstacles = true},
-- which goes round the parked Buggy's box NavObstacle, and steers its NavAgent's DesiredVelocity toward the path's next
-- corner at its MaxSpeed. The engine's crowd avoids the other agents and walks its CharacterController (Move
-- Character). Within Arrive of the goal it stands for good. It keeps whether its last path reached the goal and whether
-- a cap cut it.
export type HerdGoat = ScriptInstance & {
	Goal: vector,
	RepathTicks: number,
	Arrive: number,
	Ticks: number,
	Corners: { vector }?,
	Next: number,
	Complete: boolean,
	Cut: boolean,
	Arrived: boolean,
}

local HerdGoat = {}

HerdGoat.Fields = {
	Goal = Field.Vector(vector.zero, { Tooltip = "Where the goat walks to, in world space" }),
	RepathTicks = Field.Integer(32, { Min = 1, Max = 600, Tooltip = "Fixed steps between two paths" }),
	Arrive = Field.Number(0.3, { Min = 0.05, Max = 5, Tooltip = "Metres from a corner that reach it" }),
}

local OPTIONS: NavigationQueryOptions = { AroundObstacles = true }

local function flat(value: vector): vector
	return vector.create(value.x, 0, value.z)
end

function HerdGoat.OnCreate(self: HerdGoat)
	self.Ticks = 0
	self.Corners = nil
	self.Next = 2
	self.Complete = false
	self.Cut = false
	self.Arrived = false
end

local function plan(self: HerdGoat)
	local path, complete, _, cut = Navigation.FindPath(self.Entity.Transform.WorldPosition, self.Goal, "Goat", OPTIONS)
	self.Corners = path
	self.Next = 2
	self.Complete = complete
	self.Cut = cut
end

function HerdGoat.OnFixedUpdate(self: HerdGoat, _dt: number)
	local agent = self.Entity.NavAgent
	if agent == nil then
		return
	end
	if self.Arrived then
		agent.DesiredVelocity = vector.zero
		return
	end
	if self.Ticks % self.RepathTicks == 0 then
		plan(self)
	end
	self.Ticks += 1
	local corners = self.Corners
	if corners == nil or #corners < 2 then
		agent.DesiredVelocity = vector.zero
		return
	end
	local position = self.Entity.Transform.WorldPosition
	while self.Next < #corners and vector.magnitude(flat(corners[self.Next] - position)) < self.Arrive do
		self.Next += 1
	end
	local toward = flat(corners[self.Next] - position)
	local distance = vector.magnitude(toward)
	if self.Next == #corners and distance < self.Arrive then
		self.Arrived = true
		agent.DesiredVelocity = vector.zero
		return
	end
	agent.DesiredVelocity = toward * (agent.MaxSpeed / math.max(distance, 0.001))
end

return Script.Define("HerdGoat", HerdGoat)
