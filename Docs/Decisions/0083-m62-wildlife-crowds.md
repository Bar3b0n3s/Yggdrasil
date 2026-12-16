# 0083 — M62 Wildlife crowds

- **Status:** accepted, the milestone's plan and record, in phase 11 of the Skerries program (`Docs/Decisions/0060-skerries-engine-program.md`).
  - **The record.** M62's builder amends this record on `milestone/m62` as each wave lands, in "The W62.1 record" to "The W62.3 record", making decision 3 exact where it leaves a choice to the milestone. The lead's reviews and the landing follow.
  - **Amended by** `Docs/Decisions/0097-m73-doors-that-change-paths.md` (M73, phase 14): the NavigationAgents phase first syncs the mesh's passages and, in Play, dispatches `OnNavPassageChanged`, an `Engine` agent moving under its entity's `NavAccess` (its decision 3E), and `FindPath` returns a fifth value, the passages it crosses (its decision 3F).
  - Lead-owned.
- **Date:** 2026-12-07.
- **Decided by:**
  - the product owner: the program, M62's design default and its gate (ADR 0060 decisions 2, 4 and 7), carving and DetourCrowd out (decision 1, the owner's answer 6) and the research's recommendations (answer 8);
  - the lead: the waves, the design defaults below, the research's open choices (decision 4), the five items Backlog §2's navigation row listed for M62's plan and S13's two findings placed in this milestone, and the ledger needs; recorded by the lead.
- **Base:** main `e0d7bde1`, engine 0.11.0, with phase 11's setup (`Docs/Decisions/0079-phase-11-setup-follow-ups.md`) landed. Its item 1 is the navigation M62 builds on: a goal on a polygon's edge is reached on a gridded mesh (`Engine/Source/Engine/Navigation/NavigationWorld.cpp:792-805`), the overlay draws the links before the edges (`Scene/NavigationDebugDraw.h:51-65`), and `FindPath`'s description names the 8,192-node search and the 4,096-polygon corridor (`Scripting/Bindings/Navigation.cpp:294-299`). Every value this record calls today's was read at `e0d7bde1`. `Docs/Backlog.md`'s lines are cited at phase 11's documents commit, which split §1's phase 11 row into five and added one §2 row: four lines past those at `e0d7bde1` from its line 60 on and five from 106 on.
- **Authority:**
  - Roadmap "Rules for every milestone"; ADR 0023; ADR 0028 decisions 10, 11 and 17; ADR 0051;
  - ADR 0060 decisions 1, 2, 4, 6, 7, 8 and 9, and the owner's answers 6 and 8;
  - ADR 0045 (M30's navigation; decision 5, the hidden components), ADR 0070 (M51's tiles and links), ADR 0079 decision 1 (the setup's navigation);
  - ADR 0075 (M55: `RideGround`, the seating recipe), ADR 0066 (M48's moves), ADR 0050 decision 2 (the world's phases), ADR 0061 (M43's canonical passes and `EntitiesVisited`);
  - Architecture §3, §5.3, §5.7, §6.13, §9.6, §11.5, §13.7 and §15.5.
- **Briefs:**
  - Skerries' S14 (`Projects/Skerries/Design/EngineTasks/S14-WildlifeNavigation.md`), part 2: Expected items 3 (avoidance), 4 (obstacles) and 5 (determinism) (`:29-31`), its checks (`:35-38`), "Still to come in M62" (`:102`), and the five items of its 0.10.0 "Found" (`:104-129`) as Backlog §2's navigation row listed them for M62's plan (`Docs/Backlog.md:101`, which since phase 11's documents commit gives this milestone the pool and the cut flag and keeps the other four with no milestone; ADR 0079 decision 1, "Navigation, M62's row"). Part 1 landed with M51.
  - Skerries' S13 (`S13-CharactersAboard.md`), its "Checked on engine 0.11.0 (2026-12-02)", "Found" (`:94-109`): its first two findings, placed here by the lead because M62's `Character` move drives a `CharacterController` through the same calls.
- **Research:** `bin/Reviews/P8/research/life.md`, its S14 section, N2 (`:629-659`), its alternatives (`:673-684`) and questions 9 and 10 (`:878-882`), re-verified at `e0d7bde1`; the triage's rows 19 to 22 (`bin/Reviews/P11/brief-triage-2026-12-02.md:40-43`). Where they and this record differ, this record is the rule (decision 4).

## Context

- **The brief** (S14 part 2): goats graze and bound along Ridgeback, herons stalk the channels, dozens of crabs scatter from the cartographer's feet, and animals go round the vehicles the player leaves (`:20-22`). Expected: local avoidance "from scripts through the agents' desired velocities", dynamic obstacles (a box or a cylinder) for parked vehicles, all deterministic in the fixed step (`:29-31`). Its checks (`:35-38`): a goat paths the length of Ridgeback leaping two ledges by links; sixty crabs scatter without overlapping (centres never closer than their radii); a goat walks round the parked buggy; their replays verify in every configuration. Since 0.10.0 the goats' 1.1 km path, on a mesh grown to 25,647 polygons by height bands, runs out of the search's nodes and reads as unreachable (`:113-118`).
- **What the engine has today** (each at `e0d7bde1`):
  - **Navigation** is ECS-agnostic (Architecture §3, `Docs/Architecture.md:199`). `NavigationWorld` answers paths, closest points, walks and random points and keeps no state between calls (`Navigation/NavigationWorld.h:29-33`). A* has one pool of `MaxNavigationQueryNodes` 8,192 nodes per agent type (`:56-58`; `NavigationWorld.cpp:573`), the corridor 4,096 polygons (`.h:59-60`), a script's path 256 corners (`Scripting/ScriptLimits.h:89`). `NavigationPath::Complete` is false alike for an unreachable goal and a cut search (`.h:87-90`; `.cpp:752`, `:804`). `NavigationQueryOptions` holds `MinY` only (`.h:67-70`; checked by `Bindings/Navigation.cpp:88-122`).
  - **The components** `Navigation`, `NavModifier` and `NavLink` form the Navigation category (`Scene/Components/BuiltinComponents.h:162`), all hidden from scripts (`Scene/Registration/NavigationRegistration.cpp:124`, `:146`, `:160`; ADR 0045 decision 5), among 85 components in 20 categories (`Tests/Source/Engine/Scene/Components/BuiltinComponentsTests.cpp:57`, `:973-975`). Nothing is an agent or an obstacle.
  - **Detour** is vendored without DetourCrowd and DetourTileCache (`Vendor/Detour/VENDOR.md:40-43`). Its `moveAlongSurface` and `getPolyHeight` (`Include/DetourNavMeshQuery.h:388`, `:499`) use exact operations and `sqrtf` only (the audit, `VENDOR.md:56-66`). A query's node pool holds at most 65,535 nodes (`DetourNavMeshQuery.h:173`; 16-bit `dtNodeIndex`, `DetourNode.h:31-32`), and across tiles A* keeps one node per polygon and side it enters by (`Source/DetourNavMeshQuery.cpp:1067-1073`). `findPath` flags a pool that ran out `DT_OUT_OF_NODES` and a cut corridor `DT_BUFFER_TOO_SMALL` (`:1160-1164`, `:1202`).
  - **The layers.** Scene does not include Navigation (`Scripts/ModuleRules.json:377-401`). Session, at layer 5, owns the world, built per scene (`Session/PlaySession.cpp:2021`, `:1277`), and Scripting reaches both the scene and the world (`Scripting/ScriptHost.h:102`, `:245`).
  - **The fixed step** runs 31 phases (`Session/PlaySession.h:79-153`). After the gameplay code come the world's NativeStep, SpriteAnimation and AnimationSystem (`PlaySession.cpp:2166-2187`), then the transform update and physics. The world pause holds the world's phases (`PlaySession.h:72-78`). The state hash has no navigation block (`PlaySession.cpp:2490-2540`). A lander's pass visits in canonical order through `CollectCanonical`, counted in `EntitiesVisited` (`Scene/Scene.h:186-190`, `:231-235`; `0060:1136`).
  - **Characters.** `PhysicsSystem::MoveCharacter` and `GetCharacterState` return NotFound "entity {} has no character" until the physics makes the character (`Scene/PhysicsSystemCharacters.cpp:23-37`, `:78-84`), and every `CharacterController` method raises it (`Scripting/Bindings/Components.cpp:245-317`).
    - A controller added in `OnFixedUpdate` gets its character at that tick's PreStep rebuild (`Scene/PhysicsSystem.cpp:1714`; `CreateCharacter` `:1433-1471`), one added in the frame phase at the next start flush (`Scripting/ScriptEngine.cpp:516`).
    - PreStep item 5 teleports a character whose `Transform` a script wrote, then updates it with the tick's `PendingMoves` and drops the moves of characters that do not exist (`PhysicsSystem.cpp:1847-1894`). PostStep rides (M55, `:2005`) and writes the pose back (`:2006`).
    - The seating recipe: "The new character is not grounded in its first update" (`.claude/skills/luau-gameplay/characters-and-input.md:157`).
  - **Transforms.** `TransformSystem::GetWorldPosition` walks the parent chain (`Scene/TransformSystem.cpp:402-405`); `SetWorldPosition` is a tracked write (`TransformSystem.h:67-69`), so a new writer needs no `Banned.TransformWriteFiles` entry (`ModuleRules.json:774-776`). An engine-written stored field is `ReadOnly` (`Reflection/FieldInfo.h:46`), as M57's `PelvisOffset` (`Scene/Registration/AnimationRegistration.cpp:331-333`).
  - **Perf:** `navigation/150Agents/tickMs` (8.0) and `navigation/Bake1600m/seconds` (300) (`Scripts/Lib/perf.py:92-95`), in the `navigation` part (`Scripts/Perf.py:1584-1645`).
- **Corrections to the brief** (to the Skerries session through the product owner at the phase's end):
  - **Obstacles are not carved** (ADR 0060 decision 1, the owner's answer 6). A `NavObstacle` joins the avoidance, and `FindPath {AroundObstacles = true}` routes round it. A vehicle that closes the only way (a ledge) is not routed round: the path crosses it and the agents stop at it.
  - **Scripts steer.** The engine follows no path. A script writes `NavAgent.DesiredVelocity` toward its path's next corner; the engine avoids, moves and writes `Velocity`.
  - **Every agent avoids every other,** whatever its agent type: goats avoid crabs.
  - **"Centres never closer than their radii"** holds for agents the engine moves on open ground, as the sum of the two radii. Against walls and in narrow wedges it holds as far as the walls allow (§6).
  - **The leap stays the script's** (ADR 0070 decision 1). An agent crossing a link is set to `Report` while its script moves it, then back.
  - **S14's 0.10.0 "Found"** (decision 4.10). A cut search is now told from an unreachable goal, and the 8,192 nodes no longer cut a gridded mesh's search. `NavModifier` agent types, a `MaxY`, a `RandomPoint` across links and a readable `NavLink` stay in the Backlog, each with its workaround: split boxes, the script's height check, `Pathing.Roam`'s own points and the crossing's corners.
  - **S13.** A controller added this tick answers as a character in the air and takes `Move` (decision 3D). A seated character's path is its seat's (a recipe line). The rider's turn stays the game's to read (Backlog §2).

## Decisions

### 1. Scope

S14 part 2 as one milestone, M62, in phase 11 (ADR 0060 decision 2, "any"): **first** in phase 11's fixed train order (M62, M63, M60, M59, M61; ADR 0060's phase 11 ledger), owning `Session/PlaySession.{h,cpp}` for the phase. It delivers:
- `NavAgent` and `NavObstacle`, with the registry enums `NavAgentMove` and `NavObstacleShape`;
- first-party ORCA avoidance through arithmetic and `sqrt` only, its state component data, in a new world phase `NavigationAgents`;
- three moves: along the mesh (`Engine`), through a `CharacterController` (`Character`), or reported only (`Report`);
- `FindPath`'s `AroundObstacles` detour, a node pool sized to a gridded mesh, and a fourth value that tells a cut search;
- S13's controller added this tick answering as in the air, and the recipe's seated path;
- the navigation view's agents and obstacles; one validation code, a perf metric, a replay and FeatureTest coverage in every mode.

**Out** (`Docs/Backlog.md` §2 at landing):
- carving and DetourCrowd (ADR 0060 decision 1; §2's navigation row keeps them out);
- engine path following (a target and a corridor per agent);
- turning an agent to face its velocity (the game turns a child model);
- a moving box obstacle's velocity in the avoidance (a cylinder carries one);
- `NavModifier.AgentTypes`, a query's `MaxY`, a `RandomPoint` that follows links and a `NavLink` readable by scripts (decision 4.10; already kept, with no milestone, in §2's navigation row, `:101`, since phase 11's documents commit);
- a read of the last step's ride turn beside `GetRideBody()` (S13's third finding, decision 4.11; already a §2 Physics row, `:110`, since phase 11's documents commit).

**Accepted at landing** (§6):
- An agent avoids its 10 nearest neighbours within its reach (at most 30 m) over a 2 s horizon (1 s for boxes). Engine agents' centres are kept the sum of their radii apart on open ground, and against walls as far as the surface move allows.
- A box obstacle is avoided as standing still each tick. An obstacle's velocity is its entity's physics velocity, zero without a body or a character.
- Engine agents stand on the detail surface at their origin, never cross an off-mesh link and never turn. A Character agent's `Velocity` is its walk, not its deck's ride.
- `AroundObstacles` detours only where its corners are walkable; an obstacle that closes the only way leaves the path across it.
- A controller added this tick answers as in the air until its character exists, also when the physics never makes one (a refused controller).
- A version 1 mesh keeps the 8,192-node search (it answers as 0.9.0 does, ADR 0070 decision 12).

### 2. Structure: one milestone, three waves

| Phase | # | Name | Brief | Lands | Gate | Size (builder-sessions) |
|---|---|---|---|---|---|---|
| 11 | M62 | Wildlife crowds | S14 part 2; S13's two findings | "any" (ADR 0060 decision 2): **first** in phase 11's fixed train order (M62, M63, M60, M59, M61; ADR 0060's phase 11 ledger), owning `Session/PlaySession.{h,cpp}` for the phase (decision 8's fifth hottest file), so its 32nd phase and the seven phase-list cases it amends are on the tree before the other landers' session cases run; no adaptation at its merge beyond the shared lists' appends | phase 11's batch gate, `CI.py --require-clang-cl` | ~5.5 (W62.1 ~2.5, W62.2 ~1.5, W62.3 ~1.5), +0.5 at risk |

One builder, on `milestone/m62` in `D:/Engine/.claude/worktrees/m62`, works the waves in order. No contract (ADR 0060 decision 7).
- **W62.1, the agents (~2.5):**
  - the two components and enums, the solver (3B), the phase and its pass with the three moves, `MinY` and the separation (3C);
  - the controller added this tick (3D); `NAV_AGENT_INVALID` and its fixture (3G);
  - the unit cases and the crowd's pinned digest.

  Its first checkpoint fixes what a contract would freeze, M42's way: the component fields, the solver's value types, `NavigationWorld::MoveAlongSurface` and the phase's place.
- **W62.2, paths, scripts and the view (~1.5):** `AroundObstacles`, the pool sized to the mesh and the cut (3E); the binding (3F); the navigation view's agents and obstacles (3H); the fuzz families and seeds; the script cases.
- **W62.3, coverage, tools and documents (~1.5):** FeatureTest's scaffolds (suite, replay) and `Api/CharacterController.test.luau` extended in place through the scaffold that writes it, `Scaffold/Scripting.jsonl`; `test_navigation.py`; Perf.py's metric; Architecture, the Roadmap, the Backlog, the skills and the generated references.

### 3. Design defaults: M62 Wildlife crowds

**What M62 adds:** two components, two registry enums, one `PlaySessionPhase`, one validation code, one perf metric, one replay, one query option and a fourth `FindPath` value.

**What it does not add:** a namespace, function, proxy method, callback, `IScriptHost` member, automation method, MCP tool, settings section, `AssetType`, render pass, pipeline, shader struct, stats field, state-hash block, format version, fuzz target, module, module rule or vendored library.

**A. The components.** Each is version 1, category Navigation after `NavLink` (`BuiltinComponents.h:162`; `NavigationRegistration.cpp` after `:155-170`), requires Transform, and is serialized, script-visible, editor-visible and removable; every field is described. `NavigationRegistration.cpp`'s file comment (`:16-20`) names these two run-time components as the script-visible ones.
- `NavAgent`:
  - `AgentType` (string, empty: the mesh's first; at most `MaxNavAgentNameLength` bytes): the mesh an Engine agent walks, and the radius and height when `Radius` is 0;
  - `Radius` (m, 0, [0, 10]): 0 takes the agent type's baked radius, or 0.5 m without a mesh or such a type;
  - `MaxSpeed` (m/s, 3.5, [0, 100]) and `MaxAcceleration` (m/s², 20, [0.1, 1,000]);
  - `DesiredVelocity` (vec3, m/s, zero; each component within `MaxCharacterSpeed`, `Physics/CharacterController.h:123`): written by scripts; its horizontal part is the agent's preferred velocity;
  - `Velocity` (vec3, m/s, zero, `ReadOnly`): written by the engine each tick, horizontal; scripts, automation and the inspector read it;
  - `Avoidance` (bool, true): false walks the desired velocity through the crowd, and the neighbours take the whole avoidance;
  - `Priority` (int, 50, [0, 100]): of two neighbours the lower takes the whole avoidance; equals take half each;
  - `Move` (`NavAgentMove`, `Engine`): `Engine` moves the entity along its mesh; `Character` hands the velocity to its `CharacterController`; `Report` only writes `Velocity`;
  - `MinY` (m, −1,000,000,000, within `MaxNavigationCoordinate`): an Engine agent never enters a polygon whose surface dips below it (the tide, as a query's `MinY`); the default leaves out nothing.
- `NavObstacle`:
  - `Shape` (`NavObstacleShape`, `Cylinder`): `Cylinder` or `Box`;
  - `Radius` (m, 0.5, [0.05, 100]) and `Height` (m, 2, [0.01, 1,000]): a cylinder centred on the entity;
  - `HalfExtents` (vec3, m, 0.5 each, [0.01, 1,000]): a box centred on the entity, scaled by its world scale and turned by its world yaw only, as `NavModifier`'s box (`NavModifierComponent.h:22-32`).
  - It is run-time only and never the bake's input (`NavigationBakeInput` unchanged), so no committed mesh turns stale.

**B. The solver** (`Navigation/NavigationCrowd.{h,cpp}`, new): ECS-agnostic values in and out; float arithmetic and `std::sqrt` only; written from this decision, with no outside code.
- **Inputs.** Per agent: its UUID, XZ position, base height and height, radius, tick-start `Velocity`, preferred velocity (the desired XZ clamped to `MaxSpeed`), `MaxSpeed`, `MaxAcceleration`, `Priority`, `Avoidance` and whether it moves. Per obstacle: its shape, XZ centre, vertical span, radius or box axes and half extents, and velocity.
- **Neighbours.** The agents and cylinder obstacles within the agent's reach whose vertical spans overlap its own. The reach is `MaxSpeed × NavAgentTimeHorizon` plus both radii, at most `MaxNavAgentNeighbourDistance` (30 m). They are found through a uniform XZ grid as wide as the largest reach, each cell in canonical order, and the `MaxNavAgentNeighbours` (10) nearest are kept, by squared distance, then UUID. Every box obstacle within reach counts.
- **A neighbour's half-plane** (ORCA) for agent A against neighbour B. Let p = p_B − p_A, v = v_A − v_B, r = r_A + r_B, τ = `NavAgentTimeHorizon` (2 s) and Δt the step.
  - **Apart** (|p|² > r²): w = v − p/τ.
    - When w points back past the cut-off disc (w·p < 0 and (w·p)² > r²|w|²), the normal is n = w/|w| and u = (r/τ − |w|) n.
    - Otherwise the nearer leg of the cone (left when det(p, w) > 0), at leg length √(|p|² − r²), gives the line's unit direction d, and u = (v·d) d − v.
  - **Overlapping** (|p|² ≤ r²): w = v − p/Δt and u = (r/Δt − |w|) w/|w|.
  - The half-plane passes through v_A + s u along d (or along n's perpendicular); the allowed side is the left.
  - A's share s is ½ between equal priorities, and 1 against a higher priority, a neighbour without `Avoidance` or a cylinder obstacle. An agent whose own `Avoidance` is false takes no line.
- **A box** gives one half-plane, from the closest point q of its outline in XZ to A. Let n = (p_A − q)/|p_A − q| and δ = |p_A − q| − r_A. Allowed: v·n ≥ −δ/τ_o (τ_o = `NavObstacleTimeHorizon`, 1 s), or v·n ≥ −δ/Δt when inside (δ < 0).
- **The linear program** finds the velocity nearest the preferred one, within `MaxSpeed`, that satisfies every half-plane: the boxes' lines first, then the neighbours' by (squared distance, UUID).
  - It is incremental: each violated line is solved on itself against the earlier lines and the speed circle.
  - When infeasible, it takes the velocity that least violates the worst line, over the lines in the same order.
  - Then the change from the tick-start `Velocity` is clamped to `MaxAcceleration × Δt`, and the result to `MaxSpeed`.
- **Jacobi.** Every velocity comes from tick-start inputs only, so the result does not depend on the order the agents are solved in.
- **Fallbacks.** A coincident pair, or a zero w, takes the direction +X for the lower UUID of the pair and −X for the other. Any non-finite result is zero.
- **The separation.** Up to `NavAgentSeparationPasses` (4) Jacobi passes run over the moving agents' candidates (p + v Δt).
  - Each pair closer than r_A + r_B, spans overlapping, is pushed apart along the line between them by the overlap, split by the shares above (a coincident pair by the X rule).
  - Each agent is pushed out of every obstacle's footprint grown by its radius.
  - A pass's pushes are summed and applied together.
  - A `Report` agent, or one without `Avoidance`, is pushed by none and pushes others wholly.
- **Constants** in `NavigationCrowd.h`: `NavAgentTimeHorizon`, `NavObstacleTimeHorizon`, `MaxNavAgentNeighbours`, `MaxNavAgentNeighbourDistance`, `NavAgentSeparationPasses`, `DefaultNavAgentRadius` (0.5 m) and `DefaultNavAgentHeight` (2 m). They are engine constants, so a later tuning field is an addition.

**C. The phase.** `PlaySessionPhase::NavigationAgents` is step 4d, after `AnimationSystem` and before `PreStepTransformUpdate`: a world phase, in Play and Simulate. Its ECS pass is `Session/NavigationAgents.{h,cpp}` (new), because Scene does not include Navigation.
- **The live guard.** Without an effectively enabled `NavAgent` the phase reads nothing further and writes nothing, so a scene without agents steps and hashes as before.
- **Reads, all before any write:**
  - the agents and obstacles of effectively enabled entities not pending destruction, through `CollectCanonical` (counted in `EntitiesVisited`);
  - positions by `TransformSystem::GetWorldPosition`, current after the tick's scripts, native systems and root motion;
  - an obstacle's velocity from `PhysicsSystem`: a character's `GetCharacterState().Velocity`, a body's `GetLinearVelocity` (`PhysicsSystem.h:686`), zero otherwise;
  - the world step's Δt.

  An obstacle on an agent's own entity is left out (the agent already counts).
- **Writes, in canonical order:**
  - `Engine`: from the agent's polygon (the nearest within `NavigationEndpointSearchDistance`, under its `MinY`), one `NavigationWorld::MoveAlongSurface` to its separated candidate, so walls slide. `MoveAlongSurface` is new: Detour's `moveAlongSurface` with the agent's filter, then `getPolyHeight` on the detail surface. The entity is placed there by `TransformSystem::SetWorldPosition`, its rotation and scale kept, and `Velocity` is the move's XZ over Δt. With no mesh, no such agent type or no polygon in reach, it stands and its `Velocity` is zero.
  - `Character`: `Velocity` is (candidate − position) in XZ over Δt, each component clamped to `MaxCharacterSpeed`, handed to `PhysicsSystem::MoveCharacter(entity, Velocity, Walk)`. The entity's `Transform` is never written. An entity without a `CharacterController` (one the seating recipe removed) sits out: no move, no neighbour, `Velocity` zero.
  - `Report`: `Velocity` is the avoidance velocity; nothing moves.
- **Characters and M55** (ADR 0075):
  - PreStep item 5's update consumes the move (`PhysicsSystem.cpp:1881-1887`). The phase runs after `OnFixedUpdate`, so its call is the tick's last and decides, as a later `Move` does (`PhysicsSystem.h:704-708`). A Character agent's script steers through `DesiredVelocity`, never `Move` or `MoveFree`; one that swims or leaps sets `Report`.
  - `RideGround` is untouched: PostStep rides the character after its update (`:2005`), so a goat walking a ferry's deck is carried and its `Velocity` stays its walk. Agents aboard one deck avoid each other in the deck's frame, up to the deck's turn within a tick (§6).
  - The phase never writes a Character agent's `Transform`. Such a write would be a teleport that ends the ride and its air momentum (`:1862-1875`; the recipe's "face the walk with a child", `characters-and-input.md:151`).
  - A controller added this tick takes the agent's move (3D), so an agent the seating recipe stands again walks in that tick.
- **Profiling:** a `PlaySession::NavigationAgents` zone. No stats field.

**D. Characters added this tick** (S13): `Scene/PhysicsSystemCharacters.cpp`, and `PhysicsSystem.h:704-713`'s comment as a reviewed change of a frozen header.
- **The rule.** An entity present in the session (`IsPresent`, `PhysicsSystem.cpp:601-605`) that holds a `CharacterController` whose character the physics has not made yet is answered as a character in the air.
  - `GetCharacterState` returns the default `PhysicsCharacterState` (`PhysicsSystem.h:524-552`): not grounded, the up normal, zero velocity, no ground collider, not squeezed, no ride body, no air momentum, no layer.
  - `MoveCharacter` stores the move. The first update takes it (item 1 makes the character and item 5 updates it in one PreStep), or the move is dropped when the controller goes first (`:1889-1894`).
- An entity without a `CharacterController`, or a disabled one, keeps NotFound. `physics.bodyInfo` is unchanged.
- `IsGrounded`'s, `GetGroundNormal`'s and `Move`'s descriptions (`Bindings/Components.cpp:574`, `:581-582`) and Architecture §9.6 (`Docs/Architecture.md:1509`) say it.
- **The recipe** (`characters-and-input.md:156-157`):
  - step 2 gains "seated, its path is its seat's (`.../Seat/Sit/<name>`): hold it by entity, never find it by path while it may sit";
  - step 3 gains "until the next physics step makes the character, its queries answer as in the air and its `Move` waits for that first update", in place of a guard.

**E. Paths** (`Navigation/NavigationWorld.{h,cpp}`):
- **`AroundObstacles`.** `NavigationQueryOptions` appends `Obstacles`, a span of `NavigationObstacle` (the shape's XZ footprint and vertical span, in world space), read by `FindPath` only.
  - After the straight path, each segment that crosses an obstacle's footprint grown by the agent type's radius (spans overlapping) is replaced by the shorter way round its outline: a box's corners, or a cylinder's circumscribed octagon.
  - Each detour corner is lifted onto the mesh (the closest point within 2 m), and `Raycast` must find each detour segment clear under the query's `MinY`. If not, the other side is tried; if neither, the original segment stays.
  - At most `MaxNavigationObstacleDetours` (16) detours a path, within the corner cap. A detour never splits a link crossing's two corners.
- **The pool sized to the mesh.**
  - A gridded agent type's query is initialized with the nodes its search can take: its polygons, links included, plus one per tile side a border polygon is entered across, at most Detour's 65,535 (`DetourNavMeshQuery.h:173`).
  - A version 1 agent keeps 8,192 (ADR 0070 decision 12's digest).
  - A search that completed under 8,192 nodes is the same under the larger pool: Detour allocates nodes in order and finds one by its polygon and state (`Source/DetourNode.cpp:121-137`). A case proves it.
  - Memory: about 40 bytes a node (`DetourNode.h:36-45`, the index arrays and the open list), at most about 2.6 MB per agent type.
- **The cut.** `NavigationPath` appends `Cut`: true when `findPath` reports `DT_OUT_OF_NODES` or `DT_BUFFER_TOO_SMALL` or the corner cap cut the path; false for a complete path and for an unreachable goal.

**F. Scripts** (`Scripting/Bindings/Navigation.cpp`; no namespace, function or `RegisterBindings.cpp` line):
- The generated proxies `NavAgent` and `NavObstacle` read and write every field, with `Velocity` read only (a write raises), and the shortcuts `Entity.NavAgent` and `Entity.NavObstacle`.
- `NavigationQueryOptions` becomes `{MinY: number?, AroundObstacles: boolean?}`. With `AroundObstacles` true, `FindPath` gathers the scene's effectively enabled `NavObstacle`s in canonical order (through `IScriptHost::GetScene`, `ScriptHost.h:102`); the other queries raise for the key.
- `FindPath(...) -> ({vector}?, boolean, {NavigationLinkCrossing}?, boolean)`: after M62 it always returns these four values, in this order: the path's corners (nil when no path is found), whether the path reaches the goal, the links it crosses (nil when it crosses none) and whether a cap cut the search (the node pool, the 4,096-polygon corridor or the 256 corners; false when no path is found). So `false, ..., true` means "plan on from the path's end", not "unreachable". Callers that name their values are unchanged; a count of the values (`select("#", ...)`), which reads 2 or 3 today (`Bindings/Navigation.cpp:146`, `:157`, `:173`), reads 4. "ScriptNavigation: FindPath reports each link it crosses with its corner, entity and kind" (`ScriptNavigationTests.cpp:269`, `:293-295`), which counts 2 on a path that crosses no link, is amended in place to 4, kept (decision 7).

**G. Validation** (`Scene/NavigationValidation.{h,cpp}`):
- `NAV_AGENT_INVALID` (Warning, not fixable), the 98th code: the first of phase 11's four, appended to both tables after `TERRAIN_SURFACE_UNUSED` (`ProjectValidator.cpp:301`, `:697-701`), before M60's, M59's and M61's (ADR 0060's phase 11 ledger). It sits in its own array `NavAgentDiagnosticCodes` (1) after `NavLinkDiagnosticCodes` (`NavigationValidation.h:37-38`). `FindNavigationSceneIssues` reports it inside `CheckNavigation` (`EditorCore/Project/ProjectValidator.cpp:1861-1875`), so there is no new `CheckScene` call.
- One finding an agent, the first of:
  - an Engine agent in a scene without a `Navigation` component;
  - an `AgentType` the scene's `Navigation` lacks (`FuzzySuggest`);
  - a Character agent without a `CharacterController`;
  - an Engine agent whose `Transform` the physics writes (a `CharacterController` or a Dynamic `RigidBody`);
  - a `NavObstacle` on the agent's entity (left out).
- An island scene (one a world's `SubScene` names) checks its agents against the worlds that name it, through ADR 0079 decision 1 item 2's map, with no finding for its own missing `Navigation`.
- Its fixture from `MakeValidationFixtures.py`, its `validation-codes` row and its §13.7 row.

**H. Automation and the editor:**
- **No method:** 129 methods and 87 MCP tools stay. The components go through `entity.*`, `edit.batch`, `component.schema` and `prefab.*`.
- **The navigation view** (`Scene/NavigationDebugDraw.{h,cpp}`) appends, after the authored links and before the polygon edges (ADR 0079's order: what matters first), each effectively enabled agent's circle (16 segments at its radius) with a line of its `Velocity` over a second, and each obstacle's outline, in canonical order, with or without a mesh. Arithmetic and square roots only.
- The generic inspector (Add Component's Navigation group).

**I. Stats and perf:**
- No stats field; the phase's visits count in `EntitiesVisited`.
- **Perf.py's `navigation` part** (warning-only; a `--renderer none` editor's lockstep ticks, as for `navigation/150Agents/tickMs`): `navigation/Crowd200/tickMs`, budget 3.0 ms, UNVERIFIED until W62.3 measures it; the first of phase 11's seven budgets in `BUDGETS`. On Perf's copy of `NavigationCrowd.scene`, 200 Engine agents in two groups cross through each other while a cylinder obstacle crosses them.

**J. FeatureTest** (IdSeeds 5901 and 5902 in M62's block 5900-5999, phase 11's ledger's blocks by milestone number; the scaffolds listed first of phase 11's, in the train order; every gate in each mode):
- **`NavigationCrowd.jsonl`** (5901) makes and bakes `NavigationCrowd.scene`:
  - a beach with a crab and a goat agent type, and a "Cartographer" walked by the suite (a `CharacterController` with a cylinder `NavObstacle`);
  - sixty crab agents (Engine, `MinY` at the water line) and a goat herd (Character, with `CharacterController`s);
  - a "Buggy" box obstacle on a static body, a `Report` agent and one without `Avoidance`;
  - every field leaf off its default somewhere, both shapes and the three moves (gates 1 and 1b).
- **Its suite** `NavigationCrowd` (`Isolation` Case; Editor, Release and Dist):
  - proxy reads and writes and the shortcuts, `Velocity` read only (gates 2 and 4);
  - sixty crabs fleeing the cartographer never closer than the sum of their radii over 600 ticks;
  - a goat reaching the far side of the buggy by `FindPath {AroundObstacles = true}` and its agent, never entering the box;
  - the Report agent's `Velocity` changing while it stands; `FindPath`'s fourth value false on a complete path.
- **`NavigationCrowdReplay.jsonl`** (5902) records `NavigationCrowd.replay` through `Record.NavigationCrowd` (Editor only): the cartographer walks the strand through the crabs, and the goat goes round the buggy. It verifies at one hash in Debug, Release and Dist and fails without its input.
- **`Api/CharacterController.test.luau`**, extended in place through the scaffold that writes it, `Scaffold/Scripting.jsonl` (no new scaffold): a controller added in a callback reads as not grounded and takes `Move` in that tick.
- **The fixture** `NAV_AGENT_INVALID` (gate 6); gate 7: every description; nothing new for gates 3, 5, 8 and 9.

**K. Python.** `Tests/Automation/test_navigation.py` appends:
- agents and an obstacle through `edit.batch`;
- in a lockstep play, two head-on agents pass without overlapping, and `entity.get` reads `Velocity`;
- `project.validate` reports `NAV_AGENT_INVALID`;
- with `require_gpu()`, `viewport.screenshot {annotate: {navMesh: true}}` draws the agents.

**L. Documents:**
- **Architecture:**
  - §3's Navigation row (`:199`, the crowd) and §5.3 (the two rows after `:604`);
  - §5.7 (step 4d; the world's phases) and §6.13 (`:1027`, the run time: agents, the pool);
  - §9.6 (`:1509`, a controller added this tick) and §11.5 (`:1735`, `FindPath`'s option and fourth value; the two proxies);
  - §13.7 (the code), §15.5 (the scene's row after `:2352`) and §18's M62 row.
- **The Roadmap's M62 section and `Docs/Backlog.md`:**
  - §1's M62 row (its landed note);
  - §2's navigation row (`:101`, worded at phase 11's documents commit: the pool and the cut flag M62's, the other four items with no milestone) closed for what M62 built (decisions 1 and 4.10), and decision 1's rows (the ride turn's §2 Physics row, `:110`, and the four navigation items are already written);
  - §6's tile row (`:419`) and reaches row (`:425`: the pool, the cut).
- **Header comments:** `NavigationWorld.h`, `NavigationDebugDraw.h`, `PlaySession.h` (the enum, the world's phases) and `PhysicsSystem.h` (3D).
- **Skills:**
  - luau-gameplay `navigation.md` (agents, a steering fence that `DocExamples` runs, obstacles, the detour, the cut, the leap in Report) and `characters-and-input.md` (3D);
  - luau-gameplay `SKILL.md` gets no line: phase 11's ledger allocates no index bytes. It measures 48,132 raw bytes, about 49,115 as "DocExamples: every skill document has the docs.get frontmatter and fits inline" measures the serialized `docs.get` result against the 49,152-byte offload (`Automation/Protocol/ResultOffload.h:35`), so about 37 bytes are left; a lander that must name its topic in the index trims at least as many bytes from it first, in the same commit, and runs the DocExamples case;
  - game-building `navigation.md` (a herd, a crab beach, a parked vehicle);
  - game-debugging `SKILL.md`: one line (an agent that stands still), at most 300 bytes, the first of phase 11's five in the train order, the detail in `validation-codes.md` (the code's row); M62's merge runs the "fits inline" DocExamples case.
- **The generated references.**

### 4. The research's questions, decided

The owner took the recommendations (ADR 0060, "The owner's answers" 8):
1. **First-party ORCA** (question 10), not DetourCrowd (ADR 0060 decision 4: CRT trig, hidden state, and it owns the positions).
2. **No carving** (question 9; decision 1, answer 6).

The choices the research left open, and its departures marked. ADR 0060 decision 4's M62 row is amended for them in phase 11's documents commit (2026-12-07): the 4d `NavigationAgents` phase, the solver in Navigation and the pass in Session, the node pool sized to a gridded mesh with the cut flag, and S13's controller added this tick.
3. **Departure: the phase is 4d, after AnimationSystem,** not between NativeStep and SpriteAnimation (`life.md:643`).
   - "PlaySession: M21's phases have their enumerator names" pins SpriteAnimation right after NativeStep (`Tests/Source/Engine/Session/PlaySession2DTests.cpp:69`).
   - After the Animator, the agent's root motion is in its position, and the phase still runs before the transform update and physics.
4. **The ECS pass lives in Session and the solver in Navigation.** Scene does not include Navigation (`ModuleRules.json:377-401`), and Navigation stays ECS-agnostic; no module rule changes.
5. **Departure: an obstacle's velocity comes from physics,** not from `PreviousWorldTransform` to `WorldTransform` (`life.md:655`): the interpolation snapshot copies one into the other at the tick's start (`PlaySession.h:82-84`), so the delta is zero for a body physics moves.
6. **Departure: a box is one closest-point half-plane,** not four ORCA edges: convex, enough for a parked vehicle, and simpler to keep deterministic.
7. **Departure: no `NavObstacle.Carve`** (no carving).
8. **Addition: `NavAgent.MinY`,** so an Engine crab pushed by the crowd keeps above the tide, as its queries do.
9. **`AroundObstacles`** as the research's path detour (`life.md:657`), with its corners checked by `Raycast`.
10. **The five items Backlog §2's navigation row listed for M62's plan** (the lead's rule: in when the brief's checks need it at about half a session or less; the row, `:101`, records this split since phase 11's documents commit):
    - **In: the pool sized to the mesh and the cut** (~0.5 session). The goat's 1.1 km check on a banded mesh needs it (`S14:113-118`; triage row 19). Its hash impact is decision 6's.
    - **Out: `NavModifier.AgentTypes`** (~0.5 to 0.75; triage row 21). A field on an existing component re-hashes every scene with a `NavModifier`, FeatureTest's `Navigation` and `NavigationLinks` replays included, and joins the bake input. The checks do not need it: the game's split boxes work.
    - **Out: `MaxY`** (~0.5). It needs a second height table and a two-sided `RandomPoint` draw; no hash moves. The dune check stays the script's.
    - **Out: `RandomPoint` across links** (~0.25 to 0.5; triage row 20). Its draws would change only under an option; `Pathing.Roam` serves.
    - **Out: a readable `NavLink`** (~0.25; triage row 22). ADR 0045 decision 5 and ADR 0070 decision 4.9 hold: a write changes nothing until a rebake. A crossing carries the entity, the `Kind` and the ends.
11. **S13** (the lead's brief):
    - the queries answer as in the air (3D), with its regression cases;
    - the seated path is a recipe line;
    - **the ride turn stays out:** a new `CharacterController` method needs `CharacterRide`'s and `PhysicsCharacterState`'s frozen headers, a proxy method with FeatureTest coverage in every mode and a fuzz family (~0.25 to 0.5 session), which is not "almost nothing". The game measures its entity's yaw meanwhile; `Docs/Backlog.md` §2's Physics row (`:110`, phase 11's documents commit) keeps it, with no milestone.
12. **Addition: the navigation view draws agents and obstacles,** so a screenshot shows the crowd.
13. **Perf** (`life.md:753`): `navigation/Crowd200/tickMs`, in the part's naming form; all 200 agents move (the moves are the measured cost), where the research had half of them `Report`.

### 5. Approvals

None. Nothing is downloaded or vendored: `moveAlongSurface` and `getPolyHeight` are in the vendored `Detour/` (`VENDOR.md:15-39`), under its audit.

### 6. Determinism, platforms and goldens

- **No committed hash moves** (ADR 0060 decision 6's M62 entry, on its "new components only" row, amended 2026-12-07 in phase 11's documents commit: new components, a world phase and the pool; no tracked hash moves).
  - The components are new and no tracked scene holds them; a scene without agents takes no new path.
  - The controller fix answers where a call raised, and no committed suite or replay calls a query or `Move` on a controller in its first tick: no "has no character" expectation exists in `Tests/` or FeatureTest.
  - The pool changes only searches that ran out of 8,192 nodes, which FeatureTest's small meshes never do. `Scaffold.py --check` re-records `Navigation.replay` and `NavigationLinks.replay` byte for byte, as at the setup (`0079:393`).
- **The crowd is deterministic by construction:** tick-start inputs (Jacobi), neighbours by (squared distance, UUID), the fallbacks above, float arithmetic and `sqrt` under the precise model, Detour's exact surface move, no randomness, the main thread.
  - "NavigationCrowd: sixty agents scattering ... matches its pinned digest" holds in both unit runs, and `NavigationCrowd.replay` verifies in Debug, Release and Dist.
  - Agents' state is component data in the scene block; Character agents move through the physics block. No new block.
- **The games.** A game replay whose path search ran out of 8,192 nodes may move under the pool sized to the mesh (ADR 0060 decision 6's M62 entry, on its "new components only" row, and its games paragraph, amended in phase 11's documents commit); Skerries dropped its bands, so probably none does. The session hears it with the corrections and re-records such a replay in its own session.
- **`project.upgrade`:** none.
- **Platforms:** only Windows is verified (ADR 0028 decision 10); no platform capability.
- **Goldens:** none added; the 70 stay byte-identical, since none draws the navigation view (`0070:219`); 75 after phase 11 with M60's, M59's and M61's.
- **Fuzz:** no target (54 of the bound's 56, `Tests/Automation/test_hardening.py:343-346`; 55 after phase 11 with M63's `InputBindingsFile`). Seeds and families:
  - `Tests/Data/Scenes/AllComponents.scene` gains `NavAgent` and `NavObstacle` (it holds no navigation component today);
  - "Bindings: 10,000 seeded play-session calls reject invalid inputs before physics" (`Tests/Source/Engine/Session/ScriptBindingFuzzTests.cpp:381`) gains a `Navigation` family (`FindPath`'s options, the proxies' writes) and the calls on a controller added this tick;
  - "NavMeshData: 10,000 seeded mutations of a payload never crash" (`Tests/Source/Engine/Asset/NavMeshDataTests.cpp:940`) runs `MoveAlongSurface` and `FindPath` with obstacles on every accepted payload. The extended reader's 1,000,000-iteration run waits for phase 12's hardened gate (ADR 0060 decision 7), as `Docs/Backlog.md` §3's hardening row (`:232`) says.

### 7. Process

- **One builder** in its own worktree, the three waves in order; one independent review per wave, every confirmed finding fixed, nits included.
- **Reviewed changes:** `PlaySessionPhase` (a phase, its name, the world's phases), `PhysicsSystem.h`'s character comment (a frozen header), `NavigationWorld.h` (`MoveAlongSurface`, `Obstacles`, `Cut`) and `FindPath`'s script signature.
- **Existing cases amended, none weakened:**
  - "PlaySession: step order matches the documented sequence" (`PlaySessionTests.cpp:455`) and "PlaySessionPhase: every phase has its enumerator name" (`:1784`) gain the phase;
  - four more exact phase lists take `NavigationAgents` after `AnimationSystem` in place, since the phase runs in Play and Simulate and is the world's: "PlaySession: Simulate mode skips the script and audio phases" (`PlaySessionTests.cpp:512`, `:528`), "PlaySession: UiInput follows ApplyInput and UiEvents follows StartFlush, and Simulate drops the UI events" (`:686`, `:694`, `:703`), "PlaySession: SpriteAnimation runs before the transform update and the 2D phases after the 3D post-step, in Simulate too" (`PlaySession2DTests.cpp:74`, `:88-110`) and the world phases' list of "PlaySession: a paused world runs none of the world's phases, and its bodies and particles hold until it resumes" (`PlaySessionWorldPauseTests.cpp:196`, `:243`);
  - a seventh, "PlaySession: AnimationSystem runs after the gameplay phases and before the transform update, in Simulate too" (`PlaySessionAnimationTests.cpp:135`), checks that `PreStepTransformUpdate` directly follows `AnimationSystem` (`:153`), in Play and Simulate; it is amended in place, kept, not weakened: `NavigationAgents` follows `AnimationSystem`, and `PreStepTransformUpdate` follows `NavigationAgents`;
  - "ScriptNavigation: FindPath reports each link it crosses with its corner, entity and kind" (`ScriptNavigationTests.cpp:269`, `:293-295`) counts `FindPath`'s values on a path that crosses no link: 2 becomes 4 (decision 3F), kept;
  - "NavigationWorld: a path ends where its corner cap cuts it, as an unreachable goal's does" (`NavigationWorldTests.cpp:378`) checks `Cut`.
- **GPU discipline:** only W62.3's automation filter (the overlay case) uses the GPU; the metric is CPU.
- **Checkpoint commits** run their targeted checks.
- **The landing.** Phase 11's one batch, in its fixed train order (M62, M63, M60, M59, M61; ADR 0060's phase 11 ledger), M62 first, into `landing/phase11` cut from main after phase 11's documents commit, with one merge review; the gate is `CI.py --require-clang-cl` (ADR 0060 decision 7). M62's merge needs no adaptation: it owns `Session/PlaySession.{h,cpp}` for the phase, and M63's, M60's and M61's hunks there follow its own. It runs (the ledger's merge-train step 2):
  - the navigation and character unit cases (`NavigationWorld*`, `NavigationCrowd*`, `NavigationAgents*`, `NavigationDebugDraw*`, `NavigationValidation*`, `ScriptNavigation*`, `NavMeshData*`, `PhysicsSystem:*`, `PhysicsBindings:*`, `PlaySession:*`, `PlaySessionPhase:*`; the crowd's digest in Debug and Release);
  - the scene, bindings and navmesh fuzz cases at Debug scale, and `DocExamples*` (the recipe's lines and game-debugging's "fits inline" case);
  - `test_navigation.py` and `test_physics.py`;
  - `Scaffold.py` and `--check` (`Navigation.replay` and `NavigationLinks.replay` byte-identical under the pool sized to the mesh), and the determinism suite (`NavigationCrowd.replay` new).

  Each lander regenerates the references and FeatureTest on its merged tree; the last lander's duties (`EngineVersionString` 0.12.0, FeatureTest's regeneration at 0.12.0, the six editor-UI images and the final pipeline totals' comment) are M61's.

### 8. Reservation needs

Today's values are read at `e0d7bde1`. "+" counts M62's own, on its branch. ADR 0060's "Phase 11 reservation ledger" is the rule: it gives the merged totals and places M62's entries first in the train order, before M63's, M60's, M59's and M61's.

| Allocation | Today (`e0d7bde1`) | M62 |
|---|---|---|
| ADR | 0079, phase 11's setup, the last record | 0083 |
| Components, categories | 85 in 20 (`BuiltinComponentsTests.cpp:57`, `:973-975`); Navigation holds `Navigation`, `NavModifier`, `NavLink` (`BuiltinComponents.h:162`) | +2 after `NavLink`, mid-list, no category: `NavAgent`, `NavObstacle` (`NavigationRegistration.cpp` after `:155-170`; the expected list after `BuiltinComponentsTests.cpp:948`): 87 on its branch and at its merge (the first lander), **93 in 22 categories after phase 11** (M60's one, M59's three and category `Decals`, M61's two and category `Weather` after). `COMPONENT_ORDER` (`MakeValidationFixtures.py:98`): both after `"NavLink"`; `COMPONENT_VERSIONS` (`:105`) unchanged |
| Registry enums | — | `NavAgentMove` {Engine, Character, Report}, `NavObstacleShape` {Cylinder, Box}, the first of phase 11's ten; every value in FeatureTest (gate 1b) |
| Validation codes | 97, the last `TERRAIN_SURFACE_UNUSED` (`ProjectValidator.cpp:301`, `:697-700`, `:716`; `ProjectValidatorTests.cpp:1404-1410`, `:1508`); 106 fixture directories | +1 (Warning): `NAV_AGENT_INVALID`, the first of phase 11's four codes; its array `NavAgentDiagnosticCodes` (1) first of the four `.size()` terms in the count line and the order chain; checked inside `CheckNavigation`, no `CheckScene` call; its fixture block the first after `MakeValidationFixtures.py:1266-1272`'s: 98 on its branch, 107 directories; **101 after phase 11** (the last `PARTICLE_SUBEMITTER_INVALID`), **110 directories** |
| Settings sections | 13 (`Project/ProjectSettings.h:298-315`) | none |
| Script namespaces, functions, aliases | 22 declarations (`Resources/Scripting/Engine.d.luau`); `Navigation` 5 functions (`:2694-2705`; `Bindings/Navigation.cpp:291-314`) and 4 aliases (`:279-290`) | none new; `FindPath`'s fourth value; the `NavigationQueryOptions` alias gains `AroundObstacles`; `Navigation` 5 functions after phase 11 (23 namespaces, M60's `Photos`) |
| Proxy types and methods | one type per script-visible component; `CharacterController` 10 methods (`Components.cpp:573-608`) | +2 types (`NavAgent`, `NavObstacle`) with their `Entity` shortcuts, the first of phase 11's eight; no method; three descriptions reworded |
| `IScriptHost`, `IScriptTestHost`, callbacks, `PerformanceStats` | `RequestSubScene` last (`ScriptHost.h:265`); 30 callbacks (`Asset/ScriptData.cpp:65-77`); 42 members (`ScriptPerformanceStats.h:94`) | none (after phase 11 `IScriptHost` +12, M63's eight then M60's four; callbacks 30 and `PerformanceStats` 42 unchanged) |
| `RegisterBindings.cpp` | `RegisterSubScenes` last (`:69`) | none (M60's `RegisterPhotos`, then M59's `RegisterDecals`) |
| Methods, MCP tools | 129 (`Docs/Architecture.md:2015`), 87 (`Tools/MCP/catalog.json`) | none (129 and 87 after phase 11) |
| Stats | `stats.get` 23 top-level and 54 view fields (`Automation/Methods/StatsMethods.h:44-171`); `RenderStats`; the Stats panel | none (25 top-level and 61 view fields after phase 11, M60's, M59's and M61's) |
| `PlaySessionPhase` | 31 (`PlaySession.h:79-153`) | +1: `NavigationAgents` after `AnimationSystem` (`:118`), before `PreStepTransformUpdate` (`:122`); 32 on its branch and **32 after phase 11** (the phase's only new phase); seven phase-list cases amended in place (decision 7) |
| State-hash blocks | scene, tick, Random, id draws, physics, native, physics2d, ui, save data, world pause, locale (`PlaySession.cpp:2490-2540`) | none: agents' state is scene data (no new block after phase 11) |
| Passes, rows, pipelines, programs | 40, 53, 99, 37 (`RenderPassDeclaration.h:203-339`; `RenderPassDeclarationTests.cpp:132`, `:380`; `Shaders.json`) | none (**44, 57, 108, 40 after phase 11**: M60's, M59's and M61's) |
| `ViewConstants`, `DrawConstants`, draw flags, `InstanceRecord`, the forward layout | 512, 16 bytes; 1 to 32; 208 bytes | none |
| Goldens | 70 (`Tests/Golden/nvidia-62x/`) | none (**75 after phase 11**) |
| Perf | 21 budgets (`Scripts/Lib/perf.py:92-97`); 31 metrics (ADR 0060's merged totals, `0060:1224`; the count UNVERIFIED in code); 12 parts (`Scripts/Perf.py:258-259`) | `navigation/Crowd200/tickMs` (3.0, UNVERIFIED) in `navigation`, no new part, its budget the first of phase 11's in `BUDGETS`: 22 budgets, 32 metrics, 12 parts on its branch and at its merge; **28 budgets, 38 metrics and 15 parts after phase 11**; `test_perf.py` cases |
| Fuzz targets | 54 (`Tests/Data/Fuzz/Targets.json:5-58`), the bound 56 | none; seeds and families (decision 6); **55 after phase 11** (M63's `InputBindingsFile`) |
| FeatureTest | 141 scaffolds, the highest IdSeed 5503 (`Scaffold/Scaffolds.json:800`), then `Suites.jsonl` 1515 and `Replays.jsonl` 1516 (`:847`, `:852`); 140 suites; 39 replays; 135 scenes; no seed in 5900-5999 | +2 scaffolds in M62's block 5900-5999 (the ledger's, by milestone number), listed first of phase 11's: `NavigationCrowd.jsonl` 5901, `NavigationCrowdReplay.jsonl` 5902; +1 suite and +1 recording suite; +1 replay; +1 scene; `Api/CharacterController.test.luau` extended through `Scaffold/Scripting.jsonl`: 143 scaffolds (the highest IdSeed 5902), 142 suites, 40 replays and 136 scenes on its branch; **152 scaffolds (the highest IdSeed 6002, M63's), 148 suites, 42 replays and 145 scenes after phase 11** |
| Fixture generators | 12 | none new; `MakeValidationFixtures.py`'s block (12 after phase 11) |
| Formats, `AssetType`, `EngineVersionString` | as phase 10 left them; 0.11.0 (`Core/BuildId.h:43`) | none (**0.12.0** is M61's, the last lander's) |
| Modules, premake, vendored | Navigation: Core, Asset (`ModuleRules.json:403-416`) | none: new files in existing modules |

**Contended files and M62's regions** (line numbers at `e0d7bde1`; the ledger's "Contended files" is the rule):
- **`Session/PlaySession.{h,cpp}`** (ADR 0060 decision 8's fifth hottest file): **M62 owns them for the phase**, the first of their phase 11 landers; the later landers keep its hunks and append after them:
  - M62's `.h`: the enum, `NavigationAgents` after `AnimationSystem` (`:118-121`), and the world phases' comment (`:72-78`);
  - M62's `.cpp`: the name table (after `:1787`), the fixed step's world block after `state.Animation->Step(worldStep)` (`:2186`, inside `:2175-2187`) and the world pause's comment (`:2103-2107`);
  - no `State` member, specification or host member of M62's;
  - after it, disjoint: M63's AudioUpdate comment, `IPlaySessionHost` members, specification members and `State` overrides, rumble update, world pause, `SetPaused` and destructor hunks; M60's host member, specification member, album, overrides and photo serve after M63's; M59's and M61's sentences in the Particles phase's comment (`.h:147-151`, text only); M61's `ParticleSystem` construction (`.cpp:2019`).
- **Shared, append-only:**
  - `BuiltinComponents.{h,cpp}` and `BuiltinComponentsTests.cpp` (`:57`, the list after `:948`, the count comment `:41-56`): M62 first (87), M60, M59 and M61 after;
  - `ProjectValidator.cpp` (both tables), `ProjectValidatorTests.cpp` (the count and order lines), `MakeValidationFixtures.py` (`COMPONENT_ORDER`, the block), `Tests/Data/Validation/` and the `validation-codes` page: M62's code and block first;
  - `Tests/Data/Scenes/AllComponents.scene`, `ScriptProxyTests.cpp` and `ScriptBindingFuzzTests.cpp`: M62 first, each in its component's or family's place;
  - `Scripts/Perf.py` (the `navigation` part after `navigation_bake`, `:1628-1645`; constants `:234-257`), `Scripts/Lib/perf.py` (`BUDGETS` and its comment) and `test_perf.py`: M62 first, then M60's `photo`, M59's `decals` and M61's `weather`;
  - FeatureTest's `Scaffolds.json` and `Suites.jsonl`: M62's entries first of phase 11's;
  - game-debugging `SKILL.md` (one line each, in train order, M62's first); luau-gameplay `characters-and-input.md` (M62's two recipe lines, `:156-157`, text only, so the recipe's three code copies are untouched; M63's "Rumble" section after);
  - Architecture, the Roadmap, the Backlog and the skills, merged by hand; the generated references, regenerated.
- **M62's alone in phase 11:**
  - the Navigation module: `NavigationWorld.{h,cpp}` and `NavigationCrowd.{h,cpp}` (new);
  - `Session/NavigationAgents.{h,cpp}` (new); `Scene/Components/NavAgentComponent.h` and `NavObstacleComponent.h` (new); `Registration/NavigationRegistration.cpp`;
  - `Scene/NavigationValidation.{h,cpp}` and `NavigationDebugDraw.{h,cpp}`; `Scripting/Bindings/Navigation.cpp`;
  - `Scene/PhysicsSystemCharacters.cpp` (`:23-37`, `:78-84`), `PhysicsSystem.h`'s comment (`:704-713`) and `Bindings/Components.cpp`'s three descriptions (`:574`, `:581-582`);
  - `NavMeshDataTests.cpp`'s fuzz case; FeatureTest's `Scaffold/Scripting.jsonl` (its `Api/CharacterController.test.luau`);
  - luau-gameplay `navigation.md`, game-building `navigation.md`, `Tests/Automation/test_navigation.py`, `Tests/Source/Support/NavigationTestScene.*`, and their tests.
- **Not touched:** `ScriptHost.h`, `RegisterBindings.cpp`, `RegisterMethods.cpp`, `ModuleRules.json`, the premake files, `Dependencies.lua`, `NavMeshData`, `NavigationBakeInput`, the renderer, the shaders and `Targets.json`.

## Acceptance

The Roadmap's M62 acceptance, each a named test or check:
- "NavigationCrowd: two agents head-on pass each other without overlapping"
- "NavigationCrowd: an agent's velocity does not depend on the order the agents are given in"
- "NavigationCrowd: of two neighbours the lower priority takes the whole avoidance, and equals share it"
- "NavigationCrowd: an agent without Avoidance walks its desired velocity and its neighbours take the whole avoidance"
- "NavigationCrowd: an agent avoids a moving cylinder obstacle and stays out of a box obstacle"
- "NavigationCrowd: coincident agents and an infeasible program take their defined fallbacks"
- "NavigationCrowd: the velocity change is clamped to MaxAcceleration and the speed to MaxSpeed"
- "NavigationCrowd: sixty agents scattering from a moving obstacle never come closer than the sum of their radii, and their state after 600 ticks matches its pinned digest" (both unit runs)
- "NavigationWorld: MoveAlongSurface slides along a wall and stands on the detail surface"
- "NavigationWorld: MoveAlongSurface never enters a polygon below MinY"
- "NavigationWorld: a path with AroundObstacles goes round a box obstacle it would cross, on its walkable side"
- "NavigationWorld: a detour whose corners are not walkable leaves the path as it was"
- "NavigationWorld: a gridded mesh's path across more polygons than 8,192 reaches its goal"
- "NavigationWorld: a path the 8,192-node pool completes is the same under the pool sized to the mesh"
- "NavigationWorld: a path cut by a cap reports the cut, and an unreachable goal does not"
- "NavigationWorld: a version 1 mesh answers every query as engine 0.9.0 does" (kept, its digest unchanged)
- "PlaySession: NavigationAgents runs after AnimationSystem and before the transform update, in Simulate too, and not while the world is paused"
- "NavigationAgents: an Engine agent moves along the mesh at its avoidance velocity and writes its Velocity"
- "NavigationAgents: a Character agent's velocity reaches its CharacterController's update, and a deck it stands on still carries it"
- "NavigationAgents: a Report agent writes its Velocity and never moves"
- "NavigationAgents: a Character agent whose CharacterController the seating recipe removed sits out"
- "NavigationAgents: a scene without a NavAgent visits no entity in the phase and hashes as before"
- "NavigationAgents: a goat agent walks round a parked box obstacle to its goal behind it"
- "PhysicsSystem: a CharacterController added this tick answers as a character in the air until its character exists, and its first update takes the tick's move" (fails on `e0d7bde1`)
- "PhysicsBindings: a CharacterController added in OnFixedUpdate reads IsGrounded false and takes Move in the same callback instead of raising" (fails on `e0d7bde1`)
- "ScriptNavigation: FindPath takes AroundObstacles and returns whether a cap cut it, and the other queries refuse AroundObstacles"
- "ProjectValidator: NAV_AGENT_INVALID reports a misconfigured agent, and an island's agents against the worlds that name it"
- "NavigationDebugDraw: the navigation view draws each agent and obstacle after the links and before the polygon edges"
- "PlaySession: step order matches the documented sequence" and "PlaySessionPhase: every phase has its enumerator name" (amended with the phase)
- "PlaySession: Simulate mode skips the script and audio phases", "PlaySession: UiInput follows ApplyInput and UiEvents follows StartFlush, and Simulate drops the UI events", "PlaySession: SpriteAnimation runs before the transform update and the 2D phases after the 3D post-step, in Simulate too" and "PlaySession: a paused world runs none of the world's phases, and its bodies and particles hold until it resumes" (their phase lists amended in place with `NavigationAgents` after `AnimationSystem`)
- "PlaySession: AnimationSystem runs after the gameplay phases and before the transform update, in Simulate too" (amended in place: `NavigationAgents` follows `AnimationSystem`, and `PreStepTransformUpdate` follows `NavigationAgents`)
- "ScriptNavigation: FindPath reports each link it crosses with its corner, entity and kind" (amended in place: a path that crosses no link returns four values, so its count is 4, not 2)
- "NavigationWorld: a path ends where its corner cap cuts it, as an unreachable goal's does" (amended in place: it checks `Cut`)
- "SceneSerializer: 10,000 seeded mutations of a scene file never crash", "Bindings: 10,000 seeded play-session calls reject invalid inputs before physics" and "NavMeshData: 10,000 seeded mutations of a payload never crash" (their seeds and families)
- `test_navigation.py` passes; the `NavigationCrowd` suite and `Api/CharacterController.test.luau` pass in the editor, Release and Dist; `NavigationCrowd.replay` verifies at one hash in Debug, Release and Dist and fails without its input.
- Perf.py's `navigation/Crowd200/tickMs` within 3.0 ms (warning-only).
- Every golden byte-identical (70).

**S14's "How the game will check it"** (part 2; the links are M51's):
- **A goat paths from one end of Ridgeback to the other, leaping two ledges by links.** M51's `NavigationLinks` suite and replay; "NavigationWorld: a gridded mesh's path across more polygons than 8,192 reaches its goal" and "... a path cut by a cap reports the cut ...": the goats' banded mesh (25,647 polygons) fits a pool sized to it.
- **Sixty crabs scatter from the cartographer without overlapping.** "NavigationCrowd: sixty agents scattering from a moving obstacle never come closer than the sum of their radii ...", the `NavigationCrowd` suite's sixty crabs, and its replay.
- **A goat walks round the parked buggy.** "NavigationWorld: a path with AroundObstacles goes round a box obstacle ...", "NavigationAgents: a goat agent walks round a parked box obstacle ...", the suite's goat and the replay.
- **Their replays verify in every configuration.** `NavigationCrowd.replay` in Debug, Release and Dist, failing without its input; the crowd digest in both unit runs; the determinism suite.

**S13's two findings:** "PhysicsSystem: a CharacterController added this tick answers as a character in the air ...", "PhysicsBindings: a CharacterController added in OnFixedUpdate reads IsGrounded false ...", `Api/CharacterController.test.luau` in every mode, and the recipe's two lines (`DocExamples`).

## Risks

- **ORCA's degenerate cases.** Coincident agents, a zero w and an infeasible program each take a defined path (decision 3B), pinned by their case, the digest and the bindings fuzz family. Half a session is at risk in W62.1, with the separation against walls.
- **Determinism across configurations.** The solver is float arithmetic with `sqrt` under the precise model without contraction (Architecture §2.2), with no transcendental: the digest in Debug and Release, the replay in Dist.
- **Cost at density.** O(n·k) with k = 10, a grid rebuilt each tick, one surface move per Engine agent. The live guard keeps scenes without agents free, and `navigation/Crowd200/tickMs` measures 200 agents.
- **The pool's memory.** Up to about 2.6 MB per gridded agent type, about 10.5 MB for four.
- **The detour.** `AroundObstacles` adjusts the straight path, not the A* search, so it may take a longer way than the mesh offers elsewhere; a vehicle closing the only way leaves the path across it (no carving).
- **The controller fix's reach.** Queries answer where they raised. A controller the physics refuses answers as in the air for good (§6); validation already reports why it is refused.
- **The contended phase list.** M62 lands first and owns `Session/PlaySession.{h,cpp}` for the phase (ADR 0060's phase 11 ledger): M63's, M60's and M61's hunks there are disjoint from its own and follow them, and the 32nd phase with its seven amended phase-list cases is on the tree before their session cases run.
- **The ASan run** gains about 35 unit cases in the sharded run.
- **Skerries' replays:** a goat search that ran out now goes on, which may move a replay; the session re-records it in its own session.

## The W62.1 record

W62.1, the agents, on `milestone/m62` over main `694b3f5f` (phase 11's plans landed on engine 0.11.0 with ADR 0079's setup).

- **The components** (decision 3A) as decided, after `NavLink` (`BuiltinComponents.h`; `NavigationRegistration.cpp`, whose
  file comment names them the category's script-visible, run-time components): 87 components in 20 categories.
  - `NavAgentComponent` (`Scene/Components/NavAgentComponent.h`): `std::string AgentType{}`; `float Radius = 0` ([0,
    `MaxNavAgentRadius`] = [0, 10], m); `float MaxSpeed = 3.5` ([0, `MaxNavAgentSpeed`] = [0, 100], m/s); `float
    MaxAcceleration = 20` ([`MinNavAgentAcceleration`, `MaxNavAgentAcceleration`] = [0.1, 1,000], m/s^2); `glm::vec3
    DesiredVelocity{0}` and `glm::vec3 Velocity{0}` (each component in [-`MaxCharacterSpeed`, `MaxCharacterSpeed`], m/s;
    `Velocity` `ReadOnly`); `bool Avoidance = true`; `int32_t Priority = 50` ([0, `MaxNavAgentPriority`] = [0, 100]);
    `NavAgentMove Move = Engine`; `float MinY = NavAgentNoMinY` (-1e9, the range [-1e9, 1e9], m). `AgentType` is checked by
    `.Validate` (at most `MaxNavAgentNameLength`, 64 bytes; `.Generate` clears a longer one).
  - `NavObstacleComponent` (`Scene/Components/NavObstacleComponent.h`): `NavObstacleShape Shape = Cylinder`; `float Radius
    = 0.5` ([0.05, 100], m); `float Height = 2` ([0.01, 1,000], m); `glm::vec3 HalfExtents{0.5}` (each in [0.01, 1,000],
    m).
  - The registry enums `NavAgentMove` {Engine, Character, Report} and `NavObstacleShape` {Cylinder, Box}, registered
    before the components.
  - **Exact where 3A left a choice:** an agent's height is its agent type's whenever the type resolves (so a crab of an
    explicit `Radius` still spans its type's height), else `DefaultNavAgentHeight`; its radius is `Radius` when above 0,
    else the type's, else `DefaultNavAgentRadius`. `Velocity` takes `DesiredVelocity`'s range, and the phase clamps each
    component it writes into it.
- **The footprint of an obstacle** (`Scene/NavigationObstacles.{h,cpp}`, new; an addition to the files decision 8 lists,
  in an existing module, no rule): `NavObstacleFootprint` (the entity, the shape, the world centre, the vertical span, a
  cylinder's radius, a box's yaw axes and scaled half extents), `GetNavObstacleFootprint` and `CollectNavObstacles` (the
  NavObstacles of effectively enabled entities without a `NavAgent`, in canonical order, a non-finite footprint or a zero
  world scale left out; it returns the holders visited). Scene does not include Navigation, so the crowd, `FindPath`'s
  detour (W62.2) and the navigation view (W62.2) each read the footprint there and make their own value; the box's yaw
  axes are NavModifier's (`NavigationBakeInput.cpp`'s `MakeModifier`).
- **The solver** (decision 3B; `Navigation/NavigationCrowd.{h,cpp}`, new), the value types frozen at this checkpoint:
  `NavigationObstacleShape` {Cylinder, Box} and `NavigationObstacle` {Shape, Center (XZ), MinY, MaxY, Radius, AxisX,
  AxisZ, HalfExtents} in `NavigationWorld.h` (FindPath's `Obstacles` in W62.2 takes the same type);
  `NavigationCrowdAgent` {Entity, Position (XZ), BaseY, Height, Radius, Velocity, DesiredVelocity, MaxSpeed,
  MaxAcceleration, Priority, Avoidance, Moves}, `NavigationCrowdObstacle` {Entity, Shape, Velocity},
  `NavigationCrowdResult` {Velocity, Candidate} and `SolveNavigationCrowd(agents, obstacles, deltaTime, results)`; the
  constants of 3B in `NavigationCrowd.h`.
  - Neighbours through a grid of (cell z, cell x, index) entries sorted once, each cell a range; the cell is the largest
    reach (`GetReach` with the largest radius), so every neighbour lies in the 3 x 3 cells. A box counts when the agent's
    distance to its outline is below `MaxSpeed` x `NavAgentTimeHorizon` plus its radius (at most 30 m); its lines are
    ordered by the box's UUID. The program, its infeasible branch (the least violation of the worst line, the boxes'
    lines held) and the fallbacks as 3B; the X rule's line, when a pair is coincident or w is zero, makes up w's part
    along the axis to r / dt.
  - **Departure: overlapping agents share equally.** Two agents that already overlap take half the avoidance each
    whatever their priorities (all of it against one without `Avoidance` or one that does not move), and the separation
    pushes each pair half its overlap each whatever their priorities. Decision 3B split both by priority. Reason, measured
    on the digest case's sixty agents with priorities 40, 50 and 60 mixed: with priority shares two agents of higher
    priority, which ignore a lower one, pressed it between them, its pushes cancelled, and pairs overlapped by up to
    0.149 m for 114 ticks (0.086 m at an unlimited acceleration); with equal shares in the overlapping case and the
    separation, 1.1 mm for one tick (2.8 mm, seven ticks, unlimited). Equal priorities, the crabs of a beach, never came
    within 1 micrometre of overlapping either way. Priority still decides the avoidance of agents apart, as 3B says.
    The residual millimetres of unequal priorities are an accepted limit, in Backlog §6's crowd row, which W62.1 adds with decision 1's accepted limits of the crowd and the refused controller's (W62.3 adds the pool's and the detour's).
- **`NavigationWorld::MoveAlongSurface(agent, from, to, options)`** (3C): `FindNearest` under the options' `MinY` (the
  start's polygon within `NavigationEndpointSearchDistance`), Detour's `moveAlongSurface` with the agent type's filter
  and a visited buffer of 65 (one more than Detour's tiny node pool, so it is never reported too small), then
  `getPolyHeight` on the last visited polygon, or that polygon's closest point when the end lies on its boundary;
  nullopt without a start polygon; the start's point when Detour fails.
- **The phase** (3C): `PlaySessionPhase::NavigationAgents` (4d) after `AnimationSystem`, inside the world block after
  `state.Animation->Step(worldStep)`, with a `PlaySession::NavigationAgents` profile zone; the name table and the world
  phases' comments (`PlaySession.h:72-78`, `PlaySession.cpp`'s world pause) take it. Its pass is
  `StepNavigationAgents(scene, navigation, physics, deltaTime)` (`Session/NavigationAgents.{h,cpp}`), stateless (no
  `State` member). Exact:
  - the live guard is the `NavAgent` view's emptiness (nothing visited); then the holders are collected and counted, and
    an agent is read when its entity is valid and not `HierarchyDisabledTag`'s; with none such the pass returns before
    the obstacles;
  - an agent **sits out** (no move, no neighbour, `Velocity` zero) when it is a `Character` agent without a
    `CharacterController` or its world position is not finite or beyond `MaxNavigationCoordinate`;
  - an `Engine` agent whose agent type the navigation lacks (or without a navigation) is solved as not moving
    (`Moves` false) and stands; one whose `MoveAlongSurface` finds no start polygon stands; both write `Velocity` zero;
  - `MinY` reaches the query only above `NavAgentNoMinY`; a position whose bits do not change is not written;
    `Velocity` is written only when its bits change; a `Character` agent whose `MoveCharacter` the physics refuses stands
    (`Velocity` zero).
  - `Time.PauseWorld`'s description names the crowd among what the world pause holds.
- **S13's controller added this tick** (3D): `PhysicsSystem::State::AwaitsCharacter(entity)` (present, holding a
  `CharacterController`, no character in `Characters`); `GetCharacterState` returns the default `PhysicsCharacterState`
  for it and `MoveCharacter` stores the move, as decided; `PhysicsSystem.h`'s two comments, the three binding
  descriptions (`Move`, `IsGrounded`, `GetGroundNormal`), Architecture §9.6 and the recipe's two lines
  (`characters-and-input.md`, step 2's seated path and the crowd's seated agent, step 3's first update).
- **`NAV_AGENT_INVALID`** (3G), the 98th code, after `TERRAIN_SURFACE_UNUSED` in both tables, `NavAgentDiagnosticCodes`
  (1) after `NavLinkDiagnosticCodes`: `FindNavigationSceneIssues` now reads the agents whether or not the scene holds a
  `Navigation` (the mesh's and the links' checks moved, unchanged, into `AppendNavigationMeshIssues`) and appends one
  finding an agent after the links' codes, its causes and fields as 3G (an obstacle on the agent's entity: component
  `NavObstacle`, no field). An island's check is the new parameter `NavAgentWorldCheck` (need, agent type) -> how the
  worlds lack it, which `CheckNavigation` builds from `FindLackingWorlds` over the worlds' new
  `IslandWorld::NavAgentTypes` (the agent types of the Navigation their bake reads, `FindNavAgentTypes`). The fixture (a
  `Character` agent without a controller), the `validation-codes` row and §13.7's sentence.
- **Tests** (unit, Debug): the Acceptance's eight `NavigationCrowd` cases (`Tests/Source/Engine/Navigation/
  NavigationCrowdTests.cpp`; the priority case also proves the departure), the two `MoveAlongSurface` cases
  (`NavigationWorldSurfaceTests.cpp`, beside `NavigationWorldTests.cpp`), the six `NavigationAgents` and phase cases
  (`Tests/Source/Engine/Session/NavigationAgentsTests.cpp`; the live guard reuses the scene and the hashes pinned before
  M62 by "PlaySession: a scene without the animation components gains no pose and hashes as at the contract"), the two
  S13 regression cases (`PhysicsSystemCharactersTests.cpp`, `Bindings/PhysicsTests.cpp`), and the validation case
  (`ProjectValidatorSubSceneTests.cpp`, beside the island helpers). Amended in place, none weakened: the seven phase-list
  cases of decision 7 and `BuiltinComponentsTests.cpp`'s count and list; `ProjectValidatorTests.cpp`'s count and order
  lines.
- **Left for W62.2 and W62.3:** the goat round the parked box ("NavigationAgents: a goat agent walks round a parked box
  obstacle to its goal behind it") needs W62.2's `AroundObstacles`; the seeds and fuzz families are W62.2's; FeatureTest's
  coverage of the two components (gates 1, 1b, 2 and 4 red for them until W62.3's scaffolds) and the generated
  references' component pages are regenerated here.

### The W62.1 review's fixes

The lead's review (`bin/Reviews/P11/M62-W1-review.md`): changes requested, 0 blocker, 0 major, 6 minor, 5 nits; the four
departures accepted. Every finding is fixed in W62.2's commit, after main's merge (the ledger's amendments through
`009ab3ac`):
1. **minor, scene data at two asserts:** the Engine move clamps its separated candidate's x and z into
   [-`MaxNavigationCoordinate`, `MaxNavigationCoordinate`] before `MoveAlongSurface`, and checks the moved position with
   `ScriptProxy::ValidateWorldPosition(parent, moved)` before `SetWorldPosition`: one the parents cannot hold is not
   written, and the agent stands with `Velocity` zero. Regression case "NavigationAgents: an agent whose move its
   coordinates or its parents cannot hold stands" (an agent at x = 1e9 pushed +X by a `Radius` 100 cylinder 50 m behind
   it; an agent under four parents scaled 0.0001), which fails without each guard: without the clamp `MoveAlongSurface`'s assert fires (`w622-unit-without-guards.log`), and with the clamp but without the parent check `SetWorldPosition`'s does (`w622-unit-without-guard-b.log`), both in `bin/Reviews/P11/scratch/M62-builder/`.
2. **minor, obstacles untested:** `Tests/Source/Engine/Scene/NavigationObstaclesTests.cpp`: "NavigationObstacles: a box
   takes its world yaw's axes, its world scale and its span, and a cylinder its own size" (a parent yawed 90 degrees and
   scaled (2, 1, 3); the X-up fallback) and "... the crowd reads the obstacles of enabled entities without a NavAgent, in
   canonical order, and counts every holder"; and "NavigationAgents: a cylinder obstacle is avoided at its body's velocity"
   (a Kinematic post driven toward a standing crab, and standing).
3. **minor, untested paths:** "NavigationAgents: an Engine agent of an unknown agent type or off the mesh stands",
   "NavigationAgents: an Engine agent never walks below its MinY" (the tide's beach baked and published),
   "NavigationAgents: an agent spans its agent type's height, so agents above it ignore it" (two Report agents 1.9 m and
   1.7 m apart in height under "Grid"'s 1.8 m) and "NavigationCrowd: agents and obstacles whose vertical spans do not
   overlap ignore each other" (agents, a cylinder and a box, in the avoidance and the separation).
4. **minor, the priority case:** both agents' `MaxAcceleration` is 1,000, and the lower agent's deviation equals the sum of
   the two equal shares (within 0.1 %).
5. **minor, `SCENE_STATIC_MOVES`:** `FindMovingComponent` lists a `NavAgent` whose `Move` is `Engine` after `VehicleWheel`
   (Component `NavAgent`, Field `Move`), with `StaticScenery.h`'s two lists, `ProjectValidator.cpp`'s description, the
   `validation-codes` row and §13.7's sentence (the ledger's `009ab3ac`); case "StaticScenery: an Engine NavAgent in a
   static subtree moves every tick, and a Report one does not" (`Tests/Source/Engine/Scene/StaticSceneryTests.cpp`, new).
   No fixture changes.
6. **minor, departure 1 where users read it:** `Priority`'s description, `NavAgentComponent.h` and Architecture §5.3's
   `NavAgent` row say that two agents that already overlap share the avoidance and their separation equally.
7. **nit:** `GetShare`'s comment covers agents apart only.
8. **nit:** `SolveNavigationCrowd`'s comment no longer claims distinctness is asserted.
9. **nit:** `AgentType`'s description names its 64 bytes.
10. **nit:** the feature suite's red gates at W62.1 were 1, 1b, 2 and 4 (gate 7 is a unit case, green), not "1, 1b, 2, 4
    and 7" as the record and the commit said; they stay red until W62.3.
11. **nit:** W62.1's filtered run of its cases failed 1 of 606 ("PlaySession: step order matches the documented
    sequence", its 21/22 split, the self-review's third finding) and was not rerun alone; its green evidence is the
    unfiltered run on the fixed build (`w621-unit-full.log`, 6025 of 6025). Every run a trailer names has its log.

## The W62.2 record

W62.2, paths, scripts and the view, on W62.1's checkpoint.

- **`FindPath`'s options and result** (decision 3E): `NavigationQueryOptions::Obstacles` (`std::span<const
  NavigationObstacle>`, every value finite, asserted with `MinY`), `NavigationPath::Cut` and the constants
  `MaxNavigationPoolNodes` (65,535) and `MaxNavigationObstacleDetours` (16) in `NavigationWorld.h`.
  - **The cut:** `Cut = !Complete && (searchCut || cornersCut)`, `searchCut` Detour's `DT_OUT_OF_NODES` or
    `DT_BUFFER_TOO_SMALL` on a corridor that does not end at the goal, `cornersCut` Detour finding more corners than the
    cap keeps (its buffer is one longer than the cap). So a complete path is never cut, even when the pool ran out on the
    way, and an unreachable goal is not. A version 1 mesh computes it alike; its `Complete` is unchanged.
  - **The pool sized to the mesh:** `CountSearchNodes` counts every polygon of every tile (off-mesh connections
    included) plus each distinct (polygon, side / 2) a border link enters it across with a nonzero state (Detour's
    `findPath` node state, `crossSide`), clamped to [`MaxNavigationQueryNodes`, `MaxNavigationPoolNodes`]. **Exact where 3E
    left it:** the floor of 8,192, so every mesh whose count is below it (FeatureTest's) keeps exactly today's pool.
    A version 1 agent type keeps 8,192. Memory: Detour's pool, its hash (a power of two of a quarter of the nodes) and the
    open list, about 40 bytes a node.
  - **The detour** (`NavigationWorld::DetourObstacles`, a private member, after the straight path, only with obstacles):
    the obstacles in their order, each over the path's segments in order (a link crossing's segment skipped), an
    obstacle's vertical span tested against the segment's heights up to the agent type's height above the higher end;
    the grown outline counter-clockwise (a box's corners at its half extents plus the radius; a cylinder's octagon at
    (radius + the agent's) / cos 22.5 degrees, a literal constant); the crossing by Cyrus-Beck, strictly between the
    segment's ends (a graze below 1e-4 of the segment takes no detour; an end inside the grown outline: the W62.2 review's
    fixes, item 1); the two ways round (forward
    from the entering edge's end, backward from its start), the shorter in XZ first; each corner lifted by
    `FindClosestPoint` within `NavigationEndpointSearchDistance` at the segment's height where the corner projects onto
    it, and refused when the lifted point lies more than `NavigationDetourCornerTolerance` (1 cm) from the corner in XZ
    (off the mesh, or under the options' `MinY`); each new segment `Raycast` clear; a way that would pass the corner cap
    is skipped. The inserted corners shift the crossings after them; a later obstacle's detour may cross an earlier one's
    outline again (each obstacle is tried once, in order: an accepted limit of the Backlog's row).
- **The binding** (3F): `CheckNavigationOptions(call, index, bool* aroundObstacles)`: FindPath passes the out-parameter,
  the other queries refuse the key whatever its value ("options.AroundObstacles is Navigation.FindPath's only"); a
  non-boolean raises. `FindPath` gathers `CollectNavObstacles` of the host's scene into `NavigationObstacle`s and always
  pushes four values. The alias and the description as 3F.
- **The navigation view** (3H): `NavigationDebugCircleSegments` (16), `NavigationDebugAgentColor` (green) and
  `NavigationDebugObstacleColor` (red); the unit circle's points from four literal cosines (no trigonometry). An agent's
  radius: its `Radius`, else its agent type's in the mesh by name (the first agent type's for an empty or unknown name),
  else `NavAgentFallbackRadius` (0.5 m, `NavAgentComponent.h`; Scene does not include the crowd's
  `DefaultNavAgentRadius`, and `Session/NavigationAgents.cpp` asserts they agree). Every effectively enabled
  `NavObstacle` is drawn, one on an agent's entity included (the view shows what is authored).
- **Seeds and families** (decision 6): `AllComponents.scene` holds a `Report` crab with every `NavAgent` field off its
  default and a turned `Box` obstacle; the bindings fuzz case's families: `FindPath`'s options (five refused, three
  accepted), `ClosestPoint` refusing `AroundObstacles`, `NavAgent.MaxSpeed` and `DesiredVelocity`, `NavObstacle.Radius`,
  `Velocity` read only, and `Move` on a controller added in the call (then removed); the navmesh fuzz case runs
  `MoveAlongSurface` with and without `MinY` and `FindPath` round a cylinder and a box on every accepted payload.
- **Tests:** "NavigationWorld: a path with AroundObstacles ...", "... a detour whose corners are not walkable ...",
  "... a gridded mesh's path across more polygons than 8,192 ...", "... a path the 8,192-node pool completes is the same
  ..." (its digest, `0x6976eb88031993f6`, recorded on this wave's code with the 8,192-node pool, before `CountSearchNodes`; that run also proved the pool's cases: under 8,192 nodes the walled grid's long path was neither complete nor uncut and its walled-in goal read as cut, `bin/Reviews/P11/scratch/M62-builder/w622-unit-8192pool.log`), "... a path cut by a cap reports
  the cut ..." (`NavigationWorldSurfaceTests.cpp`, on `Test::MakeWalledGridMesh`, a 180 x 180 grid of one-cell squares
  with walls a predicate names, new in `Support/NavigationTestScene.*`); "NavigationAgents: a goat agent walks round a
  parked box obstacle ..."; "ScriptNavigation: FindPath takes AroundObstacles ..." (a serpentine of walls whose
  corridor passes 4,096 polygons gives a cut path); "NavigationDebugDraw: the navigation view draws each agent and
  obstacle ...". Amended in place: "ScriptNavigation: FindPath reports each link it crosses ..." (4 values) and
  "NavigationWorld: a path ends where its corner cap cuts it ..." (`Cut`), and "NavigationWorld: an unreachable goal
  gives the partial path ..." checks that it is not cut.

### The W62.2 review's fixes

The lead's review (`bin/Reviews/P11/M62-W2-review.md`): changes requested, 0 blocker, 1 major, 4 minor, 3 nits; the five
departures accepted. Every finding is fixed in one pass, in the commit before W62.3's:
1. **major, an end inside the grown outline:** `CrossOutline` (`NavigationWorld.cpp`) counts a segment's end on or inside
   the grown outline but outside the obstacle's own footprint (a box's rectangle at its half extents, a cylinder's circle
   at its radius) as entering, or leaving, through the outline's edge nearest it (the largest signed distance, the first
   of equals); a way-round vertex equal to an end is left out, and a segment that enters and leaves by the same edge takes
   no detour. Only an end inside the footprint itself (an agent standing in the obstacle, or carrying it) is refused. The
   rule is in this record's detour sentence (an end inside the grown outline no longer "takes no detour"),
   `NavigationQueryOptions`' header comment, the `NavigationQueryOptions` alias's description, Architecture §11.5 and
   Backlog §6's detour row. Regression checks in "NavigationWorld: a path with AroundObstacles goes round a box obstacle
   ...": paths from (14.9, 0, 3.45) (above the box's top face, inside the margin), from the way round's first corner and
   from the midpoint of its first two corners, and from the start to (16.2, 0, 1.6) (beside the box), each clear of the
   box's own footprint; and a start inside the box keeps the plain path. Without the fix all four fail, each path
   entering the box (`bin/Reviews/P11/scratch/M62-builder/w623-unit-without-review-fixes.log`). The self-review of the fixes removed
   `OutlineCrossing`'s unused `EnterAt`.
2. **minor, the view's radius:** an agent whose `Radius` is 0 is drawn at its agent type's radius, the mesh's first
   type's for an empty `AgentType`, and at `NavAgentFallbackRadius` for an agent type the mesh lacks, as the crowd solves
   it; the W62.2 record's sentence said otherwise and is corrected by this one. The view case gains a heron of the
   unbaked agent type "Heron" drawn at 0.5 m (without the fix it is drawn at the first type's 0.35 m, the same log). The view's
   warning of left-out lines names the crowd among what comes before the polygon edges (the review's follow-up 4).
3. **minor, the detour's untested rules:** "NavigationWorld: a detour before a link shifts its crossing onto the link's
   own corners, and never splits the link" (the ridge with its Leap: a box before the link shifts the crossing by the
   corners inserted, a box across the link's own segment changes nothing), "... a detour whose way round a Raycast finds
   blocked takes the other way" (a wall of squares across the shorter way's segment, its corners on open squares) and
   "... a path takes at most 16 detours" (17 posts across one path, the 17th crossed).
4. **minor, a multi-tile pool:** "NavigationWorld: a search that floods two tiles fits the pool sized to the mesh", on
   `Test::MakeTwoTileGridMesh` (`Support/NavigationTestScene.*`: two tiles of 10,000 squares joined by portals at
   x = 64 m; `MakeWalledGridMesh` now fills its tile through the same square filler, its data unchanged, so the pinned
   digest holds): a search for a wall square in the second tile floods both tiles, its border squares entered again
   across the border, and ends uncut; a far goal in the second tile is reached.
5. **minor, Architecture §11.5:** a gridded mesh's search runs out only on a mesh of more search nodes than Detour's
   65,535, which the fourth value reports; `FindPath {AroundObstacles = true}` also reads the scene's `NavObstacle`s, in
   canonical order.
6. **nit:** the digest case's comment says it was recorded on W62.2's code under the 8,192-node pool.
7. **nit:** "Before milestone completion" ticks W62.1's review item and "W62.2 committed".
8. **nit:** `ClosestPoint`, `Raycast` and `RandomPoint` answer an unknown or a non-string options key with "expected the
   NavigationQueryOptions key MinY", `FindPath` with "MinY or AroundObstacles".

## The W62.3 record

W62.3, coverage, tools and documents, on the W62.2 review's fixes.

- **FeatureTest** (decision 3J; IdSeeds 5901 and 5902, listed before `Suites.jsonl` in `Scaffold/Scaffolds.json`, the
  first of phase 11's): 143 scaffolds, 142 suites, 40 replays and 136 scenes.
  - **`NavigationCrowd.jsonl`** makes `NavigationCrowd.scene`: a 56 m x 40 m `Strand` (top at y = 0) and a `Beach`
    sloping 10 degrees into the sea on its +Z side under a `HeightBands` `NavModifier` `Tide`; a `Navigation` of two
    agent types, `Crab` (0.2 m, 0.4 m tall, 0.2 m steps) and `Goat` (0.35 m, 1.2 m tall, 0.4 m steps), 0.25 m cells,
    `Layers` `["Default"]`, baked by `navigation.bake`. Then, after the bake: the `Cartographer` (a `CharacterController`
    with a `Cylinder` `NavObstacle` of radius 0.45 m and height 3 m, `Cartographer.luau`: `MoveX` walks it along +X and
    `MoveY` along -Z at 3 m/s); sixty crabs under `/Crabs` (6 x 10, 1.1 m apart round the origin; `Engine` agents of
    `Crab`, `MaxSpeed` 4, `MaxAcceleration` 30, `MinY` -0.75, `CrabFlee.luau`: within 4 m of the Cartographer each wants
    to run straight away from it at its `MaxSpeed`, else to stand, and a standing crab writes nothing); a herd under
    `/Herd`, `Goat`, `Kid` and `Nanny` (`Character` agents of `Goat`, `Radius` 0.4, `MaxSpeed` 2.5, `Priority` 60, each
    with a 1.2 m `CharacterController`, `HerdGoat.luau`: every 32 steps until it arrives it plans to its `Goal`, 18 to
    21 m away behind the Buggy, with `FindPath {AroundObstacles = true}` and steers toward the next corner); the `Buggy`,
    a `Static` body on the `Track` layer with a box collider and a `Box` `NavObstacle` (1.2 x 0.75 x 2 m half extents)
    across the herd's way; the `Watcher` (`Report`, `DesiredVelocity` (1.5, 0, 0), `MaxAcceleration` 4) and the `Stray`
    (a crab without `Avoidance`, `Priority` 20). **Exact where 3J left it:** the Buggy's body stays out of the mesh by
    the `Navigation`'s `Layers` (the bake reads Static bodies, so a parked vehicle on the bake's layer would be baked in
    and the detour never tried); a parked vehicle is placed after the bake, as a game parks it.
  - **Its suite `NavigationCrowd`** (`Isolation` Case; Editor, Release and Dist), four cases: every field of both proxies
    read and written through `Entity.NavAgent`, `Entity.NavObstacle` and `GetComponent`, an enum value and a non-finite
    `MaxSpeed` refused, `Velocity` read only (gates 2 and 4); the sixty crabs scattering from the walking Cartographer
    over 600 ticks, no two closer than the sum of their radii less 1 mm at any tick, none below the tide, at least ten
    moved a metre; the goat's plain path crossing the Buggy and its `AroundObstacles` path complete, not cut, with no
    crossing and clear of the box, then the goat walking it to its goal (515 ticks in the trial), never inside the box
    (the W62.2 review's follow-up 1: the suite proves the route, not only the avoidance); the Watcher's `Velocity`
    turning toward 1.5 m/s while it stands, and the Stray walking its desired 1 m/s straight through the Watcher (the
    W62.3 review's fixes, item 3).
  - **`NavigationCrowdReplay.jsonl`** writes the recording suite `Record.NavigationCrowd` (`Modes: ["Editor"]`) and
    records `NavigationCrowd.replay` with `test.run {filter, record, expect}` (701 ticks; `FinalStateHash`
    `82238a4f773590fa`, the same as the trial's Debug recording before the review's fixes): `MoveX` from tick 10,
    `MoveY` from tick 410, both released at tick 470; its expect at tick 690 checks the Cartographer past x = 4, the goat
    arrived and at least ten crabs out of their block. It fails without its input at its first checkpoint (tick 60).
  - **`Scaffold/Scripting.jsonl`** extends `Api/CharacterController.test.luau` with "a controller added this tick answers
    as in the air and its first update takes the tick's Move" (a `Mount` created and given a controller in the case's
    step, then `Move` (2, 0, 0) read back as its velocity a tick later).
  - `Suites.jsonl`'s settings line lists the two suites after `TerrainIslands`' pair. `Navigation.replay` and
    `NavigationLinks.replay` are byte-identical (`Scaffold.py --check`).
- **Python** (3K): `Tests/Automation/test_navigation.py`'s `NavigationCrowdTests`: two head-on agents and a Report heron
  made through `edit.batch` beside a parked box, every tick of a 480-tick lockstep play read for the agents' distance
  (never below 0.7 m less 1 mm), `entity.get`'s `Velocity` and `entity.update`'s refusal of it; `NAV_AGENT_INVALID` on a
  `Character` agent without a controller, gone with one; and, with `require_gpu()`, the view's capture with the crowd
  differing from one without it.
- **Perf** (3I): `navigation/Crowd200/tickMs`, budget 3.0 ms, the last entry of `BUDGETS` (the first of phase 11's), in
  the `navigation` part after `navigation/Bake1600m/seconds` (`navigation_crowd`, `navigation_crowd_ops`): the copy of
  `NavigationCrowd.scene` without `/Crabs`, `/Herd`, `/Watcher` and `/Stray`, two groups of 10 x 10 scriptless `Crab`
  agents 0.7 m apart, their fronts 4 m apart, walking through each other at 2 m/s, and the Cartographer moved to
  (0, 0.05, -10) and walked along +Z by `MoveY` from the warm-up's first tick. **Measured: 1.778 ms** (median of 8 x 30
  ticks, Release, `w623-gpu-perf.log`), so the budget is no longer UNVERIFIED. Two `test_perf.py` cases (the ops, the
  calls and the failure path).
- **Documents** (3L): Architecture §3's Navigation row, §6.13 (the queries' phase sentence, the view's crowd, "The crowd"),
  §15.5's `NavigationCrowd.scene` row; the Roadmap's avoidance sentence (departure 1 of W62.1); Backlog §1's M62 row
  (its landed note, without a date: the landing's), §2's navigation row closed for what M62 built ("through float
  arithmetic and square roots", not "through DetMath": the W62.2 review's follow-up 3), §6's tile row and the crowd's
  row (the lead's note on reciprocity across reaches); luau-gameplay `navigation.md` (the queries' four values and the
  pool, "The crowd" with the `Goat.luau` steering fence `DocExamples` checks, "Obstacles in paths", the view),
  game-building `navigation.md` ("Crowds": a crab beach, a herd, a parked vehicle) and game-debugging `SKILL.md`'s line
  "An agent stands still" (228 bytes; the skill 47,254 bytes, "fits inline" passing). The generated references hold no
  W62.3 change.
- **The lead's notes:** "NavigationCrowd: sixty agents scattering ..." passes in a Release unit run
  (`w623-unit-release-digest.log`); the reciprocity sentence is in Backlog §6's crowd row.
- **Runs** (logs in `bin/Reviews/P11/scratch/M62-builder/`, `w623-*`): the engine-asset bake, `Scaffold.py` and
  `Scaffold.py --check` (byte-identical); the Debug feature suite (598 cases, gates 1, 1b, 2, 3, 4 and 9 green;
  Projects/FeatureTest unchanged); the automation suite filtered to `test_navigation` and `test_perf` (57 tests,
  `--require-gpu`); Perf's navigation part; Lint; Format.

### The W62.3 review's fixes

The lead's review (`bin/Reviews/P11/M62-W3-review.md`): changes requested, 0 blocker, 1 major, 1 minor, 2 nits. Every
finding is fixed in one pass, in one checkpoint commit:
1. **major, an emptied way:** when a segment's end lies exactly on the grown outline's vertex that its entering and
   leaving edges share, that vertex is its way's only corner, which the end's removal empties; `GetWayLength` then read
   the empty way. `DetourObstacles` now skips such a segment before comparing the ways: the leg already runs outside that
   corner, so it keeps no detour (`NavigationQueryOptions`' comment says so). Regression checks in "NavigationWorld: a
   path with AroundObstacles goes round a box obstacle ...": a box in the open at (15, 20), the +Z way's corner (16.4,
   21.9), and the paths from it to (15, 0, 21.7) and back, each two corners. Without the fix the Debug run dies on the
   standard library's "front() called on empty vector" (`bin/Reviews/P11/scratch/M62-builder/w624-unit-without-fix.log`).
2. **minor, beside a cylinder:** an accepted limit, since the crowd, not the path, keeps agents clear and the octagon is
   already an approximation: a leg whose two ends lie within one side of a cylinder's grown octagon takes no detour, and
   the leg from an end inside the octagon to its first corner is not checked against the cylinder, so either may pass
   inside the cylinder by up to about 8 % of its radius (1 cm beside the Cartographer's 0.45 m cylinder, 11 cm beside a
   2 m one at a 0.2 m agent); the crowd's separation keeps the agents out of it. In Backlog §6's detour row,
   `NavigationQueryOptions`' comment and luau-gameplay's "Obstacles in paths". "NavigationWorld: a leg whose ends lie
   beside one side of a cylinder's grown octagon keeps its straight line" pins it: ends 2.05 m from a 2 m cylinder at 2
   and 43 degrees keep their two corners, and the leg passes inside the cylinder by less than 8 % of its radius.
3. **nit, the Stray:** the suite's last case moves the Watcher half a metre ahead of the Stray and 0.1 m beside its line
   before the walk, within both radii, so an avoiding agent would steer round it and be pushed aside along -X; the Stray
   walks straight through it. `Scaffold.py` and `--check` regenerate FeatureTest; `NavigationCrowd.replay` keeps its hash
   (its recording suite does not run the case).
4. **nit, an unlogged run:** `test_perf` by unittest, 47 of 47, is logged (`w624-test-perf.log`); `test_navigation.py`
   changed only by the line wraps after its automation run (16:28) and is unchanged by these fixes.

## Before milestone completion

- [x] W62.1 committed; [x] the lead's review pass taken and every finding fixed.
- [x] W62.2 committed; [x] the lead's review pass taken and every finding fixed.
- [x] W62.3 committed; [x] the lead's review pass taken and every finding fixed.
- [ ] The landing: first in phase 11's batch (M62, M63, M60, M59, M61), the merge review's findings fixed, FeatureTest regenerated, every golden byte-identical against main's build, `CI.py --require-clang-cl` green, main fast-forwarded and pushed.
- [x] Architecture, the Roadmap, the skills, the Backlog (§1, §2, §6) and the generated references describe what landed.
- [ ] S14 part 2's "How the game will check it" and S13's two findings met in the cases, suites and metrics above, and reported to the Skerries session through the product owner, with the corrections above.
