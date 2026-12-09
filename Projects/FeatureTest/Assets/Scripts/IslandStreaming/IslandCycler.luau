--!strict
-- IslandStreaming.scene's cycler (M65; Docs/Decisions/0087-m65-island-streaming.md decisions 3K and 6; IslandStreaming.jsonl,
-- IdSeed 6201), the soak's subject. On autopilot it asks for Skerry's island at every tick that Period divides (the
-- first at tick Period) and lets it go at the tick LetGo after, so the island is Preparing for the anchor's
-- ActivationDelayTicks (30), Loaded until LetGo (100) and away for the rest of each Period (125 ticks). 125 divides the
-- soak's sample interval of 250 ticks (Scripts/Lib/hardening.py's SOAK_SAMPLE_INTERVAL), so every sample finds the island
-- at the same phase and the soak's growth rule compares like with like. A suite case that sets Autopilot to false drives
-- the anchor itself.
export type IslandCycler = ScriptInstance & {
	Autopilot: boolean,
	Period: number,
	LetGo: number,
	Requests: number,
	Releases: number,
	Anchor: Entity?,
}

local IslandCycler = {}

IslandCycler.Fields = {
	Autopilot = Field.Bool(true, { Tooltip = "Whether it cycles Skerry's island by itself" }),
	Period = Field.Number(125, { Min = 2, Max = 10000, Tooltip = "Ticks from one request to the next: a divisor of the soak's 250-tick sample interval" }),
	LetGo = Field.Number(100, { Min = 1, Max = 10000, Tooltip = "Ticks from a request to the unload, after the activation" }),
}

function IslandCycler.OnCreate(self: IslandCycler)
	self.Requests = 0
	self.Releases = 0
end

function IslandCycler.OnStart(self: IslandCycler)
	self.Anchor = Scene.FindByPath("/Skerry")
end

function IslandCycler.OnFixedUpdate(self: IslandCycler, _dt: number)
	local anchor = self.Anchor
	if not self.Autopilot or anchor == nil then
		return
	end
	local subScene = anchor.SubScene :: SubScene
	local tick = Time.GetTick()
	local phase = tick % self.Period
	if tick > 0 and phase == 0 and subScene.State == "Unloaded" then
		subScene:Load()
		self.Requests += 1
	elseif phase == self.LetGo and subScene.State == "Loaded" then
		subScene:Unload()
		self.Releases += 1
	end
end

return Script.Define("IslandCycler", IslandCycler)
