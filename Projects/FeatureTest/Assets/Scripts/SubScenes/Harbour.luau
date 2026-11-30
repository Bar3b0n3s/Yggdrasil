--!strict
-- The behaviour on SubScenes.scene's anchors (M50; Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3L;
-- SubScenes.jsonl, IdSeed 4701). It journals the anchor's island being placed (OnSubSceneLoaded) and destroyed
-- (OnSubSceneUnloaded), and counts both. When the island is placed, it also casts a ray down onto the anchor's Center,
-- which the island's collider already answers in that tick; the SubScenes suite reads LastHit.
local Journal = require("./Journal")

export type Harbour = ScriptInstance & {
	Loads: number,
	Unloads: number,
	LastHit: string,
}

local Harbour = {}

function Harbour.OnCreate(self: Harbour)
	self.Loads = 0
	self.Unloads = 0
	self.LastHit = ""
end

function Harbour.OnSubSceneLoaded(self: Harbour)
	self.Loads += 1
	local anchor = self.Entity.SubScene :: SubScene
	local centre = self.Entity.Transform.WorldPosition + anchor.Center
	local hit = Physics.Raycast(centre + vector.create(0, 20, 0), vector.create(0, -1, 0), 40)
	self.LastHit = if hit then hit.Entity.Name else ""
	Journal.Record(`{self.Entity.Name}:loaded@{Time.GetTick()}`)
end

function Harbour.OnSubSceneUnloaded(self: Harbour)
	self.Unloads += 1
	Journal.Record(`{self.Entity.Name}:unloaded@{Time.GetTick()}`)
end

return Script.Define("Harbour", Harbour)
