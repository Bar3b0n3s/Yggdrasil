--!strict
-- AudioOcclusion.scene's parlour door (M72; ADR 0096 decision 3K; AudioOcclusion.jsonl, IdSeed 6901), on the DoorHinge, a
-- kinematic body whose child DoorLeaf is a Custom AudioOccluder: key O swings it open or shut over 32 ticks, turning the
-- hinge about +Y and writing the ParlourDoor portal's Openness as it goes (the door pattern: the portal on the frame, never
-- on the moving leaf). A suite case sets Target itself.
export type Doors = ScriptInstance & {
	Target: number,
	Swing: number,
	Portal: Entity?,
}

local SWING_TICKS = 32

local Doors = {}

Doors.Fields = {
	Target = Field.Number(0, { Min = 0, Max = 1, Tooltip = "Where the door swings to: 0 shut, 1 open" }),
}

function Doors.OnStart(self: Doors)
	self.Swing = 0
	self.Portal = Scene.FindByName("ParlourDoor")
end

function Doors.OnFixedUpdate(self: Doors)
	if Input.IsKeyPressed("O") then
		self.Target = if self.Target > 0.5 then 0 else 1
	end
	local swing = self.Swing
	if swing < self.Target then
		swing = math.min(swing + 1 / SWING_TICKS, self.Target)
	elseif swing > self.Target then
		swing = math.max(swing - 1 / SWING_TICKS, self.Target)
	end
	if swing == self.Swing then
		return
	end
	self.Swing = swing
	self.Entity.Transform.Rotation = Quat.AngleAxis(90 * swing, vector.create(0, 1, 0))
	local portal = self.Portal
	if portal ~= nil then
		(portal.AudioPortal :: AudioPortal).Openness = swing
	end
end

return Script.Define("Doors", Doors)
