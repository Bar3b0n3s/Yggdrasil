--!strict
-- The behaviour on IslandStreaming.scene's anchors (M65; Docs/Decisions/0087-m65-island-streaming.md decision 3K;
-- IslandStreaming.jsonl, IdSeed 6201). It counts its island's placements (OnSubSceneLoaded) and unloads
-- (OnSubSceneUnloaded), notes the tick of the last placement, and at each placement casts a ray down onto the anchor,
-- which the island's collider already answers in that tick. The IslandStreaming suite and IslandStreaming.replay read
-- them.
export type IslandHarbour = ScriptInstance & {
	Loads: number,
	Unloads: number,
	LoadedAt: number,
	LastHit: string,
}

local IslandHarbour = {}

function IslandHarbour.OnCreate(self: IslandHarbour)
	self.Loads = 0
	self.Unloads = 0
	self.LoadedAt = -1
	self.LastHit = ""
end

function IslandHarbour.OnSubSceneLoaded(self: IslandHarbour)
	self.Loads += 1
	self.LoadedAt = Time.GetTick()
	local above = self.Entity.Transform.WorldPosition + vector.create(0, 50, 0)
	local hit = Physics.Raycast(above, vector.create(0, -1, 0), 100)
	self.LastHit = if hit then hit.Entity.Name else ""
end

function IslandHarbour.OnSubSceneUnloaded(self: IslandHarbour)
	self.Unloads += 1
end

return Script.Define("IslandHarbour", IslandHarbour)
