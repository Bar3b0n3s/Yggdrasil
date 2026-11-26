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

## The p9s-s19 record

Item 1, S19's stall: builder `p9s-s19`, branch `setup/p9s-s19`.

### The reproduction, on main

- **The bridge.** The brief names the pivot of Plank01 on its world hinge, not where the hinge lies. M48's unit bridge (`RopeBridge` in `CharacterControllerTests.cpp`) therefore gains one dimension: each end plank's world hinge lies 0.45 m in from its outer end, along its top edge.
  - The rest is M48's bridge: thirteen 25 kg box planks 0.9 m long, hinged end to end along their top edges, the end planks hinged to the world, and two static rims. The character is a default one (70 kg, `Radius` 0.3, `StepHeight` 0.3) walking at 4.2 m/s and turning back at once at each rim.
  - The end plank pivots as Plank01 did. As the deck sags under the walk, its outer edge rises above the rim: from 1.8 to 7.7 cm at the crossings' ends in a run on main (the brief's 7 cm).
  - Other shapes stall the same way on main. Each spends 385 to 389 of its first crossing's 400 ticks at under half its speed, against the end plank at the left rim:
    - world hinges 0.3 m in;
    - world hinges at the ends, with the deck's ends 7 cm above the rims;
    - world hinges 0.3 m in, with the deck's ends 3 cm above the rims;
    - world hinges 0.45 m in on a shallower authored sag (the end planks at 9.3 degrees, Plank01's authored angle).

    M48's bridge and the shallower sag with the hinges at the ends do not stall.
- **On main** the character stops for good on the rim. Crossing 1 ends after its 200 ticks at x −0.084, on the left rim, against the end plank's edge, which stands about 2 cm above the rim there. Given 400 ticks, it spends 378 of them at under half speed at the rim before it gets onto the end plank. A clean walk of a crossing takes about 187 ticks.

### The cause

**M34's wall** (`CharacterContactRecorder::OnContactSolve`), met from static ground. A temporary trace in the recorder (removed), on the bridge with its world hinges 0.3 m in, shows each tick on main:
- The character's ground is the static rim.
- Its capsule meets the end plank's outer top edge with the contact normal (−0.368, 0.930), 21.6 degrees from the vertical. That is a walkable contact, which Jolt's slide answers with the velocity (3.63, 1.44), up over the edge.
- The plank is light (25 kg against 70), faces upwards and is not the character's ground, and the ground is not light. So neither M34's ground exemption nor M48's walk from light body to light body (ADR 0066 decision 4, question 8) applies.
- The wall replaces Jolt's answer with (0, 0).

The other candidates take no part:
- **The stair step** is never asked: the edge meets the capsule with a walkable normal. Its refusal of light bodies matters only for an edge above the capsule's walkable reach, about 9 cm for a 0.3 m radius.
- **M48's per-face push decision** leaves the plank's contact with its push off, since the plank is not the ground. That only zeroes the contact's constraint velocity.
- **No other contact** changes the character's velocity in the update.

**The slope's crawl.** Walking up a sagged light plank that the character stands on is clean on main in every shape tried:
- from mid-deck to the rim, 6.6 m in 99 ticks, where a clean walk takes about 95;
- M48's bridge, 187 to 193 ticks a crossing;
- M34's "a character standing on a tilted light Dynamic plank walks up along it".

So the brief's crawl on Plank02 does not come from the plank's own slope. The code gives one path to it, the same wall met while the terrain was the character's ground; this is unverified in a unit case, and the game's check after the landing confirms it or not.
- Jolt takes as the character's ground the supporting contact whose surface normal points most upwards (`CharacterVirtual::UpdateSupportingContact`).
- The rim's terrain (normal (0.141, 0.990)) points more upwards than Plank02 (0.223, 0.975) or Plank01.
- Ridgeback's terrain cuts through the end planks. By the brief's numbers, Plank01's top lies 0.7 cm under the terrain where the character stopped, and its corner stands 3.5 cm above the terrain under it.
- So in every update whose ground was the terrain under the capsule, the walkable face of the plank ahead was M34's wall, and the character moved only in the other updates.
- At the end it stood on the terrain for good, against Plank01's top rising out of it.

### The fix

**Light bodies that joints hold are not debris.**
- M34's wall and its stair refusal exist so that a character kicks light debris aside instead of climbing it (World Tree's shards, ADR 0049 fact 8).
- They made no exception for a body that joints hold, such as a bridge's plank hinged to its neighbours and the world, so at the rim they left the character nothing to do but stop.
- Both rules now keep only loose light bodies.
- **The rule as the code has it** (stated so after the review's finding 2; the lead's decision keeps it): a light body is held when any live joint, whatever its type and settings, joins it to the world or to a Static or Kinematic body, directly or through a chain of joined Dynamic bodies.
  - The walk reads only each joint's two bodies. So a light crate on a tether (a `DistanceJoint`, slack included) or a light cart on a rail (a `SliderJoint` with free travel) is held too, and is climbed within `StepHeight` rather than pushed along.
  - A light body joined only to Dynamic bodies is loose, one joined to a hub whose translation is locked included.
  - `Docs/Backlog.md` §6's light-body row records both as part of the accepted rule.

**How:**
- `Detail::IsHeldByJoints` (`PhysicsWorldJoints.cpp`, declared in `PhysicsWorldState.h`) answers whether a body is held, by the rule above. A bridge's middle plank is held through its neighbours. The walk visits each joint once per body it reaches, in creation order.
- The recorder keeps the answer per body for the update (`CharacterContactRecorder::IsHeldByJoints`). `BeginUpdate` clears it as each `CharacterController::Update` begins, since joints change only between updates. The recorder reads the world's joint records through a documented back-reference, as it reads the bodies through the no-lock interface.
- `OnContactSolve` keeps Jolt's answer for a held light body's contact. It asks last, after M48's light-ground return, so a deck's planks are not walked for the next plank's walkable face, which that return already lets through (the review's finding 3).
- `State::IsStair` counts a held light body's steep face as a stair.
- So, from any ground, Jolt's slide carries the character up a held light body's walkable faces and low edges, and the controller's stair step climbs its higher edges within `StepHeight`.

**What stays M34's and M48's**, for held light bodies too:
- the support: only the walkable surface of the light ground the character stands on pushes it (`ApplyLightBodyRule`); no other light-body contact pushes it;
- no ground velocity, so a light body never launches or carries the character;
- the weight cap (`PushGround`) and no squeeze (`FindSqueeze`);
- the walk's push, with at most `Mass` × 9.81 N.

Every rule for loose light bodies stays as it was, the walk from light body to light body included. No signature changes, and no field, method, setting or format is added.

**Why joints, and not a wider rule.** Measured by two mutations of the held test, each run against the `CharacterController:*` cases:
- **Every light body exempt** (the wall and the stair refusal gone). Five cases fail:
  - M34's walk through the shards: the Warden rises 0.210 m through the hulls and 0.184 m through the boxes, against 0.1;
  - M34's light box below `StepHeight`: 0.058 m, against 0.05;
  - M34's light ramp: 0.209 m;
  - M48's per-face case;
  - the new joined-boxes case.
- **Any joint counts** (bodies joined only to each other held). Only the new joined-boxes case fails: the Warden climbs to 0.251 m, and the boxes move 0.07 m where they should move more than 1 m.

So only the anchored test keeps every existing case. A wider rule would reverse M34's debris rule. "A character does not walk up a light Dynamic ramp, and walks up a heavy one" (a loose 50 kg wedge, from static ground) runs unchanged, so no existing case changes.

**What it leaves** (`Docs/Backlog.md` §6, the light-body row):
- A loose light body stays debris from static or heavy ground, and the character pushes it rather than climbs it: a light raft or dinghy that only buoyancy holds up, with no joint mooring it, and light bodies joined only to each other.
- **The lead accepted the joint-held rule as item 1's fix, and the limit with it** (2026-11-26). Boarding a floating boat or raft from a beach or from the water belongs to M55 (Riding and seating, phase 10, Skerries' brief S13), which decides it. The Backlog row names M55.
- Until then a game moors a raft it wants stepped onto from a jetty with a joint, or makes it heavier than the character.

### Tests

All the cases are in `CharacterControllerTests.cpp`:
- `RopeBridge` gains `endHingeInset`, where 0 keeps M48's bridge bit for bit, and `GetEdgeAboveRim`.
- "CharacterController: a character crosses a bridge of thirteen hinged 25 kg planks whose end planks pivot above the rims four times, each onto the far rim at a clean walk's pace": the world hinges 0.45 m in.
  - Each crossing arrives within 200 ticks; with the fix they take 192, 187, 188 and 188.
  - M48's sink and deck checks hold: under 3 cm of sink, and the deck at least 3 cm lower underfoot.
  - An edge that a crossing steps onto from its rim stands more than 1 cm above the rim.
- "CharacterController: a character walks up the slope of a light Dynamic ramp that a joint holds at its requested speed, as up a heavy one": a wedge 2 m long at Plank02's 12.9 degrees, hinged to the world along its high edge, walked up from the static floor at 4.2 m/s. The 25 kg ramp is climbed in at most a tick more than the 500 kg one, which takes 43 ticks.
- "CharacterController: a character steps up onto the edge of a light Dynamic beam that a joint holds, from static ground and from another light body": a 25 kg beam hinged to the world, its top 0.2 m above the floor in one block and 0.2 m above a loose 30 kg slab that the character stands on in the other.
- "CharacterController: a character pushes light Dynamic boxes joined only to each other below StepHeight instead of climbing them": two 0.35 kg boxes 0.25 m high, welded by a `FixedJoint`. It guards the anchored test.
- "CharacterController: a character steps up onto the edge of a light Dynamic beam held by a Static body, by a Kinematic body and through another joined body, from static ground" (the review's finding 1): the beam case's beam, hinged to a 0.4 m block beyond its far end. The block is Static in one block, Kinematic in another, and in the third a loose 25 kg crate that is hinged to the world.
- **Never squeezed** (the review's finding 4): `CrossBridge` records whether any update found the character squeezed. The pivoted bridge's crossings, and every block of both beam cases, check that none did.
- "CharacterController: four bridge crossings end at one pose at Jolt thread counts 0, 1 and 8" runs the pivoted bridge too.
- **Failing first.** With the fix's two tests reverted (the held test in `OnContactSolve` and in `IsStair`, the rest of the diff kept), the Debug run fails the three cases of the fix and passes the other 52 of the 55:
  - the bridge: crossings 1 and 3 do not arrive within 200 ticks; crossing 1 ends on the left rim at x −0.084, and crossing 3 at x 1.02 on the deck, after a long stall at the rim;
  - the ramp: the character stays at its toe (x 0.82, on the floor) for all 120 ticks;
  - the beam: the character stays at x 0.70 against the beam's edge, on the floor (y 0) and on the slab (y 0.1).

  The joined boxes pass there, as they must, and fail only under the any-joint mutation above. The thread-count case passes there too.
- **Each branch of the walk, by mutation** (the review's finding 1; each run against the 56 `CharacterController:*` cases, one mutation at a time):
  - **No world anchor** (a joint to the world not counted): the pivoted bridge, the ramp, the beam and the three-block case's crate block fail, 4 cases.
  - **No Static or Kinematic anchor:** only the three-block case fails, in its Static and Kinematic blocks.
  - **Static bodies only** (`IsStatic` in place of `!IsDynamic`): only the three-block case fails, in its Kinematic block.
  - **Direct joints only** (no chain through Dynamic bodies): only the three-block case fails, in its crate block.

### FeatureTest and hashes

- **`Scaffold.py`** (the Release editor, after the engine assets' bake) regenerated FeatureTest, and only `CharacterMoves.replay` moved, with its `Provenance.json` entry:
  - `FinalStateHash` 57aaced8d5030613 became 2f4ee2c2dc8bf8bf, at the same `FinalTick` 488;
  - every checkpoint moved, from tick 60 on;
  - the recording's release of L comes at tick 223 instead of 224.

  Every other replay that the scaffolds record came out byte for byte as committed.
- **Why it moved.** The bridge's planks are the only light bodies that joints hold which a committed replay's character meets, so the move is the `Walker`'s: it reaches the far rim a tick sooner. The unit bridge of M48's shape moves the same way: its first crossing, which also starts on the rim, takes 192 ticks where main took 193, with one tick fewer at under half speed. Read from the rule rather than traced in the replay: on main, a plank's walkable face that met the `Walker` while the static rim was its ground was M34's wall for that tick, and it is no wall now.
- **Other hashes hold.**
  - The rule acts only in a character's update, against a light body that joints hold.
  - Of FeatureTest's character scenes, only `CharacterMoves.scene` holds joints. `CharacterDebris`, `Components`, `Physics`, `Scripting` and `Surfaces` hold none, and their replays were recorded again byte for byte.
  - No tracked demo holds a `CharacterController`: Tetris, RollingBall, Breakout and NativeTest. So their replays cannot move, and the games suite was not run.
- **The determinism cases.**
  - The thread-count case holds both bridges at one pose at 0, 1 and 8 Jolt threads, in Debug and Release.
  - The Debug editor (`--run-tests --filter CharacterMoves --renderer none`, on a copy of the regenerated FeatureTest) verifies `CharacterMoves.replay`, which the Release editor recorded, at its new hash, and passes `Physics.CharacterMoves` (three cases) and `Record.CharacterMoves`.
- **The suite's bridge.** `Physics.CharacterMoves` passes with the fix, so the scene and the suite need no change.

### Documents

- Architecture §9.6, "Characters and Dynamic bodies": the rule for light bodies that joints hold, and the new bridge case.
- The comments of `CharacterController.h` (the light-body paragraph, the frozen list, `Mass`, `Update`), `CharacterController.cpp` and `CharacterContactRecorder.h`.
- `CharacterController.Mass`'s description (`PhysicsRegistration.cpp`), and the references regenerated from it: `Components.md`, `ScriptAPI.md`, `Methods.json`, the scene and prefab schemas, and `Engine.d.luau`.
- The luau-gameplay skill's `characters-and-input` page, its light-body and `Mass` bullets.
- `Docs/Backlog.md` §6, the light-body row.

### Runs

On the final tree (2026-11-26):
- **Builds:** Debug and Release, 28 projects each, 0 warnings.
- **Unit, Debug, targeted:**
  - `CharacterController:*`: 55 passed, also in Release, with the same 16,026 assertions.
  - `PhysicsSystem:*` without its seeded fuzz case, `PhysicsWorld:*`, "Physics: trigger detects a character through its inner body", `PhysicsBindings:*`, `DocExamples*` and `Joint*`: 228 passed.
  - The fuzz case, run directly at its full count on the loaded machine, ran past its 120 s limit and was stopped; it passed in the sharded suite below, at `Test.py`'s Debug scale. Its worlds hold no joints, so the held test never walks a joint there.
  - The two mutations and the failing-first run above.
- **Unit, Debug, unfiltered** (`Test.py --parallel 4 --timeout 14400`): 5,626 of 5,627 cases passed in 78 shards.
  - The one failure, "GoldenScene: the scaffold's sources and their imported copies are the Tests/Data fixtures", read FeatureTest in the minutes that `Scaffold.py` rewrote it (the race M34's record names).
  - It passed when run alone afterwards.
- **FeatureTest:** the engine assets' bake (`Editor --headless --renderer vulkan --bake-engine-assets`, Release), `Scaffold.py` and `Scaffold.py --check` under one GPU hold: passed, the check byte for byte outside `Library/`.
- **The Debug editor** on copies of FeatureTest (`--run-tests --renderer none`): `Physics.CharacterMoves` passed before `Scaffold.py` (three cases), and `--filter CharacterMoves` passed after it (five cases, the replay at its new hash among them).
- **Static checks:** `Lint.py` (0 findings), `Format.py --check` and `GenerateDocs.py --config Debug --check` (23 references verified): passed.
- **Not run:**
  - no gpu case or golden, since nothing renders differently;
  - no automation test, since no method or editor behaviour changes;
  - not the games suite (above).

### The review's fixes

The independent review of `a46abf02` (`bin/Reviews/P9/p9s-s19-review.md`) had 0 blockers, 0 majors, 2 minors and 4 nits. It found the fix sound and narrow, its cost fine and the hash move explained. Every finding is fixed:
1. **The walk's other branches** (minor): the three-block beam case and the four mutations, above.
2. **The rule as the code has it** (minor): the lead keeps the rule as it is. Architecture §9.6, the characters page, the comments of `CharacterController.h`, `CharacterController.cpp`, `CharacterContactRecorder.h` and `PhysicsWorldState.h`, and this record state it exactly: any live joint, of any type and with any limits, to the world or to a Static or Kinematic body, directly or through joined Dynamic bodies. None of them says "cannot be pushed aside" any more. `Docs/Backlog.md` §6 adds the tethered and rail-mounted crates, and the hub whose translation is locked, as part of the accepted rule. `CharacterController.Mass`'s description already said "joints hold the body to the world or to a body that is not Dynamic", so the references do not change.
3. **The walk's place** (nit): `OnContactSolve` asks `IsHeldByJoints` after M48's light-ground return. The outcome is the same, since both are early returns of pure tests.
4. **Never squeezed** (nit): the squeeze checks, above.
5. **`Update`'s comment** (nit): its paragraph is re-wrapped.
6. **The missing logs** (nit): the Release `CharacterController:*` run, the GoldenScene case alone and the format check, each through its script, logged in `bin/Reviews/P9/scratch/p9s-s19/`.

**Runs** on the fixes' final tree, each logged in `bin/Reviews/P9/scratch/p9s-s19/` (2026-11-26):
- **Builds:** Debug and Release, 28 projects each, 0 warnings (`build-fix-debug.log`, `build-fix-release.log`).
- **`CharacterController:*` through `Test.py`:** 56 passed in Debug and 56 in Release (`fix-unit-debug-character.log`, `fix-unit-release-character.log`).
- **The four branch mutations:** one temporary switch, built once and removed (`mut-*.log`, with `mut-none.log` the unmutated run).
- **The GoldenScene case alone through `Test.py`:** passed (`fix-unit-debug-goldenscene.log`).
- **Unit, Debug, unfiltered** (`--parallel 4 --timeout 14400`): 5,628 of 5,628 cases passed in 78 shards (`fix-unit-full.log`).
- **The Debug editor**, `--run-tests --filter CharacterMoves --renderer none` on a copy of FeatureTest: five cases passed, `CharacterMoves.replay` at its new hash among them (`fix-replay-debug.log`).
  - The fixes change no outcome: the walk's new place gives the same answers, and the rest are comments, documents and tests. So FeatureTest is unchanged, and `Scaffold.py` did not run again.
- **Static checks:**
  - `GenerateDocs.py --config Debug --check`: 23 references verified (`fix-gendocs-check.log`).
  - `Format.py --check` and `Lint.py` (0 findings), after the last edit (`fix-format-final.log`, `fix-lint-final.log`).

## Before phase 9 forks

- [ ] Items 1 to 9 landed on main, each reviewed and its findings fixed.
- [ ] ADR 0060 decision 4's M49 row amended for the per-model draw distance.
- [ ] The Skerries session told through the product owner what landed, with the bridge's planks back at 25 kg and the boats' physics back on the prefab instances as its checks.
