# Island scenes in one world

A sub-scene (M50, Architecture §5.5 "Sub-scenes", §5.7) is an island scene that a world scene places in its one scene at
run time. A `SubScene` component on an anchor entity of the world names the island (`Scene`), and the session's
`SubScenes` phase places the island's entities under the anchor at a tick the simulation fixes, or destroys them again.
In play an island's entities are ordinary entities of the session's scene, addressed by path below their anchor
(`/Landfall/Harbour/Beacon`); `Scene.Load` still replaces everything, islands included.

## Loading and unloading

- `anchor.SubScene:Load()` asks for the island: an `Unloaded` or `Failed` anchor goes `Preparing` with `ActivationTick`
  the world's tick now plus `ActivationDelayTicks` (120 by default), and the `SubScenes` phase of that tick places it. A
  load while `Unloading` keeps the island; `Preparing` and `Loaded` anchors are unchanged. From the first `SubScenes`
  phase that sees the request (the next tick's, for a script's `Load`) the island is prepared on the session's workers:
  its file read and checked, every asset it references loaded with their materials and textures, its terrain and mesh
  collider shapes built, its meshes and textures uploaded to the GPU a few MiB a frame. The activation tick waits for
  whatever is not done yet: a stall, never a different outcome. A damaged island file fails at the activation tick.
- `anchor.SubScene:Unload()` releases it: a `Loaded` anchor goes `Unloading` and the next phase destroys the island; a
  `Preparing` one is cancelled to `Unloaded`.
- `Mode = "Distance"` does it by itself: the anchor loads when its `Source` (the boat, the player) comes within
  `LoadDistance` of `Center` (in the anchor's space) and unloads beyond `UnloadDistance`. A `Failed` Distance anchor
  waits until its `Source` has gone beyond `UnloadDistance` and come back, then tries again.
- `LoadOnStart` places a Manual anchor's island with the world at the session's start (`ActivationTick` 0), so the
  player can start on an island.
- `State` and `ActivationTick` are the engine's: scripts read them, never write them. Every anchor starts `Unloaded` at
  0, whatever the scene file holds.
- The phase is the world's: `Time.PauseWorld` holds its requests and activations, and a disabled anchor's request waits
  until the anchor is enabled again.

`OnSubSceneLoaded` and `OnSubSceneUnloaded` run on the anchor's own behaviours (the anchor is `self.Entity`), in the
fixed step of the activation or the unload, in canonical order of the anchors. The loaded callback comes after the
island's `OnStart`s and with its bodies made, before that tick's `OnFixedUpdate`, so a raycast there hits the island.
The unloaded callback comes before the island's `OnDestroy`s. In Simulate no callback runs.

```luau
--!strict
-- On an anchor: opens the island's harbour gate once the island is there, and counts the visits.
export type Harbour = ScriptInstance & {
	Visits: number,
}

local Harbour = {}

function Harbour.OnCreate(self: Harbour)
	self.Visits = 0
end

function Harbour.OnSubSceneLoaded(self: Harbour)
	self.Visits += 1
	local gate = self.Entity:FindChild("Gate", true)
	if gate then
		gate:SetActive(false)
	end
end

function Harbour.OnSubSceneUnloaded(self: Harbour)
	Log.Info(`island unloaded after {self.Visits} visit(s)`)
end

return Script.Define("Harbour", Harbour)
```

## What a placement does

- **Ids.** Each island entity gets the id `Hash64(anchor, its id in the island file)`, so the same island under the same
  anchor has the same ids in every session, and a world script's UUID of an island entity finds it again after a
  reload. Two anchors may place one island; their entities get different ids. References inside the island follow its
  entities; references out of it are kept.
- **Place.** The island's roots become the anchor's last children with their transforms as written: author islands in
  world space and give their anchors the identity transform at the world's root (one anchor a root, so each island is
  a segment of its own). An anchor's transform moves its island as a parent's does.
- **The world's settings.** An island's `Environment`, `Sky`, `PostProcess`, `Fog`, `Navigation`, `Wind`, an `Ocean`
  `Water` and a nested `SubScene` are left out, and a primary `Camera` or `AudioListener` is placed with `Primary` false.
  The island keeps them for being played and edited alone; `SUBSCENE_SETTINGS_IGNORED` lists them.
- **The Proxy.** `Proxy` names the island's far silhouette in the world (a low-poly model, a lit beacon). It is disabled
  while the island is loaded and set back to its own state at the unload.
- **Failures.** A null `Scene`, an asset that is not a scene, a file that does not load, a derived id already in use or
  `Simulation.MaxEntities` reached set `Failed` and log one error, and the scene is left as it was.

## What an unload takes

- **Every entity of the island goes,** wherever a script moved it, so the next load finds its ids free.
- **What is made inside an island is the island's:** an entity created with `Scene.CreateEntity(name, parent)` or
  `Scene.Instantiate(prefab, nil, nil, parent)` under one of the island's entities, prefab instances included, leaves
  with it, so a script that spawns on each load cannot pile entities up. So does one a native system creates under an
  island's entity, and one `entity.create` makes in the play scene with an island's entity as its `parent`. Entities
  created at the world's root or under world entities are the world's, and so are the copies `entity.duplicate` and
  `prefab.instantiate` make in play, even under an island's entity: the unload keeps them, moving such a copy to the
  world's root.
- **A world entity never dies with an island:** a world entity a script parented under an island entity (the player on
  an island's raft) moves to the world's root at the unload, keeping its world transform.
- **To keep something an island holds,** instantiate a copy at the world's root (or under a world entity) before the
  unload; its own entities leave with the island.
- **A nested island goes with its anchor:** an island whose anchor a script added to another island's entity is
  unloaded first. Sub-scenes nest one level in files: a `SubScene` inside an island file is left out
  (`SUBSCENE_NESTED`).
- **Memory.** An unload frees the island's entities, bodies and voices, and at the host's next safe point the assets
  only islands loaded (below).

## Pitfalls and their remedies

- **One Proxy for two anchors.** The Proxy's state is saved per anchor, so for two islands loaded at overlapping
  times a shared Proxy ends disabled after both unload when the island loaded first unloads first, and meanwhile shows
  over the island still loaded. Give each anchor its own Proxy.
- **A world file that already holds an island's entities** (a scene saved from a play session's copy) makes every load
  of that island fail with "derived id in use". Save worlds from the editor's scene, and delete such entities.
- **The entity cap.** Validation and the export cannot add a world and its islands against `Simulation.MaxEntities`:
  a load past the cap fails as `Failed` and is logged. Keep the largest crossing's world and loaded islands under the
  cap, or raise it.
- **Give the preparation its time.** Set `ActivationDelayTicks` to at least twice the island's preparation at your
  tick rate: Perf.py's `subScenes/PrepareTerrain/ms` measures a 400 m terrain island's (about 85 ms in Release at
  60 Hz), so 30 ticks at 60 Hz covers a slice island with room to spare. A shorter delay stalls the activation tick
  (`SubSceneStalls`), and the game's own Dist crossing shows the longest wait (`SubSceneStallMilliseconds`).
- **The activation tick still creates the whole island in one fixed step**: its entities, its bodies in one batch and
  its scripts' `OnCreate` and `OnStart` (`subScenes/ActivateTerrain/tickMs`: about 4.6 ms in Release for the 400 m
  terrain island beside a 6,000-entity world; about 13.5 ms for 1,500 entities). Keep islands small and their scenery
  `Static`, their anchors at the world's root.
- **Toggles and unchanged writes are free.** Turning an entity off and on again within a tick, or writing a physics
  component with its own values or a field physics never reads (a material, a character's `GravityFactor`), composes no
  physics and leaves the name index as it is; a `Name` or `Tags` write updates that entity's entries only. Only a real
  change composes, and only the subtrees it can alter: `stats.get`'s `structure` names the last cause, entity and
  component, so a composition every tick is found by name.
- **An unload frees what the island alone loaded** (its meshes, materials, textures, heightfields), at the host's next
  safe point, versions kept: the next load gives the same data. Assets the world references, with their materials and
  textures, stay, and so do assets a script loaded with `Assets.Load` before any island's preparation did; one a script
  loads while an island already holds it is released with that island. Reference assets several islands share from the
  world if they must never reload.
- **A session's end and a scene transition free what their islands loaded and no live session uses** (M67): stopping
  play, each test session (suite discovery's, each `Isolation = "Case"` case's) and a replay's end release their
  islands' assets, and a transition releases the old scene's island assets the new scene's islands do not use. So every
  session, test runs included, finds its start islands' assets unloaded and a start island's unload releases them, as
  in play. A test run started during play leaves the paused play session's island assets loaded: check a start
  island's release in a test run outside play.

## Counters

`Application.GetStats()` returns `SubScenesLoaded` (the anchors whose island is `Loaded`) and `SubSceneEntities` (the
entities those islands' placements created, not what scripts made later), and from M65 `SubScenesPreparing`,
`PhysicsCompositions` (the physics compositions since the session started), `SubSceneStalls`,
`SubSceneStallMilliseconds` and `ReleasedAssets` (the last three wall-time or host counters, outside the state hash; wait
for `ReleasedAssets` to rise with `Test.WaitUntil` and a generous bound, and assert nothing about the tick at which it
rose: an editor's test run applies the release after up to 50 ms of ticks), in every mode; read them in `OnUpdate`,
`OnLateUpdate` or a test case. `play.state`'s `subScenes` lists every anchor with its path, island, `State` and
`ActivationTick`, and `stats.get` returns the same two counters.
