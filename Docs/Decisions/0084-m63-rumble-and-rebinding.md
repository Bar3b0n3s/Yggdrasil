# 0084 — M63 Rumble and rebinding

- **Status:** accepted, the milestone's plan and record, in phase 11 of the Skerries program (`Docs/Decisions/0060-skerries-engine-program.md`).
  - **The record.** M63's builder amends this record on `milestone/m63` as each wave lands, in "The W63.1 record" to "The W63.3 record", making decision 3 exact where it leaves a choice to the milestone. The lead's reviews and the landing follow.
  - Lead-owned.
- **Date:** 2026-12-07.
- **Decided by:**
  - the product owner: the program, M63's design default and its gate (ADR 0060 decisions 2, 4 and 7), XInput rumble only (the owner's answer 6) and the research's recommendations (the owner's answer 8: `vehicles.md` questions 5, 6 and 7);
  - the lead: the waves, the design defaults below, the research's open choices (decision 4) and the ledger needs; recorded by the lead.
- **Base:** main `e0d7bde1`, engine 0.11.0 (`Engine/Source/Engine/Core/BuildId.h:43`), phase 10's gated tree with phase 11's setup (`Docs/Decisions/0079-phase-11-setup-follow-ups.md`) landed. Every value this record calls today's was read at `e0d7bde1`. Of the setup, M63 meets only `PlaySession.cpp`'s `GetPerformanceStats` (`:631-661`, the heap and voices of its item 4), beside which its host members go; it changes none of the setup's code. `Docs/Backlog.md`'s lines are cited at phase 11's documents commit, which split §1's phase 11 row into five and added two §2 rows: four lines past those at `e0d7bde1` from its line 60 on, five from 106 on and six from 200 on.
- **Authority:**
  - Roadmap "Rules for every milestone"; ADR 0023; ADR 0028 decisions 10, 11 and 17; ADR 0051;
  - ADR 0060 decisions 1, 2, 4 to 9 and the owner's answers 6 and 8;
  - ADR 0012 decisions 2 to 5 and 11 (M7's frozen `PlaySession.h`, `PlayInput.h` and `EditorPlayController.h`, so every change below to them is a reviewed one); ADR 0043 decisions 3, 6, 8 and 12 (M28: `Display.json`, signals, the save store, fuzzed user data); ADR 0049 decisions 5 to 7 (M34: triggers as buttons, bindings checked when set); ADR 0033 decision 12 (W-CLOCK's frame preview); ADR 0050 decisions 1 to 3 (the world pause);
  - Architecture §4.3, §11.5, §13.6, §14.3, §15.5 and §16.
- **Brief:** Skerries' S15 (`Projects/Skerries/Design/EngineTasks/S15-RumbleAndRebinding.md`), Expected items 1 (rumble) and 2 (rebinding); it has no section added since its 0.7.0 reading.
- **Research:** `bin/Reviews/P8/research/vehicles.md`, its S15 section (`:484-640`) and the group's questions 5 to 7 (`:685-690`), re-verified at `e0d7bde1`. Where it and this record differ, this record is the rule (decision 4).

## Context

- **The brief.** The buggy's landings, the engine at full revs, the boat's slams and the geysers are felt through the pad; the options menu has a controls tab. Expected: a pad's low- and high-frequency motors for a duration from scripts, presentation only, a no-op where there is no backend; read an action's bindings, replace them at run time, listen for the next key or button, report a binding another action uses, keep the player's bindings in the user data folder for the next launch, and keep replays valid.
- **What the engine has today** (each checked at `e0d7bde1`):
  - **Actions.** `InputBinding` names one control (`Platform/Input/InputActionMap.h:23-38`); `InputActionDefinition {Name, Type, Bindings, Positive, Negative, Gamepad, Invert}` (`:48-57`); `InputActionMap` is a value type built once by `Create`, indexed in byte-wise name order (`:76-125`, `:90`). Nothing changes one action's bindings, lists the actions using a control or names a pressed control.
  - **Session input.** `PlayInput` (`Session/PlayInput.h`, frozen by M7, `:26-27`) owns the devices, the map (`GetActions`, `:209`), the injected action states parallel to its indexes (`PlayInput.cpp:268-274`) and the tick queue. `Create(InputSettings)` (`:137`) runs once in `PlaySession::Prepare` (`PlaySession.cpp:1922-1924`, `:1940`), so a session keeps one map through every `Scene.Load`.
  - **Scripts.** `Input` has 21 functions (`Scripting/Bindings/Input.cpp:164-208`; `Resources/Scripting/Engine.d.luau:2582`): keys, mouse, actions, gamepads, the cursor, text and signals. Nothing reads or writes a binding, lists the actions or vibrates a pad. Frame-paced reads raise in fixed-step gameplay (`Bindings/Application.cpp:73-79`, `Particles.cpp:72`), `Input.PostSignal` likewise (`Input.cpp:111-127`); test drivers and evaluations pass (`Scripting/Private/ScriptCall.h:18-24`).
  - **Gamepads.** `Window::Impl::PollGamepads` reads GLFW joysticks 1 to 4 through `glfwGetGamepadState` into `GamepadEvent`s (`Platform/Window.cpp:176-226`; `Window.h:56-59`); `OnFocus` tracks focus (`:283-288`). GLFW 3.5.1 has no rumble API (nothing in `Vendor/GLFW/include`). On Windows it loads `xinput1_4.dll` (or an older one) at run time and resolves only `XInputGetCapabilities` and `XInputGetState` (`Vendor/GLFW/src/win32_init.c:114-130`; `win32_platform.h:219-223`); it gives a new XInput pad, in ascending user index, the first free joystick slot (`win32_joystick.c:496-536`; `input.c:500-516`) and a GUID `78696e707574<subtype>…` without its user index (`win32_joystick.c:526-527`), and closes it when `XInputGetState` reports it gone (`:703-708`). The engine links no XInput library: Engine's Windows system libraries are `dbghelp`, `ws2_32`, `bcrypt`, `shell32` and `ole32` (`Dependencies.lua:187-191`), GLFW's `gdi32`, `user32` and `shell32` (`:398-401`).
  - **Live and fixed-view sessions.** The session itself decides where a host call does nothing: `PostSignal` (`PlaySession.cpp:662-673`), the display calls (`:675-702`) and `SaveData.Commit` (`:716-721`) treat a test run, lockstep and a recording as fixed-view; `IPlaySessionHost`'s defaulted members serve the rest (`PlaySession.h:205-237`, M28's `:222-236`).
  - **User data (M28).** `user://Display.json` (`App/DisplaySettingsFile.h`) is read only by a live windowed Runtime run (`:57-63`; `--feature-test` and `--replay` are fixed-view, `Runtime/Source/Runtime/RuntimeApp.cpp:1670-1671`), written after an applied request (`:1612-1617`) and fuzzed ("DisplaySettings: 1,000 seeded mutations of Display.json never crash", `Tests/Source/Engine/App/DisplaySettingsFileTests.cpp:194`). The save store is read in `RuntimeApp::State::PrepareSession` for a live session only (`:589-602`), whose fixed view covers suites, replays, recordings and lockstep (`:587`, `:692-697`); a headless run never writes it (`:330-335`). The windowed process case "RuntimeApp: a windowed run restores Display.json, …" (`Tests/Source/Runtime/RuntimeAppTests.cpp:582`) drives such a run through `--automation --paused` and `script.eval`.
  - **The editor.** Real input reaches a session only while the Game view has captured it (Architecture §4.3, `Docs/Architecture.md:339`; `EditorHostViewports::SetGameInputFocused`, `Editor/Source/Editor/Private/EditorHostViewports.cpp:728-754`; `EditorPlayController::OnInputEvent`, `Editor/Source/EditorCore/Play/EditorPlayController.cpp:898-922`). The play host (`:179`) takes injected services through setters (`SetFrameStatisticsSource`, `EditorPlayController.h:104`, wired in `Editor/Source/Editor/EditorApp.cpp:557`).
  - **Validation.** `INPUT_UNKNOWN_ACTION` reports an `Input` call whose method contains `Action` or is `GetAxis` and whose first argument is a literal naming no action (`Editor/Source/EditorCore/Scripting/ScriptTypeChecker.cpp:101-107`).
  - **Counts.** 54 fuzz targets of the hardening bound's 56 (`Tests/Data/Fuzz/Targets.json`; `Tests/Automation/test_hardening.py:343-346`); 129 methods, 87 MCP tools; 22 namespaces; FeatureTest's 141 scaffolds (the highest IdSeed 5503, none from 5504 on), 140 suites, 39 replays, 135 scenes, and its actions `Attack`, `Fire`, `Jump`, `MoveX`, `MoveY` (`Projects/FeatureTest/FeatureTest.eproj`, `Input`).
  - **The Backlog.** §6 `:317` (only triggers are buttons among the gamepad axes) and `:318` (the `Ui` lists are checked only at play); §3 `:233` names `Input.json` (M63) among the readers waiting for the long fuzz; §1's M63 row is M63's (phase 11's documents commit split phase 11's row into one per milestone).
- **Corrections to the brief** (to the Skerries session through the product owner at the phase's end):
  - **Replays hold device events as well as actions** (ADR 0060 decision 9). They stay valid because a player's bindings never reach a test run, replay, recording or lockstep session; a rebinding the game itself makes in the fixed step replays like any gameplay.
  - **Only Xbox-compatible (XInput) pads rumble, on Windows** (the owner's answer 6). PlayStation and Switch pads, Linux and macOS report unsupported.
  - **"A no-op in test sessions"** means no motor turns: the request is still kept and read back (`Input.GetGamepadRumble`) in every session. Editor play rumbles while the Game view holds input.
  - **The fixed step writes rumble and never reads a request back.** `GetGamepadRumble` is read in `OnUpdate`, `OnLateUpdate` and tests; `IsGamepadRumbleSupported` reads in either phase and is false in every fixed-view session.
  - **A rebinding is made in the fixed step** (`OnFixedUpdate`, a task, a UI event): a frame-phase call raises. It applies at once, and the press that chose the control is not also a press of its action.
  - **"Press a key" rows** read `Input.GetPressedControl` from the tick after the one that opened them, else they capture the click or submit that opened them. The `Ui` navigation bindings (`Ui.Submit` and the rest) are neither rebound nor reported as conflicts.
  - **Bindings persist in the Runtime only.** `Input.SaveBindings` writes `user://Input.json` in a live windowed Runtime; editor play keeps a rebinding for its session (`SaveBindings` returns false there); a test run returns true and writes nothing.

## Decisions

### 1. Scope

S15 whole, as one milestone M63 in phase 11: "any" (ADR 0060 decision 2): **second** in phase 11's fixed train order (M62, M63, M60, M59, M61; ADR 0060's phase 11 ledger): its `PlaySession.{h,cpp}` hunks after M62's, and its eight `IScriptHost`, three `IPlaySessionHost` and two specification members and its `EditorPlayController`, `EditorApp` and `RuntimeApp` hooks before M60's, which append after them; its fuzz target is the 55th. It delivers:
- rebinding: one action's bindings replaced at run time, its project bindings restored, the actions using a control, the first control pressed, the action list;
- the player's bindings in `user://Input.json` (fuzzed), applied to the live session of a windowed Runtime and saved there;
- rumble: two motor speeds for a duration per pad, XInput on Windows, counted in ticks, read back in every session, driven only in live play;
- 12 `Input` functions, one script enum, three aliases; FeatureTest coverage in every mode, a replay and a Python case.

**Out** (`Docs/Backlog.md` §2 at landing):
- rumble on pads other than Xbox-compatible ones, and on Linux and macOS (ADR 0060 decision 1; SDL3 would be a new library, decision 5);
- the trigger motors of Xbox One pads, and rumble curves (a request is two constant speeds for a duration);
- rebinding the `Ui` navigation bindings, and reporting a conflict with them (ADR 0060 decision 1);
- per-player bindings (a binding set per pad for local multiplayer): bindings read every connected pad;
- a player's bindings kept across editor plays;
- capturing mouse motion, scrolling or a key with modifiers as a binding;
- an automation method for bindings or rumble (`script.eval` reads both in play).

**Accepted at landing** (§6):
- The XInput slot map is exact for one pad and for pads connected one at a time; another hot-plug order may rumble another pad (a pad-only behaviour no CI machine checks; the lead's decision).
- A request counts session ticks: a time scale of 0 holds it until a world pause, a session pause or `StopGamepadRumble` ends it.
- `GetPressedControl` reports a stick while it is held past 0.5, not on an edge.
- Editor play keeps a rebinding for its session only.
- A crash or a killed process may leave a pad's motors running: the focus, pause, end and window paths stop them, but nothing runs after the process dies (a pad-only behaviour no CI machine checks; the lead's decision).

### 2. Structure: one milestone, three waves

| Phase | # | Name | Brief | Lands | Gate | Size (builder-sessions) |
|---|---|---|---|---|---|---|
| 11 | M63 | Rumble and rebinding | S15 | "any" (ADR 0060 decision 2): **second** in phase 11's fixed train order (M62, M63, M60, M59, M61; ADR 0060's phase 11 ledger): its `PlaySession.{h,cpp}` hunks after M62's, and its eight `IScriptHost`, three `IPlaySessionHost` and two specification members and its `EditorPlayController`, `EditorApp` and `RuntimeApp` hooks before M60's, which append after them; its fuzz target is the 55th. No adaptation at its merge beyond keeping M62's hunks and the shared lists' appends | phase 11's batch gate, `CI.py --require-clang-cl` | ~6 (W63.1 ~2.5, W63.2 ~2, W63.3 ~1.5) |

One builder, on `milestone/m63` in `D:/Engine/.claude/worktrees/m63`, works the waves in order. No contract (ADR 0060 decision 7). Nothing renders: only W63.3's filtered feature and determinism runs take the GPU lock.
- **W63.1, rebinding (~2.5):** decisions 3A to 3E and the rebinding half of 3H and 3I: the map, `PlayInput`, the session, the eight functions, `Input.json`'s reader and writer with its fuzz target, the Runtime's read and save, the checker's rule; unit, process and fuzz cases. Its first checkpoint fixes the `IScriptHost` and `IPlaySessionHost` members of both halves, M42's way, so W63.2 adds no interface.
- **W63.2, rumble (~2):** decisions 3F, 3G and the rumble half of 3H and 3J: the Platform unit and its two backends, the Window, the session's requests and forwarding, the Runtime's and the editor's hosts, the four functions; unit cases.
- **W63.3, coverage and documents (~1.5):** FeatureTest's suite and replay (3K), the Python cases (3L), Architecture, the Backlog, the skills and the generated references (3M).

### 3. Design defaults: M63 Rumble and rebinding

**What M63 adds:** 12 `Input` functions, the script enum `InputDevice` and three aliases; eight `IScriptHost` members, three `IPlaySessionHost` members, two specification members; reviewed members of `InputActionMap` and of M7's frozen `PlayInput`; `App/InputBindingsFile` and its fuzz target; the `GamepadRumble` Platform unit with a Windows and a Posix backend; two `Window` members; one FeatureTest suite, replay and scene.

**What it does not add:** a component, field or registry enum, a validation code, a settings section, a namespace or proxy, an automation method or MCP tool, a `PlaySessionPhase`, a stats field or row, a pass, pipeline or program, a shader struct, a state-hash block, a scene, project or replay format version, a golden, a perf metric, a module, a link library or a vendored library.

**A. Bindings** (`Platform/Input/InputActionMap.{h,cpp}`; not frozen):
- `InputActionMap::WithBindings(const InputActionDefinition& definition) const -> Result<InputActionMap>`: a copy whose action `definition.Name` takes `definition`'s `Bindings`, `Positive`, `Negative`, `Gamepad` and `Invert`. Errors: NotFound (`INPUT_UNKNOWN_ACTION: no action '<Name>'`, as `PlaySession::State::GetAction`, `PlaySession.cpp:895-904`) for a name it lacks; Validation for another `Type` ("an action keeps the project's type") and for what `Create` refuses, its issues at `/<Name>/<Field>[/<i>]`; Validation for more than `MaxActionBindings` (32) names in a list. `MaxActionBindings` is new (`Platform/Input/InputActionMap.h`; no list of an action has a cap today: `Create` caps none, and only the `Ui` lists have `MaxUiBindings`, `Project/ProjectSettings.cpp:244`). It applies to `SetBindings` requests and `Input.json` only (decision 3D); `Create` stays uncapped, so a project's own action keeps a longer list, which `ResetBindings` restores whole. Capping `Create` too is rejected: it would refuse existing projects (the lead's decision). A stored binding takes its canonical name (`InputBinding::ToString`). Every other action, the indexes and the order are unchanged, so `PlayInput`'s parallel injected states stay valid.
- `InputActionMap::FindActionsUsing(const InputBinding& control) const -> std::vector<uint32_t>`: the actions, in index order (byte-wise names), whose `Bindings`, `Positive`, `Negative` or `Gamepad` resolve to `control` (a trigger in a button list and as an Axis action's `Gamepad` is one control).
- `enum class InputDevice : uint8_t {Key, Mouse, Gamepad}` and `FindPressedControl(const InputState&, InputPhase, std::optional<InputDevice>) -> std::optional<InputBinding>`: the first control pressed in the phase's view, in this order: keys in `Key` order, mouse buttons in `MouseButton` order, gamepad buttons in `GamepadButton` order (pressed on any connected gamepad), the triggers' press edges (M34), then a stick axis in `GamepadAxis` order at 0.5 or more in magnitude on a connected gamepad (a stick has no edge, so it is reported while held). Pure, so deterministic in the step view.

**B. Session input** (`Session/PlayInput.{h,cpp}`, M7's frozen header, reviewed appends):
- `SetActionBindings(const InputActionDefinition&) -> Status` (`WithBindings`' errors, nothing changed on one), `ResetActionBindings(std::optional<std::string_view> action) -> Status` (one action, or every one, to the project's definition), `GetProjectActions() const -> const InputActionMap&`, `GetChangedActions() const -> std::vector<InputActionDefinition>` (the actions whose definition differs from the project's, in name order).
- **Timing.** A rebinding applies at once to both views; the rebound action reports no press or release edge from its bindings until the next latch of each view (`ApplyTick`'s step latch, `LatchFrame`), so the press that chose a control is not also a press of its action. `IsActionDown` and `GetActionAxis` follow the new bindings at once; injected action states and their edges are untouched. The class comment states it.

**C. The session** (`Session/PlaySession.{h,cpp}`, M7's frozen header, reviewed appends):
- `PlaySessionSpecification` appends, after `SaveDataLoadError` (`PlaySession.h:329`): `InputBindings` (`std::vector<InputActionDefinition>`, the player's) and `InputBindingsLoadError` (`std::optional<std::string>`, the host's read problem). `Prepare` applies each after `PlayInput::Create` (`PlaySession.cpp:1922-1940`), in name order; one naming no action, of another type or refused by `WithBindings` is dropped with one Warn line naming its action and reason, and the reasons join the host's problem in the load error.
- `State` implements decision 3H's `IScriptHost` members. Rebinding works in every session (a suite's or replay's gameplay rebinds as a live game's does). `SaveInputBindings` writes nothing and succeeds in a fixed-view session (`TestMode || Lockstep || recording`, `CommitSaveData`'s rule, `:716-721`) and without a host; otherwise it hands `GetChangedActions()` to the host.
- `IPlaySessionHost` appends, after `RequestDisplaySettings` (`PlaySession.h:233-236`), each defaulted: `SaveInputBindings(std::span<const InputActionDefinition>) -> Status` (Unsupported), `SetGamepadRumble(uint32_t gamepad, float low, float high) -> Status` (Unsupported), `IsGamepadRumbleSupported(uint32_t gamepad) const -> bool` (false). M63 lands before M60, whose `CapturePhoto` appends after these three, and M60's `Photos` specification member after `SubSceneDocuments` (`:352`) (the ledger's train order; cross-check finding 10). Each of M63's hunks in `PlaySession.{h,cpp}` lands after M62's, the file's owner this phase, and is disjoint from them.

**D. The player's file** (`App/InputBindingsFile.{h,cpp}`, new, beside `DisplaySettingsFile`):
- `user://Input.json`: `{"Format": "InputBindings", "Version": 1, "Actions": {"<Name>": {"Type": "Button", "Bindings": [...]} | {"Type": "Axis", "Positive": [...], "Negative": [...], "Gamepad": "...", "Invert": <bool>}}}`: the changed actions only, keys sorted, tab-indented with a final line feed; unknown members ignored. Engine-written user data, as `Display.json`.
- `ParseInputBindingsFile(text) -> Result<std::vector<InputActionDefinition>>` checks the shape only: the format, the version (a newer one UnsupportedVersion), each member's type, at most `MaxActionBindings` (32) names in a list, a name at most 64 bytes, the text at most 64 KiB, each problem located; binding names are checked where they apply (decision 3C), so one stale action never drops the others. `SerializeInputBindingsFile`, `WriteInputBindingsFile(VirtualFileSystem&, …)` (atomic, `user://`, as `WriteDisplaySettingsFile`) and `ReadInputBindingsFile(VirtualFileSystem&) -> InputBindingsFileLoad {Actions, Problem}` (no file: none and no problem).
- Fuzz target `InputBindingsFile`, "InputBindingsFile: 1,000 seeded mutations of Input.json never crash" (`Test::FuzzSuite`), in `Targets.json`'s alphabetical place after `HeightfieldData`, and in `FuzzTests.cpp`'s sorted list of required readers: the 55th target of the hardening bound's 56, the phase's only new one.

**E. The Runtime and the editor:**
- `RuntimeApp::State::PrepareSession` reads `user://Input.json` into the specification only for a live session of a windowed run, the save store's branch (`RuntimeApp.cpp:589-602`) and `Display.json`'s window rule: `--feature-test`, `--replay`, recordings, lockstep sessions and headless runs never read it, so FeatureTest, the determinism suite and every replay play the project's bindings.
- `State::SaveInputBindings` writes the file through the context's VFS; a headless run refuses ("a headless run never writes the player's bindings").
- The editor never reads or writes the file; its play host keeps the default, so `Input.SaveBindings` returns false with the reason in editor play.

**F. Rumble in Platform** (`Platform/GamepadRumble.{h,cpp}` new; `Platform/Windows/GamepadRumbleWindows.cpp`, `Platform/Posix/GamepadRumblePosix.cpp` new; `Platform/Window.{h,cpp}`):
- **The Windows backend** loads `xinput1_4.dll` once with `LoadLibraryExW(…, LOAD_LIBRARY_SEARCH_SYSTEM32)`, resolves `XInputSetState` and `XInputGetCapabilities` (`<Xinput.h>` for the types only), and sets a user index's `XINPUT_VIBRATION` (each motor's speed the value times 65,535, rounded); a missing library is Unsupported. No link change; GLFW's own load, which never sets state, is untouched. **The Posix backend** reports Unsupported naming the platform (ADR 0028 decision 10), as `SharedLibrary::CheckSupported` does.
- **The slot map** (pure, `AssignRumbleDevice`): when a poll sees a gamepad connect whose joystick GUID (`glfwGetJoystickGUID`) starts `78696e707574`, it takes the lowest connected XInput user index that no other gamepad holds, which reproduces GLFW's allocation; a disconnect frees it.
- **`Window`** appends `SetGamepadRumble(uint32_t gamepad, float low, float high) -> Status` (InvalidArgument for an index of 4 or more or a value outside [0, 1] or not finite; Unsupported on the null platform, on Linux and macOS and for a gamepad without an XInput device) and `IsGamepadRumbleSupported(uint32_t gamepad) const -> bool`. It drives a pad only while it has focus, and stops every pad it drove when it loses focus and when it is destroyed. The class comment's "Gamepads" paragraph states it.

**G. Rumble in the session** (`Session/PlaySession.{h,cpp}`; presentation, outside the state hash, never read by the simulation):
- **Requests.** One per pad (0 to 3): `ScriptGamepadRumble {Low, High, Ticks}`; a request replaces the pad's; a stop ends one or all.
- **Countdown.** In the frame phase's AudioUpdate phase (Play only; beside `UpdateAudio`, `PlaySession.cpp:1580-1584`, whether or not the session has an audio engine; no new `PlaySessionPhase`), each running request loses the ticks run since the previous frame and ends at 0, so a request made in a fixed step counts that step. `PlaySession.h:145-146`'s comment names it.
- **Ends.** When a world pause takes effect (`ApplyWorldPauseRequest`, `:1513-1523`) every running request ends; a request made while the world is paused runs (a pause menu's own feedback). A session pause outside lockstep (`SetPaused`, `:2600-2604`; `ApplyAudioRunState`'s `Paused && !Lockstep`) ends every request. Requests outlive `Scene.Load` and `Scene.Reload`, as the session's music does.
- **Forwarding.** A live session (no test mode, lockstep or recording, with a host) sends the host each running pad's speeds in every frame's rumble update, and zeros once for a pad it drove when its request ends, when the session stops being live or pauses, and at its end (`~PlaySession`, `:1869`). A fixed-view session never calls the host. `IsGamepadRumbleSupported` is false in a fixed-view session and without a host, else the host's.
- **Hosts.** The Runtime's passes both calls to its window. The editor's (`EditorPlayController`) passes them to a `GamepadRumbleOutput {Drive, IsSupported}` set with `SetGamepadRumbleOutput` (as `SetFrameStatisticsSource`), which `EditorApp` wires to its window; it drives only while the Game view holds input (`EditorHostViewports::SetGameInputFocused` tells the controller, `SetGameInputCaptured`), a release stops the pads it drove, and `IsSupported` answers whatever the capture. Without an output (an editor context without a window) it keeps the defaults. Editor rumble and its hook on M7's frozen `EditorPlayController.h` are kept (the lead's decision); M60's `SetPhotoCapture` and its wiring follow M63's setters and wiring at M60's merge.

**H. Scripts** (`Scripting/Bindings/Input.cpp`, appended to `RegisterInput`, `:154-208`; every description written for gate 7):
- **Enum** `InputDevice` (`"Key"`, `"Mouse"`, `"Gamepad"`), registered beside `CursorMode` (`:160`). **Aliases** (`api.RegisterAlias`, as `DisplaySettings`, `Bindings/Application.cpp:289-293`): `InputBindings = {Type: InputActionType, Bindings: {string}, Positive: {string}, Negative: {string}, Gamepad: string, Invert: boolean}`; `InputBindingsRequest`, the same members but `Type`, each optional (one left out keeps its value); `GamepadRumble = {Low: number, High: number, Remaining: number}`.
- **Rebinding** (8):
  - `GetActions() -> {string}`: the project's action names, byte-wise sorted. Read.
  - `GetBindings(name: string) -> InputBindings`: the bindings in force. Read. An unknown name raises `INPUT_UNKNOWN_ACTION`, as every action function.
  - `SetBindings(name: string, bindings: InputBindingsRequest) -> ()`: decision 3B; raises, changing nothing, for what `WithBindings` refuses. Mutates (`PrepareHostMutation`). Fixed-step gameplay only: from `OnUpdate` or `OnLateUpdate` it raises ("a rebinding changes what the fixed step reads; make it in OnFixedUpdate, a task or a UI event"), as `PostSignal` raises the other way.
  - `ResetBindings(name: string?) -> ()`: one action, or every one, back to the project's; `SetBindings`' rules.
  - `FindBindingConflicts(binding: string, except: string?) -> {string}`: the actions other than `except` whose bindings use the control, byte-wise sorted; raises for a binding that does not parse or an unknown `except`. Read.
  - `GetPressedControl(device: InputDevice?) -> string?`: `FindPressedControl` of this phase's view, its canonical name. Read.
  - `SaveBindings() -> (boolean, string?)`: decisions 3C and 3E. Mutating metadata, no `PrepareHostMutation`, as `SaveData.Commit` (`Bindings/SaveData.cpp:87-95`).
  - `GetBindingsLoadError() -> string?`: why the player's file or an action in it was not applied at the session's start; nil otherwise and in every fixed-view session. Read.
- **Rumble** (4):
  - `SetGamepadRumble(index: number, low: number, high: number, duration: number) -> ()`: the low-frequency (left) and high-frequency (right) motors in [0, 1] for `duration` seconds in (0, 10], rounded to the nearest tick and at least one; any pad index 0 to 3, connected or not; raises for a value out of range or not finite. Either phase; returns nothing, so no gameplay branches on hardware. Mutates (`PrepareHostMutation`, as the `Audio` functions).
  - `StopGamepadRumble(index: number?) -> ()`: one pad's request, or every pad's.
  - `GetGamepadRumble(index: number) -> GamepadRumble?`: the running request (`Remaining` in seconds, its ticks at the fixed rate); nil without one. Frame-paced presentation: fixed-step gameplay raises, as `Application.GetStats`; test cases and evaluations read it in any phase.
  - `IsGamepadRumbleSupported(index: number) -> boolean`: whether a request on that pad reaches a motor now (decision 3G). Either phase: false in every fixed-view session, so a fixed-step branch on it replays.
- **`IScriptHost`** appends, after `RequestSubScene` (`Scripting/ScriptHost.h:265-268`), each defaulted (null, Unsupported or false, so `EditScriptHost` and `ScriptTestFixture` need no change): `GetInputActions() const -> const InputActionMap*`, `SetInputActionBindings(const InputActionDefinition&) -> Status`, `ResetInputActionBindings(std::optional<std::string_view>) -> Status`, `SaveInputBindings() -> Status`, `GetInputBindingsLoadError() const -> Result<std::optional<std::string>>`, `SetGamepadRumble(uint32_t, const ScriptGamepadRumble&) -> Status` (0 ticks stops), `GetGamepadRumble(uint32_t) const -> std::optional<ScriptGamepadRumble>`, `IsGamepadRumbleSupported(uint32_t) const -> bool`. `ScriptGamepadRumble` goes beside `ScriptActionState` (`:86-92`). M60's four photo members (`RequestPhoto`, `GetPhotoState`, `DeletePhoto`, `ListPhotos`) append after these eight at its merge, so `ListPhotos` is `IScriptHost`'s last after phase 11 (the ledger's train order; cross-check finding 10).

**I. Validation.** No code. `INPUT_UNKNOWN_ACTION`'s rule (`ScriptTypeChecker.cpp:101-102`) also takes `GetBindings`, `SetBindings` and `ResetBindings` (their first argument names an action); `FindBindingConflicts`' first argument is a binding, so the rule leaves it. The validation-codes page's row names the three.

**J. Automation, the editor and stats.** No method (129 and 87 stay): `script.eval` in play reads `GetBindings` and `GetGamepadRumble` (evaluations pass the phase rules). No editor UI: the Project Settings panel keeps editing the project's actions. No stats field, perf metric or golden.

**K. FeatureTest** (IdSeeds 6001 and 6002 in M63's block 6000-6099, all free, phase 11's ledger's blocks by milestone number; the scaffolds listed after M62's, second in the train order, before `Suites.jsonl` and `Replays.jsonl`; every gate in each mode):
- **`RumbleRebinding.jsonl`** (6001, `Renderer` none) makes `RumbleRebinding.scene` and `Assets/Tests/RumbleRebinding/RumbleRebinding.test.luau`, bound in `Suites.jsonl` (`Isolation` Case, every mode):
  - **the scene:** a `Jumper` behaviour that counts `Jump` presses into a hashed field and requests a short rumble on each; a `Rebinder` that, from a tick, captures `Input.GetPressedControl("Key")` in `OnFixedUpdate` and rebinds `Jump` to it; a probe whose `OnUpdate` calls `SetBindings` and whose `OnFixedUpdate` reads `GetGamepadRumble` when the suite arms it.
  - **the suite:** the actions and the project's bindings with no load error; `SetBindings` read back, the new key driving `Jump` (`Test.InjectKey`) and the old not; `FindBindingConflicts` naming `Fire` for `Key.F`; refusals (an unknown action, an Axis list on `Jump`, a stick in a button list, a malformed name) changing nothing; `ResetBindings` of one and of all; `GetPressedControl` across devices and with each `InputDevice`; `SaveBindings` true without a file; a rumble request read back, counting down over `Test.WaitTicks`, ended by `StopGamepadRumble` and by `Time.PauseWorld`, with `IsGamepadRumbleSupported` false; the armed probe's two script errors.
- **`RumbleRebindingReplay.jsonl`** (6002) records `RumbleRebinding.replay` through `Record.RumbleRebinding` (Editor only): `Space` taps that jump, the capture of `Key.K`, a `Space` tap that does not jump, `K` taps that do. It verifies at one hash in Debug, Release and Dist and fails without its input.
- **Gates:** 2 (the 12 functions; the suite passes each `InputDevice` value), 7 (every description); nothing new for 1, 1b, 3, 4, 5, 6, 8 or 9.

**L. Python.** `Tests/Automation/test_input.py` gains two cases: a lockstep play where `script.eval` rebinds `Jump` to `Key.K` and a `play.step` key tap drives it; and a rumble request read back through `script.eval`, counting down over `play.step`, with `IsGamepadRumbleSupported` false.

**M. Documents:**
- **Architecture:** §4.3 (the Actions bullet's rebinding and the player's bindings; a Rumble bullet), §11.5 (the `Input` row), §13.6 (a player's bindings never reach a recording or replay), §14.3 (`Input.json`, beside `Display.json`), §15.5 (the scene's row), §16 (a "Gamepad rumble" row).
- **The Roadmap's M63 section; `Docs/Backlog.md`** §2 and §6 (decision 1), §3 `:233` (the target counted: phase 11's sentence, written at the documents commit, names `InputBindingsFile` the 55th of 56), §1's M63 row (the landed note).
- **Header comments** of `InputActionMap.h`, `PlayInput.h`, `PlaySession.h` (the host, the specification, AudioUpdate), `ScriptHost.h`, `Window.h`, `GamepadRumble.h` and `InputBindingsFile.h`.
- **The skills:** luau-gameplay's `game-services.md` (a controls tab: the capture flow from the next tick, conflicts, reset, save; `GetBindingsLoadError`) and `characters-and-input.md` ("Rumble": short refreshed requests from the fixed step, `IsGamepadRumbleSupported`; M62's two recipe lines on the same page are text only, M63's section after them), its `SKILL.md` untouched: the ledger allocates no index bytes (about 37 bytes are left as "DocExamples: every skill document has the docs.get frontmatter and fits inline" measures it), so a lander that must name its topic in the index trims at least as many bytes from it first, in the same commit, and runs the DocExamples case; game-building's `game-services.md` (the options menu's controls tab, what the player's file holds; M60's photos after it); game-debugging's `SKILL.md`: one line of at most 300 bytes, second in the train order after M62's (a pad that does not rumble: fixed-view, focus, the Game view's capture, XInput only; a rebinding that did not apply: `GetBindingsLoadError`), the detail in `validation-codes.md` (the rule's three functions) or a page, and the "fits inline" DocExamples case run at its merge.
- **The generated references.**

### 4. The research's questions, decided

The owner took the research's recommendations (ADR 0060, "The owner's answers" 6 and 8):
1. **XInput only** (question 5): Xbox-compatible pads on Windows; SDL3 stays out (§2 row).
2. **Engine-owned `user://Input.json`, applied only in live Runtime runs** (question 6).
3. **The `Ui` navigation bindings stay outside rebinding** (question 7; §2 row, which also leaves out their conflicts).

The choices the research left open, or where this record departs from it:
4. **A rebinding applies at once, with the action's binding edges muted until each view's next latch.** The research left edges as they fall ("takes effect at the next query"), so the key that chose a binding would also press its action in that view.
5. **Phase rules.** `SetBindings` and `ResetBindings` raise in frame-phase gameplay (an addition: a frame-phase rebind would apply at a tick that frame pacing decides, which a recording's replay cannot reproduce; the lead confirmed the refusal, a rebind landing at a tick as ADR 0043 decision 4's phase rules do). `GetGamepadRumble` raises in fixed-step gameplay (the countdown runs in the frame phase).
6. **`SetGamepadRumble` returns nothing** (the research: whether a device was driven), and **`IsGamepadRumbleSupported` is false in every fixed-view session**: no hardware outcome reaches the fixed step.
7. **Session ticks, counted in the frame phase; a world pause taking effect ends the running requests** (the research: the world's ticks, stopping under the world pause), so a pause menu's own feedback rumbles.
8. **`Input.GetGamepadRumble` replaces the research's `Test.GetRumble`:** one reader for tests, evaluations and the frame phase, and no `Test` function.
9. **Additions for the controls tab** (the lead): `GetActions`, and `GetPressedControl`'s device filter (a keyboard row and a pad row).
10. **The file is read in `PrepareSession`, as the save store** (the research: the factory), and by windowed runs only, as `Display.json`: no window needs it, and logging exists there.
11. **No automation method** (the research's optional `input.bindings`): `script.eval` covers the agent's read.
12. **A replay** (an addition): an in-game "press a key" rebinding recorded and verified proves "keep replays valid" for the game's own rebinds.
13. **Editor play rumbles while the Game view holds input** (the research's; kept by the lead, with its hook on `EditorPlayController.h`), through a seam that a unit case drives, since no CI machine has a pad.
14. **`MaxActionBindings` (32) is new and caps only what a player supplies** (`SetBindings` requests and `Input.json`); `Create` and `ResetBindings` keep a project's lists of any length (the lead's decision; no action's list has a cap today).
15. **The two pad-only behaviours are accepted limits** (the lead's decision): motors left running after a crash or a kill, and another hot-plug order rumbling another pad, each a §6 row (decision 1).

### 5. Approvals

None. XInput is a Windows system library, loaded at run time from System32 as GLFW loads it; nothing is downloaded, vendored or linked (ADR 0060 decision 5).

### 6. Determinism, platforms and goldens

- **Determinism.** No committed hash moves: input is outside the state hash (ADR 0049 decision 5), rumble is never read by the simulation, and no fixed-view session takes a player's bindings or drives a motor. A rebinding by gameplay in the fixed step is reproduced by its replay (`RumbleRebinding.replay`, Debug, Release and Dist). `GetBindingsLoadError` and `IsGamepadRumbleSupported` answer alike in a recording and its replay.
- **Formats.** No scene, prefab, project, replay or pak format changes; no `project.upgrade`. One new engine-written user-data format, `InputBindings` 1, fuzzed.
- **Platforms.** Windows only is verified (ADR 0028 decision 10): rumble's Windows backend, the Posix one reporting `Unsupported` naming the platform; the null platform (every headless process) is unsupported. Rebinding is portable code with no platform part.
- **Goldens.** None new; all 70 byte-identical (nothing renders differently).
- **Fuzz.** One reader, one target: the 55th of the hardening bound's 56 (`Tests/Automation/test_hardening.py:345-346`), the phase's only new target; phase 12's ledger raises the bound if M64 or M65 adds more than one reader. Seeds: "Bindings: 10,000 seeded play-session calls reject invalid inputs before physics" (`Tests/Source/Engine/Session/ScriptBindingFuzzTests.cpp:381`) gains families for the 12 functions beside `Input.IsGamepadConnected`'s (`:171`). Its 1,000,000-iteration run waits for phase 12's hardened gate (ADR 0060 decision 7; `Docs/Backlog.md` §3 `:233`, whose phase 11 sentence names it).

### 7. Process

- **One builder** in its own worktree, the three waves in order; one independent review per wave, every confirmed finding fixed, nits included.
- **Frozen headers.** M7's `PlayInput.h` (ADR 0012 decision 4), `PlaySession.h` (decisions 2 to 5) and `EditorPlayController.h` (decision 11) change only as decisions 3B, 3C, 3G and 3H name, as reviewed appends; `IScriptHost` and `IPlaySessionHost` only append defaulted members. In each frozen header M63's sentence comes before M60's, which appends after it at M60's merge.
- **GPU discipline.** W63.1 and W63.2 run CPU work only: the unit cases, the Runtime's windowed child without a renderer and the automation cases with `--renderer none`. W63.3's feature suite filtered to `RumbleRebinding` and the determinism suite take the GPU lock, as every feature run does.
- **Checkpoint commits** run their targeted checks.
- **The landing.** Phase 11's one batch, in the train order the ledger fixes (M62, M63, M60, M59, M61), M63 **second**, with one merge review; the gate is `CI.py --require-clang-cl` (ADR 0060 decision 7). M63's merge adapts only by keeping M62's hunks in `PlaySession.{h,cpp}` (disjoint regions) and appending to the shared lists; its host members, setters, wiring and `PrepareSession` lines land before M60's, which append after them at M60's merge. It runs the input, session, script-binding, `InputBindingsFile`, `GamepadRumble`, `Window`, `EditorPlayController` and `RuntimeApp` cases (the windowed children without a renderer), the `InputBindingsFile` and bindings fuzz cases at Debug scale, `test_input.py`, `Scaffold.py` and `--check`, and the determinism suite (`RumbleRebinding.replay` new). The last lander's duties (`EngineVersionString` 0.12.0, FeatureTest's regeneration, the editor-UI images, the references on the final tree) are M61's. The hardening runs once, at phase 12's last lander.

### 8. Reservation needs

Today's values are read at `e0d7bde1`. "+" counts M63's own, on its branch. ADR 0060's "Phase 11 reservation ledger" is the rule: it gives the merged totals and places M63's entries second in the train order, after M62's and before M60's, M59's and M61's.

| Allocation | Today (`e0d7bde1`) | M63 |
|---|---|---|
| ADR | 0079, phase 11's setup | 0084 |
| Components, categories, registry enums | 85 in 20 (`Tests/Source/Engine/Scene/Components/BuiltinComponentsTests.cpp:57`) | none: 85 in 20 on its branch, **93 in 22 after phase 11** (M62's, M60's, M59's and M61's) |
| Validation codes | 97, the last `TERRAIN_SURFACE_UNUSED` (`EditorCore/Project/ProjectValidator.cpp:301`, `:697`) | none: 97 on its branch, **101 after phase 11** (M62's, M60's, M59's and M61's); `INPUT_UNKNOWN_ACTION`'s checker rule widened (`ScriptTypeChecker.cpp:101-102`) |
| Settings sections | 13 | none (13 after phase 11) |
| Namespaces, proxies | 22; one proxy per script-visible component | none (**23** after phase 11, M60's `Photos`) |
| `Input` functions, script enums, aliases | 21 (`Input.cpp:164-208`); `CursorMode` last of `RegisterInput`'s enums (`:160`) | +12: **33**, on its branch and after phase 11 (no other lander adds one); +`InputDevice`, the phase's only script enum; +3 aliases, `InputBindings`, `InputBindingsRequest`, `GamepadRumble` (**+5 after phase 11**, with M60's two) |
| `Test` functions | 32 (`Tests/Source/Engine/Scripting/Bindings/TestTests.cpp:900`) | no `Test` function (M59's two are its own) |
| `IScriptHost` | ends with `RequestSubScene` (`ScriptHost.h:265-268`) | +8 after it, the first appended; +`ScriptGamepadRumble` after `ScriptActionState` (`:86-92`); **+12 after phase 11, `ListPhotos` last** (M60's four after M63's eight) |
| `IPlaySessionHost`, `PlaySessionSpecification` | end with `RequestDisplaySettings` (`PlaySession.h:233-236`), `SaveDataLoadError` then `SceneAsset` (`:329`, `:334`), `SubSceneDocuments` last (`:352`) | +3 after `RequestDisplaySettings`; +2 after `SaveDataLoadError`; **+4 after phase 11, `CapturePhoto` last** (M60's after M63's three); specification **+3** (M60's `Photos` after `SubSceneDocuments`) |
| `PlaySessionPhase`, state-hash blocks, `PerformanceStats` | 31; as phase 10 left them; 42 | none: no phase of its own (the rumble counts inside AudioUpdate, its comment only); **32 after phase 11** (M62's); no new block; 42 |
| Methods, MCP tools, stats | 129, 87; `stats.get` and `RenderStats` as the setup left them | none (129 and 87 after phase 11) |
| Passes, rows, pipelines, programs; `ViewConstants`, `DrawConstants`, flags, `InstanceRecord`, the forward layout | 40, 53, 99 (`RenderPassDeclarationTests.cpp:380`), 37 (`Resources/Shaders/Shaders.json`); 512, 16, 1 to 32, 208 | none (44, 57, 108, 40 after phase 11, M60's, M59's and M61's) |
| Goldens, perf | 70 (`Tests/Golden/nvidia-62x/`); 21 budgets and 12 parts (`Scripts/Lib/perf.py:92`, `Scripts/Perf.py:258`), 31 metrics (phase 10's ledger) | none (75 goldens, 28 budgets, 38 metrics and 15 parts after phase 11) |
| Fuzz targets | 54 (`Tests/Data/Fuzz/Targets.json`), bound 56 (`Tests/Automation/test_hardening.py:345-346`) | +1, `InputBindingsFile`: 55, on its branch and **after phase 11, 55 of 56** (the phase's only new target) |
| Fixture generators | 12 | none |
| Formats | as phase 10 left them | none changed; new user data `InputBindings` 1 |
| Platform | — | +`Platform/GamepadRumble.{h,cpp}` and its Windows and Posix backends; `Window` +2 members |
| FeatureTest | 141 scaffolds, the highest IdSeed 5503; 140 suites; 39 replays; 135 scenes | +2 scaffolds (`RumbleRebinding.jsonl` 6001, `RumbleRebindingReplay.jsonl` 6002, listed after M62's two); +1 suite and +1 recording suite; +1 replay; +1 scene: 143 scaffolds, 142 suites, 40 replays, 136 scenes on its branch; **152 scaffolds (the highest IdSeed 6002, M63's own, the phase's highest), 148 suites, 42 replays and 145 scenes after phase 11** |
| Test support | `TestGameSpecification` (`Tests/Source/Support/TestGame.h:22-49`) | +`Input` (the test game's actions) |
| Vendored libraries, approvals, `EngineVersionString` | 27; as phase 10 left them; 0.11.0 | none (27 after phase 11; 0.12.0 is M61's, the last lander's) |

**Contended files and M63's regions** (line numbers at `e0d7bde1`; the ledger's "Contended files" is the rule):
- **`Session/PlaySession.{h,cpp}`** (ADR 0060 decision 8's fifth hottest; **M62** owns it this phase and lands first; M63's hunks follow M62's, M60's and M61's follow M63's): in `.h`, AudioUpdate's comment (`:145-146`), `IPlaySessionHost`'s three after `RequestDisplaySettings` (`:233-236`), `InputBindings` and `InputBindingsLoadError` after `SaveDataLoadError` (`:329`); in `.cpp`, `State`'s `IScriptHost` members beside M28's (`:662-721`, after `CommitSaveData`), the bindings in `Prepare` after `PlayInput::Create` (`:1922-1940`), the rumble update beside `UpdateAudio` (`:1580-1584`), `ApplyWorldPauseRequest` (`:1513-1523`), `SetPaused` (`:2600-2604`) and `~PlaySession` (`:1869`). No phase and no hash change; its regions are disjoint from M62's (`NavigationAgents`, the name table, the fixed step's world block). M60's `CapturePhoto`, album member and four overrides append after M63's.
- **`Scripting/ScriptHost.h`** (members), `Session/PlaySession.h`'s `IPlaySessionHost`, `EditorCore/Play/EditorPlayController.{h,cpp}` (M7's frozen header), `Editor/Source/Editor/EditorApp.cpp`, `Runtime/Source/Runtime/RuntimeApp.cpp` (append; **M63 first**, M60 after, cross-check finding 10): `IScriptHost`'s eight after `RequestSubScene` (`ScriptHost.h:265-268`), `ScriptGamepadRumble` after `ScriptActionState` (`:86-92`); `SetGamepadRumbleOutput` and `SetGameInputCaptured` beside `SetFrameStatisticsSource` (`EditorPlayController.h:104`), the play host's members after its save data's (`EditorPlayController.cpp:278-284`); the wiring beside `EditorApp.cpp:557`; `RuntimeApp::State`'s members after `CommitSaveData` (`:328-335`) and `Input.json` in `PrepareSession`'s live branch (`:586-602`). M60's four `IScriptHost` members, `SetPhotoCapture`, play-host members, wiring, `RuntimeApp::State`'s `CapturePhoto` and photo folder follow M63's in each; each frozen header's sentence follows M63's.
- **`Editor/Private/EditorHostViewports.cpp`** (`SetGameInputFocused`, `:728-754`): M63 alone.
- **Shared, append-only:** `ScriptBindingFuzzTests.cpp` (families after `Input.IsGamepadConnected`'s, `:171`, in M62, M63, M60, M59, M61 order); `Tests/Data/Fuzz/Targets.json` and `FuzzTests.cpp` (M63's alone this phase); FeatureTest's `Scaffolds.json` and `Suites.jsonl` (after M62's entries); Architecture (§4.3, §11.5's `Input` row, §13.6, §14.3's `Input.json` before M60's `Photos/`, §15.5, §16's "Gamepad rumble" row), the Roadmap, the Backlog and the skills (luau-gameplay's `characters-and-input.md` after M62's recipe lines and `game-services.md` before M60's photos; game-building's `game-services.md` before M60's; game-debugging's `SKILL.md` line after M62's). The generated references are regenerated, never merged.
- **M63's alone in phase 11:** `Platform/Input/InputActionMap.{h,cpp}`, `Session/PlayInput.{h,cpp}` (frozen), `Platform/Window.{h,cpp}`, `Platform/GamepadRumble.{h,cpp}` and its two backends (new), `App/InputBindingsFile.{h,cpp}` (new), `Scripting/Bindings/Input.cpp`, `EditorCore/Scripting/ScriptTypeChecker.cpp`, `Tests/Source/Support/TestGame.{h,cpp}`, `Tests/Automation/test_input.py`, and their tests.

## Acceptance

The Roadmap's M63 acceptance, each a named test or check:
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

**S15's "How the game will check it":**
- **In a Dist build, rebinding Jump, quitting and relaunching: the new key jumps.** "RuntimeApp: a windowed run applies Input.json, names a stale action and saves a rebinding that the next run applies" (the Release and Debug Runtimes: a rebinding saved, then a second run whose `play.step` key drives `Jump`); the save and apply path is the same code in Dist, whose `RumbleRebinding` suite runs in the export suite. The Dist relaunch itself is the game's.
- **A suite sets and reads a binding back and sees a conflict reported.** The `RumbleRebinding` suite in every mode; "InputBindings: GetActions, GetBindings and SetBindings read and replace an action's bindings, and FindBindingConflicts names the others".
- **A hand check with a pad: the buggy's landing rumbles.** Every rule up to the device is a case: "PlaySession: rumble reaches the host in live play…", "GamepadRumble: a newly connected XInput gamepad takes…", "EditorPlayController: ordinary play reaches the pads…"; the motor itself is the game's hand check (no CI machine has a pad).

## Risks

- **Replays.** A player's bindings reaching a fixed-view session would break replays of play. Only `PrepareSession`'s live branch reads the file, the editor never does, and two `RuntimeApp` cases pin it.
- **Timing of a rebind.** Muted edges must not hide an injected action's edges or survive the next latch; the `PlayInput` case checks both views.
- **No pad in CI.** The XInput call is reached only by hand. The slot map, the forwarding rules and the editor's gate are unit-tested through pure functions and fakes; W63.2's record names the hand check it made, if a pad was at hand (UNVERIFIED otherwise).
- **Several pads.** An unusual hot-plug order may rumble another pad (UNVERIFIED; an accepted limit).
- **Motors left on.** The focus, pause, end and window paths stop them; whether Windows stops XInput vibration when a process dies is UNVERIFIED, so a crash or a kill may leave them running: an accepted §6 row (decision 1, the lead's decision), whatever W63.2's hand check finds.
- **"Press a key" rows** also meet the `Ui` navigation keys: the skill tells the game to read from the next tick and ignore its own submit on the capture tick.
- **The fuzz bound.** M63 takes the 55th of 56 targets, phase 11's only new one (the ledger); phase 12's ledger raises the bound if M64 or M65 adds more than one reader.
- **The skill indexes.** luau-gameplay's `SKILL.md` has about 37 bytes left before `docs.get`'s offload and the ledger allocates none, so the pages take the text (decision 3M); game-debugging's takes one line of at most 300 bytes, checked by the "fits inline" DocExamples case at M63's merge.

## Before milestone completion

- [ ] W63.1 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] W63.2 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] W63.3 committed; [ ] the lead's review pass taken and every finding fixed.
- [ ] The landing: second in phase 11's batch (M62, M63, M60, M59, M61), after M62 and before M60, the merge review's findings fixed, FeatureTest regenerated, every golden byte-identical, `CI.py --require-clang-cl` green, main fast-forwarded and pushed.
- [ ] Architecture, the Roadmap, the skills, the Backlog (§1, §2, §3, §6) and the generated references describe what landed.
- [ ] S15's "How the game will check it" met in the cases and suites above, and reported to the Skerries session through the product owner, with the corrections above.
