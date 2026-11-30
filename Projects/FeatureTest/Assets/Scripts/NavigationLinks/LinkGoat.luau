--!strict
-- NavigationLinks.scene's goat (M51; Docs/Decisions/0070-m51-tiled-navigation.md decisions 3F and 3L): every RepathTicks
-- fixed steps, but never while it is on a link, it finds a path to the guide with Navigation.FindPath and walks its
-- corners at Speed. A corner pair that one of the path's crossings names is a link, which the script plays as one straight
-- move (the engine moves nothing across a link). It counts the links it completes and keeps the first two kinds (counters
-- only, so the soak's heap stays flat); NavigationLinks.replay checks the drop, then the leap.
export type LinkGoat = ScriptInstance & {
	Speed: number,
	RepathTicks: number,
	Ticks: number,
	Corners: { vector }?,
	Crossings: { NavigationLinkCrossing }?,
	Next: number,
	LinkEnd: number,
	LinkKind: string,
	Leaps: number,
	FirstKind: string,
	SecondKind: string,
}

local LinkGoat = {}

LinkGoat.Fields = {
	Speed = Field.Number(6, { Min = 0, Max = 20, Tooltip = "Metres per second" }),
	RepathTicks = Field.Integer(32, { Min = 1, Max = 600, Tooltip = "Fixed steps between two paths" }),
}

function LinkGoat.OnCreate(self: LinkGoat)
	self.Ticks = 0
	self.Corners = nil
	self.Crossings = nil
	self.Next = 2
	self.LinkEnd = 0
	self.LinkKind = ""
	self.Leaps = 0
	self.FirstKind = ""
	self.SecondKind = ""
end

-- Arriving at corner `index`: the end of the link being taken completes it; the start of a crossing begins one.
local function arrive(self: LinkGoat, index: number)
	if self.LinkEnd == index then
		self.Leaps += 1
		if self.Leaps == 1 then
			self.FirstKind = self.LinkKind
		elseif self.Leaps == 2 then
			self.SecondKind = self.LinkKind
		end
		self.LinkEnd = 0
	end
	for _, crossing in self.Crossings or {} do
		if crossing.Corner == index then
			self.LinkEnd = index + 1
			self.LinkKind = crossing.Kind
		end
	end
end

local function plan(self: LinkGoat)
	local guide = Scene.FindByName("Guide")
	if guide == nil then
		return
	end
	local path, _, crossings = Navigation.FindPath(self.Entity.Transform.Translation, guide.Transform.Translation, "Goat")
	self.Corners = path
	self.Crossings = crossings
	self.Next = 2
	if path ~= nil then
		arrive(self, 1)
	end
end

function LinkGoat.OnFixedUpdate(self: LinkGoat, dt: number)
	if self.LinkEnd == 0 and (self.Corners == nil or self.Ticks % self.RepathTicks == 0) then
		plan(self)
	end
	self.Ticks += 1
	local corners = self.Corners
	if corners == nil then
		return
	end
	local transform = self.Entity.Transform
	local position = transform.Translation
	local step = self.Speed * dt
	while step > 0 and self.Next <= #corners do
		local target = corners[self.Next]
		local distance = vector.magnitude(target - position)
		if distance <= step then
			position = target
			step -= distance
			arrive(self, self.Next)
			self.Next += 1
		else
			position = position + (target - position) * (step / distance)
			step = 0
		end
	end
	transform.Translation = position
end

return Script.Define("LinkGoat", LinkGoat)
