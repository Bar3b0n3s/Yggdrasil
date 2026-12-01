--!strict
-- Riding.scene's Cartographer (Docs/Decisions/0075-m55-riding-and-seating.md decision 3I; Skerries' brief S13), played by
-- keys: on foot W, A, S and D walk it north, west, south and east at WalkSpeed and Space jumps; E within Reach of the
-- buggy's Seat sits it there by the seating recipe (./Seating, the luau-gameplay skill's), where W is the throttle and S the
-- brake, and E again stands it at the first free of the buggy's exit points.
local Seating = require("./Seating")

export type Cartographer = ScriptInstance & {
	WalkSpeed: number,
	JumpSpeed: number,
	Reach: number,
	Clearance: number,
	Kept: { [string]: any }?,
}

local Cartographer = {}

Cartographer.Fields = {
	WalkSpeed = Field.Number(3, { Min = 0 }),
	JumpSpeed = Field.Number(3, { Min = 0 }),
	Reach = Field.Number(2.5, { Min = 0 }),
	Clearance = Field.Number(0.05, { Min = 0 }),
}

local function key(name: Key): number
	return if Input.IsKeyDown(name) then 1 else 0
end

local function buggy(): Entity
	return Scene.FindByPath("/Buggy") :: Entity
end

function Cartographer.OnCreate(self: Cartographer)
	self.Kept = nil
end

function Cartographer.OnFixedUpdate(self: Cartographer, dt: number)
	local kept = self.Kept
	if kept ~= nil then
		-- Seated: the keys drive the buggy until E stands the cartographer.
		local vehicle = buggy().WheeledVehicle :: WheeledVehicle
		vehicle.Throttle = key("W")
		vehicle.Brake = key("S")
		if Input.IsKeyPressed("E") then
			local exits = {
				Scene.FindByPath("/Buggy/ExitLeft") :: Entity,
				Scene.FindByPath("/Buggy/ExitRight") :: Entity,
				Scene.FindByPath("/Buggy/ExitBack") :: Entity,
			}
			if Seating.Stand(self.Entity, exits, kept, self.Clearance) then
				self.Kept = nil
				vehicle.Throttle = 0
				vehicle.Brake = 1
			end
		end
		return
	end
	local controller = self.Entity.CharacterController
	if controller == nil then
		return
	end
	local seat = Scene.FindByPath("/Buggy/Seat") :: Entity
	if Input.IsKeyPressed("E") then
		local apart = seat.Transform.WorldPosition - self.Entity.Transform.WorldPosition
		if vector.magnitude(vector.create(apart.x, 0, apart.z)) <= self.Reach then
			self.Kept = Seating.Sit(self.Entity, seat)
			return
		end
	end
	local walk = vector.create(key("D") - key("A"), 0, key("S") - key("W"))
	if walk ~= vector.zero then
		walk = vector.normalize(walk) * self.WalkSpeed
	end
	if Input.IsKeyPressed("Space") and controller:IsGrounded() then
		walk += vector.create(0, self.JumpSpeed, 0)
	end
	controller:Move(walk)
end

return Script.Define("Cartographer", Cartographer)
