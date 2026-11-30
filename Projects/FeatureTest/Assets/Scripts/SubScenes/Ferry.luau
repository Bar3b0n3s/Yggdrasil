--!strict
-- SubScenes.scene's ferry (M50; Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3L; SubScenes.jsonl, IdSeed
-- 4701), the Source of the Distance anchor IslandA. On autopilot it sails back and forth along X between -Range and Range
-- at Speed, so island A loads and unloads on every crossing, which is the soak's loop. MoveX takes the helm for the rest
-- of the session, at HelmSpeed, and Fire asks for island B (SubScenes.replay, SubScenesReplay.jsonl, IdSeed 4702). A
-- suite case that sets Autopilot to false places the ferry itself.
export type Ferry = ScriptInstance & {
	Autopilot: boolean,
	Speed: number,
	HelmSpeed: number,
	Range: number,
	Heading: number,
	Calls: number,
}

local Ferry = {}

Ferry.Fields = {
	Autopilot = Field.Bool(true, { Tooltip = "Whether the ferry sails its crossing by itself" }),
	Speed = Field.Number(6, { Min = 0, Max = 50, Tooltip = "Metres per second on autopilot" }),
	HelmSpeed = Field.Number(8, { Min = 0, Max = 50, Tooltip = "Metres per second under MoveX" }),
	Range = Field.Number(24, { Min = 1, Max = 500, Tooltip = "How far from the origin along X the crossing turns back" }),
}

function Ferry.OnCreate(self: Ferry)
	self.Heading = 1
	self.Calls = 0
end

function Ferry.OnFixedUpdate(self: Ferry, dt: number)
	if Input.IsActionPressed("Fire") then
		local anchor = Scene.FindByPath("/IslandB")
		local subScene = if anchor then anchor.SubScene else nil
		if subScene then
			subScene:Load()
			self.Calls += 1
		end
	end
	local transform = self.Entity.Transform
	local at = transform.Translation
	local move = Input.GetAxis("MoveX")
	if move ~= 0 then
		self.Autopilot = false
		transform.Translation = at + vector.create(move * self.HelmSpeed * dt, 0, 0)
	elseif self.Autopilot then
		local x = at.x + self.Heading * self.Speed * dt
		if x >= self.Range then
			x = self.Range
			self.Heading = -1
		elseif x <= -self.Range then
			x = -self.Range
			self.Heading = 1
		end
		transform.Translation = vector.create(x, at.y, at.z)
	end
end

return Script.Define("Ferry", Ferry)
