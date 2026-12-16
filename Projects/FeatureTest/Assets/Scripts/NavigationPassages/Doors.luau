--!strict
-- NavigationPassages.scene's doors (M73; Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3K; Ninth Bell's N04
-- "Meddle"): Fire locks or unlocks the inn's front door, Jump its back door and Attack the workshop's door, each by its
-- NavPassage's Open; with CycleTicks above 0 the shed's door also opens and closes every CycleTicks fixed steps. The
-- path queries and the crowd follow a switch from the tick's NavigationAgents phase, which tells every behaviour that
-- defines OnNavPassageChanged.
export type Doors = ScriptInstance & {
	CycleTicks: number,
	Ticks: number,
	Switches: number,
}

local Doors = {}

Doors.Fields = {
	CycleTicks = Field.Integer(0, { Min = 0, Max = 100000, Tooltip = "Fixed steps between two switches of the shed's door; 0 never" }),
}

function Doors.OnCreate(self: Doors)
	self.Ticks = 0
	self.Switches = 0
end

local function toggle(self: Doors, path: string)
	local entity = Scene.FindByPath(path)
	local passage = if entity ~= nil then entity.NavPassage else nil
	if passage ~= nil then
		passage.Open = not passage.Open
		self.Switches += 1
	end
end

function Doors.OnFixedUpdate(self: Doors, _dt: number)
	self.Ticks += 1
	if Input.IsActionPressed("Fire") then
		toggle(self, "/Inn/FrontDoor")
	end
	if Input.IsActionPressed("Jump") then
		toggle(self, "/Inn/BackDoor")
	end
	if Input.IsActionPressed("Attack") then
		toggle(self, "/Workshop/Door")
	end
	if self.CycleTicks > 0 and self.Ticks % self.CycleTicks == 0 then
		toggle(self, "/Shed/Door")
	end
end

return Script.Define("Doors", Doors)
