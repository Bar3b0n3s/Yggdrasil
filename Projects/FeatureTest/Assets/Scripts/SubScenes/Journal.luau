--!strict
-- The shared journal of SubScenes.scene (M50; Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3L;
-- SubScenes.jsonl, IdSeed 4701). Harbour, on the anchors, appends "<anchor>:loaded@<tick>" and "<anchor>:unloaded@<tick>";
-- Islander, on the islands' scripted entities, appends "<anchor>/<label>:start@<tick>" and "<anchor>/<label>:destroy@<tick>".
-- The SubScenes suite reads the journal to compare the order of an island's callbacks with its anchor's. Module state
-- lives in the scene's VM, which the suite shares, so a new session starts an empty journal. The journal keeps only the
-- latest Capacity entries, in a ring: the suite reads at most 4 entries after its cursor, and the 2 the session's start
-- records from 0, which 8 hold. Every entry is a new string, so the ring is small enough to wrap within the ferry's
-- first two round trips (4 entries each 1,024-tick crossing), before a soak's reference window opens: a ring of 256
-- never wrapped in a 10,000-tick soak, and its strings pinned a page of the script heap each crossing (phase 12's
-- landing, Docs/Decisions/0085-phase-12-setup.md, the landing's amendment).
local Journal = {}

Journal.Capacity = 8

local ring: { string } = {}
local total = 0

function Journal.Record(entry: string)
	total += 1
	ring[(total - 1) % Journal.Capacity + 1] = entry
end

-- How many entries were recorded so far: a cursor for Since.
function Journal.Count(): number
	return total
end

-- The entries recorded after `cursor`, oldest first. Raises an error when the ring has already dropped one of them.
function Journal.Since(cursor: number): { string }
	if cursor < total - Journal.Capacity then
		error(`Journal: the entries after cursor {cursor} were dropped; only the latest {Journal.Capacity} are kept`)
	end
	local entries: { string } = {}
	for index = cursor + 1, total do
		table.insert(entries, ring[(index - 1) % Journal.Capacity + 1])
	end
	return entries
end

return Journal
