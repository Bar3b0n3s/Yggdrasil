--!strict
-- NavigationCrowd.scene (M62; Docs/Decisions/0083-m62-wildlife-crowds.md decision 3J): a 56 m by 40 m strand above a
-- beach sloping 10 degrees into the sea under a HeightBands NavModifier, baked from the Default layer alone for two agent
-- types, Crab and Goat (NavigationCrowd.jsonl, IdSeed 5901), so the parked Buggy's Static body on the Track layer stays
-- out of the mesh. Sixty crabs (Engine agents above the tide's MinY, CrabFlee.luau) flee the Cartographer (a
-- CharacterController walked by MoveX and MoveY, Cartographer.luau, with a cylinder NavObstacle); three goats (Character
-- agents, HerdGoat.luau) walk round the Buggy's box NavObstacle by Navigation.FindPath {AroundObstacles = true}; the
-- Watcher reports its velocity (Move Report) and the Stray walks without Avoidance. Every NavAgent and NavObstacle field
-- is off its default somewhere, with both shapes and the three moves (gates 1 and 1b); the proxies and their shortcuts
-- are read and written (gates 2 and 4). NavigationCrowdReplay.jsonl (IdSeed 5902) records NavigationCrowd.replay
-- through Record.NavigationCrowd.
local CRABS = 60
local CRAB_RADIUS = 0.2 -- the Crab agent type's, which the crabs take (their Radius is 0)
local TIDE = -0.75
local TOLERANCE = 0.001 -- metres: the float rounding of the separated positions
local BUGGY = vector.create(0, 0, -16)
local BUGGY_HALF_X = 1.2
local BUGGY_HALF_Z = 2

local function Find(path: string): Entity
	local entity = Scene.FindByPath(path)
	assert(entity, `NavigationCrowd.scene has {path}`)
	return entity :: Entity
end

local function Flat(value: vector): vector
	return vector.create(value.x, 0, value.z)
end

-- Reads `field` of a proxy, writes `value` through it and expects to read `value` back (within `epsilon` for numbers
-- and vectors when given). Returns the value read before the write.
local function RoundTrip(proxy: any, field: string, value: any, epsilon: number?): any
	local before = proxy[field]
	proxy[field] = value
	if epsilon ~= nil then
		Test.ExpectNear(proxy[field], value, epsilon, field .. " reads back what was written")
	else
		Test.ExpectEqual(proxy[field], value, field .. " reads back what was written")
	end
	return before
end

-- Whether a point lies inside the Buggy's box in XZ (it is not turned).
local function InsideBuggy(point: vector): boolean
	local offset = point - BUGGY
	return math.abs(offset.x) < BUGGY_HALF_X and math.abs(offset.z) < BUGGY_HALF_Z
end

-- Whether a path's segments cross the Buggy's box, sampled every 5 cm.
local function CrossesBuggy(path: { vector }): boolean
	for index = 1, #path - 1 do
		local from, to = path[index], path[index + 1]
		local steps = math.max(1, math.ceil(vector.magnitude(Flat(to - from)) / 0.05))
		for step = 0, steps do
			if InsideBuggy(from + (to - from) * (step / steps)) then
				return true
			end
		end
	end
	return false
end

local function Crabs(): { Entity }
	local crabs: { Entity } = {}
	for index = 1, CRABS do
		crabs[index] = Find(string.format("/Crabs/Crab%02d", index))
	end
	return crabs
end

return Test.Suite("NavigationCrowd", function()
	Test.Case("every NavAgent and NavObstacle field reads and writes through the proxies, and Velocity is the engine's", function()
		local watcher = Find("/Watcher")
		local agent = watcher.NavAgent :: NavAgent
		Test.WaitTicks(2)
		Test.Expect(agent.Velocity.x > 0, "the engine wrote the Watcher's Velocity")
		Test.Expect(not pcall(function()
			(agent :: any).Velocity = vector.zero
		end), "Velocity is the engine's")
		Test.ExpectEqual(RoundTrip(agent, "AgentType", "Crab"), "Goat")
		Test.ExpectEqual(RoundTrip(agent, "Radius", 0.3, 1e-6), 0, "the Watcher takes its agent type's radius")
		Test.ExpectEqual(RoundTrip(agent, "MaxSpeed", 2.5, 1e-6), 2)
		Test.ExpectEqual(RoundTrip(agent, "MaxAcceleration", 8, 1e-6), 4)
		Test.ExpectEqual(RoundTrip(agent, "DesiredVelocity", vector.create(0, 0, -1), 1e-6), vector.create(1.5, 0, 0))
		Test.ExpectEqual(RoundTrip(agent, "Avoidance", false), true)
		Test.ExpectEqual(RoundTrip(agent, "Priority", 70), 50)
		Test.ExpectEqual(RoundTrip(agent, "Move", "Character"), "Report")
		Test.ExpectEqual(RoundTrip(agent, "MinY", TIDE, 1e-6), -1e9)
		Test.Expect(not pcall(function()
			(agent :: any).Move = "Teleport"
		end), "a Move outside NavAgentMove is refused")
		Test.Expect(not pcall(function()
			agent.MaxSpeed = math.huge
		end), "a non-finite MaxSpeed is refused")
		Test.ExpectEqual((watcher:GetComponent("NavAgent") :: NavAgent).Priority, 70, "GetComponent reads the same agent")

		local buggy = Find("/Buggy").NavObstacle :: NavObstacle
		Test.ExpectEqual(RoundTrip(buggy, "HalfExtents", vector.create(1, 0.5, 1.5), 1e-6), vector.create(1.2, 0.75, 2))
		Test.ExpectEqual(RoundTrip(buggy, "Shape", "Cylinder"), "Box")
		Test.ExpectEqual(RoundTrip(buggy, "Radius", 1.5, 1e-6), 0.5)
		Test.ExpectEqual(RoundTrip(buggy, "Height", 2.5, 1e-6), 2)
		Test.Expect(not pcall(function()
			(buggy :: any).Shape = "Cone"
		end), "a Shape outside NavObstacleShape is refused")
		local cylinder = Find("/Cartographer"):GetComponent("NavObstacle") :: NavObstacle
		Test.ExpectEqual(cylinder.Shape, "Cylinder")
		Test.ExpectNear(cylinder.Radius, 0.45, 1e-6)
		Test.ExpectNear(cylinder.Height, 3, 1e-6)
		Test.ExpectEqual(Find("/Crabs").NavAgent, nil, "the crabs' group is not an agent")
	end)

	Test.Case("sixty crabs scatter from the walking Cartographer, their centres never closer than the sum of their radii over 600 ticks", function()
		local crabs = Crabs()
		local starts: { vector } = {}
		for index, crab in crabs do
			starts[index] = crab.Transform.WorldPosition
		end
		local cartographer = Find("/Cartographer")
		local from = cartographer.Transform.WorldPosition
		Test.InjectAction("MoveX", nil, 1)
		local closest = math.huge
		local lowest = math.huge
		local points: { vector } = {}
		for _ = 1, 600 do
			Test.WaitTicks(1)
			for index, crab in crabs do
				local point = crab.Transform.WorldPosition
				points[index] = point
				lowest = math.min(lowest, point.y)
			end
			for first = 1, CRABS - 1 do
				local point = points[first]
				for second = first + 1, CRABS do
					local offset = points[second] - point
					closest = math.min(closest, offset.x * offset.x + offset.z * offset.z)
				end
			end
		end
		Test.InjectAction("MoveX", nil, 0)
		Test.Expect(math.sqrt(closest) >= 2 * CRAB_RADIUS - TOLERANCE, `the closest two crabs came {math.sqrt(closest)} m apart`)
		Test.Expect(lowest >= TIDE - TOLERANCE, "no crab walked below the tide")
		Test.Expect(cartographer.Transform.WorldPosition.x > from.x + 20, "the Cartographer walked the strand")
		local scattered = 0
		for index, crab in crabs do
			if vector.magnitude(Flat(crab.Transform.WorldPosition - starts[index])) > 1 then
				scattered += 1
			end
		end
		Test.Expect(scattered >= 10, `{scattered} crabs scattered more than a metre`)
	end, { TimeoutTicks = 700 })

	Test.Case("a goat walks round the parked Buggy to its goal behind it by FindPath AroundObstacles, never entering the box", function()
		local goat = Find("/Herd/Goat")
		local herd = goat:GetScript("HerdGoat")
		local goal: vector = herd.Goal
		local start = goat.Transform.WorldPosition
		local straight, reaches = Navigation.FindPath(start, goal, "Goat")
		assert(straight, "both ends are on the Goat's mesh")
		Test.ExpectEqual(reaches, true)
		Test.Expect(CrossesBuggy(straight), "the Buggy is not in the mesh: the plain path crosses it")
		local path, complete, crossings, cut = Navigation.FindPath(start, goal, "Goat", { AroundObstacles = true })
		assert(path, "both ends are on the Goat's mesh")
		Test.ExpectEqual(complete, true, "the detour reaches the goal")
		Test.ExpectEqual(crossings, nil, "the strand has no link")
		Test.ExpectEqual(cut, false, "a complete path is not cut")
		Test.Expect(not CrossesBuggy(path), "AroundObstacles goes round the Buggy")
		local entered = false
		Test.WaitUntil(function(): boolean
			entered = entered or InsideBuggy(goat.Transform.WorldPosition)
			return herd.Arrived
		end, 800)
		Test.Expect(not entered, "the goat never entered the Buggy's box")
		Test.Expect(vector.magnitude(Flat(goat.Transform.WorldPosition - goal)) < 0.6, "the goat stands at its goal behind the Buggy")
		Test.Expect(herd.Complete and not herd.Cut, "its last path reached the goal and was not cut")
	end, { TimeoutTicks = 900 })

	Test.Case("the Watcher's Velocity changes while it stands, and the Stray walks its desired velocity without avoiding", function()
		local watcher = Find("/Watcher")
		local position = watcher.Transform.WorldPosition
		local agent = watcher.NavAgent :: NavAgent
		Test.WaitTicks(4)
		local early = agent.Velocity
		Test.WaitTicks(60)
		Test.Expect(early.x > 0 and early.x < 1, "the Watcher's Velocity is still turning toward its desired velocity")
		Test.ExpectNear(agent.Velocity, vector.create(1.5, 0, 0), 1e-4, "then it reports its desired velocity")
		Test.ExpectEqual(watcher.Transform.WorldPosition, position, "a Report agent never moves")

		-- The Watcher, half a metre ahead and 0.1 m beside the Stray's line, well within both radii: an avoiding agent would
		-- steer round it and the separation would push it aside along -X; the Stray, without Avoidance, walks straight
		-- through it.
		local stray = Find("/Stray")
		local from = stray.Transform.WorldPosition
		watcher.Transform.Translation = from + vector.create(0.1, 0, -0.5)
		local walker = stray.NavAgent :: NavAgent
		Test.ExpectEqual(walker.Avoidance, false)
		walker.DesiredVelocity = vector.create(0, 0, -1)
		Test.WaitTicks(64)
		Test.ExpectNear(walker.Velocity, vector.create(0, 0, -1), 1e-4, "the Stray walks at its desired velocity")
		local moved = stray.Transform.WorldPosition - from
		Test.ExpectNear(moved.z, -1, 0.05, "about a metre in 64 steps at 1 m/s")
		Test.ExpectNear(moved.x, 0, 1e-4, "it walks straight through the Watcher")
	end)
end)
