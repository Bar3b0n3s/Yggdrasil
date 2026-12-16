# Roadmap

Status: authoritative plan, v1.2, 2026-10-05. Section references (§) point to `Docs/Architecture.md` v1.2, whose Appendix D lists the review findings this plan schedules. v1.2 incorporates the accepted M0 deviations of `Docs/Decisions/0002-m0-deviations.md` (M0 deliverables; `config.h` moves to the M1 contract task). Amended on 2026-10-19 by `Docs/Decisions/0028-backlog-program.md` (the backlog program, rules 1, 3, 4, 6 and 7), and again the same day by its revision after the owner's follow-up decisions (a setup commit and three phases of parallel milestones, M18 to M26, Rolling Ball renumbered M27; no Box2D; the Linux/macOS catch-up dropped; GitHub as an off-site backup only) and by the owner's answers to its open points (Windows backends only; hardening only at each phase's last lander; the fuzz count unchanged). Amended on 2026-11-15 by `Docs/Decisions/0042-world-tree-engine-program.md` (the World Tree engine program: M28 to M33, first in phases 5 and 6, then, by the product owner's answers of the same day, in one phase, phase 5, without hardening; M34 and then M35 joined that phase the same day by the lead's decisions). Amended on 2026-11-17 by `Docs/Decisions/0052-world-tree-phase-6.md` (the World Tree program's phase 6: M36 to M40, the briefs phase 5 deferred, with the hardening stage once, at the phase's last batch gate). Amended on 2026-11-19 by `Docs/Decisions/0058-m41-bone-attachments.md` (the World Tree program's phase 7: brief 21's three fixes straight to main, then M41, bone attachments), and the same day by `Docs/Decisions/0059-m42-planar-reflections.md` (M42, planar reflections, joining phase 7).

The roadmap goes from an empty repository to a finished engine and editor (M15), then to two demo games built by an AI agent through editor automation (M17 Tetris, M27 Rolling Ball 3D), after a time-boxed dry run (M16). Between them, the backlog program (a setup commit, then M18 to M26 in three phases, ADR 0028) completes the engine: the backlog, a 2D path and a UI framework, with Tetris rebuilt in place as pixel art in M25, at the end of the 2D/UI work. After them, the World Tree engine program (M28 to M35 in one phase, phase 5, `Docs/Decisions/0042-world-tree-engine-program.md`) adds what the World Tree showcase game asked for, and its phase 6 (M36 to M40, `Docs/Decisions/0052-world-tree-phase-6.md`) the briefs that phase 5 deferred, and its phase 7 (M41 and M42, `Docs/Decisions/0058-m41-bone-attachments.md` and `Docs/Decisions/0059-m42-planar-reflections.md`) entities that follow a bone and mirrors, after three fixes on main.

## Rules for every milestone

1. **Green or not done.** A milestone is complete when one `python Scripts/CI.py` on its final tree passes on Windows x64, with every stage that exists at that point running in the configurations the §15.8 matrix names for it (builds in Debug, Release and Dist; unit, GPU and editor FeatureTest in Debug and Release; exported FeatureTest in Release and Dist; the `determinism` stage across all of them). Up to M14 that run was plain `python Scripts/CI.py`, and from M15 to M17 `python Scripts/CI.py --milestone` (`Docs/Decisions/0024-m15-contract.md` decision 19). From M18 on (`Docs/Decisions/0028-backlog-program.md` decision 12, superseding ADR 0024 decision 19 in part): within a phase, only the last lander's milestone-end `CI.py` adds `--milestone` (the hardening stage: perf, soak, ASan, debug heap, fuzz), on the merged tree of all the phase's milestones, when any milestone of the phase touches core systems, file readers (fuzzed formats) or the renderer, as its plan or contract decides; every other milestone end runs `CI.py --require-clang-cl` without `--milestone`. The program's setup gate keeps its own rule (ADR 0028 decision 16), and M27, alone in phase 4, decides in its plan. Milestones run in phases: the milestones of a phase are developed in parallel, each on its own branch in its own worktree, and their milestone-end `CI.py` runs go one at a time on the one GPU. Milestone end: the milestone branch merges current main, then one review pass of the milestone diff with every finding fixed, then one `CI.py` on the final tree; main fast-forwards to the milestone branch only after that run is green. Phase end: once the phase's last milestone has landed, main is pushed to `origin` as an off-site backup, and the work pauses for the product owner's go-ahead (ADR 0028 decisions 11 and 14). GitHub is only an off-site backup of the repository: GitHub Actions is not part of the process, and nothing reads or waits for its results (ADR 0028 decision 10). Because simulation is deterministic across configurations (§9.1), a replay or expected hash recorded in one configuration must verify in all of them; a configuration-dependent result is a bug, never a reason to store per-configuration expectations. Windows is the only verified platform. First-party code stays portable by rule (the `Platform/` layering, no Windows-only shortcuts, the local portability stage's premake generation and clang-cl builds), but Linux and macOS are never verified: the Linux/macOS catch-up was dropped by the product owner, because there is no Linux or macOS machine without GitHub (ADR 0028 decision 10). Windows backends only: a kept item's platform interface stays, so a later port can add backends, but no Linux or macOS backend is written, and on Linux and macOS the interface reports the capability as unavailable (`ErrorCode::Unsupported`) through the platform layer's existing error path. The rule covers the platform capabilities the program adds in first-party C++: existing POSIX backends (`Platform/Posix/`) keep compiling when their interface changes, and the Python tooling keeps its guarded POSIX branches. Vendored libraries' premake scripts stay portable (the portability stage generates gmake and xcode4 projects from them); their GCC, Clang and Apple Clang builds are never compiled. (ADR 0028 decision 10.)
2. **Session-sized tasks.** Each milestone is split into tasks that one engineer or agent finishes in one session, each with its own tests. A task never leaves the tree red.
3. **Interfaces first, where they freeze.** From M18 on, a milestone runs on its own branch, in its own worktree, in waves; each wave is streams in worktrees, integrated into the milestone branch. A contract exists only inside its milestone: stubs never reach main, so an interface is frozen for another milestone only by landing, implemented, in an earlier phase, and the milestones of one phase share only their phase's reservation ledger (ADR 0028 decision 17). A contract only where a milestone or wave freezes shared interfaces; no contract task otherwise. The contract task commits the public headers concerned with documented signatures, stub implementations returning `Unsupported` whose first statement is the contract-stub marker `ENGINE_CONTRACT_STUB();` (`Core/Base.h`), and failing-by-design tests marked `doctest::skip`. Parallel streams then implement against frozen headers; changing a frozen header requires the contract owner's review. Wave and contract commits are checkpoint commits on the milestone branch: each is reviewed and runs only the tests and suites its change touches, never `PreCommit.py` or `CI.py`. A contract checkpoint runs its targeted checks in contract mode (`Lint.py --allow-contract-stubs`, `Test.py --allow-skips`); the wave's integration replaces every stub and skip of its contract, and the milestone-end `CI.py` is strict, so none reaches main: a marker or a skipped test outside the child-process targets (`Test::ChildTargetSuite`) cannot survive into a milestone commit (`Docs/Decisions/0004-contract-stub-gate.md`; `Docs/Decisions/0028-backlog-program.md` decision 11). Up to M17 the first task of every milestone was its contract, and the contract commit alone ran the gate in contract mode (`PreCommit.py --contract`).
4. **File ownership.** Parallel workstreams own disjoint directories. Shared integration files have a single owner per milestone up to M17: the premake files, `Scripts/ModuleRules.json`, `BuiltinComponents` (`Scene/Components/BuiltinComponents.h`), `Engine/Source/Engine/Scripting/RegisterBindings.cpp`, `EditorCore/Automation/RegisterMethods.cpp` and `Docs/Reference/*` (generated). Other workstreams send changes to these files through the owner (or land them in the final integration task). From M18 on (ADR 0028 decisions 11 and 17): Shared integration files have one owner per wave inside a milestone; milestones of one phase each change them on their own branch, and a later lander appends its entries to main's at its merge, in the order the phase's reservation ledger fixes, never reordering them. The ledger also names the one milestone per phase that owns each other contended file.
5. **Parity.** Every editor-visible capability lands with its automation method and a Python test in the same milestone (P6). Every new component, field, enum value, project setting, importer/extension, script function, method, property or callback gets its FeatureTest coverage, in every run mode it supports (§15.6), at the latest in M14, and from M14 on in the same change.
6. **Approvals first.** Every operator approval (downloads, vendoring) is requested in M0's approvals task, or for a later program before its first milestone (the backlog program's in ADR 0028 decision 7), never in the middle of a milestone.
7. **Reviews and tests** (from M18, ADR 0028 decisions 11 and 13). One review pass per wave: blocker and major findings are verified before they are fixed, every confirmed finding is fixed at once, minors and nits included (never batched or deferred), and there are no rechecks of rechecks. A contract checkpoint gets one review of the frozen interfaces; the wave's one review pass covers the integrated wave diff; neither is rechecked. An unfixed confirmed finding of any severity, a nit included, blocks the commit. Tests per behaviour, not per message string: no exact-message pin unless the message is itself a frozen contract; every real bug fix keeps a regression test that failed before the fix; every existing test is kept. Commits straight to main outside a milestone run the targeted checks their change touches, as a checkpoint commit does, or for documentation-only edits the checks that read the edited files; `PreCommit.py` stays for a change too broad to scope, and main is pushed only at a tree a full gate passed (`Docs/Decisions/0051-gates-in-proportion.md`).

## Milestone dependency graph

| Milestone | Depends on | Can run in parallel with |
|---|---|---|
| M0 Bootstrap | — | — |
| M1 Core | M0 | — |
| M2 Platform and app loop | M1 | — |
| M3 Reflection, scene, serialization | M1 | M2 (after M1), M5 |
| M4 EditorCore, automation core, MCP | M2, M3 | M5 |
| M5 Graphics foundation | M2 | M3, M4 |
| M6 Assets | M3, M5 (GPU upload only) | M4 (late) |
| M7 Walking skeleton | M4, M5, M6 | — |
| M8 Renderer I | M7 | M11, M12 |
| M9 Renderer II | M8 | M10 (panels not needing picking), M11, M12 |
| M10 Editor UI | M7 (M9 for picking/outline) | M11, M12 |
| M11 Physics | M7 | M8–M10, M12 |
| M12 Audio | M7 | M8–M11 |
| M13 Scripting | M11, M12 | M9, M10 |
| M14 FeatureTest and docs | M10, M13 | — |
| M15 Export, hardening, engine + editor complete | M14 | — |
| M16 Breakout dry run | M15 | — |
| M17 Tetris | M16 | — |
| Program setup (not a milestone) | M17 | — |
| M18 Renderer foundations, device-loss recovery and native dialogs (phase 1) | the setup | M19, M20 |
| M19 Automation, export, Luau and the native module (phase 1) | the setup | M18, M20 |
| M20 Scene model and physics semantics (phase 1, lands last) | the setup | M18, M19 |
| M21 2D (phase 2) | phase 1 | M22, M23 |
| M22 UI and text (phase 2) | phase 1 | M21, M23 |
| M23 3D rendering and assets (phase 2, lands last) | phase 1 | M21, M22 |
| M24 Visual scripting and editor windows (phase 3) | phase 2 | M25, M26 |
| M25 Tetris rebuilt in place as pixel art (phase 3, lands before M26) | phase 2 | M24, M26 |
| M26 Effects, post-processing and terrain (phase 3, lands last) | phase 2 | M24, M25 |
| M27 Rolling Ball 3D (phase 4) | phase 3 | — |
| M28 Game services (phase 5) | M27 | M29 to M35 |
| M29 Light limits (phase 5) | M27 | M28, M30 to M35 |
| M30 Navigation (phase 5, lands last, with M33) | M27 | M28, M29, M31 to M35 |
| M31 Material parameters (phase 5) | M27 | M28 to M30, M32 to M35 |
| M32 Fog and SSR's cost (phase 5, lands before M33) | M27 | M28 to M31, M33 to M35 |
| M33 Particle look (phase 5, lands last, with M30) | M27 | M28 to M32, M34, M35 |
| M34 Characters and input (phase 5) | M27 | M28 to M33, M35 |
| M35 Pause and entity state (phase 5) | M27 | M28 to M34 |
| M36 Contact surfaces and characters (phase 6, lands before M37) | phase 5 | M37 to M40 |
| M37 Joints (phase 6, lands after M36) | phase 5 | M36, M38 to M40 |
| M38 A language chosen while the game runs (phase 6) | phase 5 | M36, M37, M39, M40 |
| M39 Graphs and Luau behaviours (phase 6) | phase 5 | M36 to M38, M40 |
| M40 Music across scenes (phase 6) | phase 5 | M36 to M39 |
| M41 Bone attachments (phase 7, lands before M42) | phase 6 | M42 |
| M42 Planar reflections (phase 7, lands after M41) | phase 6 | M41 |
| M43 Static scenery (phase 8, lands first) | phase 7 and the program's setup | M44 to M48 |
| M44 Wheeled vehicles (phase 8, lands second) | phase 7 and the program's setup | M43, M45 to M48 |
| M45 Sky and time of day (phase 8, lands third) | phase 7 and the program's setup | M43, M44, M46 to M48 |
| M46 Mesh LODs, draw distance and wind (phase 8, lands fourth, adapting to M43 at its landing) | phase 7 and the program's setup | M43 to M45, M47, M48 |
| M47 Water (phase 8, lands fifth) | phase 7 and the program's setup | M43 to M46, M48 |
| M48 Characters off the ground and on light bodies (phase 8, lands last) | phase 7 and the program's setup | M43 to M47 |
| M49 Scatter (phase 9, lands fourth) | phase 8 and phase 9's setup | M50 to M53 |
| M50 Island scenes in one world (phase 9, lands second) | phase 8 and phase 9's setup | M49, M51 to M53 |
| M51 Tiled navigation (phase 9, lands third, gathering M50's sub-scene islands into the world's bake at its landing) | phase 8 and phase 9's setup | M49, M50, M52, M53 |
| M52 Camera targets and render layers (phase 9, lands last, adding the `LayerMask` member to M49's item at its landing) | phase 8 and phase 9's setup | M49 to M51, M53 |
| M53 Fonts from text (phase 9, lands first) | phase 8 and phase 9's setup | M49 to M52 |
| M54 Terrain for islands (phase 10, lands last, appending its physics members after M55's and its pipelines after M58's at its landing; RollingBall's upgrade and 0.11.0) | phase 9 and phase 10's setup | M55 to M58 |
| M55 Riding and seating (phase 10, lands first) | phase 9 and phase 10's setup | M54, M56 to M58 |
| M56 Audio effects and ambience (phase 10, lands second) | phase 9 and phase 10's setup | M54, M55, M57, M58 |
| M57 IK and additive layers (phase 10, lands third, adding the seated driver's lap over M55's seating at its landing) | phase 9 and phase 10's setup | M54 to M56, M58 |
| M58 UI rotation and masks (phase 10, lands fourth) | phase 9 and phase 10's setup | M54 to M57 |
| M59 Decals and trails (phase 11, lands fourth, appending after M60's in the shared render lists) | phase 10 and phase 11's setup | M60 to M63 |
| M60 Photo mode (phase 11, lands third, appending its host members after M63's) | phase 10 and phase 11's setup | M59, M61 to M63 |
| M61 Weather (phase 11, lands last, adapting over M59's forward layout, surface functions and particle pass at its landing; 0.12.0) | phase 10 and phase 11's setup | M59, M60, M62, M63 |
| M62 Wildlife crowds (phase 11, lands first) | phase 10 and phase 11's setup | M59 to M61, M63 |
| M63 Rumble and rebinding (phase 11, lands second) | phase 10 and phase 11's setup | M59 to M62 |
| M64 Volumetric light (phase 12, lands first, setting the pipeline totals to 109) | phase 11 and phase 12's setup | M65 |
| M65 Island streaming (phase 12, lands last, appending after M64's in the shared lists; 0.13.0 and the program's hardened gate) | phase 11 and phase 12's setup | M64 |
| M66 A smooth volumetric light (phase 13, lands last: 0.14.0 and the phase's gate) | phase 12 | M67 |
| M67 Island frames and the session's release (phase 13, lands first) | phase 12 | M66 |
| M68 Camera-relative rendering (phase 14, lands fourth, bringing M72's and M73's debug draws into its render space at its landing) | phase 13 | M69 to M73 |
| M69 Joints II (phase 14, lands fifth, adding its joint part to M71's per-entity appender at its landing) | phase 13 | M68, M70 to M73 |
| M70 Ropes (phase 14, lands last, drawing its rope in M68's render space, hanging the sling on M69's joints and adding its part to M71's appender at its landing; 0.15.0, the demos' upgrades and the phase's gate) | phase 13 | M68, M69, M71 to M73 |
| M71 Entity fingerprints and the game's version (phase 14, lands third) | phase 13 | M68 to M70, M72, M73 |
| M72 Sound through walls and group pitch (phase 14, lands second) | phase 13 | M68 to M71, M73 |
| M73 Doors that change paths (phase 14, lands first) | phase 13 | M68 to M72 |

Milestones run in phases: the milestones of a phase are developed in parallel, each on its own branch in its own worktree, and their milestone-end `CI.py` runs go one at a time on the one GPU. Phase end: once the phase's last milestone has landed, main is pushed to `origin` as an off-site backup, and the work pauses for the product owner's go-ahead (`Docs/Decisions/0028-backlog-program.md` decision 14). Each phase lands in its merge train (ADR 0028 decision 17): phase 1 M18 and M19 in readiness order, then M20; phase 2 M21 and M22 in readiness order, then M23; phase 3 M24 at any time, M25 before M26, M26 last; phase 5 (M28 to M35, one phase without a hardened gate, `Docs/Decisions/0042-world-tree-engine-program.md` decision 2) M28, M29, M31, M32, M34 and M35 in readiness order, M32 before M33, then M30 and M33 in readiness order, landing in two batch gates (`Docs/Decisions/0051-gates-in-proportion.md`); phase 6 (M36 to M40, `Docs/Decisions/0052-world-tree-phase-6.md`) M36 before M37, and M38, M39 and M40 in readiness order with them, landing in at most two batch gates, the last with the hardening stage (`CI.py --milestone`); phase 7 (`Docs/Decisions/0058-m41-bone-attachments.md`, as amended) M41 then M42, after brief 21's three fixes reach main, in one batch with the hardening stage (`CI.py --milestone`) unless M41 lands ahead of a late M42 with `CI.py --require-clang-cl`. Phase 13 (M66 and M67, `Docs/Decisions/0088-phase-13.md`) lands M67 then M66 in one batch, its gate without the hardening stage (`CI.py --require-clang-cl`, the owner's answer 3). Phase 14 (M68 to M73, the first phase of the Updraft and Ninth Bell program, `Docs/Decisions/0091-updraft-ninth-bell-engine-program.md`) lands M73, M72, M71, M68, M69 and M70 in one batch, its gate without the hardening stage (`CI.py --require-clang-cl`, the owner's answer 2); the program's phase 15 lands in one batch and gates the same way, and phase 16's last lander, M87, runs the program's one hardened gate (`CI.py --milestone`), each in the train its ledger fixes. Rolling Ball was M18 until ADR 0028 and M24 in its first version; "M18" in the M16 and M17 sections below and in the ADRs up to 0027 means Rolling Ball, now M27.

---

## M0 — Bootstrap

**Scope.** Workspace, build scripts, quality tooling and agent guidance, with empty projects that build in every configuration. The deterministic floating-point setup and all operator approvals are settled here, because later milestones depend on them.

**Deliverables**
- `premake5.lua`, `Dependencies.lua` (`ApplyFirstPartySettings`, `UseNVRHI`, `UseJoltPhysics`, `UseSpdlog`, `UseMiniaudio`, `UseLuau`, `UseGLFW`, `UseImGui`; defines copied from each `VENDOR.md`), workspace-scope Dist `NDEBUG`.
- **Deterministic floating point (§2.2, §9.1).** First-party projects use the precise FP model (MSVC `/fp:precise`; GCC/Clang `-fno-fast-math -ffp-contract=off` on every architecture, clang-cl `/clang:-fno-fast-math /clang:-ffp-contract=off`; not `-ffp-model=precise`, which implies `-ffp-contract=on`, §2.2). `Vendor/JoltPhysics/premake5.lua` changes from upstream's MSVC `floatingpoint "Fast"` and ARM64 `-ffp-contract=on` to the precise model and the same flags, and defines `JPH_CROSS_PLATFORM_DETERMINISTIC` in every configuration. `UseJoltPhysics()` defines it for every consumer. `Vendor/JoltPhysics/VENDOR.md` records the change in its build-configuration tables (option `CROSS_PLATFORM_DETERMINISTIC` = ON, the FP flags, the ~8 % cost); Jolt's sources stay byte-identical to upstream.
- `Engine/premake5.lua` (StaticLib, PCH, `dependson { "Shaders" }`), a `Shaders` utility project (custom build rule on `Resources/Shaders/Shaders.json` with `buildinputs` for every `**.slang`/`**.h` and a stamp output; for ninja the rule sits on `Engine` itself, §2.2), `Editor/premake5.lua` (`EditorCore` StaticLib + `Editor` ConsoleApp, both `removeconfigurations { "Dist" }`), `Runtime/premake5.lua` (WindowedApp in Dist, `/MAP`; macOS `-Wl,-rpath,@executable_path/../Frameworks`), `Tests/premake5.lua` (`removeconfigurations { "Dist" }`).
- `Engine/Source/EnginePCH.h|.cpp`, `Engine/Source/Engine/Core/Base.h` (`Scope`, `Ref`, `CreateScope`, `CreateRef`, flag-enum helpers), `Engine/Source/Engine/Platform/Windows/App.manifest`, stub mains (`Editor/Source/Editor/EditorMain.cpp`, `Runtime/Source/Runtime/RuntimeMain.cpp`, `Tests/Source/TestMain.cpp`).
- Scripts: `Setup.py` (premake download + SHA-256, SDK checks), `Generate.py`, `Build.py`, `Test.py` (unit suite; `--config`), `Format.py`, `Lint.py` (CheckIncludes step with the explicit layer-5 DAG and the NVRHI-free snapshot-header rule, banned APIs incl. CRT transcendental functions on the simulation path, clang-tidy naming with regex fallback, header self-containment, JSON validity), `CheckBuildConfig.py` (ABI defines, `JPH_CROSS_PLATFORM_DETERMINISTIC`, FP model), `CI.py` (stages setup → generate → lint → build → unit → portability, with the §15.8 configuration matrix), `PreCommit.py`, `Scripts/Lib/`, `Scripts/ModuleRules.json`, `Scripts/Premake/CompileCommands.lua`.
- `.clang-tidy` (naming rules of Appendix A), `.gitignore` additions (`Library/`, `Tools/MCP/.venv/`, `bin/`, `.mcp.json`), `AGENTS.md`, `CLAUDE.md`, `Docs/ReviewChecklist.md`, skills `build-and-test` and `commit-review` (§13.10), `.github/workflows/ci.yml` (optional until a remote exists).
- **Approvals task.** A single request to the operator, recorded in `Docs/Decisions/0001-approvals.md`, lists every approval the roadmap needs, with source, license, size and checksum: the two default Poly Haven HDRIs and the Inter font (M6), MikkTSpace vendoring (M6), and the pinned FLAC, MP3 and OTF format fixtures (M14). Milestones use the recorded answers; a declined item takes its documented fallback (Appendix C).

**Acceptance**
- Debug, Release and Dist build with zero warnings at `/W4 /WX`; `Tests` runs `"Smoke: test runner starts"` and exits 0.
- `CheckBuildConfig.py` passes on the real workspace and fails on three fixture workspaces under `Tests/Data/BuildConfig/`: `MismatchedJoltDefine/` (a consumer without `JPH_PROFILE_ENABLED`), `MissingDeterministicDefine/` (a consumer without `JPH_CROSS_PLATFORM_DETERMINISTIC`) and `FastMathJolt/` (Jolt with `floatingpoint "Fast"`).
- `"Jolt: version ID includes JPH_CROSS_PLATFORM_DETERMINISTIC"` (the feature bit is set in `JPH_VERSION_ID` and `VerifyJoltVersionID()` passes).
- Generated `.slnx` has `Build=false` for EditorCore, Editor and Tests in Dist (checked by `CheckBuildConfig.py`).
- Touching only a `.slang` file makes an IDE (MSBuild) build re-run `CompileShaders.py` (`"Shaders: slang-only change is not skipped by the up-to-date check"`, scripted with `Build.py`).
- `Lint.py` fails on seeded fixtures: an upward include, a forbidden layer-5 edge, NVRHI included from `RenderSnapshot.h`, `throw` in first-party code, `std::rand`, `std::sin` in `Scene/`, a member without `m_`, `json::at` outside `Core/Json`.
- Portability stage: `premake5 --os=linux gmake`, `--os=linux ninja`, `--os=macosx xcode4` generate successfully.
- `PreCommit.py` runs end to end; the approvals record exists.

**Parallelization**
| Stream | Owns |
|---|---|
| A Build system | `premake5.lua`, `Dependencies.lua`, `*/premake5.lua`, the Jolt premake/VENDOR.md FP change, `CheckBuildConfig.py`, fixtures under `Tests/Data/BuildConfig/` |
| B Scripts | `Setup.py`, `Generate.py`, `Build.py`, `Test.py`, `CI.py`, `PreCommit.py`, `Scripts/Lib/` |
| C Lint tooling | `Lint.py`, `.clang-tidy`, `ModuleRules.json`, `Premake/CompileCommands.lua`, lint fixtures |
| D Guidance | `AGENTS.md`, `CLAUDE.md`, `Docs/ReviewChecklist.md`, `.claude/skills/*`, `.github/workflows/ci.yml`, approvals request |

---

## M1 — Core

**Scope.** Layer-0 infrastructure and the test harness (§4.4–4.12).

**Deliverables** (`Engine/Source/Engine/Core/`): `Assert.h|.cpp`, `Log.h|.cpp`, `RingBufferSink.h|.cpp`, `LogContext.h`, `Error.h|.cpp`, `Result.h`, `UUID.h|.cpp`, `UUIDGenerator.h|.cpp`, `Hash.h|.cpp` (XXH64, FNV-1a), `Random.h|.cpp` (xoshiro256**), `DetMath.h|.cpp` (§4.12), `Time.h`, `Clock.h|.cpp` (System, Manual, Scripted), `FixedStepScheduler.h|.cpp`, `Json/JsonReader.h|.cpp`, `Json/JsonWriter.h|.cpp` (incl. `std::map` key ordering for `Map` fields), `FileSystem.h|.cpp`, `VfsPath.h|.cpp`, `VirtualFileSystem.h|.cpp`, `Mounts/{NativeDirectoryMount,MemoryMount,OverlayMount}.h|.cpp`, `BinaryReader.h|.cpp`, `BinaryWriter.h|.cpp`, `Jobs/JobSystem.h|.cpp`, `Jobs/MainThreadQueue.h|.cpp`, `EventLog.h|.cpp`, `Handle.h`, `Profiler.h|.cpp`.
Tests support (`Tests/Source/Support/`): recording assert handler, death-test registry and runner, `ExpectLog` listener, `TempDirectory`, `GlmApprox.h`, per-test timeout.

**Acceptance** (`Tests/Source/Engine/Core/*Tests.cpp`)
- `"Result: ENGINE_TRY propagates the error with context"`, `"Error: hint and location survive WithContext"`.
- `"Hash: XXH64 matches reference test vectors"`; `"UUID: hex round trip and 6-digit prefix matching"`; `"UUIDGenerator: seeded generator is reproducible"`.
- `"FixedStepScheduler: table of frame deltas yields expected step counts and alpha"` (≥ 30 rows incl. clamping and dropped time); `"ScriptedClock: cycles its delta table"`.
- `"DetMath: within 1 ULP of correctly rounded references over seeded tables"` (references from `Scripts/GenerateDetMathReference.py`, `Docs/Decisions/0007-detmath-reference-oracle.md`); `"DetMath: output hash over 1,000,000 seeded inputs matches the committed value"` (passes identically in Debug and Release).
- `"OverlayMount: writes stay in memory and never reach the lower mount"`.
- `"VfsPath: rejects parent escapes, absolute paths, NUL and reserved names"`; `"VirtualFileSystem: case mismatch is a validation error"`; `"FileSystem: atomic write survives an injected failure"`.
- `"JsonWriter: floats use the shortest round-trip form"`; `"JsonReader: errors carry JSON pointers"`; `"JsonWriter: load then save is byte-identical"`.
- `"BinaryReader: 10,000 seeded mutations never crash and always return Result"`.
- `"JobSystem: inline mode preserves submission order"`; `"MainThreadQueue: completions drain in order"`.
- Death test `Core/AssertFires` exits 4 with the message; a meta-test proves an undeclared `ENGINE_CORE_ERROR` fails its test case.

**Parallelization**: contract task freezes `Base.h`, `Assert.h`, `Log.h`, `Error.h`, `Result.h`, and adds `Engine/Config/entt/ext/config.h` (§4.5) with the `Engine/Config` include directory in `ApplyFirstPartySettings()` and `ModuleRules.json` (moved from M0: it routes `ENTT_ASSERT` to the `ENGINE_CORE_ASSERT` this task freezes). Then A Log/Assert/Error (+ assert handler support), B UUID/Hash/Random/DetMath/Clock/Scheduler, C Json/FileSystem/VFS (incl. overlay)/BinaryReader-Writer, D Jobs/MainThreadQueue/EventLog/Handle/Profiler, E test support. Owners per file group; no shared files except `Engine/premake5.lua` (owner A).

---

## M2 — Platform and application loop

**Scope.** §4.1–4.3, §4.13 (crash handler, project lock).

**Deliverables** (`Platform/`): `Window.h|.cpp` (GLFW window with `GLFW_NO_API`; minimized wait), `GlfwLibrary.h|.cpp` (process-level `glfwInitVulkanLoader` hook, platform hint chosen once, `glfwInit`), `Events.h`, `Input/InputState.h|.cpp` (`Inject`, `LatchStep`, `LatchFrame`; up-positive stick Y), `Input/InputActionMap.h|.cpp` (incl. `Invert`), `Input/KeyCodes.h|.cpp`, `Process.h|.cpp`, `CrashHandler.h` + `Windows/CrashHandlerWindows.cpp` + `Posix/CrashHandlerPosix.cpp`, `Paths.h|.cpp` (app name for user data), `ProjectLock.h|.cpp` (`LockFileEx`/`flock`, pid readable), `PollingFileWatcher.h|.cpp`, `Socket.h` + `Windows/`/`Posix/` impls. `App/`: `ProcessContext.h|.cpp` (process-level init, §4.1), `Application.h|.cpp`, `EngineContext.h|.cpp`, `EntryPoint.h|.cpp`, `ExitCode.h`, `FrameLoop.h|.cpp` (minimized throttle; the frame-boundary `vk::SystemError` catch lands with the device in M5). Editor and Runtime mains run an empty `Application` subclass.

**Acceptance**
- `"InputState: a tap between two steps reports Pressed and Released on the next step"`, `"InputState: zero-step frames keep step edges pending"`, `"InputState: multi-step frames report an edge once"`, `"InputState: frame edges are independent of step edges"`.
- `"InputActionMap: axis combines keys and gamepad with dead zone"`; `"InputState: stick Y is up-positive and Invert flips it"`.
- `"Window: null platform creates a window and accepts injected events"`; `"ProcessContext: initializes GLFW once with the chosen platform and tears down in reverse"`; `"Tests: windowed child process runs a windowed case"` (`--windowed-child`).
- `"ProjectLock: a second lock fails and names the pid; killing the holder releases it"`.
- `Tests --crash-child` writes a crash report and exits 4 (`"CrashHandler: child crash produces report and exit code 4"`).
- `"Process: captures exit code and output"`; `"Socket: loopback echo round trip"`; `"PollingFileWatcher: create, modify and delete are reported once after debounce"`.
- `Editor --headless --frames 10` (stub) exits 0 using `ManualClock`; Editor windowed opens and closes under a 10 s timeout test; a minimized window idles (CPU time per second below a threshold, windowed child test).

**Parallelization**: A Window/GLFW library/Events/Input/actions, B Process/CrashHandler/Paths/ProjectLock, C FileWatcher/Socket, D ProcessContext/Application/EngineContext/EntryPoint/FrameLoop (contract task freezes `Events.h`, `InputState.h`, `ProcessContext.h`, `Application.h`, `EngineContext.h`).

---

## M3 — Reflection, scene, serialization

**Scope.** §5 (data side), §6.1–6.3 formats.

**Deliverables**: `Reflection/` (`TypeRegistry`, `TypeInfo`, `FieldInfo` (incl. `MinMagnitude`, `RunModes`), `EnumInfo`, `Value`, `FieldType::Map` and `FieldType::Variant` with `VariantSchemaResolver`, finite-value enforcement, `JsonSchema` (`additionalProperties` for maps), RFC 7386 map patching, `FuzzySuggest`); `Scene/` (`Scene`, `Entity`, `ChangeTracker`, `Components/*.h` for **every** component of §5.3 as data, incl. `RigidBody.EnhancedInternalEdgeRemoval` and the collider minimums, `Components/BuiltinComponents.h`, `Registration/{Core,Rendering,Physics,Audio,Scripting}Registration.cpp` with `EntityLevel`/`NoShortcut` flags, `TransformSystem` (writable `WorldPosition`/`WorldRotation`), `SceneSerializer` with **structural pre-validation and repair loading** (§6), `Migrations`, `Prefab` + `PrefabInstantiator` (override key `PrefabEntityID`, `Variant` values), state hash); `Project/ProjectSettings` (reflected; `Input.Actions` as `Map`, `Simulation.MaxEntities`, `Export.Icon/Version/Company`, `Testing` suites and replays) + `ProjectSerializer`; `Tests/Data/Project/AllSettings.eproj`.

**Acceptance**
- Registry-parametrized suite (§5.4) passes for every component and reflected struct: default round trip, 200 random round trips (incl. `Map` and `Variant` fields through fixture resolvers), validation of out-of-range and non-finite values, schema validates output (script/automation parts are added in M4/M13).
- `"Map: keys serialize sorted and merge-patch deletes on null"`; `"Variant: value validated against the resolved schema; unresolvable values are preserved with a diagnostic"`.
- `"SceneSerializer: every fixture under Tests/Data/Scenes re-saves byte-identically"` (`.jsonl` and `Automation/` exempt); `"SceneSerializer: unknown components are preserved"`; `"Migrations: v0 fixture upgrades to v1"`; `"SceneSerializer: newer Version fails with UnsupportedVersion"`.
- One test per structural defect fixture in `Tests/Data/Scenes/Invalid/` (duplicate IDs, zero ID, dangling parent, parent cycle, child before parent, inconsistent prefab link, duplicate unique component): strict loading returns a located `Result` and never asserts; repair loading applies the documented fix and reports it.
- `"Scene: canonical order is independent of insertion history"`; `"Scene: reparenting rejects cycles"`; `"TransformSystem: matches reference matrices"`; `"Transform: WorldPosition and WorldRotation setters round-trip through the parent inverse"`.
- `"ProjectSettings: AllSettings.eproj sets every field to a non-default value"` (the observation half of gate 8 grows with each consumer milestone).
- `"Prefab: instance IDs are Hash64(root, prefabEntity)"`, `"Prefab: field override survives a prefab edit"`, `"Prefab: external EntityRef into an instance survives update"`, `"Prefab: user-added children are preserved"`.
- `"SceneSerializer: serializer copy has the same state hash"`; `"SceneSerializer: 10,000 seeded mutations of a scene file never crash"`.

**Parallelization**: contract task freezes `TypeRegistry.h` (incl. `Map`/`Variant`), `Scene.h`, `Entity.h`. A Reflection, B Scene/Entity/hierarchy/TransformSystem/ChangeTracker, C serializer + pre-validation/repair + migrations + project settings, D component structs and registrations (split by category file), E prefabs (after B and C land).

---

## M4 — EditorCore, automation core, MCP bridge

**Scope.** The headless, renderer-less editor driven by agents (§12.1, §12.3, §13.1–13.8). From here on every milestone adds its methods and Python tests.

**Deliverables**
- `EditorCore/`: `EditorContext` (one open scene), `CommandHistory`, `Command`, `SceneEdit` + `SceneEditCommand`, `CompositeCommand`, `ProjectSettingsCommand`, `ProjectManager` (Empty template; takes the project lock, `--read-only`), `ProjectValidator` (codes available so far; stable diagnostic ids; selective fixes), `Automation/AutomationServer` + domain method files, `ProvenanceRecorder` (committed `Automation/Provenance.json`).
- `Engine/Automation/Protocol/`: framing, TCP server, sessions/handshake, `MethodRegistry` (reflected params/results; `supportsDryRun`, `availableInLauncher`; case-insensitive enum parsing), `PendingOperation` (cancellation on disconnect), watchdog with phase marker, `_meta` builder (incl. `transcriptLine` intake), bounded-output offload.
- Methods: `session.*`, `rpc.discover`, `project.create|open|save|info|getSettings|setSettings|validate|upgrade`, `scene.new|open|save|tree|query|get|diff` (`scene.open` with `save`/`discardChanges`/`reload`/`repair`), `entity.*` except `entity.bounds` (M6, needs meshes), `component.*`, `edit.*` (dry runs through `OverlayMount` and `supportsDryRun`), `log.read`, `events.read`, `docs.get`. Test-only hook `debug.stall {ms}` (enabled by `--automation-test-hooks`, never a tool, excluded from coverage).
- `Editor --headless --renderer none --automation` (launcher state without `--project`), `--batch`, `--upgrade`, `--read-only`, `--dump-reference` (method catalogue part).
- `Tools/Automation/engine_client.py`; `Tools/MCP/` (`run.py` with venv re-exec, `engine_mcp/{server,connection,launcher,transcript}.py`: attach-instead-of-spawn via session files and the project lock, `editor_attach`, always-on transcript into `<Project>/Automation/BuildLog.jsonl`, compact tool schemas, `catalog.json`, `requirements.lock`, `tests/`); Setup.py venv creation and generated `.mcp.json`; `Tests/Automation/` suite and method-coverage counting.
- Skill `add-automation-method`.

**Acceptance**
- `"SceneEditCommand: 10,000 random operations undo to byte-identical JSON and redo to the final state"`; `"CompositeCommand: a failing child undoes executed children"`.
- Python: `test_batch_rollback_reports_failed_op`, `test_ref_substitution`, `test_dry_run_leaves_revision_unchanged`, `test_dry_run_writes_no_file_event_trash_or_provenance`, `test_dry_run_rejects_unsupported_op_with_failed_op`, `test_if_revision_conflict`, `test_bad_token_rejected_and_closed_after_three`, `test_http_probe_closes_socket`, `test_oversized_frame_closes`, `test_busy_watchdog_reports_phase` (via `debug.stall`), `test_meta_reports_new_warning`, `test_large_result_offloaded`, `test_enum_values_case_insensitive_and_echoed_canonically`, `test_launcher_state_allows_only_project_methods`, `test_second_editor_on_locked_project_exits_3`, `test_read_only_editor_denies_mutations`, `test_disconnect_cancels_pending_operations` (via a test-hook pending operation), `test_validate_fix_selected_ids_only`, `test_scene_open_dirty_requires_save_or_discard`, `test_provenance_records_method_request_and_transcript_line`, `test_upgrade_rewrites_and_records_provenance`.
- MCP: `test_launch_attaches_to_running_editor_with_automation`, `test_launch_reports_editor_already_open_without_automation`, `test_transcript_written_without_env_var`, `test_tool_schemas_are_compact`, `test_run_py_reexecs_into_venv`.
- `"Framing: random byte streams never crash the decoder"` (C++).
- MCP: the SDK client lists the catalogue tools without a running editor, launches a headless editor through `editor_launch`, calls `entity_create` and `scene_tree`; killing the editor makes the next call return `EditorCrashed`; the generated `.mcp.json` works with no `python` on `PATH`.
- Method coverage: every registered method has at least one Python test.

**Parallelization**: contract task freezes `Command.h`, `EditorContext.h`, `MethodRegistry.h`, param-struct conventions, the provenance format. A commands/history/SceneEdit/dry-run overlay, B protocol/transport/auth/watchdog/disconnect, C method handlers (split by domain file) + validator + provenance recorder, D Python client + MCP bridge (attach, transcript, compact schemas) + Python tests. Owner of `RegisterMethods.cpp`: C.

---

## M5 — Graphics foundation

**Scope.** §8.1, §8.4 (infrastructure), §8.11–8.14.

**Deliverables**: `Graphics/` (`VulkanDispatch.cpp` (process-level loader init), `GraphicsDevice` (null-checked `Result` wrappers for every NVRHI `create*`; `VK_EXT_device_fault` when available), `DeviceSelection` (pure; `shaderStorageImageExtendedFormats` and per-format storage checks, Bloom format fallback), `Swapchain` (dispatcher C entry points, `VkResult` state machine), `FramePacer` (`pollEventQuery` + bounded `vkWaitSemaphores` on the queue timeline, `GpuHang` after 10 s), `HostImageUpload` (Vulkan 1.4 `hostImageCopy` path with deferred release; staging fallback), `OffscreenTarget`, `Readback`, `RenderTargetPool`, `GpuProfiler`, `GpuResourceTracker`, `GpuDiagnostics` (device-lost flag from the message callback; `--gpu-inject-fault`), `ShaderLibrary`, `PipelineFactory`), the `App/FrameLoop.cpp` frame-boundary `vk::SystemError` catch, `Scripts/CompileShaders.py`, `Resources/Shaders/{Shaders.json, Shared/ViewConstants.h (projection kind, ortho extents), Common/*.slang, Passes/Triangle.slang}`, `ImGui/` (`ImGuiRenderer`, `ImGuiLayer`, `ImGuiGlfwImplementation.cpp`; `imgui.ini` under `user://` before a project opens), `Testing/ImageCompare`, `Tests/Source/Support/HeadlessGpuFixture`, golden infrastructure in `Test.py`; methods `viewport.screenshot` (clear/triangle scene) and `editor.screenshot` (ImGui demo window), registered at the M4/M5 merge with their Python tests (`Docs/Decisions/0009-m5-decisions.md` decision 33); test hook `ENGINE_VULKAN_LOADER` env var (non-Dist) to simulate a missing loader.

**Acceptance**
- `"DeviceSelection: scoring table"` (CPU only; incl. missing storage-format support and the Bloom fallback).
- GPU (synchronization validation on): `"GraphicsDevice: create and destroy with zero validation messages"` under API 1.4 and `--vulkan-api=1.3`; `"Readback: clear colour is exact"`; golden `Triangle`; `"Rasterizer: CCW triangle survives back-face culling"`; `"Swapchain: resize, minimize and out-of-date recover"` (windowed child process, timeout-guarded, out-of-date handled as a `VkResult`); `"GpuResourceTracker: live counts return to zero"`; `"ImGuiRenderer: texture create/update/destroy protocol"`; golden `ImGuiDemo` via `editor.screenshot` (replaced by `EditorDefaultLayout` in M10, ADR 0018); `"Texture upload: host-copy and staging paths read back identically"` (host copy reported as skipped with the reason when unsupported; the staging path runs under both caps).
- Fault injection: `--gpu-inject-fault=device-lost` and `=hang` exit 4 with a crash report (and, in the editor, an autosave); `=oom-texture` yields a placeholder plus diagnostic; a null `CreateTexture` never crashes.
- CPU: `"Shaders: LayoutsMatchReflection"`, `"Shaders: SharedStructsMatchReflection"`, `spirv-val` clean.
- `Editor` with `ENGINE_VULKAN_LOADER=missing` exits 3 with the loader message.

**Parallelization**: A loader/device/selection/creation wrappers/host image upload, B swapchain/present/frame pacing/fault handling, C shader pipeline (script, library, factory, reflection tests incl. image formats), D ImGui renderer, E readback/ImageCompare/golden harness/screenshot methods.

---

## M6 — Assets

**Scope.** §7 (except Environment, Audio and Script importers, which land in M8, M12 and M13).

**Deliverables**: `Asset/` (`AssetHandle`, `AssetRef` parsing, `AssetType`, `AssetMetadata` (incl. dependency metas), `AssetRegistry` + scan diagnostics, the `AssetManager` interface, `RuntimeAssetManager`, loaders per type, placeholders, `AssetDiagnostic`, `PakReader`, `PakMount`, built-in procedural meshes and textures, `EngineAssets.json`, `IEnvironmentBaker`, `IScriptDiagnosticsProvider`); `AssetPipeline/` (`EditorAssetManager`, `ImporterRegistry`, `AssetCache`, engine cooked cache (`bin/EngineCache`, `--bake-engine-assets`), `AssetWriter` (no-echo writes), `TextureImporter`, `GltfImporter` (dependency closure, URI rejection, `TEXCOORD_1`/`COLOR_0` diagnostics (imported since M23's `GltfImporter` version 2, ADR 0034 decision 9), standalone-texture reuse), `MaterialImporter`, `SceneImporter`, `PrefabImporter`, `FontImporter`, `PakWriter`, `AssetDependencyGraph`); hot reload via `PollingFileWatcher` with generation-checked jobs and `SceneChangedOnDisk`; `Renderer/GpuResourceCache` (mesh/texture upload only, through the M5 upload paths); commands `AssetEditCommand`, `AssetMoveCommand`, `AssetDeleteCommand`; methods `asset.*` (`asset.import` copies a glTF's dependency closure), `prefab.*`, `project.refreshAssets`, **`entity.bounds`** (moved here from M4, because it needs meshes); `Tests/Data/Generate/MakeGltfFixtures.py` (deterministic hand-built glTF fixtures: box, textured, normal-mapped with/without tangents, alpha modes, embedded/data-URI, external `.bin` + `.png`, `..` and `http:` URIs, `TEXCOORD_1` occlusion, `COLOR_0`, unsupported required extension); `Scripts/FetchAssets.py` and the committed default HDRIs + Inter font (approved in M0).

**Acceptance**
- `"GltfImporter: every fixture imports"`, `"GltfImporter: required Draco extension is rejected with a precise message"`, `"Importers: importing twice gives identical hashes"`, `"GltfImporter: reimport keeps sub-asset handles"`, `"GltfImporter: parent-escaping, absolute and http URIs are rejected"`, `"GltfImporter: TEXCOORD_1 and COLOR_0 raise their diagnostics"` (replaced in M23 by `"GltfImporter: a texture bound to TEXCOORD_2 is ignored with ASSET_UNSUPPORTED_UV_SET"` and `"GltfImporter: TEXCOORD_1 and COLOR_0 import into the attribute stream, and each map takes its UV set"`, ADR 0034 decisions 9 and 18), `"GltfImporter: an image with its own Texture meta is referenced, not duplicated"`.
- `"AssetRegistry: moved file keeps its handle"`, `"AssetRegistry: duplicate handle diagnostic and auto-fix"`, `"AssetRegistry: case mismatch diagnostic"`, `"AssetRegistry: dependency metas move and trash with their owner"`.
- `"HotReload: an editor write causes no echo reimport"`, `"HotReload: a stale job completion is dropped"`, `"HotReload: a changed open scene raises SceneChangedOnDisk and is not reloaded"`.
- `"AssetCache: corrupted entry is rebuilt"`; `"Pak: round trip"`, `"Pak: flipped byte is detected"`, `"Pak: writer is deterministic"`.
- `"AssetManager: missing texture yields the Missing placeholder and logs once"` (with `ExpectLog`).
- `"HotReload: changed texture swaps and bumps the version"`.
- Python: asset create/set/move/delete/undo, prefab create/instantiate/apply/revert/unpack, refresh after external write, `test_import_gltf_copies_dependency_closure`, `test_entity_bounds_world_aabb`.

**Parallelization**: contract task freezes `AssetManager.h`, `IAssetImporter.h`, cooked format headers, the dependency-meta format. A Asset core + registry, B texture/material/font importers, C glTF importer + fixtures generator, D caches (project, engine) + pak + PakMount, E commands + methods + hot-reload races + Python tests, F built-in meshes/textures.

---

## M7 — Walking skeleton

**Scope.** Edit → play → export → run, end to end, with minimal rendering (§5.6–5.7, §14 v0).

**Deliverables**: `Session/PlaySession` (serializer copy, the §5.7 step order incl. the step-0 interpolation snapshot, `TransformSystem::Update` before `PreStep`, transform/destroy flushes and empty physics/script/audio hooks, lockstep, seeded runtime UUIDs, state hash, `Simulation.MaxEntities` cap); `Scene/RenderExtraction` (interpolation with `InterpolationResetTag` rules, §5.2); `Renderer/RenderSnapshot` (NVRHI-free), `SceneRenderer` with prepass + forward Lambert (one directional light) + Linear tonemap; `Runtime/Source/Runtime/RuntimeApp` (app name from the manifest); `EditorCore/Export/Exporter` v0 (validate scenes, cook, paks with the **target configuration's** SPIR-V and **no environments yet** (they need M8's baker), copy Runtime + `Redist/*.dll`, manifest, smoke test); `Build.py` CRT copy; methods `play.*` (`play.step` with the 50 ms per-frame budget; `stateHash` in `play.state`/`play.step`), `input.inject`, `project.export`; headless non-lockstep throttle; `Engine/Automation/Methods` runtime subset skeleton; Runtime `--automation` (non-Dist).

**Acceptance**
- `"PlaySession: play then stop leaves the edit scene byte-identical"`; `"PlaySession: step order matches the documented sequence"` (instrumented hooks).
- `"Interpolation: script-moved entities interpolate; frame-phase writes, teleports and new entities do not"`; `"PlaySession: entity cap raises an error, never crashes"`.
- Python: `test_lockstep_600_ticks_render_last`, `test_play_step_respects_frame_budget_and_reports_state_hash`, `test_disconnect_releases_lockstep_and_pauses_play`, `test_headless_play_without_lockstep_is_throttled`, `test_tap_event_seen_once_pressed_and_released`, `test_export_tiny_project` (paks, exe, CRT DLLs present), `test_exported_user_data_folder_uses_manifest_name`, `test_exported_runtime_headless_exits_zero` (`--frames 120 --expect-no-errors`), `test_exported_screenshot_matches_editor` (ImageCompare), `test_export_is_deterministic` (two exports, identical paks), `test_runtime_missing_manifest_exits_3`, `test_runtime_automation_subset` (play.step + screenshot against the exported build).

**Parallelization**: A PlaySession + lockstep + play/input methods, B extraction + minimal renderer, C Runtime app + runtime asset manager, D Exporter + Build.py redist + export method.

---

## M8 — Renderer I (PBR, IBL, post)

**Scope.** §8.3 passes 1, 4, 7–12, 14; §8.5, §8.6, §8.9, §8.10 (debug draw, text).

**Deliverables**: forward PBR with material binding sets (push constants in the set-0 layout), light list and culling (`RENDER_LIGHT_LIMIT_EXCEEDED`), `EnvironmentBaker` + `EnvironmentImporter` (cooked bakes reused under `--renderer none`, `Unsupported` otherwise) + DFG LUT + SH9, built-in environments baked into the engine cache and added to `Engine.pak`, deterministic blue noise (`Renderer/BlueNoise.cpp`), skybox, tonemappers/exposure/dither, bloom (with the `RGBA16_FLOAT` storage fallback), FXAA, transparency, `DebugRenderer`, `TextRenderer`, debug-view specialization constants (Lit, Albedo, Normals, Roughness, Metallic, Emissive), CPU reference implementations in `Tests/Source/Support/RenderReference.*`, golden scenes in `Projects/FeatureTest/Assets/Scenes/Golden/`.

**Acceptance**: GPU oracle tests (furnace for BRDF, prefilter and SH; DFG vs CPU; prefilter vs CPU 16²; seam continuity; tonemapper curves at 1,024 points); goldens `MaterialGrid`, `IblOnly`, `Tonemappers`, `Bloom`, `AlphaModes`, `DebugDraw`, `Text`, `GltfFixture`; `"Pipelines: count matches the expected total"`; `"GpuResourceCache: live counts return to baseline after unloading a scene"`; `"HotReload: texture change re-uploads"`; `"BlueNoise: output hash matches the committed value"`; `"Shaders: RW texture image formats match the C++ formats"`; Python `test_environment_import_and_screenshot`, `test_renderer_none_environment_import_uses_cached_bake`, `test_export_with_renderer_none_uses_prebaked_engine_cache`.

**Parallelization**: A PBR forward + materials + lights + the DFG LUT (it depends only on the BRDF and is generated at device startup, not at import; ADR 0013 decision 7), B IBL baker + importer + skybox, C post (tonemap, bloom, FXAA, dither), D debug draw + text, E CPU references + golden scenes.

---

## M9 — Renderer II (shadows, GTAO, editor rendering)

**Scope.** §8.3 passes 2, 3, 5, 6, 13; §8.7, §8.8, §8.10 (picking, outline), §8.13 annotations.

**Deliverables**: CSM + PCSS + stabilization + cascade blending (generic frustum-corner fit for both projections), spot shadow atlas (`RENDER_SPOT_SHADOW_BUDGET`), projection-aware depth pyramid + GTAO (orthographic radius and view vector) + denoise + AO application, `EntityId` picking with async readback, CPU raycast (`scene.raycast`, `viewport.pick`), selection outline, grid, procedural icons, remaining debug views, per-pass `RenderStats` + `stats.get`, screenshot annotations, the snapshot's `PickTable` and `RenderViewFlags` (`Colliders` appends the collider visualization through `BuildColliderDebugDraw`, at the snapshot's alpha through `ColliderDebugDrawOptions::Alpha` so a running play view's wireframes sit on their interpolated meshes, and `AppendColliderDebugDraw`, `Docs/Decisions/0016-m8-m11-m12-integration.md` decision 3).

**Acceptance**: `"Shadows: cascade splits"`, `"Shadows: sub-texel camera move leaves the light matrix unchanged"`, `"Shadows: orthographic frustum corners fit"`, `"Projection: orthographic reverse-Z mapping and view-ray reconstruction"`, `"GTAO: screen radius for perspective and orthographic"` (CPU); GPU shimmer test; goldens `ShadowsNear`, `ShadowsFar`, `ShadowsOrtho`, `SpotShadows`, `GtaoOn`, `GtaoOff`, `GtaoOrtho`, `SelectionOutline`, `AnnotatedScreenshot`; `"Picking: returns the UUID at known pixels"`; `"Raycast: CPU ray hits expected triangle"`; Python `test_stats_report_pass_timings`, `test_viewport_pick_deterministic`. 1080p frame time logged (warning only).

**Parallelization**: A CSM/PCSS (both projections), B spot atlas, C depth pyramid + GTAO (both projections), D picking/outline/grid/icons, E CPU raycast + viewport methods + annotations + stats.

**Review corrections (M9/M10/M13 review; `Docs/Decisions/0021-review-fixes.md`).** Directional casters pancake per fragment in the shadow shader on every device (no Vulkan `depthClamp` feature; `DisableDepthClamp` keeps the extended-near fallback testable); the last cascade fades over the last 10% of the effective shadow distance; a light the shadow planners reject stays lit without shadows (warned once) instead of failing the render; the shadow pass keeps its caster constants and framebuffers per view. Blend surfaces use material AO only. Depth-tested debug lines (wireframe, grid, bounds) move toward the camera by eight pixel footprints so coplanar lines stay solid; the grid's spacing follows the camera's height or the orthographic size and its orthographic fade ignores view depth; wireframe edges are culled like the solid passes and budget drops are warned. Annotations travel in the snapshot's `AnnotationDraw`, so data views never show a session's debug lines; "selection" labels use the selection of the capture's target scene only. A `Gpu` error creating a debug view's pipelines is `FatalError(OutOfMemory)` again (`--gpu-inject-fault=oom-specialization` reaches it). The M9 goldens follow the documented `--update-golden` workflow. Added acceptance: `"Shadows: a caster crossing the near plane keeps its exact depth per fragment"`, `"Shadows: the final fade covers the last tenth of the effective shadow distance"`, `"ShadowPass: steady-state records create no GPU objects"`, `"SceneRenderer: transparent surfaces ignore the GTAO of the opaque surface behind them"`, `"SceneRenderer: statistics list the enabled passes in the fixed pass order"`, `"DebugRenderer: depth-tested lines on a coplanar sloped surface stay continuous"`, `"EditorOverlay: grid spacing follows the camera height and orthographic size, never the far plane"`, `"Wireframe: masked blended mirrored and double-sided meshes keep geometric edges and solid picking"`, `"DebugViews: AO shows the GTAO pass's denoised and depth-aware upsampled output per pixel"`.

---

## M10 — Editor UI

**Scope.** §12.2, §12.4, autosave/recovery (§4.13).

**Deliverables**: `Editor/Source/Editor/` (`EditorApp`, `EditorLayer`, dockspace layout, every panel in §12.2 incl. the "Allow AI automation" preference and the `SceneChangedOnDisk` banner, `EditorCamera`, `GizmoController` (logic, separate from ImGuizmo calls), inspector drawers (incl. `Map` and `Variant`), thumbnails, `ProjectLauncher`, `Icons.cpp` (procedural vector icons), Basic3D template), `EditorCore/Autosave` (CPU only), methods `viewport.camera|frame|setOptions`, `editor.state`, `project.open {recover}`.

**Acceptance**: `"GizmoController: a drag produces one merged undo step"`; `"CommandHistory: UI and agent commands interleave in one history"`; golden `EditorDefaultLayout` (`editor.screenshot`, headless null platform); Python `test_autosave_and_recovery_after_kill`, `test_basic3d_template_validates_clean`, `test_thumbnails_generated_headless`, `test_attach_to_windowed_editor_with_automation_allowed` (a windowed `--renderer none` editor whose only opt-in is the saved preference) and `test_attach_to_headless_editor_with_automation_allowed` (the headless null-platform editor with the preference set; headless editors always listen, so only the windowed case proves the preference opts an editor in); windowed manual smoke checklist executed by the developer is *not* a gate (all gates are automated).

**Parallelization**: A dockspace + hierarchy + inspector, B viewport + camera + gizmo, C content browser + thumbnails + launcher + templates, D console/diagnostics/settings/automation/undo panels, E autosave/recovery + methods.

**Product design refinement (ADR 0020, before M14).** The product owner requested a full UI redesign after the functional M10 delivery. Apply Architecture §12.5: shared typography and style, a deliberate workspace, human-readable property editing, scene/asset browsing and consistent supporting panels. Review actual populated, empty and play states at multiple sizes/scales, exercise their editing flows and deliberately review golden candidates. The existing functionality, undo and automation gates remain required; UI code may be replaced to satisfy the design.

---

## M11 — Physics

**Scope.** §9.

**Deliverables**: `Physics/` (`PhysicsEngine` (process level, from `ProcessContext`), `PhysicsWorld`, `PhysicsLayers` filters (Sensor–Static and Sensor–Sensor excluded), `Shapes` (only through `ShapeSettings::Create`; `IsValidScale`; compound sub-shape user data → collider entity), `ContactBuffer`, `Queries` (collider and body entities in hits, body and collider bounds), `CharacterController` (inner body + `CharacterContactListener`)), `Scene/PhysicsSystem` (composition rules incl. shared static compounds and implicit sensor bodies, `EnhancedInternalEdgeRemoval`, pre/post step, canonical write-back, sorted event dispatch interface consumed by scripting in M13, synthesized exits at destroy/disable flushes), `Scene/PhysicsComposition` (the composition rules, one function shared by the session, the validator and the visualization), `Scene/PhysicsValidation`, collider debug draw (edit and play; `Scene/ColliderDebugDraw`), Simulate mode, `physics.bodyInfo` (`Automation/Methods/PhysicsMethods`), `PHYSICS_*` validation codes incl. `PHYSICS_ADJACENT_STATIC_BODIES`, `PHYSICS_DYNAMIC_TRIGGER`, `PHYSICS_ALL_DOFS_LOCKED`, `PHYSICS_INVALID_SHAPE`, `PHYSICS_LIMIT_EXCEEDED`, the shared test support `Tests/Source/Support/PhysicsTestScene`.

**Acceptance**: every test listed in §9.7 (`"Physics: state hash identical with 0, 1 and 8 Jolt threads"`, `"Physics: 200-body pile hash equals the committed constant"` (identical in the Debug and Release unit runs), `"Physics: contact event order identical across runs"`, `"Physics: trigger detects a sleeping body"`, `"Physics: trigger detects a character through its inner body"`, `"Physics: CCD prevents tunnelling at 200 m/s"`, `"Physics: kinematic platform carries a resting box"`, `"Physics: destroy inside a contact callback is safe"`, `"Physics: sphere rolling across 20 boxes of one compound keeps |vy| < 0.05"`, `"Physics: compound contact names the child collider"`, `"Physics: destroying or disabling a partner synthesizes exits"`, `"Physics: Transform write in OnFixedUpdate teleports the body in the same tick"`, `"Physics: invalid shapes, all-DOF-locked and Dynamic-trigger bodies give diagnostics, never asserts"`, …); Python `test_simulate_mode_ball_falls`, `test_body_info_reports_contacts`, `test_validate_reports_adjacent_static_bodies_and_fix_adds_parent_body`.

**Parallelization**: A engine/world/shapes/layers/filters, B PhysicsSystem composition + sync + events + synthesized exits, C queries + bounds + character controller with inner body, D debug draw + methods + validation.

---

## M12 — Audio

**Scope.** §10.

**Deliverables**: `Audio/` (`AudioEngine`: `ma_engine` always device-less, an engine-owned `ma_device` whose callback reads the engine, device re-creation on notifications, simulation-time pulls while lockstep or a test run owns time, no-threading resource manager in test and headless modes, capture buffer for `Test.CaptureAudio`; `AudioVfs`, `AudioTypes`, `AudioDecoder`, voices, groups, `SoundSynth`), `Asset/AudioClipData`, `AssetPipeline/AudioImporter`, `SoundEffectImporter`, built-in `.sfx` presets, `Scene/AudioSystem` (`AUDIO_MULTIPLE_PRIMARY_LISTENERS`; `PlayOneShot` defaults), asset-browser preview hook (`EditorCore/Audio/AudioPreview`), `audio.stats`, `asset.create {type: SoundEffect}`, the format fixtures' generator `Tests/Data/Generate/MakeAudioFixtures.py`.

**Acceptance**: §10.4 tests; `"AudioEngine: a stopped Null-backend device is re-created and the voice cursor is unchanged"`; `"AudioEngine: three failed re-creations leave the engine device-less with one warning"`; `"AudioEngine: lockstep pulls exactly 800 frames per tick and the device reads nothing"`; `"AudioEngine: streamed playback captured twice is bit-identical"`; `"SoundSynth: presets hash to committed values"`; Python `test_sound_effect_create_and_play_in_lockstep` (voice visible in `audio.stats`).

**Parallelization**: A engine + VFS + device ownership + time ownership, B synthesizer + importers + presets, C AudioSystem + components + methods.

---

## M13 — Scripting

**Scope.** §11 (incl. §11.10 test scripts), plus `script.*`, `play.waitFor`, `input.record|replay`, `test.run`.

**Deliverables**: `Scripting/` (`ScriptEngine`, `TrackingAllocator` (soft limit + headroom, second-breach stop), `Sandbox` (DetMath-rebound `math`), `LoadTimeVm` (pure standard libraries, `Script`/`Field`/`Color`/`Quat`/`Math`/`Test.Suite`, load-time `require` with a shared budget), `RequireResolver`, `Watchdog` (nested callbacks inherit the deadline), `ScriptApiRegistry` (`Module(...).Function`, `Type(...).Method/Property/Operator/Constructor`, string-enum value counters, `RunModes`), `LuaHelpers` (finite checks, `ProtectedCall`, `ProtectedResume`), `Bindings/{Script,Entity,Components,Scene,Input,Time,Physics,Audio,Assets,Task,Random,Math,Quat,Color,Debug,Log,Application,Test}.cpp`, `TaskScheduler` (yield rule), `ScriptError`), `Testing/FeatureTestRunner` core (suite collection, sequential case threads, timeouts, isolation, quit handling, filter, result schema; §11.10), `Session` replay recorder/player (tick-0 recording, capture of all applied input, header with scene handle, parameters, version and final hash), `AssetPipeline/ScriptImporter` (kinds, require edges in the dependency graph, `IScriptDiagnosticsProvider`), `AssetPipeline/ReplayImporter` (precompiled `Expect` bytecode), script field drawer, hot reload (module patching with dependents, chain rollback, deferral in deterministic sessions), `EditorCore/Scripting/ScriptTypeChecker.cpp`, `Engine.d.luau` generator, script templates (Behaviour, Module, Test) with type-checked fixtures, `SCRIPT_*` (incl. `SCRIPT_NOT_A_BEHAVIOUR`), `TEST_SUITE_INVALID` and `INPUT_UNKNOWN_ACTION` codes, skills `add-script-api`, `luau-gameplay` (class pattern, cast idiom, yield rule, load-time VM, follow-camera idiom); from M12 (ADR 0015 decisions 5 and 12): `PlaySessionSpecification::OwnsAudioTime` set by the hosts for every suite and replay session and verified by the FeatureTest runner (`Docs/Decisions/0021-review-fixes.md` decision 82), a decision on deterministic decoding of test runs in windowed editors, and `Audio.SetGroupVolume`/`GetGroupVolume` bound through `PlaySession::GetAudioSystem`.

**Acceptance**
- `"ScriptApi: every registered function, method, property, operator and constructor has a test"` (registry vs test registry); `"Callbacks: order and phases match §5.7"`; `"Sandbox: escape suite"`; `"Watchdog: infinite loop raises timeout"`, `"Watchdog: no error raised from a GC interrupt"`, `"Watchdog: OnCreate inside Instantiate inherits the outer deadline"`; `"Allocator: soft limit raises a script error and the VM stays usable"`, `"Allocator: second breach stops the session with a structured error"`; `"Errors: location, traceback and instance disabling"` (callbacks and resumed threads); `"Tasks: Task.Wait in OnStart raises the documented error"`, `"Tasks: Task.Wait inside Task.Spawn resumes at the expected tick"`; `"LoadTimeVm: a multi-file require graph imports within one budget"`, `"LoadTimeVm: engine API at module top fails with a located message"`, `"ScriptImporter: Board.luau change re-extracts Game.luau"`; `"HotReload: instance state survives"`, `"HotReload: editing a required module updates dependents"`, `"HotReload: deferred while lockstep owns time"`; `"TestRunner: cases run sequentially as threads with per-case timeouts"`, `"TestRunner: scene restarts between suites"`, `"TestRunner: quit ends the suite and honours ExpectQuit"`, `"TestRunner: filter matches suite/case"`; `"Bindings: NaN and Inf are rejected with located errors"`; play-session fuzz (10,000 seeded calls, no crash, no assert, nothing invalid reaches Jolt); `"TypeChecker: fixtures report expected diagnostics"` (templates, every Field kind, cast idiom, test suite, seeded mistakes); `GenerateDocs.py --check` clean for `Engine.d.luau`.
- Python: `test_script_write_returns_diagnostics`, `test_wait_for_predicate`, `test_record_requires_tick_zero`, `test_record_captures_test_inject_and_parameters`, `test_record_and_verify_replay`, `test_replay_strict_hash`, `test_test_run_record_writes_replay`, `test_runaway_script_busy_watchdog`, `test_test_run_reports_failures_with_locations`, `test_entity_update_rejects_non_behaviour_script`.

**Parallelization**: contract task freezes `ScriptApiRegistry.h`, `LuaHelpers.h`, proxy interfaces, the test result schema and the replay header. A VM/sandbox/load-time VM/require/watchdog/allocator, B binding layer + Entity + component proxies + shortcut rule, C API modules (two engineers, split by binding file), D tasks + callbacks + errors + hot reload + importers, E test runner + replay recorder/player + methods, F type checker + d.luau + templates + fixtures. Owner of `RegisterBindings.cpp`: B.

---

## M14 — FeatureTest and documentation

**Scope.** §15.5–15.6, generated reference, complete skills.

**Deliverables**: `Testing/` coverage gates 1, 1b, 2–9 with per-mode evaluation and the cross-mode union merge in `Test.py` (§15.6), the `feature` stage and the `determinism` stage over the Debug and Release editors (§15.1 T3d; ADR 0022 decision 7), seeded-gap fixtures (`Tests/Data/CoverageGaps/`, one per gate and, for the per-mode gates, one per mode), validation fixtures for every code (`Tests/Data/Validation/`), `Projects/FeatureTest` (scenes per §15.5, incl. `Timing.scene` with a scripted clock, `Formats.scene` with `Assets/Formats/`, runtime-fault-only `Errors.scene` with suite overrides, `QuitApp.scene`, and `Determinism.replay` with its committed hash; produced by committed batch scaffolds `Projects/FeatureTest/Scaffold/*.jsonl`; suites under `Assets/Tests/` bound through `Testing.Suites`), format fixture generators (`Tests/Data/Generate/MakeFormatFixtures.py` for the first-party formats no earlier generator writes, `.jpeg` in `MakeTextureFixtures.py`; ADR 0022 decision 16) and the approved FLAC/MP3/OTF fixtures, compile/type error fixtures (`Tests/Data/Scripts/Errors/`), the settings observation test over `AllSettings.eproj` (gate 8), `GenerateDocs.py` (Components, ScriptAPI, Automation, Validation, FileFormats, schemas, MCP catalogue), doc-example type checking with stub modules, skills `add-component`, `golden-images`, `game-building` (incl. the autopilot workflow and replay re-recording), `game-debugging` completed.

**Acceptance**: `Editor --headless --project Projects/FeatureTest --run-tests` exits 0 with every editor-mode gate green, in Debug and Release; the `Timing` suite passes with 0, 1, 2 and 5 steps per frame; `Determinism.replay` matches its committed hash in both editor configurations; each seeded-gap fixture makes exactly its gate (and mode) fail and names the gap; `GenerateDocs.py --check` clean; every Luau example in the docs type-checks; the automation-method gate is green.

**Parallelization**: A gates + per-mode evaluation + merge + gap fixtures + feature and determinism stages + scaffold runner, B FeatureTest scenes/suites for rendering, physics, audio, formats, C scenes/suites for scripting API, callbacks, prefabs, input, timing, errors, D docs generation + skills + validation fixtures + settings test. The contract, file ownership and data formats are in `Docs/Decisions/0022-m14-contract.md`.

---

## M15 — Export, hardening: engine + editor complete

**Scope.** §14 complete, the three-mode FeatureTest and the `determinism` stage's exported Release and Dist runs (§15.8; the editor runs land in M14), T6 hardening, the completion gate.

**Deliverables**: exporter validation complete (incl. `--renderer none` with cooked bakes and `TEST_SUITE_INVALID`), notices generation, `Platform/ResourcePatcher` with `Platform/Windows/ResourcePatcherWindows.cpp` (icon group + `VS_VERSIONINFO` from `Export.Icon/Version/Company`), macOS bundle (rpath, `Info.plist`, `.icns`) and Linux RPATH code paths (generation-checked), Dist map-file check, **testing exports** (`project.export {testing: true}`, `--testing`: `"Testing": true` manifest, `Assets/Tests/**` always included, replays cooked with precompiled expectations, `Testing` settings in the TOC), the Dist-resident replay player and test-mode semantics (`Debug.Break` counted no-op, `Application.Quit` ends the suite, EditorOnly members excluded), the `export` CI stage and the exported runs of the `determinism` stage, MSVC ASan option and stage, long fuzz stage (incl. the play-session binding fuzz), 10k-frame soak per FeatureTest scene, portability stage with clang-cl when available, perf capture to `bin/TestResults/Perf.json`.

**Acceptance**: the testing export of FeatureTest passes `--feature-test` in **Release and Dist**, with every gate green **per mode** (§15.6), and the merged union over editor, Release and Dist covers every registered entry; each per-mode seeded-gap fixture fails as expected; the `determinism` stage shows identical final state hashes for `Determinism.replay` and every FeatureTest replay across Editor Debug, Editor Release, exported Release and exported Dist, equal to the committed values; `"Export: resources carry the project icon, version and company"`; `"Export: user data goes to the manifest Name folder"`; `"Dist: map file contains no automation, Analysis, ImGui or AssetPipeline symbols"`; ASan run of unit + feature suites clean; soak memory growth < 1%; fuzz stage (1M mutations per reader) clean; full `CI.py --milestone` green including `hardening`; a completion review checks every section of `Docs/Architecture.md` against the code and records any deviation as an ADR.

**Parallelization**: A exporter + packaging + resources + notices, B testing exports + Dist replay player + three-way FeatureTest + exported determinism runs, C hardening stages (ASan, fuzz, soak), D portability + perf capture (plus the Dist map check and stripping and the Runtime's F1 overlay). The contract, file ownership, data formats and stage definitions are in `Docs/Decisions/0024-m15-contract.md`.

---

## M16 — Breakout dry run (time-boxed)

**Scope.** Exercise the agent workflow before the required demos. Time box: this milestone ends after at most 4 working sessions, whatever the polish of the game. The Linux and macOS catch-up that ADR 0024 decision 20 scheduled before M16 (the GitHub Actions failures of the M15 milestone commit, a macOS run of an exported bundle, the catch-up items of `Docs/Decisions/0025-m15-completion-review.md` decision 15) is deferred until the product owner asks for it; remote CI stays informational and non-blocking, and first-party code stays portable (ADR 0011; `Docs/Decisions/0026-m16-contract.md` decision 1).

**Deliverables**: `Scripts/AuditProvenance.py` (Architecture §13.12, §2.3), and the `games` suite of `Scripts/Test.py` and stage of `Scripts/CI.py` (§15.1 T5, §15.8), both listed as not available until then; M16's acceptance and M17's and M18's run them (ADR 0025). `Tests/Projects/Breakout` built by an agent through the MCP bridge only (paddle, ball with physics, brick grid from a prefab, score text, lives, synthesized sounds, win/lose); its committed `Automation/BuildLog.jsonl` and `Automation/Provenance.json`; one test suite and one replay recorded from tick 0; a friction list resolved as engine changes (methods, hints, docs, skills), each with tests. The dry run also exercises the operational rules once: attaching to an already-open editor, one `project.upgrade` after an engine change that alters canonical output, and one replay re-recording.

**Acceptance**: `AuditProvenance.py --project Tests/Projects/Breakout` passes from a fresh clone (nothing read from `Library/`); its suites and replay pass in `Test.py --suite games`, and the replay's final hash is identical in the editor and the Dist export; `project.validate` clean; Dist export smoke exits 0; every friction item is closed or recorded as an ADR.

**Parallelization**: one agent builds the game; engineers fix friction items in parallel in their owning modules. The contract, the audit, games-suite and editor-gap streams that precede the build, the friction list, the time box and the record of the operational rules are in `Docs/Decisions/0026-m16-contract.md`.

---

## M17 — Tetris (built through automation)

**Scope.** §13.11. Built by an agent in a fresh `Projects/Tetris` using only MCP tools (scripts through `script.write`).

**Features**: 10×20 visible well (22 rows), 7 tetrominoes with SRS rotation and wall kicks, 7-bag randomizer, gravity by level, soft drop, hard drop, lock delay, DAS/ARR, ghost piece, hold, next preview, line clears with scoring 100/300/500/800 × level, levels every 10 lines, game over and restart, HUD texts, synthesized sounds, PBR look with soft shadows, GTAO, bloom.

**Acceptance**
- `Testing.Suites` green: `Board.test.luau` (empty scene: kicks at both walls and floor, 1–4 line clears and scores, 7-bag yields each piece once per bag, top-out ends the game, hold swaps once per piece) and `Tetris.test.luau` (bound to `Main.scene`: integration cases driven by `Test.InjectAction`).
- `Opening.replay` and `LineClear.replay`, recorded from tick 0, verify with `strictHash`; replaying twice gives identical final state hashes: the builder's two `input_replay {verify: true, strictHash: true}` runs of each replay report the same `stateHash` in the transcript, and the games stage's three strict plays (the Debug and Release editors and a testing Dist export) each equal the committed `FinalStateHash` and each other, so the hashes are identical in the editor and in a testing Dist export.
- `StartScene` and `Export.BuildScenes` set; `project.validate` clean; Dist export smoke (`--frames 300 --expect-no-errors`) exits 0; the GTAO, soft shadows and bloom look is checked on screenshots from the orthographic camera, attached to the milestone review.
- `AuditProvenance.py --project Projects/Tetris` passes from a fresh clone against the committed `Automation/Provenance.json` and `Automation/BuildLog.jsonl`.

**Parallelization**: the game is built by one agent. Engine fixes discovered during the build land as separate changes by module owners.

---

## Program setup (before phase 1)

**Scope.** The tooling that parallel milestones need, on one setup branch landed on main before phase 1 forks (`Docs/Decisions/0028-backlog-program.md` decision 16; the plan's §3.3). It is not a phase: no pause follows it. Its gate is `CI.py --require-clang-cl` instead of PreCommit, plus `Hardening.py --steps asan-generate,asan-build`.

**Deliverables**
- The shared prebuilt vendor-library cache, keyed by the ABI-relevant defines, each library's source pin and premake build settings (floating-point flags, Jolt's instruction set, the sanitizer), the toolset and the configuration, with separate ASan and clang-cl entries published atomically; `CheckBuildConfig.py` verifies each cached entry's recorded flags.
- Machine-wide locks in the git common directory: a counted build lock in `Build.py` (one uncapped build, or two capped, each held to its jobs through MSBuild's project and compiler counts), a GPU lock for the GPU suites, `Scaffold.py`, `--update-golden`, `Perf.py`, `Hardening.py`, `Export.py` when it renders or smoke-tests, and the MCP bridge while it owns a rendering editor, and an exclusive gate lock in `CI.py` that `Build.py`, `Test.py` and the bridge's editor launch wait on.
- The fuzz step's shards and timeout sized from per-target costs measured in its JUnit report (its timeout is its budget since phase 12's landing, `Docs/Decisions/0085-phase-12-setup.md`, the landing's amendment, "The fuzz step's timeout"); every reader of external input keeps ADR 0024 decision 14's 1,000,000 mutations. `Scaffold.py` refuses a duplicate IdSeed.
- The gate scope in the scripts' own texts: `CI.py`'s module docstring, `--milestone` help text and not-run note name ADR 0028 decision 12's rule; the contract-mode texts (`CONTRACT_MODE_NOTE` and `CONTRACT_FLAG_HELP` in `Scripts/Lib/scripts.py`, `PreCommit.py`'s docstring, the help of `Lint.py --allow-contract-stubs` and `Test.py --allow-skips`) describe contract mode as a contract checkpoint's targeted runs; the failure messages that cite "Roadmap M16 to M18" or "M17 and M18" cite "Roadmap M16, M17, M25 and M27" and "M17, M25 and M27", with their tests.
- `entity.destroy` and the editor's Delete refuse a prefab member that is not an instance root in the edit scene, with the hint to deactivate it or unpack the instance; `prefab.create {replaceWithInstance: true}` refuses such a member too.
- `.github/workflows/ci.yml` runs only when started by hand (`workflow_dispatch`), and its header comments say so.

**Acceptance**
- A fresh worktree links the cached vendor libraries; an entry built with other defines, flags or toolset is refused, and `CheckBuildConfig.py` reports an entry whose recorded flags differ.
- A second uncapped build, a second GPU run (a rendering editor the bridge launches included), and a build or test during `CI.py` wait or refuse with a message naming the holder.
- `ci.yml`'s only trigger is `workflow_dispatch`, and its header comments say that it runs only when started by hand, that its results are never read and that Windows is the only verified platform.
- The fuzz step's minimum shard count and timeout follow the measured per-target costs (its timeout is its budget since phase 12's landing); a duplicate IdSeed is refused.
- Deleting a prefab member is refused with a hint, and its regression test fails before the fix.

**Parallelization**: streams on the setup branch; after its gate the lead provisions the worktree slots (each created once, `Setup.py`, a first build).

---

## M18 — Renderer foundations, device-loss recovery and native dialogs

**Scope.** Phase 1. The renderer split into stages with frozen hooks, the 2D primitives and output stage that phase 2 builds on, golden tooling, device-loss recovery, and native file dialogs on Windows (`Docs/Decisions/0028-backlog-program.md` decisions 4, 5, 6 and 10; the plan's waves W18.1 to W18.4). No toolchain bump: the program stays on Vulkan SDK 1.4.350.0 and slangc 2026.8 (ADR 0028 decision 3). This lifts the §1.2 non-goal on native file dialogs, on Windows. Its milestone end runs `CI.py --require-clang-cl`; M20's gate hardens phase 1 (ADR 0028 decision 12).

**Deliverables**
- The renderer split: `SceneRenderer` in stage functions; a per-pass declaration {Name, PipelineCount, Programs, stats position, targets} with one `CreatePipelines` entry that startup, reload and recovery all call; a GPU-zone hook at each stage boundary; data-driven stats and pipeline counts. Shader hot reload (`shaders.reload`) through the frozen entry; material binding sets kept across view exits.
- GPU diagnostics: the `GpuResourceTracker` lifetime log, a debug-heap GPU step, GPU zones and `profiler.capture`; the per-frame arena measured; the GPU-suite crash follow-up (20 gpu-suite runs at both API caps under the debug heap, overnight under the GPU lock).
- The 2D primitives and the output stage: the QuadBatcher with 9-slice expansion, `QuadVertex.h`, point and linear samplers; a scene resolution separate from the view with an integer upscale (point sampling, letterbox) and the view-to-scene pixel mapping for picking, rays and capture; game Text and a reserved UI slot at scene resolution before the upscale, the editor overlays after it; UI laid out and hit-tested in scene pixels; a 2D colour path that leaves sprite texels unchanged; the SpriteSheet asset (frames, pivots, 9-slice borders and clips as data) with its fuzz target.
- Golden tooling: the device-class check and rename procedure, FeatureTest's 24 golden files regenerated with provenance through one recorded editor run, and golden scaffolds in `Scaffolds.json` for later golden scenes.
- Device-loss recovery: the recreation protocol through `CreatePipelines`, the placement rule, the recovery sequence (autosave first in the editor; tear down in §8.14 item 4's order; score devices again; re-mirror from cooked bytes; recreate pipelines), a `GpuDeviceLost` event (`events.read`) and the `deviceLosses` counter (`stats.get`), and a shared loss-test helper; driver-reset hangs recovered after a second bounded wait; out-of-memory after startup trimmed and retried, then only the request fails; the fault injections `device-lost` (now recovered), `device-lost-unrecoverable`, `hang-reset` and `oom-rendertarget`, `oom-pipeline`, `oom-swapchain` (each also `-persistent`); §8.14 items 6 to 8 rewritten and the cases that stay fatal recorded in Backlog §6.
- Native file dialogs on Windows through nativefiledialog-extended's Windows backend, behind a FileDialog API with an injectable backend for tests; the ImGui picker stays the fallback; M18's ADR exempts the dialogs as presentation. Windows backends only (rule 1): no Linux or macOS backend is written, and there the native backend returns `ErrorCode::Unsupported` and the API falls back to the ImGui picker.

**Acceptance**
- All 25 goldens and every GPU test are unchanged by the split (against main at the setup commit). A broken shader keeps the old pipelines, and a fixed one swaps in without a restart. A material that re-enters the view makes no new binding set. `profiler.capture` writes one Chrome trace with CPU and GPU zones.
- FeatureTest's 24 golden files have `Provenance.json` entries from one recorded run. A device class without goldens next to a same-vendor class that has them is reported, not silently smoke-tested. The GPU-suite crash is fixed with a regression test, or its Backlog row stays open with the 20 runs' evidence. The arena is adopted if it saves at least 2% of the frame's CPU time, otherwise closed with the numbers.
- An integer-scale QuadBatcher draw reads back its source texels under both API caps, and a 9-slice draw matches its CPU reference. At scale 3, picking and capture map view pixels to scene pixels, game Text draws before the upscale and the editor overlays after it, and the 2D colour path leaves texels unchanged. A SpriteSheet cooks byte-identically in the Debug and Release editors.
- After an injected loss, the editor and the Runtime keep running; a screenshot after recovery is byte-identical to one taken before; a replay with a loss injected mid-play keeps every checkpoint hash; tracker counts return to their pre-loss values; synchronization validation stays clean. An injected driver-reset hang recovers like a loss. Injected out-of-memory recovers with a byte-identical screenshot, and a persistent one fails only its request. A hang with no loss report, the unrecoverable loss and out-of-memory at startup still exit 4 with a crash report and an autosave.
- The FileDialog API returns a path through the injected backend, and the ImGui picker stays the fallback headless, without a native backend and on Linux and macOS.

**Parallelization**: W18.1 has a contract (the stages, the per-pass declaration and `CreatePipelines`, the GPU-zone hook, the allocator parameter, the output stage, the QuadBatcher, the SpriteSheet asset, the FileDialog API, the `shaders.reload` and `profiler.capture` stubs) and streams A stages and material sets, B hot reload, C diagnostics, F QuadBatcher and output stage, S SpriteSheet, G dialogs, E coverage. W18.2 has none: golden tooling, then the crash runs and the arena decision. W18.3 (the recreation protocol) and W18.4 (hangs and out-of-memory) each have a contract.

---

## M19 — Automation, export, Luau and the native module

**Scope.** Phase 1. The automation the builders need, replay v3, export pruning and compression, the Luau compiler out of Dist, `stb_truetype.h`, the per-game native module on Windows and the carried character (`Docs/Decisions/0028-backlog-program.md` decisions 4, 6 and 10; waves W19.1 to W19.3, one contract). This lifts the §1.2 non-goal on native gameplay modules, on Windows. Its milestone end runs `CI.py --require-clang-cl`; M20's gate hardens phase 1 (ADR 0028 decision 12).

**Deliverables**
- Replays at format v3 with a start fingerprint; verification of event-free `input.record` recordings and of teardown errors; `test.run {record, expect}`; the input check's final-hash warning; duplicate `.eproj` stems and Names refused; reading a replay's events through automation; entity paths in component data; named `$ref`; kept screenshots; the builder-side Dist hash check (`project.export {featureTest}`); the soak renders each scene's game view; build versioning.
- Export: `Engine.pak` built-ins pruned; opt-in `Game.pak` reachability pruning (`Export.PruneUnreferenced`, every importer filling `Import.Dependencies`, the literal `Assets.Load` scan); pak compression with the vendored stb deflate and an inflate fuzz target.
- The Luau compiler out of Dist through a first-party require in every configuration; `FontImporter` on a separately vendored `stb_truetype.h`.
- A per-game native C++ gameplay module in `<Game>/Native/`, statically linked into exports, with editor-only hot reload, read access to the latched step input, the `native.*` methods and the user-only "Allow native code" preference; a native test game under `Tests/Projects` that holds no Script, Prefab, PrefabLink, PostProcess or physics component (ADR 0028's phase-1 ledger, so no later re-record touches it), built in one bridge session. Windows backends only (rule 1): the native build, the editor's shared-library load and hot reload, and the export of a game with `Native/` have a Windows backend only; on Linux and macOS no dlopen or native-build path is written, and `native.*` build and load, and exporting a game that has `Native/`, return `ErrorCode::Unsupported`.
- InheritGroundVelocity: a character carried by moving ground (opt-in).

**Acceptance**
- Every committed replay is at v3 with its hash unchanged, and a changed component, script or material is named by the failure. The hashes the builder sees from the testing Dist export equal the games suite's Dist half.
- The Dist map holds no `Luau::compile`, `BytecodeBuilder` or `extractLuauConfig` symbol, and every replay verifies at its committed hash; compressed paks are byte-identical from the Debug and Release editors; a pruned export of each demo passes its smoke test, and a computed `Assets.Load` path is named by validation.
- A native component hashes identically in Debug, Release and Dist; the provenance audit covers the module's sources; an export with the module passes the games suite's three halves; native build and load are refused while the preference is off, and on Linux and macOS with `ErrorCode::Unsupported`.
- A carried character moves v·t.

**Parallelization**: W19.1 has the contract (replay v3, the resolver and the entity-path text shared with M20, export, the first-party require, `stb_truetype.h`, the native API, InheritGroundVelocity) and streams for recording verification, replay v3 and `games.py`, batch addressing, export, screenshots and soak, the Dist self-check, the carried character, the native build and the native registration; W19.2 adds pak compression, pruning, the first-party require, `stb_truetype.h`, hot reload and the native coverage. After W19.2 the native test game is built in one bridge session, and W19.3 fixes its friction (`Docs/Decisions/0030-m19-contract.md`, "Integration of W19.3").

---

## M20 — Scene model and physics semantics

**Scope.** Phase 1, landing last. Physics and session semantics with the watch items, deleting prefab members and live nested prefabs, multiple open scenes and multiple scripts per entity (`Docs/Decisions/0028-backlog-program.md` decision 4; waves W20.1 and W20.2). This lifts the §1.2 non-goals on live nested prefabs, deleting prefab members and multiple scripts per entity. Its milestone end runs `CI.py --milestone`, phase 1's hardened gate, on the merged tree of M18, M19 and M20 (ADR 0028 decision 12).

**Deliverables**
- Physics and session semantics: the speculative-contact watch item reproduced first and fixed if it reproduces; callbacks to compound child colliders; reading an entity pending destruction; `Scene.Reload` and `GetCurrent`; a faster serializer Play copy.
- Prefabs: deleting prefab members as a recorded RemoveEntity override (replacing the setup's refusal), live nested prefabs, the `prefab.apply` level, an additive PrefabLink key.
- Multiple open scenes, with an optional scene target on every scene-addressing method; multiple script components per entity (Script as an ordered list).
- At its merge, M18's device-loss sites and M19's entity resolver adapted to multiple open scenes and scene targets; one bridge re-record of the demos.

**Acceptance**
- The speculative-contact reproduction fails before its fix. Event order is equal at Jolt thread counts 0, 1 and 8. `Scene.Reload` keeps the played copy. The Play copy's time is measured against the 30 ms budget.
- A deleted prefab member stays deleted after an update; inner prefab edits propagate and cycles are refused; Breakout changes only through M20's one recorded upgrade and re-record.
- Undo and autosave are isolated per open scene, and transcripts without scene targets behave as before; a prefab update rebuilds every open scene; an injected device loss with two open scenes autosaves both and recovers both views; a batch `$ref` and an entity path resolve in the targeted scene.
- Script callback order, slot included, is identical in all four runs (the Debug and Release editors, the Release and Dist exports), a fault stays in its instance, and every replay verifies.

**Parallelization**: W20.1 has a contract (the contact sort key, the pending enter, `Scene.Reload`, the pending-destruction rule, RemoveEntity, nested override paths, the PrefabLink key, the apply level); its prefab stream is split into A1 (RemoveEntity) and A2 (nested prefabs, after A1). W20.2 has a contract (multiple scenes with `GetScene()` kept as the active-scene accessor, multiple scripts); its call-site migration waits for W20.1's integration on the files W20.1's streams own.

---

## M21 — 2D

**Scope.** Phase 2. The 2D path on M18's primitives and output stage, 2D physics on Jolt, 2D lighting and tilemaps (`Docs/Decisions/0028-backlog-program.md` decisions 4 and 6; waves W21.1 and W21.2). Every new GPU owner joins M18's recreation protocol. Its milestone end runs `CI.py --require-clang-cl`; M23's gate hardens phase 2 (ADR 0028 decision 12).

**Deliverables**
- SpriteRenderer and the sprite pass, sorting layers, a tick-driven SpriteAnimator playing SpriteSheet clips, PixelPerfectCamera driving M18's output stage, a 2D editor mode with the sprite sheet inspector (M18's sheets have none, `Docs/Decisions/0029-m18-contract.md` decision 18), the 2D automation and script surface, procedural built-in sprite textures.
- 2D physics on Jolt: bodies with plane (degree-of-freedom) locks behind the `Physics2DWorld` interface, deterministic like the 3D world, with no new library; 2D body and collider components, queries and contact events in the canonical sort order.
- 2D lighting (Light2D, lit sprites); tilemaps with chunked rendering, merged-box collision in the 2D world, and `tilemap.paint`.

**Acceptance**
- An integer-scale sprite reads back its source texels under both API caps. The Sprites2D, Physics2D and Tilemap replays are identical in all four runs, and each fails without its input.
- An entity holding both 2D and 3D physics components is a validation error, and a 2D body never leaves its plane. A lit sprite matches its CPU reference. A tilemap renders byte-identical to the same tiles drawn as sprites.
- The coverage gates pass in every mode, and the demo hashes are unchanged (the settings sections reach the demos through a recorded upgrade that keeps every hash).

**Parallelization**: W21.1 (sprites and 2D physics) and W21.2 (2D lighting and tilemaps), each with a contract. M21 landed first, so M22 added the combined 2D/UI test at its landing (M22).

---

## M22 — UI and text

**Scope.** Phase 2. The UI framework, static and interactive, text input, localization and world-space UI (`Docs/Decisions/0028-backlog-program.md` decisions 4 and 6; waves W22.1 to W22.3). This lifts the §1.2 non-goal "a UI framework beyond `TextComponent`". Its milestone end runs `CI.py --require-clang-cl`; M23's gate hardens phase 2 (ADR 0028 decision 12).

**Deliverables**
- Static UI (W22.1): canvas, rects, the layout pass and containers, text measurement and wrapping, `UiDrawList` and the UI pass in M18's reserved slot with clipping, UiImage on SpriteSheet frames with 9-slice borders, `ui.tree`, string tables and `Loc.Get`, the same-frame input preview.
- Interaction (W22.2): focus and navigation, events, Button, Toggle, Slider, ScrollView, theme, minimal authoring, the interaction state in the hash.
- Text input, fallback fonts and CJK ranges, RTL and complex-script shaping with HarfBuzz and SheenBidi, and world-space canvases (W22.3).

**Acceptance**
- UI layout tables, string lookups and shaped text are byte-identical across configurations; a 1:1 UI image reads back pixel-exact; the CJK, Arabic and Hebrew goldens pass; every widget works by keyboard and gamepad (a text input is focused, submitted and left by gamepad, but typing needs a text source: a recorded departure, `Docs/Decisions/0033-m22-contract.md` decision 47 and Backlog §6); scenes without UI keep their hash.
- The Ui, TextInput and world-canvas replays are identical in all four runs, and each fails without its input.
- The later lander of M21 and M22 adds, on the merged tree, a FeatureTest scene with a golden that holds a UI canvas and sprites under PixelPerfectCamera at scale 3, and a replay that presses a button through that camera and fails without its input. M21 landed first, so M22 adds it at its landing: `Combined2DUi.scene` (the golden scaffold `Combined2DUiGolden.jsonl`), its golden `Combined2DUi` and `Combined2DUi.replay` (`Docs/Decisions/0033-m22-contract.md`, "Landing").

**Parallelization**: three waves in order, each with a contract.

---

## M23 — 3D rendering and assets

**Scope.** Phase 2, landing last. Instancing and lights, the asset formats and texture compression, and animation (`Docs/Decisions/0028-backlog-program.md` decisions 4 and 9; waves W23.1 to W23.3). This lifts the §1.2 non-goals on clustered lights, point-light shadows, texture compression, EXR and Opus import, instancing and skeletal and morph animation. Its milestone end runs `CI.py --milestone`, phase 2's hardened gate, on the merged tree of M21, M22 and M23 (ADR 0028 decision 12).

**Deliverables**
- Mesh instancing, point-light shadows and clustered light culling.
- Mesh v2 (a second UV set, vertex colours), Material v2, EXR import for environments, Ogg Opus import, and BC compression through CMP_Core (BC1, BC4, BC5, BC6H and BC7; BC2 and BC3 left out, `Docs/Decisions/0034-m23-contract.md` decision 13) with a decode fallback, opted out per texture by a `Compression` import setting.
- Skeletal and morph animation with script-driven blending, root motion and animation events; an animation state-machine graph stays a non-goal (Architecture §1.2).
- At its merge, `Compression: None` applied to M21's and M22's sprite, tile and UI textures and set by the sprite-sheet creation and editing paths. The goldens its compression changes are regenerated at the integration of each wave that changes them (the BC default for imported textures, BC6H for the built-in environments) and once more on the merged tree at its landing, the siblings' included, each a reviewed regeneration of exactly the images `Docs/Decisions/0034-m23-contract.md` names.

**Acceptance**
- Instanced and per-draw renders are byte-identical; clustered culling equals brute force exactly on 256 lights; the point-shadow oracle and golden pass.
- Cooked BC bytes are byte-identical from the Debug and Release editors of one compiler; Opus decodes bit-exact in Debug, Release and Dist; a device without BC renders through the decode fallback; only compression changes existing goldens, and M21's and M22's pixel-exact readbacks still hold.
- A sampled pose hashes equal in all three configurations, the deform equals the CPU reference, and there are still 24 mesh pipelines.

**Parallelization**: W23.1 (the joint mesh-path contract) and W23.2 share one contract; W23.3 (animation) has its own.

---

## M24 — Visual scripting and editor windows

**Scope.** Phase 3. Visual scripting and ImGui multi-viewport OS windows on Windows (`Docs/Decisions/0028-backlog-program.md` decisions 4, 6 and 10; waves W24.1 and W24.2). This lifts the §1.2 non-goals on visual scripting and, on Windows, multi-viewport windows. Its milestone end runs `CI.py --require-clang-cl`; M26's gate hardens phase 3 (ADR 0028 decision 12).

**Deliverables**
- A node graph transpiled to Luau, with its asset, node library and edit methods (W24.1), and the graph editor with live values (W24.2).
- ImGui platform windows on Windows, registered with M18's recreation protocol; M24's ADR exempts undocking as presentation. Windows backends only (rule 1): on Linux and macOS no platform-window code is written, the editor keeps platform windows off as today, and its platform-window support returns `ErrorCode::Unsupported`.

**Acceptance**
- A graph transpiles to the same Luau bytes in every configuration; a graph behaviour's replay is identical in all four runs; an agent builds a graph through MCP only; every editor graph action has its method; live values show in play without changing the state hash.
- Platform windows stay clean under synchronization validation and survive an injected device loss.

**Parallelization**: W24.1 has a contract; W24.2 builds on its methods and has none.

---

## M25 — Tetris rebuilt in place as pixel art

**Scope.** Phase 3, landing before M26. Tetris rebuilt in place in `Projects/Tetris` as pixel art under a pixel-perfect camera, by builder sessions through the MCP tools only (`Docs/Decisions/0028-backlog-program.md` decision 8). Its milestone end runs `CI.py --require-clang-cl`; M26's gate hardens phase 3 (ADR 0028 decision 12). Its acceptance's soak runs as a targeted `Hardening.py --steps soak` under the GPU lock right after its green plain gate and before main fast-forwards, because the soak's Runtime subject needs the current exported Release FeatureTest that the gate's feature and export stages leave on that tree; a soak failure is fixed on M25's branch, and the fixed tree is gated again.

**Deliverables**: the rebuilt game, its build plan in M25's ADR, friction fixed by the module owners, a look review on kept screenshots; the 3D build stays in git history. M25 merges main only after the builder's last session, keeps its own side of `Projects/Tetris`, and redoes main's canonical upgrades with `Editor --headless --project Projects/Tetris --upgrade`.

**Acceptance**: M17's feature list on sprites and UI, with no MeshRenderer cells and no Screen Text HUD. Its replays are strict-hash identical in both editors and the testing Dist export, and each fails without its input. Its suites are green; `StartScene` and `Export.BuildScenes` set; `project.validate` clean; Dist export smoke exits 0 (the games suite's three halves); `AuditProvenance.py --project Projects/Tetris` passes from a fresh clone; the soak passes.

**Parallelization**: one builder per session, a background agent of the lead's session (as M17's were; `Docs/Decisions/0036-m25-tetris-pixel-art.md`), `D:\Engine` holding M25's branch for the builder window.

---

## M26 — Effects, post-processing and terrain

**Scope.** Phase 3, landing last. Particles, baked probes, post-processing and temporal effects, and terrain (`Docs/Decisions/0028-backlog-program.md` decisions 4 and 9; waves W26.1 and W26.2, one contract). This lifts the §1.2 non-goals on TAA, auto-exposure, LUTs, SSR, baked GI probes, particles and terrain. Its milestone end runs `CI.py --milestone`, phase 3's hardened gate, on the merged tree of M24, M25 and M26 (ADR 0028 decision 12).

**Deliverables**
- Particles and baked irradiance and reflection probes.
- Histogram auto-exposure, colour-grading LUTs, opt-in TAA and glossy SSR under one temporal-state section of M26's ADR, with one PostProcess migration.
- Terrain with sculpt and paint tools.
- After M25 lands, one bridge re-record of every audited project that holds PostProcess.

**Acceptance**
- The seeded particle hash is equal across configurations; two probe bakes are byte-identical.
- Screenshots are byte-identical with auto-exposure, and with TAA after its warm-up; with FXAA as the default, existing goldens are unchanged.
- Terrain rest height matches the analytic value, LOD seams are crack-free, and a stroke through `terrain.edit` is byte-identical to the same stroke made in the editor.

**Parallelization**: W26.1 (particles, probes, exposure, LUTs, terrain import and physics) and W26.2 (TAA, SSR, terrain rendering and tools, coverage).

---

## M27 — Rolling Ball 3D (built through automation)

Formerly M18; renumbered by `Docs/Decisions/0028-backlog-program.md` decision 14 (M24 in its first version), its features and acceptance unchanged. Its build plan is `Docs/Decisions/0038-m27-rolling-ball.md`.

**Complete** (2026-11-15; ADR 0038, "Landing"): Rolling Ball built in `Projects/RollingBall` by five builder sessions through the MCP tools only, its friction fixed in the owning modules or decided, the milestone review's findings fixed, and its milestone end `CI.py --milestone` on the final tree (ADR 0038 decision 11). It is phase 4's only milestone and the backlog program's last.

**Scope.** §13.11 (Rolling Ball paragraph). Built in a fresh `Projects/RollingBall` using only MCP tools. Its milestone end runs `CI.py --milestone` when any of its friction fixes touches core systems, a reader of a fuzzed format or the renderer, and otherwise `CI.py --require-clang-cl` followed by a targeted `Hardening.py --steps soak` under the GPU lock on the gated tree, before main fast-forwards; either way the soak plays Rolling Ball's three scenes with every other subject, and a soak failure is fixed on M27's branch and the fixed tree is gated again (ADR 0038 decision 11).

**Features**: three levels of tracks, ramps, curves, narrow beams, gaps and moving platforms built from track prefabs, each level's track forming one static compound under a `Static` level-root body (no seam bumps); a physics ball (`EnhancedInternalEdgeRemoval`) steered by camera-relative torque with air control; follow camera on the interpolated `RenderPosition`; checkpoints; kill plane with respawn at the last checkpoint (`RigidBody:Teleport`); goal trigger; level timer carried across levels through `Scene.Load` parameters; HUD (time, level); synthesized roll, checkpoint, fall and win sounds; HDRI sky, PCSS sun, GTAO.

**Acceptance**
- `Assets/Tests/RollingBall.test.luau` green: respawn at the last checkpoint, moving platform carries the ball, timer persists across `Scene.Load`, goal loads the next level, and the **main-path support check** (samples every level's `PathNode` polyline every 0.25 m; a downward `Physics.Raycast` must hit the `Track` layer everywhere except inside `Gap` markers; uses `Physics.GetColliderBounds` to report the offending piece).
- `Level1.replay`, `Level2.replay` and `Level3.replay` are recorded by per-level autopilot suites through `test_run {record}` (Level 2 and 3 with the carried-timer `Parameters` in the header). Each reaches the goal under `input.replay {verify: true, strictHash: true}` in lockstep **without** the autopilot; repeated runs give identical state hashes: the builder's two `input_replay {verify: true, strictHash: true}` runs of each replay report the same `stateHash` in the transcript, and the games stage's three strict plays (the Debug and Release editors and a testing Dist export) each equal the committed `FinalStateHash` and each other.
- `StartScene` and `Export.BuildScenes` set; `project.validate` clean (no `PHYSICS_ADJACENT_STATIC_BODIES`); Dist export smoke exits 0; `AuditProvenance.py --project Projects/RollingBall` passes from a fresh clone against the committed provenance and transcript.

**Parallelization**: one agent per game. M17 and this milestone (then M18) could run concurrently with different agents once M16 was closed, because they touch disjoint project folders; M17 is complete, and this milestone is phase 4, after the backlog program's three phases (ADR 0028 decision 14). One builder per session, a background agent of the lead's session (as M17's and M25's were), `D:\Engine` holding M27's branch for the builder window (ADR 0038 decision 8).

---

## M28 — Game services

**Scope.** Phase 5, in readiness order with M29, M31, M32, M34 and M35. World Tree's briefs 4 and 3 (`Docs/Decisions/0042-world-tree-engine-program.md` decisions 2 and 3): display settings and a performance readout for scripts, with text that shows frame-paced values outside the state hash and decisions on frame time recorded as input (wave W28.1), then save data for scripts, with the session's audio mix kept across `Scene.Load` (W28.2). New platform capabilities get Windows backends only (`Docs/Decisions/0028-backlog-program.md` decision 10). Its milestone end runs `CI.py --require-clang-cl`.

**Deliverables**
- Display settings from scripts: the window mode (windowed, borderless, exclusive), the resolution from the monitor's modes and VSync, applied at a frame boundary and persisted by the engine; they do nothing in the editor's game view, headless runs and fixed-view sessions.
- A performance readout for scripts in every configuration, Dist included, frame-paced like `ParticleEmitter:GetParticleCount`; `stats.get` gains the counters it lacks.
- A `UiText` presentation string for frame-paced values, set outside the fixed step and never serialized, hashed or laid out; frame-time signals posted in the frame phase, latched by the next fixed step, recorded by `input.record` and played back by replays.
- A `SaveData` script namespace: a per-game key-value store with atomic commits, durable on Windows, a 1 MiB cap and a corrupt store survived; stores of their own for suites, replays (the header records the seed), lockstep and editor play; methods and an editor panel that read, seed and clear the editor's play store.
- The session's audio mix kept across `Scene.Load` and `Scene.Reload` (each scene's replacement resets it to 1 today, against `Audio.SetGroupVolume`'s documented lifetime).

**Acceptance**
- In a Dist export, the game keeps rendering after each switch of window mode and resolution, and the choice is restored at the next launch.
- The readout shows changing counts in Dist; reading it in `OnFixedUpdate` raises the documented error.
- A replay whose HUD shows the frame time through presentation text verifies at one hash in Debug, Release and Dist; a run ended by a frame-time signal verifies at its hash in every mode, the signal played back from the replay.
- Options and progress saved in one Dist run are restored at the next; a replay whose game reads the store verifies at one hash whatever the machine's store holds; a seeded store opens a gated branch in a test; a store truncated by hand is reported and the game still starts.
- A group volume set before `Scene.Load` holds after it, in editor play and in the Runtime (a regression test that fails before the fix).

**Parallelization**: W28.1, then W28.2; both change the hosts' session and script-host files.

---

## M29 — Light limits

**Scope.** Phase 5, in readiness order with M28, M31, M32, M34 and M35. World Tree's brief 7 (`Docs/Decisions/0042-world-tree-engine-program.md` decisions 2 and 3). Its milestone end runs `CI.py --require-clang-cl`.

**Deliverables**
- A `Rendering` setting for the shaded lights per view (256, 512, 1,024 or 2,048; 256 by default), with the cluster mask sized at run time.
- 16 shadowed point lights (the most important four at full face size, the rest at half) and 16 shadowed spot lights per view, ranked by importance with hysteresis; static shadow caching.
- Validation, `stats.get` and M28's readout report the caps and the drops.

**Acceptance**
- A scene of 1,000 small point lights renders every one with no drop warning, and its golden matches the brute-force loop.
- Below the old caps every golden, the brute-force equality and FeatureTest's probe bakes stay byte-identical.
- A cached shadow is drawn again when any kind of caster in its range changes, and the shadow pass costs less when nothing moves.

**Parallelization**: one wave; the shadow cache can be a stream of its own.

---

## M30 — Navigation

**Scope.** Phase 5, landing last, in readiness order with M33. World Tree's brief 1 (`Docs/Decisions/0042-world-tree-engine-program.md` decisions 2 to 4), on Recast and Detour (`Docs/Decisions/0001-approvals.md`). Its milestone end runs `CI.py --require-clang-cl`, without the hardening stage (ADR 0042, the owner's answer 9).

**Deliverables**
- A `NavMesh` asset with a validated payload and its fuzz target; a `Navigation` component (up to four agent types and the bake settings) and a `NavModifier` component (not walkable, or an area cost).
- `navigation.bake` and its editor action: one undo step, byte-identical rebakes; `NAV_MESH_NOT_BAKED` and `NAV_MESH_STALE`.
- A `Navigation` script namespace usable in the fixed step: `FindPath` (with partial paths), `ClosestPoint`, `Raycast` and `RandomPoint` from a seeded generator.
- A navigation debug view in the scene view and in `viewport.screenshot`'s annotations.

**Acceptance**
- In a test arena with pillars, a ramp and a lava channel marked not walkable, a path goes around the pillars, up the ramp and never across the lava, and the large agent keeps its clearance.
- Two bakes give identical bytes; moving a wall makes `project.validate` report the bake as stale.
- A replay of agents chasing an autopilot verifies at one hash in Debug, Release and Dist.
- 150 agents finding paths two or three times a second fit within the 60 Hz fixed step (`Perf.py`).

**Parallelization**: W30.1 (the vendoring, the asset, the bake's input and the bake), then W30.2 (the queries, the script namespace, the debug view and the coverage).

---

## M31 — Material parameters

**Scope.** Phase 5, in readiness order with M28, M29, M32, M34 and M35. World Tree's brief 5 (`Docs/Decisions/0042-world-tree-engine-program.md` decisions 2 and 3). Its milestone end runs `CI.py --require-clang-cl`.

**Deliverables**
- A per-entity material-parameter component: a tint, an emissive colour and strength, a texture-coordinate offset and a scroll by simulation time, a dissolve with an edge colour, and a dithered fade for walls that hide the player; skinned meshes included, carried in the instance record so that instancing keeps its batches.

**Acceptance**
- Golden images: a tinted, glowing, scrolled and half-dissolved copy of one mesh beside the untouched one.
- 200 tinted instances draw in as few draws as untinted ones (`stats.get`); a replay with a scrolling surface verifies at one hash in every configuration; a scene without the component renders byte-identically.

**Parallelization**: one wave.

---

## M32 — Fog and SSR's cost

**Scope.** Phase 5, in readiness order with M28, M29, M31, M34 and M35, landing before M33. World Tree's briefs 2 and 9 (`Docs/Decisions/0042-world-tree-engine-program.md` decisions 2 and 3). Its milestone end runs `CI.py --require-clang-cl`.

**Deliverables**
- A unique-per-scene `Fog` component: exponential distance fog, height fog, a colour with an optional ambient tint, a sun glow, and the skybox fogged or not; applied alike to opaque and transparent meshes, terrain, sprites and the SSR composite (particles in M33), and animatable from scripts and automation.
- SSR's cost follows the glossy area: the trace skips pixels above `SsrMaxRoughness` and the sky, a `Rendering` setting traces at half resolution, and `stats.get` reports the area traced.

**Acceptance**
- Golden images: pillars receding into distance fog, height fog in a hollow, the sun glow and a transparent surface inside the fog.
- A scene without fog renders byte-identically; fog costs under 0.5 ms at 1920 × 1080.
- A mostly rough scene's SSR pass costs roughly in proportion to its glossy area at 1920 × 1080, with the same image: every golden with SSR unchanged.

**Parallelization**: one wave.

---

## M33 — Particle look

**Scope.** Phase 5, landing last, in readiness order with M30. World Tree's brief 6 (`Docs/Decisions/0042-world-tree-engine-program.md` decisions 2 and 3). Its milestone end runs `CI.py --require-clang-cl`, without the hardening stage (ADR 0042, the owner's answer 9).

**Deliverables**
- Flipbooks from sprite sheets (over the particle's life or picked at random, with blending between frames), rotation and spin, soft particles, alignment stretched along the velocity or flat on a plane, HDR intensity, motion vectors for TAA, and fog on particles. Particles stay presentation only.

**Acceptance**
- Golden images: a rotating flipbook flame meeting the floor softly, stretched sparks, a flat ring, a bright ember blooming, and particles in fog.
- The committed particle digests and the Particles golden keep their values; particles no longer smear under TAA.

**Parallelization**: one wave; fog on particles at its merge, after M32 has landed.

---

## M34 — Characters and input

**Scope.** Phase 5, in readiness order with M28, M29, M31, M32 and M35. World Tree's briefs 11 and 10 (`Docs/Decisions/0042-world-tree-engine-program.md` decisions 2 and 3), added to the phase by the lead's decision of 2026-11-15. Its milestone end runs `CI.py --require-clang-cl`, without the hardening stage (ADR 0042, the owner's answer 9).

**Deliverables**
- Characters versus Dynamic bodies: a character's inner body never moves a Dynamic body through the solver; a character pushes Dynamic bodies only through `CharacterVirtual`'s own contacts and mass; it is never launched by standing on or stepping onto a light Dynamic body; a pushed light body slides along the ground and never passes through static geometry.
- A Button action bindable to a gamepad axis, down past a threshold with hysteresis, so triggers work as buttons.
- `project.setSettings` validating the input actions as `play.start` does and refusing a bad patch with each problem located; `project.validate` reporting the invalid bindings a project already holds (a new validation code).
- A Camera ray from an explicit pose, `Camera:ScreenToWorldRayFrom(x, y, position, rotation)`, deterministic in the fixed step.

**Acceptance**
- A character walking at 6.5 m/s through fifteen 0.35 kg Dynamic shards on the floor stays below 0.1 m over 60 ticks, and no shard goes below −0.05 m: the shards are pushed aside along the ground.
- A suite pressing a trigger bound to a Button action through `Test.InjectGamepad` sees the action fire, and release only below the lower threshold.
- `project.setSettings` with an invalid binding returns an error naming it and writes nothing; `project.validate` reports a saved invalid binding with the new code.
- A replay that aims with `ScreenToWorldRayFrom` in the fixed step verifies at one hash in Debug, Release and Dist.

**Parallelization**: W34.1 (characters versus Dynamic bodies), then W34.2 (the input bindings and the aim ray).

---

## M35 — Pause and entity state

**Scope.** Phase 5, in readiness order with M28, M29, M31, M32 and M34. World Tree's briefs 12 and 13 (`Docs/Decisions/0042-world-tree-engine-program.md` decisions 2 and 3), added to the phase by the lead's decision of 2026-11-15, at the triage before the phase forks. Its milestone end runs `CI.py --require-clang-cl`, without the hardening stage (ADR 0042, the owner's answer 9).

**Deliverables**
- A world pause that scripts set and clear and automation reads and sets, distinct from the host's session pause (`play.pause`): while it holds, the world's phases (the native step, animation, physics and 2D physics, particles) do not step, bodies keep their velocities, only the behaviours that opt in run their callbacks and tasks, and the world's clock holds; the input and UI phases, the `OnUi*` callbacks and the start and destroy flushes run as today; the world's sounds pause or finish by the pause's choice while the `Ui` group plays on; the world pause is part of the state hash.
- An entity switched off and on again before the disable is flushed keeps its behaviours' instances.
- A prefab instance's rebuild applying each entity's overrides together, validated as one write, with every dropped override reported in `scene.open`'s diagnostics.
- `prefab.instantiate {components}` mapping a script slot's member references before merging a field patch, or refusing the reference it cannot store.

**Acceptance**
- A case pauses the world with bodies in flight and particles live, finds them where they were 60 ticks later while a menu still takes pointer and navigation input, and sees them moving again after the resume; a replay that pauses and resumes verifies at one hash in Debug, Release and Dist.
- A behaviour whose entity was instantiated, switched off and on, and given a state in one tick starts with that state (a regression test that fails before the fix).
- An instance whose `UiRect` anchors override the prefab's together keeps both after the prefab file changes and the scene is opened again; a dropped override appears in `scene.open`'s diagnostics.
- An instance created with only one script field patched names its own members in the slot's other entity fields, and nothing is logged.

**Parallelization**: W35.1 (the world pause), then W35.2 (entity state), which may run beside W35.1 as a stream of its own, since it changes other files.

---

## M36 — Contact surfaces and characters

**Scope.** Phase 6, landing before M37, in readiness order with M38, M39 and M40. World Tree's brief 15 and brief 16's second and third parts (`Docs/Decisions/0052-world-tree-phase-6.md` decisions 2 and 3): friction, restitution and a surface velocity per collider, and the collider a character stands on (wave W36.1), then Kinematic bodies that push characters and the squeezed report (W36.2). Its milestone end is its batch's gate: `CI.py --require-clang-cl`, or `CI.py --milestone` in the phase's last batch (ADR 0052, the owner's answer 5).

**Deliverables**
- A `ColliderSurface` component (`Friction`, `Restitution`, `SurfaceVelocity` in the entity's own axes) that replaces its body's material for contacts with the colliders on its entity, under a compound included, and carries what touches them; set at run time without recomposing the scene; `PHYSICS_SURFACE_UNUSED` for one that applies to no collider.
- The collider a character stands on (`CharacterController:GetGroundCollider()`) and the values its contacts use (`Physics.GetSurface(collider)`), from the character's own update; a belt's surface velocity carrying a grounded character whatever `InheritGroundVelocity` says.
- Kinematic bodies that push characters at their velocity, measured and documented with their limit; a squeeze report (`CharacterController:IsSqueezed()`, `GetSqueezingBody()`); `physics.bodyInfo`'s `groundCollider`, `squeezed` and `squeezedBy`.

**Acceptance** (test cases named as Architecture §15 names them)
- "PhysicsWorld: a collider surface's friction and restitution replace its body's for contacts with that collider"
- "PhysicsWorld: contacts between bodies without surfaces stay bit-identical", with the 200-body pile's committed hash and the `Determinism` and `PhysicsSemantics` replays at their committed hashes.
- "PhysicsSystem: shards struck alike travel farther on ice than on marble of one static compound", with no validation warning on the compound.
- "PhysicsSystem: a surface velocity carries a resting crate and wakes the debris asleep on a stopped belt when it starts"
- "PhysicsSystem: a surface write keeps the body's handle and shape and composes nothing"
- "CharacterController: a grounded character reports the collider it stands on"
- "CharacterController: a belt carries a grounded character whatever InheritGroundVelocity says"
- "CharacterController: a Kinematic piston pushes a character at its velocity", at 2 and at 8 m/s.
- "CharacterController: a press brought down onto a grounded character reports it squeezed by the press"
- "CharacterController: a character carried into a resting ram stops against it and is not squeezed"
- The `Surfaces` suite passes in the editor, Release and Dist, and `Surfaces.replay` verifies at one hash in Debug, Release and Dist.

**How the game will check it**
- The ice realm's shards slide on over polished ice and rest on the marble beyond (brief 15): "PhysicsSystem: shards struck alike travel farther on ice than on marble of one static compound".
- `Footing.luau` reads the controller's ground collider and its friction, and every suite and replay keeps its hash (brief 15): "CharacterController: a grounded character reports the collider it stands on" and "PhysicsWorld: contacts between bodies without surfaces stay bit-identical".
- The belts carry the Warden 2.5 m in a second, nothing off them, and the Shuttle Works' belts stop and turn round under a per-tick write (brief 16): "CharacterController: a belt carries a grounded character whatever InheritGroundVelocity says", "PhysicsSystem: a surface velocity carries a resting crate and wakes the debris asleep on a stopped belt when it starts" and "PhysicsSystem: a surface write keeps the body's handle and shape and composes nothing".
- The press's `Ram`: a husk carried into the resting hammer stops against it, and a character pinned under the falling hammer is reported squeezed (brief 16): "CharacterController: a character carried into a resting ram stops against it and is not squeezed" and "CharacterController: a press brought down onto a grounded character reports it squeezed by the press". The Warden caught under the hammer ends outside its footprint through the game's Crush hit, which reads the squeeze: under a flat face the engine invents no sideways escape (ADR 0052, Risks).

**Parallelization**: W36.1 (collider surfaces and the ground collider), then W36.2 (the measuring tests, then the push and the squeeze).

---

## M37 — Joints

**Scope.** Phase 6, landing after M36, in readiness order with M38, M39 and M40. World Tree's brief 16, first part (`Docs/Decisions/0052-world-tree-phase-6.md` decisions 2 and 3; the owner's answer 1: the brief's four types, in 3D only): joints in the world and the session (wave W37.1), then their scripts, automation, debug view and coverage (W37.2). Its milestone end is its batch's gate: `CI.py --require-clang-cl`, or `CI.py --milestone` in the phase's last batch.

**Deliverables**
- `HingeJoint`, `SliderJoint`, `DistanceJoint` and `FixedJoint` components in a Joints category, joining a body to another or to the world, with limits, motors (`JointMotorMode` Off, Velocity, Position), friction, a distance spring, collide-connected and breaking by force or torque; kept frames across body rebuilds; `PHYSICS_JOINT_INVALID`.
- Script methods (`HingeJoint:GetAngle()`, `SliderJoint:GetPosition()`, `DistanceJoint:GetDistance()`, `GetForce()`, `GetTorque()`) and the `OnJointBreak` callback; `physics.jointInfo`; joints drawn with the colliders.
- Deterministic in every run mode, the joints' kept frames in the physics block of the state hash.

**Acceptance**
- "PhysicsJoints: a distance-joint pendulum swings at its analytic period"
- "PhysicsJoints: a motored hinge reaches its target angle and stays within its limits"
- "PhysicsJoints: a velocity-motored slider stops at its limits"
- "PhysicsJoints: a weld breaks above its BreakForce and holds below it"
- "PhysicsJoints: a joint keeps its zero and its limits when its body is created again"
- "PhysicsJoints: every path that removes a jointed body removes its joints first", one case per path (a RigidBody change, a refusal, the disable and destroy flushes, the session's end).
- "PhysicsJoints: a chain, a motored hinge, a limited slider and a breaking weld end in one state with 0, 1 and 8 Jolt threads", with its committed hash in the Debug and Release unit runs.
- "PhysicsJoints: one state reached through two histories steps identically"
- "ProjectValidator: PHYSICS_JOINT_INVALID reports a joint without a body, with equal limits or with a zero axis"
- "ScriptEngine: OnJointBreak reaches the joint entity's behaviours after the step's pair events"
- `test_physics.py` reads `physics.jointInfo` in play; the `Joints` suite passes in the editor, Release and Dist, and `Joints.replay` verifies at one hash in Debug, Release and Dist.

**How the game will check it**
- A chain of four links on distance joints hanging from a beam swings when struck and comes to rest (brief 16): "PhysicsJoints: a distance-joint pendulum swings at its analytic period", the `Joints` suite's chain and `Joints.replay`.
- A trap door on a motored hinge drops what stands on it and closes again (brief 16): "PhysicsJoints: a motored hinge reaches its target angle and stays within its limits" and the `Joints` suite's trap door.
- Breaking with a script callback (brief 16): "PhysicsJoints: a weld breaks above its BreakForce and holds below it" and "ScriptEngine: OnJointBreak reaches the joint entity's behaviours after the step's pair events".

**Parallelization**: W37.1 (joints in the world and the session; its first checkpoint settles the components' fields, the world's joint API and `physics.jointInfo`'s wire format), then W37.2.

---

## M38 — A language chosen while the game runs

**Scope.** Phase 6, in readiness order. World Tree's brief 17 (`Docs/Decisions/0052-world-tree-phase-6.md` decisions 2 and 3): a session locale that scripts set, its start in suites, recordings, replays and the Runtime, replay format 5 (wave W38.1), then an alignment that follows the paragraph's direction and rows that mirror, in the narrow form of the owner's answer 2 (W38.2). Its milestone end is its batch's gate: `CI.py --require-clang-cl`, or `CI.py --milestone` in the phase's last batch.

**Deliverables**
- `Loc.SetLocale(locale)` and the `OnLocaleChanged` callback; the session's locale kept through `Scene.Load` and `Scene.Reload`.
- Where a session starts: `play.start {locale}`, the Runtime's `--locale` (Release and Dist), `Testing.Suites[].Locale` and `test.run {locale}`, `input.record {locale}`; `play.state`'s `locale`; replay format 5 recording the start locale, which every verification path starts in and `ReplayPlayer` enforces.
- A locale block in the state hash, empty while the session keeps its start locale.
- `TextAlignment`'s `Start` and `End`; `UiLayoutDirection`'s `HorizontalReverse` for containers and sliders.

**Acceptance**
- "Loc: SetLocale changes what Get and GetLocale return from the next call"
- "Loc: SetLocale refuses a malformed tag and a change inside OnLocaleChanged"
- "ScriptEngine: OnLocaleChanged reaches every started behaviour in execution order before SetLocale returns"
- "PlaySession: the session's locale survives Scene.Load and Scene.Reload"
- "PlaySession: the locale block is empty while the locale is the start locale"
- "ReplayData: a version 4 replay reads as the current version with a null locale" (renamed at M71, `Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md`'s W71.4 record)
- "ReplayPlayer: a session started in another locale than its header's is refused, naming both"
- "FeatureTestRunner: a suite whose entry names a locale starts in it and is reported as its name and locale"
- "TextMeasurement: Start and End align each paragraph by its own direction"
- "UiContainerLayout: a HorizontalReverse row lays its children out from the right"
- "RuntimeApp: --locale starts the sessions and the suites that name no locale in its tag, and --replay refuses it"
- `test_locale.py`: `play.start {locale: "de"}` then `ui.tree {target: "Play"}` reports the German texts; the `SessionLocale` suite passes in `de` and `ar` in the editor, Release and Dist; the version 5 `SessionLocale.replay` verifies at one hash in Debug, Release and Dist; the `GoldenUiDirection` golden matches; every committed replay keeps its hash at version 5.

**How the game will check it**
- The options panel's language selector redraws the title, menus and HUD at once and the choice lasts through the realm's scenes (brief 17): "Loc: SetLocale changes what Get and GetLocale return from the next call", "ScriptEngine: OnLocaleChanged reaches every started behaviour in execution order before SetLocale returns" and "PlaySession: the session's locale survives Scene.Load and Scene.Reload".
- The Strings suite runs in en, de and ar in every mode: "FeatureTestRunner: a suite whose entry names a locale starts in it and is reported as its name and locale" and the `SessionLocale` suite's two locales.
- A replay that switches to Arabic from the pause menu and back verifies in Debug, Release and Dist: `SessionLocale.replay`, "PlaySession: the locale block is empty while the locale is the start locale" and "ReplayPlayer: a session started in another locale than its header's is refused, naming both".
- A Dist export started with `--locale ar` opens on an Arabic title, and `ui.tree` in each locale reports no overflow: "RuntimeApp: --locale starts the sessions and the suites that name no locale in its tag, and --replay refuses it" and `test_locale.py` (a game that restores a saved language at its title overrides `--locale`: ADR 0052, Risks).
- Arabic rows laid out from the right: "TextMeasurement: Start and End align each paragraph by its own direction", "UiContainerLayout: a HorizontalReverse row lays its children out from the right" and the `GoldenUiDirection` golden.

**Parallelization**: W38.1 (the session locale, one stream), then W38.2 (direction), which depends on nothing of W38.1's.

---

## M39 — Graphs and Luau behaviours

**Scope.** Phase 6, in readiness order. World Tree's brief 18 (`Docs/Decisions/0052-world-tree-phase-6.md` decisions 2 and 3; the owner's answer 3: no module node, and the world-pause opt-in): graph nodes for members of any value, graph methods and returns, graph format 2 (wave W39.1), then the Graph Editor's methods, FeatureTest and the upgrades (W39.2). Its milestone end is its batch's gate: `CI.py --require-clang-cl`, or `CI.py --milestone` in the phase's last batch.

**Deliverables**
- `Script.Get`, `Script.Set`, `Script.Call` and `Self.Instance` nodes that read, write and call members of a behaviour instance or table.
- Graph methods with parameters and a result (`Method.<Name>`, `Return.<Name>`), callable from Luau; `Return.<Callback>` that lets a graph's `OnUi*` events consume their UI event.
- A graph's `RunsWhileWorldPaused` opt-in; graph format 2, with `graph.setMembers`, `graph.read`, `graph.nodes` and the Graph Editor's methods section and checkbox.

**Acceptance**
- "GraphTranspiler: Script.Get, Script.Set and Script.Call read, write and call a behaviour's members"
- "GraphTranspiler: a member a table lacks reads nil, and a missing method is a run-time error located at its node"
- "GraphTranspiler: a graph method returns its result to a Luau caller"
- "GraphTranspiler: a Return through a merge ends its method"
- "GraphTranspiler: an OnUiClick Return of true consumes the click"
- "GraphTranspiler: a graph that opts in runs while the world is paused"
- "GraphTranspiler: a graph without methods or the opt-in keeps its text byte for byte"
- "GraphDocument: a version 1 graph reads as version 2 without methods"
- "GraphValidation: a Return reached through Flow.Delay's Later is refused"
- "GraphMethods: renaming a method rewrites its Method and Return nodes"
- `test_graphs.py` sets methods and the opt-in through `graph.setMembers`; the `GraphMembers` suite passes in the editor, Release and Dist; `GraphMembers.replay` verifies at one hash in Debug, Release and Dist and fails without its input; Rolling Ball's three replays keep their hashes after its graph's upgrade.

**How the game will check it**
- `KindlingBrazier.graph` takes `Health` on its own crust and kindles in its own `Died`: "GraphTranspiler: a graph method returns its result to a Luau caller" and the `GraphMembers` suite's struck graph.
- `SteamValve.graph` sets the press's `Running` instead of tagging it: "GraphTranspiler: Script.Get, Script.Set and Script.Call read, write and call a behaviour's members".
- Every interactable graph asks `GameFlow` (or holds behind the engine's world pause) instead of finding a tag: "GraphTranspiler: Script.Get, Script.Set and Script.Call read, write and call a behaviour's members" (the instance chain) and "GraphTranspiler: a graph that opts in runs while the world is paused".
- A rune stone counts the blows `Health` reports through `Damaged(hit)` and reads each hit's `Kind`: "GraphTranspiler: a graph method returns its result to a Luau caller" and "GraphTranspiler: a member a table lacks reads nil, and a missing method is a run-time error located at its node".

**Parallelization**: W39.1 (its first checkpoint settles the changed M24 headers), then W39.2.

---

## M40 — Music across scenes

**Scope.** Phase 6, in readiness order. World Tree's brief 20 (`Docs/Decisions/0052-world-tree-phase-6.md` decisions 2 and 3; the owner's answer 4: the whole `Music` group plays on under the world pause): music owned by the play session, kept or crossfaded across `Scene.Load` and `Scene.Reload` on voice fades (wave W40.1), then an intro followed by its loop, `Music` one-shots at music priority and the world pause holding only the `Sfx` group (W40.2). Its milestone end is its batch's gate: `CI.py --require-clang-cl`, or `CI.py --milestone` in the phase's last batch.

**Deliverables**
- `Audio.PlayMusic(clip, {Volume, FadeSeconds, Loop, Intro})`, `Audio.StopMusic(fadeSeconds)` and `Audio.GetMusic()`, the session's music in the `Music` group at music priority, kept when the next scene asks for the same clip and crossfaded otherwise; `Test.GetMusic()` for suites.
- Voice fades and intro-then-loop voices in the audio engine, on simulation time in lockstep, test runs and replays.
- `Music` one-shots at music priority; the world pause holding the `Sfx` group only (ADR 0050 decision 3 amended).
- `audio.stats`' music block and per-voice fade and section.

**Acceptance**
- "AudioEngine: a fade advances only while its voice plays"
- "AudioEngine: a releasing fade ends its voice at the end of the pull that completes it"
- "AudioEngine: a chained voice plays its loop from the first frame after its intro", decoded and streamed.
- "SessionMusic: the same clip keeps its voice through Scene.Load and Scene.Reload"
- "SessionMusic: another clip crossfades over FadeSeconds"
- "SessionMusic: a voice still fading out is reclaimed when its clip is asked for again"
- "AudioSystem: a Music one-shot starts at music priority"
- "AudioSystem: the world pause holds the Sfx group only"
- `test_audio.py` reads the session's music in `audio.stats`; the `Music` suite passes in the editor, Release and Dist; `Music.replay` verifies at one hash in Debug, Release and Dist.

**How the game will check it**
- A suite walks Arena 1's cleared doorway into Arena 2 and finds the realm's track still playing, its cursor past the doorway's tick, with no restart: "SessionMusic: the same clip keeps its voice through Scene.Load and Scene.Reload" and the `Music` suite's load case, which reads `Test.GetMusic`'s voice and cursor.
- A replay from the title through the hub into the fire realm verifies in every mode: `Music.replay` in Debug, Release and Dist.
- The scenes' `/Music` entities give way to one `Audio.PlayMusic` call each, the stingers to `Music` one-shots heard under the defeat and victory panels: "AudioSystem: a Music one-shot starts at music priority" and "AudioSystem: the world pause holds the Sfx group only".

**Parallelization**: W40.1 (the session's music and fades), then W40.2 (intro and loop, the `Music` group).

## M41 — Bone attachments

**Scope.** Phase 7, after brief 21's three fixes reach main, landing before M42 in one batch with it by default (`Docs/Decisions/0058-m41-bone-attachments.md` decisions 2, 3 and 8, as amended). World Tree's brief 22: a `BoneAttachment` component that places its entity on a named bone of the nearest Animator above it in the fixed step, as hashed state, drawn at its Animator's rendered pose as the skin is (wave W41.1), then FeatureTest, the automation case, the documents and the skills (W41.2). `Animator:GetJointTransform` (M23) stays the script read of a bone's pose. Its milestone end is the phase's batch gate: `CI.py --milestone` (ADR 0058 decision 7), announced to the product owner first, or `CI.py --require-clang-cl` if it lands ahead of a late M42.

**Deliverables**
- `BoneAttachment {Bone, Offset, Rotation}` (Animation), placed in a third pass of the AnimationSystem phase, after every Animator was posed and before the `OnAnimationEvent` dispatch, in Play and Simulate, held under the world pause.
- The rendering rule for attached subtrees in `ComputeRenderedWorldMatrix` and `Transform.RenderPosition` and `RenderRotation`: the Animator's rendered pose times the subtree's pose relative to it.
- `ANIMATION_ATTACHMENT_INVALID` (Warning) from `project.validate` and at run time, with joint-name suggestions.
- FeatureTest's `BoneAttachments` scene, suite and replay in every mode.

**Acceptance**
- "BoneAttachments: an attached entity follows its bone across a clip"
- "BoneAttachments: an attachment below another attachment follows its parent's new pose"
- "BoneAttachments: an entity without a valid bone keeps its Transform and is reported"
- "BoneAttachments: a held pose changes no revision"
- "BoneAttachments: the world pause holds an attachment, and Simulate places it"
- "BoneAttachments: an animation event callback reads the placed pose"
- "BoneAttachments: an attached Kinematic body is swept with its bone"
- "BoneAttachments: a clip stepped 600 ticks ends at its committed hash", in Debug and Release.
- "RenderExtraction: an attached subtree renders at its Animator's rendered pose"
- "RenderExtraction: a scene without attachments extracts as before"
- `test_animation.py`'s attachment case; the `BoneAttachments` suite passes in the editor, Release and Dist; `BoneAttachments.replay` verifies at one hash in Debug, Release and Dist.

**How the game will check it**
- The staff, its own mesh on a `BoneAttachment` to `DEF-hand.R`, stays in the fist within a millimetre in the Sword_Attack and Roll clips: "BoneAttachments: an attached entity follows its bone across a clip" and the `BoneAttachments` suite's 1 mm check against `Animator:GetJointTransform`.
- The Warden folds the staff during the dash (a `Bone`, `Offset` or `Rotation` write from a task, in force the same tick) or hides it (`Active` false): the suite's bone switch; the roll's screenshot is the game's own check.
- Every replay still verifies at its hash: the attachment is fixed-step, hashed state, and no committed hash moves; `BoneAttachments.replay` in Debug, Release and Dist.

**Parallelization**: W41.1 (attachments in the session), then W41.2 (coverage, documents and the editor), after `milestone/m41` merges main with brief 21's third fix.

## M42 — Planar reflections

**Scope.** Phase 7, after M41, in one batch with it by default (`Docs/Decisions/0058-m41-bone-attachments.md`, as amended; `Docs/Decisions/0059-m42-planar-reflections.md` decisions 2 to 4). World Tree's brief 23 is a flat surface that is a true mirror, delivered in three waves:
- **W42.1:** a `PlanarReflection` component on the glass, rendered from the camera mirrored in its plane, with the component, the plan and the cap.
- **W42.2:** the mirror view, a lighter path clipped at the plane by `SV_ClipDistance`, sampled by the glass's own material in place of its probe and SSR terms.
- **W42.3:** stats, perf, the golden, FeatureTest and the documents.

Its milestone end is phase 7's batch gate: `CI.py --milestone`.

**Deliverables**
- **The component.** `PlanarReflection {Normal, Offset, ResolutionScale}` (Probes), extracted at the rendered pose in every view, the bake's excepted.
- **The pass.** `PlanarReflections` runs first in the Forward stage. It renders at most `MaxPlanarReflectionsPerView` (4) mirror views per renderer, the largest on screen first, through the mirror view's path:
  - a rigid mirrored camera, clipped at the plane;
  - the prepass, light clusters, the forward passes, the terrain, the sky, particles and a mip chain;
  - the main view's shadows and probes;
  - fog from the glass on.

  A mirror past the cap, out of view or facing away falls back to today's probe and SSR.
- **The device feature.** `shaderClipDistance` is required.
- **Stats and perf.**
  - `stats.get`'s `planarReflections`, `droppedPlanarReflections`, `culledPlanarReflections` and `planarReflectionEntities`, and the `PlanarReflection0` to `3` rows, each timing its mirror's whole view, its light clusters included.
  - The readout's `PlanarReflections` and `DroppedPlanarReflections`.
  - Perf.py's `reflections/Mirrors3/gpuMs`, with a budget of 2.0 ms.
- **Validation.** `RENDER_REFLECTION_INVALID` (Warning): no mesh to show the reflection, or a mesh off the plane, with the axis suggested.

**Acceptance**
- "PlanarReflections: the mirrored camera is rigid and maps the plane to the view's pixels mirrored"
- "PlanarReflections: a reflection faces the camera only from its reflecting side"
- "PlanarReflections: reflections rank by screen area with ties by UUID"
- "RenderExtraction: a planar reflection is extracted at its rendered pose in every view"
- "PlanarReflections: a mirror shows the view a camera mirrored in its plane sees"
- "PlanarReflections: nothing behind the plane appears in a mirror"
- "PlanarReflections: a view draws at most four reflections, and a mirror past the cap draws as without one"
- "PlanarReflections: a mirror seen in a mirror shows its fallback"
- "PlanarReflections: SSR does not trace a planar mirror's pixels"
- "PlanarReflections: the main view's shadows shade a reflection"
- "PlanarReflections: a reflection of a moving plane follows its rendered pose"
- "PlanarReflections: a mirror scene renders the same bytes after a device loss"
- `Golden: PlanarReflections`, with every existing golden byte-identical.
- `test_planar_reflections.py` passes.
- The `PlanarReflections` suite passes in the editor, Release and Dist.
- Perf.py's `reflections/Mirrors3/gpuMs` is within 2.0 ms at the gate's perf capture (warning-only).

**How the game will check it**
- **The Mirror Hall's north mirror shows the Warden's back,** mirrored, at its distance, with the floor whole, the sky above and a husk behind it.
  - "PlanarReflections: a mirror shows the view a camera mirrored in its plane sees" and "nothing behind the plane appears in a mirror".
  - `Golden: PlanarReflections`: its marker on an object's back, its clipped box, its sky and fog.
- **`Mirror.material` stays as it is,** with the component on the glass, and the aurora mirror's reflection turns with it: "PlanarReflections: a reflection of a moving plane follows its rendered pose".
- **Three mirrors at 1080p cost about 2 ms or less** in a headless game view: Perf.py's metric, and `stats.get`'s `PlanarReflection<k>` rows.
- **Every suite and replay passes unchanged.** No engine hash moves. The game records again only the replays of the scenes it adds the component to.

**Parallelization**: W42.1 (CPU), then W42.2 (GPU, after `milestone/m42` merges main with brief 21's first fix), then W42.3 (coverage and documents).

## M43 — Static scenery

**Scope.** Phase 8, its first lander (`Docs/Decisions/0060-skerries-engine-program.md` decision 2; `Docs/Decisions/0061-m43-static-scenery.md` decisions 2 to 4). Skerries' S16: static scenery that costs nothing when nothing changed, so a tick and a view cost what changed and what is seen, not the scene's size. It amends Architecture §5.2's "no dirty flags" and §5.7. Delivered in three waves:
- **W43.1:** change-tracked transforms with a Debug full-recompute check and a Lint rule; a structure revision and canonical segments, so every per-tick system visits only what it needs; the `Static` component.
- **W43.2:** the render static set: cells culled on the CPU, GPU-resident instance records drawn through per-view indices in every mesh view, and static shadow casters batched per face after the cull.
- **W43.3:** stats, the readout, Perf.py's metrics, FeatureTest, the Python case and the documents.

The render thread and GPU-driven rendering stay cut (ADR 0028 decision 2; ADR 0060 question 5). Its milestone end is phase 8's batch gate: `CI.py --require-clang-cl`.

**Deliverables**
- **Change tracking.** `TransformSystem::Update` recomputes only the subtrees written since the last update, bit-identical to a full pass; the interpolation snapshot and the frame-phase write tagging follow the changed list. `Scene::MarkTransformWritten` for the physics writers, the `banned-transform-write` Lint rule, and a Debug check that recomputes everything and verifies it.
- **Incremental systems.** `Scene::GetStructureRevision()`, canonical order in per-root segments, `Scene::CollectCanonical<T...>`: physics, audio, UI layout, animation, particles, the script lifecycle order and `Scene.Find*` visit their components, in today's order.
- **The component.** `Static {Scope: Subtree | EntityOnly | NotStatic}` (Core): one `Static` on an island's scenery root covers its subtree.
- **The static set.** `RenderSnapshot::StaticSet`: 32 m cells of cached mesh items, culled per view; their records live on the GPU (`GpuResourceCache`) and draw through `InstanceIndices` (t22) into `StaticInstances` (t21) under `DrawConstantsStaticInstances`. Every mesh view takes it: the camera, picking, the debug views, mirror views and captures.
- **Shadows.** Static casters are prepared once per cell version and drawn once per key per cascade, spot tile and point face.
- **Stats and perf.**
  - `stats.get`'s `transformsUpdated`, `entitiesVisited` and `staticCellRebuilds`, and its views' `staticItems`, `staticCells`, `staticCellsVisible` and `dynamicItems`.
  - The readout's `TransformsUpdated`, `EntitiesVisited`, `StaticCellRebuilds`, `StaticItems` and `StaticCellsVisible`.
  - Perf.py's `staticScenery/20000Entities/cpuMs` (budget 2.0 ms) and `stateHash/20000Entities/ms`, warning-only, in a new capture part `staticScenery`.
- **Validation.** `SCENE_STATIC_MOVES` (Warning): a static entity with a Dynamic or Kinematic body, a CharacterController, a BoneAttachment or root motion applied.
- **Accepted limits** (`Docs/Decisions/0061-m43-static-scenery.md` decision 1 and the W43.2 record; `Docs/Backlog.md` §2 and §6): a static entity that moves renders at its current pose without interpolation and rebuilds its cell; skinned, mirrored-glass and scrolling items stay dynamic; an item whose mesh morphs by its default weights draws undeformed, the renderer warning once per entity.

**Acceptance**
- "TransformSystem: an incremental update equals the full recompute bit for bit after any sequence of edits"
- "TransformSystem: an update of a scene where nothing changed recomputes no matrix"
- "TransformSystem: a Transform written past change tracking fails the Debug full-recompute check"
- "Scene: the structure revision moves with structural changes only"
- "Scene: canonical segments equal the full canonical order after any structural edit"
- "Scene: Static marks its subtree, its entity alone, or no part of a subtree"
- "PlaySession: an unchanged static scene visits no entity in a tick"
- "PlaySession: an entity written to the same bits in the frame phase is not tagged"
- "PhysicsSystem: a tick visits only the moving bodies and the bodies whose transforms changed"
- "RenderStaticCache: a write to a static entity rebuilds only its cell"
- "RenderExtraction: a static subtree's meshes are in the snapshot's static set, not its mesh list"
- "RenderExtraction: a scene without Static extracts as before"
- "ProjectValidator: SCENE_STATIC_MOVES reports a static entity that moves every tick"
- "StaticScenery: a scene renders the same bytes with its scenery static and without"
- "StaticScenery: a view culls whole cells, so its static work follows what it sees"
- "StaticScenery: each shadow face draws one draw per key of its visible static casters"
- "StaticScenery: a moved static entity's cell rebuilds and its draw follows"
- "StaticScenery: mirror views, captures, picking and selection draw static items"
- "StaticScenery: the wireframe overlay and RENDER_NO_LIGHTING see static meshes"
- "StaticScenery: a static scene renders the same bytes after a device loss"
- `Lint.py --self-test` with the `TransformDirectWrite` fixture.
- Every existing golden byte-identical (56), and every existing interpolation case and FeatureTest's `Timing` suite unchanged.
- `test_static_scenery.py` passes.
- The `StaticScenery` suite passes in the editor, Release and Dist, and `StaticScenery.replay` verifies at one hash in Debug, Release and Dist.
- Perf.py's `staticScenery/20000Entities/cpuMs` is within 2.0 ms at the gate's perf capture, and `stateHash/20000Entities/ms` is recorded (warning-only).

**How the game will check it**
- **Dense Landfall (17,193 entities) at 60 fps in a Release export, about 2 ms for 20,000 static entities in one view.**
  - The gate: "PlaySession: an unchanged static scene visits no entity in a tick" and "StaticScenery: a view culls whole cells, so its static work follows what it sees".
  - The measure: Perf.py's `staticScenery/20000Entities/cpuMs`. The export's frame rate is the game's own check.
- **`DirectionalShadows` draws of the order of `ForwardOpaque`'s:** "StaticScenery: each shadow face draws one draw per key of its visible static casters", and `stats.get`'s pass rows.
- **Replays still verify, and a static entity that a script moves is handled:** "StaticScenery: a moved static entity's cell rebuilds and its draw follows", the `StaticScenery` suite and replay in every mode, and every committed replay at its hash. No engine hash moves.

## M44 — Wheeled vehicles

**Scope.** Phase 8, second in its fixed train order (M43, M44, M45, M46, M47, M48), merging over M43's regions. It owns `PhysicsSystem.{h,cpp}`, `PhysicsWorld.{h,cpp}` and the physics state headers for the phase, and M47 and M48 append after its entries (`Docs/Decisions/0060-skerries-engine-program.md` decisions 2 and 4; `Docs/Decisions/0062-m44-wheeled-vehicles.md`). Skerries' brief S02 is delivered in three waves:
- **W44.1:** a `MassProperties` component (a centre-of-mass offset and an inertia scale on any Dynamic body) as its first checkpoint, then Jolt's wheeled vehicles in the world: lifetimes, refusals, priorities and the friction hook M54 extends.
- **W44.2:** vehicles in the session: composition, kept wheel frames, driver input, wheel poses and the physics hash's vehicle part.
- **W44.3:** scripts, `physics.vehicleInfo`, the debug view, FeatureTest and the documents.

Its milestone end is phase 8's batch gate: `CI.py --require-clang-cl`.

**Deliverables**
- **`MassProperties {CenterOfMassOffset, InertiaScale}`** (Physics). It wraps the body's shape in Jolt's `OffsetCenterOfMassShape`, with every collider still named rightly in contacts, the ground and bounds. `PHYSICS_MASS_UNUSED` (Warning) reports one on a body that is not Dynamic, and `physics.bodyInfo` gains `centerOfMass`.
- **`WheeledVehicle`** (Vehicles) on the body's entity:
  - driver input: `Throttle`, `Steering`, `Brake`, `HandBrake`, and Manual's `Gear` and `Clutch`;
  - an engine with a torque curve;
  - an Auto or Manual transmission;
  - differentials and anti-roll bars naming wheels;
  - a pitch and roll limit;
  - a Ray, Sphere or Cylinder wheel cast.
- **`VehicleWheel`** (Vehicles) on each wheel child: radius, width, suspension, spring, steer, brakes, inertia and tyre friction curves. The child's authored pose is the wheel's neutral pose, and the engine writes the child's pose every tick from the wheel's suspension, steer and spin.
- **Grip by surface.** The ground collider's `ColliderSurface` friction, or the body's (a `TerrainCollider`'s), through one resolver that M54's terrain layers extend.
- **Reads.**
  - `WheeledVehicle:GetSpeed()`, `GetEngineRpm()`, `GetGear()` and `IsShifting()`.
  - `VehicleWheel:IsTouching()`, `GetContact()`, `GetSuspensionLength()`, `GetSuspensionForce()`, `GetRotation()`, `GetSteerAngle()`, `GetAngularVelocity()` and `GetSlip()`.
  - `physics.vehicleInfo`.
- **The rest.** Vehicles drawn with the colliders; `PHYSICS_VEHICLE_INVALID` (Error); deterministic at any Jolt thread count, the drivetrain and wheel state in the physics hash.

**Acceptance**
- "PhysicsWorld: a centre-of-mass offset moves the body's centre of mass and keeps its origin's pose"
- "PhysicsWorld: SetShape keeps a body's mass override and tells its joints the wrapped centres of mass"
- "PhysicsShape: CheckDynamicBody refuses the bodies whose mass override the world refuses"
- "PhysicsWorld: bodies without a mass override simulate bit for bit as before", with the 200-body pile at `CommittedWorldPileHash`.
- "PhysicsWorld: a compound with a centre-of-mass offset names each collider in its contacts, its ground and its sub-shape bounds"
- "PhysicsWorld: a vehicle at rest touches with every wheel within 1 cm of its rest length"
- "PhysicsWorld: full throttle reaches the analytic top speed and holds it within 2 %"
- "PhysicsWorld: a full-lock turn at 15 m/s rolls a buggy over without its lowered centre of mass and not with it"
- "PhysicsWorld: a vehicle dropped 2 m lands on its wheels"
- "PhysicsWorld: twenty-four vehicles step identically with 0, 1 and 8 Jolt threads"
- "PhysicsWorld: destroying a body destroys its vehicle first, and the vehicle's handle goes invalid"
- "PhysicsWorld: vehicle descriptions and settings Jolt would assert on are refused, and nothing reaches Jolt"
- "PhysicsWorld: a wheel's grip follows the friction of the collider it stands on"
- "PhysicsVehicles: every path that removes a vehicle's body removes its vehicle first", one case per path, under Jolt's asserts in Debug and Release.
- "PhysicsSystem: random vehicles and edits never reach a Jolt assert"
- "PhysicsVehicles: a vehicle keeps its wheels' frames when its body is created again"
- "PhysicsVehicles: wheel entities take their wheel's suspension, steer and spin, written only when they change"
- "PhysicsVehicles: a driver-input write wakes a sleeping vehicle and composes nothing"
- "PhysicsVehicles: the same buggy stops shorter on a rough surface than on a slick one, a ColliderSurface's and a TerrainCollider's alike"
- "PhysicsVehicles: one state reached through two histories steps identically"
- "PhysicsVehicles: a scene without vehicles hashes as before"
- "PhysicsVehicles: a convoy driven by planned input ends in one state with 0, 1 and 8 Jolt threads"
- "PhysicsVehicles: the convoy's state hash equals the committed constant in every configuration", in the Debug and Release unit runs.
- "ProjectValidator: PHYSICS_VEHICLE_INVALID reports a vehicle without a Dynamic body, without wheels or with a collider on a wheel"
- "PhysicsVehicles: each vehicle that cannot be made gets one PHYSICS_VEHICLE_INVALID naming its reason"
- "ProjectValidator: PHYSICS_MASS_UNUSED reports MassProperties on a body that is not Dynamic"
- "VehicleBindings: a vehicle reads its speed, revs and gear, and each wheel its contact, suspension, spin, steer and slip after the last step"
- "VehicleBindings: a vehicle not in force and a session without physics raise instead of reading"
- "PhysicsMethods: physics.vehicleInfo reports a vehicle's drivetrain and wheels in play"
- "PhysicsMethods: physics.bodyInfo reports the body's centre of mass"
- "RuntimeAutomationServer: physics.vehicleInfo reports a vehicle of the Runtime's session"
- "VehicleDebugDraw: a play session draws each wheel at its suspension with its contact, and a vehicle it did not make as refused"
- `test_physics.py`'s `test_vehicle_info_reads_a_vehicle_in_play` passes. The `Vehicles` suite passes in the editor, Release and Dist. `Vehicles.replay` verifies at one hash in Debug, Release and Dist and fails without its input.

**How the game will check it**
- **The buggy at rest has all four wheels touching, each within 1 cm of its rest length:** "PhysicsWorld: a vehicle at rest touches with every wheel within 1 cm of its rest length" and the `Vehicles` suite.
- **At full throttle it reaches its top speed and holds it:** "PhysicsWorld: full throttle reaches the analytic top speed and holds it within 2 %".
- **A full-lock turn at 15 m/s does not roll it with the centre of mass lowered:** "PhysicsWorld: a full-lock turn at 15 m/s rolls a buggy over without its lowered centre of mass and not with it", with `MassProperties` on the buggy.
- **It lands a 2 m drop on its wheels:** "PhysicsWorld: a vehicle dropped 2 m lands on its wheels" and the suite's ledge.
- **The trial's autopilot replay verifies with `strictHash` in Debug, Release and Dist:**
  - "PhysicsVehicles: a convoy driven by planned input ends in one state with 0, 1 and 8 Jolt threads" and its committed hash;
  - `Vehicles.replay` in the determinism suite;
  - Ridgeback's own replay is the game's.
- **Screenshots of the suspension compressed on landing and the wheels steered:** "PhysicsVehicles: wheel entities take their wheel's suspension, steer and spin, written only when they change". The screenshots are the game's.
- **Sand and rock feel different:** "PhysicsVehicles: the same buggy stops shorter on a rough surface than on a slick one, a ColliderSurface's and a TerrainCollider's alike". Per-layer surfaces come with M54.

**Parallelization**: W44.1 (its first checkpoint `MassProperties`, then the world's vehicles), then W44.2 (the session), then W44.3 (coverage and documents). At the landing M44 merges second, after M43: its per-tick pass moves to M43's `CollectCanonical`, its composition keys on M43's structure revision, and it appends `VehicleWheel` to `SCENE_STATIC_MOVES`' list.

## M45 — Sky and time of day

**Scope.** Phase 8, third in its one batch's fixed train order, after M43 and M44 (`Docs/Decisions/0060-skerries-engine-program.md` decision 2; `Docs/Decisions/0063-m45-sky-and-time-of-day.md` decisions 2 to 4). Skerries' S03 is a sky that follows the sun, day and night, delivered in four waves:
- **W45.1:** a `Sky` component with its Sun and Moon roles, the atmosphere on the CPU, light driving, validation, and the proof that a GPU copy reaches the view's constant buffers.
- **W45.2:** the sky on the GPU: Hillaire's LUTs, the Sky pass (sun disc, moon, stars, a 2D cloud layer), and the run-time image-based light in the existing environment slots.
- **W45.3:** probes under a moving sun: relightable bakes (irradiance volume format 2) relit by the sky, with reflection probes scaled with them.
- **W45.4:** stats, perf, FeatureTest, the Python case and the documents.

Its milestone end is phase 8's batch gate: `CI.py --require-clang-cl`.

**Deliverables**
- **The component.** `Sky {Sun, Moon, Intensity, DriveLights, Haze, Overcast, GroundAlbedo, SunDisc, MoonSize, Stars, Latitude, NorthAngle, Clouds, CloudSpeed}` (Rendering, unique per scene), extracted with its resolved Sun and Moon in every view. With `DriveLights` the Sun's and Moon light's rendered colours take the atmosphere's transmittance (the moon's also its phase); the components keep their authored colours.
- **The roles.** With a Sky, its Sun owns the fog glow, and the cascades go to the Sun above the horizon and to the Moon below it.
- **The passes.** `SkyLighting` at the end of the Ambient stage (rows `SkyLuts`, `SkyIbl`, `ProbeRelight`) and `Sky` in the Forward stage directly after `Skybox`, which M47's `Water` follows. The sky's image-based light is regenerated only when its key changes, and its SH9, fog colour and reflection scales are copied into the existing constant buffers, so no forward, terrain, SSR, probe or fog shader changes.
- **Relit probes.** `lighting.bake` under a Sky stores each irradiance probe's local light and sky transfer (format 2; version 1 is still written without a Sky). The renderer relights them as the sky changes, with no sun or sky bounce (an accepted limit). Its result names each volume `relightable`.
- **Validation.** `SKY_LIGHT_INVALID`, `SKY_ENVIRONMENT_IGNORED` and `PROBE_NOT_RELIGHTABLE` (Warnings).
- **Stats and perf.**
  - `stats.get`'s `skyUpdates` and `relitIrradianceVolumes`, and the readout's `SkyUpdates`.
  - Perf.py's `sky/Static/gpuMs` (budget 0.3 ms) and `sky/Turning/gpuMs` (0.6 ms).

**Acceptance**
- "SkyAtmosphere: the transmittance toward the sun falls with the zenith angle, reddens at the horizon and is zero below it"
- "SkyAtmosphere: the moon's illuminated fraction follows its elongation from the sun"
- "SkyAtmosphere: the stars turn about the celestial pole by the sun's hour angle"
- "SkyAtmosphere: driving the lights is idempotent and leaves the components' colours as authored"
- "SkyAtmosphere: the cascades go to the Sun above the horizon and to the Moon below it"
- "Fog: with a Sky, the glow follows its Sun"
- "RenderExtraction: a Sky is extracted with its Sun and Moon in every view, and a scene without one extracts as before"
- "SkyValidation: a Sun or Moon that names no usable light, and an Environment beside a Sky, are reported"
- "SkyLighting: a buffer copied into a view's constant buffers after their CPU writes reaches the passes that read them"
- "SkyLighting: the transmittance and multiple-scattering LUTs match their CPU reference"
- "SkyLighting: the run-time prefilter of a cube matches the environment bake's"
- "SkyLighting: a constant sky gives a constant irradiance"
- "SkyLighting: the view's ambient light, reflections and fog colour follow the sun"
- "SkyLighting: the sky's lighting is regenerated only when its key changes"
- "SkyPass: a mirror view and a probe capture draw the sky"
- "SkyLighting: a sky scene renders the same bytes after a device loss"
- "SkyLighting: a sky whose cubes cannot be created lights with the Environment and the render returns its error"
- "IrradianceVolumeData: a relightable payload round-trips, a version 1 source still reads, and a volume without a relight block writes version 1"
- "ProbeCapture: an open probe's sky transfer is the identity and a closed one's is zero"
- "ProbeRelight: an open probe relights to the sky's irradiance and a closed one to its local light"
- "ProbeRelight: the GPU relight matches its CPU reference"
- "LightingBake: a volume baked under a Sky is relightable, bakes byte-identically twice, and relights to its bake at the bake's sky"
- "ProbeRelight: a cave darkens at night and lights at noon with no bake between"
- "ProbeRelight: a reflection probe inside a relit volume dims with it"
- "ProbeValidation: a volume without a relight block under a Sky is reported"
- `Golden: SkyDay`, `Golden: SkyOvercast` and `Golden: SkyProbes`, with every existing golden byte-identical.
- `test_sky.py`: entity updates of the Sky, Scene-view screenshots that differ between dawn and noon, `stats.get`'s `skyUpdates` (1 while the sun turns, 0 when it stands still), `lighting.bake`'s `relightable`, `SKY_ENVIRONMENT_IGNORED` from `project.validate`.
- The `Sky` suite passes in the editor, Release and Dist; `Sky.replay` verifies at one hash in Debug, Release and Dist and fails without its input.
- The frozen-layout cases: `RenderPassDeclarationTests`' rows (45), the pipeline count (88), "Shaders: SharedStructsMatchReflection" with `SkyConstants`, and the existing `IrradianceVolumeData` fuzz case on its new seed.
- Perf.py's `sky/Static/gpuMs` is within 0.3 ms and `sky/Turning/gpuMs` within 0.6 ms (warning-only).

**How the game will check it**
- **Six screenshots of Landfall's cove across a day agree** (sky, sun light, ambient, the water's reflections):
  - `Golden: SkyDay`, whose glossy floor reflects the sky's cube, as M47's water will;
  - "SkyLighting: the view's ambient light, reflections and fog colour follow the sun".
- **The ranger station and the cave mouth darken at night with no bake between:**
  - `Golden: SkyProbes`;
  - "ProbeRelight: a cave darkens at night and lights at noon with no bake between";
  - "ProbeRelight: a reflection probe inside a relit volume dims with it".

  The game bakes once with its Sky in the scene.
- **The time-lapse runs without hitches, its per-frame cost at 1080p measured:** `sky/Turning/gpuMs` and `stats.get`'s `SkyLuts`, `SkyIbl`, `ProbeRelight` and `Sky` rows. The game turns its sun in its own script rather than raising the time scale.
- **Replays still verify.** `Sky.replay` verifies at one hash in renderer-none editors and rendering exports, and no committed hash moves. The Sky is hashed component data; its rendering is not.

**Parallelization**: W45.1 (CPU, and the copy's one GPU case), then W45.2 (the sky on the GPU), then W45.3 (relit probes), then W45.4 (coverage and documents). At the batch landing, M45 merges third, after M43 and M44, and adapts its single-call hunks in M43's extraction and Prepare.

## M46 — Mesh LODs, draw distance and wind

**Scope.** Phase 8 of the Skerries program, fourth in its one batch's fixed train order, after M43, M44 and M45 (`Docs/Decisions/0060-skerries-engine-program.md` decision 2; `Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md` decisions 2 to 4). Skerries' brief S04, items 1 and 3: mesh levels of detail with a cull distance per renderer, and a scene wind. Item 2, the scatter, is M49. It is delivered in four waves:
- **W46.1:** the data, disjoint from M43: meshoptimizer vendored; cooked mesh version 3 with levels and a wind stream; `GltfImporter` version 4 with authored (`MSFT_lod`, `_LOD<n>`) and generated levels and the `_WIND` attribute; Material version 3 with the demos' materials upgraded; the `RenderDistance` and `Wind` components and `Wind:Sample`.
- **W46.2:** the renderer: levels chosen per view by screen size and cross-faded with complementary dither, shadows from a coarser level, and wind displacement bit-identical in the camera's pipelines and the selection mask.
- **W46.3:** stats, perf, the goldens, FeatureTest and the documents.
- **W46.4:** the adaptation to M43's static path at landing.

Its milestone end is phase 8's batch gate: `CI.py --require-clang-cl`.

**Deliverables**
- **Mesh levels.** Cooked mesh version 3 holds up to five levels per mesh and a wind stream, level 0 unchanged, so colliders, the navigation bake, raycasts and CPU picking read level 0 alone.
  - `GltfImporter` version 4's import settings `Lods` (`None`, `FromGltf`, `Generate`), `LodScreenSizes`, `LodTriangleRatios`, `LodMaxError` and `Wind` (the block of every material the file imports). A `.meta` without them reads their defaults.
  - Authored levels come from a node's `MSFT_lod` extension, its `MSFT_screencoverage` giving the switch sizes, or from sibling nodes `<name>_LOD<n>`.
  - Generated levels are index-only, made per submesh by meshoptimizer's simplifier with locked borders.
  - The `_WIND` attribute (branch, branch phase, flutter, bend mask) becomes the mesh's wind stream; `COLOR_0` still tints.
- **The selection.** Per view, stateless, by the projected screen size of level 0's bounding sphere times `LodBias`:
  - inside a `FadeWidth` band both levels draw, their signed fades in the instance record's `LodFade`, with complementary dither that composes with `Opacity`, through the Mask variants;
  - the sort and instancing keys gain the level, so levels never batch together;
  - casters draw the view's level plus `ShadowLodOffset`, never faded, and the selection mask the view's level;
  - at W46.4, M43's static items carry their level and fade in its per-view index entries.
- **`RenderDistance {CullDistance, LodBias, ShadowLodOffset, FadeWidth}`** in a category of its own, requiring `MeshRenderer`: beyond `CullDistance` an item fades out, then draws and casts nothing.
- **`Wind {Direction, Strength, GustStrength, GustFrequency, Turbulence}`,** one per scene.
  - Material version 3's `Wind` block (`Enabled`, `Bend`, `Branch`, `Flutter`, `Stiffness`) and the mesh's `_WIND` weights bend, sway and flutter vegetation; the demos' materials are upgraded.
  - The view's `WindConstants` (b8) carry the wind's phases, computed in double precision, and the record's `WindResponse` with `DrawFlagWind` the material's block; binding 3 of every mesh pipeline is the wind stream, or a shared stream of zeros.
  - The displacement uses `NoContraction` arithmetic without division or transcendental functions, its response saturating at 10 m/s / (1 − `Stiffness`) (10 m/s for a supple plant, `Stiffness` 0; never for `Stiffness` 1), so the prepass, the forward pass and the selection mask compute bit-identical positions, and the motion vectors follow the sway.
  - `Wind:Sample(position, time?)` reads the gusted velocity at the world's clock, in double precision with IEEE-exact operations, so every configuration gives the same bits.
- **Validation.** `ASSET_LOD_INVALID` (Warning): an authored or generated level dropped at import, or a malformed `MSFT_lod`, with its reason.
- **Stats and perf.**
  - `stats.get`'s `meshLodDraws`, `lodCrossFades` and `distanceCulledMeshes`, the Stats panel's "Mesh LODs" row, and the readout's `LodCrossFades` and `DistanceCulledMeshes`.
  - Perf.py's `lod/Forest/gpuMs`, with a budget of 3.0 ms, in the `look` part: 2,000 trees with authored levels and `_WIND` and 4,000 rocks with generated levels over a 1 km plane under a gale.
- **Coverage.** FeatureTest's `MeshLods.scene` and `Wind.scene` with their suites, `Wind.replay` (input raises the wind, and a kite hangs in it), and the golden scaffolds of `Golden: MeshLods` and `Golden: Wind`.
- **The library.** meshoptimizer v1.3 (MIT) in `Vendor/meshoptimizer/`, with precise floating point. AssetPipeline's mesh simplifier alone includes it, and no exported game links code that calls it.

**Acceptance**
- "MeshData: a version 3 payload with levels and a wind stream reads back equal"
- "MeshData: a payload whose level addresses a vertex beyond the mesh is refused"
- "GltfImporter: MSFT_lod nodes become their mesh's levels with their screen coverage"
- "GltfImporter: sibling nodes named _LOD<n> become one mesh's levels"
- "GltfImporter: a level whose submeshes differ from level 0 is dropped with ASSET_LOD_INVALID"
- "GltfImporter: generated levels share level 0's vertices and match their committed checksum", in Debug and Release
- "GltfImporter: an import without levels gives each fixture's mesh as version 3 did"
- "GltfImporter: a _WIND attribute becomes the mesh's wind stream, and the Wind setting reaches every material"
- "PhysicsComposition: a mesh collider of a mesh with levels holds level 0's triangles only"
- "MaterialData: a version 2 material loads without wind and saves as version 3"
- "MeshLod: a mesh's level follows its projected screen size times LodBias"
- "MeshLod: inside a fade band the two levels take complementary fades"
- "MeshLod: an item fades out across FadeWidth before its CullDistance and is culled beyond it"
- "MeshLod: a caster draws its view's level plus ShadowLodOffset"
- "Wind: Sample gives the committed velocity at fixed points and times", in Debug and Release
- "RenderExtraction: a mesh's RenderDistance and the scene's Wind reach the snapshot at the request's time"
- "MeshLods: across a fade band the two levels cover every pixel exactly once"
- "MeshLods: a mesh draws its coarser level below its switch's screen size"
- "MeshLods: a caster's shadow comes from its coarser level"
- "MeshLods: a mesh beyond its CullDistance draws nothing and casts no shadow"
- "Wind: the forward pass leaves no hole where the prepass covered a wind-swept mesh"
- "Wind: a calm Wind renders the same bytes as no Wind"
- "Wind: a wind-swept caster's shadow sways with it"
- "Wind: the prepass's motion vectors follow the sway"
- "MeshLods: a scene with levels and wind renders the same bytes after a device loss"
- After W46.4, the `MeshLods` and `Wind` gpu cases pass with their meshes `Static`, and "MeshLods: a scene with levels and wind renders the same bytes with its scenery static and without" (M43's byte-identity check over a scene with levels and wind; ADR 0064's W46.4 record) passes.
- `Golden: MeshLods` and `Golden: Wind`, with every existing golden byte-identical.
- `test_mesh_lods.py` and `test_wind.py` pass.
- The `MeshLods` and `Wind` suites pass in the editor, Release and Dist, and `Wind.replay` verifies at one hash in Debug, Release and Dist and fails without its input.
- Perf.py's `lod/Forest/gpuMs` is within 3.0 ms at the gate's perf capture (warning-only).

**How the game will check it**
- **Landfall's trees and rocks within the frame budget,** with `stats.get` showing the draws:
  - Perf.py's `lod/Forest/gpuMs` on 2,000 trees and 4,000 rocks;
  - `stats.get`'s `meshLodDraws`, `lodCrossFades` and `distanceCulledMeshes`.

  The 20,000 grass clumps and the scatter's draws are M49's; the Release export's frame time is the game's check.
- **Ridgeback's trees visible at 1 km from Landfall's beacon:**
  - the camera's `FarClip` raised to 3,000 m;
  - "MeshLods: a mesh draws its coarser level below its switch's screen size";
  - `Golden: MeshLods`'s farthest level.

  The screenshot is the game's.
- **The cartographer collides with tree trunks, and a replay through the trees verifies:** "PhysicsComposition: a mesh collider of a mesh with levels holds level 0's triangles only", and `Wind.replay` in all three configurations. The scatter's trunks are M49's.
- **Screenshots at wind 0 and in the storm's gale:** `Golden: Wind`, "Wind: a calm Wind renders the same bytes as no Wind" and the `Wind` suite. The storm's screenshots are the game's.
- **Every suite and replay passes unchanged.** No engine hash moves. The games upgrade their materials to version 3 in their own sessions.

**Parallelization**: W46.1 (data, disjoint from M43), then W46.2 (renderer), then W46.3 (coverage and documents), then W46.4 at landing, after `landing/phase8` holds M43, M44 and M45.

## M47 — Water

**Scope.** Phase 8, fifth in its one batch's fixed train order: after M43, M44, M45 and M46, whose entries it appends to, and before M48 (`Docs/Decisions/0060-skerries-engine-program.md` decisions 2 and 4; `Docs/Decisions/0065-m47-water.md` decisions 2 to 4). Skerries' S01 is the sea, pools and cave lakes the game floats on, with S05's grotto lake as a Rectangle under the rock. It is delivered in three waves with one internal contract:
- **W47.1:** the `Water` and `Buoyancy` components, the wave function, the point rule, the queries, `water.sample`, validation and the snapshot item. It ends with the contract checkpoint C47, which freezes the components, the wave function and the snapshot item, with the streams' interfaces stubbed (`ENGINE_CONTRACT_STUB();`), their cases marked `doctest::skip` and contract-mode checks.
- **W47.2:** two streams in parallel from C47. The physics stream builds buoyancy per collider through Jolt in PreStep. The render stream builds the `Water` pass in the Forward stage after the sky. The wave's integration replaces every stub and skip.
- **W47.3:** the `Underwater` pass, M42's planar reflection as an opt-in, stats, perf, goldens, FeatureTest and the documents.

Its milestone end is phase 8's batch gate: `CI.py --require-clang-cl`.

**Deliverables**
- **The components** (a new category, Water):
  - `Water`: `Shape` Ocean or Rectangle (`Size`, `Depth`, `Headroom`); up to 8 Gerstner `Waves` scaled by `WaveScale`; `Current`; `Density`; the look's fields. The base height is the entity's world Y, so the tide is a Translation write.
  - `Buoyancy`: `Water`, `BuoyancyScale`, `LinearDrag`, `AngularDrag`; it requires a RigidBody.
  - One Ocean per scene. A Rectangle's volume masks the Ocean, and the scene view's annotations outline it.
- **The waves.** A pure function of the water and the world's time, in double precision with DetMath, the same in every configuration. Edit scenes show them at time 0.
- **The queries.**
  - `Water:SampleHeight`, `SampleNormal`, `SampleVelocity` and `IsUnderwater`;
  - `Physics.SampleWater`, which takes the topmost Rectangle holding the point, else the Ocean;
  - `water.sample`, and `physics.bodyInfo`'s buoyancy block.
- **Buoyancy.** PreStep item 4c, after M44's vehicles (4b): each collider submerged against the surface under its centre through Jolt's submerged volume, at the physical force `ρ g V` against the water's `Density`.
- **The look.** The `Water` pass after the sky, before SSR:
  - refraction of the opaque scene and absorption by depth;
  - shore and crest foam, drifting detail normals;
  - the light loop, shadows and fog;
  - the environment, the probes and SSR on the surface;
  - a clipmap to the horizon at a fixed cost.

  The `Underwater` pass, first in HdrPost, gives the view under any water and the waterline. A `PlanarReflection` on a Water reflects in its base plane. The sea stays out of mirror views and probe bakes.
- **Stats and perf.**
  - `stats.get`'s `waterSurfaces` and `underwater`, the `WaterRefraction`, `Water` and `Underwater` rows, and the readout's `WaterSurfaces`;
  - Perf.py's `water/Ocean/gpuMs` (1.0 ms), `water/Underwater/gpuMs` (0.3 ms) and `water/Buoyancy64/tickMs` (1.0 ms), warning-only: the first two in the `look` part, the third in a new `water` part.
- **Validation.** `WATER_INVALID`, `WATER_WAVES_TOO_STEEP` and `PHYSICS_BUOYANCY_INVALID` (Warnings).

**Acceptance**
- "WaterWaves: a calm water is flat at its base height"
- "WaterWaves: a Gerstner surface's sampled height lies on the displaced surface within 1 mm"
- "WaterWaves: the normal is the height's gradient and the velocity its time derivative"
- "WaterWaves: the steepness is scaled so the surface never folds"
- "WaterQueries: the topmost Rectangle holds a point, ties by canonical order"
- "WaterQueries: a Rectangle's volume masks the Ocean, so a cave below the sea is dry"
- "WaterQueries: a water's height follows its entity's Translation"
- "PhysicsWorld: a box of known mass floats at its analytic draft within 1 cm"
- "PhysicsWorld: each collider is submerged against its own plane"
- "Buoyancy: two pontoons pitch with a swell's slope"
- "Buoyancy: a buoyant body on calm water sleeps and a tide wakes it"
- "Buoyancy: 16 bodies on a swell end at their committed hash at Jolt thread counts 0, 1 and 8", in Debug and Release.
- "Buoyancy: a scene without Buoyancy steps as before"
- "PhysicsWorld: a body with an offset centre of mass floats at its analytic draft", added at M47's merge, on the first tree that holds M44's `MassProperties`
- "WaterBindings: Water:SampleHeight and Physics.SampleWater read the surface at the world's time"
- "RenderExtraction: a water is extracted at its rendered pose with its waves at the request's time, and at time 0 in an edit scene"
- "Water: the GPU surface equals the CPU surface within 1 mm"
- "Water: a scene without water renders the same bytes"
- "Water: shallow water shows the bottom and deep water absorbs it"
- "Water: SSR traces and composites over the water"
- "Water: a Rectangle's volume masks the Ocean"
- "Water: mirror views and probe captures leave the water out"
- "Water: a planar reflection on a water reflects the scene in its base plane"
- "Underwater: a camera under the surface sees the underwater view, and one above it does not"
- "Underwater: a camera straddling the surface draws one waterline"
- "RenderAnnotations: a Rectangle Water's volume is outlined, and an Ocean draws no outline"
- "Water: a water scene renders the same bytes after a device loss"
- `Golden: Water`, `Golden: WaterUnderwater` and `Golden: WaterWaterline`, with every existing golden byte-identical.
- `test_water.py` passes.
- The `Water` suite passes in the editor, Release and Dist.
- `Water.replay` verifies at one hash in Debug, Release and Dist.
- Perf.py's three water metrics are within their budgets at the gate's perf capture (warning-only).

**How the game will check it**
- **A 400 kg boat with four float points settles at its waterline within 2 cm after 5 s, pitches and rolls on the storm's swell, and its replay verifies with `strictHash` everywhere:**
  - the `Water` suite's boat cases, "PhysicsWorld: a box of known mass floats at its analytic draft within 1 cm" and "Buoyancy: two pontoons pitch with a swell's slope";
  - `Water.replay` in the determinism suite's four runs.
- **Landfall's cove at noon and dusk** shows sand through the shallows, foam on the beach, the swell to the horizon and the islands reflected far out: `Golden: Water`, "shallow water shows the bottom and deep water absorbs it" and "SSR traces and composites over the water".
- **The cartographer reads the height under its feet:** `Physics.SampleWater`'s `Depth` and "WaterBindings: Water:SampleHeight and Physics.SampleWater read the surface at the world's time".
- **The cost of a full-screen sea at 1080p:** Perf.py's `water/Ocean/gpuMs` and `stats.get`'s `WaterRefraction` and `Water` rows.
- **The Hollows' grotto lake (S05)** is a Rectangle under the plateau: "WaterQueries: a Rectangle's volume masks the Ocean, so a cave below the sea is dry" and "Water: a Rectangle's volume masks the Ocean".
- **No committed hash moves.** The game records again only the replays of the scenes it adds water or buoyancy to.

**Parallelization**: W47.1 (the CPU half, ending with the contract C47), then W47.2's physics stream and render stream in parallel, integrated, then W47.3 (the views, coverage and documents). At the landing M47 merges fifth and adds the floating case with M44's offset centre of mass.

## M48 — Characters off the ground and on light bodies

**Scope.** Phase 8, its last lander, in one batch with M43 to M47 (`Docs/Decisions/0060-skerries-engine-program.md` decisions 2, 4 and 7; `Docs/Decisions/0066-m48-characters-off-the-ground-and-on-light-bodies.md` decisions 2 to 4). It covers two Skerries briefs. S17 gives a character a vertical velocity off the ground: a per-tick free move, with no field and no hash move. S19 lets a character stand on a Dynamic body lighter than it: a light body supports the character standing on it, which M34's rule did not allow. It lands in three waves:
- **W48.1:** `CharacterController:MoveFree(velocity)`. In the air the character takes the velocity whole, with no gravity and no floor sticking; on the ground it is `Move`. `physics.bodyInfo` reports `lastMove`.
- **W48.2:** S19's investigation first: a four-crossing bridge case of the brief's shape that fails on the base, with the cause recorded. Then the fix, which is outcome (a): the walkable surface of the light body a character stands on holds it on top, and the body's velocity never becomes the character's.
- **W48.3:** FeatureTest's scene, suite and replay, the Python case, the documents, the skills and the generated references.

Its milestone end is phase 8's batch gate: `CI.py --require-clang-cl`.

**Deliverables**
- **The free move.** `CharacterController:MoveFree(velocity: vector)`, consumed by the next PreStep. The last `Move` or `MoveFree` of a tick wins. It is checked as `Move` is (each component at most `MaxCharacterSpeed`).
  - **In the air:** the whole velocity, vertical part included, with no gravity and stick-to-floor off. The stair step stays.
  - **Grounded:** exactly `Move`, so a swimmer reaching the bottom stands, and a climber steps off at the top with a forward `Move`.
  - **The interfaces.** `CharacterController::Update` takes a `CharacterMoveMode` (Walk by default), a reviewed change to the frozen `CharacterController.h`. No field is added, so M55's `RideGround` stays the next one.
- **Characters on light bodies.** A Dynamic body lighter than the character's `Mass` supports the character standing on it. Its walkable surface lifts the character as it rises, and an overlap is pushed out within the update, so the character never sinks into it.
  - **No launch.** Its velocity never becomes the character's.
  - **From light body to light body** (ADR 0066 decision 4, question 8, from W48.2's investigation): while the character stands on a light body, another light body's walkable face is walked onto as any ground, so the next plank of a bridge where the deck climbs is no wall.
  - **What stays M34's.** Its other faces and every other light body still never push the character. A light body is never a stair and never squeezes. It takes at most its own weight. The walk pushes it with at most `Mass` × 9.81 N.
  - **The changed test.** M34's "passes up through it" case becomes "lifts it on its surface and gives it none of its velocity".
  - **Outcome (b) is not taken.** No validation code is added.
- **Observability.** `physics.bodyInfo`'s `lastMove` ("Walk" or "Free"). `GetVelocity`'s description says it is the velocity the update asked for.
- **FeatureTest.** `CharacterMoves.scene` with its suite `Physics.CharacterMoves` and `CharacterMoves.replay`:
  - a swim held 1.3 m under a computed swell;
  - a 6 m ladder;
  - four crossings of a bridge of thirteen hinged 25 kg planks.

**Acceptance**
- "CharacterController: a free move in the air takes the whole velocity asked, and no gravity acts"
- "CharacterController: a free move while grounded is a Move"
- "CharacterController: a free move in the air is not stuck to the floor"
- "CharacterController: a character free-moved toward a moving target height follows it within 1 mm"
- "CharacterController: a climber free-moved along a wall rises along it and steps off at the top onto the floor"
- "CharacterController: a Move in the air after a free move continues from its velocity plus gravity"
- "PhysicsSystem: a free move faster than MaxCharacterSpeed is refused"
- "PhysicsSystem: the last Move or MoveFree of a tick decides the next update"
- "PhysicsBindings: CharacterController:MoveFree reaches the next update as a free move and refuses what Move refuses"
- "PhysicsMethods: physics.bodyInfo reports a character's last move"
- "CharacterController: a character crosses a bridge of thirteen hinged 25 kg planks four times, each onto the far rim, and never sinks into a plank" (fails on the base)
- "CharacterController: a character on a light Dynamic plank that swings up under it rides its surface and keeps none of its velocity"
- "CharacterController: a light Dynamic platform rising under a character lifts it on its surface and gives it none of its velocity"
- "CharacterController: only the walkable surface of the light body a character stands on supports it, and no light body pushes it sideways"
- "CharacterController: four bridge crossings end at one pose at Jolt thread counts 0, 1 and 8"
- Every other M34 and M36 character case passes unchanged.
- `test_physics.py`'s `lastMove` case passes.
- The `Physics.CharacterMoves` suite passes in the editor, Release and Dist.
- `CharacterMoves.replay` verifies at one hash in Debug, Release and Dist.
- No committed hash moves: `Scaffold.py --check`, the determinism suite and the games suite.

**How the game will check it**
- **The swim: 20 m out and back, the feet 1.3 m (± 5 cm) under the sea for 10 s, standing in the shallows.**
  - "follows it within 1 mm" and "a free move while grounded is a Move";
  - the suite's swim against a computed swell;
  - over M47's water, the game's own suite after phase 8 lands.
- **The ladder: 6 m up, off at the top, down again.** "a climber free-moved along a wall …" and the suite's climb.
- **The autopilot's replays still verify.** A scene without `MoveFree` simulates as before, and `CharacterMoves.replay` verifies in every configuration.
- **`Ridgeback: the rope bridge carries the cartographer back again, and again`, with `PLANK_MASS` 25.**
  - The four-crossing case and the suite's bridge play the brief's numbers.
  - With its planks back at 25 kg, the game's suite is its own check.

**Parallelization**: W48.1 (S17), then W48.2 (S19: the base run before the fix), then W48.3 (coverage and documents). The milestone lands last in phase 8's batch: in PreStep its change is inside item 5, after M44's 4b and M47's 4c. At its merge it sets `EngineVersionString` to 0.9.0 and regenerates FeatureTest.

## M49 — Scatter

**Scope.** Phase 9 of the Skerries program, fourth in its fixed train order (M53, M50, M51, M49, M52), merging over M50's and M51's regions; it owns `ShadowPass`, Prepare, the static path and the snapshot for the phase (`Docs/Decisions/0060-skerries-engine-program.md` decision 2 and its phase 9 ledger; `Docs/Decisions/0068-m49-scatter.md` decisions 2 to 4). Skerries' brief S04, item 2: instances of a few meshes scattered over a terrain without an entity each, painted per terrain layer and by brush, drawn through M43's static path with M46's levels, fade and wind, with static colliders for trees and rocks. With it, S04's 0.9.0 finding: a draw distance set once per model. Delivered in three waves:
- **W49.1:** the `.foliage` instances asset (`AssetType` 20, a fuzzed reader), the `Foliage` component and its layers, placement and `foliage.edit`, the editor's brush, the per-model draw distance's import setting and cooked mesh version 4, and the validation codes.
- **W49.2:** the scatter drawn in every mesh view through the static path, its stats and device loss (the GPU half); foliage bodies, hits, characters, the hash part and the navigation bake's obstacles (the CPU half).
- **W49.3:** stats, the readout, Perf.py's metrics, FeatureTest, the golden, the Python cases and the documents.

Run-time foliage edits and impostors stay out (ADR 0060 decision 1, the owner's answer 6), and GPU-driven rendering stays cut (ADR 0028 decision 2). M52, the later lander of M49 and M52, adds the `LayerMask` member to M49's `FoliageItem` at its merge. Its milestone end is phase 9's batch gate: `CI.py --require-clang-cl`.

**Deliverables**
- **The asset.** `<name>.foliage`: per layer, instances of 24 bytes (position, a snorm quaternion, a scale) in the terrain's local space, sorted by 32 m cell, so equal sets write equal bytes; `FoliageImporter` 1; made by `asset.create {type: Foliage}` and by `foliage.edit`'s first edit.
- **The component.** `Foliage` (Terrain, requires `Terrain`): `Instances`, up to 16 `Layers` (mesh, materials, shadows, `RenderDistance`'s four fields, a `FoliageCollider` {None, Capsule, Box, Mesh} with its sizes, and the placement rules: spacing, density per terrain layer, slope and height bounds, scale range, yaw, alignment, sink depth, seed), `CollisionLayer`, `Friction`, `Restitution`.
- **Placement and editing.** `foliage.edit {entity, tool: Fill | Paint | Place | Erase | Snap | Clear, layer, points?, radius?, strength?}`, one undo step, the scene target, an MCP tool; placement on a seeded jittered grid read through one terrain-sampling function that M54 extends; the scene view's foliage brush and the inspector's Fill and Clear.
- **Drawing.** `RenderSnapshot::Foliage`; the renderer expands each Foliage into static cells, one per layer and 32 m square, culled per view and per instance, levelled, faded and swaying as static meshes, in the camera, picking, the debug views, mirrors, captures and shadows; selecting the terrain outlines no instance.
- **Physics.** One static compound body per Foliage and populated cell, in the state hash's foliage part, its origin `PhysicsBodyOrigin::Foliage` (a reviewed change of the frozen `physics.bodyInfo` wire format); rays, contacts and characters meet it as the Foliage's entity; a new version of the instances rebuilds the bodies. The navigation bake takes the colliders as obstacles, after the bodies of the world's gathered islands (M51's tiled bake), so an island's scatter joins the world's mesh.
- **Per-model draw distance.** `GltfImporter` 5's `CullDistance` setting, carried by cooked mesh 4, taken by every renderer and foliage layer whose own `CullDistance` is 0.
- **Stats and perf.** `stats.get`'s views' `foliageInstances`, `foliageCells`, `foliageCellsVisible` and `foliageInstancesVisible`; the readout's `FoliageInstances` and `FoliageInstancesVisible`; a Stats panel row; Perf.py's `foliage/Landfall26k/cpuMs` (1.0 ms) and `gpuMs` (3.0 ms), warning-only, in a new part `foliage`.
- **Validation.** `FOLIAGE_INVALID` (Warning): instances of a layer the component does not define or that has no mesh. `FOLIAGE_OFF_TERRAIN` (Warning): instances a resculpt left off the surface.
- **Accepted limits** (ADR 0068 decision 1; `Docs/Backlog.md` §2 and §6): a moving Foliage rebuilds its cells and bodies without motion vectors; a pick selects the terrain's entity; layers are identified by position; placement is edit-time only; one physics material per Foliage, whose bodies fit `MaxBodies` all or none (a refused Foliage takes them once they fit); `RenderDistance.CullDistance` 0 takes the mesh's distance; the scatter's CPU grows per cell and visible instance (`cpuMs` over its 1 ms budget, warning-only); a Capsule under a non-uniform scale takes the largest axis; a Mesh layer's shape is built at scale 1; a Foliage's bodies are made inside the tick that makes them (about 5 ms for Landfall26k). Foliage in the selection outline, the wireframe and collider overlays, `scene.raycast`, `entity.bounds` and `viewport.frame` is a §2 row.

**Acceptance**
- "FoliageData: a payload reads back equal, and equal instance sets write equal bytes"
- "FoliageData: a payload out of order, with a non-finite instance or past its limits is refused"
- "FoliageData: 10,000 seeded mutations of a payload and of a source file never crash"
- "FoliagePlacement: a stroke places the same instances in every configuration", in Debug and Release
- "FoliagePlacement: an instance grows only where its terrain layers' density, slope and height allow it"
- "FoliagePlacement: painting a stroke twice adds nothing, and Erase thins by Strength"
- "FoliagePlacement: Snap puts every instance back on a resculpted surface"
- "FoliageEditing: a stroke is one undo step that restores the source's bytes"
- "FoliageEditing: the first edit of a Foliage without instances creates and assigns its .foliage"
- "FoliageMethods: foliage.edit applies each tool on the target scene and refuses the play scene"
- "GltfImporter: the CullDistance setting reaches every mesh the file imports"
- "MeshData: a version 4 payload keeps its draw distance"
- "MeshLod: an item without its own CullDistance takes its mesh's"
- "RenderExtraction: an enabled Foliage reaches the snapshot with its layers at its world matrix"
- "RenderFoliage: a Foliage's instances form one cell per layer and 32 m square, in key order, at its world matrix"
- "PhysicsSystem: a Foliage makes one static compound body per populated cell, in cell order"
- "PhysicsSystem: a ray, a falling body and a character meet a foliage trunk, which names the Foliage's entity"
- "PhysicsSystem: a new version of a Foliage's instances rebuilds its bodies, and a scene without Foliage hashes as before"
- "PhysicsSystem: a Foliage whose bodies exceed MaxBodies creates none and reports PHYSICS_LIMIT_EXCEEDED"
- "PhysicsComposition: every PhysicsBodyOrigin has a name, Foliage included"
- "NavigationBakeInput: a Foliage's colliders join the bake input after the bodies"
- "ProjectValidator: FOLIAGE_INVALID reports instances of a layer the Foliage does not define or that has no mesh"
- "ProjectValidator: FOLIAGE_OFF_TERRAIN reports instances a resculpt left off the surface"
- "Foliage: a scatter renders the same bytes as its instances placed as static entities"
- "Foliage: a view culls whole foliage cells and fades instances out before their CullDistance"
- "Foliage: each shadow face draws one draw per key of its visible foliage casters"
- "Foliage: mirror views, captures and picking draw the scatter, and the selection outlines none of it"
- "Foliage: a new version of the instances draws the new instances"
- "Foliage: a scatter renders the same bytes after a device loss"
- "MeshLods: a mesh's imported CullDistance culls its renderers and its foliage instances beyond it"
- M52's, at its merge (phase 9's train order): "Foliage: a camera whose layers exclude a Foliage's render layer draws none of its instances".
- `Golden: Foliage`, with every other golden byte-identical.
- `test_foliage.py` passes, and the method coverage gate counts 129.
- The `Foliage` suite passes in the editor, Release and Dist, and `Foliage.replay` verifies at one hash in Debug, Release and Dist and fails without its input.
- Perf.py's `foliage/Landfall26k/cpuMs` is within 1.0 ms and `foliage/Landfall26k/gpuMs` within 3.0 ms at the gate's perf capture (warning-only).

**How the game will check it**
- **Landfall with about 20,000 grass clumps, 2,000 trees and 4,000 rocks within the frame budget, `stats.get` showing the scatter's draws and instances.**
  - The gate: "Foliage: a view culls whole foliage cells and fades instances out before their CullDistance" and "Foliage: each shadow face draws one draw per key of its visible foliage casters".
  - The measure: Perf.py's `foliage/Landfall26k/*` on the same counts; `stats.get`'s foliage fields and pass rows, which `test_foliage.py` reads. The Release export's frame time is the game's own check.
- **Ridgeback's trees visible at 1 km from Landfall's beacon:** a layer without a `CullDistance` on a mesh without one draws to `FarClip` (3,000 m) at M46's coarser levels; `Golden: Foliage`. The screenshot is the game's.
- **The cartographer collides with trunks placed by the scatter, and a replay through the trees verifies:** "PhysicsSystem: a ray, a falling body and a character meet a foliage trunk, which names the Foliage's entity", the `Foliage` suite, and `Foliage.replay` in Debug, Release and Dist.
- **Screenshots at wind 0 and in the gale:** the scatter sways as static meshes do; "Foliage: a scatter renders the same bytes as its instances placed as static entities" runs calm and in a gale. The storm's screenshots are the game's.
- **A draw distance set once per model (0.9.0):** "GltfImporter: the CullDistance setting reaches every mesh the file imports" and "MeshLods: a mesh's imported CullDistance culls its renderers and its foliage instances beyond it"; the game drops its 1,904 per-instance `RenderDistance` components.

## M50 — Island scenes in one world

**Scope.** Phase 9, second in its fixed train order (M53, M50, M51, M49, M52); it owns `Scene`, `PlaySession` and `PlaySessionPhase` for the phase, and M51, M49 and M52 build on it at their merges (`Docs/Decisions/0060-skerries-engine-program.md` decision 2 and its phase 9 ledger; `Docs/Decisions/0069-m50-island-scenes-in-one-world.md` decisions 2 to 4). Skerries' S06 items 1, 3 and 5: island scenes placed into the session's one scene under anchor entities of a persistent world scene, at ticks the simulation fixes, with ids derived from the anchor as a prefab's members' are, and the editor's world context. It amends Architecture §5.6's "additive runtime scenes are not built" and closes `Docs/Backlog.md` §6's one-scene row but for M65's part (asynchronous loading, per-island navigation tiles and asset eviction, phase 12). Delivered in three waves:
- **W50.1:** the `SubScene` component, placement under the anchor, the `SubScenes` phase (requests, Distance mode, start islands, unloads, the Proxy, the world pause), the world's scene settings rule, the script API and callbacks, the validation codes.
- **W50.2:** editor play with open islands' unsaved edits, the world context in the scene view, `play.state`'s `subScenes`, `viewport.setOptions {worldContext}`, `stats.get`, the export's strict loading of sub-scenes.
- **W50.3:** FeatureTest, the Python case, Perf.py's metrics, the four M43 rows' measurement and the documents.

Its milestone end is phase 9's batch gate: `CI.py --require-clang-cl`.

**Deliverables**
- **The component.** `SubScene {Scene, Mode: Manual | Distance, LoadOnStart, Source, Center, LoadDistance, UnloadDistance, ActivationDelayTicks, Proxy}` (Core), with the engine-written `State` (Unloaded, Preparing, Loaded, Unloading, Failed) and `ActivationTick`, serialized and hashed.
- **Placement.** An island's entities become the anchor's subtree with ids `Hash64(anchor, id)` and internal references remapped, so the same island loads with the same ids every time; an unload destroys what it placed. A load past the entity cap or of an invalid document fails, leaving the scene as it was.
- **The phase.** `PlaySessionPhase::SubScenes`, after `UiInput` and before the start flush, a world phase: a request activates at `ActivationTick` (its world tick plus `ActivationDelayTicks`); a Distance anchor loads inside `LoadDistance` and unloads beyond `UnloadDistance`; start islands are created and started with the world. The island's `OnStart`s and bodies come in its activation tick's start flush, before `FixedUpdate`.
- **The world owns the scene settings.** Placement leaves out an island's unique-per-scene components, an Ocean and a nested `SubScene`, and places its primary camera and listener as not primary.
- **Scripts.** `SubScene:Load()` and `:Unload()`; `OnSubSceneLoaded` and `OnSubSceneUnloaded` on the anchor's behaviours; the readout's `SubScenesLoaded` and `SubSceneEntities`.
- **The editor.** Play, Simulate and `play.start` of a world load its open islands with their unsaved edits (recordings, replays and test runs read every island from its file); the scene view's world context (`viewport.setOptions {worldContext}`, the Overlays popup) draws a world's islands around it, or an island's world around the island with the settings it lacks, read-only, picked as their anchors in the world's tab and as nothing in an island's, through a click or `viewport.pick`.
- **What is made inside an island is the island's.** An entity a script, a native system or `entity.create` in play makes under an island's entity leaves with the island; a world entity parented there moves to the world's root at the unload.
- **Automation and stats.** `play.state`'s `subScenes`; `stats.get`'s `subScenesLoaded` and `subSceneEntities`. No new method.
- **Validation.** `SUBSCENE_INVALID` (Warning), `SUBSCENE_NESTED` (Error), `SUBSCENE_SETTINGS_IGNORED` (Warning).
- **Export.** Pruning follows `SubScene.Scene`; a build scene's sub-scenes load strictly.
- **Perf.** Perf.py's `subScenes/Activate1500/tickMs` (budget 16.0 ms) and `subScenes/Unload1500/tickMs`, warning-only, in a new capture part `subScenes`, from profiler zones of the fixed step, the frame phase and decision 3N's four rows; the part also prints the island's preparation on its own tick and the Scene view's frame with the world context off and on.
- **FeatureTest.** `SubScenes.scene` (a world with an Ocean, a Sky, a ferry on autopilot as a Distance anchor's Source, a Manual anchor and a start island) with `SubScenes/IslandA.scene` and `SubScenes/IslandB.scene`; the `SubScenes` suite in every mode and `SubScenes.replay` from the recording suite `Record.SubScenes` (`SubScenes.jsonl` and `SubScenesReplay.jsonl`, IdSeeds 4701 and 4702).
- **Accepted limits** (`Docs/Decisions/0069-m50-island-scenes-in-one-world.md` decision 1; `Docs/Backlog.md` §2 and §6): one level of sub-scenes; an activation places the whole island in its tick and an unload leaves its assets loaded until M65; navigation queries use the world's one mesh, which M51's merge bakes over the islands, until M65; the world context is read-only; no origin rebasing (about 8 km); M43's four structural rows kept, with M50's measurement.

**Acceptance**
- "SubScenes: an island is placed under its anchor with ids derived from the anchor"
- "SubScenes: references inside an island are remapped and references out of it are kept"
- "SubScenes: an unload destroys the island and a reload places the same ids and state"
- "SubScenes: an island loads at its activation tick however the frames group the ticks"
- "SubScenes: a Distance anchor loads inside LoadDistance and unloads beyond UnloadDistance"
- "SubScenes: the proxy is disabled while its island is loaded"
- "SubScenes: an island's scene settings are left out and its primary camera and listener demoted"
- "SubScenes: a nested SubScene is left out"
- "SubScenes: a load past the entity cap fails and leaves the scene as it was"
- "SubScenes: the world pause holds requests and activations"
- "PlaySession: islands loaded at the start are created and started with the world"
- "PlaySession: a crossing that loads and unloads islands ends at one state hash in every frame grouping"
- "PlaySession: Scene.Load replaces the world with its islands"
- "ScriptEngine: OnSubSceneLoaded runs after the island's OnStart and OnSubSceneUnloaded before its OnDestroy"
- "SubSceneBindings: Load and Unload set the state and the activation tick the simulation fixes"
- "PhysicsSystem: an island's bodies come with it and go with it"
- "AudioSystem: an island's PlayOnStart sources start after its activation and stop at its unload"
- "ProjectValidator: SUBSCENE_INVALID reports an anchor that can never load"
- "ProjectValidator: SUBSCENE_NESTED reports a sub-scene that holds a SubScene"
- "ProjectValidator: SUBSCENE_SETTINGS_IGNORED reports each setting an island leaves to its world"
- "Exporter: a build scene's sub-scenes load strictly"
- "EditorPlayController: Play loads an open island with its unsaved edits"
- "RenderContextExtraction: a world's islands and an island's world join the view, picked as their anchors"
- "EditorHostViewports: context islands render in the scene view and leave its other images unchanged"
- The scene and bindings fuzz cases with their new seeds; every golden byte-identical (64), the six editor-UI images included; every committed replay at its hash.
- `test_sub_scenes.py` passes.
- The `SubScenes` suite passes in the editor, Release and Dist, and `SubScenes.replay` verifies at one hash in Debug, Release and Dist and fails without its input.
- Perf.py's `subScenes/Activate1500/tickMs` is within 16.0 ms at the gate's perf capture, and `subScenes/Unload1500/tickMs` is recorded (warning-only).

**How the game will check it**
- **Sailing from Landfall to Ridgeback in a Dist build with no frame over 33 ms, memory back after Landfall unloads:** M65's (workers, an upload budget, eviction). At M50 the measure is Perf.py's `subScenes/Activate1500/tickMs`, and the game's log of `Application.GetStats` (`SubScenesLoaded`, `SubSceneEntities`) shows each activation and the entities, bodies and voices an unload frees: "SubScenes: an unload destroys the island and a reload places the same ids and state" and "PhysicsSystem: an island's bodies come with it and go with it".
- **The crossing's autopilot replay verifies with `strictHash` in Debug, Release and Dist:** "PlaySession: a crossing that loads and unloads islands ends at one state hash in every frame grouping", and `SubScenes.replay` in the determinism suite's four runs. No engine hash moves.
- **Landfall's lit beacon visible from Ridgeback at night:** no engine work beyond the camera's `FarClip`, the per-model draw distance and fog below full opacity; the beacon lives in the world scene or on Landfall's proxy ("SubScenes: the proxy is disabled while its island is loaded").

## M51 — Tiled navigation

**Scope.** Phase 9, third in its fixed train order (M53, M50, M51, M49, M52), merging over M50's regions (`Docs/Decisions/0060-skerries-engine-program.md` decisions 2 and 4 and its phase 9 ledger; `Docs/Decisions/0070-m51-tiled-navigation.md`). Skerries' brief S14, part 1: navigation meshes of any size as tiles on one world grid, which M65's island streaming joins later, off-mesh links that paths use and report, and a run-time exclusion for the tide. Crowds, avoidance and obstacles are M62's (phase 11). Delivered in three waves, and an adaptation at its landing:
- **W51.1:** navmesh format 2 (tiles on a grid anchored at the origin, portals, links; version 1 still read and answered as before), the tiled bake built as jobs, the run-time mesh on tiles with Detour's cross-tile rules and a virtual query filter, FeatureTest's `Navigation.replay` re-recorded.
- **W51.2:** `NavLink` off-mesh links, `HeightBands` NavModifier boxes, the `MinY` query option, link crossings in `Navigation.FindPath`, `Navigation.GetAgentTypes()` and `NAV_LINK_INVALID`.
- **W51.3:** FeatureTest's `NavigationLinks` scene, suite and replay, the Python cases, Perf.py's bake metric and the documents.
- **W51.4, at its merge over M50:** the world's navigation bake places every `SubScene` anchor's island through M50's `PlaceSubScene`, so an island in a sub-scene keeps its navigation in the world's one mesh until M65.

Carving (DetourTileCache) and DetourCrowd stay out (ADR 0060 decision 1). Its milestone end is phase 9's batch gate: `CI.py --require-clang-cl`.

**Deliverables**
- **The grid.** Tiles of `NavTileCells` (256) × `CellSize` metres on one world grid anchored at the scene's origin, so an island baked alone in world space gives the tiles the world's bake gives. Detour's 22 bits of tile and polygon references per agent type replace the 4,096-cell cap.
- **Format 2.** `NavMeshData` holds each agent type's tiles, their portals and off-mesh links, and a link table of entities and kinds; its validation proves every portal on its tile's border and every link's ends within reach. Version 1 sources are read as one tile and answer every query as engine 0.9.0 did. `NavMeshImporter` stays at version 1.
- **The bake.** One heightfield per tile with Recast's border, built as jobs and assembled in grid order, byte-identical whatever the worker count; the links Detour cannot connect are left out and reported. A world scene's bake reads a bake-only copy of it with each anchor's island placed, so a saved island edit makes the world's mesh stale.
- **The run-time mesh.** One Detour mesh per agent type over its tiles. `Raycast` and `RandomPoint` follow Detour's portal rules across borders and never read an off-mesh link as an edge. `DT_VIRTUAL_QUERYFILTER` is defined for Detour and every consumer.
- **Links.** `NavLink {End, Bidirectional, Radius, Cost, AgentTypes, Kind}` (Navigation, hidden from scripts as `NavModifier` is), read by the bake. `Navigation.FindPath` returns a third value, the links it crosses `{Corner, Link, Kind}`; the script plays the leap.
- **The tide.** A `NavigationQueryOptions {MinY}` on `FindPath`, `ClosestPoint`, `Raycast` and `RandomPoint`: nothing returned lies below `MinY`. `NavModifierKind::HeightBands` splits a box's walkable surface along 0.25 m height contours, so the cut follows a beach's waterline.
- **Script reads.** `Navigation.GetAgentTypes()`.
- **Automation and the editor.** `navigation.bake` reports each agent type's tiles and links and the unconnected links; the navigation view draws tiles, portals and links. No new method.
- **Validation.** `NAV_LINK_INVALID` (Warning): an unknown agent type, ends more than a tile apart, or a link the current mesh does not hold.
- **Perf.** `navigation/150Agents/tickMs` kept on the tiled mesh; `navigation/Bake1600m/seconds` (budget 300 s, warning-only).
- **Accepted limits** (`Docs/Decisions/0070-m51-tiled-navigation.md` decision 1 and its wave records; `Docs/Backlog.md` §2 and §6): `MinY` follows polygons outside `HeightBands` boxes; tiles within 16,384 m of the origin; a link spans at most one tile and its ends reach the agent type's `MaxStep` and a cell vertically; a bake refuses an agent type whose `MaxStep` is below one `CellHeight`; a version 1 mesh keeps one tile until rebaked.

**Acceptance**
- "NavMeshData: a version 2 payload and source round-trip their tiles and links byte for byte"
- "NavMeshData: a version 1 source reads as one tile per agent type at its own bounds"
- "NavMeshData: tiles off the grid, out of order or past the reach, and portals off their border or without length, are refused"
- "NavMeshData: links outside their tile's neighbourhood, naming no link or past a tile's cap are refused"
- "NavMeshData: an agent type past Detour's 22 reference bits is refused with a hint"
- "NavMeshData: 10,000 seeded mutations of a payload never crash"
- "NavMeshBuilder: a 1.6 km strip bakes into tiles at 0.2 m cells"
- "NavMeshBuilder: equal inputs build byte-identical tiled meshes whatever the number of workers"
- "NavMeshBuilder: an island bakes the same tiles alone as beside another, on one world grid"
- "NavMeshBuilder: a link joins two ledges for its agent types, and a link whose ends find no polygon is left out and reported"
- "NavMeshBuilder: a HeightBands box splits the walkable surface along its height contours"
- "NavMeshBuilder: an input past the tile budget or the grid's reach is refused with a hint"
- "NavigationBakeInput: the hash follows the links, and a scene without links hashes as before"
- "NavigationBakeInput: a world's bake gathers each SubScene anchor's island under it, and an island's edit makes the world's mesh stale"
- "NavigationWorld: a version 1 mesh answers every query as engine 0.9.0 does"
- "NavigationWorld: paths, raycasts and random points cross tile borders"
- "NavigationWorld: a raycast across a tile border enters the polygon its portal reaches"
- "NavigationWorld: a random point around a center never follows a link and stays within its radius across tiles"
- "NavigationWorld: a path crosses a 1.2 km ridge's tiles and leaps two ledges by their links"
- "NavigationWorld: a one-way link is never walked back, and a link's cost steers the path"
- "NavigationWorld: with MinY no polygon below it is entered, and no point or corner returned lies below it"
- "NavigationWorld: tiles join across their borders at the grid's reach"
- "ScriptNavigation: FindPath reports each link it crosses with its corner, entity and kind"
- "ScriptNavigation: every query takes MinY, and options with another key or a bad value raise"
- "ScriptNavigation: GetAgentTypes lists the mesh's agent types in order, and none without a mesh"
- "ProjectValidator: NAV_LINK_INVALID reports an unknown agent type, ends more than a tile apart and a link the mesh does not hold"
- "NavigationMethods: navigation.bake reports each agent type's tiles and links, and the links it could not connect"
- "NavigationDebugDraw: the view draws each tile's polygons, each portal once, and baked and authored links as arcs"
- `CheckBuildConfig.py` passes with `DT_VIRTUAL_QUERYFILTER`; every existing navigation case is kept; every golden is byte-identical (64).
- `test_navigation.py` passes; the `NavigationLinks` suite passes in the editor, Release and Dist; `NavigationLinks.replay` and the re-recorded `Navigation.replay` verify at one hash in Debug, Release and Dist; `Scaffold.py --check` rebakes both meshes byte for byte.
- Perf.py's `navigation/150Agents/tickMs` is within 8 ms on the tiled mesh, and `navigation/Bake1600m/seconds` is recorded (warning-only).

**How the game will check it**
- **A goat paths from one end of Ridgeback to the other, leaping two ledges by links:** "NavigationWorld: a path crosses a 1.2 km ridge's tiles and leaps two ledges by their links", the `NavigationLinks` suite and replay; the game's own walk once it rebakes Ridgeback at its fine cells.
- **Sixty crabs scatter without overlapping; a goat walks round the parked buggy:** M62 (phase 11).
- **Their replays verify in every configuration:** `NavigationLinks.replay` and `Navigation.replay` in Debug, Release and Dist; the crabs' and the buggy's with M62.
- **The tide and the world's size (the brief's notes):** "with MinY no polygon below it is entered ...", "a HeightBands box splits ..." and the suite's `MinY` cases; "a 1.6 km strip bakes into tiles" and the budget case. The game drops its goal-height checks and returns to its narrow-ledge cell size.

## M52 — Camera targets and render layers

**Scope.** Phase 9, the last lander of its fixed train order (M53, M50, M51, M49, M52), in one batch with M49 to M51 and M53: at its merge it adds the `LayerMask` member to M49's `FoliageItem` and its filter to M49's and M50's draws, and as the last lander it sets `EngineVersionString` to 0.10.0, regenerates FeatureTest and records the demos' upgrades (`Docs/Decisions/0060-skerries-engine-program.md` decision 2 and its phase 9 ledger; `Docs/Decisions/0071-m52-camera-targets-and-render-layers.md` decisions 2 to 4). Skerries' S07, part 1: a camera that renders into a texture at its own size, rate and path without touching its view's history, render layers that keep an entity out of some cameras' views, and a UI element that shows a texture or a camera's image over a UV rectangle. UI rotation and masks are M58's (phase 10). Delivered in three waves:
- **W52.1:** `CameraTarget`, `CameraLayers`, `RenderLayer` and `UiRawImage`; the `RenderLayers` settings section; the items' and cameras' layer masks, the texture views and the raw images in extraction; the two validation codes.
- **W52.2:** texture views as child renderers inside their view's, on a Simple or a Full path, at their interval, at most four a view; the layer filter in every pass; the raw image in the Ui pass; captures, recovery and out-of-memory.
- **W52.3:** stats, the readout, Perf.py's metrics, FeatureTest, the golden, the Python case and the documents.

Render targets bound by materials and light layers stay out (ADR 0060 decision 1). Its milestone end is phase 9's batch gate: `CI.py --require-clang-cl`.

**Deliverables**
- **The components.** `CameraTarget {Width, Height (16 to 2048, 256), UpdateInterval (1 to 60), Path: Simple | Full}` and `CameraLayers {Layers}` on a camera; `RenderLayer {Layer}` on an entity, covering its subtree; `UiRawImage {Texture, Camera, UvRect, Color, Filter, RaycastTarget}` on a UI element.
- **Layers.** The project's `RenderLayers.Layers` (1 to 32 names, the first "Default"), copied by every host; each drawn item takes its entity's nearest `RenderLayer`, each camera its `CameraLayers` (all layers without one), and every pass skips an item outside its view's mask, shadow casters included. Bakes draw the primary camera's layers.
- **Texture views.** `RenderSnapshot::TextureViews` lists the target cameras a drawn raw image names; each renders through a child `SceneRenderer` of its view's, unregistered and covered by its parent's hooks, in the Deform stage's `TextureViews` declaration (rows `TextureView0` to `TextureView3`), its image copied to an sRGB texture the Ui pass samples. Simple: no shadows, GTAO, SSR, TAA, bloom or FXAA, exposed by its view's exposure; Full: the scene's post-processing with its own history. A camera with a `CameraTarget` is never the primary camera.
- **Stats and perf.** `stats.get`'s views' `textureViews`, `skippedTextureViews`, `droppedTextureViews` and `textureViewCameras`; the readout's `TextureViews` and `DroppedTextureViews`; `ui.tree`'s `rawImage`; Perf.py's `cameraTarget/Minimap256/gpuMs` (budget 0.5 ms) and `cameraTarget/Minimap256/cpuMs`, warning-only.
- **Validation.** `RENDER_CAMERA_TARGET_INVALID` and `RENDER_LAYER_UNKNOWN` (Warnings).
- **Upgrade.** Every tracked project takes the `RenderLayers` key (the demos through a recorded upgrade at the landing); no committed hash moves.
- **Accepted limits** (`Docs/Backlog.md` §6): a Simple texture view's lights are unshadowed; a texture view deforms skinned meshes again; a Full texture view at an interval above 1 may trail moving objects under TAA; a camera past the cap of four shows its raw images' colour; a texture view draws no Screen canvas, screen text, debug draw or editor overlay, and a raw image inside one draws its colour; a Sky's driven lights are those of the view camera's altitude; a view without a camera renders its texture views on every render from a fresh history; each texture view holds a whole target set of its size; a structural change in a layered scene resolves every static item's layer again; `viewport.pick`'s CPU ray hits every layer.

**Acceptance**
- "RenderLayers: an entity takes the nearest RenderLayer on itself or an ancestor, Default without one"
- "RenderLayers: an undeclared name draws in Default, and a camera ignores it"
- "RenderExtraction: drawn items carry their entity's layer mask and the camera its CameraLayers' mask"
- "RenderExtraction: a scene without RenderLayer or CameraLayers extracts as before"
- "RenderExtraction: a texture view is listed once per camera a drawn raw image names, in canonical order"
- "RenderExtraction: a camera with a CameraTarget is never the primary camera"
- "RenderStaticCache: a RenderLayer write rebuilds only the cells of its subtree's static items"
- "UiExtraction: a raw image draws its texture over its UV rectangle, or its colour without a source"
- "UiInteraction: a raw image with RaycastTarget catches the pointer"
- "TextureViews: a texture view renders on its interval's renders, staggered by slot"
- "ProjectValidator: RENDER_CAMERA_TARGET_INVALID reports a Primary target camera, a raw image's camera without a target and both sources set"
- "ProjectValidator: RENDER_LAYER_UNKNOWN reports a layer name the project does not declare"
- "LightingBake: a bake draws only the layers its scene's primary camera draws"
- "RenderPassDeclarations: the texture views come first in the Deform stage with a row per slot"
- "TextureViews: a texture view's image equals a capture through its camera"
- "TextureViews: a raw image of a texture view at 1:1 reads back its texels unchanged"
- "TextureViews: an entity on a layer the camera leaves out draws in no pass and casts no shadow in its view"
- "TextureViews: a texture view leaves its view's TAA and exposure history unchanged"
- "TextureViews: a view keeps a texture view's image between its interval's renders"
- "TextureViews: a view renders at most four texture views, and a raw image past the cap draws its colour"
- "TextureViews: a raw image inside a texture view draws its colour"
- "TextureViews: a Simple texture view is exposed by its view's adapted exposure"
- "TextureViews: a texture view scene renders the same bytes after a device loss"
- "TextureViews: a texture view that runs out of memory falls back for the render, which returns the error"
- "ViewportCapture: two captures of a texture view scene are byte-identical whatever the interval"
- "Foliage: a camera whose layers exclude a Foliage's render layer draws none of its instances"
- `Golden: CameraTargets`, with every existing golden byte-identical.
- `test_camera_targets.py` passes, and the `CameraTargets` suite passes in the editor, Release and Dist.
- Perf.py's `cameraTarget/Minimap256/gpuMs` is within 0.5 ms, and `cameraTarget/Minimap256/cpuMs` is recorded (warning-only).

**How the game will check it**
- **A 256 x 256 minimap updated 15 times a second, turning with the camera, with icons only it shows; its cost at 1080p measured; a screenshot.**
  - The gate: "TextureViews: an entity on a layer the camera leaves out draws in no pass and casts no shadow in its view", "TextureViews: a view keeps a texture view's image between its interval's renders" (interval 4 at 60 fps) and `Golden: CameraTargets`' minimap.
  - The measure: Perf.py's two `cameraTarget/Minimap256` metrics and `stats.get`'s `TextureView0` row; `test_camera_targets.py`'s screenshot. The minimap turns by turning its target camera; its round frame is M58's `UiMask`.
- **The chart pans and zooms with the mouse and the stick:** a script writes `UiRawImage.UvRect`; "UiExtraction: a raw image draws its texture over its UV rectangle, or its colour without a source" and the `CameraTargets` suite's pan.
- **The compass rose, the mask and the rotated widgets** are M58's (phase 10).

## M53 — Fonts from text

**Scope.** Phase 9, first in its fixed train order (M53, M50, M51, M49, M52) (`Docs/Decisions/0060-skerries-engine-program.md` decision 2: any, and its phase 9 ledger; `Docs/Decisions/0072-m53-fonts-from-text.md` decisions 2 to 4). Skerries' S18: a font baked from the characters the game's text uses, line breaking that follows UAX #14 so wrapped Japanese obeys its line-start and line-end rules, and string tables that list their locales and keys. Delivered in three waves:
- **W53.1:** libunibreak 8.0.1 vendored (approved, ADR 0060 decision 5; the approvals row's pin, amended by the lead before the fork); `FindTextLineBreaks` and UAX #14 breaking in `MeasureText` with today's space handling kept; `ui.tree`'s text lines; the conformance oracle.
- **W53.2:** FontImporter version 6, gathering a font's characters from string tables, a locale filter and a `Characters` string, rebaked when a table changes; `asset.info`'s cooked size and font atlas; `Loc.GetLocales` and `Loc.GetKeys`.
- **W53.3:** FeatureTest, the Python case and the documents.

Its milestone end is phase 9's batch gate: `CI.py --require-clang-cl`.

**Deliverables**
- **Line breaking.** `Renderer/TextLineBreaks.h`'s `FindTextLineBreaks`: UAX #14 (Unicode 17.0, LB1's default resolution, never a locale) through libunibreak, private to Renderer. `UiText`'s `Wrap` breaks at its opportunities: between ideographs, never before `。`, `、`, `！` or a small kana, never after `「`. A break after spaces keeps the rule before M53 (the last space of the run whose line fits, else the first, belonging to neither line; ADR 0072's W53.1 record); Latin also breaks after a hyphen, a dash or a slash, and a zero-width space gives the same opportunities whether or not a font bakes it, except at a paragraph's start.
- **Fonts from text.** `FontImportSettings` gains `StringTables`, `Locales` and `Characters`. The bake gathers what `Loc.Get` returns in the chosen locales, with `Characters`, `Ranges`, ASCII and Latin-1, as one sorted set; each table's source is a recorded read, so editing it reimports the font. Unchanged settings bake version 5's payload byte for byte. Missing tables, unknown locales and oversized sets are located Validation errors.
- **`Loc`.** `Loc.GetLocales(table)` in the table's order, the fallback first; `Loc.GetKeys(table)` in byte order.
- **Observation.** `ui.tree` entries' `lines`; `asset.info`'s `cookedBytes` and a font's `font {atlasSize, glyphs}`.
- **Vendoring.** `Vendor/libunibreak/` with its `VENDOR.md`, `UseLibunibreak()`, the `ModuleRules.json` restriction to `Renderer/TextLineBreaks.cpp`, `CheckBuildConfig.py`'s family and precise model with the fixture `FastMathLibunibreak`, the notices (Shipped "yes"); Unicode's `LineBreakTest.txt` as a test fixture.
- **Accepted limits** (`Docs/Decisions/0072-m53-fonts-from-text.md` decision 1; `Docs/Backlog.md` §6): UAX #14's Latin opportunities; a soft hyphen breaks without a hyphen; ambiguous-width characters break as letters; only a line feed forces a line; a table edit rebakes its fonts.

**Acceptance**
- "TextLineBreaks: every line of Unicode 17.0's LineBreakTest.txt gives its expected opportunities"
- "TextLineBreaks: seeded random codepoint sequences give one opportunity per codepoint, the last mandatory"
- "TextMeasurement: Word breaks between ideographs at the last opportunity whose line fits"
- "TextMeasurement: no wrapped line starts with a closing mark, an exclamation or a small kana, or ends with an opening bracket"
- "TextMeasurement: Latin text breaks at its spaces as before, the break space belonging to neither line"
- "TextMeasurement: a hyphenated word may break after its hyphen"
- "TextMeasurement: an opportunity inside a shaped cluster is never taken"
- The two existing pinned measurement digests unchanged in the Debug and Release unit runs.
- "UiMethods: ui.tree reports each text's lines by their byte ranges"
- "FontImporter: a font bakes the characters its string tables return in the chosen locales"
- "FontImporter: Characters, Ranges and the tables' characters bake as one sorted set, each codepoint once"
- "FontImporter: a font baked from a string table equals one baked from the same Characters"
- "FontImporter: unchanged settings bake version 5's payload byte for byte"
- "FontImporter: the import records each table's source as a read and no table as a dependency"
- "FontImporter: a missing table, a locale no table holds, ill-formed Characters or too many codepoints is a located Validation error"
- "EditorAssetManager: editing a string table reimports the fonts baked from it"
- "AssetMethods: asset.info reports an asset's cooked bytes and a font's atlas size and glyphs"
- "Loc: GetLocales lists a table's locales in its order, the fallback first"
- "Loc: GetKeys lists a table's keys in byte order"
- "Loc: GetLocales and GetKeys of an asset that is not a string table raise a located error"
- `CheckBuildConfig.py` passes on the workspace and fails on `FastMathLibunibreak`.
- `UiCjk` re-baselined with its recorded reason (its wrapped line now breaks between ideographs); every other golden byte-identical (63 on its branch).
- The `FontsFromText` suite passes in the editor, Release and Dist.
- `test_fonts_from_text.py` passes.

**How the game will check it**
- **`NotoSansJP-Regular.otf` imported from the string table alone, its cooked size a fraction of today's, the language screenshots unchanged.**
  - The gate: "FontImporter: a font bakes the characters its string tables return in the chosen locales" and "FontImporter: a font baked from a string table equals one baked from the same Characters".
  - The measure: `test_fonts_from_text.py`'s `cookedBytes` and `font.atlasSize`, through `asset.info` (about a sixteenth of today's 68.7 MB is the estimate; ASCII and Latin-1 stay baked). The screenshots are the game's own check.
- **A wrapped Japanese journal note, no line starting with `。` or `、`:** "TextMeasurement: no wrapped line starts with a closing mark, an exclamation or a small kana, or ends with an opening bracket", the oracle, and `ui.tree`'s `lines`, which the game reads with `ui_tree` (a suite cannot read lines).
- **The Language button and the strings suite reading the table:** "Loc: GetLocales lists a table's locales in its order, the fallback first", "Loc: GetKeys lists a table's keys in byte order" and the `FontsFromText` suite in every mode. The keys come in byte order, not the file's.

## M54 — Terrain for islands

**Scope.** Phase 10, the last lander of its fixed train order (M55, M56, M57, M58, M54), in one batch with M55 to M58: at its merge it appends its physics members after M55's, sets the pipeline totals to 99 over M58's 95 and records `Foliage.replay` on the merged tree, and as the last lander it sets `EngineVersionString` to 0.11.0, regenerates FeatureTest and records RollingBall's upgrade; it owns `ShadowPass` and `Terrain.slang` for the phase (`Docs/Decisions/0060-skerries-engine-program.md` decision 2 and its phase 10 ledger; `Docs/Decisions/0074-m54-terrain-for-islands.md` decisions 2 to 4). Skerries' S05 with its 2026-11-24 steep-face projection: holes in the heightfield that the drawing, the collider, the queries and the navigation bake follow; terrains casting into the sun's cascades, the spot tiles and the point faces; Terrain 2's eight layers through a second splat map, each with a side projection for steep faces and a named surface that contacts, wheels, the character's ground and `Physics.GetSurface` read. It closes `Docs/Backlog.md` §6's "casts no shadows" row and the wheel-grip row, narrows the holes row to run-time edits and §2's per-triangle materials to meshes, and re-records RollingBall's three level replays and FeatureTest's `Terrain`, `Vehicles` and `Foliage` replays (ADR 0060 decision 6, as amended in phase 10's documents commit). Delivered in four waves:
- **W54.1:** Terrain 2's form and migration; heightfield format 2 and the hole rule in the geometry, the physics, the queries, the bake and the editor's Hole and Fill; per-layer surfaces through Jolt's cell materials; the script and automation reads; the validation codes.
- **W54.2:** holes drawn; the terrain caster: its preparation in the Prepare stage, instanced chunk draws per face, the `TerrainShadows` row, M29's cache; the stats.
- **W54.3:** eight layers and the side projection in the shader; painting across two splat maps; M49's scatter over the second map.
- **W54.4:** FeatureTest, three goldens, the Python case, Perf.py's metrics and the documents; at the landing, the merge's adaptations over M55 and M58, then 0.11.0, FeatureTest's regeneration and RollingBall's upgrade and re-records on the merged tree.

Its milestone end is phase 10's batch gate: `CI.py --require-clang-cl`.

**Deliverables**
- **Terrain 2.** `Terrain` gains `SplatMap2`, `CastShadows` (true; false for migrated terrains), `ShadowLodOffset` and `TriplanarSlope`; at most eight `Layers`, each gaining `Triplanar`, `Surface`, `Friction` and `Restitution`. A migration and its format golden.
- **Holes.** Heightfield format 2 holds a hole mask (a heightfield source without holes is still written as version 1; the cooked payload is always version 2). A triangle with a hole sample has no surface, by Jolt's rule, in the drawing at every level of detail, the collider, the raycasts, `Terrain:SampleHeight` and `SampleNormal` (nil), and the navigation bake. `terrain.edit` and the editor's brush gain `Hole` and `Fill`. A hole's edge steps along the cells, so caves keep a mesh collar.
- **Shadows.** A terrain with `CastShadows` casts into the cascades, the spot tiles and the point faces at the view's chunk levels (plus `ShadowLodOffset`), one instanced draw per chunk mesh and face, holes left open, in a `TerrainShadows` row; a still terrain keeps M29's spot and point cache; a terrain off the camera's render layers casts nothing.
- **Eight layers and steep faces.** Layers 4 to 7 weighed by `SplatMap2`, which the first paint of such a layer makes; a `Triplanar` layer is drawn from the side past `TriplanarSlope`, so a cliff reads as rock. Today's four-layer terrains draw as before.
- **Surfaces per layer.** A cell's layer is its splat texel's largest weight; a layer that names a `Surface` gives its cells its friction and restitution in contacts and under a vehicle's wheels. `Physics.GetSurface(collider, point)`, `CharacterController:GetGroundSurface()`, `VehicleWheel:GetContactSurface()` and `Terrain:SampleLayer(position)` name it; `SurfaceInfo` gains `Layer` and `Name`.
- **The scatter.** M49's placement weighs the second map's layers and places nothing over a hole; `FOLIAGE_OFF_TERRAIN` names an instance a Hole stroke left standing.
- **Automation and stats.** `terrain.edit`'s `Hole`, `Fill`, layers 0 to 7, `splatMap2` and `createdSplatMap2`; `physics.bodyInfo`'s `groundSurface` (after M55's `rideBody` and `airMomentum`); the wheels' `surface`; `stats.get`'s `terrainChunks`, `terrainShadowChunks` and `terrainShadowDraws`, and a "Terrain" Stats panel row. No new method.
- **Validation.** `TERRAIN_LAYER_UNWEIGHTED` and `TERRAIN_SURFACE_UNUSED` (Warnings); `TERRAIN_SPLAT_NOT_RAW` covers `SplatMap2`.
- **Perf.** Perf.py's `terrain/Shadows/gpuMs` (budget 0.5 ms) and `terrain/Layers8/gpuCostMs` (budget 0.3 ms, a cost metric in `fog/Fog/gpuCostMs`'s baseline form), warning-only, in a new capture part `terrain`, sampled through phase 10's setup's `gpu_metric` with its `Bloom` reference row.
- **FeatureTest.** `TerrainIslands.scene` (six layers, two named surfaces, a `Triplanar` cliff, a hole over a mesh cave, a character and a buggy) with its suite in every mode and `TerrainIslands.replay` from `Record.TerrainIslands`; the goldens `TerrainShadows`, `TerrainHoles` and `TerrainLayers` (`TerrainIslands.jsonl`, `TerrainIslandsReplay.jsonl` and the three golden scaffolds, IdSeeds 5101 to 5105); `GoldenFoliage.jsonl` sets its terrain's `CastShadows` false, so `Golden: Foliage` stays byte-identical.
- **Hashes and the landing.** Terrain 2 joins every scene with a Terrain: FeatureTest's `Terrain`, `Vehicles` and `Foliage` replays are re-recorded with their reasons (`Foliage.replay` on the merged tree, over M55's `RideGround`), "TerrainCollider: a ball rolled over a terrain hashes to its committed value in every configuration" is re-pinned, and RollingBall's three levels take Terrain 2 by a recorded `Editor --upgrade`, their replays re-recorded through the bridge at 0.11.0, transcribed and audited. `SceneImporter` and `PrefabImporter` stay at version 1.
- **Accepted limits** (`Docs/Decisions/0074-m54-terrain-for-islands.md` decision 1; `Docs/Backlog.md` §2 and §6): holes one cell coarse; one layer a contact, its cell's; layer surfaces only from raw splat maps; no terrain shadow beyond `ShadowDistance`; casters at the view's chunk levels plus `ShadowLodOffset`; one `TriplanarSlope` a terrain, two more samples of a `Triplanar` layer's maps where it is steep, and the splat weights one texel a cell seen from above, so a cliff's mix follows its cells; at most eight layers; no run-time terrain edits; migrated terrains cast no shadows until set.

**Acceptance**
- "Migrations: TerrainV1 fixture upgrades to version 2, its terrains casting no shadows"
- "TerrainRegistration: a terrain holds at most eight layers"
- "HeightfieldData: a version 2 payload round-trips its holes, and a heightfield without holes writes version 1"
- "TerrainGeometry: a triangle with a hole sample has no surface, as Jolt drops it in both orientations"
- "TerrainCollider: a sphere falls through a hole and rests on the mesh below it"
- "NavigationBakeInput: a terrain's hole triangles stay out of the bake, and a terrain without holes hashes as before"
- "SceneRaycast: a ray through a terrain's hole passes it"
- "ScriptTerrain: SampleHeight, SampleNormal and SampleLayer are nil over a hole, and SampleLayer names the cell's layer"
- "TerrainEditing: Hole and Fill dabs mark and clear the samples under the brush in one undo step"
- "TerrainEditing: a Paint of a layer past 3 makes the second splat map and keeps the eight weights summing to 255"
- "TerrainEditing: a Paint on a terrain without a second splat map writes the four-layer bytes"
- "TerrainMethods: terrain.edit's Hole, Fill and eight-layer Paint write the bytes the editor's brush writes"
- "TerrainLayers: a cell's layer is its splat texel's largest weight, ties to the lower layer"
- "PhysicsSystem: a contact on a terrain takes the surface of its cell's named layer, and unnamed layers the collider's"
- "PhysicsSystem: a character's ground names the terrain layer under it"
- "PhysicsSystem: GetSurface with a point reads a terrain cell's layer surface"
- "PhysicsVehicles: the same buggy stops shorter on a terrain's rock layer than on its sand layer"
- "FoliagePlacement: densities follow the second splat map's layers, and nothing is placed over a hole"
- "ShadowPass: each face draws a terrain's visible chunks as one instanced draw per chunk mesh"
- "ShadowPass: a terrain's chunks out of the camera's view cast into a cascade that reaches them"
- "ShadowPass: a still terrain keeps the spot atlas and a point light's map cached, and a new heightfield version redraws them"
- "TerrainPass: a ridge's shadow falls across the ground behind it, and a terrain without CastShadows or off the camera's layers casts none"
- "TerrainPass: a hole shows what lies behind it, with no crack where levels meet beside it"
- "TerrainPass: eight layers draw where their two splat maps weigh them"
- "TerrainPass: a Triplanar layer draws a cliff from the side past TriplanarSlope"
- "TerrainPass: a device loss releases the hole textures and the chunk origins, and the next render draws the same image"
- "ProjectValidator: TERRAIN_LAYER_UNWEIGHTED reports layers no splat map weighs"
- "ProjectValidator: TERRAIN_SURFACE_UNUSED reports a layer surface no contact can use"
- "HeightfieldData: 10,000 seeded mutations of a payload and of 16-bit PNG and RAW heightmaps never crash" with its version 2 seeds; "SceneSerializer: 10,000 seeded mutations of a scene file never crash" and "Bindings: 10,000 seeded play-session calls reject invalid inputs before physics" with their new seeds; "TerrainCollider: a ball rolled over a terrain hashes to its committed value in every configuration" at its re-pinned value.
- `Golden: TerrainShadows`, `Golden: TerrainHoles` and `Golden: TerrainLayers`, every other golden byte-identical (the 66, and M58's `UiRotationMasks` on the merged tree), the six editor-UI images included unless the "Terrain" Stats row reaches `EditorDesignSupporting1600x900` (rendered and reviewed at the landing).
- `test_terrain.py` passes; the `TerrainIslands` suite passes in the editor, Release and Dist; `TerrainIslands.replay` verifies at one hash in Debug, Release and Dist and fails without its input; RollingBall's and FeatureTest's re-recorded replays verify at their new hashes, every other at its committed one.
- Perf.py's `terrain/Shadows/gpuMs` is within 0.5 ms and `terrain/Layers8/gpuCostMs` within 0.3 ms at the gate's perf capture (warning-only).

**How the game will check it**
- **A sunset screenshot of Ridgeback, the spine's shadow across the canyon:** "TerrainPass: a ridge's shadow falls across the ground behind it ...", `Golden: TerrainShadows` and `terrain/Shadows/gpuMs`; the game sets `CastShadows` on its migrated terrains and a `DirectionalLight.ShadowDistance` that reaches the canyon from the camera (100 m by default).
- **In the Hollows, the cartographer walks from the terrain through a hole into a mesh cave, verified by replay:** "TerrainCollider: a sphere falls through a hole and rests on the mesh below it", the `TerrainIslands` suite's walk, `TerrainIslands.replay` in the determinism suite's four runs and `Golden: TerrainHoles`; the cave keeps a mesh collar over the hole's stepped edge.
- **The same buggy stops shorter on rock than on sand; the footstep events name the layer:** "PhysicsVehicles: the same buggy stops shorter on a terrain's rock layer than on its sand layer" and "PhysicsSystem: a character's ground names the terrain layer under it"; the game's footstep animation event reads `CharacterController:GetGroundSurface().Name`.
- **Screenshots of an island with six layers:** "TerrainPass: eight layers draw where their two splat maps weigh them", "TerrainPass: a Triplanar layer draws a cliff from the side past TriplanarSlope" and `Golden: TerrainLayers`.

## M55 — Riding and seating

**Scope.** Phase 10, first in its fixed train order (M55, M56, M57, M58, M54), with no adaptation at its merge; it owns `Scene/PhysicsSystemCharacters.cpp` and the character files for the phase, so M54 appends its physics members after M55's, and M57, the later of M55 and M57, adds the seated driver's lap and the recipe's `Ground.Weight` step at its merge (`Docs/Decisions/0060-skerries-engine-program.md` decisions 2 and 4 and its phase 10 ledger; `Docs/Decisions/0075-m55-riding-and-seating.md` decisions 2 to 4). Skerries' S13: a character rides the deck it stands on rigidly, turning with it and keeping its velocity after a jump, and a character is seated in a vehicle by a tested recipe (its controller removed, its entity parented to the seat, back at an exit spot checked free by `Physics.OverlapCapsule`), with no engine seated state. It also decides what ADR 0067 left to it for S19: a loose light raft on which the water could float the character is climbed and ridden. It closes `Docs/Backlog.md` §2's light-rider row and decides §6's boarding row. Delivered in three waves:
- **W55.1:** the reproduction of S13's 0.9.0 climb on the base, then `CharacterController.RideGround`, the ride (the ridden body at rest to its rider in the update, the body's pose change applied after the world step, the turn about up), the take-off's momentum, the state hash, the unit cases.
- **W55.2:** light bodies that the water holds, `Physics.OverlapCapsule`, `CharacterController:GetRideBody()`, `physics.bodyInfo`'s `rideBody` and `airMomentum`, the seating recipe and its session cases.
- **W55.3:** FeatureTest, the Python case, the three character replays re-recorded with their reason, and the documents.

Its milestone end is phase 10's batch gate: `CI.py --require-clang-cl`.

**Deliverables**
- **The field.** `CharacterController.RideGround` (false; the component stays version 1), switched in place in play. While grounded on a Kinematic body, a Dynamic body at least as heavy as the character, or a lighter one that joints or the water hold, the character rides it: its update walks it against the body as it stands before the step, and after the step the body's pose change moves it and turns it about up. Never a Static body (foliage's included), another character or loose light debris. `InheritGroundVelocity` adds nothing while it rides; a rider's `GetVelocity()` is relative to its deck.
- **The take-off.** A character that jumps or steps off a ridden body keeps the body's velocity at its feet: the vertical part once, the horizontal part every air update until it lands, is teleported or makes a free move. Hashed.
- **Boarding a raft.** A light Dynamic body that the water floats, with room to float the character too, is walked up, stepped onto from a beach or a jetty within `StepHeight` and ridden as one joints hold, and so is a light body jointed to it; a swimmer climbs onto it within `StepHeight` of its deck, and from deeper by rising over its edge; a floating barrel that could not carry the character stays debris.
- **The query.** `Physics.OverlapCapsule(base, height, radius, rotation?, layerMask?) -> {Entity}`, a capsule standing on its base as a `CharacterController`'s, sorted by UUID, seeing sensors as every query does.
- **Seating.** The luau-gameplay skill's recipe (`characters-and-input.md`, a `DocExamples` fence, which M57 extends with its `Ground.Weight` step at its merge): keep the controller's fields, remove it, parent to the seat; to stand, try each exit point with a ray down and `Physics.OverlapCapsule` (leaving out the hits whose colliders are all triggers), unparent keeping the character's own scale, place and add the controller back. While seated the character has no inner body; a passenger carries no solid collider. A seat lost with its vehicle or its island leaves the character in the world, and the recipe stands it again.
- **Scripts and automation.** `CharacterController:GetRideBody() -> Entity?`; `physics.bodyInfo`'s `rideBody` and `airMomentum`. No new method, component, validation code or stats row.
- **FeatureTest.** `Riding.scene` (a buoyant hull circling 10 m at 5 m/s on the Ocean off a plateau's cliff, with a rider, a walker and a jumper, a Kinematic turntable, a buggy with a seat and three exit points on the flat 85 m before an 18° ramp, crates blocking one exit on the plateau, a loose 60 kg raft off a beach and a floating barrel) with the `Riding` suite in every mode, and `Riding.replay` from the recording suite `Record.Riding`: the cartographer walks to the buggy, drives it up the ramp, stands at the exit and steps off the cliff onto the circling hull's deck (`Riding.jsonl` and `RidingReplay.jsonl`, IdSeeds 5201 and 5202).
- **Hashes.** `RideGround` joins every scene with a character, and each character's part of the physics block gains its `AirMomentum`: FeatureTest's `CharacterMoves`, `Foliage` and `Surfaces` replays are re-recorded with their reason (`Foliage.replay` once more by M54 on the merged tree); no tracked demo holds a character; World Tree and Skerries re-record after phase 10. `SceneImporter` and `PrefabImporter` stay at version 1. No golden changes.
- **Accepted limits** (`Docs/Decisions/0075-m55-riding-and-seating.md` decision 1 and its wave records; `Docs/Backlog.md` §2 and §6): the ride is not swept, so a deck that carries its rider into a jetty or a ceiling overlaps it until the next update's recovery and a lift never reports its rider squeezed; Static bodies and other characters are at rest in the deck's frame; the step onto a moving deck, or off it onto other ground, is not carried, and a character made again by a field change slips one step; an upright capsule on a pitching deck sits up to its radius times (1 / cos θ − 1) off its place; loose light bodies are never ridden, and a float capacity is per body; a seated character has no inner body and a passenger's solid colliders join its vehicle's body; an engine seated state, a character riding another character and a swept ride are not built.

**Acceptance**
- "CharacterController: a riding character on a Dynamic body turned by forces in a 10 m circle at 5 m/s keeps its place on the deck within 1 mm and its facing to the deck over 600 ticks"
- "CharacterController: with InheritGroundVelocity and no RideGround the same character drifts toward the outside of the turn"
- "CharacterController: a riding character on a pitching and heaving deck stays grounded on it and never sinks into it"
- "CharacterController: a riding character on a 650 kg body climbing an 18 degree ramp at 14 m/s stays grounded where it stands"
- "CharacterController: a jump from a deck sailing at 5 m/s lands where a jump from the deck at rest would, in the deck's frame"
- "CharacterController: air momentum ends when the character lands, is teleported or makes a free move"
- "CharacterController: RideGround never rides a Static body, another character or a loose light Dynamic body"
- "CharacterController: a riding character rides a light plank that joints hold and keeps every light-body rule"
- "CharacterController: a ridden body never pushes or squeezes its rider"
- "CharacterController: a character steps from the beach onto a loose light raft that the water could float it on, and walks across its deck"
- "CharacterController: a floating light body that the water could not float the character on is still pushed aside"
- "CharacterController: riding characters end at one pose at Jolt thread counts 0, 1 and 8"
- "PhysicsWorld: ApplyBuoyancy records the capacity of a body it floats, and an application that submerges nothing clears it"
- "PhysicsSystem: RideGround switches in place and the ride moves the character before its write-back"
- "PhysicsSystem: a riding character's air momentum is in the state hash"
- "PhysicsSystem: a rider's ground destroyed, or unloaded with its island, ends the ride without moving the rider"
- "PhysicsSystem: a body whose Buoyancy is removed is no longer held by the water"
- "PhysicsSystem: OverlapCapsule reports the colliders a capsule standing on its base overlaps, sorted by UUID, within a layer mask"
- "PhysicsSystem: OverlapCapsule refuses a capsule without a cylinder and non-finite or out-of-range input"
- "PhysicsSystem: seating a character under a vehicle keeps the vehicle's body and its drive"
- "PhysicsBindings: Physics.OverlapCapsule and CharacterController:GetRideBody reach the real systems"
- "PlaySession: a character seated by the recipe follows its seat up an 18 degree climb at 14 m/s within 5 cm, facing the nose, and stands again at the first free exit point"
- "PlaySession: a character seated in an island's vehicle stays in the world at its seat's last pose when the island unloads"
- "PhysicsMethods: physics.bodyInfo reports a riding character's rideBody and airMomentum"
- "Bindings: 10,000 seeded play-session calls reject invalid inputs before physics" and "SceneSerializer: 10,000 seeded mutations of a scene file never crash" with their new seeds; "Buoyancy: 16 bodies on a swell end at their committed hash at Jolt thread counts 0, 1 and 8" at its committed hash; the `DocExamples` cases with the recipe; every golden byte-identical (66); every committed replay at its hash but the three re-recorded with their reason.
- `test_physics.py` passes.
- The `Riding` suite and the Api suites pass in the editor, Release and Dist, and `Riding.replay` verifies at one hash in Debug, Release and Dist and fails without its input.

**How the game will check it**
- **The boat turning a 10 m circle at 5 m/s on a calm sea, the character within 5 cm of its deck position over 10 s and facing the same way relative to the boat:** the cartographer's controller takes `RideGround`. "CharacterController: a riding character on a Dynamic body turned by forces ..." and the `Riding` suite's hull.
- **Walking the deck while the boat pitches on the swell, without bouncing or falling through:** "CharacterController: a riding character on a pitching and heaving deck ..." and the suite's walker.
- **Getting into the buggy and out at an exit point, in an autopilot whose replay verifies** (`RidgebackBeacon.replay`), with the driver within 5 cm of the seat at 14 m/s up the 18° pitch, facing the nose: the game seats the driver by the recipe in place of `Cartographer.Helm`'s pull. "PlaySession: a character seated by the recipe ..." and `Riding.replay` in the determinism suite's four runs; the game re-records its replays after phase 10, since `RideGround` moves every character scene's hash.
- **S19's dinghy:** with its moorings gone, the cartographer steps in from the jetty or the beach: "CharacterController: a character steps from the beach onto a loose light raft ...".

## M56 — Audio effects and ambience

**Scope.** Phase 10, "any": second in its fixed train order (M55, M56, M57, M58, M54), with no adaptation at its merge beyond appends in its regions; its `PlaySession.cpp` mix hunks land before M57's (`Docs/Decisions/0060-skerries-engine-program.md` decisions 2 and 4 and its phase 10 ledger; `Docs/Decisions/0076-m56-audio-effects-and-ambience.md` decisions 2 and 8). Skerries' S09: caves and halls that echo through one reverb at the listener, blended across zones with presets, and a per-source send; low-pass and high-pass filters per group and per source, handed to the mixing thread one setting per pull (M40's rule); start offsets, random per entity for loops, and a position that only test runs read; a fixed `Ambience` group with its own volume. It closes the offset half of `Docs/Backlog.md` §2's position row and the effects half of its music row; a position that gameplay reads stays out (ADR 0060 decision 1). It vendors verblib (approved, ADR 0060 decision 5) inside `Vendor/miniaudio`. Delivered in three waves:
- **W56.1:** `Ambience`; verblib; the voice, filter and reverb nodes behind a one-setting-per-pull mailbox; each group's dry and send chains; start frames; the session's mix (`AudioMix`); the engine's unit cases, with today's effect-free mix proved bit-identical.
- **W56.2:** `AudioSourceEffects` and `AudioReverbZone`; the listener's reverb blend in `AudioSystem`; effects and offsets on voices; the mix carried through `Scene.Load`; the world pause holding `Ambience`; the script API and `Test` reads; `audio.stats`; the zone outline in the scene view; islands' zones and offsets (M50).
- **W56.3:** FeatureTest, the Python case, Perf.py's `audio` part and the documents.

Its milestone end is phase 10's batch gate: `CI.py --require-clang-cl`.

**Deliverables**
- **The graph.** Every voice through a first-party node (its low-pass and high-pass, a dry output to its group and a send output to its group's send bus); each group's filter on its dry and send chains; one reverb node over verblib's Freeverb fed by the send buses. A voice without effects mixes bit-identically to before. Settings reach the mixing thread through a mailbox, at most one per node per pull and per `Update`; a node whose state turns non-finite resets and is counted.
- **Groups.** `AudioGroup::Ambience`, held by the world pause like `Sfx`; default sends `Sfx` and `Ambience` 1, `Music` and `Ui` 0.
- **Components.** `AudioSourceEffects {LowPass, HighPass, ReverbSend, StartOffset, RandomStartOffset}` (requires `AudioSource`) and `AudioReverbZone {Shape: Box | Sphere, HalfExtents, Radius, BlendDistance, Preset: Custom | OpenAir | Cave | Hall | Room | Underwater, RoomSize, Damping, Width, Wet, Priority}` (Audio category).
- **The listener's reverb.** Zones weighted at the listener's rendered pose (full inside, fading across `BlendDistance`), blended by priority then canonical order; dry outside every zone; presentation only. An island's zones and sources come and go with it.
- **Offsets.** `AudioSource:Play(offset)`, `StartOffset`, and `RandomStartOffset` from the entity's UUID and clip, never the session's `Random`; a loop's offset wraps; no hash moves.
- **Scripts.** `Audio.SetGroupFilter`, `GetGroupFilter`, `SetGroupSend`, `GetGroupSend` (the session's mix, restored at its end); `Test.GetAudioSource` and `Test.GetReverb` in test runs.
- **Automation.** `audio.stats`: four groups with their filters and sends, each voice's effects and start frame, the reverb and its zones' weights, `effectResets`. No new method.
- **The editor.** Zones outlined in the scene view with the editor's overlays; the generic inspector.
- **Perf.** Perf.py's `audio/Voices64/pullMs` (the baseline) and `audio/Effects64/pullCostMs` (budget 0.5 ms: each pull with the effects less the baseline's median, `fog/Fog/gpuCostMs`'s cost form), warning-only, CPU metrics through phase 10's setup's `cpu_metric`, in a new capture part `audio`.
- **FeatureTest.** `AudioEffects.scene` (a walk from a beach into a cave, one zone of each preset and shape, ambience loops at random offsets, a dry radio, a `Grotto` island with its own cave zone) and the `AudioEffects` suite in every mode (`AudioEffects.jsonl`, IdSeed 5301).
- **Sound effects' ends** (the lead's decision on W56.1's observation, ADR 0076's W56.2 record): a sound effect's 16-bit PCM registers as f32 (miniaudio's exact conversion), so a once-played clip plays its last frames, which miniaudio's conversion on the mixing thread dropped (a click shorter than 512 frames was silent); the bit-identity digest does not move.
- **Accepted limits** (`Docs/Decisions/0076-m56-audio-effects-and-ambience.md` decision 1; `Docs/Backlog.md` §2 and §6): one reverb per session, at the listener; a zone's removal steps the blend within 50 ms; a random offset is fixed per entity and clip; a group's filter applies alike to its dry signal and its send; chained voices start at their beginning; a streamed voice started at an offset under threaded decoding (windowed runs) may be silent until its seek job runs (not measured in a windowed run).

**Acceptance**
- "AudioEngine: voices without effects mix exactly as before effects existed"
- "AudioEngine: a 500 Hz low-pass keeps a 100 Hz tone within 1 dB and cuts a 5 kHz tone by more than 20 dB, and a high-pass does the reverse"
- "AudioEngine: a group's filter reaches every voice of the group, its reverb send included, and no other group"
- "AudioEngine: a filter's cutoff moves over its ramp's frames"
- "AudioEngine: two effect settings before a pull leave exactly the last"
- "AudioEngine: a burst of effect settings while a Null-backend device reads never outputs a non-finite sample"
- "AudioEngine: the reverb at wet 0 adds exact silence and an impulse leaves a tail after its dry end"
- "AudioEngine: a voice's send scales its share of the reverb and a group's send its group's"
- "AudioEngine: a voice's start frame is its first mixed frame, decoded or streamed"
- "AudioEngine: GetMix and SetMix carry every group's volume, filter and send, the Ambience group's included"
- "AudioEngine: SetMix clears the filters' and the reverb's state, so a capture after it is bit-identical across runs"
- "AudioEngine: invalid filters, sends, reverbs and start frames are InvalidArgument"
- "AudioTypes: the enums name themselves with their registry spelling" (amended: `Ambience`)
- "AudioReverbZones: a zone's weight is 1 inside, falls to 0 across BlendDistance and is 0 outside, for a box and a sphere"
- "AudioReverbZones: zones blend by priority, then canonical order, and outside every zone the wet is 0"
- "AudioReverbZones: a preset zone takes its preset's settings and a Custom zone its own fields"
- "AudioSystem: the listener's reverb follows the zones at its rendered pose at every update"
- "AudioSystem: AudioSourceEffects' filter and send reach the voice at every update"
- "AudioSystem: StartOffset starts a voice at its frame, modulo the clip for a loop, and past a once-played clip's end starts none"
- "AudioSystem: RandomStartOffset is a function of the entity's UUID and its clip alone"
- "AudioSystem: PlayAt starts the voice at its offset over the source's own offsets"
- "AudioSystem: the session's filters and sends are restored when the system is destroyed and handed over with its volumes"
- "AudioSystem: the world pause holds the Sfx and Ambience groups" (M40's "AudioSystem: the world pause holds the Sfx group only", amended and renamed)
- "AudioSystem: an update visits the scene's sources and zones only, in canonical order"
- "AudioSystem: an island's reverb zones join the listener's blend at its activation and leave it at its unload"
- "AudioSystem: an island's RandomStartOffset sources start at phases of their derived ids, one per anchor"
- "PlaySession: the group filters and sends a script set hold through Scene.Load and the mix comes back at the session's end"
- "AudioBindings: SetGroupFilter and SetGroupSend set the session's mix and the getters read the request"
- "AudioBindings: the filter and send calls refuse unknown groups, keys and values out of range, and are checked and ignored without an engine"
- "AudioBindings: AudioSource:Play takes an optional offset and refuses a negative or non-finite one"
- "AudioBindings: Test.GetAudioSource and Test.GetReverb read a source's voice and the listener's reverb in a test run"
- "AudioMethods: audio.stats reports the Ambience group, the groups' and voices' effects, the start frames and the listener's reverb"
- "RenderAnnotations: an AudioReverbZone's box or sphere is outlined with the editor's overlays"
- Added by the waves (ADR 0076's records): "AudioEngine: a once-played sound effect shorter than the mixer's processing cache plays every frame", "AudioEngine: an effect node whose output holds a non-finite sample silences that call, resets and counts it", "AudioEngine: the reverb resets on a non-finite input at a wet of 0, so its tail is clean when the wet rises", "AudioRegistration: AudioSourceEffects and AudioReverbZone are registered with their enums, requirements and ranges" and "AudioRegistration: an AudioSourceEffects cutoff is 0 or at least 10 Hz, and generation turns a lower one off".
- Amended, never weakened: "TestBindings: every registered member has its frozen availability and mutation metadata" (the new members), "EditorPlayController: failed recording replacement preserves the original session and mixer" (filters and sends), the `BuiltinComponents` count (82) and name list.
- "SceneSerializer: 10,000 seeded mutations of a scene file never crash" and "Bindings: 10,000 seeded play-session calls reject invalid inputs before physics" with their new seeds; every golden byte-identical (66), the six editor-UI images included; every committed replay at its hash.
- `test_audio.py` passes, with its effects case.
- The `AudioEffects` suite passes in the editor, Release and Dist.
- Perf.py's `audio/Effects64/pullCostMs` is within 0.5 ms at the gate's perf capture, and `audio/Voices64/pullMs` is recorded (warning-only).

**How the game will check it**
- **A suite reads back the reverb and filter state a script set, and the source positions and offsets:** `Audio.GetGroupFilter`, `GetGroupSend`, `Test.GetReverb` and `Test.GetAudioSource` ("AudioBindings: SetGroupFilter and SetGroupSend ...", "AudioBindings: Test.GetAudioSource and Test.GetReverb ..."), as FeatureTest's `AudioEffects` suite does in every mode.
- **An OBS recording of walking from the beach into a cave and of falling into the sea, for the owner to hear:** the owner's. A cave is an `AudioReverbZone` with the `Cave` preset and a `BlendDistance` at its mouth; the fall is `Water:IsUnderwater` on the camera, then `Audio.SetGroupFilter` on `Sfx` and `Ambience`; the pause menu is `Time.PauseWorld("Finish")` with the same low-pass.
- **The options' audio tab has an ambience slider:** `Audio.SetGroupVolume("Ambience", v)` ("AudioEngine: GetMix and SetMix carry every group's volume, filter and send, the Ambience group's included").

## M57 — IK and additive layers

**Scope.** Phase 10, "any": third in its fixed train order (M55, M56, M57, M58, M54); the later of M55 and M57, at its merge it adds the seated driver's lap to its suite and the `Ground.Weight` step to M55's seating recipe, and rebases its `ConsumeRequests` hunk over M56's (`Docs/Decisions/0060-skerries-engine-program.md` decision 2 and its phase 10 ledger; `Docs/Decisions/0077-m57-ik-and-additive-layers.md` decisions 2 to 4). Skerries' S12: two-bone and look-at IK through an `AnimatorIk` component, solved in the AnimationSystem phase before M41's attaching pass, in Play and Simulate; ground placement of the feet with the pelvis lowered; `Additive` Animator layers over their clip's first frame; `Animator:GetJointNames()`, which closes M41's joint-name row. A moving character's feet lag one tick, an accepted limit. Delivered in three waves:
- **W57.1:** the solvers (`Animation/AnimationIk`), `AddAnimationPose` and the `Additive` field in the blend, its root-motion rule and the scripts' layer writes, GltfImporter 6, the generated `IkRig.gltf`.
- **W57.2:** the `AnimatorIk` component and its solving pass (ground probes, targets, the look-at, the eased state), the physics in the AnimationSystem's specification, `ANIMATION_IK_INVALID`, `GetJointNames` and the three helpers.
- **W57.3:** FeatureTest, the Python case, Perf.py's metrics and the documents; at the landing, the seated lap and the recipe's `Ground.Weight` step over M55's seating (about 0.25 session).

Its milestone end is phase 10's batch gate: `CI.py --require-clang-cl`.

**Deliverables**
- **Additive layers.** `AnimatorLayer.Additive`: such a layer adds its clip's difference from the clip's first frame, by its weight, on the paths it keys; its root motion is held and adds no delta; the editor's preview shows it. `Animator:Play` and `SetWeight` keep it.
- **The component.** `AnimatorIk {Limbs (at most 4: Root, Mid, Tip, Target, Position, Rotation, Pole, Weight, RotationWeight, Ground), LookAt {Head, Neck, LeftEye, RightEye, Target, Position, Forward, Up, MaxYaw, MaxPitch, EyeMaxAngle, NeckShare, TurnSpeed, Weight}, Ground {Pelvis, Layers, ProbeAbove, ProbeBelow, FootHeight, MaxPelvisDrop, PelvisSpeed, AlignToSlope, Weight}}` (Animation, requires Animator), with the engine-written, read-only `PelvisOffset` and `LookDirection`, serialized and hashed.
- **The solving pass.** A pass of the AnimationSystem phase after every Animator was stepped and before the attaching pass, so attachments, `OnAnimationEvent`, `GetJointTransform` and the skin read the solved pose. Targets are reached in the tick a fixed-step script moves them, through the hierarchy, so a driver in its vehicle's hierarchy keeps its hands on the wheel. Nothing is solved in edit scenes or the preview.
- **Ground placement.** A ray per grounded foot from its animated position, skipping the character's own bodies and triggers; a stance foot rests `FootHeight` above the slope along its normal, a swinging foot keeps its lift, and the pelvis lowers to the lower foot, eased.
- **Scripts.** `Animator:GetJointNames()`; `AnimatorIk:SetLimbTarget`, `SetLimbWeight` and `SetLookAt`. No new method or namespace.
- **Validation.** `ANIMATION_IK_INVALID` (Warning): a missing joint (with suggestions), a broken chain, a grounded limb without a pelvis, an unknown physics layer, a neck or eyes without a head.
- **The importer.** GltfImporter 6: a rigged model's cooked prefab writes the new field, so every glTF re-imports once (FeatureTest's 19 imported glTF `.meta`s rewritten by `Scaffold.py`, its two kept `Golden/` ones staying at version 1; World Tree and Skerries after phase 10). `SceneImporter` and `PrefabImporter` stay at version 1.
- **Perf.** Perf.py's `animation/IkCharacters100/tickMs` (budget 2.0 ms) and `animation/Characters100/tickMs`, warning-only CPU tick times in `water/Buoyancy64/tickMs`'s form (the setup's `cpu_metric` prints the look's window size, which a tick time has none of), in a new capture part `animation`, with the solving pass's profiler zone printed.
- **FeatureTest.** `AnimationIk.scene` (a 30° dune with a standing and a walking character, a driver under a moving cart with its hands on the wheel and an additive lean, a watcher's look-at), the `AnimationIk` suite in every mode and `AnimationIk.replay` (`AnimationIk.jsonl` and `AnimationIkReplay.jsonl`, IdSeeds 5401 and 5402); `Animation.replay`, `BoneAttachments.replay` and `WorldPause.replay` re-recorded for the field; at M57's merge, the suite's lap of a driver seated by M55's recipe, its hands within 2 cm of the grips, on grounded feet after its exit.
- **Accepted limits** (`Docs/Decisions/0077-m57-ik-and-additive-layers.md` decision 1; `Docs/Backlog.md` §2 and §6): two-bone chains only; one tick of lag on a moving character; hands on a moving vehicle exact only in its hierarchy (M55's seating); probes read the last physics step's colliders; between ticks a target moving relative to the Animator draws up to one tick apart from its hand; a look-at holds at its limits; the reference pose is the first frame; a solve under a non-uniformly scaled chain joint is as close as its local rotations' product; a trigger collider on an entity that also holds a solid collider is ground to the probes.

**Acceptance**
- "AnimationIk: a two-bone chain puts its tip on a reachable goal within 0.1 mm"
- "AnimationIk: an unreachable goal straightens the chain toward it without flipping"
- "AnimationIk: the pole chooses the side the middle joint bends to, and no pole keeps the animated bend"
- "AnimationIk: weight 0 leaves the pose bit for bit, and the rotation weight turns the tip to the goal's rotation"
- "AnimationIk: a degenerate chain or goal leaves the pose finite and animated"
- "AnimationIk: a look-at turns the head toward its goal within its yaw and pitch limits, shared with the neck"
- "AnimationIk: the eyes turn toward the goal within their own limit"
- "AnimationIk: solved poses hash to their committed digest in every configuration"
- "AnimationPose: an additive layer adds its difference from its clip's first frame by its weight"
- "AnimationPose: an additive layer at weight 0, or sampled at its first frame, changes nothing"
- "AnimationSystem: an additive layer holds its root motion and adds no root delta"
- "AnimationSystem: the preview poses additive layers as the phase does and solves no IK"
- "AnimatorIk: on a 30-degree slope both soles rest on the ground within 2 cm and the pelvis lowers"
- "AnimatorIk: a swinging foot keeps its lift, and a probe that misses leaves its foot animated"
- "AnimatorIk: the probes skip the character's own bodies and triggers and hit only their layers"
- "AnimatorIk: a target moved in OnFixedUpdate is reached in the same tick"
- "AnimatorIk: hands on the wheel of a moving parent stay on its grips at every tick"
- "AnimatorIk: a look-at follows a target across its view at its turn speed and holds at its limits"
- "AnimatorIk: a BoneAttachment on a solved joint follows the solved pose, and animation events read it"
- "AnimatorIk: PelvisOffset and LookDirection are hashed engine state that a held pose leaves unchanged"
- "AnimatorIk: scripts, automation and the inspector read PelvisOffset and LookDirection and cannot write them"
- "AnimatorIk: the world pause holds the solved pose, Simulate solves, and edit scenes do not"
- "AnimatorIk: FindAnimatorIkIssues reports each cause of ANIMATION_IK_INVALID once per entity"
- "AnimatorIk: a character stepped 600 ticks on a slope ends at its committed hash"
- "AnimationRegistration: a layer's Additive defaults to false, and an AnimatorIk requires an Animator and holds at most four limbs"
- "ScriptAnimation: GetJointNames lists the Skeleton's joints in joint order"
- "ScriptAnimation: Play and SetWeight keep a layer's Additive"
- "ScriptAnimation: SetLimbTarget, SetLimbWeight and SetLookAt write what the next solve reads, and bad arguments are refused"
- "PlaySession: the AnimationSystem probes the physics of the scene a transition loads"
- "GltfImporter: version 6 writes a rigged model's Animator layers with Additive"
- "ProjectValidator: ANIMATION_IK_INVALID reports a missing joint, a broken chain, a limb without a pelvis and an unknown layer"
- "SceneSerializer: 10,000 seeded mutations of a scene file never crash" and "Bindings: 10,000 seeded play-session calls reject invalid inputs before physics" with their new seeds; every golden byte-identical (66); every committed replay at its hash but the three re-recorded with their reason.
- `test_animation.py`'s IK case passes.
- The `AnimationIk` suite passes in the editor, Release and Dist, with the seated lap added at M57's merge, and `AnimationIk.replay` verifies at one hash in Debug, Release and Dist and fails without its input.
- Perf.py's `animation/IkCharacters100/tickMs` is within 2.0 ms at the gate's perf capture, and `animation/Characters100/tickMs` is recorded (warning-only).

**How the game will check it**
- **The cartographer's soles on a 30° dune within 2 cm:** "AnimatorIk: on a 30-degree slope both soles rest on the ground within 2 cm and the pelvis lowers" and the suite's sole case, measuring the foot joint at `FootHeight` above the ground along its normal. The screenshot is the game's.
- **Hands on the buggy's wheel through an autopilot lap within 2 cm:** "AnimatorIk: hands on the wheel of a moving parent stay on its grips at every tick" and the suite's lap. The game's lap needs M55's seating (the driver in the vehicle's hierarchy); M57, the later lander of M55 and M57, adds the seated lap to the suite at its merge.
- **A goat's head follows the player across its view:** "AnimatorIk: a look-at follows a target across its view at its turn speed and holds at its limits" and the suite's watcher case.
- **Every replay still verifies:** `AnimationIk.replay` in the determinism suite's four runs; FeatureTest's three Animator replays re-recorded for `Additive`; World Tree and Skerries re-record once after phase 10, with `RideGround` and Terrain 2.

## M58 — UI rotation and masks

**Scope.** Phase 10, "any": fourth in its fixed train order (M55, M56, M57, M58, M54), with no adaptation at its merge beyond appends; its four masked pipelines land at 95 before M54's four, which set the totals to 99 (`Docs/Decisions/0060-skerries-engine-program.md` decisions 2 and 4 and its phase 10 ledger; `Docs/Decisions/0078-m58-ui-rotation-and-masks.md` decisions 2 to 4). Skerries' S07, part 2: UI elements that turn about their pivot with their descendants, hit tests, navigation and drags included, and masks that clip an element's descendants to its rectangle, an ellipse or its image's alpha, over images, raw images and texts on Screen and World canvases. It builds on M52's `UiRawImage` (the round minimap) and keeps M53's lines in the unturned rectangle. Delivered in three waves:
- **W58.1:** `UiRotation` and `UiMask`; turned layout through DetMath, bounds, clips and the nearest mask; hit tests, navigation and drags through turns and masks; the draw items' transforms and masks; `ui.tree`'s fields; the editor's pick; the validation code.
- **W58.2:** the four masked pipelines, the masked twins of the Ui pass's `Ldr`, `LdrDepth`, on-top and depth-tested text pipelines; turned quads and glyph runs on both canvases; the World canvases' per-fragment clip; image masks; the editor's turned outlines; device loss.
- **W58.3:** FeatureTest's suite, replay and golden, the Python case, Perf.py's metric and the documents.

Its milestone end is phase 10's batch gate: `CI.py --require-clang-cl`.

**Deliverables**
- **The components.** `UiRotation {Angle}` (degrees, clockwise on screen, about `UiRect.Pivot`, any finite value) and `UiMask {Shape: Rectangle | Ellipse | Image, ShowGraphic}` on a UI element (each requires `UiRect`). A mask clips the element's descendants, not the element; with `ShowGraphic` false the element's own image masks without drawing.
- **Layout.** Each element's transform is its chain's summed angle, evaluated once through `DetMath::SinCos` (whole quarter turns exact), turned about its pivot; its bounds decide its visibility and its descendants' clip; its nearest mask is the nearest Ellipse or Image `UiMask`, or clipping element turned off the axes, above it. Masks nest only to the nearest one: those above bound it by their boxes. An unturned tree lays out as before.
- **Interaction.** A point hits an element inside its turned rectangle, its clip and its nearest mask's shape (an Image mask by its rectangle); navigation measures turned centres; a turned slider and scroll view drag along their own axes. The `ui` hash block keeps its form.
- **Drawing.** Turned quads, glyph runs and carets on Screen and World canvases; four masked pipelines (91 to 95: World canvases draw through `LdrDepth` and the depth-tested text pipeline, and the depth target has no stencil) (`QuadBatchTarget::LdrMasked`, `LdrDepthMasked`; the TextRenderer's `TextOnTopMasked`, `TextTestedMasked`) with the shared `UiMaskConstants`: Rectangle and Ellipse analytic with a one-pixel soft edge, Image by the alpha of the element's `UiImage` frame or `UiRawImage` texture. A World canvas's turned or masked item is clipped per fragment instead of by the CPU cut. Unturned, unmasked UI keeps today's pipelines and scissors.
- **Automation and the editor.** `ui.tree`'s `rotation`, `corners` and `mask`, and the outline's `UiRotation(...)` and `UiMask(...)`; no new method. The UI preview outlines and picks turned elements and moves them (resizing is the inspector's).
- **Validation.** `UI_MASK_INVALID` (Warning): an Image mask with no image to mask by.
- **Perf.** Perf.py's `ui/RoundMinimap/gpuMs` (budget 0.1 ms, warning-only), the `Ui` row of M52's minimap scene under an Ellipse mask with turned icons and a turning rose, sampled in the fixed GPU state of phase 10's setup.
- **FeatureTest.** `UiRotationMasks.scene` and its suite in every mode, `UiRotationMasks.replay` from `Record.UiRotationMasks`, and `Golden: UiRotationMasks` (`UiRotationMasks.jsonl`, `UiRotationMasksReplay.jsonl`, `GoldenUiRotationMasks.jsonl`, IdSeeds 5501 to 5503).
- **Accepted limits** (`Docs/Decisions/0078-m58-ui-rotation-and-masks.md` decision 1; `Docs/Backlog.md` §2 and §6): only the nearest mask's shape per element; Image masks hit by their rectangle, and a raw image showing a camera masks by its rectangle; turned quads' edges unsmoothed without a mask; containers, scroll-into-view, text bounds and lines in the unturned rectangle; turned elements moved, not resized, in the UI preview.

**Acceptance**
- "UiLayout: an element without a turn in its chain lays out as before, its transform the identity"
- "UiLayout: a UiRotation turns its element clockwise about its pivot, and its descendants with it"
- "UiLayout: a whole number of quarter turns rotates exactly"
- "UiLayout: a turned element's bounds decide its visibility and its descendants' clip"
- "UiLayout: an element takes the nearest Ellipse, Image or oblique mask above it, and an axis-aligned Rectangle mask clips as ClipChildren"
- "UiLayout: a turned tree's table matches its pinned digest"
- "UiInteraction: a point hits a turned element only inside its turned rectangle"
- "UiInteraction: a masked element is hit only inside its nearest mask, an Image mask by its rectangle"
- "UiInteraction: directional navigation measures the turned centres"
- "UiWidgets: a turned slider follows the pointer along its own axis, and a turned scroll view drags along its own"
- "UiSystem: a pointer press at a turned button's corner clicks it"
- "UiExtraction: a turned or masked element's items carry its transform and its nearest mask"
- "UiExtraction: a mask whose ShowGraphic is false draws no image of its own and still masks"
- "UiPass: a run takes its item's turn and nearest mask, and splits where either changes"
- "UiPass: a World canvas's turned item keeps its clip for the masked pipelines instead of the CPU cut"
- "ProjectValidator: UI_MASK_INVALID reports an Image mask with no image to mask by"
- "UiMethods: ui.tree reports an element's rotation, its turned corners and its mask"
- "UiAuthoring: the preview picks a turned element by its turned rectangle"
- "RenderPassDeclarations: the QuadBatcher and the Text pipelines each have their masked twins"
- "RenderPassDeclarations: the Lights2D pass declares one pipeline of its program and the QuadBatcher seven" (amended, not weakened: "... and the QuadBatcher five", renamed with its count)
- "SceneSerializer: 10,000 seeded mutations of a scene file never crash" (its seed with `UiRotation` and `UiMask`)
- "UiPass: a quarter-turned image at integer scale reads back its texels turned"
- "UiPass: a turned text draws its glyphs turned with its element"
- "UiPass: an Ellipse mask draws inside its ellipse only, with a one-pixel soft edge"
- "UiPass: a Rectangle mask that covers its descendants draws the same bytes as no mask"
- "UiPass: an Image mask takes its image's alpha, and ShowGraphic false hides the image"
- "UiPass: a turned clipping element clips its descendants to its turned rectangle"
- "UiPass: a World canvas's turned and masked items are clipped to their clip and their canvas"
- "UiPass: a device loss recreates the masked pipelines and a turned, masked UI draws the same image afterwards"
- "TextureViews: a texture view under an Ellipse mask draws only inside it"
- `Golden: UiRotationMasks`, with every existing golden byte-identical (66), the six editor-UI images included.
- `test_ui_rotation_masks.py` passes; the `UiRotationMasks` suite passes in the editor, Release and Dist; `UiRotationMasks.replay` verifies at one hash in Debug, Release and Dist and fails without its input.
- Perf.py's `ui/RoundMinimap/gpuMs` is within 0.1 ms (warning-only).

**How the game will check it**
- **A 256 x 256 round minimap updated 15 times a second, turning with the camera, with icons only it shows; its cost at 1080p measured; a screenshot.**
  - Round: an element with an Ellipse `UiMask` above the minimap's raw image; "UiPass: an Ellipse mask draws inside its ellipse only, with a one-pixel soft edge", "TextureViews: a texture view under an Ellipse mask draws only inside it" and the golden's round minimap.
  - The measure: Perf.py's `ui/RoundMinimap/gpuMs` beside M52's `cameraTarget/Minimap256` metrics; `test_ui_rotation_masks.py`'s screenshot. Its rate, layers and turn are M52's (the target camera turns).
- **The compass rose turns with the camera; the chart pans and zooms with the mouse and the stick.** The rose is a `UiRotation` written in `OnFixedUpdate` from the simulated camera: "UiLayout: a UiRotation turns its element clockwise about its pivot, and its descendants with it" and the golden's turned elements. The chart's pan and zoom is M52's `UvRect`; its player arrow is a turned image.
- **FeatureTest-style screenshots of a mask and a rotated widget, focus and clicks landing on the rotated button.** `Golden: UiRotationMasks`; "UiInteraction: a point hits a turned element only inside its turned rectangle", "UiSystem: a pointer press at a turned button's corner clicks it", "UiInteraction: directional navigation measures the turned centres"; the `UiRotationMasks` suite's taps and focus, and `UiRotationMasks.replay`.

## M59 — Decals and trails

**Scope.** Phase 11, readiness order: fourth in its fixed train order (M62, M63, M60, M59, M61), after M60 and before M61, which builds on the forward layout and the particle pass it leaves; it owns the mesh pipelines' surface functions, the forward layout, the particle pass and `RenderSnapshot.h` for the phase, and its merge appends after M60's in the shared lists, the pipeline totals at 104 (`Docs/Decisions/0060-skerries-engine-program.md` decisions 2 and 4 and its phase 11 ledger; `Docs/Decisions/0080-m59-decals-and-trails.md` decisions 2 to 4). Skerries' S10: box-projected decals with a material, evaluated per light cluster inside the one surface function that the prepass, the forward pass and picking share, on meshes and terrains alike, with a `NoDecals` tag for characters and vehicles; trails recorded by distance or time and drawn by the particle pass, unlit and fogged. No decals in mirrors, probe captures or transparent surfaces. Delivered in four waves:
- **W59.1:** `Decal`, `DecalSet` and `Trail`, the decal sets' ring, trail recording (with or without an emitter in the scene), extraction with the `NoDecals` tag (dynamic, static, scattered and context items), Prepare's cap and order, the trail plan, validation, the script API.
- **W59.2:** the `Decals` pass (the decal clusters and the materials' layers) first in the DepthNormal stage, the decal arrays, the surface functions of `Scene.slang` and `Terrain.slang`, the layouts and sets, the flags, texture views' and the world context's decals, out-of-memory and device loss.
- **W59.3:** trails drawn by the Particles pass, in mirror views too.
- **W59.4:** stats, Perf.py's metric, FeatureTest's suite and golden scaffold, the two goldens, the Python case and the documents.

Its milestone end is phase 11's batch gate: `CI.py --require-clang-cl`.

**Deliverables**
- **Decals.** `Decal {Material, Size, Opacity, AngleFadeStart, AngleFadeEnd, FadeDistanceStart, FadeDistanceEnd, SortOrder, AffectBaseColor, AffectNormal, AffectRoughness, AffectEmissive}` (a new category `Decals`), a box projecting a Material's base colour, normal, roughness and metallic and emission along its -Y, drawn in edit scenes and in play. `DecalSet` (the same look, plus `Capacity` up to 4,096, `Lifetime`, `FadeInTime`, `FadeOutTime`, `RecycleFade`): a ring of world-space placements made by script, the oldest recycled and faded out first, faded by the world's time, never serialized or hashed.
- **Shading.** A `Decals` pass first in the DepthNormal stage (two pipelines of the program `Decals`: the clusters on the light grid with their own masks, and each decal material's 512 x 512 layer in three arrays); `Common/Decals.slang`'s `ApplyDecals` in both programs' surface functions, so `SceneNormals`, `SceneRoughness`, GTAO, SSR and the lit colour see a decal, fog after it. At most 1,024 decals a view (the most important, with the light cap's hysteresis) and 16 materials at once, shared by every view a frame renders; a texture view and the editor's world context draw decals too, each view under its own cap. A view without decals runs none of it.
- **Receivers.** An entity tagged `NoDecals`, or below one, receives no decal: `DrawFlagNoDecals` (64) and `TerrainFlagNoDecals` (32). Blend materials, mirrors, probe captures, the water and 2D items take none.
- **Trails.** `Trail {Emitting, Lifetime, Spacing, Interval, MaxPoints, Width, WidthKeys, Color, ColorKeys, CurveAxis, Intensity, Texture, TextureMode, TileLength, Alignment, SurfaceNormal, Blend}` (Particles): points recorded per tick in the Particles phase by distance or time, widths and colours by age or by length, a head at the rendered pose; drawn after the particles as ribbons facing the camera or lying across a surface normal (a wake on the water), the texture stretched or tiled, unlit and fogged. No new pipeline.
- **Scripts.** `DecalSet:Place(position, rotation?, size?, opacity?)`, `Clear`, `GetCount`; `Trail:Clear`, `GetPointCount`; `Test.GetDecalSetDigest`, `Test.GetTrailDigest`.
- **Observation.** `stats.get`'s `decals`, `droppedDecals`, `decalMaterials`, `trailSegments`; the Stats panel's "Decals" row; the `Decals` row; a decal's box with the editor's overlays.
- **Validation.** `RENDER_DECAL_INVALID` (Warning): a decal without a material, or a scene with more than 16 decal materials.
- **Perf.** Perf.py's `decals/Decals1000Trails4/gpuCostMs` (budget 1.5 ms, warning-only): 1,000 decals and 4 trails at 1920 x 1080, its two sets sampled interleaved in one session.
- **FeatureTest.** `Decals.scene` and its suite in every mode, and `Golden: Decals` and `Golden: Trails` (`Decals.jsonl`, `GoldenDecals.jsonl`, IdSeeds 5601 and 5602).
- **Accepted limits** (`Docs/Decisions/0080-m59-decals-and-trails.md` decision 1; `Docs/Backlog.md` §2 and §6): trails' points paced by the frames beyond two ticks a phase; trails' and moving decals' motion from the camera alone; a trail's texture sampled at its first mip only, and a Tile trail's pattern sliding along the ribbon as its entity moves (its v runs from the head); decals past the view's cap or the 16 materials, which every view a frame renders shares, dropped; no decals in mirrors, probe captures, transparent surfaces, the water or 2D; no project settings for the budgets.

**Acceptance**
- "DecalSets: a placement past Capacity recycles the oldest, and the oldest RecycleFade of a full ring fade out by rank"
- "DecalSets: a placement fades in and out by the world's time, holds under a world pause and dies at its Lifetime"
- "DecalSets: Clear empties the ring and GetCount counts the live placements"
- "RenderExtraction: a Decal and a DecalSet's live placements become decal items in canonical order with their fades"
- "RenderExtraction: an entity tagged NoDecals and its subtree give meshes, terrains and scatter that receive no decal"
- "RenderStaticCache: a NoDecals tag added to or removed from an ancestor of static items rebuilds their cells"
- "RenderContextExtraction: a context island's decals draw at its placement, salted as its meshes"
- "RenderExtraction: a trail's points take their widths and colours by age or by length, with a head at the rendered pose"
- "DecalPrepare: a view keeps at most MaxDecalsPerView decals, the most important, holding last frame's by the hysteresis"
- "DecalPrepare: the camera's layers and the frustum cull decals, and the kept ones blend in SortOrder, entity and serial order"
- "DecalPrepare: decals of a material past the sixteen layers are dropped and counted"
- "TrailSystem: a trail records a point at each Interval of distance or of time, and one a tick at 0"
- "TrailSystem: points past Lifetime or MaxPoints drop, and a trail that is not Emitting records none"
- "TrailSystem: a world pause holds a trail, and a removed or disabled Trail drops its points"
- "TrailSystem: a trail records its points in a scene without a ParticleEmitter"
- "TrailPlan: a Camera trail's segments face the camera and a Surface trail's lie across its normal, joined edge to edge"
- "TrailPlan: a trail's texture stretches over its length or tiles every TileLength, and its Alpha segments draw back to front"
- "PlaySession: decals and trails never change the state hash"
- "DecalBindings: DecalSet:Place returns ascending serials, and Clear and GetCount reach the set's ring"
- "TrailBindings: Trail:GetPointCount raises in a fixed-step callback, and Clear drops the points"
- "TestBindings: every registered member has its frozen availability and mutation metadata" (34 names)
- "ParticlesRegistration: the ParticleLook follows the ParticleEmitter in Particles, requiring it" and "ProbesRegistration: the probes are registered after the ParticleEmitter, a reflection probe's data an Environment" (amended in place: `IrradianceVolume` follows the Particles category's last component, `Trail`)
- "ProjectValidator: RENDER_DECAL_INVALID reports a decal without a material and a scene with more than sixteen decal materials"
- "RenderPassDeclarations: the Decals pass declares two pipelines of the program Decals, first in the DepthNormal stage"
- "StatsGet: stats.get reports a view's decals, dropped decals, decal materials and trail segments"
- "Shaders: SharedStructsMatchReflection" and "Shaders: LayoutsMatchReflection" (the decal structs and layouts)
- "SceneSerializer: 10,000 seeded mutations of a scene file never crash" and "Bindings: 10,000 seeded play-session calls reject invalid inputs before physics" (their seeds)
- "Decals: a decal colours a mesh inside its box and nothing outside it"
- "Decals: a decal draws on a terrain as on a mesh, and its normal reaches SceneNormals"
- "Decals: a surface turned past AngleFadeEnd or farther than FadeDistanceEnd takes no decal"
- "Decals: a NoDecals receiver, a Blend material, a mirror view and a probe capture take no decal"
- "Decals: a texture view draws the decals its camera's layers keep, under its own cap"
- "Decals: overlapping decals blend in their order"
- "Decals: a decal outside the view leaves the image byte-identical to a render without it"
- "Decals: a material's layer takes its maps, factors and UV transform, and a Mask material cuts at its AlphaCutoff"
- "Decals: a decal array the device cannot create drops the view's decals alone"
- "Decals: a renderer drawing decals and trails recovers from a device loss with the same image"
- "Trails: a trail draws its texture along its length, fogged, after the particles"
- `Golden: Decals` and `Golden: Trails`, with every existing golden byte-identical (70; M60's `CameraLens` too at its merge), the six editor-UI images included.
- `test_decals.py` passes; the `Decals` suite passes in the editor, Release and Dist; every committed replay still verifies at its hash.
- Perf.py's `decals/Decals1000Trails4/gpuCostMs` is within 1.5 ms (warning-only).

**How the game will check it**
- **Screenshots of the buggy's tracks across a dune and of the boat's wake at speed; the oldest tracks fade and recycle.** The tracks are one `DecalSet` per surface on the buggy, placed at `VehicleWheel:GetContact()`'s point and normal: `Golden: Decals` (tracks across a terrain dune, the oldest fading), "DecalSets: a placement past Capacity recycles the oldest…" and "…fades in and out by the world's time…". The wake is a `Surface` trail at the boat's waterline whose widths grow with age: `Golden: Trails`. `test_decals.py`'s screenshot.
- **The cost of 1,000 decals and 4 trails at 1080p, measured.** Perf.py's `decals/Decals1000Trails4/gpuCostMs`; the `Decals` row and `stats.get`'s `decals` and `trailSegments`.
- **Every replay still verifies.** Placements and trail points are runtime state outside the hash: "PlaySession: decals and trails never change the state hash" and the determinism suite. Tagging the game's characters and vehicles `NoDecals` is a scene edit, so the game re-records those scenes' replays once.

## M60 — Photo mode

**Scope.** Phase 11, readiness order: third in its fixed train order (M62, M63, M60, M59, M61), its host members after M63's; the first renderer lander, it owns Tonemap, HdrPost's `DepthOfField`, the Ui pass's photos and `CameraData::Lens` for the phase and lands first in the shared render lists (102 pipelines), M59's and M61's appends after its own (`Docs/Decisions/0060-skerries-engine-program.md` decisions 2 and 4 and its phase 11 ledger; `Docs/Decisions/0081-m60-photo-mode.md` decisions 2 to 4). Skerries' S08: photos a game takes from scripts by a blocking re-render, written as PNGs below the user's folder and shown again in UI after a restart, outside the state hash; and a per-camera lens with depth of field and a vignette. It builds on M52's `UiRawImage` and texture views and changes `UiPass.cpp` after M58. Delivered in three waves:
- **W60.1:** the `Photos` module and the session's photo album; the host members and the Runtime's, the editor's and the test runs' captures and folders; presentation images through extraction, the snapshot, the Ui pass and `GpuResourceCache`; `ui.tree`'s and `stats.get`'s fields.
- **W60.2:** `CameraLens`; the DepthOfField pass (three compute pipelines in HdrPost after TAA); the vignette in Tonemap; the validation code; device loss and out-of-memory (the golden moved to W60.3 with its scaffold, ADR 0081's W60.2 record).
- **W60.3:** FeatureTest's suite, replay and golden, the Python case, Perf.py's `photo` part and the documents.

Its milestone end is phase 11's batch gate: `CI.py --require-clang-cl`.

**Deliverables**
- **Photos.** `Photos.Take(name, {Width?, Height?, Ui?, Camera?})` in any callback, the fixed step included, raising only for its arguments; `Photos.GetStatus(name)` (`Pending`, `Saved`, `Failed`, `Unavailable`, with a reason), `Photos.Delete(name)` and `Photos.List()`, frame-paced. The frame phase serves one request a frame after the game view's extraction, through the host's capture (`ViewportCapture`, warm-up included); a job encodes and writes `<name>.png` atomically. The Runtime writes `user://Photos/` (a testing export's testing root included); editor play and test runs `Library/Photos/`; a replay, `--renderer none`, a plain headless run and a read-only editor read `Unavailable`.
- **Presentation images.** `UiRawImage:SetPresentationImage(name)` and `GetPresentationImage()`: a photo shown in place of the raw image's texture or camera, never serialized, hashed or recorded; loaded on a job through `GetPngSize` and `DecodePng`, downscaled to 1024 pixels, at most 64 or 256 MiB; until loaded, or missing, the authored image shows. Their GPU mirrors live in `GpuResourceCache`.
- **The lens.** `CameraLens {DepthOfField, FocusDistance, FStop, Quality: Low | Medium | High, MaxBlur, VignetteIntensity, VignetteSmoothness}` on a camera (requires `Camera`): the game view, captures, photos and Full texture views take their camera's lens; the editor's Scene view and Simple texture views never. Depth of field is a physical circle of confusion (a 24 mm sensor, the focus taken at twice the focal length at least), gathered at half resolution over a disc of 16, 32 or 48 taps and composited at full resolution; the vignette is a Tonemap term behind a flag, so a view without a lens renders today's bytes.
- **Automation and the editor.** `ui.tree`'s `rawImage.presentationImage` and `stats.get`'s `photos {pending, shown, shownBytes, lastCaptureMilliseconds}`; no new method. The generic inspector edits the lens.
- **Validation.** `RENDER_CAMERA_LENS_IGNORED` (Warning): depth of field on an orthographic camera, or a lens on a Simple camera target.
- **Perf.** Perf.py's part `photo`: `photo/DepthOfField1080p/gpuMs` (budget 1.5 ms) and `photo/Capture1080p/ms` (150 ms), warning-only.
- **FeatureTest.** `Photos.scene` and its suite in every mode, `Photos.replay` from `Record.Photos`, and `Golden: CameraLens` (`Photos.jsonl`, `PhotosReplay.jsonl`, `GoldenCameraLens.jsonl`, IdSeeds 5701 to 5703).
- **Accepted limits** (`Docs/Decisions/0081-m60-photo-mode.md` decision 1 and its wave records; `Docs/Backlog.md` §2 and §6): the capture's hitch; one photo a frame, four waiting; photos shown at 1024 pixels, at most 64 or 256 MiB; no photos in replays, `--renderer none`, plain headless runs or read-only editors; names differing only in case refused; the folder listed once a session, at its first use; the oldest failed states forgotten past 4,096; a half-resolution gather, whose near field's bleeding over a sharp background is approximate and whose far field leaves a sharp foreground an edge of up to two pixels.

**Acceptance**
- "Photos: Take refuses a name outside 1 to 64 bytes of letters, digits, underscores and hyphens, a size outside 16 to 8192 and a camera that is not one"
- "Photos: Take never raises for the host's state, and a request past the four waiting reads Failed"
- "Photos: GetStatus, Delete and List raise in a gameplay fixed-step callback and answer in OnUpdate and test cases"
- "Photos: a session whose album is unavailable reads Unavailable with its reason for every name"
- "PhotoAlbum: the frame phase serves one request through the host's capture, after the game view's extraction"
- "PhotoAlbum: a served photo is written atomically as a PNG below the folder and reads Saved, or Failed with the write's error"
- "PhotoAlbum: a photo saved by one session lists, reads Saved and loads in the next session over the same folder"
- "PhotoAlbum: a missing, oversized or corrupt photo fails to load, and its element keeps its authored image"
- "PhotoAlbum: shown photos are downscaled to 1024 pixels a side and released past 64 images or 256 MiB"
- "PhotoAlbum: a name that differs from a saved photo's only in letter case reads Failed"
- "PlaySession: a session that takes and shows photos hashes as one whose host cannot capture"
- "EditorPlayController: live play and a test run's suites save photos below Library/Photos, and a replay, a read-only editor and an editor without a renderer read Unavailable"
- "UiSystem: presentation images are cleared with the scene and never reach the ui block"
- "UiExtraction: a raw image's loaded photo replaces its texture and camera, and a request without Screen UI keeps the World canvases"
- "RenderExtraction: a camera's CameraLens reaches its CameraData and its texture view's, and an Explicit camera has none"
- "UiMethods: ui.tree reports a raw image's presentation image"
- "UiMethods: ui.tree reports a raw image's texture, camera and UV rectangle, and null without one" (amended in place: its `rawImage` pin takes `presentationImage`; `test_camera_targets.py`'s pin likewise)
- "StatsGet: stats.get reports the session's photos"
- "Image: GetPngSize reads a PNG's size without decoding it"
- "ProjectValidator: RENDER_CAMERA_LENS_IGNORED reports depth of field on an orthographic camera and a lens on a Simple camera target"
- "RenderPassDeclarations: the DepthOfField pass follows TAA in HdrPost with three pipelines of its program"
- "RenderPassDeclarations: M26's passes take the ledger's places and targets" (amended in place: `Taa` + 1 is `DepthOfField`, `DepthOfField` + 1 is `Bloom`)
- "TonemapPass: a lens without a vignette sets no vignette flag"
- "Image: 2,000 seeded mutations of a PNG decode to a valid image or are Parse errors" (with `GetPngSize`'s check); "SceneSerializer: 10,000 seeded mutations of a scene file never crash" (its seed with `CameraLens`); "Bindings: 10,000 seeded play-session calls reject invalid inputs before physics" (the `Photos` family)
- "Photos: a photo equals a viewport.screenshot of the same view and size"
- "Photos: a photo without UI leaves the Screen canvases out and keeps the World canvases"
- "UiPass: a raw image shows its presentation image's texels"
- "UiPass: a device loss drops the presentation textures, and the next frame shows the photo again"
- "DepthOfField: focused near, the near prop stays sharp and the far one blurs, and focused far the reverse"
- "DepthOfField: a camera without a lens, or with depth of field off and no vignette, renders the same bytes as before"
- "DepthOfField: two captures with TAA render the same bytes"
- "DepthOfField: the debug views, pixel-art mode, the Scene view and a Simple texture view draw no lens, and a Full texture view draws its camera's"
- "DepthOfField: a device loss and an out-of-memory target leave one render without depth of field, and the next draws it"
- "TonemapPass: a vignette darkens the corners by its intensity and leaves the centre"
- Added by the waves (ADR 0081's records): "PhotoAlbum: a saved photo's state is the folder's, and the oldest failed states are forgotten past 4096", "RuntimeApp: a windowed live run and a test run's suites write below user://Photos, and a replay, a plain headless run and --renderer none read Unavailable", "DepthOfFieldPass: the constants fold the thin lens and bound every lens value" and "RenderingRegistration: a camera lens requires a Camera and bounds its focus, aperture, blur and vignette".
- Amended, never weakened (ADR 0081's records): "UiSystem: presentation texts stay out of the state hash and go with their element, its UiText or the scene" (a focused button first), "ScriptProxy: every read member reads an entity pending destruction and every write refuses it" (the two `UiRawImage` methods), "GpuResourceCache: TrimUnused releases the mirrors of replaced versions and unloaded assets and keeps the current ones" (the presentation mirrors), "Shaders: SharedStructsMatchReflection" (`TonemapConstants`' `Vignette`, `DepthOfFieldConstants`), "RenderingRegistration: every rendering enum value is registered by name", the stats-order and pipeline-count cases (54 rows, 102 pipelines), the `BuiltinComponents` count (86) and name list, and the validator's count and order lines.
- `Golden: CameraLens`, with every existing golden byte-identical (70), the six editor-UI images included.
- `test_photos.py` and `test_camera_targets.py` pass; the `Photos` suite passes in the editor, Release and Dist; `Photos.replay` verifies at one hash in Debug, Release and Dist and fails without its input.
- Perf.py's `photo/DepthOfField1080p/gpuMs` is within 1.5 ms and `photo/Capture1080p/ms` within 150 ms (warning-only).

**How the game will check it**
- **In a Dist build, taking a photo writes a PNG to the user data folder; after quitting and relaunching, the journal's page shows it.**
  - The `Photos` suite in the Dist export: its first case writes `Photos/Suite.png` below the testing user-data root; its second, a new session, finds it `Saved` and shows it on the page.
  - "PhotoAlbum: a photo saved by one session lists, reads Saved and loads in the next session over the same folder" and `test_photos.py`'s restart in editor play. The relaunch on the player's machine is the game's own check.
- **Screenshots with depth of field off and on, focused near and far.** `Golden: CameraLens` (focused near, with its far-focus and no-lens renders checked to differ); "DepthOfField: focused near, the near prop stays sharp and the far one blurs, and focused far the reverse"; `test_photos.py`'s game-view screenshots with the lens on and off.
- **Every replay still verifies, with photo taking in a recording suite.** `Record.Photos` calls `Photos.Take` and asks for a presentation image while it records, with no renderer like every replay scaffold, so it takes no photo, and `Photos.replay` verifies at one hash in Debug, Release and Dist: the photo calls leave the hash alone; "PlaySession: a session that takes and shows photos hashes as one whose host cannot capture" proves that a session that captures hashes as one that cannot; every other replay at its kept hash.

## M61 — Weather

**Scope.** Phase 11, after M59 (the forward layout): last in its fixed train order (M62, M63, M60, M59, M61), its merge adapting over M59's hunks (its registers, wetness, lit runs and tick-major particle step after M59's) and setting the pipeline totals to 108; as the last lander it sets `EngineVersionString` 0.12.0, regenerates FeatureTest, renders the six editor-UI images and regenerates the references (`Docs/Decisions/0060-skerries-engine-program.md` decisions 2 and 4 and its phase 11 ledger; `Docs/Decisions/0082-m61-weather.md` decisions 2 to 4). Skerries' S11, part 1: rain and snow round the camera on the GPU that stop at roofs whose meshes cast shadows and at terrains, with splashes; scene-wide wetness on meshes and terrains; lit particles; particle collision with terrains, water and a plane on the CPU, with sub-emitters and the scene wind. It reopens World Tree's deferral 2f (lit smoke). Volumetric light, S11 part 2, is M64's (phase 12). Delivered in four waves:
- **W61.1:** `Weather`, `ParticleWorld` and `ParticleLook`'s two fields (version 1, no migration); the particle system's assets, tick-major stepping, collisions, bounce, wind and sub-emits with their digests; the snapshot's weather and the emitters' lighting; the validation code.
- **W61.2:** the forward and prepass layouts' two registers and `WeatherConstants`; the `PrecipitationOcclusion` face in the shadows with its cache; the `Precipitation` pass and program (drops, splashes, motion); device loss.
- **W61.3:** wetness in the mesh and terrain surface functions; the Particles program's lit permutation and its two pipelines.
- **W61.4:** FeatureTest's suite and goldens, the Python case, Perf.py's part and the documents.

Its milestone end is phase 11's batch gate: `CI.py --require-clang-cl`.

**Deliverables**
- **The components.** `Weather` (unique per scene, a category of its own): `Precipitation` (None, Rain, Snow), `Rate` (a share of 65,536 drops), `Area`, `FallSpeed`, `DropLength`, `DropWidth`, `Color`, `Splashes`, `SplashSize`, `Wetness`, `Seed`. `ParticleWorld` (requires `ParticleEmitter`): `CollideTerrain`, `CollideWater`, `CollidePlane`, `PlaneHeight`, `Response` (Kill, Bounce), `Bounce`, `Friction`, `SubEmitter`, `SubEmitCount`, `WindInfluence`. `ParticleLook`, still version 1: `Lighting` (Unlit, Lit; Unlit by default, so a default look draws as none and every look draws as before until a game sets it Lit) and `Anisotropy`, appended with no migration; every scene holding a look re-hashes once (none a committed replay's).
- **Rain and snow.** Drops are a pure function of the seed, their index, the world's clock and the camera's cell, one instanced draw, falling along the steady wind's slant (capped at 45°) and lit at their vertices by the view's lights, shadows and ambient light, fogged; an orthographic occlusion map along the fall (1,024², the shadow casters drawn unswayed and every terrain, moved by cells of half the area and kept by M29's signature rule) stops them at roofs and places the splashes; rain also stops at the Ocean's base plane. A `PrecipitationOcclusion` row after `TerrainShadows` and a `Precipitation` pass after `Particles` (two pipelines, a new program), in edit scenes at time 0, held by a world pause; none in mirrors, texture views or probe captures.
- **Wetness.** `Weather.Wetness` darkens porous dielectrics and lowers roughness on surfaces facing up that the occlusion map leaves under the open sky, meshes and terrains alike, in the surface function the prepass, the forward pass and picking share, so SSR reflects the wet ground; without a Weather, or at 0, every image is as before.
- **Lit particles.** A Lit look's particles take the clustered lights with their shadows, the sun and the ambient light at their quads' corners through Henyey-Greenstein's phase of `Anisotropy`, through the Particles program's `PARTICLE_LIT` permutation on the forward set (two pipelines: 99 to 103 on its branch with Precipitation's two, 108 after phase 11).
- **Collision.** A ParticleWorld emitter's particles meet the highest of a terrain (holes respected), the water and a plane under them, die or bounce, and queue `SubEmitCount` particles on a sub-emitter at the contact, spawned at the next tick whatever the frames; `WindInfluence` pulls them toward the scene wind. Presentation only and digest-pinned: the state hash never moves.
- **Observation.** `stats.get`'s `precipitationDrops`, `precipitationSplashes`, `litParticles` and `particleCollisions`; a "Weather" Stats row; no new method.
- **Validation.** `PARTICLE_SUBEMITTER_INVALID` (Warning): a sub-emitter without a ParticleEmitter, or the emitter itself.
- **Perf.** Perf.py's `weather` part: `weather/Storm/gpuMs` (1.0 ms), `particles/Lit/gpuCostMs` (0.3 ms), `particles/World4096/stepMs` (1.0 ms CPU), warning-only.
- **FeatureTest.** `Weather.scene` and its suite in every mode (two of its cases end at Rain and at None, so with the scene's Snow every `WeatherPrecipitation` value is in a recorded scene: golden scenes never count), and `Golden: Weather` and `Golden: ParticlesLit` (`Weather.jsonl`, `GoldenWeather.jsonl`, IdSeeds 5801 and 5802); `ParticleLook.jsonl` sets one of its looks Lit, and the `ParticleLook` and `ParticlesInFog` goldens stay byte-identical (their looks Unlit by default).
- **Accepted limits** (`Docs/Decisions/0082-m61-weather.md` decision 1; `Docs/Backlog.md` §2 and §6): only shadow casters and terrains stop rain, and beyond the occlusion map every upward surface is exposed; gusts tilt streaks without moving them; wetness is scene-wide and leaves Blend surfaces dry, and a surface whose own coarser level of detail lies above it in the occlusion map by more than the lookup's two texels and the map's one-texel bias (about three texels, 26 cm at the default `Area`) stays dry there; lit particles have no normal; particles collide with no mesh; the 4,096-particle cap stays.

**Acceptance**
- "WeatherRegistration: the Weather is unique per scene in a category of its own, its ranges enforced"
- "ParticlesRegistration: the ParticleWorld follows the ParticleLook in Particles, requiring the ParticleEmitter"
- "ParticlesRegistration: a ParticleLook is Unlit by default, so a default look draws as none and a scene from before loads unchanged"
- "ParticlesRegistration: the ParticleLook follows the ParticleEmitter in Particles, requiring it" and "ProbesRegistration: the probes are registered after the ParticleEmitter, a reflection probe's data an Environment" (amended in place at the merge: `IrradianceVolume` follows `ParticleWorld`, the Particles category's last)
- "ParticleSimulation: a ParticleWorld kills or bounces a particle at a terrain, lets it through a hole, and stops it at a plane and at the water"
- "ParticleSimulation: WindInfluence pulls a particle's horizontal velocity toward the scene wind"
- "ParticleSimulation: an emitter with a ParticleWorld hashes to its committed digest in every configuration"
- "ParticleSystem: a sub-emit spawns at the tick after its contact, whatever the frames and the emitters' order"
- "ParticleSystem: an emitter without a ParticleWorld steps and hashes as before"
- "PlaySession: weather, lit looks and particle collisions never change the state hash"
- "Weather: the drops' box and the occlusion face move only when the camera crosses a cell"
- "Weather: the fall direction slants with the steady wind, capped at 45 degrees"
- "Weather: the constants fold the world time in double, so a long session's phases match a short one's"
- "RenderExtraction: a scene's Weather reaches the snapshot at the request's time, and a Lit look's emitter carries its lighting"
- "RenderContextExtraction: an island's edit view takes the world's Weather"
- "ShadowPass: the occlusion face draws the casters unswayed and every terrain, and keeps its map while its signature holds"
- "ParticlePass: a Lit emitter's quads run apart from an Unlit one's"
- "ProjectValidator: PARTICLE_SUBEMITTER_INVALID reports a sub-emitter without a ParticleEmitter, or the emitter itself"
- "RenderPassDeclarations: the occlusion row follows TerrainShadows and the Precipitation pass follows Particles"
- "StatsGet: the view summary reports precipitation drops, splashes and lit particles, and the session its particle collisions"
- "SceneSerializer: 10,000 seeded mutations of a scene file never crash" (its seed with Weather, ParticleWorld and a Lit ParticleLook)
- "Precipitation: no drop draws under a roof, and splashes sit on its top"
- "Precipitation: drops in a spot light's cone are brighter than drops outside it"
- "Precipitation: snow falls as discs and makes no splash"
- "Precipitation: a still scene keeps the occlusion map, and a moved caster redraws it"
- "Precipitation: two captures at one time are byte-identical, and an edit scene draws its drops at time 0"
- "Precipitation: mirror views, texture views and probe captures draw no precipitation"
- "Precipitation: an occlusion map that cannot be created draws no precipitation and fails nothing else"
- "Wetness: a wet surface under the open sky darkens and glosses, and one under a roof or facing down stays dry"
- "Wetness: a terrain under the open sky wets like a mesh, and SceneRoughness carries the wet roughness"
- "Wetness: without a Weather, or at Wetness 0, a view draws the same bytes as before"
- "Particles: a lit particle takes its lights' colour through its phase, and with no light only the ambient"
- "Particles: a lit particle in a cascade's shadow is darker than one in the sun"
- "Weather: a renderer drawing rain, wet surfaces and lit particles recovers from a device loss with the same image"
- `Golden: Weather` and `Golden: ParticlesLit` (with its night check), with every existing golden byte-identical (70 at the base, 73 on the merged tree before M61's), the six editor-UI images included unless M59's Decals or M61's Weather Stats row reaches them (rendered and reviewed at the landing).
- `test_weather.py` and `test_particle_look.py` (its field list amended) pass; the `Weather` suite passes in the editor, Release and Dist; every committed replay verifies at its kept hash in the determinism suite.
- Perf.py's `weather/Storm/gpuMs`, `particles/Lit/gpuCostMs` and `particles/World4096/stepMs` are within their budgets (warning-only).

**How the game will check it**
- **Storm screenshots: rain stopping at the lighthouse's roof with splashes on its gallery, the beam visible through the rain, wet rocks shining under the lamp.** The roof stops rain when it casts shadows: "Precipitation: no drop draws under a roof, and splashes sit on its top", "Precipitation: drops in a spot light's cone are brighter than drops outside it", "Wetness: a wet surface under the open sky darkens and glosses…" and `Golden: Weather`. The beam's shafts in the air are M64's volumetric light.
- **Spray at dusk lit orange by the sun and dark at night.** A `ParticleLook` with `Lighting` Lit: "Particles: a lit particle takes its lights' colour through its phase…", "Particles: a lit particle in a cascade's shadow is darker than one in the sun" and `Golden: ParticlesLit` with its night check.
- **The cost at 1080p of the storm's particles and the volumetric fog, measured.** Perf.py's `weather/Storm/gpuMs` and `particles/Lit/gpuCostMs` at 1920 × 1080; the fog's is M64's.
- **Replays verify: all of it presentation only.** "PlaySession: weather, lit looks and particle collisions never change the state hash", the determinism suite's replays at their kept hashes (a game replay whose scene holds a `ParticleLook` re-records once at 0.12.0, its two new fields being scene data), and the `Weather` suite's ParticleWorld digests equal in the Editor, Release and Dist.

## M62 — Wildlife crowds

**Scope.** Phase 11, "any": first in its fixed train order (M62, M63, M60, M59, M61), owning `Session/PlaySession.{h,cpp}` for the phase, so its 32nd phase and the seven phase-list cases it amends are on the tree before the other landers' session cases run, with no adaptation at its merge beyond appends (`Docs/Decisions/0060-skerries-engine-program.md` decisions 2 and 4 and its phase 11 ledger; `Docs/Decisions/0083-m62-wildlife-crowds.md` decisions 2 to 4). Skerries' S14, part 2: agents that avoid each other and obstacles, deterministic in the fixed step, so sixty crabs scatter without overlapping and a goat walks round a parked buggy. It builds on M51's tiles and links and phase 11's setup (ADR 0079 decision 1), and takes S14's long-path finding and S13's two findings on a controller added this tick and a seated character's path. Delivered in three waves:
- **W62.1:** `NavAgent` and `NavObstacle`; first-party ORCA avoidance with a separation pass; the `NavigationAgents` phase after AnimationSystem with its Engine, Character and Report moves; a controller added this tick answering as in the air; the validation code.
- **W62.2:** `FindPath`'s `AroundObstacles` detour, a node pool sized to a gridded mesh and a fourth value that tells a cut search; the script binding; the navigation view's agents and obstacles; the fuzz families.
- **W62.3:** FeatureTest's suite and replay, the Python case, Perf.py's metric and the documents.

Its milestone end is phase 11's batch gate: `CI.py --require-clang-cl`.

**Deliverables**
- **The components.** `NavAgent {AgentType, Radius, MaxSpeed, MaxAcceleration, DesiredVelocity, Velocity (engine-written, read only), Avoidance, Priority, Move: Engine | Character | Report, MinY}` and `NavObstacle {Shape: Cylinder | Box, Radius, Height, HalfExtents}`, both script-visible, in the Navigation category after `NavLink`. Obstacles are run-time only, never the bake's input, and never carve the mesh.
- **Avoidance.** ORCA over each agent's 10 nearest neighbours within its reach (a 2 s horizon, 1 s for boxes), shared by priority between agents apart (two that already overlap share it, and their separation, equally: the W62.1 record), through float arithmetic and square roots only. Every velocity comes from tick-start values (Jacobi), so the result does not depend on agent order. A separation pass keeps the centres of moving agents the sum of their radii apart on open ground. Every agent avoids every other, whatever its agent type. Its only state is component data.
- **The phase.** `NavigationAgents` (4d, a world phase, Play and Simulate) after AnimationSystem and before the transform update; it visits nothing in a scene without agents. `Engine` agents move along their mesh (Detour's surface move, walls sliding, on the detail surface, above their `MinY`); `Character` agents hand their velocity to their `CharacterController`, which M55's `RideGround` still carries on a deck; `Report` agents only write `Velocity`.
- **Characters added this tick.** A `CharacterController`'s queries answer as for a character in the air until the physics makes its character, and its `Move` is taken by the first update. The seating recipe says so, and that a seated character's path is its seat's.
- **Paths.** `FindPath {AroundObstacles = true}` routes round the scene's obstacles where the detour is walkable. A gridded mesh's search has a node pool sized to it (at most 65,535; version 1 meshes keep 8,192). `FindPath`'s fourth value tells a search a cap cut from an unreachable goal.
- **The view.** The navigation view draws each agent's circle and velocity and each obstacle's outline after the links, before the polygon edges.
- **Validation.** `NAV_AGENT_INVALID` (Warning): an agent naming an unknown agent type, an Engine agent without a `Navigation` or whose `Transform` physics writes, a Character agent without a `CharacterController`, or an obstacle on an agent's entity.
- **Perf.** Perf.py's `navigation/Crowd200/tickMs` (budget 3.0 ms, warning-only): 200 crossing agents and a moving obstacle in a `--renderer none` lockstep tick.
- **FeatureTest.** `NavigationCrowd.scene` and its suite in every mode, `NavigationCrowd.replay` from `Record.NavigationCrowd` (`NavigationCrowd.jsonl`, `NavigationCrowdReplay.jsonl`, IdSeeds 5901 and 5902), and `Api/CharacterController.test.luau` extended in place through `Scaffold/Scripting.jsonl`.
- **Accepted limits** (`Docs/Decisions/0083-m62-wildlife-crowds.md` decision 1; `Docs/Backlog.md` §2 and §6): 10 neighbours within at most 30 m; a box obstacle avoided as standing still; obstacle velocity from physics; Engine agents never turn or cross links; a Character agent's `Velocity` is its walk, not its ride; no carving, so an obstacle closing the only way is not routed round; `NavModifier` agent types, `MaxY`, `RandomPoint` across links, a readable `NavLink` and the rider's turn left for later.

**Acceptance**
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
- Perf.py's `navigation/Crowd200/tickMs` is within 3.0 ms (warning-only); every golden stays byte-identical (70).

**How the game will check it**
- **A goat paths from one end of Ridgeback to the other, leaping two ledges by links.** The links are M51's (`NavigationLinks` suite and replay). The goats' banded mesh no longer runs out of the search's nodes: "NavigationWorld: a gridded mesh's path across more polygons than 8,192 reaches its goal", and a path a cap still cuts says so ("... a path cut by a cap reports the cut ...").
- **Sixty crabs scatter from the cartographer without overlapping (their centres never closer than their radii).** Engine agents with the separation pass: "NavigationCrowd: sixty agents scattering from a moving obstacle never come closer than the sum of their radii ...", the `NavigationCrowd` suite's sixty crabs fleeing the cartographer's cylinder obstacle, and its replay.
- **A goat walks round the parked buggy.** The buggy is a `Box` `NavObstacle`: "NavigationWorld: a path with AroundObstacles goes round a box obstacle ...", "NavigationAgents: a goat agent walks round a parked box obstacle to its goal behind it", the suite's goat and the replay.
- **Their replays verify in every configuration.** `NavigationCrowd.replay` at one hash in Debug, Release and Dist, failing without its input; the crowd's pinned digest in both unit runs; the determinism suite.
- **S13's findings.** A controller added this tick is asked without a guard: "PhysicsBindings: a CharacterController added in OnFixedUpdate reads IsGrounded false ..." and `Api/CharacterController.test.luau` in every mode; the seated path is a recipe line.

## M63 — Rumble and rebinding

**Scope.** Phase 11, "any": second in its fixed train order (M62, M63, M60, M59, M61), with no adaptation at its merge beyond keeping M62's `PlaySession.{h,cpp}` hunks and the shared lists' appends; its host members, setters and hooks land before M60's, which append after them, and its fuzz target is the 55th (`Docs/Decisions/0060-skerries-engine-program.md` decisions 2 and 4 and its phase 11 ledger; `Docs/Decisions/0084-m63-rumble-and-rebinding.md` decisions 2 to 4). Skerries' S15: a game's controls tab rebinds its input actions at run time, the player's bindings persist in `user://Input.json` and apply to the next live Runtime run, and scripts rumble an Xbox-compatible pad for a duration, presentation outside the state hash. A player's bindings never reach a test run, replay, recording or lockstep session, and no fixed-view session drives a motor, so every replay and hash stays as it is. Delivered in three waves:
- **W63.1:** rebinding: `InputActionMap::WithBindings`, `FindActionsUsing` and `FindPressedControl`; `PlayInput`'s rebind, reset and changed actions (M7's frozen header, reviewed); the session's player bindings and save rule; eight `Input` functions; `user://Input.json`'s reader and writer, a fuzz target; the Runtime's read and save; `INPUT_UNKNOWN_ACTION`'s rule over the new functions.
- **W63.2:** rumble: the `GamepadRumble` Platform unit (XInput on Windows, loaded from System32 at run time; `Unsupported` on Linux and macOS), the XInput slot map, the `Window`'s members; the session's requests, countdown and forwarding; the Runtime's and the editor's hosts; four `Input` functions.
- **W63.3:** FeatureTest's suite and replay, the Python cases and the documents.

Its milestone end is phase 11's batch gate: `CI.py --require-clang-cl`.

**Deliverables**
- **Rebinding.** `Input.GetActions()`, `GetBindings(name)`, `SetBindings(name, bindings)` (a member left out keeps its value), `ResetBindings(name?)`, `FindBindingConflicts(binding, except?)`, `GetPressedControl(device?)` (the first control pressed in the phase's view: keys, mouse buttons, gamepad buttons, triggers, then a stick past 0.5; the script enum `InputDevice`), `SaveBindings()` and `GetBindingsLoadError()`, with the aliases `InputBindings` and `InputBindingsRequest`. A rebinding applies at once, refused as the project's bindings are (M34's rules) and past `MaxActionBindings`, a new cap of 32 names a list on what a player supplies (`SetBindings` and `Input.json`; `ResetBindings` restores a project's list of any length); the rebound action reports no binding edge until each view's next latch without edges from before the rebinding (the frame view's, after a fixed-step rebinding, the one after the frame's own latch: ADR 0084's W63.1 record, departure 1), so the press that chose a control is not also a press of its action. It is made in the fixed step: a frame-phase call raises.
- **The player's file.** `user://Input.json` (`{"Format": "InputBindings", "Version": 1, "Actions": {...}}`, the actions that differ from the project's; `App/InputBindingsFile`, the 55th fuzz target of the hardening bound's 56, its long run at phase 12's hardened gate): read by the live session of a windowed Runtime run and written by `SaveBindings` there; an action it names that no longer applies is dropped, logged and named by `GetBindingsLoadError`. `--feature-test`, `--replay`, recordings, lockstep, headless runs and the editor never read it; a fixed-view session's `SaveBindings` writes nothing and returns true, editor play's returns false.
- **Rumble.** `Input.SetGamepadRumble(index, low, high, duration)` (both motors in [0, 1], up to 10 s, in ticks), `StopGamepadRumble(index?)`, `GetGamepadRumble(index)` (frame phase, tests and evaluations; the alias `GamepadRumble`) and `IsGamepadRumbleSupported(index)` (false in every fixed-view session). A request counts down in the frame phase, ends at its duration, when a world pause takes effect or the session pauses, and outlives `Scene.Load`. A live session drives the pad through its host: the Runtime's window while it has focus, the editor while the Game view holds input; it stops at focus loss, release, pause and end.
- **No new** component, validation code, settings section, method, stats field, pass, golden, perf metric, format version or library. `EngineVersionString` 0.12.0 is M61's, the last lander's.
- **FeatureTest.** `RumbleRebinding.scene` and its suite in every mode, `RumbleRebinding.replay` from `Record.RumbleRebinding` (an in-game "press a key" rebinding) (`RumbleRebinding.jsonl`, `RumbleRebindingReplay.jsonl`, IdSeeds 6001 and 6002).
- **Accepted limits** (`Docs/Decisions/0084-m63-rumble-and-rebinding.md` decision 1; `Docs/Backlog.md` §2 and §6): XInput pads on Windows only; the slot map exact for one pad and pads connected one at a time; a request held by a time scale of 0; a stick reported while held; editor play keeps a rebinding for its session; the `Ui` navigation bindings neither rebound nor reported as conflicts; a crash or a killed process may leave a pad's motors running.

**Acceptance**
- "InputActionMap: WithBindings replaces one action's bindings and keeps every action, index and type"
- "InputActionMap: WithBindings refuses what Create refuses, another type and a list over 32, naming the binding"
- "InputActionMap: FindActionsUsing lists the actions that bind a control, in name order"
- "InputBinding: FindPressedControl names the first control pressed in the view, in canonical order and by device"
- "PlayInput: a rebound action takes its new bindings at once and reports no binding edge until each view's next latch"
- "PlayInput: ResetActionBindings restores the project's bindings and GetChangedActions lists the others"
- "PlaySession: a player's bindings apply at the start, and a stale one is dropped, logged and named by the load error"
- "PlaySession: SaveBindings hands the changed actions to the host in live play and writes nothing in a fixed-view session"
- "InputBindings: GetActions, GetBindings and SetBindings read and replace an action's bindings, and FindBindingConflicts names the others"
- "InputBindings: an unknown action, a malformed or misplaced binding and a frame-phase rebinding raise and change nothing"
- "InputBindings: GetPressedControl reads this phase's first pressed control, by device"
- "ScriptTypeChecker: a GetBindings, SetBindings or ResetBindings literal naming no action reports INPUT_UNKNOWN_ACTION"
- "InputBindingsFile: the changed actions round-trip through Input.json's text"
- "InputBindingsFile: another format, a newer version, a malformed action or an oversized file is refused at its member"
- "InputBindingsFile: 1,000 seeded mutations of Input.json never crash"
- "RuntimeApp: a windowed run applies Input.json, names a stale action and saves a rebinding that the next run applies"
- "RuntimeApp: a headless or feature-test run plays the project's bindings beside a player's Input.json"
- "GamepadRumble: a newly connected XInput gamepad takes the lowest connected user index no other gamepad holds"
- "GamepadRumble: the backend drives XInput on Windows and refuses on Linux and macOS, naming the platform"
- "Window: gamepad rumble is unsupported on the null platform and refused for an index or speed out of range"
- "PlaySession: a rumble request counts down in ticks and ends at its duration, a world pause, a session pause and the session's end"
- "PlaySession: rumble reaches the host in live play and never in a test, replay, recording or lockstep session"
- "InputBindings: SetGamepadRumble, StopGamepadRumble and GetGamepadRumble keep a pad's request, and a fixed-step read raises"
- "InputBindings: IsGamepadRumbleSupported is false in every fixed-view session and asks the host in live play"
- "EditorPlayController: ordinary play reaches the pads only while the Game view holds input"
- "Bindings: 10,000 seeded play-session calls reject invalid inputs before physics" (its families with the 12 functions)
- `test_input.py` passes; the `RumbleRebinding` suite passes in the editor, Release and Dist; `RumbleRebinding.replay` verifies at one hash in Debug, Release and Dist and fails without its input; every golden byte-identical (70).

**How the game will check it**
- **In a Dist build, rebinding Jump to another key in the options, quitting and relaunching: the new key jumps.** "RuntimeApp: a windowed run applies Input.json, names a stale action and saves a rebinding that the next run applies": a rebinding saved through `Input.SaveBindings`, then a second run whose key press drives `Jump`. Dist runs the same code, and its `RumbleRebinding` suite in the export suite; the Dist relaunch itself is the game's.
- **A suite sets and reads a binding back and sees a conflict reported.** The `RumbleRebinding` suite in every mode; "InputBindings: GetActions, GetBindings and SetBindings read and replace an action's bindings, and FindBindingConflicts names the others".
- **A hand check with a pad: the buggy's landing rumbles.** The rules up to the device are cases ("PlaySession: rumble reaches the host in live play…", "GamepadRumble: a newly connected XInput gamepad takes…", "EditorPlayController: ordinary play reaches the pads…"); the motor itself is the game's hand check with an Xbox-compatible pad, since no CI machine has one.

## M64 — Volumetric light

**Scope.** Phase 12, first in its fixed train order (M64, M65), with no adaptation at its merge: it owns the renderer for the phase (the forward layout, `Scene.slang`, `Common/Fog.slang`, `RenderSnapshot.h`, `RenderPassDeclaration.h` and `SceneRenderer.cpp`), sets the pipeline totals to 109 and appends first in the lists it shares with M65; M65, the last lander, sets `EngineVersionString` 0.13.0, regenerates FeatureTest, renders the six editor-UI images, regenerates the references and runs the gate (`Docs/Decisions/0060-skerries-engine-program.md` decisions 2 and 4 and its phase 12 ledger; `Docs/Decisions/0086-m64-volumetric-light.md` decisions 2 to 4). Skerries' S11, part 2: froxel volumetric fog through a `VolumetricFog` component, so a spot light's cone, the sun's shafts and the point lights' halos show in the scene's Fog, with a quality setting; it reopens World Tree's deferral 2a (volumetric light). Also S05's finding, placed here by phase 12's setup (`Docs/Decisions/0085-phase-12-setup.md`): answered by a correction (no terrain shadow chunk is finer than the view's), a case that pins the rule, a record of the chunks against the view's and a perf metric, with no change to the passes. Underwater fog lit by the sun stays out (`Docs/Backlog.md` §2). Delivered in four waves:
- **W64.1:** `VolumetricFog` and its quality enum, extraction and the snapshot, the grid, slices and constants, `FogConstants`' two volume fields, the validation code; S05's case on the terrain shadow chunks' levels.
- **W64.2:** the `VolumetricFog` pass and program, one compute pipeline marching each froxel column (the Fog's medium lit by the cascades, the clustered lights and their shadows through one comparison tap, Henyey-Greenstein's phase), the view's volume, device loss and out of memory.
- **W64.3:** the volume applied through `Common/Fog.slang` by the forward, terrain, water, sky, skybox, SSR, particle and precipitation shading (t29 of the forward set and four other layouts); the views' rules.
- **W64.4:** FeatureTest's suite and goldens, the Python case, Perf.py's `volumetric` part and terrain metric, the record of a 400 m island's terrain shadow chunks against its view's, and the documents.

Its milestone end is phase 12's batch gate, the program's hardened gate: M65's `CI.py --milestone`.

**Deliverables**
- **The component.** `VolumetricFog` (unique per scene, requires `Fog`, in the Fog category): `Quality` (Low, Medium, High: froxels of 16, 8 and 8 pixels, 64, 64 and 128 slices), `MaxDistance` (150 m), `Scattering`, `Anisotropy`, `SunIntensity`, `LightIntensity`. A new component: no committed hash moves and no `project.upgrade` runs. The medium is the Fog's; a storm's thickening is the game's ramp of `Fog.Density`.
- **The volume.** For a Lit main view whose Fog applies, after the sky's lighting: a froxel grid over the scene resolution (capped at the 1080p view's columns, so a large photo keeps the cost), quadratic slices to `MaxDistance`, a fixed per-froxel jitter and never a temporal one; one RGBA16F volume of in-scatter and transmittance a view (16.6 MB at Medium 1080p), placed and recovered by §8.14's rules. One pass declaration, one row and one pipeline: 108 to 109 pipelines, 41 programs.
- **The application.** M32's fog folds the volume in up to `MaxDistance` and continues analytically beyond it, so callers are unchanged and a view without a volume draws its old bytes; precipitation, particles, trails, transparent surfaces and the water are fogged at their own depth, the sky only with `FogSkybox`. Mirrors, texture views, probe captures and the QuadBatcher's world sprites keep M32's fog.
- **Terrain shadows (S05).** No pass changes: each terrain shadow chunk keeps the view's level at its place plus `ShadowLodOffset`, now pinned by a case; the five-times ratio is the cascades drawing the near, fine chunks against the view's mostly far ones, which the record of a 400 m island's chunks against the view's confirms in size (1,481 shadow chunks against the view's 302, 4.9 times); `stats.get` sums the faces, so the split by face and level stays read from the code (`Docs/Backlog.md` §2); `ShadowLodOffset` 1 is a game's lever.
- **Observation.** `stats.get`'s `volumetricFroxels` and a `VolumetricFog` row; no new method, no Stats panel row.
- **Validation.** `RENDER_VOLUMETRIC_FOG_EMPTY` (Warning): a volume whose Fog holds no medium within its reach.
- **Perf.** Perf.py's `volumetric` part: `volumetric/StormMedium/gpuCostMs` (1.5 ms) and `volumetric/StormLow/gpuCostMs` (0.6 ms) at 1920 × 1080 with the lighthouse's turning beam in the storm, and the terrain part's `terrain/Shadows400m/gpuMs` (0.5 ms), warning-only.
- **FeatureTest.** `VolumetricFog.scene` and its suite in every mode (two of its cases end at Low and Medium, so with the scene's High every `VolumetricFogQuality` value is in a recorded scene), and `Golden: VolumetricBeam` and `Golden: VolumetricShafts` (`VolumetricFog.jsonl`, `GoldenVolumetricFog.jsonl`, IdSeeds 6101 and 6102).
- **Accepted limits** (`Docs/Decisions/0086-m64-volumetric-light.md` decision 1; `Docs/Backlog.md` §2 and §6): the volume ends at `MaxDistance`; a shaft or halo narrower than a froxel blurs and slices may band; the volume's shadows are hard; the medium is the Fog's uniform and height fog, and stays on what lies under a water; depth of field blurs the in-scatter at the surface's depth; the sky takes the volume only with `FogSkybox`; a terrain's shadow chunks cast at its view's levels plus `ShadowLodOffset` in every face.

**Acceptance**
- "FogRegistration: the VolumetricFog follows the Fog in Fog, requires it and is unique per scene, its ranges enforced"
- "VolumetricFog: a view's froxel grid is its tiles and slices, capped at the 1080p view's columns"
- "VolumetricFog: the slices map view depth to the volume and back, finest near the camera"
- "VolumetricFog: the constants clamp every field to its range"
- "Fog: a view with a VolumetricFog fogs analytically only beyond MaxDistance, and a view without one as before"
- "RenderExtraction: a scene's VolumetricFog reaches the snapshot with the Fog that holds it"
- "RenderContextExtraction: an island's edit view takes the world's VolumetricFog with the world's Fog"
- "ProjectValidator: RENDER_VOLUMETRIC_FOG_EMPTY reports a volume whose Fog holds no medium within its reach"
- "RenderPassDeclarations: the VolumetricFog pass follows SkyLighting in the Ambient stage"
- "StatsGet: the view summary reports the volume's froxels"
- "SceneSerializer: 10,000 seeded mutations of a scene file never crash" (its seed with a Fog and a VolumetricFog)
- "TerrainPass: a terrain's shadow chunks take its view's levels plus ShadowLodOffset"
- "VolumetricFog: a homogeneous fog without lights integrates to M32's analytic fog"
- "VolumetricFog: a shadowed spot's cone is brighter inside than outside, and dark behind its lamp's mullions"
- "VolumetricFog: the sun's shafts follow the cascades' shadows through a gap"
- "VolumetricFog: a point light draws a halo that falls off with distance"
- "VolumetricFog: without a VolumetricFog, or with its view's Fog off, a view draws the same bytes as before"
- "VolumetricFog: two captures of one view are byte-identical, and an edit scene draws its volume"
- "VolumetricFog: transparent surfaces, particles, precipitation, the water and a fogged sky take the volume's light in front of them, and a world sprite keeps M32's fog"
- "VolumetricFog: mirror views, texture views and probe captures draw M32's fog only"
- "VolumetricFog: a volume that cannot be created draws M32's fog and fails nothing else"
- "VolumetricFog: a renderer drawing the volume recovers from a device loss with the same image"
- `Golden: VolumetricBeam` (also at Low) and `Golden: VolumetricShafts`, with every existing golden byte-identical (75 at the base, the six editor-UI images and every terrain golden included).
- `test_volumetric_fog.py` passes; the `VolumetricFog` suite passes in the editor, Release and Dist; every committed replay verifies at its kept hash in the determinism suite.
- Perf.py's `volumetric/StormMedium/gpuCostMs`, `volumetric/StormLow/gpuCostMs` and `terrain/Shadows400m/gpuMs` are within their budgets (warning-only); the `Shadows400m` scene's terrain shadow chunks are recorded against its view's.

**How the game will check it**
- **Storm screenshots: … the beam visible through the rain.** A spot light with `CastShadows` in a Fog with a `VolumetricFog`: "VolumetricFog: a shadowed spot's cone is brighter inside than outside…", "VolumetricFog: transparent surfaces, particles, precipitation…" and `Golden: VolumetricBeam`; the sun's shafts and the lamps' halos by "…the sun's shafts follow the cascades' shadows…", "…a point light draws a halo…" and `Golden: VolumetricShafts`. The beam reaches `MaxDistance`; beyond it M32's fog continues.
- **The cost at 1080p of … the volumetric fog, measured.** Perf.py's `volumetric/StormMedium/gpuCostMs` and `volumetric/StormLow/gpuCostMs` at 1920 × 1080.
- **Replays verify: all of it presentation only.** A new component, its volume a pure function of the snapshot: the determinism suite's replays at their kept hashes and the `VolumetricFog` suite in the Editor, Release and Dist.
- **S05: terrain shadows draw five times the view's triangles a chunk.** No chunk is finer than the view's at its place (the ratio compares the near chunks each cascade draws with the view's mostly far ones): "TerrainPass: a terrain's shadow chunks take its view's levels plus ShadowLodOffset", the record of the `Shadows400m` scene's chunks against its view's (4.9 times), and `terrain/Shadows400m/gpuMs`; at Kettle Gorge the game's lever is `ShadowLodOffset` 1.

## M65 — Island streaming

**Scope.** Phase 12, last in its fixed train order (M64, M65), the program's last lander: its merge appends after M64's in the shared lists (`stats.get`'s result, Perf's three files, the scaffolds and suites, the documents) and keeps M64's word in `SubScenes.h`; it owns `PlaySession.{h,cpp}`, `Scene`, `SubScenes`, the physics files, the asset managers and `GpuResourceCache` for the phase; as the last lander it sets `EngineVersionString` 0.13.0, regenerates FeatureTest (every replay re-recorded at its kept hash), renders the six editor-UI images, regenerates the references and runs the program's hardened gate, `CI.py --milestone`, from the landing worktree (`Docs/Decisions/0060-skerries-engine-program.md` decisions 2 and 4 and its phase 12 ledger; `Docs/Decisions/0087-m65-island-streaming.md` decisions 1 to 4). Skerries' S06, items 2 and 4, and its every-tick finding (`Docs/Decisions/0085-phase-12-setup.md` decision 1). An island is prepared on workers between its request and its fixed activation tick, waited for at that tick when it is not ready, placed and given its bodies without recomposing the world, uploaded to the GPU over the frames before it shows, and its assets released at its unload. Every replay keeps its hash whatever the disk's speed. Physics recomposes only what a change can alter, and nothing for an entity turned off and on in a tick or a field written with its own value. Per-island navigation, `Distance` to a box with a hold count and references across islands stay out, later, on a game's brief; spread creation stays out unless W65.2's measurement says otherwise. Delivered in four waves:
- **W65.1:** the structure's change marks and the composition's cause record; incremental physics composition by units (the dirty subtrees, a moved entity's former owner, the shape-change finders' owners, re-created bodies and characters), with a Debug full-composition check and a whole composition at `MaxBodies` and while a refused body or Foliage cell is kept; the scene's structure change list; the name and tag index kept entity by entity.
- **W65.2:** preparation on jobs (the document, its assets, its terrain and mesh collider shapes), the wait at the activation tick, failures and cancellations; prepared shapes in the session's shape cache; island bodies in one batch; the session's job system; the activation tick's measured split.
- **W65.3:** GPU prefetch under an 8 MiB a frame budget in both hosts; `AssetManager::Release` and the session's eviction ledger, applied at every host's safe point; the mirrors of released assets; the stats.
- **W65.4:** FeatureTest's suite and replay, the Python cases, Perf.py's metrics and the documents.

Its milestone end is phase 12's batch gate, the program's hardened gate: `CI.py --milestone`.

**Deliverables**
- **The every-tick recompose, fixed.** No engine system moves the structure every tick; a script did it through two over-triggers.
  - A `DisabledTag` change recomposed all physics whatever the entity held, and rebuilt the name index, which lists disabled entities anyway.
  - Any write to a physics component recomposed all physics, though nothing changed.
  - Now a marked entity composes only when what the composition reads from it changed: an entity turned off and on within a tick, a write of its own values or of a field physics never reads (a material, an in-place character setting) costs nothing and is counted as ignored. Enabling never touches the index, and a name or tag write updates its entity's entries only.
- **Incremental composition.** A change composes only the subtrees it can alter, with the whole pass's re-creations and reshapes spliced at their canonical places, so bodies and handles equal a whole composition's. The whole runs at the start, after a `Relationship` reset, at `MaxBodies` and while a refused body or Foliage cell is kept. An island's activation composes its own subtrees and creates its bodies in one batch; its unload composes nothing.
- **Preparation and the activation tick.** The first `SubScenes` phase after a request starts jobs: the document read, every asset it references through `LoadAsync`, and its terrain height fields and mesh shapes. Nothing touches the scene until the activation tick. There, the session waits for an unfinished preparation (a stall, never a divergence), draining the main-thread queue as `WaitIdle` does with nothing it runs changing the session's state, then places the island as M50 does; a damaged file or a cancelled job fails there, a null `Scene` at once. `PhysicsShape` may be created on a job. Without a job system the preparation is M50's synchronous one.
- **GPU uploads.** Each frame before rendering, the hosts upload an island's prefetched meshes, textures and materials, up to 8 MiB a frame and at least one mirror, so they are resident when the island first draws. A device loss empties the queue.
- **Eviction.** At an unload the session releases the assets only that island's preparation loaded (its references and their render dependencies: a mesh's slots' default materials, a material's textures), at every host's next safe point, rendering or not, and their mirrors follow where a GPU cache exists; what the world references, and the render dependencies of those of its references loaded then, stay. A released asset loads again at its old version, so no body or hash notices. Assets a script loaded stay.
- **Stats.** `Application.GetStats` gains `PhysicsCompositions`, `SubScenesPreparing`, `SubSceneStalls`, `SubSceneStallMilliseconds` and `ReleasedAssets`. `stats.get` gains `structure` (compositions, ignored writes, the last cause, entity and component, the index's rebuilds and updates) and `subSceneStreaming` (preparations, stalls, the prefetch, late uploads, releases). The new profiler zones are `PhysicsSystem::ComposeUnits` and `SubScenes::Wait`.
- **Perf.** `subScenes/ActivateTerrain/tickMs` (budget 8.0 ms: a 400 m terrain island of 1,025 samples, with M64's 400 m island's parameters (one generator for both parts since the landing, M64's `TERRAIN_SHADOWS_400M_*` with its entities set over the ground by `terrain_ground_height`), with scatter colliders and mesh colliders beside a 6,000-entity world) and `subScenes/PrepareTerrain/ms` (no budget), warning-only; `subScenes/Activate1500/tickMs` measured again against its 16 ms.
- **FeatureTest.** `IslandStreaming.scene` with its terrain island and a second island, a load-and-unload cycler (a soak subject, its period dividing the soak's 250-tick sample interval) and a toggler; its suite in every mode; `IslandStreaming.replay` from `Record.IslandStreaming` (`IslandStreaming.jsonl`, `IslandStreamingReplay.jsonl`, IdSeeds 6201 and 6202).
- **No new** component, field, validation code, settings section, method, pass, golden, format version, fuzz target or library; no committed hash moves.
- **Accepted limits** (`Docs/Decisions/0087-m65-island-streaming.md` decision 1; `Docs/Backlog.md` §2 and §6):
  - a delay shorter than the preparation stalls at the activation tick;
  - a job-found failure is reported at the activation tick;
  - eviction releases only what an island first loaded;
  - the upload budget is a constant;
  - a composition is whole while a refused body or Foliage cell is kept, and a refusal is retried only at the next composition;
  - a photo and `viewport.screenshot` wait for an island's loads in flight;
  - the activation tick's wait drains the whole main-thread queue, a task that would touch the session deferred to after the tick;
  - the navigation stays the world's one gathered mesh, and its search box is unchanged.

**Acceptance**
- "PhysicsSystem: an entity turned off and on again within a tick composes nothing" (fails on `abfef485`)
- "PhysicsSystem: a physics component written with its own values, or a field the composition never reads, composes nothing and is counted as ignored" (fails on `abfef485`)
- "PhysicsSystem: a CharacterController's GravityFactor, InheritGroundVelocity and RideGround apply in place without a composition"
- "PhysicsSystem: a change composes only the subtrees it can alter, and its bodies, handles and settings equal a whole composition's"
- "PhysicsSystem: an island's activation composes only its subtrees and creates its bodies in one batch, and its unload composes nothing"
- "PhysicsSystem: a composition that would reach MaxBodies composes the whole scene, as before"
- "PhysicsSystem: the composition stats name the cause, entity and component of the last composition and of the last ignored mark"
- "PhysicsSystem: Debug builds check every incremental composition against a whole one"
- "Scene: the structure change list names each created, destroyed, moved, enabled and disabled entity and overflows to everything"
- "ScriptEngine: turning an entity off and on again leaves the name and tag index as it is" (fails on `abfef485`)
- "ScriptEngine: the name and tag index follows created, destroyed, renamed and retagged entities in canonical order without a rebuild"
- "PlaySession: a world whose scripts turn an entity off and on and write unchanged physics fields every tick composes physics and rebuilds the name index only at its start" (fails on `abfef485`)
- "SubScenes: an island prepared on jobs is placed at its activation tick as a synchronous preparation places it"
- "SubScenes: an activation whose preparation is not done waits for it, and the state hash equals a ready one's"
- "SubScenes: the activation tick's wait drains the main-thread queue, and a task that would touch the session runs after the tick"
- "SubScenes: a damaged island file fails at the activation tick, and a null Scene at the request"
- "SubScenes: an unload while preparing, a transition and the session's end release the preparation on the main thread"
- "SubScenes: a paused world holds an activation while its preparation runs on"
- "PhysicsSystem: prepared terrain and mesh shapes equal those the main thread builds, and a changed scale or version builds again"
- "PhysicsShape: a shape created on a job is used by a body on the main thread"
- "PlaySession: a crossing with prepared islands ends at one state hash in every frame grouping and job count"
- "AssetManager: a released asset is Unloaded, and its next load gives the same data at the same version"
- "SubScenes: an unload releases the assets only its island loaded and keeps those the world or another island uses"
- "PhysicsSystem: a body built from a released and reloaded asset keeps its shape and handle"
- "GpuResourceCache: a prefetch uploads at most its byte budget a frame, at least one mirror, and a device loss empties its queue" (gpu)
- "GpuResourceCache: the mirrors of released assets go at the next collection, and live counts return to their baseline after an island unloads" (gpu)
- "GpuResourceCache: an island's prefetched mirrors are resident when its first frame draws them" (gpu)
- "StatsGet: stats.get reports the structure's and the streaming's counters"
- "ApplicationBindings: GetStats reports PhysicsCompositions, SubScenesPreparing, SubSceneStalls, SubSceneStallMilliseconds and ReleasedAssets, and raises in a fixed-step callback"
- M50's "SubScenes: an island loads at its activation tick however the frames group the ticks" and "PlaySession: a crossing that loads and unloads islands ends at one state hash in every frame grouping", kept and passing
- `test_sub_scenes.py` passes; the `IslandStreaming` suite passes in the editor, Release and Dist; `IslandStreaming.replay` verifies at one hash in Debug, Release and Dist and fails without its input; every committed replay keeps its hash.
- Perf.py's `subScenes/ActivateTerrain/tickMs` is within 8.0 ms and `subScenes/Activate1500/tickMs` within 16.0 ms, and `subScenes/PrepareTerrain/ms` is recorded (warning-only); every golden stays byte-identical (75 at the base, 77 with M64's at the landing).

**How the game will check it**
- **Sailing from Landfall to Ridgeback in a Dist build: no frame over 33 ms, `Application.GetStats` logged, memory back after Landfall unloads.** An activation tick within 8 ms on a slice-sized terrain island (`subScenes/ActivateTerrain/tickMs`); `SubSceneStalls` stays 0 when `ActivationDelayTicks` covers `subScenes/PrepareTerrain/ms`; the island's assets and mirrors go at its unload ("SubScenes: an unload releases the assets only its island loaded ...", "GpuResourceCache: the mirrors of released assets go ..."); the `IslandStreaming` suite's heap in Release and Dist. The crossing itself is the game's, logging the five new `GetStats` members.
- **The crossing's autopilot replay verifies with `strictHash` in Debug, Release and Dist.** "SubScenes: an activation whose preparation is not done waits for it ...", "PlaySession: a crossing with prepared islands ends at one state hash ...", `IslandStreaming.replay` in the determinism suite. No committed hash moves, so the game's replays verify at 0.13.0 without a re-recording unless a refused body or Foliage cell that today's every-tick recomposition retried mattered to them (the session re-verifies).
- **From Ridgeback's beacon at night, Landfall's lit beacon is visible.** M50's proxies, unchanged.
- **The physics composed every tick on Landfall.** "PlaySession: a world whose scripts turn an entity off and on and write unchanged physics fields every tick ...", and `stats.get`'s `structure` on the game's Landfall naming any composition left (`lastIgnored` names the script's entity).

## Phase 13 — Skerries' S22 and S06's 0.13.0 findings

After the Skerries program (M43 to M65, `Docs/Decisions/0060-skerries-engine-program.md`) ended with phase 12 on 2026-12-10, the Skerries session's next briefs: S22 (a smooth volumetric light) and S06's two findings on 0.13.0 (an island's load and unload each cost two long renderer frames; a test run never releases its start islands' assets). The product owner took S22 with all four of its fixes and both findings in one batch, gated without hardening (`Docs/Decisions/0088-phase-13.md`, "The owner's answers"). Two milestones, each on its own branch and worktree in three waves with an independent review per wave; no setup batch. The merge train is M67 then M66: M67 owns the static path, `GpuResourceCache`, `RenderStats`, `stats.get`, the session and the test runner for the phase and lands without adaptation; M66, the last lander, owns the volume, `Common/Fog.slang`, `TemporalHistory` and the frozen snapshot and pass-declaration headers, sets `EngineVersionString` 0.14.0, regenerates FeatureTest (every replay at its kept hash), renders the six editor-UI images, regenerates the references and runs the phase's gate, `CI.py --require-clang-cl` from the landing worktree (about 4.5 h). The ledger (ADR 0088, "Phase 13 reservation ledger") fixes the IdSeed blocks (M66 6300-6399, M67 6400-6499), the shared lists' order and the contended files. No committed hash moves. Phase end: main pushed, the outcomes relayed to the Skerries session through the product owner, the phase's worktrees and branches removed, a pause for the owner's go-ahead.

## M66 — A smooth volumetric light

**Scope.** Phase 13, last in its fixed train order (M67, M66): its merge appends after M67's in the lists the two share (Perf's three files, the scaffolds, `SceneRendererState.h`, the documents); it owns the volume (`VolumetricFog*`, `Passes/VolumetricFog.slang`, `Common/Fog.slang`, `Shared/VolumetricFogConstants.h`), `TemporalHistory`, `RenderSnapshot.h` and `RenderPassDeclaration.h` for the phase; as the last lander it sets `EngineVersionString` 0.14.0, regenerates FeatureTest (every replay re-recorded at its kept hash), renders the six editor-UI images, checks the pipeline totals at 109, regenerates the references and runs the phase's gate (`Docs/Decisions/0088-phase-13.md` and its ledger; `Docs/Decisions/0089-m66-smooth-volumetric-light.md` decisions 2 to 4). Skerries' S22: the lighthouse beam's edges step in froxel-column blocks and its first metres are a checkerboard side-on. All four of the brief's fixes: the volume's light accumulated over frames with a changing jitter, reprojected and clamped, captures warming up as TAA's do; a cubic B-spline lookup across columns; a quality with 4-pixel columns; each spot and point light sampled only within the part of a slice its cone and range cover. It amends Architecture's "no temporal noise" rule (the accumulation is always on, reproducible through the capture warm-up) and closes the temporal half of `Docs/Backlog.md` §2's volumetric quality row. Delivered in three waves:
- **W66.1:** `VolumetricFogQuality::Ultra` (4-pixel columns, 64 slices) end to end with FeatureTest's case and the Python checks; each light clipped to its cone and range within the slice; the B-spline lookup for every reader of the volume; the two volumetric goldens re-rendered.
- **W66.2:** the temporal accumulation: the jitter sequence (each axis a permutation of eighths), `VolumetricFogConstants` at 144 bytes, two packed history volumes a view (RGB9E5 in `R32_UINT`), reprojection, rejection, the neighbourhood clamp with its apron and its double-buffered groupshared exchange, the blend, the history's validity, the captures' warm-up, device loss and out of memory; the memory measured per quality.
- **W66.3:** the `VolumetricHardCone` golden, Perf.py's High and Ultra metrics and the re-measured Medium and Low, the documents.

Its milestone end is phase 13's batch gate: M66's `CI.py --require-clang-cl` (no hardening).

**Deliverables**
- **Ultra.** `VolumetricFogQuality` gains `Ultra`: 4-pixel froxels and 64 slices, twice High's froxels, capped at the 1080p view's 480 x 270 columns. An appended value: no version, no migration, no hash moves. The default stays Medium; High stays the finest in depth.
- **Narrow shafts.** A spot or point light's in-scatter in a froxel is its share of the slice's ray segment inside its cone and range, sampled there; a light whose cone the segment misses costs no shadow tap. A beam a few metres wide near its lamp is an even line, not a checkerboard, even in one render.
- **Temporal accumulation.** Every render jitters each froxel's sample over an eight-sample sequence that takes each eighth of each axis once; each slice's light term is blended with its history, reprojected through the previous view, rejected outside it and clamped to its current neighbours in a live frame in which the view, a light or the medium changed (W66.2's record: the clamp in every live frame kept a still sub-column beam from converging): the mean of the first eight samples, then a 1/8 blend. Always on wherever a volume draws; no field. The history is two RGB9E5 volumes a view: memory a view at 1080p with the volume 8.4 MB at Low, 33.2 MB at Medium, 66.4 MB at High (twice M64's), 132.7 MB at Ultra (measured on `nvidia-62x`: 9.1, 33.4, 66.8 and 133.7 MB); after a device loss the history starts afresh.
- **Captures.** A screenshot, photo, `Test.Screenshot` or golden of a view that draws a volume renders the eight-render warm-up from a reset history, the exact mean of the sequence within RGB9E5's rounding, byte-identical capture to capture.
- **The lookup.** Every fogged pass samples the volume through a cubic B-spline across columns (four trilinear taps, non-negative weights), so a column's edge is a smooth ramp even without history; a view without a volume draws its old bytes.
- **No new** component, field, method, stats field, pass, pipeline, program, validation code, settings section or library: 109 pipelines and 41 programs stay; the `VolumetricFog` declaration gains a `VolumetricFogHistory` target and its layout two registers.
- **Goldens.** `VolumetricBeam` and `VolumetricShafts` re-rendered and reviewed; `Golden: VolumetricHardCone` (a hard cone across the view and a narrow beam side-on, High beside Ultra, checked numerically): 78.
- **Perf.** `volumetric/StormHigh/gpuCostMs` (High, the game's quality) and `volumetric/StormUltra/gpuCostMs` (1.5 ms each) beside `volumetric/StormMedium/gpuCostMs` and `volumetric/StormLow/gpuCostMs` re-measured, warning-only.
- **FeatureTest.** The `VolumetricFog` suite's case ending at Ultra in every mode (its refused name "Extreme"); `GoldenVolumetricHardCone.jsonl` (IdSeed 6301).
- **Accepted limits** (`Docs/Decisions/0089-m66-smooth-volumetric-light.md` decision 1; `Docs/Backlog.md` §2 and §6): a moving beam lags by about a column at its edges; the clamp runs in a live frame in which the view, a light or the medium changed, so a beam narrower than a column may shimmer whenever the view or a light moves or while the history is young, a still view with still lights converges, and a shadow caster moving under still lights in a still view leaves a trail that fades by 7/8 a render (a third left after eight renders, a tenth after about seventeen); a view's first render after a cut is one sample; a teleport's first frame rejects most of its history; a froxel whose history is rejected restarts at weight 1 and then blends at 1/8 (no per-froxel count), noisier for about 8 frames after a disocclusion; a beam thinner than about a quarter of a froxel's height dips in light within three to four froxels of a very narrow lamp seen side-on (S22's side-on check: the eight jittered rays, an eighth of a froxel apart, sample it across its width; `Ultra` halves the spacing); the history's RGB9E5 rounding (the warm-up mean exact within it, a live blend settling within about 1 % of the largest channel); the histories' memory (two views in an editor, plus the capture renderer after a capture), kept after the scene drops its `VolumetricFog`; the lights' one hard shadow tap and the Fog's medium as before; a player-facing quality setting outside the hash stays out.

**Acceptance**
- "VolumetricFog: a view's froxel grid is its tiles and slices, capped at the 1080p view's columns" (amended for Ultra)
- "FogRegistration: the VolumetricFog follows the Fog in Fog, requires it and is unique per scene, its ranges enforced" (amended: four values)
- "VolumetricFog: the jitter sequence stratifies each axis in eighths and repeats every CaptureWarmupFrames renders"
- "VolumetricFog: the constants clamp every field to its range" (amended: 144 bytes)
- "VolumetricFog: the packed history round-trips within RGB9E5's rounding and saturates at RGB9E5's largest value"
- "TemporalHistory: captures warm up only with TAA, auto-exposure or a volumetric fog in a Lit view" (amended in place)
- "RenderPassDeclarations: the VolumetricFog pass follows SkyLighting in the Ambient stage" (amended: its history target)
- "Shaders: LayoutsMatchReflection" and the `VolumetricFogConstants` row (amended)
- "VolumetricFog: a narrow spot seen side-on lights its froxels evenly along its length" (gpu; fails on `d628a187`; the W66.1 review added its High and near-lamp checks)
- "VolumetricFog: a spot shining at or away from the camera lights the part of each slice inside its cone" (gpu; the W66.1 review's)
- "Fog: the volume's lookup is smooth across columns" (gpu; fails on `d628a187`)
- "VolumetricFog: a still view's history averages its eight jittered renders, and two warm-ups give the same bytes" (gpu)
- "VolumetricFog: a turned camera reprojects its history" (gpu)
- "VolumetricFog: a moving light leaves no trail" (gpu)
- "VolumetricFog: a still live view of a still narrow beam converges in live frames" (gpu)
- "VolumetricFog: the clamp's keys find a moved view, a changed light and a changed VolumetricFog, and nothing else"
- "VolumetricFog: a VolumetricFog changed in a live frame leaves no trail" (gpu)
- "VolumetricFog: a continuing view creates no binding set after its first render" (gpu)
- "VolumetricFog: a history is an R32_UINT volume of its grid's size with storage, kept as a shader resource"
- "VolumetricFog: a lamp's own occluder shadows the beam's first slice" (gpu)
- "VolumetricFog: a cut, a new grid, a lost device and a render without the volume start the history afresh" (gpu)
- "VolumetricFog: the pass refuses a missing history, one smaller than its grid and the same history in and out" (gpu)
- "ViewportCapture: a view drawing a volumetric fog is captured after the warm-up from a reset history" (gpu)
- M64's "VolumetricFog: a volume that cannot be created draws M32's fog and fails nothing else" (gpu; three creations) and "VolumetricFog: a renderer drawing the volume recovers from a device loss with the same image" (gpu; extended), and its other cases kept
- `Golden: VolumetricBeam` and `Golden: VolumetricShafts` updated and reviewed; `Golden: VolumetricHardCone`; every other golden byte-identical (75, the six editor-UI images included).
- `test_volumetric_fog.py` passes; the `VolumetricFog` suite passes in the editor, Release and Dist with its Ultra case; every committed replay verifies at its kept hash.
- Perf.py's `volumetric/StormHigh/gpuCostMs`, `volumetric/StormUltra/gpuCostMs`, `volumetric/StormMedium/gpuCostMs` and `volumetric/StormLow/gpuCostMs` within their budgets (warning-only); the volume's memory per quality recorded, High within twice M64's.

**How the game will check it**
- **The same shots at the same tick and viewpoint: the beam's edges without visible steps, no checkerboard beside the lantern side-on.** A screenshot or photo is the warm-up's mean: "VolumetricFog: a still view's history averages…", "Fog: the volume's lookup is smooth across columns", "VolumetricFog: a narrow spot seen side-on…" and `Golden: VolumetricHardCone` (the brief's hard cone). The game's own shot, at High or Ultra, is the game's.
- **A run of frames while the beam turns: no steps crawling along its edges.** "VolumetricFog: a moving light leaves no trail" and "VolumetricFog: a turned camera reprojects its history"; the edges settle within about a column, and a beam narrower than a column may shimmer while it moves (accepted limits); the game's `profiler.capture` or video judges it.
- **The cost in the 1080p storm frame, within 1.5 ms.** Perf.py's `volumetric/StormHigh/gpuCostMs` (the game's quality), `StormUltra`, `StormMedium` and `StormLow` at 1920 x 1080 with the lighthouse's turning beam in the storm, each the rows with the volume less without it.

## M67 — Island frames and the session's release

**Scope.** Phase 13, first in its fixed train order (M67, M66), with no adaptation at its merge: it owns the static path (`SceneRendererStatic.cpp`, `ShadowPass`), `GpuResourceCache`, `RenderStats`, `stats.get`, `SceneRenderer.cpp`'s stages, `PlaySession`, `SubScenes`, the test runner, the editor's play controller and the hosts' safe points for the phase, and appends first in the lists it shares with M66 (`Docs/Decisions/0088-phase-13.md` and its ledger; `Docs/Decisions/0090-m67-island-frames-and-release.md` decisions 2 to 4). Skerries' S06, its two findings on 0.13.0: an island's load and unload each cost two long renderer frames (the renderer preparing a whole scatter anew, item by item, the proxy's on an unload and the island's own on its return, then again in the minimap's child renderer), and a test run never releases the assets of islands placed at its start (its throwaway sessions place them first, and a session's end released nothing). It amends the rule ADR 0087 decision 3G kept ("A transition and the session's end release nothing"): a session's end and a scene transition release what their islands loaded, as an ownership hand-off between overlapping sessions, so what another live session's islands use passes to it. It lifts ADR 0068's preparation per renderer and answers `Docs/Backlog.md` §2's "a measured frame" for the Prepare stage without jobs. Delivered in three waves:
- **W67.1:** the release as an ownership hand-off across a host's live sessions: `SubSceneSystem::ReleaseAll` and `PlaySession::ReleaseAllStreamedAssets` at every session's end (editor play, its record and replay sessions, a test run during play, the test runner's discovery, case and replay sessions, the editor's replay preflight, the Runtime's feature test) and at a scene transition, proved through the existing `ReleasedAssets` counter; FeatureTest's start-island suite in every mode; the Python cases.
- **W67.2:** zones and counters inside `Stage:Prepare` and `Stage:Deform`; preparation per cell, not per item; prepared cells shared across renderers in the cache; Perf's swap world; every part measured, and the Dist crossing's unexplained frame investigated with the zones.
- **W67.3:** the remaining preparation spread under one per-frame item budget shared by a host's renderers, the cells a view can draw first, a renderer with nothing prepared and every reset render preparing everything; pooled deformation buffers; the record buffer grown by a GPU copy; Perf.py's two metrics; the documents.

Its milestone end is phase 13's batch gate: M66's `CI.py --require-clang-cl` (no hardening).

**Deliverables**
- **The release, an ownership hand-off between overlapping sessions.** An island's streamed asset is released only when no live session's island uses it and no live session's world protects it; at a session's end, and at a scene transition for the old scene, what another live session's islands use passes to that session and the rest is released at the host's next safe point. So a replay or recording started over play keeps what its islands use, a test run during play leaves the paused play session's island assets, a transition's new islands keep theirs, and a session that starts alone finds a fresh process's residency: a test run's start island releases as play's does. Ownership is a host-level record across the live sessions; the existing `ReleasedAssets` counter proves the release (no new interface member). No hash moves; each session loads its start islands again.
- **Zones and counters.** Profiler zones name every part of `Stage:Prepare` (the static set's foliage cells, records, new and released cells, draws, deformations, casters, terrains, decals, weather, volume, sky) and `Stage:Deform` (each texture view's child render, the skinning), and the hosts' uploads and collections; Dist keeps none. `stats.get`'s view summary gains `staticCellsPrepared`, `staticItemsPrepared`, `staticCellsPending`, `staticRecordsWritten` and `deformEntriesCreated`.
- **Preparation per cell.** A static or foliage cell resolves its meshes, materials, keys and shadow casters once per distinct mesh and materials, the items keeping only their matrices' work; the output, and every image, unchanged.
- **Shared prepared cells.** A new cell is prepared once in the `GpuResourceCache` for every renderer: the game view, a texture view's child (the minimap), an editor's second view and captures; each renderer maps its keys. Released with the cell, at a trim, a device loss and a mirror's new version.
- **Spread over frames.** One budget a frame, `MaxStaticItemsPreparedPerFrame` items of new cells, shared by a host's renderers (the game view, its texture views' children, an editor's views), the cells a view can draw first, then those in the shadows' reach; a cell not yet prepared is neither drawn nor cast. Its value, 2,048 items (from a starting 4,096), was measured on the gate machine in a rendering Release editor: about 4.5 ms of preparation in the preparing view and 5.6 to 6.0 ms across a frame's views, over the 4 ms aimed at, accepted (`Docs/Decisions/0090-m67-island-frames-and-release.md`, the W67.3 record). A new cell at a place a renderer's last render drew (a rebuilt cell: a moved, hidden or re-materialed static item, an edited or moved scatter) is prepared at once, outside the budget, so nothing on screen blinks out. A renderer with nothing prepared (its first render, after a device loss, a scene load or a transition), captures, goldens and every reset render prepare everything, so the world never trickles back after a loss.
- **Deformation buffers** released at an unload are pooled and reused at a return; the record buffer grows by a GPU copy instead of re-uploading every held range.
- **The Dist crossing's 269 to 308 ms:** measured with the zones on an engine-side reproduction (an unload beside a second scattered island, the minimap due on the same render, the record buffer at its high); each cause found is fixed within the milestone, or the game is asked for a Release capture of its crossing.
- **Perf.** `subScenes/SwapFrames/cpuMs` and `subScenes/UnloadFrames/cpuMs` (33.0 ms each, the game's frame goal, S06; their measured values recorded): the worst frame of an island's activation or unload and the next four, in a rendering editor, a Landfall-sized proxy and island with 60 skinned meshes and a minimap rendering at every render, so its child render lands on each change's frames (the game's interval 4 stacks it there one swap in four); warning-only.
- **FeatureTest.** `IslandStreamingStart.scene` (a world whose island loads at its start) and its suite in every mode, two `Isolation "Case"` cases each releasing the start island's assets (`IslandStreamingStart.jsonl`, IdSeed 6401).
- **No new** component, field, enum value, validation code, settings section, script API, method, pass, pipeline, golden, format version, fuzz target or library; no committed hash moves; every golden byte-identical.
- **Accepted limits** (`Docs/Decisions/0090-m67-island-frames-and-release.md` decision 1; `Docs/Backlog.md` §2 and §6): a new cell the frame's budget defers shows a frame or a few late in live frames, the visible cells first; a rebuilt cell is prepared at once, so an editor's drag of a large static group or scatter pays its preparation every frame of the drag; a departed island's deformation buffers stay pooled until a trim; a proxy and its island prepare separately; a test run's sessions each load their start islands again; a test run during play leaves the paused play session's island assets loaded; the Prepare stage stays on the main thread.

**Acceptance**
- "FeatureTestRunner: a start island's unload releases its own assets in every case, after discovery placed it" (fails on `d628a187`)
- "SubScenes: a session's end releases what its islands streamed, so the next session's start island releases its own"
- "TestMethods: a test run's replay preflight leaves no island's assets loaded"
- "TestMethods: a test run during play releases its own sessions' island assets and leaves the suspended play session's"
- "EditorPlayController: a replay started over play keeps the assets its islands use and releases the old session's own" (fails on `d628a187`)
- "SubScenes: a scene transition hands the old scene's island assets the new scene's islands use to its ledger and releases the rest" (fails on `d628a187`)
- M65's "SubScenes: an unload releases the assets only its island loaded and keeps those the world or another island uses" and "SubScenes: an unload while preparing, a transition and the session's end release the preparation on the main thread", kept and passing
- "SceneRenderer: a render's Prepare and Deform stages name their parts in child zones" (gpu)
- "StatsGet: the view summary reports the static preparation's and the deformations' counters"
- "StaticScenery: a cell prepared from its per-cell memo equals the per-item preparation" (gpu)
- "StaticScenery: two renderers of one cache prepare a new cell once, and each draws the image it draws alone" (gpu)
- "TextureViews: a texture view's child prepares no static cell its parent prepared" (gpu)
- "GpuResourceCache: shared prepared cells go with their cell's range, a trim and a device loss, and a mirror's new version prepares them again" (gpu)
- "StaticScenery: the renderers of a frame prepare at most the frame's budget between them, visible cells first, and draw a budget-free renderer's image once their cells are prepared" (gpu)
- "StaticScenery: a renderer with nothing prepared prepares every cell at once: its first render, after a device loss, after a scene load or transition" (gpu)
- "StaticScenery: a moved static item's cell and an edited foliage layer's cells draw on the frame of the change under a spent budget" (gpu)
- "ViewportCapture: a capture prepares every static cell at once" (gpu)
- "SceneRenderer: an island's returning deformed items reuse the released entries' buffers, and a trim or a device loss releases the pool" (gpu)
- "GpuResourceCache: a grown static record buffer holds every held range's records" (gpu)
- `test_sub_scenes.py` and `test_static_scenery.py` pass; the `IslandStreamingStart` and `IslandStreaming` suites pass in the editor, Release and Dist; every committed replay verifies at its kept hash; every golden byte-identical (77, 78 at the landing).
- Perf.py's `subScenes/SwapFrames/cpuMs` and `subScenes/UnloadFrames/cpuMs` within 33.0 ms (warning-only); the measurement of every part and the Dist crossing's finding recorded in ADR 0090.

**How the game will check it**
- **Finding 1: the two stages' work spread over frames, or zones that name it; `Streaming: Landfall goes far off` in a Dist testing package, each frame's CPU time from the anchors' log lines.** Both: the zones and counters name every part in an editor or a Release build (Dist keeps no zones); the per-cell preparation and the sharing remove most of the work and the minimap's repeat; the frame's budget spreads the rest. `subScenes/SwapFrames/cpuMs` and `subScenes/UnloadFrames/cpuMs` measure a Landfall-sized swap against the 33 ms goal; "TextureViews: a texture view's child prepares no static cell its parent prepared" and "StaticScenery: the renderers of a frame prepare at most the frame's budget…" pin it. The game's Dist repro is the game's; its proxy may also drop the layers its distance culls (the grass and pebbles).
- **Finding 2: a test run releasing as play does.** "FeatureTestRunner: a start island's unload releases its own assets in every case…" and the `IslandStreamingStart` suite in every mode; the rule for overlapping sessions is written down (a test run during play leaves the paused play session's island assets; a replay keeps what it uses; a transition hands off). The game's suites, run outside play, can read `ReleasedAssets` rising after Landfall and the Sandbar unload.

## Phases 14 to 16 — the Updraft and Ninth Bell engine program

After phase 13 (`Docs/Decisions/0088-phase-13.md`), the product owner's go-ahead of 2026-12-14 opened the Updraft and Ninth Bell engine program (`Docs/Decisions/0091-updraft-ninth-bell-engine-program.md`): the fifteen engine briefs of the two showcase games in design, Updraft's U01 to U09 and Ninth Bell's N01 to N06 (N06 covers Updraft, U07 covers Ninth Bell), every item delivered in full, optional ones included, with nothing sent to `Docs/Backlog.md` as deferred work or an accepted limit, and the owner's three extras: ragdolls, navmesh carving and the camera post effects. Twenty milestones, M68 to M87, in three phases, about 170 builder sessions; one setup item before phase 14 forks raises the Release automation and golden runs' bounds to 3,600 s (ADR 0039 decision 5, amended 2026-12-14), and there is no setup batch beyond it. Phase 14 (M68 to M73): camera-relative rendering (U09), Joints II (N02 and U01 item 7), ropes (U01), entity fingerprints and the game's version (N01, N06), sound through walls and group pitch (N03), doors that change paths (N04). Phase 15 (M74 to M80): terrain seams (U08), local wind and rotor wash (U04), thermal and night vision (U02), foliage at run time and burned ground with larger saves (U03), sequences (U07's runtime), ragdolls. Phase 16 (M81 to M87): local fog and low cloud (U05), rain on glass and lightning (U06), the Sequencer window (U07's editor), rebinding the UI navigation (N05), navmesh carving, and the camera post effects last. Each milestone runs on its own branch and worktree in waves, with an independent review per wave; each phase lands in one batch in its ledger's train, with one merge review and one gate from the landing worktree: `CI.py --require-clang-cl` for phases 14 and 15, and `CI.py --milestone`, the program's one hardened gate, at phase 16's last lander (the owner's answer 2). Each phase's ledger and milestone ADRs are written before it forks. Phase end: main pushed, the outcomes and corrections relayed to both games' sessions through the product owner, the phase's worktrees and branches removed, a pause for the owner's go-ahead.

Phase 14's merge train is M73, M72, M71, M68, M69, M70 (ADR 0091, "Phase 14 reservation ledger"). M73 owns navigation and lands without adaptation; M72 owns the audio engine and `AudioSystem`; M71 owns `PlaySession`, the state hash and the replay format; M68 owns the renderer core and brings the earlier landers' debug draws into its render space; M69 owns the joint files and adds its part to M71's per-entity appender; M70, the last lander, owns `PhysicsSystem` and `PhysicsWorld`, draws its rope in M68's render space, sets `EngineVersionString` 0.15.0, regenerates FeatureTest (every replay at format 6, `Joints.replay` and `CharacterMoves.replay` at new hashes for M69's fields), records the demos' upgrades (M72's `Audio` section, M71's replay format), renders the six editor-UI images, regenerates the references and runs the phase's gate. The ledger fixes the IdSeed blocks (M68 6500-6599 to M73 7000-7099), the shared lists' order and the contended files. No demo's committed hash moves.

## M68 — Camera-relative rendering

**Scope.** Phase 14, fourth in its fixed train order (M73, M72, M71, M68, M69, M70): its merge appends after M71's hunks in the session, the test runner and the test host and after the earlier landers' entries in the shared lists (Perf's three files, the scaffolds, the suites, `stats.get`), and its one rebase of the debug drawings, where they enter the snapshot, covers M72's and M73's without a hunk in their files; it owns the renderer core for the phase (`RenderSnapshot.h`, `RenderStaticSet.h`, `ViewConstants`, `InstanceRecord`, `SceneRenderer.cpp`, `ShadowPass.cpp`, the shaders' world positions), and M70's rope tube follows its render space at M70's merge (ADR 0091 and its ledger; `Docs/Decisions/0092-m68-camera-relative-rendering.md` decisions 2 to 4). Updraft's U09: near geometry seen from far out jitters and its shadows stripe (a cockpit panel 0.7 m from the eye moves 1.1 px frame to frame 11.2 km out, 0.07 px at home), because positions, interpolation and the view are single precision at world magnitude. Every item of the brief: what is drawn no longer depends on the distance from the origin, presentation only, with the limit stated (100 km, tested). It amends ADR 0012 decision 6 (a snapshot's positions become relative to its origin) and the rendering half of ADR 0069 decision 1's "no origin rebasing" limit, and closes `Docs/Backlog.md` §6's row on the image-based light's clouds taken over the world origin. Delivered in three waves:
- **W68.1:** a double translation beside every float world matrix, written by `TransformSystem` and read by extraction alone, its changes reaching only the render-side change lists; interpolation, attachments and skinned palettes in double; the snapshot's `Origin` and `AnchorOrigin`, every position relative to the origin (forced to 0 in this wave), every debug drawing rebased once where it enters the snapshot; the editor's explicit camera in double; world-space particles and trail points stepped relative to an anchor; `Test.GetProjectedPosition`; the bit-identity proof.
- **W68.2:** the origin switched on, snapped to a 256 m grid with hysteresis; cell-anchored static and foliage records (`InstanceRecord` 224 bytes) rebased on the GPU by one function; the origin cell in `ViewConstants`' free words and the shadow and selection constants; culling; cascades fitted in render space and snapped in the world; the static shadow cache, TAA, motion vectors, the volume's history and texture views across origin moves; mirrors, bakes and far texture views with their own snapshot; the panel test (and the grid's decision); `Golden: LargeWorld` and its four twins.
- **W68.3:** the world-anchored patterns from the anchor (wind gusts, sky altitude and clouds, the image-based light's clouds under the camera, the water's clipmap, detail frame and drift wrap, the weather's box and fold, the pixel-perfect camera, the editor's grids); the editor's gizmos, picking and brushes at distance; `stats.get`'s `renderOrigin`; 24 far-twin goldens; FeatureTest's `LargeWorld` suite and replay; `test_large_world.py`; Perf; the documents.

Its milestone end is phase 14's batch gate: M70's `CI.py --require-clang-cl` (no hardening).

**Deliverables**
- **Precise translations, presentation only.** `WorldTransformComponent` and `PreviousWorldTransformComponent` gain a double `Translation`; the float matrices, physics' change lists, `InterpolationResetTag` and `Transform.RenderPosition` are bit-identical, so no simulation state, script value or state hash changes.
- **Render space.** A snapshot's positions are relative to its `Origin`, a double on a 256 m grid kept while the camera stays within 256 m of it (the camera always within about 443 m, a float step of 30 µm); 0 for every scene whose camera lies within 128 m of the world origin, every golden included. World-anchored patterns take their absolute frame from `AnchorOrigin`.
- **The GPU.** Static and foliage records hold a 32 m cell and an offset, shared by every view and origin; one rebase function in `Common/RenderSpace.slang` for the scene, shadow and selection programs, so their depth bits stay identical and a still item's motion stays exactly zero; no new pass, pipeline, program or binding (109 and 41 stay).
- **Shadows and temporal state.** Cascades fitted in render space with their texel grid anchored to the world; the static shadow cache, TAA's history, motion vectors, the volume's history and texture views rebased once per origin move; the move frame's shadow redraw counted (never more than a frame with the cache cleared) and its GPU time printed by Perf.
- **Everything else drawn:** wind, sky and clouds, water (with the detail drift's wrap fixed at the three layers' common period, 34 `DetailScale`), weather, particles and trails (anchored), mirrors, probes and bakes, photos, far texture views (their own snapshot beyond 2,048 m), the editor's camera, gizmos, picking, brushes and grids.
- **The stated limit.** Rendering holds to at least 100 km from the origin, tested at (7,900, 7,900), (15,000, 15,000), the map's corner (24,576, 24,576) and 100 km; the simulation's float step (1 mm at 8 to 16 km, 2 mm at 16 to 33 km, 4 mm at 33 to 65 km, 8 mm beyond) stays with the release tier's floating origin.
- **The render-space contract** for later milestones: an exact snapped origin, positions computed once in double, cell-anchored cross-frame data, anchored patterns from `AnchorOrigin`, history rebased, caches keyed with the origin; M70's rope tube and U08's seams (shared edge vertices stay bit-equal) follow it.
- **No new** component, field, enum value, validation code, settings section, format, method or MCP tool; `stats.get`'s view summary gains `renderOrigin` (68 fields); the `Test` namespace gains `GetProjectedPosition`.
- **Goldens.** `Golden: LargeWorld` (79), authored on a 1/128 m grid; 28 far twins (the scene translated by grid multiples, the anchor kept), each byte-identical to a reference rendered in the same run: the home scene with every root translation rounded as at the twin's offset (a root moved to 24,576 m rounds to 1/512 m, so no twin can equal its committed home image).
- **Perf.** `foliage/Landfall26kCorner/gpuMs` (3.0 ms, the home set's budget), warning-only.
- **FeatureTest.** `LargeWorld.jsonl` (6501), `LargeWorldReplay.jsonl` (6502), `GoldenLargeWorld.jsonl` (6503): the `LargeWorld` suite in every mode and its replay.

**Acceptance**
- "TransformSystem: a precise translation equals the exact composition of its chain in double"
- "TransformSystem: precise translations leave the float world matrices, the change lists and RenderPosition bit-identical"
- "Scene: a change of an entity's precise translation alone reaches the render lists and never the simulation lists"
- "PlaySession: the interpolation snapshot keeps each entity's previous precise translation"
- "RenderExtraction: a flying rig's child panel projects as steadily at 11.2, 21.2, 34.75 and 100 km as at home" (fails on `f33b9b52`)
- "RenderExtraction: a skinned palette and a bone attachment far from the origin are as precise as at home"
- "RenderSnapshot: SelectRenderOrigin keeps its origin within reach and snaps to the grid beyond it"
- "RenderExtraction: a scene moved by whole grid steps extracts bit-identical render-space data"
- "RenderExtraction: an origin of 0 extracts a root's values bit for bit and a child's within one rounding, and every position of a snapshot is relative to its origin"
- "RenderExtraction: an enabled Foliage reaches the snapshot with its layers at its world matrix" (amended: the cell plus the relative translation in double)
- "RenderStaticCache: a static cell carries each item's precise translation"
- "Shadows: a cascade far from the origin is the cascade at home, and its texel grid holds across an origin move"
- "TemporalHistory: an origin move rebases the previous camera, worlds, particles and waters, and a still item keeps zero motion while the origin stays"
- "RenderAnchoring: the gusts, the clouds, the water's levels and detail frame, the weather's fold and the sky's altitude are one absolute field at two origins"
- "RenderAnchoring: the precipitation face's cache key is one absolute key at two origins"
- "WaterGeometry: the detail drift wraps on the layers' common period, so the foam and the second layer never jump" (fails on `f33b9b52`)
- "WaterGeometry: a water's detail coordinates stay within the lattice's reach at any distance from its frame"
- "SkyLighting: the image-based light takes its clouds under the camera, stepped"
- "ParticleSimulation: world-space particles step relative to their anchor, bit-identical at home and as precise far out"
- "TrailSystem: a trail's points are recorded relative to its anchor, bit-identical at home and as precise far out"
- "ViewProjection: a render-space pixel ray plus the origin is today's world ray at home"
- "EditorCamera: navigation 35 km out keeps its double precision"
- "FeatureTestRunner: GetExtractedPosition adds the snapshot's origin and GetProjectedPosition projects in render space"
- "StatsGet: the view summary reports the render origin"; "Shaders: SharedStructsMatchReflection" and "Shaders: LayoutsMatchReflection" (amended)
- "LargeWorld: a cockpit panel's centroid moves under 0.2 px a frame and within 0.05 px of home's at every test place" (gpu)
- "LargeWorld: the cabin's shadow on the panel is as even far out as at home" (gpu)
- "SceneRenderer: cell-anchored static and foliage records draw far from the origin as at home" (gpu)
- "SceneRenderer: the prepass, the forward pass and the selection mask place a far static item at the same depth bits" (gpu)
- "SceneRenderer: a static cell straddling the frustum's edge at 100 km is drawn" (gpu)
- "GpuResourceCache: an origin move rebuilds no foliage cell and rewrites no static record" (gpu)
- "ShadowPass: an origin move reuses every cached shadow map and draws the same shadows" (gpu)
- "ShadowPass: an origin move's frame draws the shadow work of a frame that keeps its origin" (gpu)
- "SceneRenderer: a world rendered at two origins a grid step apart draws the same image" (gpu; without waters and rain)
- "SceneRenderer: waters and rain at two origins a grid step apart differ only by their vertices' rounding" (gpu)
- "VolumetricFog: an origin move reprojects the volume's history" (gpu)
- "TextureViews: a texture view far from its parent's origin renders its own snapshot as precisely as a near one" (gpu)
- "SceneRenderer: a renderer drawing far from the origin recovers from a device loss with the same image" (gpu)
- `Golden: LargeWorld`, its four twins and the 24 far twins each byte-identical to its same-run reference; every other golden passes unchanged (78 at the base), but the 21 that the sky's and the skybox's view ray from the point at infinity moved, re-baselined by the lead's decision (a precision fix; `Docs/Decisions/0092-m68-camera-relative-rendering.md`, the W68.3 record's part 1b).
- `test_large_world.py` passes; the `LargeWorld` suite passes in the editor, Release and Dist; `LargeWorld.replay` and every committed replay verify at their hashes in Debug, Release and Dist.
- Perf.py's `foliage/Landfall26kCorner/gpuMs` within 3.0 ms (warning-only), the origin move's frame printed; `foliage/Landfall26k/*`, `lod/Forest/gpuMs` and `staticScenery/20000Entities/cpuMs` re-read.

**How the game will check it**
- **The red panel 0.7 m before the cockpit eye moves under 0.2 px at (7,900, 7,900) and (15,000, 15,000), as at home.** "RenderExtraction: a flying rig's child panel projects as steadily…", "LargeWorld: a cockpit panel's centroid moves under 0.2 px…", the `LargeWorld` suite in every mode and `Golden: LargeWorld`'s twins at both places. The game's probe holds with its cockpit camera a child entity of the aircraft; a script-placed camera keeps the float step (a correction to the brief).
- **The cabin's shadow on the panel stays even at both places.** "LargeWorld: the cabin's shadow on the panel is as even far out as at home", the cascades' case and the shadow goldens' far twins.
- **The World suite's hashes are unchanged by the engine update.** "TransformSystem: precise translations leave the float world matrices… bit-identical", the determinism suite and every committed replay at its kept hash; the game's own World suite on 0.15.0 is the game's. A body simulated apart from the camera keeps the simulation's float step until the floating origin (a correction to the brief).

## M69 — Joints II

**Scope.** Phase 14, fifth in its train order (M73, M72, M71, M68, M69, M70): its merge appends after M68's in the lists the phase shares (`BuiltinComponents.h`, the scaffolds and suites, Perf's three files, the documents), adds its joint state to M71's per-entity fingerprint appender, writes its per-entry joint hash through M71's sink, and appends its hunks of `PhysicsWorld.{h,cpp}` (the destructor's and the placement's one line each), `PhysicsSystem.h`, `PhysicsSystemVehicles.cpp`'s `RankConstraints` and their state headers before M70, which owns `PhysicsSystem.*` and `PhysicsWorld.*` for the phase (ADR 0091 and its ledger; `Docs/Decisions/0093-m69-joints-ii.md` decisions 2 to 4). Ninth Bell's N02 (gear, rack-and-pinion and pulley joints for the clockwork puzzles: torque both ways, no drift over a 35-minute loop) and Updraft's U01 item 7 (point and swing-twist joints for slings and bails), with the rest of `Docs/Backlog.md` §2's "Jolt's other constraints" row (cone, six degrees of freedom, path) and its "Joint tuning" row; both rows close, ragdolls going to their own phase 15 milestone on these joints. Gears and racks are the engine's own couplings, since Jolt's drift fix holds only for whole-number ratios from a common zero. Delivered in three waves:
- **W69.1:** the world: point, swing-twist, cone, six-DOF, path (with its arc-length table) and pulley on Jolt's constraints; the gear and rack-and-pinion couplings (a Jolt user constraint counting each hinge's whole turns exactly, committed at the velocity setup and recounted in the position step, coupling relative to a moving frame with a body that appears twice merged, re-meshing where a teleport places a body, bilateral, breakable); per-joint solver steps, soft hinge and slider limits, one-way motors; every refusal before Jolt; the readings; the world cases, the drift regression first.
- **W69.2:** the eight components, three structs and four enums, the four M37 joints' new fields; the exclusion group; composition, the new `PHYSICS_JOINT_INVALID` subjects, synchronization (couplings after plain joints), kept state, priorities, breaking, the hash part as one function of an entry; the session, validator and determinism cases.
- **W69.3:** the script reads, `physics.jointInfo`, the debug view, FeatureTest's `Mechanisms` scene, suite and replay, `test_physics.py`, Perf's `joints` part, the documents.

Its milestone end is phase 14's batch gate: M70's `CI.py --require-clang-cl` (no hardening).

**Deliverables**
- **Eight joints** (category Joints, version 1, one joint per entity): `PointJoint`, `SwingTwistJoint` (swing cones, twist limits, swing and twist motors to a target rotation), `ConeJoint`, `SixDofJoint` (each of its six axes Free, Limited or Fixed, with friction, a motor and a direction; spring limits on translation), `PathJoint` (a Hermite path of points, looping or not, six rotation modes, a motor whose target is metres along the path) and `PulleyJoint` (two fixed points, a ratio, minimum and maximum lengths, `MaxLength` -1 the length at formation) on Jolt; `GearJoint` (`Ratio`, negative for gears turning opposite ways) and `RackAndPinionJoint` (`MetresPerTurn`; a drum of radius R is 2πR) as couplings on their own entities naming the `HingeJoint` and `SliderJoint` entities they couple.
- **No drift.** A coupling counts each hinge's whole turns as integers (unwrapped on the branch its angular velocity predicts, at any speed, at the velocity setup, and recounted from that in the position step, so a hinge crossing ±π inside a step keeps its turn) and corrects the exact phase error, so any ratio stays in phase over any loop; its zero is where its joints are when it forms, is mended or a teleport places one of its bodies; a body made again keeps the train's phase.
- **Torque both ways.** A wedged gear stops the train and the crank (a wedge is a `FixedJoint` added where the gear stands and removed to free it, so every wedge holds the gear where it is); a crank feels the train's reflected inertia.
- **Joint tuning** on all twelve joints: `VelocitySteps` and `PositionSteps` (Jolt's per-constraint overrides); `LimitFrequency` and `LimitDamping` (soft limits) on hinges and sliders; `MotorDirection` (Both, Positive, Negative) for one-way motors. No version bump: added fields with defaults.
- **The session.** Couplings synchronize after the plain joints and solve after them, before the vehicles; kept frames, the path's points and fraction, the pulley's formed length and the couplings' phase are kept across body re-creations and hashed per joint entity, the function M71's fingerprints share.
- **Reads.** 22 proxy methods (`SwingTwistJoint:GetTwistAngle`, `GetSwingAngles`, `SixDofJoint:GetTranslation`, `GetRotation`, `PathJoint:GetPathPosition`, `GetPathLength`, `PulleyJoint:GetLength`, `GearJoint:GetError`, `RackAndPinionJoint:GetError`, and each type's `GetForce` and `GetTorque`); `physics.jointInfo` with `twist`, `swing`, `translation`, `rotation`, `pathPosition`, `length` and `error`; the collider view draws each type; `OnJointBreak` covers every type.
- **Validation.** `PHYSICS_JOINT_INVALID` gains the subjects "hinge", "slider", "coupled", "twist", "path" and "pulley"; no new code.
- **FeatureTest.** `Mechanisms.scene` and its suite in every mode (the sacristy lock, the funicular, the sluice, the four-point sling, the bail, a cone pendulum, a six-DOF drawer, a mine cart on a looping path, every field and method) and `Mechanisms.replay` from its recording suite (`Mechanisms.jsonl` 6601, `MechanismsReplay.jsonl` 6602).
- **Perf.** `joints/Mechanisms/tickMs` (1.0 ms, warning-only): a 20-gear train with the other mechanisms in lockstep.
- **Hashes.** FeatureTest's `Joints.replay` and `CharacterMoves.replay` and M37's committed machines hash take new values (their scenes' joints gain default fields; the simulation is unchanged); no demo holds a joint, so no demo moves and no `project.upgrade`.
- **No new** category, validation code, settings section, script namespace or callback, method, stats field, pass, pipeline, golden, format version, fuzz target or library; every golden byte-identical.
- **Frozen for the ragdolls milestone** (phase 15): `PhysicsJoint.h`, `PhysicsWorld.h`'s joints section, `SwingTwistJoint`, `ConeJoint`, `PointJoint` and `HingeJoint` version 1, the priority ranks, the hash's per-entry function and `physics.jointInfo`'s result.

**Acceptance**
- "PhysicsWorld: a point joint pendulum swings with the period of the analytic pendulum"
- "PhysicsWorld: a swing-twist joint holds its body within its swing cones and twist limits, and its motors drive it to a target rotation"
- "PhysicsWorld: a cone joint keeps its body's axis within its half angle"
- "PhysicsWorld: a six-DOF joint frees, limits and fixes each axis by its mode, and its translation limits give by their spring"
- "PhysicsWorld: a path joint's motor drives its body around a looping path to a position in metres along it"
- "PhysicsWorld: a pulley holds its first length plus ratio times its second between its minimum and maximum"
- "PhysicsWorld: a gear pair at ratio -1.5 stays in phase across 5,000 turns" (fails with Jolt's own gear and drift fix)
- "PhysicsWorld: a six-gear train stays within 1e-3 rad of phase over a 35-minute loop"
- "PhysicsWorld: a coupling counts its hinges' whole turns at 1,000 rad/s"
- "PhysicsWorld: a coupling's position step keeps the phase when a hinge crosses ±π inside a step"
- "PhysicsWorld: a gear pair on a swinging frame couples the gears' turns relative to the frame"
- "PhysicsWorld: two equal gears on one light swinging plate stay in phase"
- "PhysicsWorld: a crank driving a gear train accelerates as the train's reflected inertia gives"
- "PhysicsWorld: a gear welded to the world stops its train and the crank under a constant torque"
- "PhysicsWorld: a rack travels MetresPerTurn along its slider for each turn of its pinion"
- "PhysicsWorld: destroying a coupled joint or its body destroys the coupling first, and its handle goes invalid"
- "PhysicsWorld: soft hinge and slider limits give by their spring, and equal soft limits hold like a spring"
- "PhysicsWorld: a one-way motor drives its joint one way only and lets it go the other"
- "PhysicsWorld: per-joint solver steps keep a long chain under a heavy load from stretching"
- "PhysicsJoints: a coupling formed after its hinges meshes where its gears are and keeps that phase"
- "PhysicsJoints: a coupled gear's body created again keeps the train's phase and its counted turns"
- "PhysicsJoints: a coupling whose named joint is not in force is not in force, and returns with it"
- "PhysicsJoints: a gear coupling slips above its BreakTorque, and mended meshes where its gears then are"
- "PhysicsJoints: a teleported gear re-meshes where it is placed and the train does not turn back"
- "PhysicsJoints: a path joint attaches its body at the path point nearest its anchor at every creation"
- "PhysicsJoints: a pulley whose MaxLength is -1 keeps the length it was formed at"
- "JointsRegistration: the twelve joints exclude each other, and the four M37 joints' new fields default to today's behaviour"
- "PhysicsJoints: a sacristy lock, a funicular, a sluice and a sling end in one state with 0, 1 and 8 Jolt threads" and "PhysicsJoints: the mechanisms' state hash equals the committed constant in every configuration"
- "ProjectValidator: PHYSICS_JOINT_INVALID reports a coupling naming no hinge, a degenerate path and a pulley's crossed lengths"
- "JointBindings: each new joint type reads its readings, force and torque after the last step"
- "JointDebugDraw: each new joint type draws its shape in its state's colour"
- "PhysicsMethods: physics.jointInfo reports a gear's error, a pulley's length and a six-DOF joint's translation and rotation in play"
- M37's cases extended to the new types: the refusals, the priorities, the reasons, the hash part, the two histories, the removal paths, the random joints under Jolt's asserts; "PhysicsJoints: the machines' state hash equals the committed constant in every configuration" re-committed.
- `test_physics.py` passes; the `Mechanisms` suite passes in the editor, Release and Dist; `Mechanisms.replay` verifies at one hash in Debug, Release and Dist and fails without its input; `Joints.replay` and `CharacterMoves.replay` re-recorded, every other replay at its kept hash; every golden byte-identical (78).
- Perf.py's `joints/Mechanisms/tickMs` within 1.0 ms (warning-only), measured and recorded.

**How the game will check it**
- **The sacristy lock: a crank turned by forces drives five gears to three tumblers; a wedged gear stops the train and the crank.** The `Mechanisms` suite's lock cases (two wedges at different angles) and `Mechanisms.replay`; "PhysicsWorld: a crank driving a gear train accelerates…" and "PhysicsWorld: a gear welded to the world stops its train and the crank…". The game's own lock is the game's.
- **The funicular: a car on a slider, a counterweight on a pulley, a Velocity motor on the drum; it stops at both stations without drift after 20 round trips.** The suite's funicular case (within 1 mm after 20 trips: the drum's hinge, a `RackAndPinionJoint` of 2πR to the car's slider, a `PulleyJoint` to the counterweight), with the rack and pulley world cases and the 35-minute train case.
- **A rack-driven sluice gate opened and closed by a hand wheel.** The suite's sluice case and the replay.
- **Replays of each verify in Debug, Release and Dist.** `Mechanisms.replay` in the determinism suite; the thread and committed-constant cases.
- **U01 item 7: a stretcher on a four-point sling, the bucket's bail.** The suite's sling (`PointJoint` legs) and bail (`SwingTwistJoint`) cases; M70 adds the sling under a winched `Rope` at its merge.

## M70 — Ropes

**Scope.** Phase 14, last in its train order (M73, M72, M71, M68, M69, M70): it owns `PhysicsSystem.{h,cpp}` and `PhysicsWorld.{h,cpp}` for the phase (M72, M71 and M69 append), appends after the other landers in every shared list, and at its merge writes its rope item in M68's camera-relative render space, adds the stretcher-on-a-four-point-`PointJoint`-sling case over M69's joints and joins M71's per-entity fingerprint appender; as the last lander it sets `EngineVersionString` 0.15.0, regenerates FeatureTest, records the demos' `project.upgrade`s (M72's `Audio` section, M71's replay format 6), renders the six editor-UI images, regenerates the references and runs the phase's gate (ADR 0091 and its phase 14 ledger; `Docs/Decisions/0094-m70-ropes.md` decisions 2 to 4). Updraft's U01, items 1 to 6 (item 7's joints are M69's): a rope or cable between two bodies or a body and a fixed point, with a winch, contact with the world, a drawn tube, script reads and determinism, plus the lead's decisions: rope-on-rope contact, capstan friction at wraps, the in-place mass write, the break at the connected end and a 1.5 px minimum drawn width. The load is carried by an implicit Jolt constraint through the cable's wraps with every body's mass; the cable's shape, drag, contact and winch are a first-party XPBD line beside it; the drawing is a skinned tube on the existing deform path. Nothing goes to `Docs/Backlog.md`. Delivered in four waves:
- **W70.1:** the rope in the world without contact: `Physics/PhysicsRope.h`, `PhysicsWorld.h`'s Ropes section, the load path (a unilateral soft Jolt user constraint, `User2`, at the cable's axial stiffness), the cable (its points relative to a per-rope double anchor on a 256 m grid, so it steps far from the origin as at home; eight substeps, gravity, drag against per-point air, long-range attachments, bending, end impulses, winch insertion, sleep, catenary start, teleports), breaking at the connected end, `PhysicsWorld::SetBodyMass`.
- **W70.2:** contact: segment contacts through Jolt queries, wrap runs on static, kinematic, end and third Dynamic bodies, spans with capstan friction (stick and slip at `e^(mu theta)`), rope and self contacts, loads carried across another rope's span, "random ropes never reach a Jolt assert".
- **W70.3:** the session and tools: `Rope` in a new Ropes category, `PHYSICS_ROPE_INVALID`, synchronization after the foliage bodies, PreStep's winch and air with the air hook phase 15's local wind feeds, PostStep's breaks and `OnRopeBreak`, free ends, the attach rule, in-place mass in the session, the hash part, ropes holding light bodies, the twelve `Rope` methods, `physics.ropeInfo`, the debug view.
- **W70.4:** drawing and coverage: `engine://Meshes/RopeTube`, `RopeRenderer`, extraction (arc-length interpolation, rendered ends, the minimum width, the edit catenary), the `RopeTube` golden and gpu cases, FeatureTest's `Ropes` scene, suite and replay, Perf's `ropes` part, the documents.

Its milestone end is phase 14's batch gate: M70's `CI.py --require-clang-cl` (no hardening).

**Deliverables**
- **`Rope`** (category Ropes): `ConnectedBody` (a body, null for a world point), `Anchor`, `ConnectedAnchor`, `Attached`, `Length`, `MinLength`, `MaxLength`, `WinchSpeed`, `WinchAcceleration`, `WinchMaxForce`, `MassPerMetre`, `Stiffness` (EA), `Damping`, `BendStiffness`, `Radius`, `SegmentLength`, `DragCoefficient`, `Collide`, `CollideRopes`, `CollisionLayer`, `Friction`, `CollideConnected`, `BreakForce`, `Broken`, `VelocitySteps`, `PositionSteps`. The load bobs on its physical stretch `T L / EA`, two-way with the aircraft at any mass ratio; up to 256 points a cable.
- **The winch:** the speed ramps to its target, stops at the drum's limits and stalls above `WinchMaxForce`; the rest length moves continuously, so nothing jumps and no energy is gained.
- **Contact:** the cable rests on and slides over bodies, terrain and foliage trunks, and carries its load around wraps (a ledge, a skid, a trunk, a body it presses down); capstan friction holds a wrap until its sides' tensions part by `e^(mu theta)`; ropes collide with each other and themselves, and a load hung over another rope reaches that rope's ends.
- **Breaking:** above `BreakForce` the connected end lets go, `Broken` is written and `OnRopeBreak(self, tension)` is called; the cable hangs from its hoist. A connected entity leaving play frees the end.
- **In-place mass:** a Dynamic body's `Mass` or `MassProperties` written in play keeps its body, contacts, joints, vehicle and ropes (amending ADR 0014 decision 11 and ADR 0062 decision 3), so a filling bucket stays one body.
- **The air hook:** the cable's drag reads the air at each point through `IPhysicsAirSource` (`PhysicsSystem::SetAirSource`), the scene's `Wind` until phase 15's local wind sets its field there.
- **Drawing:** `RopeRenderer` (`Material`, `MinScreenWidth` 1.5 px, shadows) draws a lit, shadowed, skinned tube interpolated between ticks, meeting its rendered ends, at least 1.5 px wide at any distance, in M68's render space; no new pass, pipeline or snapshot member.
- **Reads:** the `Rope` proxy's `GetTension`, `GetPathLength`, `GetWinchSpeed`, `GetStartPosition`, `GetEndPosition`, `GetStartVelocity`, `GetEndVelocity`, `GetStartForce`, `GetEndForce`, `IsTouching`, `GetContacts` and `GetPoints`; `physics.ropeInfo`; the debug view; `PHYSICS_ROPE_INVALID`.
- **Determinism:** a rope part in the physics block (nothing without a rope, so no committed hash moves) and in M71's per-entity appender.
- **Golden:** `RopeTube` (a power line, a hoist cable, a far 5 mm cable kept visible), with its far twin byte-identical to a same-run reference (M68's form).
- **Perf:** `ropes/Hoist90m/tickMs` (0.3 ms, warning-only).
- **FeatureTest:** `Ropes.scene` and its suite in every mode, `Ropes.replay`, `RopeSling.scene` (a stretcher on four `PointJoint` straps) and `RopeSling.replay`, the golden scene (IdSeeds 6701 to 6705).
- **No new** registry enum, settings section, script namespace, MCP tool, pass, pipeline, program, file format, fuzz target or library.

**Acceptance**
- "PhysicsWorldRopes: a 60 m line under a 2,250 kg body swings a 300 kg load at the pendulum's period" (the free top body's two-body period, `2 pi sqrt(L M / (g (M + m)))`)
- "PhysicsWorldRopes: a loaded cable stretches by T L / EA"
- "PhysicsWorldRopes: the winch reels at its speed under load with no step in position" and "PhysicsWorldRopes: winching never adds energy"
- "PhysicsWorldRopes: a 10 kg hook under a 2,250 kg body holds its length"
- "PhysicsWorldRopes: a cable laid over a box edge carries its load along the wrapped path and slides as its anchor passes", "…a wrap on an end body folds into its attachment", "…a cable bent over a Dynamic body presses it with T (u_in - u_out)"
- "PhysicsWorldRopes: a wrap holds until its sides' tensions part by e^(mu theta), then slips" and "…a cable wound twice round a post holds e^(4 pi mu) times its free end's pull"
- "PhysicsWorldRopes: a cable hung over another rope's span carries its load into that rope's ends" and "…ropes and one rope's own segments never pass through each other"
- "PhysicsWorldRopes: a rope breaks at its connected end above its BreakForce and holds below it", "…reeling in stalls while the tension exceeds WinchMaxForce", "…a free end hangs from its start", "…a cable at rest sleeps and wakes with an end, the air or a setting", "…the cable's drag pulls each point toward its air"
- "PhysicsWorldRopes: random ropes and edits never reach a Jolt assert" and "…ropes given the same priorities step identically whatever order they were created in"
- "PhysicsWorldRopes: a rope between kinematic ends at (24,576, 50, 24,576) swings, sags and slides as at home" and "…a start leaving its grid cell moves the cable anchor by whole steps and the cable steps on unchanged"
- "PhysicsWorld: SetBodyMass changes a Dynamic body's mass in place, keeping its handle, contacts, joints and ropes"; "PhysicsSystem: a Dynamic body's Mass written every tick keeps its body, joints and ropes"; "PhysicsSystem: a MassProperties moves a Dynamic body's centre of mass, and a write keeps the body and its velocities" (amended in place)
- "PhysicsRopes: each rope that cannot be made gets one PHYSICS_ROPE_INVALID naming its reason" and "ProjectValidator: PHYSICS_ROPE_INVALID reports a rope without a body, with both ends on one body or with its Length outside its range"
- "PhysicsRopes: a rope keeps its cable when its body is created again", "…an end entity leaving play frees the end without a break", "…attaching a rope longer than its path never yanks", "…the winch writes Length each tick and stops at MinLength and MaxLength", "…an end teleported re-forms the cable at rest", "…the air source reaches every cable point, and without one the scene's Wind does"
- "PhysicsSystem: a broken rope writes Broken, its break reaches the listener after the joint breaks, and Broken written false mends it"; "ScriptEngine: OnRopeBreak reaches the rope entity's behaviours after the step's joint breaks"
- "PhysicsRopes: a hoist, a drift, a ledge and a break end in one state with 0, 1 and 8 Jolt threads", "PhysicsRopes: the ropes' state hash equals the committed constant in every configuration" and "PhysicsRopes: one state reached through two histories steps identically"
- "CharacterController: a light platform hung by ropes from a static beam is held"
- "RopeBindings: every Rope method reads the rope after the last physics step, and a rope not in force raises"; "PhysicsMethods: physics.ropeInfo reports a rope in play"; "RuntimeAutomationServer: physics.ropeInfo reports a rope of the Runtime's session"; "RopeDebugDraw: a rope draws its cable, runs and contacts in its state's colour"
- "BuiltinMeshes: the RopeTube is a unit tube of 256 rings of 8 sides, each ring skinned to its own joint"
- "RopeExtraction: a rope's rings are its two ticks' cables resampled by arc length and blended at the snapshot's alpha, meeting its rendered ends", "…a winch's inserted point moves no ring by more than its arc-length share", "…an edit scene draws a rope as its catenary", "…a rope keeps MinScreenWidth at any distance and its Radius where that is wider", "…a rope far from the world origin draws in render space as at home"
- "RopeRenderer: a 5 mm rope 100 m from the camera covers a pixel along its whole span at 1080p" (gpu) and "RopeRenderer: the deform pass places the tube within tolerance of the CPU reference" (gpu)
- "PhysicsRopes: the rope part reaches its owner's fingerprint and the world hash's bytes are the sink's"
- `Golden: RopeTube` and its far twin (byte-identical to its same-run reference); every other golden byte-identical (the six editor-UI images included)
- `test_physics.py` reads `physics.ropeInfo` in play; the `Ropes` and `RopeSling` suites pass in the editor, Release and Dist; `Ropes.replay` and `RopeSling.replay` verify at one hash in Debug, Release and Dist and fail without their input; every committed replay verifies at its kept hash
- Perf.py's `ropes/Hoist90m/tickMs` within 0.3 ms (warning-only)

**How the game will check it**
- **Hovers at 20 m and 90 m, the rescuer lowered at 1 m/s and winched back with a 90 kg patient on a stretcher.** The `Ropes` suite's two hovers and the `RopeSling` suite (four `PointJoint` straps), with the winch, energy and light-hook cases.
- **A 3 m drift at a 60 m length: a pendulum's period, damped by drag.** The pendulum case and the suite's drift case at the two-body period (the aircraft free horizontally swings with its load, 6.1 % faster than a fixed top), the cable-drag case; a rigid load's own air drag is the game's force (the record's correction 7).
- **A 30 m long line's 600 L bucket filling to about 700 kg and lifting out.** The suite's bucket case, its mass written while it fills with the rope in force throughout, and the 700 kg stretch case.
- **A cable lying across a ledge as the aircraft passes.** The ledge, wrap and capstan cases, the suite's ledge case and `Ropes.replay`'s ledge checkpoint.
- **Replays verify in every configuration; the cost of one 90 m cable is measured.** Both replays in the determinism suite's four runs, the thread-count and committed-hash cases, and `ropes/Hoist90m/tickMs`.

## M71 — Entity fingerprints and the game's version

**Scope.** Phase 14, third in its fixed train order (M73, M72, M71, M68, M69, M70): its merge keeps M73's and M72's hunks and appends after theirs in the lists it shares (`PlaySession.{h,cpp}`, `ScriptHost.h`, `RuntimeApp.cpp`, the scaffolds, Perf's three files, the documents); it owns `PlaySession.{h,cpp}`, the state hash and the replay format for the phase, and M69 and M70, landing after it, add their per-owner physics parts through its appender contract (`Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md` decisions 2 to 4). Ninth Bell's N01 and N06 (N06 covers Updraft): a fingerprint of one entity or a subtree, without the tick, readable by gameplay and by `play.state`, cheap enough for a town each quarter-hour and the lens every tick; a failing replay naming what diverged; the game's own version, label and development flag in scripts, `Game.json`, `session.info`, the log and crash reports, never in the state hash and pinned by replays. Delivered in four waves:
- **W71.1:** the fingerprint core: per-type hash plans over the serialized fields, `EntityFingerprint` with its filter, subtrees and body modes, the physics blocks rebuilt on per-owner appenders through a typed sink (the world hash byte for byte), the world-level parts, the committed constants at Jolt thread counts 0, 1 and 8.
- **W71.2:** `Entity:GetFingerprint`, `Scene.GetFingerprints`, `play.state {fingerprints}`, Perf's town and its two tick metrics, FeatureTest's `Fingerprints` suite in every mode.
- **W71.3:** `Application.GetGameVersion`, one version rule, `Game.json` v3, the per-export label (`project.export`, `Editor --export-label`, `Export.py --label`), `session.info`'s version, the log and crash lines, FeatureTest's `GameVersion` suite in every mode.
- **W71.4:** replay format 6: a divergence sketch at every checkpoint by default, exact delta tables by choice, the world parts, the `Game` header and its pinning, every report naming the diverged entities; the exact form's size for a 35-minute town loop; FeatureTest's three replays and its regeneration at format 6; the documents.

Its milestone end is phase 14's batch gate: `CI.py --require-clang-cl` (no hardening).

**Deliverables**
- **Fingerprints.** `Entity:GetFingerprint(options?)` and `Scene.GetFingerprints(entities, options?)` (up to 4,096 in one call): 16 hex digits of XXH64 over the entity's name, parent, flag and tags (`Members`, never its own id), its components in the serializer's order (`Include`, `Exclude`, at most 64 names) and its physics state (`Body`: `Full`, `Pose` positions and rotations only, or `None`), or its subtree's with each member's depth. A pure read in every phase; never the tick, `Random` or any world-level block; never in the world hash. The same value in Debug, Release and Dist at every Jolt thread count.
- **The physics blocks as per-owner parts.** Bodies, characters, joints, vehicles, placed wheels, foliage and 2D bodies each write their owner's bytes through one sink, which the world hash (unchanged byte for byte) and the fingerprint share; a later lander's new part (M69's couplings, M70's ropes) joins the same way, and a hashed component field needs nothing.
- **`play.state {fingerprints}`**: named entities' fingerprints by path or id, with the same options, in request order.
- **Replay format 6.** Each checkpoint and the final tick hold either a 1,217-byte sketch (the default: 4 partitions of 12 cells, naming 8 changed entities completely 99 % of the time) or, with `input.record {divergence: "Exact"}` or `test.run {recordDivergence: "Exact"}`, the entities changed since the previous checkpoint against a per-replay dictionary; both carry the eight world parts (Random, ids, the scene's structure, native, UI, save data, pause, locale), and the table holds every entity the scene document holds, disabled ones included. A failing playback names the first entity that diverged and every one it can (`input.replay`'s `diverged`, the stop reason, `test.run`'s rows): the sketch names about a dozen, the exact form all. Versions 1 to 5 read with no tables.
- **The game's version.** `Application.GetGameVersion()`: `Version` and its parts, `Label`, `Development` (true in the editor), `EngineVersion`, `Build` (the running binary's). A replay records `{Version, Label, Development, EngineVersion}` and every playback presents them, `Application.GetVersion` included, so a replay that saves the version verifies after a bump and in every mode; `Build` is never pinned.
- **`Game.json` v3** with `GameVersion` and `Label`; the label per export; `Export.Version` under the exporter's rule everywhere (three parts 0 to 65535, no leading zeros); `session.info`'s `version`, `label`, `development`; the Runtime's log line and crash report name the game's version.
- **No new** component, field, validation code, settings section, method, MCP tool, callback, pass, golden, fuzz target or library; no committed hash moves.
- **Perf.** `fingerprint/Town275/tickMs` (0.5 ms), `fingerprint/Lens12/tickMs` (0.1 ms) and `replay/Town35MinExact/MiB` (8.0), warning-only.
- **FeatureTest.** `Fingerprints.jsonl` (6801), `GameVersion.jsonl` (6802), `FingerprintsReplay.jsonl` (6803) and `GameVersionReplay.jsonl` (6804): two suites in every mode, `Fingerprints.replay` (sketch), `FingerprintsExact.replay` and `GameVersion.replay`; every replay at format 6 at its kept hash. The demos' replays move to format 6 by the last lander's recorded upgrades.

**Acceptance**
- "StructInfo: a hash plan writes every stored serialized field in declaration order"
- "EntityFingerprint: equal states at different ticks give equal fingerprints"
- "EntityFingerprint: moving an isolated body by 1 cm changes only its fingerprint"
- "EntityFingerprint: an excluded component never changes the fingerprint"
- "EntityFingerprint: a subtree fingerprint changes with any member and with its shape"
- "EntityFingerprint: Body Pose ignores velocities, sleep and kept state; None ignores bodies" and "…a kinematic body moved to a pose and one placed there agree with Body None"
- "EntityFingerprint: the entity's own id is left out, and Members false leaves its name, parent, flag and tags out"
- "EntityFingerprint: every serialized field reaches the fingerprint" (property case over every registered component)
- "EntityFingerprint: native and unknown components are fingerprinted by their canonical text"
- "EntityFingerprint: an unknown component name, a list over 64 names and a non-finite value are refused, located"
- "EntityFingerprint: a pile's fingerprints match committed constants at Jolt thread counts 0, 1 and 8"
- "PhysicsSystem: the world hash's physics bytes are the per-owner parts' through the sink"
- "PhysicsSystem: an entity's state holds its bodies, character, joint, vehicle, wheel and foliage parts, without its id"
- "Physics2DSystem: an entity's state holds its 2D bodies' parts, without its id"
- "EntityBindings: GetFingerprint reads the entity's or its subtree's fingerprint with the options"
- "SceneBindings: GetFingerprints fingerprints many entities in one call, in order"
- "SceneBindings: fingerprints raise in an edit evaluation, for a destroyed entity and for bad options"
- "PlayMethods: play.state returns named entities' fingerprints in request order" and "…refuse unknown entities and components at their pointers"
- "VersionText: a version is three decimal parts of at most 65535 without signs or leading zeros" and "…a build label is empty or 1 to 32 letters, digits, '-' and '.'"
- "ProjectSettings: Export.Version takes the exporter's rule"
- "GameManifest: version 3 carries the game's version and label, and versions 1 and 2 read without them" and "…a bad GameVersion or Label is refused at its pointer"
- "ApplicationBindings: GetGameVersion reads the host's version, label and development flag, the session's version"
- "Exporter: the label and the game version reach Game.json and the report"; "ExportMethods: project.export refuses a bad label at /label"; "EditorCommandLine: --export-label needs --export and a valid label"
- "SessionMethods: session.info's project names its version, label and development flag"
- "CrashHandler: a report's App line names the game's version and label"; "ProcessContext: the log's start line names the app's version"
- "ReplayDivergence: a sketch names every entity that differs up to its capacity", "…an overloaded sketch says it names part of the difference and never names a wrong entity", "…a sketch is 1,217 bytes with eight world parts and the same on every run", "…delta tables rebuild each checkpoint's table exactly; a returning entity keeps its index, a new one appends its id" and "…the table holds every entity the serializer writes, a disabled one included"
- "ReplayData: a version 5 replay reads as version 6 with no divergence tables and a null Game", "…version 6 keeps the divergence tables and the Game header through text and cooking" and "…a malformed sketch, table or Game header is refused at its pointer"; the `ReplayData` and `GameManifest` fuzz cases kept with seeds at their new versions
- "ReplayRecorder: a recording keeps a sketch at every checkpoint by default and delta tables when asked"
- "ReplayPlayer: a failing checkpoint names the first entity that diverged", "…an exact replay names every entity that differs, past the sketch's capacity", "…a difference only in a world-level part names that part" (each of the eight), "…a playback presents the recorded game and engine versions and refuses a session that presents others" and "…a version 5 replay plays with the host's game version"
- "FeatureTestRunner: a failed Checkpoint row names the first entity that diverged"; "ReplayMethods: input.replay reports the diverged entities, and input.record refuses divergence on Stop"; "ProjectMethods: project.upgrade rewrites a version 5 replay at version 6 with its hashes kept"
- The `Fingerprints` and `GameVersion` suites pass in the editor, Release and Dist; `Fingerprints.replay`, `FingerprintsExact.replay` and `GameVersion.replay` verify at one hash in the Debug and Release editors and the exported Release and Dist, each failing without its input; every committed replay verifies at its kept hash.
- `test_fingerprints.py`, `test_replay.py`, `test_read_replay.py`, `test_export.py`, `test_export_cli.py`, `test_client.py`, `test_runtime.py` and `test_perf.py` pass; Perf.py's three metrics within their budgets (warning-only), measured in their waves' records.

**How the game will check it**
- **Living 07:00 to 12:00 and skipping it give equal 12:00 fingerprints, citizen by citizen.** "EntityFingerprint: equal states at different ticks…", "…Body Pose ignores velocities…" and the `Fingerprints` suite's skip case in every mode; the game compares one tick after the skip, its rail-driven citizens with `Body = "None"` and its props with `Pose`, excluding `NavAgent` (its solved velocity), the components the lens writes (`MaterialParameters`, `RenderLayer`), `Animator` and `AnimatorIk`.
- **A prop moved 1 cm changes only its fingerprint; a `MaterialParameters` tint leaves the filtered one unchanged.** "…moving an isolated body by 1 cm…", "…an excluded component never changes…" and the suite's cases.
- **The Release editor's original-day fingerprints match a Dist testing export's.** The committed constants and `Fingerprints.replay` and `FingerprintsExact.replay` at one hash across the four runs.
- **The lens's cost at 25 citizens and about 250 props.** `fingerprint/Town275/tickMs` and `fingerprint/Lens12/tickMs`.
- **A failing replay names what diverged; `play.state` returns named fingerprints.** The `ReplayPlayer` cases, `test_replay.py`, `test_fingerprints.py`; the exact form's size for a 35-minute loop, `replay/Town35MinExact/MiB`.
- **"Ninth Bell 0.3.0 (demo)" from a Dist export, "0.3.0 (dev)" in editor play; a save records the version; `Game.json` holds it; a replay verifies after a bump.** The `GameVersion` suite in every mode, `GameVersion.replay` across the four runs, "GameManifest: version 3…", "ReplayPlayer: a playback presents the recorded game and engine versions…" and `test_replay.py`'s bump.

## M72 — Sound through walls and group pitch

**Scope.** Phase 14, second in its fixed train order (M73, M72, M71, M68, M69, M70): its merge appends after M73's in the lists the two share (`BuiltinComponents.h`, `ProjectValidator.cpp`, the scaffolds, Perf's three files, the documents); it owns the audio engine, `AudioSystem`, `SessionMusic` and the `Audio` bindings for the phase, appends one occlusion query to M70's physics headers and its audio wiring to M71's `PlaySession`; its new project `Audio` section's recorded `project.upgrade` of the demos is M70's last-lander duty (ADR 0091 and its phase 14 ledger; `Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md` decisions 2 to 4). Ninth Bell's N03, both parts: eavesdropping needs sound muffled through walls and doors, heard through open ones, and an audibility the subtitles can read deterministically; the 21:00 stop needs every group's pitch to sink. Authored rooms and portals plus a two-way occlusion cast through the physics world, per-collider, per-layer and default materials, an outdoor floor, every spatial voice occluded (one-shots included) under a project switch with a per-source override; a gameplay query from simulation state; a pitch per group with linear ramps, and one-shot and music options. It closes "pitch", "filters and sends on one-shots" and "occlusion" in `Docs/Backlog.md` §2's Audio row. Delivered in three waves:
- **W72.1:** group pitch (a multiplier on every voice of the group, linear ramps on the engine's frame clock, kept across scene replacement), one-shot options (pitch, filter, send, occlusion), music pitch, the voice's ramped gain before its send split; the bindings, `audio.stats`' pitch fields and the `AudioPitch` suite in every mode.
- **W72.2:** the `Audio` settings section; `AudioOccluder`, `AudioRoom`, `AudioPortal`, `AudioOcclusion` and `AudioOccluderMaterial`; the occlusion cast in `PhysicsWorld` and `PhysicsSystem`; `Scene/AudioPropagation` (rooms, a hop-bounded portal path, materials, the `Diffraction` floor, audibility); `Audio.GetPropagation` and `Audio.GetAudibility`; three validation codes.
- **W72.3:** the voices' occlusion in `AudioSystem` (sources and one-shots), `audio.stats`' and `Test.GetAudioSource`'s occlusion fields, room and portal outlines, the `AudioOcclusion` scene, suite and replay in every mode, the Python cases, Perf's two metrics at the town's scale, the documents; its checks run the feature suite in Release, then the export suite (Release, Dist), then the determinism suite, as the landing does.

Its milestone end is phase 14's batch gate: `CI.py --require-clang-cl` (no hardening).

**Deliverables**
- **Group pitch.** `Audio.SetGroupPitch(group, pitch, seconds?)` and `GetGroupPitch(group)`: each voice plays at its own pitch times its group's (Doppler on top), between 0.01 and 16, ramped linearly; the session's mix carries the pitches across `Scene.Load` and `Scene.Reload`, and the session's end restores the editor's. A group at 1 mixes bit for bit as before. No automatic link to the time scale: a game ramps it beside `Time.SetTimeScale`.
- **One-shots and music.** `Audio.PlayOneShot(clip, position?, volume?, group?, options?)` with `OneShotOptions {Pitch, Occluded, LowPass, HighPass, Send}`; `MusicOptions.Pitch` and `MusicState.Pitch`.
- **The occlusion model.** Rooms are `AudioRoom` boxes (`Priority`, `Outdoor`); openings are `AudioPortal`s with an `Openness` scripts write as a door swings; a direct path counts each collider crossed both ways (a single-sided wall occludes from either side), its material the collider's or its body's `AudioOccluder` (presets Stone, Wood, Glass, Cloth, Metal, or Custom), else its physics layer's entry in the project's `LayerMaterials`, else the project's `Default`; a portal path is the shortest open way within `MaxPortals` hops and `MaxDistance`, heard from the listener's doorway at its length; between outdoor points the direct path is floored by the project's `Diffraction`. The louder path wins.
- **Every spatial voice.** Sources and one-shots, under the project's `Audio.Occlusion.Enabled` (off by default) and a source's `AudioOcclusion {Occluded}` override either way, a one-shot's `Occluded` option; occluded voices take the path's gain (before the reverb send) and the lower low-pass, and a portal path moves them to the doorway. Non-spatial voices and the session's music are never occluded.
- **The gameplay query.** `Audio.GetPropagation(from, to?)` and `Audio.GetAudibility(from, source?, listener?)`, from the simulation's transforms and the physics world in the fixed step, with or without an audio engine, equal in every configuration while the listener is simulation state (an `AudioListener` moved only in the fixed step, or the player's position passed as `listener`); whatever the switch, they describe the model.
- **The `Audio` settings section**: `Occlusion {Enabled, Layers, Default, LayerMaterials, Diffraction, MaxDistance, MaxPortals}`; validation `AUDIO_OCCLUSION_UNKNOWN_LAYER`, `AUDIO_PORTAL_ONE_ROOM`, `AUDIO_OCCLUDER_NO_COLLIDER`. Its canonical key reaches the four demos through M70's recorded `project.upgrade` (each `.eproj` gains the section's defaults; no replay hash moves).
- **Observability.** `audio.stats`: each group's `pitch`, each voice's `effectivePitch`, `occluded`, `occlusionGain`, `occlusionLowPass`, `occlusionDistance`, `occlusionPortal`; `Test.GetAudioSource`'s pitch and occlusion fields; room and portal outlines with the editor's overlays.
- **No new** method, MCP tool, callback, namespace, hash block, format version, pass, pipeline, golden, fuzz target or library.
- **Perf.** `audio/Occlusion40/updateMs` (0.5 ms) and `audio/Audibility25/tickMs` (0.25 ms), warning-only, in a generated town of Ninth Bell's 45 buildings (about 120 rooms and 135 door and window portals, 40 voices); a per-tick cache of the portal graph only if the Release measure is over budget.
- **FeatureTest.** `AudioOcclusion.jsonl` (6901: the inn, its tunnel, an outdoor corner, subtitles from the query), `AudioOcclusionReplay.jsonl` (6902), `AudioPitch.jsonl` (6903), in every mode.

**Acceptance**
- "AudioEngine: a group's pitch ramps linearly over the frames its setter names and multiplies every voice of the group"
- "AudioEngine: a voice plays at its pitch times its group's, between MinAudioPitch and MaxAudioPitch"
- "AudioEngine: a group at pitch 1 mixes bit for bit as before group pitch, and a group pitch ramp's capture is bit-identical across runs"
- "AudioEngine: SetMix sets every group's pitch at once and GetMix returns the targets"
- "AudioEngine: SetGroupPitch refuses an unknown group, a pitch outside MinAudioPitch to MaxAudioPitch and a ramp beyond MaxFadeFrames"
- "AudioEngine: while the device reads, a group pitch ramp steps at each Update by the frames it read"
- "AudioEngine: a voice's gain ramps over AudioEffectRampFrames before the send split, and a gain of 1 copies exactly"
- "AudioSystem: TakeMix and AdoptMix keep the groups' pitches across a scene replacement, and the system's end restores the recorded ones"
- "AudioSystem: a one-shot plays at its options' pitch, filter and send"
- "SessionMusic: a request's pitch plays its voice at that pitch, a kept voice takes it at once and a crossfaded voice keeps its own"
- "AudioBindings: SetGroupPitch and GetGroupPitch drive the session's pitch and read 1 without an audio engine"
- "AudioBindings: PlayOneShot's options and PlayMusic's Pitch are checked before the mixer, with or without an engine"
- "AudioMethods: audio.stats reports each group's pitch and each voice's effective pitch"
- "ProjectSettings: the Audio section defaults to occlusion off and refuses out-of-range values"; "ProjectSettings: every AllSettings.eproj value is observed by its consumer" (amended)
- "AudioRegistration: the occluder, room, portal and occlusion components register in Audio with their ranges, requirements and descriptions"
- "PhysicsWorld: an occlusion cast counts each collider's front-face crossings each way and skips sensors, characters and the ignored bodies"
- "PhysicsSystem: CastOcclusion names each crossed collider entity with its body's layer, sorted by collider UUID"
- "AudioPropagation: a crossed collider's material is its own AudioOccluder's, else its body entity's, else its layer's entry, else the default"
- "AudioPropagation: a single-sided wall occludes from either side and a closed mesh counts once"
- "AudioPropagation: a point's room is the highest-priority room holding it, ties in canonical order"
- "AudioPropagation: sound reaches another room through open portals over one and two hops, and Openness 0 closes a path"
- "AudioPropagation: a path takes at most MaxPortals portals and none beyond MaxDistance"
- "AudioPropagation: a portal path is heard from the listener's doorway at the path's length" (finite with the listener at the doorway's centre)
- "AudioPropagation: between two outdoor points the direct path is floored by the project's Diffraction, and an outdoor portal carries sound round a corner"
- "AudioPropagation: the audibility follows the source's distance law as miniaudio's three laws do"
- "AudioBindings: GetPropagation and GetAudibility read the simulation's transforms, never the interpolated ones, and work without an audio engine"
- "AudioBindings: GetAudibility's listener argument replaces the listener"
- "ProjectValidator: AUDIO_OCCLUSION_UNKNOWN_LAYER, AUDIO_PORTAL_ONE_ROOM and AUDIO_OCCLUDER_NO_COLLIDER name their settings and entities"
- "AudioSystem: an occluded source takes the lower low-pass and the path's gain, and a portal path moves it to the doorway"
- "AudioSystem: an occluded spatial one-shot is muffled from its first frame and refreshed while it plays"
- "AudioSystem: AudioOcclusion overrides the project's switch for its source both ways, and with the switch off every voice's settings are as before"
- "AudioSystem: non-spatial voices and the session's music are never occluded"
- "AudioSystem: a source behind a closed door captures a lower RMS than through the open door"
- "AudioMethods: audio.stats reports each voice's occlusion gain, low-pass, distance and portal"
- "RenderAnnotations: an AudioRoom's box and an AudioPortal's opening are outlined with the editor's overlays"
- The bindings, scene and project fuzz cases with their amended seeds and families.
- The `AudioOcclusion` and `AudioPitch` suites pass in the editor, Release and Dist; `AudioOcclusion.replay` verifies in the Debug and Release editors and the exported Release and Dist runs and fails without its input; every other committed replay at its kept hash; every golden byte-identical (78).
- `test_audio.py` and `test_validate.py` pass; Perf.py's `audio/Occlusion40/updateMs` and `audio/Audibility25/tickMs` within their budgets (warning-only).

**How the game will check it**
- **The inn: muffled chimes and faded subtitles behind the closed door; clear chimes from the doorway with it open; the same from the water tunnel.** The `AudioOcclusion` suite's closed-door, open-door and tunnel cases (the query, the voices' occlusion fields, the captured levels), "AudioPropagation: a portal path is heard from the listener's doorway at the path's length" and "AudioSystem: an occluded source takes the lower low-pass and the path's gain…". The game authors its inn's rooms, portals (on the frames) and materials.
- **A replay of that eavesdropping verifies in Debug, Release and Dist.** `AudioOcclusion.replay` (subtitles from `Audio.GetAudibility` in `OnFixedUpdate`) in four runs; the game keeps its listener in the fixed step or passes the player's simulated position as `listener`.
- **The ninth bell: every group's pitch sinks to about a quarter over three seconds; the bell's last stroke slow and low.** The `AudioPitch` suite's ninth-bell case and "AudioEngine: a group's pitch ramps linearly…"; the game calls `Audio.SetGroupPitch` for each group beside `Time.SetTimeScale`, and the world pause holds what must fall silent (a pitch never reaches 0).
- **The audio cost in the square at the 19:00 concert, measured.** `audio/Occlusion40/updateMs` and `audio/Audibility25/tickMs`; the game measures its square through `profiler.capture`'s `AudioSystem::UpdateOcclusion` zone.

## M73 — Doors that change paths

**Scope.** Phase 14, first in its fixed train order (M73, M72, M71, M68, M69, M70), with no adaptation at its merge: it owns navigation for the phase (`Asset/NavMeshData`, `Navigation/*`, `Session/NavigationAgents`, the bake, the navigation view and validation) and appends first in the lists it shares (`BuiltinComponents.h`, `ProjectValidator.cpp`, the callback lists, `PlaySession.cpp`'s §5.7 step 4d with M71 appending after, the scaffolds, Perf's three files, the documents) (`Docs/Decisions/0097-m73-doors-that-change-paths.md` decisions 2 to 4). Ninth Bell's N04: a door, gate or bridge marked at the bake that scripts open and close at run time, paths and the crowd following from the next fixed step without a rebake; keys per query and per agent; unreachable goals reported; agents told to re-plan; all of it simulation state, deterministic in every configuration. Item 6's carving round arbitrary obstacles is the owner's separate extra in phase 16, building on this milestone's format, which decision 3J freezes for it; M73 delivers `ClosedByObstacles` for a lane an obstacle blocks. It amends `Docs/Backlog.md` §2's Navigation row and §6's obstacle row; nothing goes to the Backlog. Delivered in three waves:
- **W73.1:** navmesh format 3 (a passage table with each passage's baked box, a passage index per polygon and per link); the `NavPassage` component; the bake's passage marking (temporary colour areas, so no polygon straddles a doorway) and assignment, in a pure Asset module (the non-carving bake's, which a rebake keeps); `navigation.bake`'s `passages` and `emptyPassages`; `NAV_PASSAGE_EMPTY`; FeatureTest's passage scene in every mode; FeatureTest's three meshes rebaked at version 3, their replays at their kept hashes.
- **W73.2:** the run time: per-tile passage tables, walking and locating filters, access masks, the passages a path crosses, a two-level reachability graph (per tile, then the edges between tiles) and `Navigation.IsReachable`, `Navigation.IsPassageOpen`; the passage sync and `OnNavPassageChanged` in §5.7 step 4d; `Engine` agents under `NavAccess`; the `NavAccess` component and the query options; `NAV_ACCESS_UNKNOWN_KEY`; the suite's brief checks in every mode.
- **W73.3:** the navigation view's passages; `NavigationPassages.replay`; the Python cases; Perf's `navigation/Town45/switchTickMs`; the documents; its checks run the feature suite in Release, then the export suite (Release, Dist), then the determinism suite, as the landing does.

Its milestone end is phase 14's batch gate: `CI.py --require-clang-cl` (no hardening).

**Deliverables**
- **`NavPassage`** (category Navigation after `NavObstacle`): a box the bake marks (`HalfExtents`, `Cost`, hidden from scripts) and its run-time state (`Open`, `Key`, `ClosedByObstacles`). A closed passage is a wall to `FindPath`'s search, `Raycast`, `MoveAlongSurface`, `RandomPoint`'s spread and reachability, never to locating an end, so a goal behind a locked door is unreachable rather than moved; a start in a closing doorway leaves it on the side it stands on, or stays where it stands when that side meets only another closed passage (the lead's W73.2 and W73.3 reviews). A `NavLink` on a passage's entity closes with it (a ladder, a drawbridge). `ClosedByObstacles` closes a passage while a `Box` `NavObstacle` covers its baked box (a handcart in a lane).
- **`NavAccess`** (after `NavPassage`): `Keys` (closed passages these pass), `Avoid` (keys never passed) and `AvoidPassages` (passages never passed); an `Engine` agent's moves follow its entity's, and any query takes it as `Access`.
- **Query options and results.** `NavigationQueryOptions` gains `Keys`, `Avoid`, `AvoidPassages` and `Access` (`ClosestPoint` refuses them); `FindPath` returns a fifth value, the passages its path crosses (`{Corner, Passage, Key, Open}`); `Navigation.IsReachable` answers without a search (a two-level graph of the mesh's regions, passages and links, per tile and between tiles; `MinY` through a polygon walk); `Navigation.IsPassageOpen` reads the synced state.
- **The sync and the event.** §5.7 step 4d first evaluates every passage of the mesh (by UUID; an absent, destroyed or disabled one is open), then delivers `OnNavPassageChanged(passage, open)` for each change of state or key to every started behaviour that defines it, in execution order, then runs the crowd. A switch reaches the crowd in its tick and every query after it; the world pause holds it; the hash covers the components, and a write after the tick's sync reaches queries at the next step 4d. A mesh without passages runs exactly as before.
- **Format 3.** Source and cooked version 3 (1 to 3 read; the `NavMeshData` fuzz target's seeds gain it); the bake input's passages block only when passages exist, so no committed mesh turns stale; the bake writes version 3 for every mesh, identical polygons for a scene without passages.
- **Frozen for the carving extra:** format 3's passage fields and index semantics, the area-id and Detour-flag allocation (0x1 walkable, 0x2 passage, the rest reserved), the per-tile passage tables, the two-level graph rebuilt a tile at a time, the passages' semantics; the colouring and centroid assignment are frozen as the non-carving bake's (a rebake keeps its indices), carving's tiles carrying per-tile (area, passage) classes instead.
- **Validation.** `NAV_PASSAGE_EMPTY` (a passage the mesh holds nothing of) and `NAV_ACCESS_UNKNOWN_KEY` (a key or passage no `NavPassage` answers), Warnings with fixtures.
- **The navigation view** draws each passage's polygons in its state's colour and its box outlined, in edit and play.
- **Perf.** `navigation/Town45/switchTickMs` (1.5 ms, warning-only): a 45-building town with 55 passages and 25 agents running errands, three passages switching every 30 ticks, the whole switching tick.
- **FeatureTest.** `NavigationPassages.scene` and its suite in every mode, and `NavigationPassages.replay` (a morning of three doors locked and unlocked by input) (`NavigationPassages.jsonl` and `NavigationPassagesReplay.jsonl`, IdSeeds 7001 and 7002).
- **No new** method, settings section, stats field, state-hash block, `PlaySessionPhase`, golden, fuzz target or library; no committed hash moves; no `project.upgrade`.

**Acceptance**
- "NavMeshData: the artifact names its type and format version, and its loader is registered" (amended: version 3)
- "NavMeshData: a version 3 payload and source round-trip their passages byte for byte"
- "NavMeshData: version 1 and 2 sources read with no passages and answer as before"
- "NavMeshData: passage tables, polygon passages and link passages outside the format's rules are refused"
- "NavMeshPassages: touching passages take different colours in UUID order, counting down from the free area ids"
- "NavMeshPassages: a coloured polygon goes to the passage whose box holds its centroid, else to the nearest box"
- "NavigationBakeInput: passages are read in canonical order and hashed in a block of their own, so a scene without them hashes as before"
- "NavMeshBuilder: a doorway passage's polygons lie inside its box and no polygon straddles its edge"
- "NavMeshBuilder: two touching passages stay apart, and a passage across a tile border keeps its one index"
- "NavMeshBuilder: NotWalkable wins over a passage, a passage over a Cost box, and a passage in a HeightBands box keeps its bands"
- "NavMeshBuilder: a NavLink on a passage's entity carries its index"
- "NavMeshBuilder: a tile needing more passage colours than its free area ids fails the bake, naming the tile and its passages"
- "NavMeshBuilder: a scene without passages bakes the polygons, areas, detail and links it baked before"
- "NavigationBake: the result counts each agent type's passage polygons and names the passages that marked nothing"
- "NavigationWorld: a closed passage walls FindPath, Raycast, MoveAlongSurface and RandomPoint's spread, and opening it lets them through"
- "NavigationWorld: a key passes a closed passage, and Avoid and AvoidPassages keep a query out of an open one"
- "NavigationWorld: a goal behind a closed passage is unreachable, not cut, and its end is not moved"
- "NavigationWorld: a start inside a closed passage leaves it on the side it stands on"
- "NavigationWorld: FindPath lists the passages its corridor crosses in order, with the corner before each"
- "NavigationWorld: a link on a passage closes with it"
- "NavigationWorld: IsReachable agrees with FindPath under keys, avoidances, one-way links and MinY"
- "NavigationWorld: the reachability graph built tile by tile, and one tile's level rebuilt with its top-level edges, equals the graph built whole"
- "NavigationWorld: a mesh without passages answers every query as before"
- "NavigationPassages: a passage's state follows Open, and ClosedByObstacles closes it under a Box NavObstacle but not a Cylinder"
- "NavigationPassages: a passage whose entity is absent, pending destruction or disabled is open"
- "PlaySession: NavigationAgents syncs the passages before the crowd, without a NavAgent too, and not while the world is paused"
- "NavigationAgents: OnNavPassageChanged reaches every started behaviour that defines it in execution order, the changes in table order, for an open state or a key"
- "NavigationAgents: an Engine agent stops at a closed passage and passes it with its NavAccess key"
- "NavigationAgents: a session's start and a scene replacement sync the passages without an event"
- "NavigationAgents: a write to Open reaches the crowd in its tick and every query after it"
- "ScriptNavigation: Keys, Avoid, AvoidPassages and Access reach the walking queries, ClosestPoint refuses them, and FindPath's fifth value lists the passages it crosses"
- "ScriptNavigation: IsReachable and IsPassageOpen answer from the session's synced passages"
- "NavigationRegistration: NavPassage and NavAccess follow NavObstacle in Navigation, their ranges and lengths enforced"
- "ProjectValidator: NAV_PASSAGE_EMPTY reports a passage the scene's mesh holds nothing of, an island's on its anchor"
- "ProjectValidator: NAV_ACCESS_UNKNOWN_KEY reports a key and a passage no NavPassage of the scene answers"
- "NavigationDebugDraw: a passage's polygons are drawn in its state's colour and its box outlined"
- "NavMeshData: 10,000 seeded mutations of a payload never crash" and "Bindings: 10,000 seeded play-session calls reject invalid inputs before physics", kept with their new seeds and family
- The `NavigationPassages` suite passes in the editor, Release and Dist; `NavigationPassages.replay` verifies in Debug, Release and the exported Release and Dist runs and fails without its input; every committed replay verifies at its kept hash; every golden byte-identical (78).
- `test_navigation.py` passes (the bake, play, validation and, with a device, view cases).
- Perf.py's `navigation/Town45/switchTickMs` within 1.5 ms (warning-only), its measured value recorded in ADR 0097.

**How the game will check it**
- **The inn: the front door locked at 10:00, the innkeeper's 10:15 errand takes the back door and arrives late; both locked, the precondition fails and the authored branch runs.** The suite's inn cases: the back-door route and its later arrival; both doors locked, `IsReachable` false and `FindPath` `Complete` false with `Cut` false, the branch taken. The game's clock and branch are the game's.
- **The housekeeper passes the locked workshop door; the stationmaster cannot.** The suite's workshop case (`NavAccess {Keys = {"Workshop"}}` against none) and "NavigationAgents: an Engine agent stops at a closed passage and passes it with its NavAccess key".
- **A replay of a morning with three doors locked and unlocked verifies in Debug, Release and Dist.** `NavigationPassages.replay` in the determinism and export suites.
- **The cost of switching a passage in a town of about 45 buildings, measured.** `navigation/Town45/switchTickMs`.
