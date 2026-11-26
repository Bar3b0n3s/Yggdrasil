# 0067 — Phase 9's setup: phase 8's follow-ups from the Skerries game

- **Status:** accepted. The product owner chose "a fix batch, then phase 9" on 2026-11-26, after the Skerries session checked engine 0.9.0 in the game and updated its briefs.
- **Date:** 2026-11-26.
- **Decided by:** the product owner (the batch and its order); the lead (the items and their designs).
- **Base:** main `5736aba1`, engine 0.9.0, phase 8's gated tree.
- **Authority:** `Docs/Decisions/0060-skerries-engine-program.md` (the program; this is phase 9's setup, as decision 3 was phase 8's); `Docs/Decisions/0051-gates-in-proportion.md` (changes straight to main run their targeted checks); `Docs/Decisions/0023-verification-without-duplicate-work.md`.
- **The briefs:** `Projects/Skerries/Design/EngineTasks/`: S01, S02, S03, S04, S19 and S21 as updated on 2026-11-25 and 2026-11-26.

## Context

The Skerries session built phase 8's features into the game and checked each brief on engine 0.9.0. The sea, the boats and buoys, swimming, the buggy, the sky and its clock, the wind and the mesh levels all work in the game. Static roots took its world scene from 21 to 48 fps in the editor. S20 is done. The session also found:

- **S19:** the sink is fixed, but the stall is not. With the rope bridge's planks back at 25 kg, the cartographer crawls up a sagged light plank (2.8 m in 180 ticks at a requested 4.2 m/s). From the rim's terrain, it stops for good against the first plank: that plank has pivoted on its world hinge, and its edge stands 7 cm above the rim. M48 kept a light body from being a stair, and kept it a wall from static ground. The game keeps 90 kg planks.
- **S21 (new):** a prefab instance's `AddComponent` overrides are applied in name order when the instance is rebuilt. So `Buoyancy` and `MassProperties` come before the `RigidBody` they require, and are dropped with `PREFAB_STALE_OVERRIDE` (`Scene/PrefabInstantiator.cpp:1263`). The scene opens dirty with its boats sinking, and saving keeps the loss.
- **S01:** toward the horizon, the open sea shows straight stripes converging on the vanishing point, most plainly at golden hour. The look is that of the detail normals' tiling aliasing at grazing angles.
- **S03:**
  - With `FogSkybox` on, the fog covers the procedural sky with its flat colour.
  - Nights read bright, and lowering `AutoExposureMinEV` made no visible difference in a play view's `viewport.screenshot`. Whether a fresh screenshot of a play view uses the view's adapted exposure is unchecked.
- **S04:**
  - The wind's lean moves a vertex sideways by its height without lowering it, so a gale stretches grass blades by about a fifth.
  - A draw distance is set per renderer, not per model.
  - Generated levels stop early on low-poly plants.
  - Blender's glTF exporter writes a `_WIND` attribute as vertex colours too.
- **S02:** two tuning notes for the vehicles page. The engine's inertia weighs through the gears (`EngineInertia` × ratio² / radius²). A wheel rolls along its entity's −Z.
- **S16:** about 8 ms of the editor's `FrameLoop::Render` lies outside every zone. This is phase 8's follow-up list's unprofiled editor frame.
- **S13:** the buggy's standing driver slips off on a climb. This is M55's (phase 10) riding and seating.

Phase 8's own follow-ups (`bin/Reviews/P8/landing-notes.md`) include two that cost the game now:
- every automation request that names an asset by path refreshes the whole project's assets (6,000 path ops took over 20 minutes);
- the flat normal texture's decode tilts every map-less surface's normal by about 0.3°.

## Decisions

### 1. Scope

**In (this setup, straight to main before phase 9 forks):**
1. **S19's stall.**
   - A character walks up a light Dynamic body's walkable slope at its requested speed.
   - It steps onto a light body's edge within its step height, from static ground and from another body, as onto any walkable surface.
   - It still never squeezes, and still takes the light body's weight only as M48 decided.
   - The regression case is the brief's bridge at 25 kg with a tilted end plank against the rim: four crossings, each onto the far rim, with a tick bound near a clean walk.
2. **S21.** A rebuild applies an instance's `AddComponent` overrides so each one's requirements are met:
   - requirements first, in a deterministic order;
   - an override is dropped only when its requirement is missing after all of them;
   - the open's result says the scene changed because of a drop.

   The regression case is the brief's: `RigidBody`, `Buoyancy` and `MassProperties` added in one update keep through a save and a reopen.
3. **S01's far sea.** The water's detail normals fade or filter with distance and grazing angle, so the far sea carries no tiling pattern. A gpu case measures the pattern's energy toward the horizon.
4. **S03's fog under a Sky.** With a `Sky`, the fog's colour can take the sky's horizon radiance, so `FogSkybox` no longer paints the sky one flat colour. The opt-in or the default is decided by the builder from the code and recorded; scenes without a Sky are byte-identical.
5. **S03's screenshot exposure.** Check that `viewport.screenshot` of a play view (and `editor.screenshot`) uses the view's adapted auto exposure. If it does not, fix it, with a case that fails first; if it does, record the check and the night look's real cause in the look page.
6. **S04's lean along an arc.** The wind's bend keeps each vertex's distance from the plant's base (a rotation about the base, bounded), so a gale bends blades instead of stretching them. It stays bit-identical across the camera's, the shadow's and the selection's pipelines (ADR 0064 decision 3G), and a calm wind still renders the same bytes as no wind. `Golden: Wind` is re-baselined with the reason.
7. **The flat normal decode.**
   - A surface without a normal map shades with the exact (0, 0, 1) tangent-space normal, in `Scene.slang` and `Terrain.slang` and wherever else the flat texture is decoded.
   - Every golden that changes is re-baselined in one recorded change, after each is reviewed by eye.
   - It lands last in this setup, on the merged tree of the others.
8. **Asset references by path.** An automation request that names assets by path refreshes the project's assets at most once (or only when a referenced path is unknown), not once per reference. A test counts the refreshes; the generated forest case (6,000 path ops) is the measure.
9. **The documents.**
   - The vehicles page gains S02's two notes.
   - The look page gains S04's Blender export note and S03's fog-and-sky recipe.
   - Backlog §6 records the generated levels' early stop on low-poly meshes.

**Into phase 9 (an amendment of ADR 0060 decision 4's M49 row):** S04's draw distance per model. Either an import setting beside the levels that every renderer of the model takes, or a `RenderDistance` that covers its subtree, as `Static` does. M49's scatter needs per-model distances for its instances anyway.

**Out (follow-ups, Backlog rows):**
- the editor's unprofiled render time (S16, phase 8's list);
- `Scaffold.py` baking first and being safe to stop;
- the CrashHandler test's race;
- the GPU test suite's pipeline cache;
- the cheaper state hash;
- NVRHI's failed texture creation outside Debug.

They stay on phase 8's follow-up list and in `Docs/Backlog.md`.

### 2. Structure

| Builder | Items | Files (expected) | GPU |
|---|---|---|---|
| `p9s-s19` | 1 | `Physics/CharacterController.{h,cpp}`, `Physics/Private/CharacterContactRecorder.{h,cpp}`, M48's tests, §9.6, the characters page | no |
| `p9s-s21` | 2 | `Scene/PrefabInstantiator.cpp`, the prefab methods' results, prefab tests | no |
| `p9s-assets` | 8, 9 | `EditorCore/Automation` asset reference resolution, its tests; the vehicles, look and Backlog documents | no |
| `p9s-sky` | 4, 5 | the fog under a Sky (`Renderer`, `Common/Fog.slang`, the Sky's extraction), the screenshot path; their goldens | yes |
| `p9s-render` | 3, 6, then 7 | `Water.slang`, `Common/Wind.slang`, the flat normal's decode; their goldens | yes |

- **Worktrees and review.** Each builder works in its own worktree on `setup/p9s-<name>` from main, and each change gets one independent review before the lead lands it on main.
- **Landing order:** `p9s-s21`, `p9s-assets`, `p9s-s19`, `p9s-sky`, then `p9s-render` last. The last builder rebases item 7 onto the merged tree and re-baselines its goldens there.

### 3. Determinism, hashes and goldens

- **Item 1** changes the character's update on light bodies. FeatureTest's `CharacterMoves.replay` (the 25 kg bridge) may move: re-record it with the reason. Every other committed hash must hold, and the demos' replays are unaffected (none has a light Dynamic body under a character).
- **Item 2** changes no hash (rebuilds happen at load).
- **Items 3 to 7** are presentation only: no state hash moves. Goldens change by item:
  - item 3: `Water`, `WaterUnderwater` and `WaterWaterline`, if the far sea is in them;
  - item 4: the sky's goldens with fog;
  - item 6: `Wind`;
  - item 7: every golden with a map-less lit surface.

  Each change is reviewed by eye and recorded with its reason (golden-images skill).

### 4. Process and gates

- **Checks.** Each change runs the targeted checks its change touches (ADR 0051), with the unfiltered Debug unit suite sharded where it reaches shared code, filtered gpu, golden and automation runs, `Scaffold.py` and `--check` when FeatureTest changes, Lint, Format and `GenerateDocs --check`.
- **The gate.** No `PreCommit.py`. Main is not pushed until phase 9's gate passes on a tree that holds this setup.
- **The version.** It stays 0.9.0; phase 9's last lander bumps it.

## The p9s-s21 record

Item 2 (S21), built on `setup/p9s-s21` from main `998121a2`: `bc961247`, then the fixes of its review (`bin/Reviews/P9/p9s-s21-review.md`: 1 major, 4 minor, 3 nit).

- **The order rule.** A rebuild applies an entity's `RemoveComponent` overrides first, then its `AddComponent` overrides. Each phase follows the record's order, and each override is preceded by the overrides of the same entity (the same `Path`) and kind that must go first, theirs first in turn: a removal after those that remove a component requiring it, an add after those that add a component it requires. It is one walk of the record (`OverrideApplier::OrderComponentOverrides`, `Scene/PrefabInstantiator.cpp`). The record is sorted by component name within each entity. That put `Buoyancy` and `MassProperties` before their `RigidBody`, and `ParticleEmitter` before the `ParticleLook` that requires it: bc961247 ordered the adds, and the review found the same defect in the removals (finding 1).
  - **Why requirements first, not "apply everything, then check".** Each override keeps its checks where they were, against the components present when it applies: requirements, exclusions, the unique-per-scene check and the value's validation. This is also how `entity.update` adds components (`Utils::WriteComponents`) and removes them (`Utils::RemoveComponents`). Checking after everything would need a fixed point to drop the dependents of a dropped add, and would refuse a valid override for an exclusion with a component that is dropped later.
  - **Conflicts.** Requirements are pulled ahead of the override rather than the override deferred: Kahn's order, lowest index first, would let a later override overtake an earlier one. Between overrides that conflict (two components that exclude each other, or a unique one), the record's order decides, an override pulled ahead counting at the place of the first override that needs it. So with [UiButton, UiCanvas, UiRect] on one entity, UiRect applies first, at UiButton's place, then UiButton, and UiCanvas, which excludes UiRect, is dropped.
  - **A requirement cycle** (no registered component forms one) ends, since the walk reaches each override once, and every override on it is dropped: an add finds its requirement not added, a removal its component still required. `entity.update` refuses the whole update too.
  - Field overrides apply after both and add or remove no component. So an override is dropped for a requirement only when it still holds after every override: an add's requirement is still missing (the prefab no longer has it, and no override of the instance adds it or the one that adds it was dropped itself), or a removed component is still required by one the instance keeps.
- **The open's result.** The dirty state and `rebuiltInstances` already showed a drop: the rebuild shrinks the record, so the instance changes and the scene opens dirty. The `PREFAB_STALE_OVERRIDE` in `diagnostics` named the instance root. But nothing in the instance's entry said that the change was a loss, and the field's description named only a changed prefab or a record that no longer matched. Each `ScenePrefabRebuild` now has `droppedOverrides` (uint32): how many of that instance's overrides the rebuild dropped. Each one is a `PREFAB_STALE_OVERRIDE` of `diagnostics` whose entity is the instance root. The method's and the fields' descriptions and Architecture §13.5 say so.
- **`prefab.apply {level}` (finding 2; fixed, not deferred).** `ApplyOverrides(instance, level, …)` discarded `WriteOverridesToDocument`'s report, so an override the level's prefab cannot hold was left out of it with nothing said. An example is a `Buoyancy` on a nested root whose `RigidBody` the prefab nesting it adds. The outermost root keeps recording it, so the instance keeps it. The level's `ApplyOverrides` now takes a `LoadReport&` and appends each such override as a `PREFAB_STALE_OVERRIDE`, located at the outermost root's record (`/Components/Prefab/Overrides/<i>`, found by re-basing the stored record as `RebaseOverrides` does). `prefab.apply` lists them first in its `rebuildDiagnostics`, the message prefixed "left out of '<prefab>'", and logs them. The fix is a parameter and a relocation, so it needs no new result field and no change to what is written.
- **The other paths.** Every path that applies a record goes through the one `OverrideApplier`, so one fix covers them all:
  - `scene.open`'s rebuild;
  - every prefab sync through `EditorContext::UpdatePrefabInstances`: the update commands of `prefab.apply`, `asset.import`, `asset.reimport` and `asset.setImportSettings`, and the rebuilds of the other open scenes after an undo or redo of a prefab write;
  - `prefab.revert {overrides}`'s rebuild of its own instance (`UpdateInstance` with the kept overrides; a full revert applies none);
  - the rewrite of the prefabs that nest a changed one (`UpdateNestedPrefabInstances`);
  - `prefab.apply` at a level (`WriteOverridesToDocument`), which on main wrote the level's prefab without the `Buoyancy` and `MassProperties`.

  The other paths apply no record:
  - `prefab.instantiate {components}` writes through `Utils::WriteComponents`, which already adds requirements first, and the commit then records the overrides;
  - undo and redo replay recorded entity states;
  - a play copy, the Runtime and an export load the expanded instances as saved.
- **The cases.** Each bug fix's cases failed first, with the fix's code reverted and the tests in place.
  - `bc961247`, on main's code, all six C++ cases failed (38 of 154 assertions), and so did the Python test:
    - "PrefabInstantiator: added components that require one another survive a save, a load and a rebuild" (the brief's case): Buoyancy and MassProperties were dropped, and the re-save differed from the save;
    - "PrefabInstantiator: a chain of added components that require one another applies its requirements first, whatever their names" (ChainA requires ChainB, which requires ChainC; test components);
    - "PrefabInstantiator: an added component whose requirement the prefab no longer has is dropped with a warning, and only it": 3 drops, not 1;
    - "PrefabInstantiator: added components apply in an order their record alone decides, requirements first": of the 6 orders of the boat's record, only the two with RigidBody first kept all three, and of UiButton and UiToggle the one later in the record won;
    - "PrefabInstantiator: apply at a level writes added components that require one another";
    - "SceneMethods: scene.open keeps an instance's added components that require one another and counts the overrides its rebuild drops", and `test_prefab.py`'s `test_scene_open_keeps_added_components_that_require_one_another` (the game's check, then a drop counted): on main the reopen listed `/Boat` in `rebuiltInstances`.
  - The review's fixes, on `bc961247`'s code, failed 3 cases (10 of 140 assertions), and the Python test:
    - "PrefabInstantiator: removed components that require one another stay removed through a save, a load and a rebuild" (the unlit torch): the ParticleEmitter came back. A removal that a component the prefab gained still requires is dropped;
    - "PrefabInstantiator: a record that removes components and adds one they exclude applies whatever their names" (the buggy turned scenery: RigidBody and WheeledVehicle removed, CharacterController added): the RigidBody stayed and the CharacterController was dropped;
    - "PrefabMethods: prefab.apply at a level reports each override the level's prefab cannot hold", and `test_prefab_apply_at_a_level_reports_the_overrides_its_prefab_cannot_hold`: `rebuildDiagnostics` were empty.
  - New, not regressions, so they passed on `bc961247` too:
    - "PrefabInstantiator: apply at a level reports each override the level's prefab cannot hold, at the outermost root's record" (the new parameter's own case);
    - "PrefabInstantiator: a requirement cycle among an instance's added or removed components drops every override on it" (ChainD and ChainE, test components that require each other, which a test registry can register);
    - the second Boat instance, the Dinghy, with 0 drops, in the `scene.open` counting cases.
- **The runs.**
  - `bc961247`: the Debug Tests and Release Editor builds, 0 warnings; the six cases (194 assertions) and the unfiltered Debug unit suite in 37 shards, 4 at a time (5,629 cases, 1,894 s); `test_prefab` (12 tests), `test_schemas` and `test_conformance` (12 tests) in the Release editor; Lint (0 findings), `Format.py --check` and `GenerateDocs.py --check` (`Automation.md`, `Methods.json` and `catalog.json` regenerated). All passed.
  - The review's fixes: the Debug Tests, Debug Editor, Release Editor and Dist builds (25 projects), 0 warnings. The unit cases `*Prefab*`, `SceneMethods*`, `AssetMethods*`, `EditMethods*`, `HotReload*`, `EditorContext*` and `SceneEdit*` (320 cases), and `test_prefab`, `test_schemas` and `test_conformance` (25 tests) in the Release editor, all passed. So did Lint (0 findings), `Format.py --check` and `GenerateDocs.py --check`, with `Automation.md` and `Methods.json` regenerated for `prefab.apply`'s `rebuildDiagnostics`.
  - No gpu, golden or FeatureTest run: nothing renders differently and no hash moves. The committed records hold one `RemoveComponent` (FeatureTest's `Prefabs.scene`, `Text`), which nothing requires, so every committed scene rebuilds as before.

## Before phase 9 forks

- [ ] Items 1 to 9 landed on main, each reviewed and its findings fixed.
- [ ] ADR 0060 decision 4's M49 row amended for the per-model draw distance.
- [ ] The Skerries session told through the product owner what landed, with the bridge's planks back at 25 kg and the boats' physics back on the prefab instances as its checks.
