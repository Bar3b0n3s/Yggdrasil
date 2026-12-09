--!strict
-- IslandStreaming.scene's boat (M65; Docs/Decisions/0087-m65-island-streaming.md decision 3K; IslandStreaming.jsonl, IdSeed 6201).
-- MoveX sails it along X at Speed, and Fire asks for both islands (SubScene:Load on Skerry and Reef), which
-- IslandStreaming.replay's planned input does (IslandStreamingReplay.jsonl, IdSeed 6202).
export type IslandPilot = ScriptInstance & {
	Speed: number,
	Calls: number,
	Skerry: Entity?,
	Reef: Entity?,
}

local IslandPilot = {}

IslandPilot.Fields = {
	Speed = Field.Number(8, { Min = 0, Max = 50, Tooltip = "Metres per second under MoveX" }),
}

function IslandPilot.OnCreate(self: IslandPilot)
	self.Calls = 0
end

function IslandPilot.OnStart(self: IslandPilot)
	self.Skerry = Scene.FindByPath("/Skerry")
	self.Reef = Scene.FindByPath("/Reef")
end

local function load(anchor: Entity?)
	local subScene = if anchor then anchor.SubScene else nil
	if subScene then
		subScene:Load()
	end
end

function IslandPilot.OnFixedUpdate(self: IslandPilot, dt: number)
	if Input.IsActionPressed("Fire") then
		load(self.Skerry)
		load(self.Reef)
		self.Calls += 1
	end
	local move = Input.GetAxis("MoveX")
	if move ~= 0 then
		local transform = self.Entity.Transform
		transform.Translation = transform.Translation + vector.create(move * self.Speed * dt, 0, 0)
	end
end

return Script.Define("IslandPilot", IslandPilot)
