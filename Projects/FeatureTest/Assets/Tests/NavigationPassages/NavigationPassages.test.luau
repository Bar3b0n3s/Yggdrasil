--!strict
-- NavigationPassages.scene (M73; Docs/Decisions/0097-m73-doors-that-change-paths.md decision 3K; Ninth Bell's N04): a
-- town of an inn of two rooms with a front and a back door (Key "Inn"), a cellar's pit west of it reached by a ladder's
-- NavLink on a passage (Key "Cellar"), a workshop whose door is locked (Key "Workshop", Cost 2), a footbridge over the
-- stream (ClosedByObstacles) beside a pushable handcart (a Dynamic body with a Box NavObstacle) and a shed whose door the
-- Doors behaviour opens and closes every CycleTicks fixed steps, baked for the Citizen agent type with its passages
-- (NavigationPassages.jsonl, IdSeed 7001). The innkeeper runs an errand to the market (Errand.luau: IsReachable, then
-- FindPath under its NavAccess, re-planning in OnNavPassageChanged); the housekeeper (NavAccess Keys {"Workshop"},
-- AvoidPassages {Footbridge}) and the stationmaster (NavAccess Avoid {"Cellar"}) walk straight at the workshop's door
-- (Walker.luau); Doors.luau locks the front door on Fire, the back door on Jump and the workshop's on Attack. Every
-- NavPassage and NavAccess field is off its default somewhere (gate 1), their proxies are read and written (gate 4), and the
-- Navigation namespace's new functions, option keys and OnNavPassageChanged run (gates 2 and 3). The cases are N04's "How
-- the game will check it", the passages' rules and the brief's meddling verbs. NavigationPassagesReplay.jsonl (IdSeed 7002)
-- records NavigationPassages.replay through Record.NavigationPassages.

local SPEED = 2 -- the citizens' NavAgent MaxSpeed, metres per second
local TICK = 1 / 60

local function Find(path: string): Entity
	local entity = Scene.FindByPath(path)
	assert(entity, `NavigationPassages.scene has {path}`)
	return entity :: Entity
end

local function Passage(path: string): NavPassage
	return Find(path).NavPassage :: NavPassage
end

-- Whether `a` and `b` are equal: lists element by element (a list a proxy returns is a new table each read), other values
-- by Luau's equality.
local function Same(a: any, b: any): boolean
	if type(a) == "table" and type(b) == "table" then
		if #a ~= #b then
			return false
		end
		for index = 1, #a do
			if not Same(a[index], b[index]) then
				return false
			end
		end
		return true
	end
	return a == b
end

-- Reads `field` of a proxy, writes `value` through it and expects to read `value` back. Returns the value read before the
-- write.
local function RoundTrip(proxy: any, field: string, value: any): any
	local before = proxy[field]
	proxy[field] = value
	Test.Expect(Same(proxy[field], value), field .. " reads back what was written")
	return before
end

-- A path's length along its corners.
local function Length(path: { vector }): number
	local total = 0
	for index = 1, #path - 1 do
		total += vector.magnitude(path[index + 1] - path[index])
	end
	return total
end

-- The IDs of the passages a path crosses, in order.
local function Crossed(passages: { NavigationPassageCrossing }?): { string }
	local ids = {}
	for _, crossing in passages or {} do
		table.insert(ids, crossing.Passage.ID)
	end
	return ids
end

return Test.Suite("NavigationPassages", function()
	Test.Case("a NavPassage's Open, Key and ClosedByObstacles and a NavAccess's lists read and write through the proxies", function()
		local front = Passage("/Inn/FrontDoor")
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
		Test.ExpectEqual(Passage("/Stream/Footbridge").ClosedByObstacles, true, "the footbridge closes under the handcart")
		Test.ExpectEqual(Passage("/Ladder").Key, "Cellar", "the ladder's NavLink is on the cellar's passage")
		Test.ExpectEqual(Find("/Handcart").NavPassage, nil, "the handcart holds no passage")

		local housekeeper = Find("/Housekeeper").NavAccess :: NavAccess
		Test.ExpectEqual(RoundTrip(housekeeper, "Keys", { "Workshop", "Inn" })[1], "Workshop")
		Test.ExpectEqual(#RoundTrip(housekeeper, "Avoid", { "Cellar" }), 0)
		Test.ExpectEqual(RoundTrip(housekeeper, "AvoidPassages", { Find("/Inn/BackDoor") })[1].ID, Find("/Stream/Footbridge").ID)
		Test.Expect(not pcall(function()
			housekeeper.Keys = { "" }
		end), "an empty key is refused")
		local stationmaster = Find("/Stationmaster"):GetComponent("NavAccess") :: NavAccess
		Test.ExpectEqual(stationmaster.Avoid[1], "Cellar")
		Test.ExpectEqual(#stationmaster.Keys, 0)
	end)

	Test.Case("the front door locked, the innkeeper's errand takes the back door and arrives later", function()
		local innkeeper = Find("/Innkeeper")
		local errand = innkeeper:GetScript("Errand")
		local start = innkeeper.Transform.WorldPosition
		local front, back = Find("/Inn/FrontDoor"), Find("/Inn/BackDoor")
		-- Open, the errand's way leaves by the front door.
		local direct, reached, _, _, passages = Navigation.FindPath(start, errand.Goal, nil, { Access = innkeeper })
		Test.Expect(direct ~= nil and reached, "the market is reachable")
		Test.ExpectEqual(Crossed(passages)[1], front.ID, "the open front door is the way")
		local directLength = Length(direct :: { vector })
		;(front.NavPassage :: NavPassage).Open = false
		Test.WaitTicks(1)
		Test.ExpectEqual(Navigation.IsPassageOpen(front), false, "the sync closed it")
		Test.ExpectEqual(Navigation.IsPassageOpen(back), true)
		Test.WaitUntil(function()
			return errand.Arrived
		end, 1500)
		Test.Expect(not errand.Unreachable)
		Test.ExpectEqual(errand.Crossed[1], back.ID, "the errand took the back door")
		local around = Navigation.FindPath(start, errand.Goal, nil, { Access = innkeeper }) :: { vector }
		Test.Expect(Length(around) > directLength + 4, "the back door's way is longer")
		-- Later than the front door's way at the innkeeper's speed would have taken.
		Test.Expect((errand.ArrivedTick - errand.StartTick) * TICK > directLength / SPEED + 1, "it arrives late")
	end, { TimeoutTicks = 2400 })

	Test.Case("both inn doors locked, the errand is unreachable and its branch runs", function()
		local innkeeper = Find("/Innkeeper")
		local errand = innkeeper:GetScript("Errand")
		Passage("/Inn/FrontDoor").Open = false
		Passage("/Inn/BackDoor").Open = false
		local start = innkeeper.Transform.WorldPosition
		Test.WaitUntil(function()
			return errand.Started
		end, 120)
		Test.Expect(errand.Unreachable, "the errand's precondition failed: its branch")
		Test.ExpectEqual(Navigation.IsReachable(start, errand.Goal, nil, { Access = innkeeper }), false)
		local path, reached, _, cut = Navigation.FindPath(start, errand.Goal)
		Test.Expect(path ~= nil and not reached and not cut, "no way: not reached, not cut")
		-- The inn's key passes both.
		Test.ExpectEqual(Navigation.IsReachable(start, errand.Goal, nil, { Keys = { "Inn" } }), true)
		Test.WaitTicks(30)
		Test.Expect(innkeeper.Transform.WorldPosition.x < -2, "the innkeeper stays in the inn")
		-- Unlocking the back door tells the errand, which plans again and goes.
		local replans = errand.Replans
		Passage("/Inn/BackDoor").Open = true
		Test.WaitTicks(1)
		Test.Expect(errand.Replans > replans and not errand.Unreachable, "OnNavPassageChanged re-planned the errand")
		Test.WaitUntil(function()
			return errand.Arrived
		end, 1500)
	end, { TimeoutTicks = 2400 })

	Test.Case("the housekeeper walks through the locked workshop door and the stationmaster stops at it", function()
		local housekeeper, stationmaster = Find("/Housekeeper"), Find("/Stationmaster")
		local inside = vector.create(7, 0, -9)
		Test.ExpectEqual(Navigation.IsReachable(housekeeper.Transform.WorldPosition, inside, nil, { Access = housekeeper }), true)
		Test.ExpectEqual(Navigation.IsReachable(stationmaster.Transform.WorldPosition, inside, nil, { Access = stationmaster }), false)
		Test.WaitUntil(function()
			return housekeeper:GetScript("Walker").Arrived
		end, 900)
		Test.Expect(housekeeper.Transform.WorldPosition.z < -7.5, "the housekeeper is in the workshop")
		Test.WaitTicks(400)
		Test.Expect(not stationmaster:GetScript("Walker").Arrived)
		Test.Expect(stationmaster.Transform.WorldPosition.z > -6, "the stationmaster stopped at the locked door")
	end, { TimeoutTicks = 2400 })

	Test.Case("a handcart pushed onto the footbridge closes it, and pushed off opens it again", function()
		local bridge = Find("/Stream/Footbridge")
		local north, station = vector.create(3, 0, 5), vector.create(3, 0, 11)
		Test.ExpectEqual(Navigation.IsPassageOpen(bridge), true)
		Test.ExpectEqual(Navigation.IsReachable(north, station), true)
		local cart = Find("/Handcart")
		cart.Transform.WorldPosition = vector.create(3, 0.5, 7.5)
		Test.WaitTicks(2)
		Test.ExpectEqual(Navigation.IsPassageOpen(bridge), false, "the cart covers the footbridge")
		Test.ExpectEqual(Navigation.IsReachable(north, station), false)
		Test.ExpectEqual((bridge.NavPassage :: NavPassage).Open, true, "its Open is unchanged")
		cart.Transform.WorldPosition = vector.create(8, 0.5, 5)
		Test.WaitTicks(2)
		Test.ExpectEqual(Navigation.IsPassageOpen(bridge), true, "the cart moved off")
		Test.ExpectEqual(Navigation.IsReachable(north, station), true)
		-- The housekeeper avoids the footbridge by name, open or not.
		Test.ExpectEqual(Navigation.IsReachable(north, station, nil, { Access = Find("/Housekeeper") }), false)
		Test.ExpectEqual(Navigation.IsReachable(north, station, nil, { AvoidPassages = { bridge } }), false)
	end)

	Test.Case("the ladder's passage closes its link, and the cellar's key opens it", function()
		local strip, cellar = vector.create(-11, 0, 1), vector.create(-14, -2.5, 0)
		local ladder = Find("/Ladder")
		local path, reached, links, _, passages = Navigation.FindPath(strip, cellar)
		Test.Expect(reached and links ~= nil and links[1].Kind == "Ladder", "down the ladder")
		Test.ExpectEqual(Crossed(passages)[1], ladder.ID)
		Test.Expect(#(path :: { vector }) >= 2)
		Test.ExpectEqual(Navigation.IsReachable(strip, cellar, nil, { Access = Find("/Stationmaster") }), false, "the stationmaster keeps off it")
		Passage("/Ladder").Open = false
		Test.WaitTicks(1)
		Test.ExpectEqual(Navigation.IsReachable(strip, cellar), false, "the ladder moved away")
		Test.ExpectEqual(Navigation.IsReachable(strip, cellar, nil, { Keys = { "Cellar" } }), true)
		Test.ExpectEqual(Navigation.IsReachable(strip, cellar, nil, { Keys = { "Cellar" }, Avoid = { "Cellar" } }), false)
		local raycast = Navigation.Raycast(strip, vector.create(-8, 0, 1), nil, { Keys = { "Cellar" } })
		Test.Expect(raycast ~= nil)
		Test.Expect(Navigation.RandomPoint(strip, 1.5, nil, Random.New(7), { Keys = { "Cellar" } }) ~= nil)
		Test.Expect(not pcall(function()
			return Navigation.ClosestPoint(strip, nil, nil, { Keys = { "Cellar" } } :: any)
		end), "ClosestPoint locates: it refuses the passage keys")
	end)

	Test.Case("OnNavPassageChanged tells every behaviour of a change of open state or key, in the passage table's order", function()
		local log = Find("/Town"):GetScript("PassageLog")
		local front, workshop = Find("/Inn/FrontDoor"), Find("/Workshop/Door")
		Test.WaitTicks(1)
		local before = log.Count
		;(front.NavPassage :: NavPassage).Open = false
		;(workshop.NavPassage :: NavPassage).Key = "Spare"
		Test.WaitTicks(1)
		Test.ExpectEqual(log.Count, before + 2, "two changes, one event each")
		local first, second = log.Entries[(before % 8) + 1], log.Entries[((before + 1) % 8) + 1]
		local ordered = if front.ID < workshop.ID then { front, workshop } else { workshop, front }
		Test.ExpectEqual(first.Passage, ordered[1].ID, "in the passage table's (UUID) order")
		Test.ExpectEqual(second.Passage, ordered[2].ID)
		Test.ExpectEqual(if first.Passage == front.ID then first.Open else second.Open, false, "the front door closed")
		Test.ExpectEqual(if first.Passage == workshop.ID then first.Open else second.Open, false, "the workshop's key changed, still locked")
		-- No change, no event.
		Test.WaitTicks(2)
		Test.ExpectEqual(log.Count, before + 2)
	end)
end)
