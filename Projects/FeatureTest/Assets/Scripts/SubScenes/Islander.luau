--!strict
-- The behaviour on the scripted entities of SubScenes.scene's islands (M50;
-- Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3L; SubScenes.jsonl, IdSeed 4701). It journals
-- "<anchor>/<Label>:start@<tick>" at OnStart and "<anchor>/<Label>:destroy@<tick>" at OnDestroy. <anchor> is the SubScene
-- anchor its island was placed under, or "-" when the island is played alone.
local Journal = require("./Journal")

export type Islander = ScriptInstance & {
	Label: string,
	Anchor: string,
}

local Islander = {}

Islander.Fields = {
	Label = Field.String("", { Tooltip = "The name the journal records this entity under" }),
}

function Islander.OnCreate(self: Islander)
	self.Anchor = "-"
	local at = self.Entity:GetParent()
	while at ~= nil do
		if at.SubScene ~= nil then
			self.Anchor = at.Name
			break
		end
		at = at:GetParent()
	end
end

function Islander.OnStart(self: Islander)
	Journal.Record(`{self.Anchor}/{self.Label}:start@{Time.GetTick()}`)
end

function Islander.OnDestroy(self: Islander)
	Journal.Record(`{self.Anchor}/{self.Label}:destroy@{Time.GetTick()}`)
end

return Script.Define("Islander", Islander)
