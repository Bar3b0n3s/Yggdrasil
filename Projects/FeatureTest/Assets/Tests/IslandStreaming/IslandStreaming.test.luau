--!strict
-- Island streaming in every run mode (M65; Docs/Decisions/0087-m65-island-streaming.md decision 3K; IslandStreaming.jsonl, IdSeed
-- 6201). IslandStreaming.scene, the world, holds:
-- - a primary camera, a sun, a Dock with a static collider, and the Boat (IslandPilot.luau): MoveX sails it and Fire asks
--   for both islands (IslandStreaming.replay);
-- - two Manual anchors, each with an IslandHarbour behaviour (IslandHarbour.luau):
--   - Skerry, at the origin: IslandStreaming/TerrainIsland.scene, ActivationDelayTicks 30. Its island is a 48 m terrain with
--     its collider (the Shore), a Foliage of two collider layers (capsule trunks and mesh rocks), four static non-convex
--     mesh colliders of its own rock mesh drawn with its own material and texture (the Cairns), and a scripted Keeper
--     (IslandKeeper.luau);
--   - Reef, 40 m east: IslandStreaming/Rocks.scene, ActivationDelayTicks 16: a Ledge, a Stack and a Spire with colliders,
--     the Ledge drawn with the terrain island's material, so the two islands share it;
-- - the Cycler (IslandCycler.luau), the soak's subject: on autopilot it asks for Skerry's island at every 125th tick and
--   lets it go 100 ticks later;
-- - the Toggler (IslandToggler.luau), Skerries' brief S06's every-tick patterns: every fixed step it turns the Hud and the
--   Buoy (a static body) off and on again and writes the Walker's CharacterController and MeshRenderer fields with their
--   own values.
-- Each case starts the world afresh (Isolation "Case") and lets every island it loaded go before it ends, waiting for
-- the host's safe point to release its assets (Application.GetStats().ReleasedAssets): a session that ends with an island
-- placed leaves what the island loaded loaded, and the next case's preparation would find it loaded. The host applies a
-- release between frames, after as many ticks as its frame ran (an editor's test run runs up to 50 ms of ticks a frame,
-- the Runtime one), so no case asserts the tick at which a release lands, nor waits for one between two ticks it
-- asserts. The suite expects its islands' assets unloaded when it starts, as in a fresh editor or Runtime process (every
-- gate run): a session ends with its islands' assets loaded (Docs/Backlog.md §6), so after this project's recording
-- suite or replay, which end with islands placed, a later run in the same process finds them loaded and its release
-- waits fail.
local Support = require("../Api/Support")

-- Skerry's ActivationDelayTicks, and the entities each island's placement creates.
local Delay = 30
local SkerryEntities = 7
local ReefEntities = 4
-- A ray down onto Skerry's Shore at the anchor, where the island holds nothing else, and onto the world's Buoy.
local AboveSkerry = vector.create(0, 50, 0)
local AboveBuoy = vector.create(-4, 10, 34)
local Down = vector.create(0, -1, 0)
-- A bound on the ticks before the host applies a release queue at its next safe point: an editor's test run runs up to
-- TestRunFrameBudget (50 ms) of ticks between two safe points and the Runtime one, so the bound only has to exceed one
-- host frame's ticks; the wait only bounds a failure. The suite's CaseTimeoutTicks leaves room for it.
local ReleaseTicks = 1200

type Harbour = { Loads: number, Unloads: number, LoadedAt: number, LastHit: string }

local function Anchor(name: string): SubScene
	return Support.Find(name).SubScene :: SubScene
end

local function Harbour(name: string): Harbour
	return Support.Find(name):GetScript() :: any
end

-- Takes the Cycler off its autopilot, so that the case drives Skerry.
local function StopCycler()
	local cycler = Support.Find("Cycler"):GetScript() :: any
	cycler.Autopilot = false
end

local function Compositions(): number
	return Application.GetStats().PhysicsCompositions
end

-- Waits until the host has applied a release queue that released assets since `released` (at its safe point, between
-- frames: never a count of ticks).
local function WaitForRelease(released: number, what: string)
	Test.WaitUntil(function(): boolean
		return Application.GetStats().ReleasedAssets > released
	end, ReleaseTicks)
	Test.Expect(Application.GetStats().ReleasedAssets > released, what)
end

-- Lets `name`'s island go, and waits until its assets are released.
local function LetGo(name: string)
	local released = Application.GetStats().ReleasedAssets
	local anchor = Anchor(name)
	anchor:Unload()
	Test.WaitTicks(1)
	Test.ExpectEqual(anchor.State, "Unloaded", `{name}'s island is unloaded at the next SubScenes phase`)
	WaitForRelease(released, `{name}'s assets are released`)
end

return Test.Suite("IslandStreaming", function()
	Test.Case("an island is Preparing from its request to its activation tick, where one composition places its bodies", function()
		StopCycler()
		local anchor = Anchor("Skerry")
		Test.ExpectEqual(anchor.Mode, "Manual")
		Test.ExpectEqual(anchor.ActivationDelayTicks, Delay)
		Test.ExpectEqual(anchor.State, "Unloaded")
		local stats = Application.GetStats()
		Test.ExpectEqual(stats.SubScenesPreparing, 0, "nothing is Preparing before the request")
		local composed = stats.PhysicsCompositions
		Test.Expect(composed >= 1, `the session's setup composed its physics ({composed})`)

		anchor:Load()
		Test.ExpectEqual(anchor.State, "Preparing")
		local activation = Time.GetTick() + Delay
		Test.ExpectEqual(anchor.ActivationTick, activation, "the activation tick the simulation fixes")
		Test.ExpectEqual(Application.GetStats().SubScenesPreparing, 1, "the request is Preparing at once")
		Test.WaitTicks(Delay - 1)
		Test.ExpectEqual(anchor.State, "Preparing", "one tick before the activation tick")
		Test.ExpectEqual(Application.GetStats().SubScenesPreparing, 1, "Preparing across the window")
		Test.ExpectEqual(Physics.Raycast(AboveSkerry, Down, 100), nil, "nothing to hit before the activation")
		Test.ExpectEqual(Compositions(), composed, "the preparation composes nothing")

		Test.WaitTicks(1)
		Test.ExpectEqual(Time.GetTick(), activation)
		Test.ExpectEqual(anchor.State, "Loaded", "placed at its activation tick")
		stats = Application.GetStats()
		Test.ExpectEqual(stats.SubScenesPreparing, 0)
		Test.ExpectEqual(stats.SubScenesLoaded, 1)
		Test.ExpectEqual(stats.SubSceneEntities, SkerryEntities)
		Test.ExpectEqual(stats.PhysicsCompositions, composed + 1, "the activation composes once: its island's subtrees")
		-- A stall is a wait at the activation tick, never a divergence: none when the delay covers the preparation.
		Test.Expect(stats.SubSceneStalls >= 0, "the stalls are counted")
		if stats.SubSceneStalls == 0 then
			Test.ExpectEqual(stats.SubSceneStallMilliseconds, 0, "no wait, no milliseconds")
		else
			Test.Expect(stats.SubSceneStallMilliseconds >= 0, "the longest wait in milliseconds")
		end
		local harbour = Harbour("Skerry")
		Test.ExpectEqual(harbour.Loads, 1)
		Test.ExpectEqual(harbour.LoadedAt, activation)
		Test.ExpectEqual(harbour.LastHit, "Shore", "OnSubSceneLoaded's ray down hits the island's terrain collider")
		local hit = Physics.Raycast(AboveSkerry, Down, 100)
		Test.Expect(hit ~= nil and hit.Entity.Name == "Shore", "and so does a ray after it")
		local keeper = Scene.FindByPath("/Skerry/Keeper")
		Test.Expect(keeper ~= nil, "the island's Keeper is placed under the anchor")
		if keeper then
			local script = keeper:GetScript() :: any
			Test.ExpectEqual(script.StartedAt, activation, "the island's scripts start at its activation tick")
			Test.Expect(script.FoundShore, "and find the island's entities by name")
		end
		local cairn = Scene.FindByPath("/Skerry/Cairns/Cairn0")
		Test.Expect(cairn ~= nil and cairn.MeshCollider ~= nil, "the island's mesh colliders are placed")
		LetGo("Skerry")
	end)

	Test.Case("the toggler's off and on and its unchanged writes compose nothing, and its entities keep their bodies", function()
		StopCycler()
		local toggler = Support.Find("Toggler"):GetScript() :: any
		Test.WaitTicks(1)
		local composed = Compositions()
		local toggles = toggler.Toggles
		Test.WaitTicks(60)
		Test.ExpectEqual(toggler.Toggles, toggles + 60, "the toggler ran every fixed step")
		Test.ExpectEqual(Compositions(), composed, "sixty ticks of it composed nothing")
		Test.Expect(Support.Find("Hud"):IsActive(), "the Hud ends each tick on")
		local hit = Physics.Raycast(AboveBuoy, Down, 20)
		Test.Expect(hit ~= nil and hit.Entity.Name == "Buoy", "the Buoy keeps its body")
	end)

	Test.Case("an unload composes nothing, the host releases what the island loaded, and the next request loads it again", function()
		StopCycler()
		local anchor = Anchor("Skerry")
		local before = Application.GetStats()
		anchor:Load()
		Test.WaitTicks(Delay)
		Test.ExpectEqual(anchor.State, "Loaded")
		local loaded = Application.GetStats()
		Test.ExpectEqual(loaded.ReleasedAssets, before.ReleasedAssets, "nothing is released while the island stands")

		anchor:Unload()
		Test.ExpectEqual(anchor.State, "Unloading", "an unload is asked for at once")
		Test.WaitTicks(1)
		Test.ExpectEqual(anchor.State, "Unloaded")
		Test.ExpectEqual(Compositions(), loaded.PhysicsCompositions, "the unload composes nothing: its bodies go at the destroy flush")
		Test.WaitTicks(1)
		Test.ExpectEqual(Physics.Raycast(AboveSkerry, Down, 100), nil, "the island's collider went with it")
		WaitForRelease(loaded.ReleasedAssets, "the host's safe point released the assets only the island loaded")
		-- What the island brought went with it: its entities, its bodies and the assets only it loaded. The process heap is
		-- no measure of one cycle (its committed bytes keep freed blocks for reuse); the soak's growth rule watches it over
		-- the Cycler's 80 cycles (Docs/Decisions/0087-m65-island-streaming.md, the W65.4 record).
		local after = Application.GetStats()
		Test.ExpectEqual(after.SubScenesLoaded, 0)
		Test.ExpectEqual(after.SubSceneEntities, 0)
		Test.ExpectEqual(after.Entities, before.Entities, "the world's entities alone")
		Test.Expect(loaded.Bodies > before.Bodies, `the island's bodies joined the world ({before.Bodies} to {loaded.Bodies})`)
		Test.ExpectEqual(after.Bodies, before.Bodies, "and left it")

		-- The released assets load again for the next request, at their old versions: the same island stands again.
		anchor:Load()
		Test.WaitTicks(Delay)
		Test.ExpectEqual(anchor.State, "Loaded")
		Test.ExpectEqual(Harbour("Skerry").Loads, 2)
		Test.ExpectEqual(Harbour("Skerry").LastHit, "Shore", "the reloaded island's terrain answers the ray again")
		Test.ExpectEqual(Application.GetStats().SubSceneEntities, SkerryEntities)
		LetGo("Skerry")
	end)

	Test.Case("both islands stand together, and the one that goes last releases the material they share", function()
		StopCycler()
		Anchor("Skerry"):Load()
		Anchor("Reef"):Load()
		Test.WaitTicks(Delay)
		local stats = Application.GetStats()
		Test.ExpectEqual(stats.SubScenesLoaded, 2)
		Test.ExpectEqual(stats.SubSceneEntities, SkerryEntities + ReefEntities)
		Test.ExpectEqual(Harbour("Reef").LastHit, "Ledge", "the Reef's ray hits its Ledge")
		Test.ExpectEqual(Harbour("Skerry").LastHit, "Shore")
		LetGo("Skerry")
		Test.ExpectEqual(Anchor("Reef").State, "Loaded", "the Reef stays")
		Test.Expect(Scene.FindByPath("/Reef/Rocks/Ledge") ~= nil, "with its Ledge")
		LetGo("Reef")
	end)

	Test.Case("the cycler asks for Skerry's island every 125 ticks and lets it go 100 ticks after each request", function()
		local anchor = Anchor("Skerry")
		local cycler = Support.Find("Cycler"):GetScript() :: any
		Test.ExpectEqual(cycler.Period, 125)
		Test.ExpectEqual(cycler.LetGo, 100)
		Test.WaitUntil(function(): boolean
			return anchor.State == "Preparing"
		end, 130)
		local requested = Time.GetTick()
		Test.ExpectEqual(requested % 125, 0, "at a tick the period divides")
		Test.WaitTicks(Delay)
		Test.ExpectEqual(anchor.State, "Loaded")
		Test.ExpectEqual(Harbour("Skerry").LoadedAt, requested + Delay)
		Test.WaitUntil(function(): boolean
			return anchor.State ~= "Loaded"
		end, 125)
		Test.ExpectEqual(Time.GetTick(), requested + 100, "the cycler lets it go 100 ticks after the request")
		Test.WaitUntil(function(): boolean
			return anchor.State == "Preparing"
		end, 26)
		Test.ExpectEqual(Time.GetTick(), requested + 125, "and asks for it again a period after the first request")
		Test.ExpectEqual(cycler.Requests, 2)
		Test.ExpectEqual(cycler.Releases, 1)
		StopCycler()
		Test.WaitTicks(Delay)
		Test.ExpectEqual(anchor.State, "Loaded", "placed again")
		Test.ExpectEqual(Harbour("Skerry").Loads, 2)
		LetGo("Skerry")
	end)
end, { CaseTimeoutTicks = 3000 })
