--!strict
-- NavigationPassages.scene (M73; Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3K; Ninth Bell's N04): a
-- town of an inn of two rooms with a front and a back door (Key "Inn"), a cellar's pit west of it reached by a ladder's
-- NavLink on a passage (Key "Cellar"), a workshop whose door is locked (Key "Workshop", Cost 2) and a footbridge over the
-- stream (ClosedByObstacles) beside a pushable handcart (a Dynamic body with a Box NavObstacle), baked for the Citizen
-- agent type with its passages (NavigationPassages.jsonl, IdSeed 7001). Every NavPassage field is off its default
-- somewhere (gate 1), and the proxy's fields are read and written (gate 4).

local function Find(path: string): Entity
	local entity = Scene.FindByPath(path)
	assert(entity, `NavigationPassages.scene has {path}`)
	return entity :: Entity
end

-- Reads `field` of a proxy, writes `value` through it and expects to read `value` back. Returns the value read before the
-- write.
local function RoundTrip(proxy: any, field: string, value: any): any
	local before = proxy[field]
	proxy[field] = value
	Test.ExpectEqual(proxy[field], value, field .. " reads back what was written")
	return before
end

return Test.Suite("NavigationPassages", function()
	Test.Case("a NavPassage's Open, Key and ClosedByObstacles read and write through the proxy, its box and cost stay the bake's", function()
		local front = Find("/Inn/FrontDoor").NavPassage :: NavPassage
		Test.ExpectEqual(RoundTrip(front, "Open", false), true)
		Test.ExpectEqual(RoundTrip(front, "Key", "Spare"), "Inn")
		Test.ExpectEqual(RoundTrip(front, "ClosedByObstacles", true), false)
		Test.Expect(not pcall(function()
			front.Key = string.rep("k", 33)
		end), "a Key longer than 32 bytes is refused")
		Test.ExpectEqual(front.Key, "Spare", "a refused Key leaves the last one")
		-- HalfExtents and Cost are the bake's input, which a write would not change until a rebake: scripts never see them.
		Test.Expect(not pcall(function()
			return (front :: any).HalfExtents
		end), "HalfExtents is not a script field")
		Test.Expect(not pcall(function()
			(front :: any).Cost = 3
		end), "Cost is not a script field")

		local workshop = Find("/Workshop/Door"):GetComponent("NavPassage") :: NavPassage
		Test.ExpectEqual(workshop.Open, false, "the workshop's door is locked")
		Test.ExpectEqual(workshop.Key, "Workshop")
		Test.ExpectEqual((Find("/Stream/Footbridge").NavPassage :: NavPassage).ClosedByObstacles, true, "the footbridge closes under the handcart")
		Test.ExpectEqual((Find("/Ladder").NavPassage :: NavPassage).Key, "Cellar", "the ladder's NavLink is on the cellar's passage")
		Test.ExpectEqual(Find("/Handcart").NavPassage, nil, "the handcart holds no passage")
	end)
end)
