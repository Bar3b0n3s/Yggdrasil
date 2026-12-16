--!strict
-- A citizen's errand (M73; Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3K; Ninth Bell's N04), the pattern
-- the luau-gameplay skill's navigation page shows: from StartTick on, the citizen walks to Goal. It asks
-- Navigation.IsReachable first, under its own NavAccess (Access), so an errand whose every way is closed fails at once
-- (Unreachable: the game's authored branch) without a search; otherwise Navigation.FindPath under the same access gives
-- its corners and the passages they cross, and it steers its NavAgent (an Engine agent, which the engine moves along the
-- mesh under the same NavAccess) toward each corner at MaxSpeed. When a passage its path crosses changes, or any passage
-- while it is unreachable, OnNavPassageChanged plans again from where it stands. It keeps the tick it arrived.
export type Errand = ScriptInstance & {
	Goal: vector,
	StartTick: number,
	Arrive: number,
	Ticks: number,
	Corners: { vector }?,
	Crossed: { string },
	Next: number,
	Started: boolean,
	Arrived: boolean,
	ArrivedTick: number,
	Unreachable: boolean,
	Replans: number,
}

local Errand = {}

Errand.Fields = {
	Goal = Field.Vector(vector.zero, { Tooltip = "Where the citizen goes, in world space" }),
	StartTick = Field.Integer(1, { Min = 1, Max = 100000, Tooltip = "The fixed step the errand starts at" }),
	Arrive = Field.Number(0.3, { Min = 0.05, Max = 5, Tooltip = "Metres from a corner that reach it" }),
}

local function flat(value: vector): vector
	return vector.create(value.x, 0, value.z)
end

function Errand.OnCreate(self: Errand)
	self.Ticks = 0
	self.Corners = nil
	self.Crossed = {}
	self.Next = 2
	self.Started = false
	self.Arrived = false
	self.ArrivedTick = -1
	self.Unreachable = false
	self.Replans = 0
end

-- Plans from where the citizen stands: IsReachable first, then FindPath, both under its NavAccess.
local function plan(self: Errand)
	local position = self.Entity.Transform.WorldPosition
	local options: NavigationQueryOptions = { Access = self.Entity }
	self.Crossed = {}
	if not Navigation.IsReachable(position, self.Goal, nil, options) then
		self.Unreachable = true
		self.Corners = nil
		return
	end
	self.Unreachable = false
	local path, _, _, _, passages = Navigation.FindPath(position, self.Goal, nil, options)
	self.Corners = path
	self.Next = 2
	if passages ~= nil then
		for _, crossing in passages do
			table.insert(self.Crossed, crossing.Passage.ID)
		end
	end
end

function Errand.OnNavPassageChanged(self: Errand, passage: Entity, _open: boolean)
	if not self.Started or self.Arrived then
		return
	end
	if self.Unreachable or table.find(self.Crossed, passage.ID) ~= nil then
		self.Replans += 1
		plan(self)
	end
end

function Errand.OnFixedUpdate(self: Errand, _dt: number)
	local agent = self.Entity.NavAgent
	if agent == nil or self.Arrived then
		return
	end
	self.Ticks += 1
	if self.Ticks < self.StartTick then
		return
	end
	if not self.Started then
		self.Started = true
		plan(self)
	end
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
		self.ArrivedTick = self.Ticks
		agent.DesiredVelocity = vector.zero
		return
	end
	agent.DesiredVelocity = toward * (agent.MaxSpeed / math.max(distance, 0.001))
end

return Script.Define("Errand", Errand)
