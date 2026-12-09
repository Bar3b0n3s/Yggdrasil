--!strict
-- The scripted entity of IslandStreaming/TerrainIsland.scene (M65; Docs/Decisions/0087-m65-island-streaming.md decision 3K;
-- IslandStreaming.jsonl, IdSeed 6201). When its island starts it notes the tick and looks the island's Shore up by name,
-- as a game's island scripts look their entities up: the placement updates the name index entity by entity.
export type IslandKeeper = ScriptInstance & {
	StartedAt: number,
	FoundShore: boolean,
}

local IslandKeeper = {}

function IslandKeeper.OnCreate(self: IslandKeeper)
	self.StartedAt = -1
	self.FoundShore = false
end

function IslandKeeper.OnStart(self: IslandKeeper)
	self.StartedAt = Time.GetTick()
	self.FoundShore = Scene.FindByName("Shore") ~= nil
end

return Script.Define("IslandKeeper", IslandKeeper)
