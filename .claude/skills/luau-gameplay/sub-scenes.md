# Island scenes in one world

A sub-scene (M50, Architecture §5.5 "Sub-scenes", §5.7) is an island scene that a world scene places in its one scene at
run time. A `SubScene` component on an anchor entity of the world names the island (`Scene`), and the session's
`SubScenes` phase places the island's entities under the anchor at a tick the simulation fixes, or destroys them again.
In play an island's entities are ordinary entities of the session's scene, addressed by path below their anchor
(`/Landfall/Harbour/Beacon`); `Scene.Load` still replaces everything, islands included.

## Loading and unloading

- `anchor.SubScene:Load()` asks for the island: an `Unloaded` or `Failed` anchor goes `Preparing` with `ActivationTick`
  the world's tick now plus `ActivationDelayTicks` (120 by default), and the `SubScenes` phase of that tick places it. A
  load while `Unloading` keeps the island; `Preparing` and `Loaded` anchors are unchanged. The island's file is read
  and checked at the first `SubScenes` phase that sees the request (the next tick's, for a script's `Load`), a hitch
  of its own until M65's workers prepare it.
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
- **Memory.** An unload frees the island's entities, bodies and voices; its assets stay loaded (eviction is M65's).

## Pitfalls and their remedies

- **One Proxy for two anchors.** The Proxy's state is saved per anchor, so for two islands loaded at overlapping
  times a shared Proxy ends disabled after both unload when the island loaded first unloads first, and meanwhile shows
  over the island still loaded. Give each anchor its own Proxy.
- **A world file that already holds an island's entities** (a scene saved from a play session's copy) makes every load
  of that island fail with "derived id in use". Save worlds from the editor's scene, and delete such entities.
- **The entity cap.** Validation and the export cannot add a world and its islands against `Simulation.MaxEntities`:
  a load past the cap fails as `Failed` and is logged. Keep the largest crossing's world and loaded islands under the
  cap, or raise it.
- **A load costs two ticks:** the island's file is read at the first `SubScenes` phase that sees the request (about
  6 ms in Release for a 1,500-entity island, Perf.py's `subScenes` part), and the whole island is created in its
  activation tick (about 17 ms beside a 6,000-entity world: its creation, its bodies and the scripts' name index).
  Keep islands small and their scenery `Static`, their anchors at the world's root, and load them where a hitch is
  acceptable, until M65.

## Counters

`Application.GetStats()` returns `SubScenesLoaded` (the anchors whose island is `Loaded`) and `SubSceneEntities` (the
entities those islands' placements created, not what scripts made later), in every mode; read them in `OnUpdate`,
`OnLateUpdate` or a test case. `play.state`'s `subScenes` lists every anchor with its path, island, `State` and
`ActivationTick`, and `stats.get` returns the same two counters.
