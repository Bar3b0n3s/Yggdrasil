--!strict
-- Island scenes in one world, in every run mode (M50; Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3L;
-- SubScenes.jsonl, IdSeed 4701). SubScenes.scene, the world, holds:
-- - an Ocean, a Sky and a primary camera;
-- - the Ferry, the Source of the Distance anchor IslandA, on autopilot unless a case takes it;
-- - island A's far silhouette, IslandAProxy;
-- - three anchors, each with a Harbour behaviour (Harbour.luau):
--   - IslandA: Distance, Center (24, 0, 0), LoadDistance 30, UnloadDistance 36, ActivationDelayTicks 32, its Proxy the
--     silhouette;
--   - IslandB: Manual, ActivationDelayTicks 8;
--   - Landing: Manual with LoadOnStart, island B again, 40 m south.
-- Island A (SubScenes/IslandA.scene, 7 entities) is a Static port over a ground with a static collider, an Islander with
-- a looping AudioSource, and its own primary camera and Environment for playing alone. Island B (SubScenes/IslandB.scene,
-- 5 entities) is static rocks over a ledge with a collider, a Totem Islander with an AudioSource, and its own primary
-- camera. Each case starts the world afresh (Isolation "Case"). Three cases end with an anchor Preparing, Unloading or
-- Failed, so the scenes recorded at the cases' ends hold every SubSceneState (gate 1b).
local Support = require("../Api/Support")
local Journal = require("../../Scripts/SubScenes/Journal")

-- The entities each island's placement creates.
local IslandAEntities = 7
local IslandBEntities = 5
-- A ray down onto island A's ground, under IslandA's Center.
local Above = vector.create(24, 20, 0)
local Down = vector.create(0, -1, 0)

type Harbour = { Loads: number, Unloads: number, LastHit: string }

local function Anchor(name: string): SubScene
	return Support.Find(name).SubScene :: SubScene
end

local function Harbour(name: string): Harbour
	return Support.Find(name):GetScript() :: any
end

local function At(path: string): Entity
	local entity = Scene.FindByPath(path)
	if entity == nil then
		error(path .. " is not in the scene", 2)
	end
	return entity
end

-- Takes the ferry off its autopilot, so that the case places it.
local function TakeFerry(): Entity
	local ferry = Support.Find("Ferry")
	local helm = ferry:GetScript() :: any
	helm.Autopilot = false
	return ferry
end

-- The index of the first entry of `entries` that starts with `prefix`, or nil.
local function Find(entries: { string }, prefix: string): number?
	for index, entry in entries do
		if string.sub(entry, 1, #prefix) == prefix then
			return index
		end
	end
	return nil
end

return Test.Suite("SubScenes", function()
	Test.Case("a start island is placed and started with the world, its primary camera placed with Primary false", function()
		local landing = Anchor("Landing")
		Test.ExpectEqual(landing.Mode, "Manual")
		Test.Expect(landing.LoadOnStart, "Landing loads its island at the start")
		Test.ExpectEqual(landing.State, "Loaded", "LoadOnStart placed island B at the session's setup")
		Test.ExpectEqual(landing.ActivationTick, 0, "with the world, at tick 0")
		Test.ExpectEqual(Harbour("Landing").Loads, 1, "its OnSubSceneLoaded ran once")
		local entries = Journal.Since(0)
		local started = Find(entries, "Landing/Totem:start@")
		local loaded = Find(entries, "Landing:loaded@")
		Test.Expect(started ~= nil and loaded ~= nil and (started :: number) < (loaded :: number),
			`the island's OnStart runs before the anchor's OnSubSceneLoaded: {table.concat(entries, ", ")}`)
		Test.ExpectEqual((At("/Landing/Rocks").Static :: Static).Scope, "Subtree", "the island's static rocks, under the anchor")
		Test.Expect(Scene.FindByPath("/Landing/Rocks/Ledge") ~= nil, "with their ledge")
		Test.Expect(At("/Landing/Totem").AudioSource ~= nil, "and the Totem's AudioSource")
		Test.ExpectEqual((At("/Landing/Overlook").Camera :: Camera).Primary, false, "the island's primary camera is placed with Primary false")
		Test.ExpectEqual((Support.Find("Camera").Camera :: Camera).Primary, true, "and the world's camera stays primary")
		Test.ExpectEqual(Anchor("IslandA").State, "Unloaded")
		Test.ExpectEqual(Anchor("IslandB").State, "Unloaded")
		local stats = Application.GetStats()
		Test.ExpectEqual(stats.SubScenesLoaded, 1, "one anchor's island is loaded")
		Test.ExpectEqual(stats.SubSceneEntities, IslandBEntities, "its placement created island B's entities")

		-- The case ends with a load asked for: the recorded scene holds a Preparing anchor with its activation tick.
		local anchor = Anchor("IslandB")
		anchor:Load()
		Test.ExpectEqual(anchor.State, "Preparing")
		Test.ExpectEqual(anchor.ActivationTick, Time.GetTick() + 8, "the world's tick now plus ActivationDelayTicks")
	end)

	Test.Case("the Distance anchor places its island at its activation tick and destroys it beyond UnloadDistance", function()
		local ferry = TakeFerry()
		local anchor = Anchor("IslandA")
		local proxy = Support.Find("IslandAProxy")
		Test.ExpectEqual(anchor.Mode, "Distance")
		Test.ExpectEqual(anchor.Source, ferry)
		Test.ExpectEqual(anchor.Proxy, proxy)
		Test.ExpectEqual(anchor.State, "Unloaded")
		Test.Expect(proxy:IsActive(), "the silhouette stands while the island is away")
		local before = Scene.GetEntityCount()

		-- 24 m from the Center, inside LoadDistance (30 m): the next tick's SubScenes phase asks for the island.
		ferry.Transform.Translation = vector.create(0, 1, 0)
		Test.WaitTicks(1)
		Test.ExpectEqual(anchor.State, "Preparing")
		Test.ExpectEqual(anchor.ActivationDelayTicks, 32)
		local activation = anchor.ActivationTick
		Test.ExpectEqual(activation, Time.GetTick() + 32, "the activation tick the simulation fixes")
		Test.WaitTicks(31)
		Test.ExpectEqual(anchor.State, "Preparing", "one tick before the activation tick")
		Test.ExpectEqual(Physics.Raycast(Above, Down, 40), nil, "nothing to hit before the activation")
		Test.WaitTicks(1)
		Test.ExpectEqual(Time.GetTick(), activation)
		Test.ExpectEqual(anchor.State, "Loaded", "placed at its activation tick")
		Test.Expect(not proxy:IsActive(), "the silhouette is disabled while the island is loaded")
		Test.ExpectEqual(Scene.GetEntityCount(), before + IslandAEntities, "the island's entities joined the world")
		local stats = Application.GetStats()
		Test.ExpectEqual(stats.SubScenesLoaded, 2, "Landing's island and island A")
		Test.ExpectEqual(stats.SubSceneEntities, IslandBEntities + IslandAEntities)
		local hit = Physics.Raycast(Above, Down, 40)
		Test.Expect(hit ~= nil and hit.Entity.Name == "Ground", "a ray down onto the island hits its ground's collider")
		Test.ExpectEqual(Harbour("IslandA").LastHit, "Ground", "so did the loaded callback's, in the activation tick")
		Test.ExpectEqual(Harbour("IslandA").Loads, 1)
		Test.ExpectEqual((At("/IslandA/Port").Static :: Static).Scope, "Subtree", "the island's port is static scenery")
		Test.Expect(At("/IslandA/Islander").AudioSource ~= nil, "the Islander keeps its AudioSource")

		-- The world keeps its scene settings: the island's Environment is left out, its camera placed with Primary false.
		Test.ExpectEqual(At("/IslandA/Lighting").Environment, nil, "the island's Environment is left out")
		Test.ExpectEqual(#Scene.FindAllWithComponent("Environment"), 0, "the world has none of its own")
		Test.ExpectEqual(#Scene.FindAllWithComponent("Sky"), 1, "the world's Sky lights it")
		Test.ExpectEqual(#Scene.FindAllWithComponent("Water"), 1, "and the world's Ocean surrounds it")
		Test.ExpectEqual((At("/IslandA/Lookout").Camera :: Camera).Primary, false, "the island's camera is not primary")
		Test.ExpectEqual((Support.Find("Camera").Camera :: Camera).Primary, true)

		-- Between LoadDistance and UnloadDistance (35 m) the island stays.
		ferry.Transform.Translation = vector.create(-11, 1, 0)
		Test.WaitTicks(4)
		Test.ExpectEqual(anchor.State, "Loaded", "the island stays within UnloadDistance")
		-- Beyond UnloadDistance (44 m): the next tick's SubScenes phase destroys it.
		ferry.Transform.Translation = vector.create(-20, 1, 0)
		Test.WaitTicks(1)
		Test.ExpectEqual(anchor.State, "Unloaded")
		Test.ExpectEqual(anchor.ActivationTick, activation, "ActivationTick keeps the last load's tick")
		Test.Expect(proxy:IsActive(), "the silhouette stands again")
		Test.ExpectEqual(Scene.GetEntityCount(), before, "the island's entities left with it")
		Test.ExpectEqual(Harbour("IslandA").Unloads, 1)
		stats = Application.GetStats()
		Test.ExpectEqual(stats.SubScenesLoaded, 1)
		Test.ExpectEqual(stats.SubSceneEntities, IslandBEntities)
		Test.WaitTicks(1)
		Test.ExpectEqual(Scene.FindByPath("/IslandA/Port"), nil, "nothing of the island is left")
		Test.ExpectEqual(Physics.Raycast(Above, Down, 40), nil, "its collider went at the unload tick's destroy flush")
	end)

	Test.Case("a Distance request is cancelled when its Source leaves before the activation tick", function()
		local ferry = TakeFerry()
		local anchor = Anchor("IslandA")
		ferry.Transform.Translation = vector.create(0, 1, 0)
		Test.WaitTicks(1)
		Test.ExpectEqual(anchor.State, "Preparing")
		local activation = anchor.ActivationTick
		ferry.Transform.Translation = vector.create(-20, 1, 0)
		Test.WaitTicks(1)
		Test.ExpectEqual(anchor.State, "Unloaded", "beyond UnloadDistance the pending load is cancelled")
		Test.WaitUntil(function(): boolean
			return Time.GetTick() > activation
		end, 64)
		Test.ExpectEqual(anchor.State, "Unloaded")
		Test.ExpectEqual(Scene.FindByPath("/IslandA/Port"), nil, "nothing was placed")
		Test.ExpectEqual(Harbour("IslandA").Loads, 0)
		Test.Expect(Support.Find("IslandAProxy"):IsActive(), "the silhouette still stands")
	end)

	Test.Case("OnSubSceneLoaded follows the island's OnStart, OnSubSceneUnloaded precedes its OnDestroy, and a reload places the same ids", function()
		local anchor = Anchor("IslandB")
		local cursor = Journal.Count()
		anchor:Load()
		Test.ExpectEqual(anchor.State, "Preparing", "a load is asked for at once")
		local placed = Time.GetTick() + 8
		Test.ExpectEqual(anchor.ActivationTick, placed)
		anchor:Load()
		Test.ExpectEqual(anchor.ActivationTick, placed, "a second load changes nothing")
		Test.WaitTicks(8)
		Test.ExpectEqual(anchor.State, "Loaded")
		local id = At("/IslandB/Totem").ID
		Test.Expect(id ~= At("/Landing/Totem").ID, "the same island under another anchor has other ids")
		anchor:Unload()
		Test.ExpectEqual(anchor.State, "Unloading", "an unload is asked for at once")
		local released = Time.GetTick() + 1
		Test.WaitTicks(1)
		Test.ExpectEqual(anchor.State, "Unloaded", "the next SubScenes phase destroys the island")
		Test.WaitTicks(1)
		Test.ExpectEqual(Scene.FindByID(id), nil, "the island's ids are free again")
		local expected = {
			`IslandB/Totem:start@{placed}`,
			`IslandB:loaded@{placed}`,
			`IslandB:unloaded@{released}`,
			`IslandB/Totem:destroy@{released}`,
		}
		Test.ExpectEqual(table.concat(Journal.Since(cursor), ", "), table.concat(expected, ", "))
		Test.ExpectEqual(Harbour("IslandB").Loads, 1)
		Test.ExpectEqual(Harbour("IslandB").Unloads, 1)

		-- A reload places the same ids, so a world script's id of an island entity finds it again.
		anchor:Load()
		Test.WaitTicks(8)
		Test.ExpectEqual(anchor.State, "Loaded")
		Test.ExpectEqual(At("/IslandB/Totem").ID, id, "the same id by the same path")
		Test.Expect(Scene.FindByID(id) ~= nil, "the id resolves again")
		-- The case ends with an unload asked for: the recorded scene holds an Unloading anchor.
		anchor:Unload()
		Test.ExpectEqual(anchor.State, "Unloading")
	end)

	Test.Case("a load of an anchor without a Scene fails, and a later load retries", function()
		local anchor = Anchor("IslandB")
		local island = Support.RoundTrip(anchor, "Scene", nil) :: AssetRef
		anchor:Load()
		Test.ExpectEqual(anchor.State, "Preparing")
		Test.WaitTicks(1)
		Test.ExpectEqual(anchor.State, "Failed", "the first SubScenes phase after the request finds no scene")
		Test.ExpectEqual(Harbour("IslandB").Loads, 0)
		Test.ExpectEqual(Application.GetStats().SubScenesLoaded, 1, "only Landing's island is loaded")
		anchor:Unload()
		Test.ExpectEqual(anchor.State, "Failed", "an unload of a Failed anchor changes nothing")
		anchor.Scene = island
		anchor:Load()
		Test.ExpectEqual(anchor.State, "Preparing", "a load of a Failed anchor tries again")
		Test.WaitTicks(8)
		Test.ExpectEqual(anchor.State, "Loaded")
		Test.ExpectEqual(Harbour("IslandB").Loads, 1)
		anchor:Unload()
		Test.WaitTicks(1)
		Test.ExpectEqual(anchor.State, "Unloaded")
		-- The case ends Failed: the recorded scene holds a Failed anchor.
		anchor.Scene = nil
		anchor:Load()
		Test.WaitTicks(1)
		Test.ExpectEqual(anchor.State, "Failed")
	end)

	Test.Case("every SubScene field reads and writes through the proxy, and State and ActivationTick are the engine's", function()
		local anchor = Anchor("IslandB")
		local islandA = Assets.Load("Assets/Scenes/SubScenes/IslandA.scene") :: AssetRef
		local islandB = Assets.Load("Assets/Scenes/SubScenes/IslandB.scene") :: AssetRef
		Test.ExpectEqual(Support.RoundTrip(anchor, "Scene", islandA), islandB)
		Test.ExpectEqual(Support.RoundTrip(anchor, "Mode", "Distance"), "Manual")
		Test.ExpectEqual(Support.RoundTrip(anchor, "LoadOnStart", true), false)
		Test.ExpectEqual(Support.RoundTrip(anchor, "Source", Support.Find("Ferry")), nil)
		Test.ExpectEqual(Support.RoundTrip(anchor, "Center", vector.create(-24, 0, 6)), vector.zero)
		Test.ExpectEqual(Support.RoundTrip(anchor, "LoadDistance", 10), 500)
		Test.ExpectEqual(Support.RoundTrip(anchor, "UnloadDistance", 12.5), 600)
		Test.ExpectEqual(Support.RoundTrip(anchor, "ActivationDelayTicks", 16), 8)
		Test.ExpectEqual(Support.RoundTrip(anchor, "Proxy", Support.Find("IslandAProxy")), nil)
		Test.ExpectEqual(anchor.State, "Unloaded")
		Test.ExpectEqual(anchor.ActivationTick, 0)

		-- UnloadDistance below LoadDistance, a negative distance and a delay of no tick are refused, nothing written.
		Test.Expect(not pcall(function()
			anchor.UnloadDistance = 5
		end), "UnloadDistance below LoadDistance is refused")
		Test.ExpectEqual(anchor.UnloadDistance, 12.5)
		Test.Expect(not pcall(function()
			anchor.LoadDistance = -1
		end), "a negative LoadDistance is refused")
		Test.ExpectEqual(anchor.LoadDistance, 10)
		Test.Expect(not pcall(function()
			anchor.ActivationDelayTicks = 0
		end), "an activation needs at least one tick")
		Test.ExpectEqual(anchor.ActivationDelayTicks, 16)
		-- State and ActivationTick are read-only to scripts.
		local writable = anchor :: any
		Test.Expect(not pcall(function()
			writable.State = "Loaded"
		end), "State is the engine's")
		Test.Expect(not pcall(function()
			writable.ActivationTick = 5
		end), "ActivationTick is the engine's")
		Test.ExpectEqual(anchor.State, "Unloaded")
		Test.ExpectEqual(anchor.ActivationTick, 0)
		-- Back to Manual, so no distance asks for an island before the case ends.
		anchor.Mode = "Manual"
	end)
end)
