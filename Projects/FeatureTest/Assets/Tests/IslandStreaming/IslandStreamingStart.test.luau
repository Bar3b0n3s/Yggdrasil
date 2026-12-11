--!strict
-- A start island's release in every run mode (M67; Docs/Decisions/0090-m67-island-frames-and-release.md decision 3J;
-- IslandStreamingStart.jsonl, IdSeed 6401). IslandStreamingStart.scene, the world, holds a primary camera, a sun and one
-- Manual anchor, Ledge, that places IslandStreaming/Rocks.scene at the session's start (LoadOnStart): its Rocks, Ledge,
-- Stack and Spire, the Ledge drawn with IslandStreaming/Stone.material and its texture, which nothing else of the world uses.
-- A test run's suite discovery places the island before the first case, and each case starts the world afresh (Isolation
-- "Case"), placing it again; each session's end releases what its islands streamed, so every case's start island streams
-- its assets and its unload releases them at the host's next safe point (Application.GetStats().ReleasedAssets), in the
-- editor, the Release and the Dist Runtime alike, as in play. The host applies a release between frames, after as many
-- ticks as its frame ran, so no case asserts the tick at which it lands.

-- The entities the island's placement creates.
local RockEntities = 4
-- A bound on the ticks before the host applies a release queue at its next safe point (IslandStreaming.test.luau's): an
-- editor's test run runs up to 50 ms of ticks between two safe points and the Runtime one; the wait only bounds a failure.
local ReleaseTicks = 1200

local function Ledge(): SubScene
	local entity = Scene.FindByPath("/Ledge")
	assert(entity, "IslandStreamingStart.scene has the anchor Ledge")
	local subScene = entity.SubScene
	assert(subScene, "Ledge has a SubScene")
	return subScene
end

-- The start island, placed with the world; its unload, the release of its assets, and the world's entities alone after.
local function UnloadReleases(case: string)
	local anchor = Ledge()
	Test.ExpectEqual(anchor.State, "Loaded", `{case}: placed at the session's start`)
	local loaded = Application.GetStats()
	Test.ExpectEqual(loaded.SubScenesLoaded, 1, `{case}: one island`)
	Test.ExpectEqual(loaded.SubSceneEntities, RockEntities, `{case}: the island's entities`)
	Test.Expect(Scene.FindByPath("/Ledge/Rocks/Ledge") ~= nil, `{case}: the island's Ledge stands`)
	anchor:Unload()
	Test.WaitTicks(1)
	Test.ExpectEqual(anchor.State, "Unloaded", `{case}: unloaded at the next SubScenes phase`)
	Test.WaitUntil(function(): boolean
		return Application.GetStats().ReleasedAssets > loaded.ReleasedAssets
	end, ReleaseTicks)
	local after = Application.GetStats()
	Test.Expect(after.ReleasedAssets > loaded.ReleasedAssets, `{case}: the host released the assets the start island loaded`)
	Test.ExpectEqual(after.SubScenesLoaded, 0, `{case}: no island`)
	Test.ExpectEqual(after.SubSceneEntities, 0, `{case}: no island entity`)
	Test.ExpectEqual(after.Entities, loaded.Entities - RockEntities, `{case}: the world's entities alone`)
	Test.ExpectEqual(Scene.FindByPath("/Ledge/Rocks"), nil, `{case}: the island went`)
end

return Test.Suite("IslandStreamingStart", function()
	Test.Case("the first case's start island releases its own assets at its unload, after discovery placed it", function()
		UnloadReleases("the first case")
	end)
	Test.Case("the next case's start island releases its own assets too, after the first case's session ended with it", function()
		UnloadReleases("the next case")
	end)
end, { CaseTimeoutTicks = 3000 })
