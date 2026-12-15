--!strict
-- NavigationPassages.scene's log of OnNavPassageChanged (M73; Docs/Decisions/0097-m73-doors-that-change-paths.md decision
-- 3K): Count events so far, the last eight in a ring (Entries[(n - 1) % 8 + 1] the n-th), each the passage's ID and whether
-- it is open, so the suite reads their order and a long play keeps a bounded table.
export type PassageEntry = {
	Passage: string,
	Open: boolean,
}

export type PassageLog = ScriptInstance & {
	Count: number,
	Entries: { PassageEntry },
}

local RING = 8

local PassageLog = {}

function PassageLog.OnCreate(self: PassageLog)
	self.Count = 0
	self.Entries = {}
end

function PassageLog.OnNavPassageChanged(self: PassageLog, passage: Entity, open: boolean)
	self.Entries[(self.Count % RING) + 1] = { Passage = passage.ID, Open = open }
	self.Count += 1
end

return Script.Define("PassageLog", PassageLog)
