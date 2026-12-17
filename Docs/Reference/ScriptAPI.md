# Script API

Generated from ScriptApiRegistry and TypeRegistry.

## Application

Application identity, window state and deferred quit requests.

### Application.GetDisplayModes

`() -> {DisplayMode}`

Returns the video modes of the monitor the game's window is on, sorted by width, height and refresh rate: the resolutions Exclusive mode takes. Empty where display settings do nothing: the editor, headless runs, test runs, replays, recordings and lockstep sessions, and on Linux and macOS.

All modes; Runtime|Test; pure/read.

### Application.GetDisplaySettings

`() -> DisplaySettings`

Returns the display settings in force: the window mode, the window's size in screen units (the video mode's in the full-screen modes; its last size while the window is minimized), the refresh rate of a full-screen mode (0 windowed) and VSync. Where display settings do nothing it returns the session's view as a Windowed window with the project's Window.VSync.

All modes; Runtime|Test; pure/read.

### Application.GetGameVersion

`() -> GameVersion`

Returns the game's version: the project's Export.Version in the editor (Development true, Label ""), what the export stamped in an exported game (its label, Development false), with the engine version and the running binary's build id. A pure read in every phase. It is never in the state hash; Build changes with every commit, so never keep it in hashed state. Show the version through UiText:SetPresentationText (a UiText's Text is hashed). A replay (format 6) pins Version, Label, Development and EngineVersion to its recording's in every playback, never Build, so saving the version is safe: the replay verifies after an Export.Version bump and in every export.

All modes; Runtime|Test; pure/read.

### Application.GetPlatform

`() -> string`

Returns the host platform name.

All modes; Runtime|Test; pure/read.

### Application.GetStats

`() -> PerformanceStats`

Returns the performance readout, in every configuration, Dist included: the frame loop's Fps and CPU frame time in milliseconds; the game view's last rendered frame (RenderAvailable; its GPU time summed over the passes with a GPU sample, GpuAvailable; the lights it shaded, VisibleLights at most MaxShadedLights, the cap it rendered with, DroppedLights beyond it, ShadowedLights the shadowed spot and point lights, CachedPointShadows and CachedSpotShadows those whose shadow maps it reused; its DrawCalls and Triangles; SkinnedMeshes, the meshes with a skin it deformed; and the area the SSR trace covered in the last completed frame that traced, SsrTiles, SsrTracedTiles and SsrTracedPixels; and PlanarReflections, the planar reflections it drew, DroppedPlanarReflections those past the cap of 4 or whose GPU objects, or the view's probe constants, could not be created; SkyUpdates, 1 when it regenerated its Sky's image-based light, else 0; LodCrossFades, the mesh items it drew cross-fading two levels of detail, DistanceCulledMeshes those beyond their RenderDistance's CullDistance; WaterSurfaces, the water surfaces it drew; FoliageInstances, the scatter's instances in its frame, FoliageInstancesVisible those it drew; and TextureViews, the texture views (cameras with a CameraTarget a drawn UiRawImage shows) it rendered, DroppedTextureViews those it could not render, past the cap of 4 or whose renderer or image could not be created (a texture view waiting for its UpdateInterval is in neither)), all 0 without a renderer; and the session's live Particles, its physics Bodies and ActiveBodies (both worlds), its Entities and the script heap in bytes; and the static scenery's counters: TransformsUpdated, the world matrices the last tick recomputed (the subtrees of the transforms written, physics' write-back of awake or parented dynamic bodies and of characters included; 0 for a tick that writes no transform), EntitiesVisited, the entities its per-tick passes visited (body owners, characters, scripted entities, audio sources, animators, emitters and UI trees, never static scenery), StaticCellRebuilds, the static cells its frame phase's extraction rebuilt (an editor view's extraction never counts), StaticItems, the static items of the last extraction's set (these four in every mode), and StaticCellsVisible, the static cells the game view's camera did not cull whole (0 without a renderer); and the sub-scenes' SubScenesLoaded, the SubScene anchors whose island is Loaded, and SubSceneEntities, the entities those islands' placements created (both in every mode); and the process's memory and audio as stats.get reads them, in every host: ProcessHeapBytes, the committed bytes of the heap the C runtime allocates from (stats.get's processHeapCommittedBytes), ProcessHeapAvailable false and the bytes 0 where the platform has no measure (Linux and macOS) or the query fails, and Voices, the audio engine's live voices, playing or paused (stats.get's voices; 0 without an audio engine); and the island streaming's PhysicsCompositions, the physics compositions the session's scene caused since it started, the setup's included (an entity turned off and on within a tick, or a physics field written with its own value, composes none; deterministic), SubScenesPreparing, the SubScene anchors Preparing (deterministic), SubSceneStalls, the activations of the current scene that waited for their preparation (0 when ActivationDelayTicks covers it), SubSceneStallMilliseconds, the longest such wait in milliseconds, and ReleasedAssets, the assets the session released since it started (those only unloaded islands loaded, released between frames: wait for it frame by frame, never by time). Frame-paced, like ParticleEmitter:GetParticleCount: a fixed-step gameplay callback (OnFixedUpdate, a task, a physics, animation or UI event) raises an error; read it in OnUpdate, OnLateUpdate or a test case, and never keep it in hashed state. An edit-scene evaluation, which has no play session, raises.

All modes; Runtime|Test; pure/read.

### Application.GetVersion

`() -> string`

Returns the running engine version; in a replay's playback (format 6) the engine version its recording presented, which GetGameVersion().EngineVersion always equals.

All modes; Runtime|Test; pure/read.

### Application.GetWindowSize

`() -> vector`

Returns the size of the session's view in view coordinates as vector(width, height, 0): the game view's image in ordinary play, the project's Window.Width x Window.Height in lockstep, recording, replay and test sessions.

All modes; Runtime|Test; pure/read.

### Application.IsEditor

`() -> boolean`

True in the editor; false in the standalone Runtime. Gameplay that branches on it splits the editor's and the export's state hashes, which the games suite compares.

All modes; Runtime|Test; pure/read.

### Application.IsFocused

`() -> boolean`

Returns the current native-window focus state. Nondeterministic: it follows the host window in every session, lockstep, recording, replay and test sessions included, so never base gameplay on it.

All modes; Runtime|Test; pure/read.

### Application.IsHeadless

`() -> boolean`

Returns whether the host has no native window.

All modes; Runtime|Test; pure/read.

### Application.Quit

`(exitCode: number?) -> ()`

Requests exit (default 0): stops editor Play, exits Runtime, or records quit and ends the current test suite. Never destroys the executing VM inline.

All modes; Runtime|Test; mutates.

### Application.SetDisplaySettings

`(settings: DisplaySettingsRequest) -> (boolean, string?)`

Requests display settings for the next frame boundary (a member left out keeps its value in force, so a later request in the same frame replaces an earlier one: give every member that should change): Windowed takes Width x Height; Borderless covers the monitor at its current mode; Exclusive switches the monitor to one of GetDisplayModes(). The Runtime keeps the choice in user://Display.json and applies it at the next start, before its window shows. Returns true when the request was accepted, or false and the reason where display settings do nothing (the editor, headless runs, test runs, replays, recordings, lockstep sessions, Linux and macOS), so they never touch the project's Window settings or the state hash. An unknown mode, a Width or Height outside 1 to 16384 or a RefreshRate over 1000 raises an error wherever the call is made, and in the Runtime so does an Exclusive mode the monitor does not list.

All modes; Runtime|Test; mutates.

## Assets

Resolves and loads project or built-in assets through the active asset manager.

### Assets.GetPath

`(asset: AssetRef) -> string`

Returns the readable reference path, or an empty string for an unknown handle.

All modes; Runtime|Test; pure/read.

### Assets.GetType

`(asset: AssetRef) -> string`

Returns the asset type name, or None for an unknown handle.

All modes; Runtime|Test; pure/read.

### Assets.IsValid

`(asset: AssetRef?) -> boolean`

Returns whether the handle is currently registered; nil is false.

All modes; Runtime|Test; pure/read.

### Assets.Load

`(reference: string) -> AssetRef?`

Loads a path or hexadecimal reference; missing references return nil and loading failures raise a located error. The import of an asset that is not cached yet does not count toward the callback budget.

All modes; Runtime|Test; pure/read.

## Audio

Session-scoped mixing, one-shot playback, the session's music and sound through walls.

### Audio.GetAudibility

`(from: Entity | vector, source: Entity?, listener: vector?) -> number`

How audible a sound at from is at the listener, 0 to 1 (subtitles shown, faded or "[muffled voices]"): Audio.GetPropagation's gain times the distance law of source's AudioSource, else from's when it is an entity with one, else the default (Inverse, 1 to 50 m); a non-spatial source is 1. listener replaces the listener as GetPropagation's to does. Deterministic in OnFixedUpdate under GetPropagation's condition; works without an audio engine; raises as GetPropagation does.

All modes; Runtime|Test; pure/read.

### Audio.GetGroupFilter

`(group: AudioGroup) -> AudioFilter`

Read the filter the session's group goes to, as scripts last asked for it (never a ramp's progress, so it reads the same in every run); both cutoffs 0, the default mix, in a play session without audio.

All modes; Runtime|Test; pure/read.

Argument 1: AudioGroup.

### Audio.GetGroupPitch

`(group: AudioGroup) -> number`

Read the pitch the session's group goes to, as scripts last asked for it (never a ramp's progress, so it reads the same in every run); 1, the default mix, in a play session without audio.

All modes; Runtime|Test; pure/read.

Argument 1: AudioGroup.

### Audio.GetGroupSend

`(group: AudioGroup) -> number`

Read the session group's reverb send; the default mix's in a play session without audio.

All modes; Runtime|Test; pure/read.

Argument 1: AudioGroup.

### Audio.GetGroupVolume

`(group: AudioGroup) -> number`

Read the session group gain; 1, the default mix, in a play session without audio.

All modes; Runtime|Test; pure/read.

Argument 1: AudioGroup.

### Audio.GetMusic

`() -> MusicState?`

Returns the session's music as scripts last asked for it with Audio.PlayMusic (its clip, intro, Volume, Loop and Pitch), or nil before the first PlayMusic and after StopMusic. It never reports the voice's progress, so it reads the same in live play, lockstep, test runs and replays, with or without audio. Raises "audio is unavailable" outside a play session.

All modes; Runtime|Test; pure/read.

### Audio.GetPropagation

`(from: Entity | vector, to: vector?) -> AudioPropagation`

How a sound at from (an Entity's simulation position, its own colliders left out, or a point) reaches to (nil: the listener, the primary AudioListener's entity, else the primary camera's, at its simulation position): straight through the physics colliders between, each muffling by its AudioOccluder, its layer's material or the project's Audio.Occlusion.Default, or round through open AudioPortals from AudioRoom to AudioRoom, whichever is louder. It reads the simulation's transforms and the physics world as the last step left it, so called from OnFixedUpdate it is the same in every configuration and frame rate, provided the listener is simulation state too (an AudioListener moved only in the fixed step, or the player's position passed as to). The from entity's and the listener's own colliders never occlude them, but any other entity's does, the one a point lies inside included (a listener camera inside its player's body: keep the AudioListener outside colliders, or pass to). It describes the project's model whether or not voices are occluded (Audio.Occlusion.Enabled). Works without an audio engine; raises for a point that is not finite or out of the physics range, and "audio is unavailable" outside a play session.

All modes; Runtime|Test; pure/read.

### Audio.PlayMusic

`(clip: AssetRef, options: MusicOptions?) -> ()`

Plays clip as the session's music: non-spatial, in the Music group, at music priority (effects never steal it), owned by the play session, so it plays on through Scene.Load and Scene.Reload. With no music playing, clip starts, its level rising from 0 to Volume over FadeSeconds. When clip is the music already playing, its voice is kept, never restarted: its level fades from where it is to Volume (which also ducks it) and Loop is applied, so every scene of a chain calls PlayMusic with its track and the track goes on through each doorway. Another clip crossfades over FadeSeconds: the playing voice fades out and stops while clip fades in, and a clip still fading out is taken back and fades up again. At most 4 music voices play at once (the current one and those still fading out; the oldest fading one stops first). A clip played once (Loop false) stays the session's music until StopMusic or another PlayMusic, and starts again when asked for after it ended. With Intro, a voice that starts plays the intro once, then the clip from the first frame after the intro's last, sample-accurate, Loop looping the clip (an opening and its loop as two files); the intro matters only when a voice starts, and a missing one plays the clip alone. Fades follow the voice's mixed frames: simulation time in lockstep, test runs and replays. Callable in every callback, phase and test case; the engine's own failures (a voice pool full of higher-priority voices) are logged, not raised; a session without audio (a test run's discovery of its suites) records the request and plays nothing. Raises for a nil clip, an unknown option or one out of range, an intro whose sample rate, channel count or sample format differs from the clip's (a sound effect and an imported file never chain), and "audio is unavailable" outside a play session (edit evaluations).

All modes; Runtime|Test; mutates.

### Audio.PlayOneShot

`(clip: AssetRef, position: vector?, volume: number?, group: AudioGroup?, options: OneShotOptions?) -> ()`

Play a non-spatial one-shot when position is nil, otherwise spatial; volume defaults 1 and group Sfx; options sets its pitch, occlusion, filter and reverb send (the bell's last stroke slow and low: {Pitch = 0.5}; a chime heard through the inn's walls: {Occluded = true}). At most 1024 one-shots start per frame; a later call in the frame raises an error. Raises for an unknown option or one out of range. A play session without audio (a test run's discovery of its suites) checks the call and plays nothing.

All modes; Runtime|Test; mutates.

Argument 4: AudioGroup (optional); default Sfx.

### Audio.SetGroupFilter

`(group: AudioGroup, filter: AudioFilterOptions) -> ()`

Filter the session's group, its reverb send included: a low-pass (LowPass, Hz) and a high-pass (HighPass, Hz), each off when nil or 0, reached over filter.Seconds (default 0, at once): the world under water or behind a pause menu (Time.PauseWorld("Finish") with a low-pass on Sfx and Ambience). The mix is the session's: it holds through Scene.Load and Scene.Reload, every session starts with every filter off, and the prior mix is restored when the audio system stops. Raises for an unknown key or a value out of range; a play session without audio checks the call and ignores it.

All modes; Runtime|Test; mutates.

Argument 1: AudioGroup.

### Audio.SetGroupPitch

`(group: AudioGroup, pitch: number, seconds: number?) -> ()`

Set the session group's pitch, a multiplier of every voice of the group (0.01 to 16; a voice plays at its own pitch times its group's, at most 16), reached linearly over seconds (0 to 60; default 0, at once): every group sinking to a quarter over three seconds as the world winds down, beside Time.SetTimeScale, which never moves audio by itself. A pitch never reaches 0: hold the voices that must fall silent with Time.PauseWorld. The mix is the session's, as SetGroupFilter's: it holds through Scene.Load and Scene.Reload, a ramp in progress included, every session starts at 1, and the prior mix is restored when the audio system stops. Ramps follow the mixed frames: simulation time in lockstep, test runs and replays. Raises for a value out of range; a play session without audio checks the call and ignores it.

All modes; Runtime|Test; mutates.

Argument 1: AudioGroup.

### Audio.SetGroupSend

`(group: AudioGroup, level: number) -> ()`

Set how much of the session's group reaches the listener's reverb, 0 to 1 (an AudioSourceEffects' ReverbSend scales its source's share); the default mix sends Sfx and Ambience at 1, Music and Ui at 0. The mix is the session's, as SetGroupFilter's. A play session without audio checks the call and ignores it.

All modes; Runtime|Test; mutates.

Argument 1: AudioGroup.

### Audio.SetGroupVolume

`(group: AudioGroup, volume: number) -> ()`

Set nonnegative session group gain; the prior mix is restored when the audio system stops. A play session without audio checks the call and ignores it.

All modes; Runtime|Test; mutates.

Argument 1: AudioGroup.

### Audio.StopMusic

`(fadeSeconds: number?) -> ()`

Fades the session's music out over fadeSeconds (0 to 60; default 0, at once) and stops it; Audio.GetMusic returns nil from then on. Does nothing without music. Raises for a fade out of range and "audio is unavailable" outside a play session.

All modes; Runtime|Test; mutates.

## Debug

Depth-tested world-space debug primitives with white color and one-extraction duration by default.

### Debug.Break

`() -> ()`

Pauses editor Play; Runtime does nothing; test runs count the call without pausing in every mode.

All modes; Runtime|Test; mutates.

### Debug.DrawArrow

`(from: vector, to: vector, color: Color?, duration: number?) -> ()`

Adds an arrow with a 0.1 metre head.

All modes; Runtime|Test; mutates.

### Debug.DrawBox

`(center: vector, halfExtents: vector, rotation: Quat?, color: Color?, duration: number?) -> ()`

Adds a box with positive half extents and a normalized rotation, identity by default.

All modes; Runtime|Test; mutates.

### Debug.DrawLine

`(a: vector, b: vector, color: Color?, duration: number?) -> ()`

Adds a line segment; duration is nonnegative simulation seconds.

All modes; Runtime|Test; mutates.

### Debug.DrawRay

`(origin: vector, direction: vector, color: Color?, duration: number?) -> ()`

Adds a ray segment whose length is the nonzero direction vector's magnitude.

All modes; Runtime|Test; mutates.

### Debug.DrawSphere

`(center: vector, radius: number, color: Color?, duration: number?) -> ()`

Adds a sphere with positive radius.

All modes; Runtime|Test; mutates.

### Debug.DrawText

`(position: vector, text: string, color: Color?, duration: number?) -> ()`

Adds UTF-8 text of at most 1024 bytes at a world position with the default 16-pixel size.

All modes; Runtime|Test; mutates.

## Field

Persistent behaviour field schemas.

### Field.Array

`(element: FieldDescriptor) -> FieldDescriptor`

Declare an empty array whose element keeps its complete nested field schema.

All modes; LoadTime|Runtime|Test; pure/read.

### Field.Asset

`(type: string) -> FieldDescriptor`

Declare an asset reference restricted to the named AssetType (Scene, Prefab, Mesh, Material, Texture, Environment, AudioClip for imported audio and .sfx sound effects, Script, Font, Replay, SpriteSheet, Tilemap, StringTable, Skeleton, AnimationClip, IrradianceVolume, Lut, Heightfield, NavMesh or Foliage), with a null default; any other name fails the import.

All modes; LoadTime|Runtime|Test; pure/read.

### Field.Bool

`(default: boolean?, options: FieldOptions?) -> FieldDescriptor`

Declare a boolean; the omitted default is false.

All modes; LoadTime|Runtime|Test; pure/read.

### Field.Color

`(default: Color?, options: FieldOptions?) -> FieldDescriptor`

Declare a linear RGBA color; the omitted default is white.

All modes; LoadTime|Runtime|Test; pure/read.

### Field.Entity

`() -> FieldDescriptor`

Declare an Entity reference with a null default.

All modes; LoadTime|Runtime|Test; pure/read.

### Field.Enum

`(values: {string}, default: string?) -> FieldDescriptor`

Declare ordered unique string choices; the omitted default is the first choice.

All modes; LoadTime|Runtime|Test; pure/read.

### Field.Integer

`(default: number?, options: FieldOptions?) -> FieldDescriptor`

Declare an exact signed 32-bit integer; the omitted default is zero.

All modes; LoadTime|Runtime|Test; pure/read.

### Field.Number

`(default: number?, options: FieldOptions?) -> FieldDescriptor`

Declare a finite f32 number; the omitted default is zero.

All modes; LoadTime|Runtime|Test; pure/read.

### Field.Quat

`(default: Quat?, options: FieldOptions?) -> FieldDescriptor`

Declare a finite nonzero quaternion; the omitted default is identity.

All modes; LoadTime|Runtime|Test; pure/read.

### Field.String

`(default: string?, options: FieldOptions?) -> FieldDescriptor`

Declare a string; the omitted default is empty.

All modes; LoadTime|Runtime|Test; pure/read.

### Field.Vector

`(default: vector?, options: FieldOptions?) -> FieldDescriptor`

Declare a native three-component vector; the omitted default is zero.

All modes; LoadTime|Runtime|Test; pure/read.

## Input

Queries the current step or frame latch, including injected input; gamepad indexes are zero-based.

### Input.FindBindingConflicts

`(binding: string, except: string?) -> {string}`

Returns the names of the actions other than except whose bindings in force use the control binding ("Key.F", "Gamepad.LeftTrigger"), sorted byte-wise: the conflicts a controls menu reports before a rebinding. A trigger counts both as a button and as an Axis action's Gamepad. A binding that does not parse or an unknown except raises.

All modes; Runtime|Test; pure/read.

### Input.GetActions

`() -> {string}`

Returns the project's input action names, sorted byte-wise.

All modes; Runtime|Test; pure/read.

### Input.GetAxis

`(name: string) -> number`

Returns a configured action's combined axis value.

All modes; Runtime|Test; pure/read.

### Input.GetBindings

`(name: string) -> InputBindings`

Returns the bindings in force of the action name, the player's rebinding or the project's, by canonical binding name; an unknown name raises INPUT_UNKNOWN_ACTION.

All modes; Runtime|Test; pure/read.

### Input.GetBindingsLoadError

`() -> string?`

Returns why the player's bindings, or an action in them, were not applied when the session started (a file that does not read, an action the game no longer has or of another type, a binding that no longer parses); nil when every one applied, and in test runs, replays, recordings and lockstep sessions.

All modes; Runtime|Test; pure/read.

### Input.GetCursorMode

`() -> CursorMode`

Returns the canonical cursor mode name.

All modes; Runtime|Test; pure/read.

### Input.GetGamepadAxis

`(index: number, axis: GamepadAxis) -> number`

Returns an engine-convention axis, or zero for a disconnected pad.

All modes; Runtime|Test; pure/read.

Argument 2: GamepadAxis.

### Input.GetGamepadRumble

`(index: number) -> GamepadRumble?`

Returns gamepad index's running rumble request, with the seconds it has left, or nil. Frame-paced: OnUpdate, OnLateUpdate, test cases and evaluations read it, and a fixed-step callback raises an error.

All modes; Runtime|Test; pure/read.

### Input.GetMouseDelta

`() -> vector`

Returns accumulated cursor movement in this phase.

All modes; Runtime|Test; pure/read.

### Input.GetMousePosition

`() -> vector`

Returns the cursor position in view coordinates as vector(x, y, 0): the pixels of the session's view, origin top-left (the game view's image in ordinary play, the project's Window.Width x Window.Height in lockstep, recording, replay and test sessions).

All modes; Runtime|Test; pure/read.

### Input.GetPressedControl

`(device: InputDevice?) -> string?`

Returns the binding name of the first control pressed in this phase's view, of device only when given, or nil: keys, then mouse buttons, gamepad buttons and triggers by their press edge, then a stick axis held at 0.5 or more. A "press a key" row reads it in the fixed step from the tick after the one that opened it, so the press that opened it is not captured.

All modes; Runtime|Test; pure/read.

Argument 1: InputDevice (optional).

### Input.GetScrollDelta

`() -> vector`

Returns accumulated scroll, right-positive and up-positive.

All modes; Runtime|Test; pure/read.

### Input.GetText

`() -> string`

Returns the characters typed in the latched view as UTF-8: in the fixed step (OnFixedUpdate, tasks, physics and UI callbacks) the tick's committed characters, in the frame phase (OnUpdate, OnLateUpdate) those of every tick since the previous frame; empty when none were typed.

All modes; Runtime|Test; pure/read.

### Input.IsActionDown

`(name: string) -> boolean`

Returns a configured action's held state; an unknown name raises INPUT_UNKNOWN_ACTION.

All modes; Runtime|Test; pure/read.

### Input.IsActionPressed

`(name: string) -> boolean`

Returns whether a configured action was pressed since the previous latch of the current phase: in OnFixedUpdate since the previous tick, in OnUpdate and OnLateUpdate since the previous frame. A press and release between two ticks reports both edges with IsActionDown false, and a frame that runs several ticks reports the edge on its first tick only; an unknown name raises INPUT_UNKNOWN_ACTION.

All modes; Runtime|Test; pure/read.

### Input.IsActionReleased

`(name: string) -> boolean`

Returns whether a configured action was released since the previous latch of the current phase: in OnFixedUpdate since the previous tick, in OnUpdate and OnLateUpdate since the previous frame. A press and release between two ticks reports both edges with IsActionDown false, and a frame that runs several ticks reports the edge on its first tick only; an unknown name raises INPUT_UNKNOWN_ACTION.

All modes; Runtime|Test; pure/read.

### Input.IsGamepadButtonDown

`(index: number, button: GamepadButton) -> boolean`

Returns a gamepad button's held state.

All modes; Runtime|Test; pure/read.

Argument 2: GamepadButton.

### Input.IsGamepadConnected

`(index: number) -> boolean`

Returns whether gamepad 0 through 3 is connected.

All modes; Runtime|Test; pure/read.

### Input.IsGamepadRumbleSupported

`(index: number) -> boolean`

Returns whether gamepad index can rumble in this session: an Xbox-compatible pad on Windows, in live play; a request reaches its motors while the Runtime's window has focus, and in editor play while the Game view holds input. False in every test run, replay, recording and lockstep session, so a fixed-step branch on it replays alike.

All modes; Runtime|Test; pure/read.

### Input.IsKeyDown

`(key: Key) -> boolean`

Returns the held key state in this phase.

All modes; Runtime|Test; pure/read.

Argument 1: Key.

### Input.IsKeyPressed

`(key: Key) -> boolean`

Returns this phase's press edge; repeated keys do not add an edge.

All modes; Runtime|Test; pure/read.

Argument 1: Key.

### Input.IsKeyReleased

`(key: Key) -> boolean`

Returns this phase's release edge.

All modes; Runtime|Test; pure/read.

Argument 1: Key.

### Input.IsMouseButtonDown

`(button: MouseButton) -> boolean`

Returns the held mouse-button state.

All modes; Runtime|Test; pure/read.

Argument 1: MouseButton.

### Input.IsMouseButtonPressed

`(button: MouseButton) -> boolean`

Returns this phase's mouse-button press edge.

All modes; Runtime|Test; pure/read.

Argument 1: MouseButton.

### Input.IsMouseButtonReleased

`(button: MouseButton) -> boolean`

Returns this phase's mouse-button release edge.

All modes; Runtime|Test; pure/read.

Argument 1: MouseButton.

### Input.PostSignal

`(name: string) -> boolean`

Posts the frame-time signal name (1 to 64 bytes of UTF-8) for the next fixed step, where Input.WasSignalled reads it: a decision taken on frame-paced observations (ending a run whose frame time stays over a budget) recorded as input, so input.record records it and a replay plays it back. Returns whether the session takes live signals: ordinary play and recordings do; replays, test runs and lockstep sessions ignore them (false) and take only played-back signals and those Test.InjectSignal or input.inject injects. A name already posted for the same tick counts once; a tick takes at most 64 distinct signals. A fixed-step gameplay callback raises an error: it decides deterministically and acts directly.

All modes; Runtime|Test; mutates.

### Input.ResetBindings

`(name: string?) -> ()`

Gives the action name, or every action when name is nil, the project's bindings again, at once and with SetBindings' rules: an unknown name raises, and gameplay resets in the fixed step.

All modes; Runtime|Test; mutates.

### Input.SaveBindings

`() -> (boolean, string?)`

Keeps the player's bindings, the actions rebound away from the project's, for the next launch: the windowed Runtime writes them to user://Input.json and applies them when it next starts. Returns true, or false and the reason where nothing is kept (editor play, which keeps a rebinding for its session, and headless runs). Test runs, replays, recordings and lockstep sessions return true and write nothing, and never start with the player's bindings, so replays stay valid.

All modes; Runtime|Test; mutates.

### Input.SetBindings

`(name: string, bindings: InputBindingsRequest) -> ()`

Rebinds the action name at once: the members bindings gives replace those in force, and the action keeps its type. The action reports no press or release from its bindings until the next tick (the frame view: until the next frame without an earlier tick's edges), so the key that chose a binding does not also press the action. An unknown action, an unknown or misplaced binding (a stick axis among keys and buttons, a button as Gamepad), the other type's members or a list of more than 32 names raises and changes nothing. A rebinding changes what the fixed step reads, so gameplay makes it in OnFixedUpdate, a task or a UI event, where a recording replays it, and OnUpdate or OnLateUpdate raises. Input.SaveBindings keeps it for the next launch.

All modes; Runtime|Test; mutates.

### Input.SetCursorMode

`(mode: CursorMode) -> ()`

Changes cursor visibility/capture; refused during read-only evaluation.

All modes; Runtime|Test; mutates.

Argument 1: CursorMode.

### Input.SetGamepadRumble

`(index: number, low: number, high: number, duration: number) -> ()`

Rumbles gamepad index (0 to 3, connected or not): its low-frequency (left) and high-frequency (right) motors at low and high, each 0 to 1, for duration seconds (more than 0, at most 10), counted in the session's ticks (rounded to the nearest, at least one tick after the fixed step it is made in) in the frame phase: a request made in OnFixedUpdate counts that tick, one made between frames the next. A request replaces the pad's; a world pause taking effect, a session pause and the session's end stop it. A request made in the tick that calls Time.PauseWorld is ended when the pause takes effect at the next step, after one frame; a pause menu's feedback is requested once the pause is in force (from OnUpdate, a UI event or a later tick), and runs while the world is paused. Presentation only: the request is kept in every session and read back by Input.GetGamepadRumble, but only live play drives a pad (the Runtime, and editor play while the Game view holds input), only Xbox-compatible pads on Windows, and it returns nothing, so no gameplay branches on the hardware. Refresh short requests from the fixed step (a landing's thump) rather than holding long ones.

All modes; Runtime|Test; mutates.

### Input.StopGamepadRumble

`(index: number?) -> ()`

Ends gamepad index's rumble request, or every pad's when index is nil.

All modes; Runtime|Test; mutates.

### Input.WasSignalled

`(name: string) -> boolean`

Returns whether the signal name was latched: in the fixed step (OnFixedUpdate, tasks, physics and UI callbacks) by this tick, in the frame phase (OnUpdate, OnLateUpdate) by any tick since the previous frame.

All modes; Runtime|Test; pure/read.

## Loc

Localized strings from string tables (.stringtable assets) in the session's locale: a table's locale equal to it, else its language's, else the table's first (fallback) locale; an entry without a string for that locale gives the fallback's. A session starts in the project's Localization.Locale (or play.start's locale, the Runtime's --locale, a suite's Locale, a replay's header), and Loc.SetLocale changes it for the rest of the session.

### Loc.Get

`(table: AssetRef, key: string) -> string`

Returns the string of key in the locale. A key the table lacks, an asset that is not a string table, or a table that fails to load raises a located error naming them (with the closest keys as a hint).

All modes; Runtime|Test; pure/read.

### Loc.GetKeys

`(table: AssetRef) -> {string}`

Returns every key of the string table, sorted by their bytes (not the file's order). An asset that is not a string table, or a table that fails to load, raises a located error naming it, as in Get.

All modes; Runtime|Test; pure/read.

### Loc.GetLocale

`() -> string`

Returns the session's locale that lookups use: the one it started in, or the last Loc.SetLocale's; empty reads every table's fallback locale.

All modes; Runtime|Test; pure/read.

### Loc.GetLocales

`(table: AssetRef) -> {string}`

Returns the string table's locales in its order, its fallback locale first, such as for a language menu. An asset that is not a string table, or a table that fails to load, raises a located error naming it, as in Get.

All modes; Runtime|Test; pure/read.

### Loc.Has

`(table: AssetRef, key: string) -> boolean`

Returns whether the string table has the key. An asset that is not a string table, or a table that fails to load, raises a located error naming it, as in Get.

All modes; Runtime|Test; pure/read.

### Loc.SetLocale

`(locale: string) -> ()`

Sets the session's locale, which Get and GetLocale read from the next call and which lasts through Scene.Load and Scene.Reload: empty (every table's fallback) or a tag such as de, ar or pt-BR, else a located error. Before it returns, OnLocaleChanged(locale, previous) reaches every started behaviour that defines it, in execution order; the locale in force changes nothing, and a call inside OnLocaleChanged raises. A game restores its player's saved choice with it at startup.

All modes; Runtime|Test; mutates.

## Log

Script-channel logging with authored source, line, entity and simulation tick; arguments use tostring and tab separators. An entry keeps at most 8192 bytes (longer text is truncated and marked), and one VM writes at most 1024 entries per frame, dropping and counting the rest.

### Log.Error

`(...any) -> ()`

Writes an Error entry without throwing or disabling the script instance.

All modes; Runtime|Test; pure/read.

### Log.Info

`(...any) -> ()`

Writes an Info entry and captures evaluation output. The print global aliases this registered function.

All modes; Runtime|Test; pure/read.

### Log.Trace

`(...any) -> ()`

Writes a Trace entry; compiled out of Dist.

All modes; Runtime|Test; pure/read.

### Log.Warn

`(...any) -> ()`

Writes a Warn entry without raising a script error.

All modes; Runtime|Test; pure/read.

## Math

Deterministic interpolation, smoothing and angle utilities. All arguments and results must be finite.

### Math.Approximately

`(a: number, b: number, epsilon: number?) -> boolean`

Compares within epsilon times max(1, abs(a), abs(b)); epsilon defaults to 0.000001 and must be nonnegative.

All modes; LoadTime|Runtime|Test; pure/read.

### Math.Clamp

`((value: number, minimum: number, maximum: number) -> number) & ((value: vector, minimum: vector, maximum: vector) -> vector)`

Clamps to ordered inclusive bounds; vector bounds apply component-wise. Reversed bounds are errors.

All modes; LoadTime|Runtime|Test; pure/read.

### Math.Clamp01

`((value: number) -> number) & ((value: vector) -> vector)`

Clamps a number or every vector component to [0, 1].

All modes; LoadTime|Runtime|Test; pure/read.

### Math.Deg2Rad

`number`

Multiplier from degrees to radians.

All modes; LoadTime|Runtime|Test; pure/read.

### Math.DeltaAngle

`(current: number, target: number) -> number`

Returns the shortest signed difference in degrees in (-180, 180], choosing +180 for a half turn.

All modes; LoadTime|Runtime|Test; pure/read.

### Math.InverseLerp

`(a: number, b: number, value: number) -> number`

Returns the clamped [0, 1] fraction along a to b, including descending intervals; equal endpoints return zero.

All modes; LoadTime|Runtime|Test; pure/read.

### Math.Lerp

`((a: number, b: number, t: number) -> number) & ((a: vector, b: vector, t: number) -> vector)`

Interpolates with t clamped to [0, 1]; t=0 returns a and t=1 returns b.

All modes; LoadTime|Runtime|Test; pure/read.

### Math.LerpAngle

`(current: number, target: number, t: number) -> number`

Follows the shortest angular path in degrees with t clamped to [0, 1]; preserves current's full turns.

All modes; LoadTime|Runtime|Test; pure/read.

### Math.MoveTowards

`((current: number, target: number, maxDelta: number) -> number) & ((current: vector, target: vector, maxDelta: number) -> vector)`

Moves at most nonnegative maxDelta toward target without overshooting; vectors use Euclidean distance.

All modes; LoadTime|Runtime|Test; pure/read.

### Math.Pi

`number`

Pi, rounded to engine float precision.

All modes; LoadTime|Runtime|Test; pure/read.

### Math.PingPong

`(value: number, length: number) -> number`

Reflects a repeating value into [0, length] with period 2*length; length must be positive.

All modes; LoadTime|Runtime|Test; pure/read.

### Math.Rad2Deg

`number`

Multiplier from radians to degrees.

All modes; LoadTime|Runtime|Test; pure/read.

### Math.Remap

`(value: number, sourceMinimum: number, sourceMaximum: number, targetMinimum: number, targetMaximum: number) -> number`

Maps the clamped fraction along a nonempty source interval to the target interval; either may descend.

All modes; LoadTime|Runtime|Test; pure/read.

### Math.Repeat

`(value: number, length: number) -> number`

Wraps either sign of value into [0, length); length must be positive.

All modes; LoadTime|Runtime|Test; pure/read.

### Math.Sign

`(value: number) -> number`

Returns -1, 0 or 1; both signed zeros return zero.

All modes; LoadTime|Runtime|Test; pure/read.

### Math.SmoothDamp

`((current: number, target: number, velocity: number, smoothTime: number, dt: number) -> (number, number)) & ((current: vector, target: vector, velocity: vector, smoothTime: number, dt: number) -> (vector, vector))`

Exact critically damped spring step, component-wise for vectors, returning value and velocity without crossing the target. smoothTime must be positive (effective minimum 0.0001 seconds), dt nonnegative; zero dt preserves both inputs.

All modes; LoadTime|Runtime|Test; pure/read.

### Math.SmoothStep

`(a: number, b: number, t: number) -> number`

Interpolates from a to b using 3t squared minus 2t cubed, with t clamped to [0, 1].

All modes; LoadTime|Runtime|Test; pure/read.

## Navigation

Queries of the play session's baked navigation mesh (the scene's Navigation component), deterministic and usable in every callback.

### Navigation.ClosestPoint

`(position: vector, maxDistance: number?, agent: string?, options: NavigationQueryOptions?) -> vector?`

The point of the agent type's surface nearest to position within maxDistance metres (default 2, at most 10,000), or nil; whatever the NavPassages' state (it refuses the passage keys).

All modes; Runtime|Test; pure/read.

### Navigation.FindPath

`(from: vector, to: vector, agent: string?, options: NavigationQueryOptions?) -> ({vector}?, boolean, {NavigationLinkCrossing}?, boolean, {NavigationPassageCrossing}?)`

Five values: the path's corners (at most 256) from from's point on the mesh to to's, whether it reaches to, the off-mesh links it crosses (nil when none), whether a cap cut it and the NavPassages it crosses (nil when none). A closed passage is a wall but to the options' keys; the ends are found whatever the passages' state, so a goal behind a closed one is unreachable (false, not cut; ask IsReachable first, which costs no search). An unreachable goal gives the partial path to the closest reachable point, not cut. The search visits the polygons of a tiled mesh's agent type it can reach (at most 65,535; 8,192 on a single-tile mesh baked before 0.10.0) and keeps a corridor of at most 4,096: a search that runs out ends at the polygon it reached nearest the goal, a longer corridor where it is cut, and a path at 256 corners; each reports that it does not reach to and that it was cut, so plan on from the path's end. With AroundObstacles the path goes round the scene's NavObstacles. nil, false, nil, false and nil when either end is more than 2 m from the mesh or the scene has no mesh. agent names an agent type of the Navigation component (default: its first).

All modes; Runtime|Test; pure/read.

### Navigation.GetAgentTypes

`() -> {NavigationAgentType}`

The agent types of the scene's navigation mesh in its order, each as it was baked; empty when the scene has no mesh.

All modes; Runtime|Test; pure/read.

### Navigation.IsPassageOpen

`(passage: Entity) -> boolean?`

Whether a NavPassage is open as the paths and the crowd see it: its Open, unless a Box NavObstacle covers a ClosedByObstacles passage, as the last NavigationAgents phase synced it (a write reaches it at the next fixed step's). nil for an entity the scene's mesh has no passage of.

All modes; Runtime|Test; pure/read.

### Navigation.IsReachable

`(from: vector, to: vector, agent: string?, options: NavigationQueryOptions?) -> boolean?`

Whether the agent type can walk from from's point on the mesh to to's under the NavPassages' state and the options' keys, without a search (a walk of the mesh's reachability graph): a beat's precondition before FindPath. It agrees with FindPath's second value wherever no cap cuts the search. nil when either end is more than 2 m from the mesh or the scene has no mesh.

All modes; Runtime|Test; pure/read.

### Navigation.RandomPoint

`(center: vector?, radius: number?, agent: string?, generator: RandomGenerator?, options: NavigationQueryOptions?) -> vector?`

A random point of the surface, uniform over its area: anywhere, or within radius metres (in XZ) of center on polygons reachable from it by walking, never across an off-mesh link. Draws from generator, or from the session's Random stream when omitted; nil, without a draw, when there is no area to draw from.

All modes; Runtime|Test; mutates.

### Navigation.Raycast

`(from: vector, to: vector, agent: string?, options: NavigationQueryOptions?) -> NavigationRaycast?`

A straight walk along the surface from from's point on the mesh toward to's XZ: whether it is clear, where it stops and the blocking edge's normal; nil when from is more than 2 m from the mesh.

All modes; Runtime|Test; pure/read.

## Photos

Photos the game takes for its player: the view rendered again at the end of the frame, written as a PNG file in the game's photo folder (user://Photos/ in a game, the project's Library/Photos/ in editor play and editor test runs) and shown in UI with UiRawImage:SetPresentationImage. Photos never reach the state hash or a recording.

### Photos.Delete

`(name: string) -> boolean`

Deletes the saved photo named name and the image shown for it; returns whether there was one. Frame-paced: a fixed-step gameplay callback raises an error.

All modes; Runtime|Test; mutates.

### Photos.GetStatus

`(name: string) -> (PhotoStatus?, string?)`

Returns the state of this session's last photo named name (Pending, Saved or Failed), else Saved for a photo the folder holds, else nil; Failed and Unavailable come with the reason. A session that takes no photos (a replay, no renderer, a plain headless run, a read-only editor) reads Unavailable for every name. Frame-paced: a fixed-step gameplay callback raises an error.

All modes; Runtime|Test; pure/read.

### Photos.List

`() -> {string}`

Returns the names of the saved photos, sorted by their bytes (none in a session that takes no photos). Frame-paced: a fixed-step gameplay callback raises an error.

All modes; Runtime|Test; pure/read.

### Photos.Take

`(name: string, options: PhotoOptions?) -> ()`

Takes a photo named name (1 to 64 bytes of letters, digits, underscores and hyphens; its file is <name>.png, replaced when present), captured at the end of this frame or a later one (one photo a frame, at most 4 waiting). It raises only for its arguments, so any callback may call it, the fixed step included: record the name in your game's state when you call it, and read its state with Photos.GetStatus. A full queue, a folder of 4096 photos or a name that differs from a saved photo's only in letter case reads Failed.

All modes; Runtime|Test; mutates.

## Physics

Queries and gravity for the active scene's physics system.

### Physics.GetBodyBounds

`(entity: Entity) -> (vector?, vector?)`

World AABB of the body's complete compound, or nil if no body is owned.

All modes; Runtime|Test; pure/read.

### Physics.GetColliderBounds

`(entity: Entity) -> (vector?, vector?)`

World AABB of this entity's collider sub-shapes, or nil if absent.

All modes; Runtime|Test; pure/read.

### Physics.GetGravity

`() -> vector`

Current world gravity.

All modes; Runtime|Test; pure/read.

### Physics.GetSurface

`(collider: Entity?, point: vector?) -> SurfaceInfo?`

The friction, restitution and world-space surface velocity contacts with the entity's solid colliders use (of the velocity, its part along the surface alone), as its ColliderSurface holds them now (a write reaches contacts at the next physics step), or its body's material with no velocity; nil for nil, for a disabled entity and for one without a solid collider in a body (a character's capsule, triggers alone); a destroyed entity is an error. Physics.GetSurface(controller:GetGroundCollider()) reads what a character stands on, nil while it is in the air. With a world point on a TerrainCollider's entity (a hit's Point), the surface of the terrain cell under it, with its Layer and Name; nil over a hole or off the terrain.

All modes; Runtime|Test; pure/read.

### Physics.LayerMask

`(...string) -> number`

Combine named project layers; omitted query masks include every layer.

All modes; Runtime|Test; pure/read.

### Physics.OverlapBox

`(center: vector, halfExtents: vector, rotation: Quat?, layerMask: number?) -> {Entity}`

Unique overlapping collider entities sorted by UUID; default identity rotation.

All modes; Runtime|Test; pure/read.

### Physics.OverlapCapsule

`(base: vector, height: number, radius: number, rotation: Quat?, layerMask: number?) -> {Entity}`

Unique overlapping collider entities sorted by UUID, of a capsule standing on base along the rotation's up axis (default identity), height its total height and radius its radius, as a CharacterController's.

All modes; Runtime|Test; pure/read.

### Physics.OverlapSphere

`(center: vector, radius: number, layerMask: number?) -> {Entity}`

Unique overlapping collider entities sorted by UUID.

All modes; Runtime|Test; pure/read.

### Physics.Raycast

`(origin: vector, direction: vector, maxDistance: number, layerMask: number?) -> RaycastHit?`

Closest hit, including sensors; normalize direction and reject invalid finite ranges.

All modes; Runtime|Test; pure/read.

### Physics.RaycastAll

`(origin: vector, direction: vector, maxDistance: number, layerMask: number?) -> {RaycastHit}`

All hits sorted by distance then collider UUID.

All modes; Runtime|Test; pure/read.

### Physics.SampleWater

`(position: vector, time: number?) -> WaterSample?`

The surface of the water that holds the world point position at time seconds of world time (default Time.GetTime()): the Rectangle whose volume holds it with the highest surface there, else the scene's Ocean; nil where no water does. Inside a Rectangle's volume the Ocean is masked, so a cave above its lake is dry. A position beyond the world (a coordinate past 1e9 m) is an error, as for every water method.

All modes; Runtime|Test; pure/read.

### Physics.SetGravity

`(gravity: vector) -> ()`

Set finite gravity within physics bounds for the session.

All modes; Runtime|Test; mutates.

### Physics.SphereCast

`(origin: vector, radius: number, direction: vector, maxDistance: number, layerMask: number?) -> RaycastHit?`

Closest swept sphere hit; radius obeys collider size bounds.

All modes; Runtime|Test; pure/read.

## Physics2D

Queries and gravity for the active scene's 2D physics world, in the XY plane.

### Physics2D.GetGravity

`() -> vector`

Current 2D world gravity (Z is 0).

All modes; Runtime|Test; pure/read.

### Physics2D.OverlapBox

`(center: vector, halfExtents: vector, angle: number?, layerMask: number?) -> {Entity}`

Unique overlapping 2D collider entities sorted by UUID; the box rotated by angle degrees about +Z (0 by default).

All modes; Runtime|Test; pure/read.

### Physics2D.OverlapCircle

`(center: vector, radius: number, layerMask: number?) -> {Entity}`

Unique overlapping 2D collider entities sorted by UUID; radius obeys collider size bounds.

All modes; Runtime|Test; pure/read.

### Physics2D.Raycast

`(origin: vector, direction: vector, maxDistance: number, layerMask: number?) -> RaycastHit?`

Closest 2D hit, including sensors; vectors in the plane (Z ignored, results with Z 0).

All modes; Runtime|Test; pure/read.

### Physics2D.RaycastAll

`(origin: vector, direction: vector, maxDistance: number, layerMask: number?) -> {RaycastHit}`

All 2D hits sorted by distance then collider UUID.

All modes; Runtime|Test; pure/read.

### Physics2D.SetGravity

`(gravity: vector) -> ()`

Set the 2D world's gravity from the vector's X and Y for the session.

All modes; Runtime|Test; mutates.

## Random

Deterministic shared simulation randomness. Invalid arguments never advance the stream.

### Random.Bool

`(probability: number?) -> boolean`

True with probability in [0,1], default one half.

All modes; Runtime|Test; mutates.

### Random.Choice

`<T>(array: {T}) -> T`

Chooses from a nonempty dense one-based array; frozen arrays may be read.

All modes; Runtime|Test; mutates.

### Random.Integer

`(min: number, max: number) -> number`

Uniform integer in inclusive bounds, each within the exact-number integer range.

All modes; Runtime|Test; mutates.

### Random.New

`(seed: number) -> RandomGenerator`

Creates an independent local stream; allowed in read-only evaluation. Its state is a script value outside the state hash, and a constant seed repeats the same sequence in every session: seed it from Random.Integer (Random.New(Random.Integer(0, 2147483647))) to follow the session seed. Not available at a module's top level.

All modes; Runtime|Test; pure/read.

### Random.Number

`(min: number?, max: number?) -> number`

Uniform in [min,max); defaults to [0,1), one argument is the maximum. Equal bounds still consume one draw.

All modes; Runtime|Test; mutates.

### Random.Seed

`(seed: number) -> ()`

Reseeds with a nonnegative exact integer no greater than 2^53-1.

All modes; Runtime|Test; mutates.

### Random.Shuffle

`<T>(array: {T}) -> {T}`

Fisher-Yates shuffle in place, returning the same array. Rejects holes, dictionary keys and frozen tables.

All modes; Runtime|Test; mutates.

### Random.UnitVector

`() -> vector`

Uniform unit direction using two draws and deterministic trigonometry.

All modes; Runtime|Test; mutates.

## SaveData

A game's save data: options and progress kept across runs, in the play session's store.

### SaveData.Commit

`() -> (boolean, string?)`

Writes the store where the game keeps it: the Runtime's user://SaveData/Store.json (replaced atomically and flushed to the disk), editor play's Library/SaveData/Store.json (a read-only editor's private store). Returns true, or false and the reason (a headless Runtime reads its store and never writes it; a failed write). Test runs, replays, recordings and lockstep sessions keep their store in memory: Commit returns true and writes nothing.

All modes; Runtime|Test; mutates.

### SaveData.Delete

`(key: string) -> boolean`

Deletes the value saved under key; returns whether there was one.

All modes; Runtime|Test; mutates.

### SaveData.Get

`(key: string) -> any`

Returns the value saved under key (1 to 256 bytes of UTF-8), or nil when there is none: a boolean, number, string, array or table of string keys, as it was set.

All modes; Runtime|Test; pure/read.

### SaveData.GetKeys

`() -> {string}`

Returns the keys of the saved values, sorted by their bytes.

All modes; Runtime|Test; pure/read.

### SaveData.GetLoadError

`() -> string?`

Returns why the store the session started with could not be read, or nil: the game started with no save data, and the file was moved aside as Store.corrupt-<n>.json, or left in place by a headless Runtime (the next windowed run moves it aside) or when it could not be moved.

All modes; Runtime|Test; pure/read.

### SaveData.Set

`(key: string, value: any) -> ()`

Saves value under key; nil deletes it. A value is what converts to JSON: nil, booleans, finite numbers, strings, arrays and tables of string keys (no functions, cycles or mixed keys), nesting at most 64 arrays and tables. The store is part of the session's state hash and lasts across Scene.Load and Scene.Reload; it outlives the run only once SaveData.Commit writes it. The whole store is at most 1048576 bytes of compact JSON; a Set past it raises, naming the size.

All modes; Runtime|Test; mutates.

## Scene

Active-scene operations; searches return canonical order and never expose pending destruction.

### Scene.CreateEntity

`(name: string?, parent: Entity?) -> Entity`

Creates immediately with a seeded ID and default name Entity (a name is at most 256 bytes). Runs OnCreate before returning; use IsValid if it may destroy itself. Its OnStart runs at the next start flush, before its first update: the running one when called from an OnStart or an OnCreate it runs, the scene's startup flush when called from a startup OnCreate, otherwise the next fixed step's, before that tick's OnFixedUpdate; never in the frame phase, so OnUpdate and OnLateUpdate pass it by until then (while the time scale is 0, until the first tick after it returns), and a physics body it is given (3D or 2D) exists from that OnStart on, wherever it was created; before that OnStart (in the creating callback, for example) it need not exist yet: Physics.GetBodyBounds is nil and the body methods raise 'has no physics body' (RigidBody2D's 'has no 2D physics body').

All modes; Runtime|Test; mutates.

### Scene.Destroy

`(entity: Entity) -> ()`

Marks the entity and descendants immediately; the session performs lifecycle teardown and destruction at its safe point.

All modes; Runtime|Test; mutates.

### Scene.FindAllByName

`(name: string) -> {Entity}`

Returns all matching names in canonical scene order.

All modes; Runtime|Test; pure/read.

### Scene.FindAllByTag

`(tag: string) -> {Entity}`

Returns all tagged entities in canonical scene order.

All modes; Runtime|Test; pure/read.

### Scene.FindAllWithComponent

`(name: string) -> {Entity}`

Returns every entity carrying a script-visible component; unknown names raise a located error.

All modes; Runtime|Test; pure/read.

### Scene.FindByID

`(id: string) -> Entity?`

Finds an exact 16-digit hexadecimal UUID; malformed IDs error, absent entities return nil.

All modes; Runtime|Test; pure/read.

### Scene.FindByName

`(name: string) -> Entity?`

Returns the first matching name in canonical scene order, or nil.

All modes; Runtime|Test; pure/read.

### Scene.FindByPath

`(path: string) -> Entity?`

Resolves an escaped absolute hierarchy path; missing, malformed or ambiguous paths return nil.

All modes; Runtime|Test; pure/read.

### Scene.FindByTag

`(tag: string) -> Entity?`

Returns the first tagged entity in canonical scene order, or nil.

All modes; Runtime|Test; pure/read.

### Scene.GetCurrent

`() -> AssetRef?`

Returns the scene asset the current scene came from, or nil for a scene without one.

All modes; Runtime|Test; pure/read.

### Scene.GetEntityCount

`() -> number`

Returns the number of live entities, excluding pending destruction.

All modes; Runtime|Test; pure/read.

### Scene.GetFingerprints

`(entities: {Entity}, options: FingerprintOptions?) -> {string}`

Returns the fingerprints of up to 4096 entities under one FingerprintOptions, in order, as Entity:GetFingerprint gives each: one filter resolution and one call for a town's citizens and props. Raises as GetFingerprint does, naming the entity's index; the entities must be live (one pending destruction is refused).

All modes; Runtime|Test; pure/read.

Argument 2's Body: FingerprintBody (optional); default Full.

### Scene.GetLoadParameters

`() -> {[string]: any}`

Returns a detached copy of the parameters passed to the current scene.

All modes; Runtime|Test; pure/read.

### Scene.GetName

`() -> string`

Returns the scene name.

All modes; Runtime|Test; pure/read.

### Scene.GetPrimaryCamera

`() -> Entity?`

Returns the first active Primary camera in canonical order without a CameraTarget (a target camera never renders the game view), or nil.

All modes; Runtime|Test; pure/read.

### Scene.Instantiate

`(prefab: AssetRef, position: vector?, rotation: Quat?, parent: Entity?) -> Entity`

Instantiates through the shared prefab path and invokes OnCreate for the complete subtree before returning. A position that cannot be represented under the parent raises a located error before anything is created. Its OnStart callbacks and physics bodies follow Scene.CreateEntity's rule: the bodies exist from OnStart on.

All modes; Runtime|Test; mutates.

### Scene.Load

`(scene: AssetRef, parameters: {[string]: any}?) -> ()`

Requests a scene/VM replacement with copied JSON parameters; never destroys the calling VM inline. Requested in a fixed step (OnFixedUpdate, an OnStart there, a physics, animation or UI callback, a task, a test case), it applies after that tick: the frame runs no further fixed step and replaces the scene at its end, whatever the frame rate; requested by a scene's startup OnCreate or OnStart, after the next tick; requested in OnUpdate or OnLateUpdate, at that frame's end. Until then another Scene.Load or Scene.Reload raises InvalidState: keep a flag once a transition is requested (two behaviours may request in one tick) and request nothing more.

All modes; Runtime|Test; mutates.

### Scene.Reload

`(parameters: {[string]: any}?) -> ()`

Requests a restart of the current scene from the document it started from; parameters replace the load parameters, absent keeps them. It applies when Scene.Load's request would: after the requesting tick for a fixed step's request, after the next tick for a startup callback's, at that frame's end for OnUpdate's or OnLateUpdate's. Until then another Scene.Load or Scene.Reload raises InvalidState: keep a flag once a transition is requested and request nothing more.

All modes; Runtime|Test; mutates.

## Script

Behaviour class registration.

### Script.Define

`<T>(name: string, class: T) -> T`

Authenticate a behaviour class and return the exact same table. The class may set RunsWhileWorldPaused = true (a boolean, read by Script.Define, so set it on the class before the call): its OnFixedUpdate, OnUpdate, OnLateUpdate and tasks then run while the world is paused (Time.PauseWorld), as a pause menu's must, and its tasks count the session's ticks; every other behaviour holds then.

All modes; LoadTime|Runtime|Test; pure/read.

## Task

Caller-owned coroutines scheduled in simulation ticks. All scheduling and waits require writable execution.

### Task.Cancel

`(handle: TaskHandle) -> ()`

Cancels without resuming; cancelling a completed or already cancelled task succeeds.

All modes; Runtime|Test; mutates.

### Task.Delay

`(seconds: number, fn: () -> ()) -> TaskHandle`

Schedules the caller-owned function after ceil(seconds/fixedDelta) ticks, at least one.

All modes; Runtime|Test; mutates.

### Task.Spawn

`(fn: () -> ()) -> TaskHandle`

Runs immediately to the first yield/end; inherits the caller's entity, case and deadline.

All modes; Runtime|Test; mutates.

### Task.Wait

`(seconds: number) -> ()`

Yields a task or case for ceil(seconds/fixedDelta) ticks, at least one; invalid in nonyieldable callbacks.

All modes; Runtime|Test; mutates.

### Task.WaitTicks

`(ticks: number) -> ()`

Yields for an exactly representable nonnegative integer number of ticks, at least one.

All modes; Runtime|Test; mutates.

## Test

Feature test suites, assertions, waits and deterministic input. A reported message shows authored locations and keeps at most 8192 bytes, truncated and marked like a log entry. A failed Test.ExpectEqual or Test.ExpectNear adds its values after the message, which is cut first so they always fit: nil, booleans and numbers (shortest round-trip form) as Luau writes them, strings quoted (their first 128 bytes, then their length), vectors, Colors and Quats by component, Entities and AssetRefs by UUID and other values by type name. A case's report keeps at most 32 failures for expectations and unexpected script errors, the last then counting any further ones as [truncated: <n> more failures], and a suite at most 1024 such failures. Test.Inject* queues at most 1024 events per input tick.

### Test.CaptureAudio

`(ticks: number) -> TestAudioLevels`

Capture exactly the requested current-and-following ticks; yield until grouped audio is ready.

All modes; Test; mutates.

### Test.Case

`(name: string, fn: () -> (), options: TestCaseOptions?) -> ()`

Register a case while collecting the suite body; the name is nonempty, unique in the suite and at most 256 bytes, and a suite has at most 4096 cases.

All modes; Test; pure/read.

### Test.Expect

`(condition: boolean, message: string?) -> ()`

Record a failed condition and continue the case.

All modes; Test; pure/read.

### Test.ExpectEqual

`(actual: any, expected: any, message: string?) -> ()`

Record a failed Luau equality comparison of actual with expected. The failure shows the message (default "expected values to be equal") followed by (got <actual>, expected <expected>).

All modes; Test; pure/read.

### Test.ExpectNear

`(actual: number | vector, expected: number | vector, epsilon: number?, message: string?) -> ()`

Compare finite numbers or vector components with an absolute epsilon, default 0.00001. The failure shows the message (default "values differ by more than epsilon") followed by (got <actual>, expected <expected>, epsilon <epsilon>).

All modes; Test; pure/read.

### Test.ExpectScriptError

`(pattern: string, withinTicks: number) -> ()`

Claim one nonfatal error occurrence in the current case using a Luau message pattern of at most 1024 bytes; the case keeps at most 256 unclaimed errors to claim.

All modes; Test; pure/read.

### Test.Fail

`(message: string) -> ()`

End this case as failed. A case thread, or a task a behaviour spawned (which is cancelled), never runs past the call, even inside pcall; a lifecycle callback cannot yield, so there the call raises a script error that unwinds to the nearest pcall. The outcome stays latched either way.

All modes; Test; pure/read.

### Test.GetAudioClipDigest

`(clip: AssetRef) -> string`

Returns the XXH64 of an audio clip's samples decoded to 32-bit float at its own rate, as 16 hexadecimal digits; test suites only.

All modes; Test; pure/read.

### Test.GetAudioSource

`(entity: Entity) -> TestAudioSource?`

Returns the voice of entity's AudioSource now, or nil without one (not playing, a once-played clip that ended, no AudioSource): Voice, the engine's voice handle as 16 hexadecimal digits; CursorFrames and LengthFrames, its position and length in its clip's frames; StartFrame, the frame it started at (AudioSourceEffects' StartOffset or RandomStartOffset, or AudioSource:Play's offset); LowPass and HighPass, its filter's cutoffs in Hz (0 off); Send, its reverb send; Pitch, its pitch times its group's; Gain and the Occlusion fields, what sound through walls makes of it (TestAudioSource). Deterministic, since a test run owns audio time; gameplay never reads a playback position. Test suites only.

All modes; Test; pure/read.

### Test.GetDecalSetDigest

`(entity: Entity) -> string?`

Returns the hash of a DecalSet entity's placements (the XXH64 of each held placement's position, rotation, size, opacity, time and serial, oldest first) as 16 hexadecimal digits, or nil before its first placement or without a DecalSet; the same in every configuration, so a suite compares it across runs; test suites only.

All modes; Test; pure/read.

### Test.GetExtractedPosition

`(entity: Entity) -> vector?`

Read an entity's position in the last render snapshot.

All modes; Test; pure/read.

### Test.GetLastExtraction

`() -> TestExtraction`

Read the last completed render extraction.

All modes; Test; pure/read.

### Test.GetMusic

`() -> TestMusic?`

Returns the session's music voice as of the last AudioUpdate phase (Audio.PlayMusic), or nil without one (no music, or a clip played once that ended): Voice, the engine's voice handle as 16 hexadecimal digits, the same while the voice is kept, so a suite tells a track that plays on through Scene.Load from a restart; Clip; Intro, the intro the voice started with (nil for none), and InIntro, whether it still plays it; CursorFrames and LengthFrames, in the frames of the clip it plays (the intro's while InIntro); FadeVolume, the voice's level, a multiplier of its Volume; and FadingOut, the music voices still fading out. Deterministic, since a test run owns audio time; test suites only. Raises "audio is unavailable" outside a play session.

All modes; Test; pure/read.

### Test.GetParticleDigest

`(entity: Entity) -> string?`

Returns the seeded particle hash of a ParticleEmitter entity (the XXH64 of its live particles, random stream and emission state) as 16 hexadecimal digits, or nil before its first Particles phase or without a ParticleEmitter; the same in every configuration, so a suite compares it across runs; test suites only.

All modes; Test; pure/read.

### Test.GetPoseDigest

`(entity: Entity) -> string?`

Returns the digest of an Animator entity's pose sampled in the last fixed step (the XXH64 of its joint model matrices and morph weights) as 16 hexadecimal digits, or nil without a pose; the same in every configuration, so a suite compares it across runs; test suites only.

All modes; Test; pure/read.

### Test.GetProjectedPosition

`(entity: Entity) -> vector?`

Read where an entity's rendered origin (its mesh, static mesh or text) lies on screen in the last render snapshot: x and y in scene pixels from the top-left corner and z its distance along the view, projected in render space with the vertex shader's float operations, so a suite measures how steadily an object draws far from the origin; nil when it is not drawn or lies nearer than the camera's near plane.

All modes; Test; pure/read.

### Test.GetReverb

`() -> TestReverb?`

Returns the listener's reverb as the last AudioUpdate phase blended it from the scene's AudioReverbZones at the listener's heard pose (RoomSize, Damping, Width and Wet, each 0 to 1; Wet 0 outside every zone), or nil in a session without audio. Test suites only.

All modes; Test; pure/read.

### Test.GetScriptErrors

`(since: number?) -> {ScriptError}`

Read the current scene's VM's error occurrences newer than an exclusive error cursor; claimed errors remain visible. The VM keeps the 256 distinct errors with the latest occurrences. A scene transition (Scene.Load, Scene.Reload) replaces the VM, so the next scene's list starts empty: an error the previous scene raised, in the transition's frame too, is read only by a case that ran in that scene (the case that requested the transition reads those raised before it returned), and the suite's scriptErrors count in the run's report counts it.

All modes; Test; pure/read.

### Test.GetStateHash

`() -> string`

Read the canonical simulated state hash: the world (every entity with its serialized components, the tick, the session's Random state, the id draws and every body's physics state), never script tables, audio or input. It includes the tick, so two reads at different ticks always differ: compare two runs with input.replay's stateHash instead.

All modes; Test; pure/read.

### Test.GetTrailDigest

`(entity: Entity) -> string?`

Returns the hash of a Trail entity's recorded points (the XXH64 of each point's position and tick, oldest first) as 16 hexadecimal digits, or nil before its first Particles phase or without a Trail; the same in every configuration, so a suite compares it across runs; test suites only.

All modes; Test; pure/read.

### Test.InjectAction

`(name: string, state: InputEventState?, value: number?) -> ()`

Queue a named button state or analog value (with a nil or Down state) for the next unapplied input tick. A button stays down until an Up (Tap releases it on the next tick), and an analog value holds on every later tick until another value is injected for the action (0 releases it).

All modes; Test; mutates.

Argument 2: InputEventState (optional).

### Test.InjectGamepad

`((index: number, button: GamepadButton, state: InputEventState) -> ()) & ((index: number, axis: GamepadAxis, value: number) -> ())`

Queue a gamepad button state, or an engine-convention axis value when the third argument is a number.

All modes; Test; mutates.

Argument 2: GamepadButton when argument 3 is a string.

Argument 3: InputEventState when argument 3 is a string.

Argument 2: GamepadAxis when argument 3 is a number.

### Test.InjectKey

`(key: Key, state: InputEventState) -> ()`

Queue a key state for the next unapplied input tick.

All modes; Test; mutates.

Argument 1: Key.

Argument 2: InputEventState.

### Test.InjectMouse

`(button: MouseButton, state: InputEventState, position: vector?) -> ()`

Queue a mouse button and optional finite XY position.

All modes; Test; mutates.

Argument 1: MouseButton.

Argument 2: InputEventState.

### Test.InjectMouseMove

`(position: vector) -> ()`

Queue a mouse move to a finite XY position in view coordinates for the next unapplied input tick.

All modes; Test; mutates.

### Test.InjectScroll

`(delta: vector) -> ()`

Queue a scroll of a finite XY delta (wheel steps, y up-positive) for the next unapplied input tick.

All modes; Test; mutates.

### Test.InjectSignal

`(name: string) -> ()`

Queue the frame-time signal name (1 to 64 bytes of UTF-8) for the next unapplied input tick, where Input.WasSignalled reads it: how a test takes the decisions a live session posts with Input.PostSignal, which test runs ignore.

All modes; Test; mutates.

### Test.InjectText

`(text: string) -> ()`

Queue committed text (non-empty UTF-8) for the next unapplied input tick, as typed characters.

All modes; Test; mutates.

### Test.ReloadScript

`(asset: AssetRef) -> ()`

Synchronously reload a script in an editor test.

EditorOnly; Test; mutates.

### Test.Screenshot

`(name: string) -> ()`

Capture a screenshot through the owning host; a suite takes at most 256 screenshots, and a later call raises an error without capturing.

All modes; Test; mutates.

### Test.SetSaveData

`(values: {[string]: any}) -> ()`

Replaces the session's save data with values (keys of 1 to 256 bytes, values SaveData.Set takes), as a game finds it at its start: how a suite seeds the store a test run keeps in memory, empty until it does. Each case of an Isolation "Case" suite starts empty again; a case that seeds the store and calls Scene.Reload() returns in that tick, and a later case of an Isolation "Suite" suite sees the reloaded scene read it.

All modes; Test; mutates.

### Test.Skip

`(reason: string) -> ()`

End this case as skipped without erasing earlier failures; it stops its caller the way Test.Fail does, and the outcome stays latched.

All modes; Test; pure/read.

### Test.Suite

`(name: string, body: () -> (), options: TestSuiteOptions?) -> TestSuite`

Construct a suite without executing its body; the name is UTF-8 without NUL and at most 256 bytes.

All modes; LoadTime|Runtime|Test; pure/read.

### Test.WaitTicks

`(ticks: number) -> ()`

Yield a test thread for simulation ticks.

All modes; Test; pure/read.

### Test.WaitUntil

`(predicate: () -> boolean, timeoutTicks: number) -> ()`

Evaluate the predicate now and after every following tick until it returns true; it must return a boolean (anything else is a script error). Still false after timeoutTicks ticks, the case fails with "Test.WaitUntil exceeded its tick limit" at this call.

All modes; Test; pure/read.

## Time

Phase-aware simulation time; use fixed time for deterministic gameplay.

### Time.GetDeltaTime

`() -> number`

Returns the fixed step in the fixed phase (the time scale changes how many steps a frame runs, not their length) and the scaled frame delta in seconds in the frame phase.

All modes; Runtime|Test; pure/read.

### Time.GetFixedDeltaTime

`() -> number`

Returns the session's fixed step in seconds.

All modes; Runtime|Test; pure/read.

### Time.GetFrameCount

`() -> number`

Returns the current rendered-frame index. It counts rendered frames, not ticks, so it depends on the frame rate (one a tick in lockstep, any number in live play): for presentation and tests, never for gameplay or hashed state.

All modes; Runtime|Test; pure/read.

### Time.GetInterpolationAlpha

`() -> number`

Returns one during the fixed phase, otherwise this frame's interpolation alpha.

All modes; Runtime|Test; pure/read.

### Time.GetRealTime

`() -> number`

Returns monotonic wall-clock seconds from an unspecified epoch. Nondeterministic; never use for gameplay.

All modes; Runtime|Test; pure/read.

### Time.GetSessionTick

`() -> number`

Returns the session's current tick, which counts every fixed step, paused world or not: the clock of the behaviours that run while the world is paused.

All modes; Runtime|Test; pure/read.

### Time.GetSessionTime

`() -> number`

Returns the session's simulation seconds: its tick multiplied by the fixed delta, which counts on while the world is paused (Time.GetTime, the world's, holds).

All modes; Runtime|Test; pure/read.

### Time.GetTick

`() -> number`

Returns the world's current simulation tick, which holds while the world is paused (Time.PauseWorld); it equals Time.GetSessionTick in a session that never paused.

All modes; Runtime|Test; pure/read.

### Time.GetTime

`() -> number`

Returns the world's simulation seconds: its tick multiplied by the fixed delta. It holds while the world is paused (Time.PauseWorld).

All modes; Runtime|Test; pure/read.

### Time.GetTimeScale

`() -> number`

Returns the current session time scale.

All modes; Runtime|Test; pure/read.

### Time.IsWorldPaused

`() -> boolean`

Returns whether the world is paused for the next fixed step: the latest Time.PauseWorld or Time.ResumeWorld, which takes effect then.

All modes; Runtime|Test; pure/read.

### Time.PauseWorld

`(sounds: WorldPauseSounds?) -> ()`

Pauses the world from the next fixed step on: physics and 2D physics, sprite and skeletal animation, the crowd's NavAgents, particles and the native module's systems hold, and only behaviours whose class sets RunsWhileWorldPaused run OnFixedUpdate, OnUpdate, OnLateUpdate and tasks, while input, the UI, its OnUi callbacks, the start and destroy flushes and the transform updates run on. The world's clock (Time.GetTick, Time.GetTime) holds. sounds: Pause (the default) holds the world's voices, those of every group but Music and Ui (the Sfx and Ambience groups'), Finish lets them play on; the Music and Ui groups play on either way, so music and stingers sound under a pause menu. Not the host's session pause (play.pause), which stops every tick. It is session state, like the time scale: it lasts across Scene.Load and Scene.Reload, so call Time.ResumeWorld before loading or restarting a scene (a level's restart), or the new scene starts with its world paused. Refused during read-only evaluation.

All modes; Runtime|Test; mutates.

Argument 1: WorldPauseSounds (optional); default Pause.

### Time.ResumeWorld

`() -> ()`

Resumes the world from the next fixed step on, its bodies with the velocities they had, its held voices playing again. Refused during read-only evaluation.

All modes; Runtime|Test; mutates.

### Time.SetTimeScale

`(scale: number) -> ()`

Sets the session time scale in [0, 100]; refused during read-only evaluation. At 0 frames run without a fixed step, so an entity created meanwhile (in OnUpdate, OnLateUpdate or by an evaluation) gets no OnStart or OnUpdate until the first tick after the scale returns: spawn what must run while paused before setting the scale to 0. To pause a game while its menus run, pause its world instead (Time.PauseWorld), which keeps the ticks and the UI going.

All modes; Runtime|Test; mutates.

## Ui

The game UI's interaction state in the running scene: keyboard and gamepad focus, the widget under the pointer and the one it presses, and where elements were laid out. UI events reach behaviours through the OnUi callbacks, which bubble from the element to its ancestors.

### Ui.GetFocus

`() -> Entity?`

Returns the UI element that has keyboard and gamepad focus, or nil.

All modes; Runtime|Test; pure/read.

### Ui.GetHovered

`() -> Entity?`

Returns the interactable UI widget under the pointer, or nil.

All modes; Runtime|Test; pure/read.

### Ui.GetPressed

`() -> Entity?`

Returns the UI widget the held pointer pressed, or nil.

All modes; Runtime|Test; pure/read.

### Ui.GetRect

`(element: Entity) -> UiElementRect?`

Returns element's rectangle in the current UI layout, in scene pixels (which are view coordinates unless the output is upscaled) or, for an element of a World canvas, in that canvas's own pixels, with its canvas; nil when it is not laid out. Min and Max are the rectangle before its UiRotation turn (an element's own or an ancestor's); ui.tree reports the turned corners.

All modes; Runtime|Test; pure/read.

### Ui.IsPointerOverUi

`() -> boolean`

Returns whether the pointer was over a UI image, text or widget that catches it at this tick, so gameplay can ignore clicks meant for the UI.

All modes; Runtime|Test; pure/read.

### Ui.SetFocus

`(element: Entity?) -> ()`

Moves focus to element, a laid-out, interactable and focusable UI widget, or clears it with nil; OnUiFocus follows in the next UiEvents phase. Any other element raises a located error saying why.

All modes; Runtime|Test; mutates.

## Animator

Poses a skeleton from layers of animation clips, blended by their weights, each fixed step; skinned meshes on the entity and below it follow.

### Animator.GetJointNames

`(self: Animator) -> {string}`

List the names of the Skeleton's joints in joint order (parents before their children), the names a BoneAttachment's Bone, an AnimatorIk and GetJointTransform take; it answers before the first pose. An empty list for a null Skeleton; an error names a Skeleton that does not load.

All modes; Runtime|Test; pure/read.

### Animator.GetJointTransform

`(self: Animator, joint: string) -> (vector?, Quat?)`

Read the world position and rotation of the skeleton's joint named joint in the pose of the last fixed step's AnimationSystem phase; nil, nil without a pose or such a joint, and the position with a nil rotation when a scale of 0 on the way (a clip scaling a joint to nothing) leaves the joint no rotation.

All modes; Runtime|Test; pure/read.

### Animator.GetRootMotion

`(self: Animator) -> (vector, Quat)`

Read the last fixed step's blended root motion in the entity's parent space: the translation RootMotion Apply adds to the Transform's Translation and the rotation it multiplies into Rotation; zero and identity without a pose or with RootMotion None.

All modes; Runtime|Test; pure/read.

### Animator.Layers

`{{Clip: AssetRef?, Time: number, Speed: number, Weight: number, Loop: boolean, Additive: boolean}}`

The layers, at most eight, blended in order over the skeleton's rest pose.

All modes; Runtime|Test; pure/read; setter mutates.

### Animator.Play

`(self: Animator, layer: number, clip: AssetRef?, time: number?) -> ()`

Set the 1-based layer to play the clip from time seconds (0 when absent), keeping its Speed, Weight, Loop and Additive; the next index appends a layer with Speed 1, Weight 1 and Loop that is not additive. A layer beyond the next one or beyond 8, or a time below 0, raises an error.

All modes; Runtime|Test; mutates.

### Animator.Playing

`boolean`

Whether the layers' times advance each fixed step; the pose follows the times either way.

All modes; Runtime|Test; pure/read; setter mutates.

### Animator.RootMotion

`AnimatorRootMotion`

What happens to the skeleton's root motion: kept in the pose, applied to the entity or only reported.

All modes; Runtime|Test; pure/read; setter mutates.

### Animator.SetWeight

`(self: Animator, layer: number, weight: number) -> ()`

Set the 1-based layer's Weight, from 0 (no effect) to 1 (it overrides the layers before it on the paths its clip keys, or, for an Additive layer, adds its clip's whole difference from the clip's first frame); a crossfade tweens two layers' weights. A layer the Animator lacks or a weight outside [0, 1] raises an error.

All modes; Runtime|Test; mutates.

### Animator.Skeleton

`AssetRef?`

The skeleton the layers' clips pose; null poses nothing.

All modes; Runtime|Test; pure/read; setter mutates.

## AnimatorIk

Inverse kinematics on the entity's Animator each fixed step, after its layers' pose: two-bone limbs put on targets or the ground, the pelvis lowered to the lower foot, and a head and eyes turned toward a point.

### AnimatorIk.Ground

`{Pelvis: string, Layers: {string}, ProbeAbove: number, ProbeBelow: number, FootHeight: number, MaxPelvisDrop: number, PelvisSpeed: number, AlignToSlope: number, Weight: number}`

How the grounded limbs probe the ground and how far the pelvis drops. A value a script writes holds at most 4096 bytes of text.

All modes; Runtime|Test; pure/read; setter mutates.

### AnimatorIk.Limbs

`{{Root: string, Mid: string, Tip: string, Target: Entity?, Position: vector, Rotation: Quat, Pole: vector, Weight: number, RotationWeight: number, Ground: boolean}}`

At most four two-bone chains (legs, arms), solved in order after the ground placement. A value a script writes holds at most 4096 bytes of text.

All modes; Runtime|Test; pure/read; setter mutates.

### AnimatorIk.LookAt

`{Head: string, Neck: string, LeftEye: string, RightEye: string, Target: Entity?, Position: vector, Forward: vector, Up: vector, MaxYaw: number, MaxPitch: number, EyeMaxAngle: number, NeckShare: number, TurnSpeed: number, Weight: number}`

The head, neck and eyes turned toward a point, solved after the limbs. A value a script writes holds at most 4096 bytes of text.

All modes; Runtime|Test; pure/read; setter mutates.

### AnimatorIk.LookDirection

`vector`

The direction the head looks, a unit vector in the Animator entity's space (zero before its first look); written by the engine only.

All modes; Runtime|Test; pure/read.

### AnimatorIk.PelvisOffset

`number`

The pelvis's current drop toward the ground, in metres (0 or below); written by the engine only.

All modes; Runtime|Test; pure/read.

### AnimatorIk.SetLimbTarget

`(self: AnimatorIk, limb: number, target: Entity | vector, rotation: Quat?) -> ()`

Set the 1-based limb's goal: an Entity sets its Target with Position zero, a vector clears Target and sets the world Position; Rotation is the given one or the identity. A limb the AnimatorIk lacks, a grounded limb (its goal comes from the ground) or an entity that is not alive raises an error.

All modes; Runtime|Test; mutates.

### AnimatorIk.SetLimbWeight

`(self: AnimatorIk, limb: number, weight: number, rotationWeight: number?) -> ()`

Set the 1-based limb's Weight, from 0 (animated) to 1 (on its goal), and its RotationWeight when given. A limb the AnimatorIk lacks or a weight outside [0, 1] raises an error.

All modes; Runtime|Test; mutates.

### AnimatorIk.SetLookAt

`(self: AnimatorIk, target: (Entity | vector)?, weight: number?) -> ()`

Look at an Entity (its Target, Position zero) or a world point (Target cleared), with LookAt.Weight the given one or 1; nil sets the Weight to 0, keeping the target. A weight outside [0, 1] or an entity that is not alive raises an error.

All modes; Runtime|Test; mutates.

## AssetRef

An opaque immutable asset handle; resolve metadata through Assets.

### AssetRef.__eq

`(self: AssetRef, other: AssetRef) -> boolean`

Compares asset handles, so two references to the same asset are equal.

All modes; LoadTime|Runtime|Test; pure/read.

## AudioListener

Hears the scene from the entity's position and orientation.

### AudioListener.Primary

`boolean`

Whether this listener is used; with several primaries the first in canonical order wins, without any the primary camera listens.

All modes; Runtime|Test; pure/read; setter mutates.

## AudioOccluder

The acoustic material of the colliders on its entity, or of a body's colliders when on the body's entity: how much of a sound passing through them is heard, and how muffled.

### AudioOccluder.LowPass

`number`

A Custom material's muffling: the low-pass cutoff in Hz of a sound through it; 0 none.

All modes; Runtime|Test; pure/read; setter mutates.

### AudioOccluder.Material

`AudioOccluderMaterial`

The material's preset; Custom uses Transmission and LowPass.

All modes; Runtime|Test; pure/read; setter mutates.

### AudioOccluder.Transmission

`number`

A Custom material's level through one crossing (0 blocks, 1 lets all through).

All modes; Runtime|Test; pure/read; setter mutates.

## AudioOcclusion

Whether its AudioSource is heard through walls, over the project's Audio.Occlusion.Enabled.

### AudioOcclusion.Occluded

`boolean`

Whether the source is occluded by walls and heard through portals: false plays it unoccluded whatever the project says, true occludes it where the project leaves occlusion off.

All modes; Runtime|Test; pure/read; setter mutates.

## AudioPortal

An opening between two AudioRooms on a doorway's or a window's frame (never its moving leaf): sound in one room is heard in the other through it, as open as Openness.

### AudioPortal.HalfExtents

`vector`

The opening's half width (X), half height (Y) and half depth (Z, through the wall), in metres; its rooms lie beyond its depth along Z.

All modes; Runtime|Test; pure/read; setter mutates.

### AudioPortal.Openness

`number`

How open it is, the level it lets through (0 closed, 1 wide open): a door's script writes it as the leaf swings.

All modes; Runtime|Test; pure/read; setter mutates.

## AudioReverbZone

A space whose reverb the listener hears inside it, blended at its edges.

### AudioReverbZone.BlendDistance

`number`

How far inside its surface the zone's reverb fades in, in metres: fully heard deeper in, not at all outside.

All modes; Runtime|Test; pure/read; setter mutates.

### AudioReverbZone.Damping

`number`

A Custom zone's damping: how fast its echo loses its highs (0 to 1).

All modes; Runtime|Test; pure/read; setter mutates.

### AudioReverbZone.HalfExtents

`vector`

A box's half sizes along the entity's axes, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### AudioReverbZone.Preset

`AudioReverbPreset`

The reverb the zone stands for; Custom uses RoomSize, Damping, Width and Wet.

All modes; Runtime|Test; pure/read; setter mutates.

### AudioReverbZone.Priority

`number`

The order of overlapping zones, the highest first: a zone the listener is fully inside wins over lower ones.

All modes; Runtime|Test; pure/read; setter mutates.

### AudioReverbZone.Radius

`number`

A sphere's radius in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### AudioReverbZone.RoomSize

`number`

A Custom zone's room size: how long its echo lasts (0 to 1).

All modes; Runtime|Test; pure/read; setter mutates.

### AudioReverbZone.Shape

`AudioZoneShape`

The zone's volume.

All modes; Runtime|Test; pure/read; setter mutates.

### AudioReverbZone.Wet

`number`

A Custom zone's echo level (0 to 1).

All modes; Runtime|Test; pure/read; setter mutates.

### AudioReverbZone.Width

`number`

A Custom zone's stereo width (0 to 1).

All modes; Runtime|Test; pure/read; setter mutates.

## AudioRoom

A room of sound through walls: a box a sound in another room reaches only through open AudioPortals (or through the walls).

### AudioRoom.HalfExtents

`vector`

The room's half sizes along the entity's axes, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### AudioRoom.Outdoor

`boolean`

Whether the room is open air (a yard, a street): between two outdoor points a sound bends round what stands between them, never quieter than the project's Diffraction.

All modes; Runtime|Test; pure/read; setter mutates.

### AudioRoom.Priority

`number`

The order of overlapping rooms, the highest first: a cellar under a hall takes the points of both.

All modes; Runtime|Test; pure/read; setter mutates.

## AudioSource

Plays an audio clip, optionally positioned at the entity.

### AudioSource.Attenuation

`Attenuation`

The distance attenuation model of a spatial sound.

All modes; Runtime|Test; pure/read; setter mutates.

### AudioSource.Clip

`AssetRef?`

The audio clip to play; null plays nothing.

All modes; Runtime|Test; pure/read; setter mutates.

### AudioSource.DopplerFactor

`number`

The strength of the Doppler pitch shift (0 disables it).

All modes; Runtime|Test; pure/read; setter mutates.

### AudioSource.Group

`AudioGroup`

The mixer group the sound plays in.

All modes; Runtime|Test; pure/read; setter mutates.

### AudioSource.IsPlaying

`(self: AudioSource) -> boolean`

Whether this source owns an unpaused voice.

All modes; Runtime|Test; pure/read.

### AudioSource.Loop

`boolean`

Whether the clip restarts when it ends.

All modes; Runtime|Test; pure/read; setter mutates.

### AudioSource.MaxDistance

`number`

The distance beyond which the sound stops getting quieter, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### AudioSource.MinDistance

`number`

The distance within which the sound plays at full volume, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### AudioSource.Pause

`(self: AudioSource) -> ()`

Pause this source without losing its cursor.

All modes; Runtime|Test; mutates.

### AudioSource.Pitch

`number`

The playback speed and pitch multiplier (1 is unchanged).

All modes; Runtime|Test; pure/read; setter mutates.

### AudioSource.Play

`(self: AudioSource, offset: number?) -> ()`

Start or restart this active source; offset, in seconds (0 to 3600), starts it that far into its clip (modulo the clip for a looping source; past a once-played clip's end it plays nothing), over its AudioSourceEffects' StartOffset and RandomStartOffset.

All modes; Runtime|Test; mutates.

### AudioSource.PlayOnStart

`boolean`

Whether the clip starts playing when the play session starts.

All modes; Runtime|Test; pure/read; setter mutates.

### AudioSource.Resume

`(self: AudioSource) -> ()`

Resume this active source's paused voice.

All modes; Runtime|Test; mutates.

### AudioSource.Rolloff

`number`

How quickly the attenuation model falls off (1 is the model's own rate).

All modes; Runtime|Test; pure/read; setter mutates.

### AudioSource.Spatial

`boolean`

Whether the sound is positioned at the entity and attenuated with distance.

All modes; Runtime|Test; pure/read; setter mutates.

### AudioSource.Stop

`(self: AudioSource) -> ()`

Release this source's voice.

All modes; Runtime|Test; mutates.

### AudioSource.Volume

`number`

The linear volume multiplier (1 is the clip's own level).

All modes; Runtime|Test; pure/read; setter mutates.

## AudioSourceEffects

Filters an AudioSource's voice, scales its reverb send and chooses where in its clip it starts.

### AudioSourceEffects.HighPass

`number`

The high-pass filter's cutoff in Hz, which thins the sound below it (a radio); 0 is off.

All modes; Runtime|Test; pure/read; setter mutates.

### AudioSourceEffects.LowPass

`number`

The low-pass filter's cutoff in Hz, which muffles the sound above it (a distant engine, behind a wall); 0 is off.

All modes; Runtime|Test; pure/read; setter mutates.

### AudioSourceEffects.RandomStartOffset

`boolean`

Whether the sound starts at a frame of its clip picked from the entity's id and the clip instead of StartOffset, so copies of one loop never play in phase; the same frame in every session.

All modes; Runtime|Test; pure/read; setter mutates.

### AudioSourceEffects.ReverbSend

`number`

How much of the sound reaches the listener's reverb, a multiplier of its group's send (0 keeps it dry).

All modes; Runtime|Test; pure/read; setter mutates.

### AudioSourceEffects.StartOffset

`number`

Where in its clip the sound starts, in seconds (modulo the clip for a loop).

All modes; Runtime|Test; pure/read; setter mutates.

## Behaviour

Optional behaviour lifecycle callbacks in execution order and canonical entity order.

### Behaviour.OnAnimationEvent

`(self: ScriptInstance, event: AnimationEvent) -> ()`

Called in the fixed step for each event an Animator layer's time passes on this entity, after every Animator of the tick was posed, in layer and firing order.

All modes; Runtime|Test; mutates.

### Behaviour.OnCollisionEnter

`(self: ScriptInstance, other: Entity, contact: CollisionContact) -> ()`

Called when a collision begins, with the other entity and contact.

All modes; Runtime|Test; mutates.

### Behaviour.OnCollisionEnter2D

`(self: ScriptInstance, other: Entity, contact: CollisionContact) -> ()`

Called when a 2D collision begins, with the other entity and the contact in the XY plane.

All modes; Runtime|Test; mutates.

### Behaviour.OnCollisionExit

`(self: ScriptInstance, other: Entity) -> ()`

Called when the corresponding collision or trigger transition occurs.

All modes; Runtime|Test; mutates.

### Behaviour.OnCollisionExit2D

`(self: ScriptInstance, other: Entity) -> ()`

Called when the corresponding 2D collision or trigger transition occurs.

All modes; Runtime|Test; mutates.

### Behaviour.OnCreate

`(self: ScriptInstance) -> ()`

Called once when the instance is created: for a scene's entities when the session or a Scene.Load or Scene.Reload starts the scene, for a spawned entity before Scene.CreateEntity or Scene.Instantiate returns.

All modes; Runtime|Test; mutates.

### Behaviour.OnDestroy

`(self: ScriptInstance) -> ()`

Called at the corresponding lifecycle transition.

All modes; Runtime|Test; mutates.

### Behaviour.OnDisable

`(self: ScriptInstance) -> ()`

Called at the corresponding lifecycle transition.

All modes; Runtime|Test; mutates.

### Behaviour.OnEnable

`(self: ScriptInstance) -> ()`

Called at the corresponding lifecycle transition.

All modes; Runtime|Test; mutates.

### Behaviour.OnFixedUpdate

`(self: ScriptInstance, dt: number) -> ()`

Called for the current fixed, presentation or late presentation phase.

All modes; Runtime|Test; mutates.

### Behaviour.OnHotReload

`(self: ScriptInstance) -> ()`

Called after the class is replaced while instance state survives.

EditorOnly; Runtime|Test; mutates.

### Behaviour.OnJointBreak

`(self: ScriptInstance, force: number, torque: number) -> ()`

Called in the fixed step when this entity's joint (any of the twelve joint components; a GearJoint or RackAndPinionJoint that slips) breaks, after the physics step's collision and trigger callbacks, with the force (N) and torque (N m) of the last collision step that broke it; Broken is true by then.

All modes; Runtime|Test; mutates.

### Behaviour.OnLateUpdate

`(self: ScriptInstance, dt: number) -> ()`

Called for the current fixed, presentation or late presentation phase.

All modes; Runtime|Test; mutates.

### Behaviour.OnLocaleChanged

`(self: ScriptInstance, locale: string, previous: string) -> ()`

Called when Loc.SetLocale changes the session's locale, before that call returns: on every started, enabled behaviour that defines it, the caller's own included, in execution order, whether or not the world is paused (redraw texts here). Loc.SetLocale raises inside it. A new scene's behaviours after Scene.Load or Scene.Reload start in the locale without it.

All modes; Runtime|Test; mutates.

### Behaviour.OnNavPassageChanged

`(self: ScriptInstance, passage: Entity, open: boolean) -> ()`

Called in Play in the fixed step's NavigationAgents phase when a NavPassage's open state or key changes (a script's write, a Box NavObstacle that covers or uncovers a ClosedByObstacles passage), before the crowd moves: on every started, enabled behaviour that defines it, in execution order, each change in the passage table's order; the queries already see the new state (re-plan a path that crosses it here). Never while the world is paused, and not for the state a session starts with.

All modes; Runtime|Test; mutates.

### Behaviour.OnRopeBreak

`(self: ScriptInstance, tension: number) -> ()`

Called in the fixed step when this entity's Rope lets go of its connected end above its BreakForce, after the physics step's joint breaks, with the span tension (N) it broke at; Broken is true by then and the cable hangs from its start.

All modes; Runtime|Test; mutates.

### Behaviour.OnStart

`(self: ScriptInstance) -> ()`

Called once before the instance's first update, in a start flush: for a scene's entities after every OnCreate when the session or a Scene.Load or Scene.Reload starts the scene; for an entity created during the session at the next fixed step's start flush, before that tick's OnFixedUpdate (or in the running start flush, when an OnStart, or an OnCreate run by a start flush or a scene's startup, creates it), never in the frame phase, so it reads the tick's input and fixed delta whatever the frame rate. Its physics bodies exist from then on. While no tick runs (time scale 0) an entity created meanwhile gets no OnStart, and so no OnUpdate, until the first tick after the scale returns.

All modes; Runtime|Test; mutates.

### Behaviour.OnSubSceneLoaded

`(self: ScriptInstance) -> ()`

Called on this SubScene anchor's behaviours in the fixed step whose SubScenes phase placed its island (or at the start, for a start island), after the island's OnStart and with its bodies made, before that tick's OnFixedUpdate, in canonical order of the anchors.

All modes; Runtime|Test; mutates.

### Behaviour.OnSubSceneUnloaded

`(self: ScriptInstance) -> ()`

Called on this SubScene anchor's behaviours in the fixed step whose SubScenes phase destroyed its island, before the island's OnDestroy at that tick's destroy flush, in canonical order of the anchors.

All modes; Runtime|Test; mutates.

### Behaviour.OnTriggerEnter

`(self: ScriptInstance, other: Entity) -> ()`

Called when the corresponding collision or trigger transition occurs.

All modes; Runtime|Test; mutates.

### Behaviour.OnTriggerEnter2D

`(self: ScriptInstance, other: Entity) -> ()`

Called when the corresponding 2D collision or trigger transition occurs.

All modes; Runtime|Test; mutates.

### Behaviour.OnTriggerExit

`(self: ScriptInstance, other: Entity) -> ()`

Called when the corresponding collision or trigger transition occurs.

All modes; Runtime|Test; mutates.

### Behaviour.OnTriggerExit2D

`(self: ScriptInstance, other: Entity) -> ()`

Called when the corresponding 2D collision or trigger transition occurs.

All modes; Runtime|Test; mutates.

### Behaviour.OnUiCancel

`(self: ScriptInstance, element: Entity) -> boolean?`

Called when Cancel is pressed, at the focused UI element (or the last canvas when none is focused); bubbles like OnUiClick.

All modes; Runtime|Test; mutates.

### Behaviour.OnUiClick

`(self: ScriptInstance, element: Entity) -> boolean?`

Called when a UI button is clicked or submitted, at its entity, then bubbling to its ancestors; return true to stop it.

All modes; Runtime|Test; mutates.

### Behaviour.OnUiFocus

`(self: ScriptInstance, element: Entity, focused: boolean) -> boolean?`

Called when a UI element gains (true) or loses (false) keyboard and gamepad focus; bubbles like OnUiClick.

All modes; Runtime|Test; mutates.

### Behaviour.OnUiHover

`(self: ScriptInstance, element: Entity, hovered: boolean) -> boolean?`

Called when the pointer enters (true) or leaves (false) an interactable UI widget; bubbles like OnUiClick.

All modes; Runtime|Test; mutates.

### Behaviour.OnUiScroll

`(self: ScriptInstance, element: Entity, position: vector) -> boolean?`

Called when interaction scrolls a UI scroll view, with its new ScrollPosition (x, y, 0); bubbles like OnUiClick.

All modes; Runtime|Test; mutates.

### Behaviour.OnUiSubmit

`(self: ScriptInstance, element: Entity, text: string) -> boolean?`

Called when Enter (or Submit) is pressed while a UI text input has focus, with its text; bubbles like OnUiClick.

All modes; Runtime|Test; mutates.

### Behaviour.OnUiTextChanged

`(self: ScriptInstance, element: Entity, text: string) -> boolean?`

Called when typing or an editing key changes a UI text input's Text, with its new text; bubbles like OnUiClick.

All modes; Runtime|Test; mutates.

### Behaviour.OnUiValueChanged

`(self: ScriptInstance, element: Entity, value: boolean | number) -> boolean?`

Called when interaction changes a UI toggle's IsOn (a boolean) or a UI slider's Value (a number); bubbles like OnUiClick.

All modes; Runtime|Test; mutates.

### Behaviour.OnUpdate

`(self: ScriptInstance, dt: number) -> ()`

Called for the current fixed, presentation or late presentation phase.

All modes; Runtime|Test; mutates.

## BoneAttachment

Places the entity on a joint of the Animator's Skeleton (a bone), the Animator being the nearest one above the entity, each fixed step after the pose is sampled; the entity and its children draw with the skin.

### BoneAttachment.Bone

`string`

The name of a joint of the Animator's Skeleton (a bone), matched exactly as Animator:GetJointTransform matches it; empty attaches to nothing. A value a script writes holds at most 4096 bytes of text.

All modes; Runtime|Test; pure/read; setter mutates.

### BoneAttachment.Offset

`vector`

The entity's position relative to the joint it attaches to, a joint of the Animator's Skeleton (a bone), in metres along the joint's axes, in the Animator entity's units.

All modes; Runtime|Test; pure/read; setter mutates.

### BoneAttachment.Rotation

`Quat`

The entity's rotation relative to the joint it attaches to, a joint of the Animator's Skeleton (a bone): a unit quaternion.

All modes; Runtime|Test; pure/read; setter mutates.

## BoxCollider

A box-shaped collider in the entity's space.

### BoxCollider.HalfExtents

`vector`

Half the box's size along each local axis, in metres; at least 1 mm.

All modes; Runtime|Test; pure/read; setter mutates.

### BoxCollider.IsTrigger

`boolean`

Whether the collider only detects overlaps instead of colliding.

All modes; Runtime|Test; pure/read; setter mutates.

### BoxCollider.Offset

`vector`

The box centre relative to the entity, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### BoxCollider.Rotation

`Quat`

The box rotation relative to the entity: a unit quaternion.

All modes; Runtime|Test; pure/read; setter mutates.

## BoxCollider2D

A rectangle collider in the entity's XY plane.

### BoxCollider2D.Angle

`number`

The rectangle's rotation about the entity's Z axis, counter-clockwise, in degrees.

All modes; Runtime|Test; pure/read; setter mutates.

### BoxCollider2D.HalfExtents

`vector`

Half the rectangle's size along local X and Y; at least 1 mm.

All modes; Runtime|Test; pure/read; setter mutates.

### BoxCollider2D.IsTrigger

`boolean`

Whether the collider only detects overlaps instead of colliding.

All modes; Runtime|Test; pure/read; setter mutates.

### BoxCollider2D.Offset

`vector`

The rectangle's centre relative to the entity, in its XY plane.

All modes; Runtime|Test; pure/read; setter mutates.

## Buoyancy

Floats the Dynamic body of the entity's RigidBody on water: each solid collider is submerged against the surface under it, with the water's density and drag.

### Buoyancy.AngularDrag

`number`

The water's drag on the body's turning (Jolt's angular drag coefficient).

All modes; Runtime|Test; pure/read; setter mutates.

### Buoyancy.BuoyancyScale

`number`

Multiplies the buoyant force: 1 is physical, 0 none.

All modes; Runtime|Test; pure/read; setter mutates.

### Buoyancy.LinearDrag

`number`

The water's drag on the body's motion relative to the water (Jolt's linear drag coefficient).

All modes; Runtime|Test; pure/read; setter mutates.

### Buoyancy.Water

`Entity?`

The entity whose Water floats the body (a Rectangle only within its footprint and volume); null takes, per collider, the water that holds its centre.

All modes; Runtime|Test; pure/read; setter mutates.

## Camera

Renders the scene from the entity, looking down its local -Z axis.

### Camera.Clear

`ClearMode`

What the camera draws behind the scene.

All modes; Runtime|Test; pure/read; setter mutates.

### Camera.ClearColor

`Color`

The linear background colour when Clear is Color.

All modes; Runtime|Test; pure/read; setter mutates.

### Camera.FarClip

`number`

The far clipping distance, in metres; beyond it nothing is drawn or culled in.

All modes; Runtime|Test; pure/read; setter mutates.

### Camera.NearClip

`number`

The near clipping distance, in metres; below FarClip.

All modes; Runtime|Test; pure/read; setter mutates.

### Camera.OrthographicSize

`number`

Half the visible height of the orthographic projection, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### Camera.Primary

`boolean`

Whether this is the scene's primary camera (exactly one active camera should be); a camera with a CameraTarget never renders the game view.

All modes; Runtime|Test; pure/read; setter mutates.

### Camera.Projection

`ProjectionType`

Perspective or orthographic projection.

All modes; Runtime|Test; pure/read; setter mutates.

### Camera.ScreenToWorldRay

`(self: Camera, x: number, y: number) -> (vector, vector)`

Ray through a viewport pixel center, origin top-left, using the rendered camera pose; under a PixelPerfectCamera through its snapped reference view and the output mapping.

All modes; Runtime|Test; pure/read.

### Camera.ScreenToWorldRayFrom

`(self: Camera, x: number, y: number, position: vector, rotation: Quat) -> (vector, vector)`

Ray through a viewport pixel center, origin top-left, from the camera pose given (a finite position and a rotation, normalized) instead of the rendered one, so gameplay can aim in the fixed step from a pose it keeps there; the camera's projection and the session's view size as ScreenToWorldRay's, under a PixelPerfectCamera through the given position's snapped reference view.

All modes; Runtime|Test; pure/read.

### Camera.VerticalFov

`number`

The vertical field of view of the perspective projection, in degrees.

All modes; Runtime|Test; pure/read; setter mutates.

### Camera.WorldToScreen

`(self: Camera, point: vector) -> vector`

Project to top-left pixel coordinates and reverse-Z depth using the rendered camera pose; under a PixelPerfectCamera through its snapped reference view and the output mapping.

All modes; Runtime|Test; pure/read.

## CameraLayers

The render layers the entity's camera draws; a camera without one draws every layer.

### CameraLayers.Layers

`{string}`

Names of the project's RenderLayers the camera draws, at most 32; an undeclared name adds none (RENDER_LAYER_UNKNOWN), so an empty list, or one of undeclared names, draws nothing. A value a script writes holds at most 4096 bytes of text.

All modes; Runtime|Test; pure/read; setter mutates.

## CameraLens

The entity's camera lens: depth of field and a vignette, drawn in the views its camera renders.

### CameraLens.DepthOfField

`boolean`

Whether what lies nearer or farther than FocusDistance is blurred (a perspective camera only, RENDER_CAMERA_LENS_IGNORED).

All modes; Runtime|Test; pure/read; setter mutates.

### CameraLens.FStop

`number`

The aperture's f-number: a smaller one blurs more, as a real lens's does at the camera's field of view.

All modes; Runtime|Test; pure/read; setter mutates.

### CameraLens.FocusDistance

`number`

The distance in sharp focus, in metres; set it from a raycast in OnFixedUpdate to focus on what the camera looks at.

All modes; Runtime|Test; pure/read; setter mutates.

### CameraLens.MaxBlur

`number`

The largest blur radius, in pixels of a 1080-pixel-high image (scaled with the view).

All modes; Runtime|Test; pure/read; setter mutates.

### CameraLens.Quality

`DepthOfFieldQuality`

How many taps the blur gathers.

All modes; Runtime|Test; pure/read; setter mutates.

### CameraLens.VignetteIntensity

`number`

How much the corners darken, from 0 (no vignette) to 1 (black).

All modes; Runtime|Test; pure/read; setter mutates.

### CameraLens.VignetteSmoothness

`number`

How far from the corners the darkening starts, as a share of the centre-to-corner distance.

All modes; Runtime|Test; pure/read; setter mutates.

## CameraTarget

Renders the entity's camera into a texture view that UI raw images show, instead of the game view.

### CameraTarget.Height

`number`

The texture view's height in pixels.

All modes; Runtime|Test; pure/read; setter mutates.

### CameraTarget.Path

`CameraTargetPath`

How the texture view is post-processed: Simple (cheap) or Full (its own TAA, exposure and shadows).

All modes; Runtime|Test; pure/read; setter mutates.

### CameraTarget.UpdateInterval

`number`

Renders on every Nth render of the view that shows it (4 at 60 frames a second is 15 a second); between renders its raw images show its last image.

All modes; Runtime|Test; pure/read; setter mutates.

### CameraTarget.Width

`number`

The texture view's width in pixels.

All modes; Runtime|Test; pure/read; setter mutates.

## CapsuleCollider

A capsule-shaped collider along the local Y axis.

### CapsuleCollider.HalfHeight

`number`

Half the height of the cylinder between the hemispheres, in metres; at least 1 mm.

All modes; Runtime|Test; pure/read; setter mutates.

### CapsuleCollider.IsTrigger

`boolean`

Whether the collider only detects overlaps instead of colliding.

All modes; Runtime|Test; pure/read; setter mutates.

### CapsuleCollider.Offset

`vector`

The capsule centre relative to the entity, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### CapsuleCollider.Radius

`number`

The radius of the capsule's hemispheres and cylinder, in metres; at least 1 mm.

All modes; Runtime|Test; pure/read; setter mutates.

### CapsuleCollider.Rotation

`Quat`

The capsule rotation relative to the entity: a unit quaternion.

All modes; Runtime|Test; pure/read; setter mutates.

## CharacterController

Moves the entity as a walking character that climbs steps and slopes and collides with the world.

### CharacterController.GetGroundCollider

`(self: CharacterController) -> Entity?`

The collider entity the last update stood on (another character's entity when it stood on one), or nil while not grounded or when that entity is disabled or destroyed; Physics.GetSurface reads its friction and surface velocity.

All modes; Runtime|Test; pure/read.

### CharacterController.GetGroundNormal

`(self: CharacterController) -> vector`

Ground normal from the last update; straight up until a controller added this tick has its character, at the next physics step.

All modes; Runtime|Test; pure/read.

### CharacterController.GetGroundSurface

`(self: CharacterController) -> SurfaceInfo?`

The surface the last update stood on, as Physics.GetSurface(self:GetGroundCollider()) reads it, and on a terrain whose layers name surfaces the layer of the cell underfoot (its Layer and Name: a footstep's sound); nil while not grounded or when the ground is disabled or destroyed.

All modes; Runtime|Test; pure/read.

### CharacterController.GetRideBody

`(self: CharacterController) -> Entity?`

The entity whose body the character rode in its last physics step, or nil when it rode none or that entity is disabled or destroyed.

All modes; Runtime|Test; pure/read.

### CharacterController.GetSqueezingBody

`(self: CharacterController) -> Entity?`

The owner of the body that squeezed the character in its last update (the one with the lowest body handle when several did, a deterministic choice), or nil while it is not squeezed or that entity is disabled or destroyed.

All modes; Runtime|Test; pure/read.

### CharacterController.GetVelocity

`(self: CharacterController) -> vector`

The velocity the last update asked for (its step velocity), not the distance it covered; off the ground, without its part into a steep face the character touches, which the update drops.

All modes; Runtime|Test; pure/read.

### CharacterController.GravityFactor

`number`

The multiplier of the project's gravity for the character.

All modes; Runtime|Test; pure/read; setter mutates.

### CharacterController.Height

`number`

The character's total height, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### CharacterController.InheritGroundVelocity

`boolean`

While grounded, the character also moves with the horizontal velocity of what it stands on, so a moving platform carries it; a Dynamic platform lighter than the character never does. A ColliderSurface's SurfaceVelocity carries it either way.

All modes; Runtime|Test; pure/read; setter mutates.

### CharacterController.IsGrounded

`(self: CharacterController) -> boolean`

Whether the last character update found supporting ground; false (in the air) until a controller added this tick has its character, at the next physics step.

All modes; Runtime|Test; pure/read.

### CharacterController.IsSqueezed

`(self: CharacterController) -> boolean`

Whether the last character update found the character squeezed: a Kinematic body, or a Dynamic one not lighter than it, pushing it while something else holds it (a press onto the floor, a piston against a wall). Read in the next fixed update; the engine makes no escape and deals no damage.

All modes; Runtime|Test; pure/read.

### CharacterController.Layer

`string`

Physics layer name from project settings. A value a script writes holds at most 4096 bytes of text.

All modes; Runtime|Test; pure/read; setter mutates.

### CharacterController.Mass

`number`

The character's mass in kilograms, used when it pushes bodies; a Dynamic body lighter than it supports the character where it stands on it, and never pushes, launches or carries it. The character pushes such a body aside rather than climb it, unless joints hold the body to the world or to a body that is not Dynamic: then it walks up and steps onto it as onto any ground.

All modes; Runtime|Test; pure/read; setter mutates.

### CharacterController.MaxSlopeAngle

`number`

The steepest slope the character can walk up, in degrees.

All modes; Runtime|Test; pure/read; setter mutates.

### CharacterController.Move

`(self: CharacterController, velocity: vector) -> ()`

Supply desired velocity for the next fixed character update; a controller added this tick takes it in its character's first update, at the next physics step.

All modes; Runtime|Test; mutates.

### CharacterController.MoveFree

`(self: CharacterController, velocity: vector) -> ()`

Supply the velocity of the next fixed character update as a free move: in the air the character takes it whole, its vertical part included, with no gravity and no floor sticking (swimming, climbing, gliding); grounded as the update begins (on walkable ground and not leaving it faster than 0.1 m/s) it is Move. Call it every OnFixedUpdate; the last Move or MoveFree of a tick wins.

All modes; Runtime|Test; mutates.

### CharacterController.Radius

`number`

The radius of the character's capsule, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### CharacterController.RideGround

`boolean`

While grounded on a Kinematic body, a Dynamic body at least as heavy as the character, or a lighter one that joints or the water hold, the character rides it: each physics step moves and turns it with the body, and after a jump or a step off it keeps the body's velocity until it lands. InheritGroundVelocity adds nothing while it rides.

All modes; Runtime|Test; pure/read; setter mutates.

### CharacterController.StepHeight

`number`

The highest step the character climbs without jumping, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

## CircleCollider2D

A circle collider in the entity's XY plane.

### CircleCollider2D.IsTrigger

`boolean`

Whether the collider only detects overlaps instead of colliding.

All modes; Runtime|Test; pure/read; setter mutates.

### CircleCollider2D.Offset

`vector`

The circle's centre relative to the entity, in its XY plane.

All modes; Runtime|Test; pure/read; setter mutates.

### CircleCollider2D.Radius

`number`

The circle's radius; at least 1 mm.

All modes; Runtime|Test; pure/read; setter mutates.

## ColliderSurface

The surface of the solid colliders on this entity: their own friction and restitution, and a velocity that carries what touches them (a conveyor belt).

### ColliderSurface.Friction

`number`

The friction coefficient of contacts with this entity's colliders, used instead of their body's; a contact uses the geometric mean of its two sides' values (0.02 is polished ice).

All modes; Runtime|Test; pure/read; setter mutates.

### ColliderSurface.Restitution

`number`

The bounciness of contacts with this entity's colliders, used instead of their body's, from no bounce (0) to elastic (1); a contact uses the larger of its two sides' values.

All modes; Runtime|Test; pure/read; setter mutates.

### ColliderSurface.SurfaceVelocity

`vector`

The velocity this entity's colliders' surface moves at while the body stays still, in metres per second along the entity's own axes (its rotation, never its scale): a body resting on it is carried by friction, and a grounded character whatever its InheritGroundVelocity, each by its part along the surface alone (a part off the surface lifts and presses nothing). A write takes effect at the next physics step without rebuilding the body, so a belt can stop, reverse or speed up at any tick.

All modes; Runtime|Test; pure/read; setter mutates.

## Color

A local linear RGBA float value. Channels are finite and unclamped, allowing HDR values.

### Color.FromHex

`(hex: string) -> Color`

Reads #RRGGBB or #RRGGBBAA, case-insensitively, as linear channel bytes divided by 255; absent alpha is one.

All modes; LoadTime|Runtime|Test; pure/read.

### Color.Lerp

`(a: Color, b: Color, t: number) -> Color`

Interpolates all four linear channels with t clamped to [0, 1], producing a new color.

All modes; LoadTime|Runtime|Test; pure/read.

### Color.New

`(r: number, g: number, b: number, a: number?) -> Color`

Creates a linear color; alpha defaults to one. Channels must fit finite engine floats.

All modes; LoadTime|Runtime|Test; pure/read.

### Color.__eq

`(self: Color, other: Color) -> boolean`

Compares the four channels exactly, like vector equality.

All modes; LoadTime|Runtime|Test; pure/read.

### Color.a

`number`

The local alpha channel, finite and unclamped.

All modes; LoadTime|Runtime|Test; pure/read; local setter.

### Color.b

`number`

The local linear blue channel, finite and unclamped.

All modes; LoadTime|Runtime|Test; pure/read; local setter.

### Color.g

`number`

The local linear green channel, finite and unclamped.

All modes; LoadTime|Runtime|Test; pure/read; local setter.

### Color.r

`number`

The local linear red channel, finite and unclamped.

All modes; LoadTime|Runtime|Test; pure/read; local setter.

## ConeJoint

A ball and socket whose axis stays within a cone of where the other body holds it, twisting freely, like a pendulum in a cone or a lamp on a chain.

### ConeJoint.Anchor

`vector`

The ball's centre in this entity's space, in metres (its scale applies).

All modes; Runtime|Test; pure/read; setter mutates.

### ConeJoint.Axis

`vector`

The cone's axis in this entity's space. Normalized when used; a zero axis makes the joint invalid.

All modes; Runtime|Test; pure/read; setter mutates.

### ConeJoint.BreakForce

`number`

The force, in newtons, beyond which the joint breaks, measured over the last collision step after each physics step; 0 never breaks.

All modes; Runtime|Test; pure/read; setter mutates.

### ConeJoint.BreakTorque

`number`

The torque, in newton metres, beyond which the joint breaks, measured as BreakForce is; 0 never breaks.

All modes; Runtime|Test; pure/read; setter mutates.

### ConeJoint.Broken

`boolean`

Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until Broken is set false again, which mends it where it was first made.

All modes; Runtime|Test; pure/read; setter mutates.

### ConeJoint.CollideConnected

`boolean`

Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into.

All modes; Runtime|Test; pure/read; setter mutates.

### ConeJoint.ConnectedBody

`Entity?`

The entity whose body this one is joined to: the body of the RigidBody at or above it, else the whole static body its own colliders belong to (an ancestor's, when the ancestor gathers them); null joins the body to the world.

All modes; Runtime|Test; pure/read; setter mutates.

### ConeJoint.GetAngle

`(self: ConeJoint) -> number`

The angle in degrees between the joint's Axis and where the other body holds it, after the last physics step (at most HalfConeAngle, up to the solver's correction).

All modes; Runtime|Test; pure/read.

### ConeJoint.GetForce

`(self: ConeJoint) -> number`

The force the joint applied over the last collision step of the last physics step, in newtons, as the break test measures it against BreakForce.

All modes; Runtime|Test; pure/read.

### ConeJoint.GetTorque

`(self: ConeJoint) -> number`

The torque the joint applied over the last collision step of the last physics step, in newton metres, as the break test measures it against BreakTorque.

All modes; Runtime|Test; pure/read.

### ConeJoint.HalfConeAngle

`number`

The most the axis swings from where the other body holds it, in degrees.

All modes; Runtime|Test; pure/read; setter mutates.

### ConeJoint.PositionSteps

`number`

The joint's solver position steps: 0 is the world's 2; more corrects its drift harder.

All modes; Runtime|Test; pure/read; setter mutates.

### ConeJoint.VelocitySteps

`number`

The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear train firmer, at a cost for its whole island (an island takes the largest of its joints').

All modes; Runtime|Test; pure/read; setter mutates.

## Decal

Projects a Material onto the meshes and terrains inside a box below the entity (along its -Y), fading by angle and distance; receivers tagged NoDecals, and their children, take none. Presentation only.

### Decal.AffectBaseColor

`boolean`

Whether the decal blends its material's base colour into the surface's.

All modes; Runtime|Test; pure/read; setter mutates.

### Decal.AffectEmissive

`boolean`

Whether the decal adds its material's emission to the surface.

All modes; Runtime|Test; pure/read; setter mutates.

### Decal.AffectNormal

`boolean`

Whether the decal blends its material's normal map into the surface's normal.

All modes; Runtime|Test; pure/read; setter mutates.

### Decal.AffectRoughness

`boolean`

Whether the decal blends its material's roughness and metallic into the surface's.

All modes; Runtime|Test; pure/read; setter mutates.

### Decal.AngleFadeEnd

`number`

The angle at and past which the decal is gone, in degrees.

All modes; Runtime|Test; pure/read; setter mutates.

### Decal.AngleFadeStart

`number`

The angle between a surface's normal and the projection's reverse (the entity's +Y) at which the decal starts to fade, in degrees; at most AngleFadeEnd.

All modes; Runtime|Test; pure/read; setter mutates.

### Decal.FadeDistanceEnd

`number`

The camera distance at and past which the decal is gone, in metres; 0 with Start 0: no distance fade.

All modes; Runtime|Test; pure/read; setter mutates.

### Decal.FadeDistanceStart

`number`

The camera distance at which the decal starts to fade, in metres; at most FadeDistanceEnd (both 0: no distance fade).

All modes; Runtime|Test; pure/read; setter mutates.

### Decal.Material

`AssetRef?`

The material projected: its base colour and alpha, normal, roughness, metallic and emission, with its factors and UV transform; a Mask material cuts at its AlphaCutoff. Null draws nothing.

All modes; Runtime|Test; pure/read; setter mutates.

### Decal.Opacity

`number`

Multiplies the material's alpha.

All modes; Runtime|Test; pure/read; setter mutates.

### Decal.Size

`vector`

The box in metres before the entity's scale: X and Z across the surface, Y the projection depth along the entity's -Y.

All modes; Runtime|Test; pure/read; setter mutates.

### Decal.SortOrder

`number`

The order overlapping decals blend in: higher blends later (on top); ties by entity, then placement.

All modes; Runtime|Test; pure/read; setter mutates.

## DecalSet

A ring of decals of one Material that scripts place at run time (DecalSet:Place) for tracks and footprints: past Capacity the oldest is recycled, each fades in and out by its age on the world's clock. Presentation only: the placements are never saved or hashed.

### DecalSet.AffectBaseColor

`boolean`

Whether the decal blends its material's base colour into the surface's.

All modes; Runtime|Test; pure/read; setter mutates.

### DecalSet.AffectEmissive

`boolean`

Whether the decal adds its material's emission to the surface.

All modes; Runtime|Test; pure/read; setter mutates.

### DecalSet.AffectNormal

`boolean`

Whether the decal blends its material's normal map into the surface's normal.

All modes; Runtime|Test; pure/read; setter mutates.

### DecalSet.AffectRoughness

`boolean`

Whether the decal blends its material's roughness and metallic into the surface's.

All modes; Runtime|Test; pure/read; setter mutates.

### DecalSet.AngleFadeEnd

`number`

The angle at and past which the decal is gone, in degrees.

All modes; Runtime|Test; pure/read; setter mutates.

### DecalSet.AngleFadeStart

`number`

The angle between a surface's normal and the projection's reverse (the entity's +Y) at which the decal starts to fade, in degrees; at most AngleFadeEnd.

All modes; Runtime|Test; pure/read; setter mutates.

### DecalSet.Capacity

`number`

The most placements held; a placement past it recycles the oldest.

All modes; Runtime|Test; pure/read; setter mutates.

### DecalSet.Clear

`(self: DecalSet) -> ()`

Remove every placement of the set; serials go on from the last.

All modes; Runtime|Test; mutates.

### DecalSet.FadeDistanceEnd

`number`

The camera distance at and past which the decal is gone, in metres; 0 with Start 0: no distance fade.

All modes; Runtime|Test; pure/read; setter mutates.

### DecalSet.FadeDistanceStart

`number`

The camera distance at which the decal starts to fade, in metres; at most FadeDistanceEnd (both 0: no distance fade).

All modes; Runtime|Test; pure/read; setter mutates.

### DecalSet.FadeInTime

`number`

How long a new placement takes to fade in, in seconds.

All modes; Runtime|Test; pure/read; setter mutates.

### DecalSet.FadeOutTime

`number`

How long a placement fades out before its Lifetime ends, in seconds.

All modes; Runtime|Test; pure/read; setter mutates.

### DecalSet.GetCount

`(self: DecalSet) -> number`

Read the placements alive at the world's time (Time.GetTime): those placed and not yet past the set's Lifetime, at most Capacity.

All modes; Runtime|Test; pure/read.

### DecalSet.Lifetime

`number`

How long a placement lives on the world's clock, in seconds; 0 keeps it until recycled or cleared.

All modes; Runtime|Test; pure/read; setter mutates.

### DecalSet.Material

`AssetRef?`

The material every placement projects, as a Decal's. Null draws nothing.

All modes; Runtime|Test; pure/read; setter mutates.

### DecalSet.Opacity

`number`

Multiplies every placement's opacity.

All modes; Runtime|Test; pure/read; setter mutates.

### DecalSet.Place

`(self: DecalSet, position: vector, rotation: Quat?, size: vector?, opacity: number?) -> number`

Place a decal of the set at a world position, turned by rotation (none by default) so the box projects down its -Y, size metres across X and Z and deep along Y (the set's Size by default, each from 0.01 to 1000) and of opacity 0 to 1 (1 by default), at the world's time; returns its serial, counting from 1. Past Capacity it recycles the oldest. A non-finite input or a value outside its range raises an error. Decals are presentation, so the simulated state does not change; in a play session only.

All modes; Runtime|Test; mutates.

### DecalSet.RecycleFade

`number`

The oldest share of a full ring that fades out by rank, so the placement the next one recycles is already invisible; 0 fades none.

All modes; Runtime|Test; pure/read; setter mutates.

### DecalSet.Size

`vector`

The box of a placement that names none, in metres: X and Z across the surface, Y the projection depth.

All modes; Runtime|Test; pure/read; setter mutates.

### DecalSet.SortOrder

`number`

The order overlapping decals blend in: higher blends later (on top); ties by entity, then placement.

All modes; Runtime|Test; pure/read; setter mutates.

## DirectionalLight

A sun-like light shining down the entity's local -Z axis.

### DirectionalLight.CascadeCount

`number`

The number of shadow cascades, from 1 to 4.

All modes; Runtime|Test; pure/read; setter mutates.

### DirectionalLight.CascadeSplitLambda

`number`

The cascade split blend from uniform (0) to logarithmic (1).

All modes; Runtime|Test; pure/read; setter mutates.

### DirectionalLight.CastShadows

`boolean`

Whether the light casts cascaded soft shadows.

All modes; Runtime|Test; pure/read; setter mutates.

### DirectionalLight.Color

`Color`

The linear light colour.

All modes; Runtime|Test; pure/read; setter mutates.

### DirectionalLight.DepthBias

`number`

The shadow depth bias, in shadow-map texels.

All modes; Runtime|Test; pure/read; setter mutates.

### DirectionalLight.Intensity

`number`

The unitless brightness multiplied with Color.

All modes; Runtime|Test; pure/read; setter mutates.

### DirectionalLight.LightAngle

`number`

The angular diameter of the light source, in degrees; larger values soften shadow penumbrae.

All modes; Runtime|Test; pure/read; setter mutates.

### DirectionalLight.NormalBias

`number`

The shadow normal-offset bias, in shadow-map texels.

All modes; Runtime|Test; pure/read; setter mutates.

### DirectionalLight.ShadowDistance

`number`

How far from the camera shadows reach, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

## DistanceJoint

Keeps a point of the body of the RigidBody at or above the entity between a minimum and a maximum distance from a point of another body or of the world, like a rope, a chain link or a rod, with an optional spring and breaking.

### DistanceJoint.Anchor

`vector`

The joint's point in this entity's space, in metres (its scale applies).

All modes; Runtime|Test; pure/read; setter mutates.

### DistanceJoint.BreakForce

`number`

The force, in newtons, beyond which the joint breaks, measured over the last collision step after each physics step; 0 never breaks.

All modes; Runtime|Test; pure/read; setter mutates.

### DistanceJoint.Broken

`boolean`

Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until Broken is set false again, which mends it where it was first made.

All modes; Runtime|Test; pure/read; setter mutates.

### DistanceJoint.CollideConnected

`boolean`

Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into.

All modes; Runtime|Test; pure/read; setter mutates.

### DistanceJoint.ConnectedAnchor

`vector`

The other end's point in ConnectedBody's space, in metres (its scale applies); in world space when ConnectedBody is null.

All modes; Runtime|Test; pure/read; setter mutates.

### DistanceJoint.ConnectedBody

`Entity?`

The entity whose body this one is joined to: the body of the RigidBody at or above it, else the whole static body its own colliders belong to (an ancestor's, when the ancestor gathers them); null joins the body to the world.

All modes; Runtime|Test; pure/read; setter mutates.

### DistanceJoint.Damping

`number`

The damping ratio of the limits' spring: 0 oscillates, 1 is critically damped.

All modes; Runtime|Test; pure/read; setter mutates.

### DistanceJoint.Frequency

`number`

The frequency of the spring that softens the limits, in hertz: 0 is rigid, low values stretch like an elastic rope.

All modes; Runtime|Test; pure/read; setter mutates.

### DistanceJoint.GetDistance

`(self: DistanceJoint) -> number`

The distance in metres between the joint's two anchors after the last physics step.

All modes; Runtime|Test; pure/read.

### DistanceJoint.GetForce

`(self: DistanceJoint) -> number`

The force the joint applied over the last collision step of the last physics step, in newtons, as the break test measures it against BreakForce.

All modes; Runtime|Test; pure/read.

### DistanceJoint.MaxDistance

`number`

The longest the distance between the anchors gets, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### DistanceJoint.MinDistance

`number`

The shortest the distance between the anchors gets, in metres; above MaxDistance the joint is invalid.

All modes; Runtime|Test; pure/read; setter mutates.

### DistanceJoint.PositionSteps

`number`

The joint's solver position steps: 0 is the world's 2; more corrects its drift harder.

All modes; Runtime|Test; pure/read; setter mutates.

### DistanceJoint.VelocitySteps

`number`

The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear train firmer, at a cost for its whole island (an island takes the largest of its joints').

All modes; Runtime|Test; pure/read; setter mutates.

## Entity

A UUID and scene generation identifying an entity; no native address is exposed. After a Destroy, the entity's reads keep working until the destruction flush, while IsValid is false and its writes raise.

### Entity.AddComponent

`(self: Entity, name: string, values: {[string]: any}?) -> any`

Validate and add a component and return its proxy; Script instances are synchronized before returning, and nil is returned when the new Script's OnCreate destroyed the entity. Each value holds at most 4096 bytes of text (strings, map keys and Variant text together).

All modes; Runtime|Test; mutates.

### Entity.AddTag

`(self: Entity, tag: string) -> ()`

Add a nonempty tag of at most 256 bytes if absent; an entity carries at most 256 tags.

All modes; Runtime|Test; mutates.

### Entity.Animator

`Animator?`

The entity's Animator component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.AnimatorIk

`AnimatorIk?`

The entity's AnimatorIk component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.AudioListener

`AudioListener?`

The entity's AudioListener component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.AudioOccluder

`AudioOccluder?`

The entity's AudioOccluder component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.AudioOcclusion

`AudioOcclusion?`

The entity's AudioOcclusion component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.AudioPortal

`AudioPortal?`

The entity's AudioPortal component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.AudioReverbZone

`AudioReverbZone?`

The entity's AudioReverbZone component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.AudioRoom

`AudioRoom?`

The entity's AudioRoom component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.AudioSource

`AudioSource?`

The entity's AudioSource component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.AudioSourceEffects

`AudioSourceEffects?`

The entity's AudioSourceEffects component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.BoneAttachment

`BoneAttachment?`

The entity's BoneAttachment component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.BoxCollider

`BoxCollider?`

The entity's BoxCollider component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.BoxCollider2D

`BoxCollider2D?`

The entity's BoxCollider2D component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.Buoyancy

`Buoyancy?`

The entity's Buoyancy component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.Camera

`Camera?`

The entity's Camera component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.CameraLayers

`CameraLayers?`

The entity's CameraLayers component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.CameraLens

`CameraLens?`

The entity's CameraLens component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.CameraTarget

`CameraTarget?`

The entity's CameraTarget component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.CapsuleCollider

`CapsuleCollider?`

The entity's CapsuleCollider component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.CharacterController

`CharacterController?`

The entity's CharacterController component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.CircleCollider2D

`CircleCollider2D?`

The entity's CircleCollider2D component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.ColliderSurface

`ColliderSurface?`

The entity's ColliderSurface component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.ConeJoint

`ConeJoint?`

The entity's ConeJoint component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.Decal

`Decal?`

The entity's Decal component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.DecalSet

`DecalSet?`

The entity's DecalSet component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.Destroy

`(self: Entity) -> ()`

Mark this subtree for the normal destruction flush.

All modes; Runtime|Test; mutates.

### Entity.DirectionalLight

`DirectionalLight?`

The entity's DirectionalLight component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.DistanceJoint

`DistanceJoint?`

The entity's DistanceJoint component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.Environment

`Environment?`

The entity's Environment component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.FindChild

`(self: Entity, name: string, recursive: boolean?) -> Entity?`

Find the first exact child name in depth-first sibling order; recursive defaults false.

All modes; Runtime|Test; pure/read.

### Entity.FixedJoint

`FixedJoint?`

The entity's FixedJoint component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.Fog

`Fog?`

The entity's Fog component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.Foliage

`Foliage?`

The entity's Foliage component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.GearJoint

`GearJoint?`

The entity's GearJoint component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.GetChildren

`(self: Entity) -> {Entity}`

Copy the children in sibling order.

All modes; Runtime|Test; pure/read.

### Entity.GetComponent

`((self: Entity, name: "Transform") -> Transform?) & ((self: Entity, name: "Static") -> Static?) & ((self: Entity, name: "SubScene") -> SubScene?) & ((self: Entity, name: "MeshRenderer") -> MeshRenderer?) & ((self: Entity, name: "Camera") -> Camera?) & ((self: Entity, name: "CameraTarget") -> CameraTarget?) & ((self: Entity, name: "CameraLayers") -> CameraLayers?) & ((self: Entity, name: "CameraLens") -> CameraLens?) & ((self: Entity, name: "RenderLayer") -> RenderLayer?) & ((self: Entity, name: "DirectionalLight") -> DirectionalLight?) & ((self: Entity, name: "PointLight") -> PointLight?) & ((self: Entity, name: "SpotLight") -> SpotLight?) & ((self: Entity, name: "Environment") -> Environment?) & ((self: Entity, name: "Sky") -> Sky?) & ((self: Entity, name: "PostProcess") -> PostProcess?) & ((self: Entity, name: "Text") -> Text?) & ((self: Entity, name: "RigidBody") -> RigidBody?) & ((self: Entity, name: "BoxCollider") -> BoxCollider?) & ((self: Entity, name: "SphereCollider") -> SphereCollider?) & ((self: Entity, name: "CapsuleCollider") -> CapsuleCollider?) & ((self: Entity, name: "MeshCollider") -> MeshCollider?) & ((self: Entity, name: "CharacterController") -> CharacterController?) & ((self: Entity, name: "ColliderSurface") -> ColliderSurface?) & ((self: Entity, name: "MassProperties") -> MassProperties?) & ((self: Entity, name: "AudioSource") -> AudioSource?) & ((self: Entity, name: "AudioListener") -> AudioListener?) & ((self: Entity, name: "AudioSourceEffects") -> AudioSourceEffects?) & ((self: Entity, name: "AudioReverbZone") -> AudioReverbZone?) & ((self: Entity, name: "AudioOccluder") -> AudioOccluder?) & ((self: Entity, name: "AudioRoom") -> AudioRoom?) & ((self: Entity, name: "AudioPortal") -> AudioPortal?) & ((self: Entity, name: "AudioOcclusion") -> AudioOcclusion?) & ((self: Entity, name: "Script") -> Script?) & ((self: Entity, name: "SpriteRenderer") -> SpriteRenderer?) & ((self: Entity, name: "SpriteAnimator") -> SpriteAnimator?) & ((self: Entity, name: "PixelPerfectCamera") -> PixelPerfectCamera?) & ((self: Entity, name: "Light2D") -> Light2D?) & ((self: Entity, name: "TilemapRenderer") -> TilemapRenderer?) & ((self: Entity, name: "RigidBody2D") -> RigidBody2D?) & ((self: Entity, name: "BoxCollider2D") -> BoxCollider2D?) & ((self: Entity, name: "CircleCollider2D") -> CircleCollider2D?) & ((self: Entity, name: "PolygonCollider2D") -> PolygonCollider2D?) & ((self: Entity, name: "TilemapCollider") -> TilemapCollider?) & ((self: Entity, name: "UiCanvas") -> UiCanvas?) & ((self: Entity, name: "UiRect") -> UiRect?) & ((self: Entity, name: "UiRotation") -> UiRotation?) & ((self: Entity, name: "UiMask") -> UiMask?) & ((self: Entity, name: "UiImage") -> UiImage?) & ((self: Entity, name: "UiRawImage") -> UiRawImage?) & ((self: Entity, name: "UiText") -> UiText?) & ((self: Entity, name: "UiLayout") -> UiLayout?) & ((self: Entity, name: "UiLayoutElement") -> UiLayoutElement?) & ((self: Entity, name: "UiButton") -> UiButton?) & ((self: Entity, name: "UiToggle") -> UiToggle?) & ((self: Entity, name: "UiSlider") -> UiSlider?) & ((self: Entity, name: "UiScrollView") -> UiScrollView?) & ((self: Entity, name: "UiTextInput") -> UiTextInput?) & ((self: Entity, name: "Animator") -> Animator?) & ((self: Entity, name: "SkinnedMesh") -> SkinnedMesh?) & ((self: Entity, name: "BoneAttachment") -> BoneAttachment?) & ((self: Entity, name: "AnimatorIk") -> AnimatorIk?) & ((self: Entity, name: "ParticleEmitter") -> ParticleEmitter?) & ((self: Entity, name: "ParticleLook") -> ParticleLook?) & ((self: Entity, name: "Trail") -> Trail?) & ((self: Entity, name: "ParticleWorld") -> ParticleWorld?) & ((self: Entity, name: "IrradianceVolume") -> IrradianceVolume?) & ((self: Entity, name: "ReflectionProbe") -> ReflectionProbe?) & ((self: Entity, name: "PlanarReflection") -> PlanarReflection?) & ((self: Entity, name: "Terrain") -> Terrain?) & ((self: Entity, name: "TerrainCollider") -> TerrainCollider?) & ((self: Entity, name: "Foliage") -> Foliage?) & ((self: Entity, name: "MaterialParameters") -> MaterialParameters?) & ((self: Entity, name: "Fog") -> Fog?) & ((self: Entity, name: "VolumetricFog") -> VolumetricFog?) & ((self: Entity, name: "NavAgent") -> NavAgent?) & ((self: Entity, name: "NavObstacle") -> NavObstacle?) & ((self: Entity, name: "NavPassage") -> NavPassage?) & ((self: Entity, name: "NavAccess") -> NavAccess?) & ((self: Entity, name: "HingeJoint") -> HingeJoint?) & ((self: Entity, name: "SliderJoint") -> SliderJoint?) & ((self: Entity, name: "DistanceJoint") -> DistanceJoint?) & ((self: Entity, name: "FixedJoint") -> FixedJoint?) & ((self: Entity, name: "PointJoint") -> PointJoint?) & ((self: Entity, name: "SwingTwistJoint") -> SwingTwistJoint?) & ((self: Entity, name: "ConeJoint") -> ConeJoint?) & ((self: Entity, name: "SixDofJoint") -> SixDofJoint?) & ((self: Entity, name: "PathJoint") -> PathJoint?) & ((self: Entity, name: "PulleyJoint") -> PulleyJoint?) & ((self: Entity, name: "GearJoint") -> GearJoint?) & ((self: Entity, name: "RackAndPinionJoint") -> RackAndPinionJoint?) & ((self: Entity, name: "WheeledVehicle") -> WheeledVehicle?) & ((self: Entity, name: "VehicleWheel") -> VehicleWheel?) & ((self: Entity, name: "RenderDistance") -> RenderDistance?) & ((self: Entity, name: "Wind") -> Wind?) & ((self: Entity, name: "Water") -> Water?) & ((self: Entity, name: "Buoyancy") -> Buoyancy?) & ((self: Entity, name: "Decal") -> Decal?) & ((self: Entity, name: "DecalSet") -> DecalSet?) & ((self: Entity, name: "Weather") -> Weather?) & ((self: Entity, name: "Rope") -> Rope?) & ((self: Entity, name: "RopeRenderer") -> RopeRenderer?)`

Get a component proxy, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.GetFingerprint

`(self: Entity, options: FingerprintOptions?) -> string`

Returns the entity's fingerprint, or its subtree's with Subtree, as 16 lowercase hex digits: a 64-bit value of its simulated state (its members, the components the options keep, field by field, and its physics state as Body says), without the tick, the world's other state or its own id, so equal state gives an equal value at any tick, in every configuration. Script tables are in no fingerprint. Reads a play session only: an edit evaluation raises, as do an unknown component name, a list over the limit and a non-finite value; an entity pending destruction is read until the flush, with its subtree.

All modes; Runtime|Test; pure/read.

Argument 2's Body: FingerprintBody (optional); default Full.

### Entity.GetParent

`(self: Entity) -> Entity?`

Get the parent, or nil for a root.

All modes; Runtime|Test; pure/read.

### Entity.GetScript

`(self: Entity, name: string?) -> any`

Get the instance of the first script slot whose behaviour has this name, or of the first slot without a name; nil when there is none.

All modes; Runtime|Test; pure/read.

### Entity.GetScripts

`(self: Entity) -> {any}`

Get the live instances of the entity's script slots, in slot order.

All modes; Runtime|Test; pure/read.

### Entity.GetTags

`(self: Entity) -> {string}`

Copy tags in insertion order.

All modes; Runtime|Test; pure/read.

### Entity.GetWorldBounds

`(self: Entity) -> (vector?, vector?)`

Get the world AABB of what this entity draws: its render mesh, its sprite's quad and its tilemap's drawn tiles; nil without any of them.

All modes; Runtime|Test; pure/read.

### Entity.HasComponent

`(self: Entity, name: string) -> boolean`

Check an exposed component by its exact registry name.

All modes; Runtime|Test; pure/read.

### Entity.HasTag

`(self: Entity, tag: string) -> boolean`

Check an exact tag.

All modes; Runtime|Test; pure/read.

### Entity.HingeJoint

`HingeJoint?`

The entity's HingeJoint component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.ID

`string`

The immutable 16-digit hexadecimal UUID.

All modes; Runtime|Test; pure/read.

### Entity.IrradianceVolume

`IrradianceVolume?`

The entity's IrradianceVolume component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.IsActive

`(self: Entity) -> boolean`

The effective active state including every ancestor.

All modes; Runtime|Test; pure/read.

### Entity.IsActiveSelf

`(self: Entity) -> boolean`

The entity's local active state.

All modes; Runtime|Test; pure/read.

### Entity.IsValid

`(self: Entity) -> boolean`

Whether this identity still names a live entity in this scene.

All modes; Runtime|Test; pure/read.

### Entity.Light2D

`Light2D?`

The entity's Light2D component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.MassProperties

`MassProperties?`

The entity's MassProperties component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.MaterialParameters

`MaterialParameters?`

The entity's MaterialParameters component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.MeshCollider

`MeshCollider?`

The entity's MeshCollider component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.MeshRenderer

`MeshRenderer?`

The entity's MeshRenderer component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.Name

`string`

The entity name; a written name is UTF-8 without NUL and at most 256 bytes.

All modes; Runtime|Test; pure/read; setter mutates.

### Entity.NavAccess

`NavAccess?`

The entity's NavAccess component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.NavAgent

`NavAgent?`

The entity's NavAgent component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.NavObstacle

`NavObstacle?`

The entity's NavObstacle component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.NavPassage

`NavPassage?`

The entity's NavPassage component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.ParticleEmitter

`ParticleEmitter?`

The entity's ParticleEmitter component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.ParticleLook

`ParticleLook?`

The entity's ParticleLook component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.ParticleWorld

`ParticleWorld?`

The entity's ParticleWorld component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.PathJoint

`PathJoint?`

The entity's PathJoint component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.PixelPerfectCamera

`PixelPerfectCamera?`

The entity's PixelPerfectCamera component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.PlanarReflection

`PlanarReflection?`

The entity's PlanarReflection component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.PointJoint

`PointJoint?`

The entity's PointJoint component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.PointLight

`PointLight?`

The entity's PointLight component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.PolygonCollider2D

`PolygonCollider2D?`

The entity's PolygonCollider2D component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.PostProcess

`PostProcess?`

The entity's PostProcess component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.PulleyJoint

`PulleyJoint?`

The entity's PulleyJoint component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.RackAndPinionJoint

`RackAndPinionJoint?`

The entity's RackAndPinionJoint component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.ReflectionProbe

`ReflectionProbe?`

The entity's ReflectionProbe component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.RemoveComponent

`(self: Entity, name: string) -> ()`

Remove a removable component when no present component requires it.

All modes; Runtime|Test; mutates.

### Entity.RemoveTag

`(self: Entity, tag: string) -> ()`

Remove a tag if present.

All modes; Runtime|Test; mutates.

### Entity.RenderDistance

`RenderDistance?`

The entity's RenderDistance component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.RenderLayer

`RenderLayer?`

The entity's RenderLayer component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.RigidBody

`RigidBody?`

The entity's RigidBody component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.RigidBody2D

`RigidBody2D?`

The entity's RigidBody2D component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.Rope

`Rope?`

The entity's Rope component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.RopeRenderer

`RopeRenderer?`

The entity's RopeRenderer component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.SetActive

`(self: Entity, active: boolean) -> ()`

Change local active state and dispatch effective lifecycle transitions before returning.

All modes; Runtime|Test; mutates.

### Entity.SetParent

`(self: Entity, parent: Entity?, keepWorld: boolean?) -> ()`

Reparent to the last sibling, preserving world pose by default; synchronize effective lifecycle transitions.

All modes; Runtime|Test; mutates.

### Entity.SixDofJoint

`SixDofJoint?`

The entity's SixDofJoint component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.SkinnedMesh

`SkinnedMesh?`

The entity's SkinnedMesh component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.Sky

`Sky?`

The entity's Sky component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.SliderJoint

`SliderJoint?`

The entity's SliderJoint component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.SphereCollider

`SphereCollider?`

The entity's SphereCollider component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.SpotLight

`SpotLight?`

The entity's SpotLight component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.SpriteAnimator

`SpriteAnimator?`

The entity's SpriteAnimator component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.SpriteRenderer

`SpriteRenderer?`

The entity's SpriteRenderer component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.Static

`Static?`

The entity's Static component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.SubScene

`SubScene?`

The entity's SubScene component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.SwingTwistJoint

`SwingTwistJoint?`

The entity's SwingTwistJoint component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.Terrain

`Terrain?`

The entity's Terrain component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.TerrainCollider

`TerrainCollider?`

The entity's TerrainCollider component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.Text

`Text?`

The entity's Text component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.TilemapCollider

`TilemapCollider?`

The entity's TilemapCollider component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.TilemapRenderer

`TilemapRenderer?`

The entity's TilemapRenderer component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.Trail

`Trail?`

The entity's Trail component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.Transform

`Transform`

The entity's Transform component, which every entity has.

All modes; Runtime|Test; pure/read.

### Entity.UiButton

`UiButton?`

The entity's UiButton component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.UiCanvas

`UiCanvas?`

The entity's UiCanvas component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.UiImage

`UiImage?`

The entity's UiImage component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.UiLayout

`UiLayout?`

The entity's UiLayout component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.UiLayoutElement

`UiLayoutElement?`

The entity's UiLayoutElement component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.UiMask

`UiMask?`

The entity's UiMask component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.UiRawImage

`UiRawImage?`

The entity's UiRawImage component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.UiRect

`UiRect?`

The entity's UiRect component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.UiRotation

`UiRotation?`

The entity's UiRotation component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.UiScrollView

`UiScrollView?`

The entity's UiScrollView component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.UiSlider

`UiSlider?`

The entity's UiSlider component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.UiText

`UiText?`

The entity's UiText component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.UiTextInput

`UiTextInput?`

The entity's UiTextInput component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.UiToggle

`UiToggle?`

The entity's UiToggle component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.VehicleWheel

`VehicleWheel?`

The entity's VehicleWheel component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.VolumetricFog

`VolumetricFog?`

The entity's VolumetricFog component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.Water

`Water?`

The entity's Water component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.Weather

`Weather?`

The entity's Weather component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.WheeledVehicle

`WheeledVehicle?`

The entity's WheeledVehicle component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.Wind

`Wind?`

The entity's Wind component, or nil when absent.

All modes; Runtime|Test; pure/read.

### Entity.__eq

`(self: Entity, other: Entity) -> boolean`

Compare UUIDs; equality does not authorize access to an expired scene.

All modes; Runtime|Test; pure/read.

## Environment

The scene's image-based lighting and skybox (one per scene).

### Environment.Environment

`AssetRef?`

The environment map; null lights the scene with FallbackColor.

All modes; Runtime|Test; pure/read; setter mutates.

### Environment.FallbackColor

`Color`

The linear ambient colour used when no environment map is assigned.

All modes; Runtime|Test; pure/read; setter mutates.

### Environment.Intensity

`number`

The unitless strength of the image-based lighting.

All modes; Runtime|Test; pure/read; setter mutates.

### Environment.Rotation

`number`

The rotation of the environment about the +Y axis, in degrees.

All modes; Runtime|Test; pure/read; setter mutates.

### Environment.ShowSkybox

`boolean`

Whether cameras that clear to the skybox show the environment map.

All modes; Runtime|Test; pure/read; setter mutates.

### Environment.SkyboxBlur

`number`

How blurred the visible skybox is, from sharp (0) to fully blurred (1).

All modes; Runtime|Test; pure/read; setter mutates.

## FieldDescriptor

An authenticated immutable Field constructor descriptor.

## FixedJoint

Welds the body of the RigidBody at or above the entity to another body or the world in the pose they have when it is first made, a weld that may break.

### FixedJoint.Anchor

`vector`

The weld's point in this entity's space, in metres (its scale applies).

All modes; Runtime|Test; pure/read; setter mutates.

### FixedJoint.BreakForce

`number`

The force, in newtons, beyond which the joint breaks, measured over the last collision step after each physics step; 0 never breaks.

All modes; Runtime|Test; pure/read; setter mutates.

### FixedJoint.BreakTorque

`number`

The torque, in newton metres, beyond which the joint breaks, measured as BreakForce is; 0 never breaks.

All modes; Runtime|Test; pure/read; setter mutates.

### FixedJoint.Broken

`boolean`

Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until Broken is set false again, which mends it where it was first made.

All modes; Runtime|Test; pure/read; setter mutates.

### FixedJoint.CollideConnected

`boolean`

Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into.

All modes; Runtime|Test; pure/read; setter mutates.

### FixedJoint.ConnectedBody

`Entity?`

The entity whose body this one is joined to: the body of the RigidBody at or above it, else the whole static body its own colliders belong to (an ancestor's, when the ancestor gathers them); null joins the body to the world.

All modes; Runtime|Test; pure/read; setter mutates.

### FixedJoint.GetForce

`(self: FixedJoint) -> number`

The force the joint applied over the last collision step of the last physics step, in newtons, as the break test measures it against BreakForce.

All modes; Runtime|Test; pure/read.

### FixedJoint.GetTorque

`(self: FixedJoint) -> number`

The torque the joint applied over the last collision step of the last physics step, in newton metres, as the break test measures it against BreakTorque.

All modes; Runtime|Test; pure/read.

### FixedJoint.PositionSteps

`number`

The joint's solver position steps: 0 is the world's 2; more corrects its drift harder.

All modes; Runtime|Test; pure/read; setter mutates.

### FixedJoint.VelocitySteps

`number`

The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear train firmer, at a cost for its whole island (an island takes the largest of its joints').

All modes; Runtime|Test; pure/read; setter mutates.

## Fog

The scene's distance and height fog, drawn over every surface, terrain, 3D sprite and, optionally, the skybox by view depth (one per scene).

### Fog.AmbientTint

`number`

How much the environment's ambient light tints Color: 0 keeps Color, 1 multiplies it by the ambient light. Under an enabled Sky the light is the sky's horizon toward each view ray, so with a white Color and 1 the fogged distance meets the sky without a seam and darkens with it.

All modes; Runtime|Test; pure/read; setter mutates.

### Fog.BaseHeight

`number`

The world height, in metres, where the height fog has HeightDensity.

All modes; Runtime|Test; pure/read; setter mutates.

### Fog.Color

`Color`

The fog's linear colour.

All modes; Runtime|Test; pure/read; setter mutates.

### Fog.Density

`number`

The distance fog's density: the share of light it absorbs per metre of view depth, as an exponent.

All modes; Runtime|Test; pure/read; setter mutates.

### Fog.FogSkybox

`boolean`

Whether the skybox is fogged too, as if it lay infinitely far away.

All modes; Runtime|Test; pure/read; setter mutates.

### Fog.HeightDensity

`number`

The height fog's density per metre at BaseHeight; 0 has no height fog.

All modes; Runtime|Test; pure/read; setter mutates.

### Fog.HeightFalloff

`number`

How fast the height fog thins above BaseHeight and thickens below it, per metre, as an exponent.

All modes; Runtime|Test; pure/read; setter mutates.

### Fog.MaxOpacity

`number`

The most fog any point receives, from none (0) to fully fogged (1).

All modes; Runtime|Test; pure/read; setter mutates.

### Fog.StartDistance

`number`

The view depth, in metres, where fog begins.

All modes; Runtime|Test; pure/read; setter mutates.

### Fog.SunGlow

`number`

How strongly the fog glows toward the first directional light, or an enabled Sky's Sun, as a multiple of that light's colour times its intensity; 0 has no glow.

All modes; Runtime|Test; pure/read; setter mutates.

### Fog.SunGlowExponent

`number`

How tightly the sun glow gathers around the light's direction: higher is tighter.

All modes; Runtime|Test; pure/read; setter mutates.

## Foliage

A terrain's scatter: instances of a few meshes placed by foliage.edit, drawn instanced and culled by cell without an entity each, with optional static colliders.

### Foliage.CollisionLayer

`string`

Physics layer name from project settings, of every foliage body of the entity. A value a script writes holds at most 4096 bytes of text.

All modes; Runtime|Test; pure/read; setter mutates.

### Foliage.Friction

`number`

The friction coefficient of every foliage body of the entity; a contact uses the geometric mean of its two sides' values.

All modes; Runtime|Test; pure/read; setter mutates.

### Foliage.Instances

`AssetRef?`

The .foliage asset holding where each layer's instances stand, in the terrain's local space; null draws and collides nothing (foliage.edit makes one at the first edit).

All modes; Runtime|Test; pure/read; setter mutates.

### Foliage.Layers

`{{Mesh: AssetRef?, Materials: {AssetRef?}, CastShadows: boolean, ReceiveShadows: boolean, CullDistance: number, LodBias: number, ShadowLodOffset: number, FadeWidth: number, Collider: FoliageCollider, ColliderRadius: number, ColliderHeight: number, ColliderHalfExtents: vector, ColliderOffset: vector, Spacing: number, LayerDensities: {number}, MinSlope: number, MaxSlope: number, MinHeight: number, MaxHeight: number, MinScale: number, MaxScale: number, RandomYaw: boolean, AlignToNormal: number, SinkDepth: number, Seed: number}}`

At most sixteen layers; layer k draws and collides the instances' layer k, so reordering or removing layers reassigns or drops their instances.

All modes; Runtime|Test; pure/read; setter mutates.

### Foliage.Restitution

`number`

The bounciness of every foliage body of the entity, from 0 to 1; a contact uses the larger of its two sides' values.

All modes; Runtime|Test; pure/read; setter mutates.

## GearJoint

Couples two HingeJoints so the first turns Ratio times as far as the second, carrying torque both ways, like two meshing gears: a jammed gear stops the train and a crank feels its load. Put it on its own entity, usually a child of the mechanism.

### GearJoint.BreakTorque

`number`

The torque, in newton metres, beyond which the joint breaks, measured as BreakForce is; 0 never breaks.

All modes; Runtime|Test; pure/read; setter mutates.

### GearJoint.Broken

`boolean`

Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until Broken is set false again, which mends it where it was first made.

All modes; Runtime|Test; pure/read; setter mutates.

### GearJoint.CollideConnected

`boolean`

Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into.

All modes; Runtime|Test; pure/read; setter mutates.

### GearJoint.ConnectedHinge

`Entity?`

The entity of the other gear's HingeJoint, on another body.

All modes; Runtime|Test; pure/read; setter mutates.

### GearJoint.GetError

`(self: GearJoint) -> number`

How far the gears are out of mesh after the last physics step, in degrees of Hinge's turn: its turn from where they meshed less Ratio times ConnectedHinge's (0 in mesh; the solver keeps it near 0).

All modes; Runtime|Test; pure/read.

### GearJoint.GetTorque

`(self: GearJoint) -> number`

The torque the coupling applied to Hinge's gear over the last collision step of the last physics step, in newton metres, as the break test measures it against BreakTorque.

All modes; Runtime|Test; pure/read.

### GearJoint.Hinge

`Entity?`

The entity of this gear's HingeJoint.

All modes; Runtime|Test; pure/read; setter mutates.

### GearJoint.PositionSteps

`number`

The joint's solver position steps: 0 is the world's 2; more corrects its drift harder.

All modes; Runtime|Test; pure/read; setter mutates.

### GearJoint.Ratio

`number`

Hinge's turns per turn of ConnectedHinge, each about its own hinge's Axis: negative when they turn opposite ways (two meshing gears: -teethConnected / teethThis).

All modes; Runtime|Test; pure/read; setter mutates.

### GearJoint.VelocitySteps

`number`

The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear train firmer, at a cost for its whole island (an island takes the largest of its joints').

All modes; Runtime|Test; pure/read; setter mutates.

## HingeJoint

Joins the body of the RigidBody at or above the entity to another body or the world so it only turns about an axis, like a door or a trap door, with optional limits, motor and breaking.

### HingeJoint.Anchor

`vector`

The hinge's pivot in this entity's space, in metres (its scale applies).

All modes; Runtime|Test; pure/read; setter mutates.

### HingeJoint.Axis

`vector`

The axis the body turns about, in this entity's space; positive angles turn it by the right-hand rule. Normalized when used; a zero axis makes the joint invalid.

All modes; Runtime|Test; pure/read; setter mutates.

### HingeJoint.BreakForce

`number`

The force, in newtons, beyond which the joint breaks, measured over the last collision step after each physics step; 0 never breaks.

All modes; Runtime|Test; pure/read; setter mutates.

### HingeJoint.BreakTorque

`number`

The torque, in newton metres, beyond which the joint breaks, measured as BreakForce is; 0 never breaks.

All modes; Runtime|Test; pure/read; setter mutates.

### HingeJoint.Broken

`boolean`

Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until Broken is set false again, which mends it where it was first made.

All modes; Runtime|Test; pure/read; setter mutates.

### HingeJoint.CollideConnected

`boolean`

Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into.

All modes; Runtime|Test; pure/read; setter mutates.

### HingeJoint.ConnectedBody

`Entity?`

The entity whose body this one is joined to: the body of the RigidBody at or above it, else the whole static body its own colliders belong to (an ancestor's, when the ancestor gathers them); null joins the body to the world.

All modes; Runtime|Test; pure/read; setter mutates.

### HingeJoint.GetAngle

`(self: HingeJoint) -> number`

The hinge's angle in degrees from the pose it was made in, positive by the right-hand rule about Axis, after the last physics step.

All modes; Runtime|Test; pure/read.

### HingeJoint.GetForce

`(self: HingeJoint) -> number`

The force the joint applied over the last collision step of the last physics step, in newtons, as the break test measures it against BreakForce.

All modes; Runtime|Test; pure/read.

### HingeJoint.GetTorque

`(self: HingeJoint) -> number`

The torque the joint applied over the last collision step of the last physics step, in newton metres, as the break test measures it against BreakTorque.

All modes; Runtime|Test; pure/read.

### HingeJoint.LimitDamping

`number`

The damping ratio of the limits' spring: 0 oscillates, 1 is critically damped.

All modes; Runtime|Test; pure/read; setter mutates.

### HingeJoint.LimitFrequency

`number`

The frequency of the spring that softens the limits, in hertz: 0 holds them rigidly; above 0 the joint gives past a limit and springs back, and equal limits hold it to that pose like a spring.

All modes; Runtime|Test; pure/read; setter mutates.

### HingeJoint.LowerAngle

`number`

The smallest angle, in degrees from the authored pose, while UseLimits holds.

All modes; Runtime|Test; pure/read; setter mutates.

### HingeJoint.MaxFrictionTorque

`number`

The friction torque, in newton metres, that resists turning while the motor is Off.

All modes; Runtime|Test; pure/read; setter mutates.

### HingeJoint.Motor

`JointMotorMode`

What the motor does: Off, drive to a target velocity, or drive to a target through a spring.

All modes; Runtime|Test; pure/read; setter mutates.

### HingeJoint.MotorDamping

`number`

The damping ratio of the Position motor's spring: 0 oscillates, 1 is critically damped.

All modes; Runtime|Test; pure/read; setter mutates.

### HingeJoint.MotorDirection

`JointMotorDirection`

Which way the motor may push: Both, or only the Positive or Negative way, so it drives the joint one way and lets it go the other.

All modes; Runtime|Test; pure/read; setter mutates.

### HingeJoint.MotorFrequency

`number`

The frequency of the spring a Position motor drives with, in hertz: higher is stiffer (2 Hz is Jolt's default).

All modes; Runtime|Test; pure/read; setter mutates.

### HingeJoint.MotorMaxTorque

`number`

The most torque the motor applies, in newton metres.

All modes; Runtime|Test; pure/read; setter mutates.

### HingeJoint.MotorTargetAngle

`number`

The angle a Position motor drives to, in degrees from the authored pose; clamped to the limits while UseLimits holds.

All modes; Runtime|Test; pure/read; setter mutates.

### HingeJoint.MotorTargetVelocity

`number`

The angular velocity a Velocity motor drives to, in degrees per second.

All modes; Runtime|Test; pure/read; setter mutates.

### HingeJoint.PositionSteps

`number`

The joint's solver position steps: 0 is the world's 2; more corrects its drift harder.

All modes; Runtime|Test; pure/read; setter mutates.

### HingeJoint.UpperAngle

`number`

The largest angle, in degrees from the authored pose, while UseLimits holds; equal limits without a LimitFrequency make the joint invalid (use a FixedJoint).

All modes; Runtime|Test; pure/read; setter mutates.

### HingeJoint.UseLimits

`boolean`

Whether the angle stays between LowerAngle and UpperAngle.

All modes; Runtime|Test; pure/read; setter mutates.

### HingeJoint.VelocitySteps

`number`

The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear train firmer, at a cost for its whole island (an island takes the largest of its joints').

All modes; Runtime|Test; pure/read; setter mutates.

## IrradianceVolume

A box of baked irradiance probes that lights the diffuse surfaces inside it with the light their surroundings bounce; lighting.bake bakes it.

### IrradianceVolume.BlendDistance

`number`

The distance inside the box's faces over which its light fades to the Environment's, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### IrradianceVolume.Data

`AssetRef?`

The baked volume that lighting.bake writes beside the scene and assigns; null (not baked) lights nothing.

All modes; Runtime|Test; pure/read; setter mutates.

### IrradianceVolume.Intensity

`number`

The unitless strength of the baked indirect light.

All modes; Runtime|Test; pure/read; setter mutates.

### IrradianceVolume.ProbeCountX

`number`

The probes along the box's local X axis, the outer ones on its faces.

All modes; Runtime|Test; pure/read; setter mutates.

### IrradianceVolume.ProbeCountY

`number`

The probes along the box's local Y axis, the outer ones on its faces.

All modes; Runtime|Test; pure/read; setter mutates.

### IrradianceVolume.ProbeCountZ

`number`

The probes along the box's local Z axis, the outer ones on its faces.

All modes; Runtime|Test; pure/read; setter mutates.

### IrradianceVolume.Size

`vector`

The box's size in metres, centred on the entity in its local axes.

All modes; Runtime|Test; pure/read; setter mutates.

## Light2D

A 2D light: lights the lit sprites and tilemaps of the view, never unlit ones; no shadows.

### Light2D.Color

`Color`

The light's linear colour.

All modes; Runtime|Test; pure/read; setter mutates.

### Light2D.Falloff

`number`

Point: the fraction of the radius, from its edge inward, over which the light fades smoothly to nothing; 0 is a hard edge.

All modes; Runtime|Test; pure/read; setter mutates.

### Light2D.Height

`number`

Point: how far above the lit plane the light sits, in world units; only normal-mapped sprites read it.

All modes; Runtime|Test; pure/read; setter mutates.

### Light2D.Intensity

`number`

How strong the light is: its colour is multiplied by this, so values above 1 overbright.

All modes; Runtime|Test; pure/read; setter mutates.

### Light2D.Radius

`number`

Point: how far the light reaches from the entity, in world units.

All modes; Runtime|Test; pure/read; setter mutates.

### Light2D.Type

`Light2DType`

Whether the light is a point light around the entity or a global light of the whole view.

All modes; Runtime|Test; pure/read; setter mutates.

## MassProperties

Moves the centre of mass of the entity's Dynamic RigidBody away from its colliders' and scales its inertia, so a vehicle or a boat with a lowered centre of mass stays upright.

### MassProperties.CenterOfMassOffset

`vector`

Added to the centre of mass the colliders give the body, in metres along the entity's own axes (its rotation, never its scale); the colliders and the entity stay where they are. A negative Y lowers it. Only a Dynamic RigidBody uses it.

All modes; Runtime|Test; pure/read; setter mutates.

### MassProperties.InertiaScale

`vector`

Scales the body's inertia about each of the entity's own axes, after the centre of mass moved: below 1 the body turns more readily about that axis, above 1 less.

All modes; Runtime|Test; pure/read; setter mutates.

## MaterialParameters

Per-entity overrides on top of every material of the entity's MeshRenderer: a tint, an added glow, a texture offset and scroll, a dissolve with a glowing edge, and a dithered fade; they keep instancing and work on skinned meshes.

### MaterialParameters.DissolveAmount

`number`

How much of the surface has dissolved, from 0 (none) to 1 (all), by a built-in noise over the first texture coordinates; shadows dissolve too.

All modes; Runtime|Test; pure/read; setter mutates.

### MaterialParameters.DissolveEdgeColor

`Color`

The linear colour of the glow along the dissolve's edge, scaled by DissolveEdgeStrength.

All modes; Runtime|Test; pure/read; setter mutates.

### MaterialParameters.DissolveEdgeStrength

`number`

How bright the dissolve's edge glows: DissolveEdgeColor times this, in the units of a material's emission.

All modes; Runtime|Test; pure/read; setter mutates.

### MaterialParameters.DissolveEdgeWidth

`number`

How wide the glowing edge is, as the share of the noise just above DissolveAmount that glows; 0 draws no edge.

All modes; Runtime|Test; pure/read; setter mutates.

### MaterialParameters.DissolveNoiseScale

`number`

How many times the dissolve noise repeats per unit of the mesh's first texture coordinates.

All modes; Runtime|Test; pure/read; setter mutates.

### MaterialParameters.Emissive

`Color`

The linear colour of the glow added to every material's emission, scaled by EmissiveStrength.

All modes; Runtime|Test; pure/read; setter mutates.

### MaterialParameters.EmissiveStrength

`number`

How bright the added glow is: Emissive times this, in the units of a material's emission; 0 adds none.

All modes; Runtime|Test; pure/read; setter mutates.

### MaterialParameters.Opacity

`number`

The fade, from 1 (solid) to 0 (gone): a dithered see-through pattern on Opaque and Mask materials, which keep their depth, sorting and shadow, and a factor of a Blend material's alpha.

All modes; Runtime|Test; pure/read; setter mutates.

### MaterialParameters.Tint

`Color`

The linear colour that multiplies the base colour of every material.

All modes; Runtime|Test; pure/read; setter mutates.

### MaterialParameters.UVOffset

`vector`

Added to every map's texture coordinates after the material's own scale and offset; whole units repeat the texture.

All modes; Runtime|Test; pure/read; setter mutates.

### MaterialParameters.UVScroll

`vector`

How fast the texture coordinates move, in texture units per second of the world's clock, added to UVOffset; it advances in play only, and holds while the world is paused.

All modes; Runtime|Test; pure/read; setter mutates.

## MeshCollider

A collider shaped like a mesh: its convex hull, or the exact triangles for Static and Kinematic bodies.

### MeshCollider.Convex

`boolean`

Whether the convex hull is used; a non-convex mesh collider needs a Static or Kinematic body.

All modes; Runtime|Test; pure/read; setter mutates.

### MeshCollider.IsTrigger

`boolean`

Whether the collider only detects overlaps instead of colliding.

All modes; Runtime|Test; pure/read; setter mutates.

### MeshCollider.Mesh

`AssetRef?`

The collision mesh; null uses the entity's MeshRenderer mesh.

All modes; Runtime|Test; pure/read; setter mutates.

## MeshRenderer

Draws a mesh asset with one material per submesh.

### MeshRenderer.CastShadows

`boolean`

Whether the mesh casts shadows.

All modes; Runtime|Test; pure/read; setter mutates.

### MeshRenderer.GetMaterial

`(self: MeshRenderer, index: number) -> AssetRef?`

Read a 1-based material slot, resolving an absent or null override to the mesh default.

All modes; Runtime|Test; pure/read.

### MeshRenderer.Materials

`{AssetRef?}`

One material per submesh; an empty list or a null slot uses the mesh's default material for that submesh.

All modes; Runtime|Test; pure/read; setter mutates.

### MeshRenderer.Mesh

`AssetRef?`

The mesh to draw; null draws nothing.

All modes; Runtime|Test; pure/read; setter mutates.

### MeshRenderer.ReceiveShadows

`boolean`

Whether shadows fall on the mesh.

All modes; Runtime|Test; pure/read; setter mutates.

### MeshRenderer.SetMaterial

`(self: MeshRenderer, index: number, asset: AssetRef?) -> ()`

Override an existing 1-based mesh or explicit material slot; nil restores the mesh default.

All modes; Runtime|Test; mutates.

### MeshRenderer.Visible

`boolean`

Whether the mesh is drawn at all.

All modes; Runtime|Test; pure/read; setter mutates.

## NavAccess

The passages the entity may use and avoid: an Engine NavAgent's moves follow it, and a query's options take it with Access.

### NavAccess.Avoid

`{string}`

Keys whose NavPassages the entity never passes, open or not (a cellar's ladder it keeps off); at most 32 keys of 1 to 32 bytes. A value a script writes holds at most 4096 bytes of text.

All modes; Runtime|Test; pure/read; setter mutates.

### NavAccess.AvoidPassages

`{Entity?}`

NavPassages the entity never passes, open or not (a footbridge without a key); at most 32.

All modes; Runtime|Test; pure/read; setter mutates.

### NavAccess.Keys

`{string}`

The keys the entity holds: a closed NavPassage whose Key is one of them passes; at most 32 keys of 1 to 32 bytes. A value a script writes holds at most 4096 bytes of text.

All modes; Runtime|Test; pure/read; setter mutates.

## NavAgent

An agent of the crowd: each tick the engine avoids every other agent and NavObstacle at DesiredVelocity, moves the entity by Move and writes Velocity.

### NavAgent.AgentType

`string`

The Navigation component's agent type whose mesh an Engine agent walks and whose height (and radius when Radius is 0) it takes, at most 64 bytes; empty: the mesh's first. A value a script writes holds at most 4096 bytes of text.

All modes; Runtime|Test; pure/read; setter mutates.

### NavAgent.Avoidance

`boolean`

Whether the agent avoids the others; false walks DesiredVelocity through the crowd, its neighbours taking the whole avoidance.

All modes; Runtime|Test; pure/read; setter mutates.

### NavAgent.DesiredVelocity

`vector`

The velocity the script wants, in metres per second (toward its path's next corner); its horizontal part is avoided with.

All modes; Runtime|Test; pure/read; setter mutates.

### NavAgent.MaxAcceleration

`number`

How fast the agent's velocity changes, in metres per second squared.

All modes; Runtime|Test; pure/read; setter mutates.

### NavAgent.MaxSpeed

`number`

The fastest the agent moves, in metres per second.

All modes; Runtime|Test; pure/read; setter mutates.

### NavAgent.MinY

`number`

An Engine agent never enters the mesh where its surface dips below this height, in metres (a tide's water line).

All modes; Runtime|Test; pure/read; setter mutates.

### NavAgent.Move

`NavAgentMove`

How the engine moves the agent: along the mesh, through its CharacterController, or not at all.

All modes; Runtime|Test; pure/read; setter mutates.

### NavAgent.Priority

`number`

Of two neighbours apart, the one of lower Priority takes the whole avoidance and equals take half each; two that already overlap share it, and their separation, equally.

All modes; Runtime|Test; pure/read; setter mutates.

### NavAgent.Radius

`number`

The agent's radius in the crowd, in metres; 0 takes its agent type's (0.5 m without one).

All modes; Runtime|Test; pure/read; setter mutates.

### NavAgent.Velocity

`vector`

The horizontal velocity the engine gave the agent at the last tick, in metres per second; written by the engine only.

All modes; Runtime|Test; pure/read.

## NavObstacle

A cylinder or box that every NavAgent avoids and Navigation.FindPath {AroundObstacles = true} routes round; it never changes the navigation mesh.

### NavObstacle.HalfExtents

`vector`

Half the box's size along the entity's axes, in metres; the entity's scale applies and its rotation's yaw turns it.

All modes; Runtime|Test; pure/read; setter mutates.

### NavObstacle.Height

`number`

The cylinder's height, centred on the entity, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### NavObstacle.Radius

`number`

The cylinder's radius, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### NavObstacle.Shape

`NavObstacleShape`

A cylinder (Radius and Height) or a box (HalfExtents), centred on the entity.

All modes; Runtime|Test; pure/read; setter mutates.

## NavPassage

A doorway, gate or bridge the next bake marks in the navigation mesh, which scripts open and close at run time: a closed passage is a wall to paths and the crowd, except for the queries and agents that hold its Key.

### NavPassage.ClosedByObstacles

`boolean`

Whether a Box NavObstacle covering the passage's baked box also closes it (a handcart in a lane); a Cylinder (a walker) never does.

All modes; Runtime|Test; pure/read; setter mutates.

### NavPassage.Key

`string`

The key that passes the passage while it is closed (NavAccess.Keys, a query's Keys), at most 32 bytes; empty: none passes it closed (a jammed lock). A value a script writes holds at most 4096 bytes of text.

All modes; Runtime|Test; pure/read; setter mutates.

### NavPassage.Open

`boolean`

Whether paths and Engine agents pass; a closed passage is a wall but to the queries and agents that hold its Key, from the next NavigationAgents phase.

All modes; Runtime|Test; pure/read; setter mutates.

## ParticleEmitter

Emits camera-facing textured particles from the entity: a presentation-only, seeded simulation that never changes the state hash and has no gameplay collision.

### ParticleEmitter.Acceleration

`vector`

The acceleration of every live particle, in metres per second squared, in the SimulationSpace (set (0, -9.81, 0) for gravity).

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleEmitter.Blend

`ParticleBlend`

How particles are blended into the image.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleEmitter.BoxHalfExtents

`vector`

The Box shape's half extents, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleEmitter.Burst

`number`

Particles emitted at once at the start of each cycle, at most MaxParticles.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleEmitter.Clear

`(self: ParticleEmitter) -> ()`

Kill every live particle and drop the queued emits; the emission cycle and the random stream go on.

All modes; Runtime|Test; mutates.

### ParticleEmitter.ColorOverLife

`{{Time: number, Color: Color}}`

At most eight colour keys over a particle's life, in ascending Time, interpolated linearly; empty keeps particles white and opaque.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleEmitter.ConeAngle

`number`

The Cone shape's half angle from the local -Z axis, in degrees.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleEmitter.Drag

`number`

How quickly particles slow down, per second.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleEmitter.Duration

`number`

The length of one emission cycle, in seconds; Burst is emitted at each cycle's start.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleEmitter.Emit

`(self: ParticleEmitter, count: number) -> ()`

Queue count particles (1 to 4096) for the next Particles phase, whether the emitter is Playing, looping or finished; an emitter without particles yet starts at that phase. A count outside its range raises an error. Particles are presentation, so the simulated state does not change.

All modes; Runtime|Test; mutates.

### ParticleEmitter.GetParticleCount

`(self: ParticleEmitter) -> number`

Read the live particles after the last Particles phase (0 before the first). Particles are presentation state the frame phase advances, so the count depends on frame pacing: it raises an error in a fixed-step callback (OnFixedUpdate, a task, a physics, animation or UI event) and is read in OnUpdate, OnLateUpdate or a test case; never let it drive gameplay.

All modes; Runtime|Test; pure/read.

### ParticleEmitter.Lifetime

`vector`

The range a new particle's lifetime is drawn from, in seconds: (minimum, maximum).

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleEmitter.Loop

`boolean`

Whether emission repeats every Duration seconds; otherwise it stops after one cycle.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleEmitter.MaxParticles

`number`

The most particles alive at once; beyond it no new particle is emitted until one dies.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleEmitter.Playing

`boolean`

Whether the emitter emits; live particles finish their lives either way.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleEmitter.Rate

`number`

Particles emitted per second while playing.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleEmitter.Seed

`number`

Seeds the emitter's random stream together with the entity's id, so a replay shows the same particles in every build.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleEmitter.Shape

`ParticleEmitterShape`

Where new particles start and which way they move.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleEmitter.ShapeRadius

`number`

The radius of the Sphere shape and of the Cone shape's base disc, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleEmitter.SimulationSpace

`ParticleSimulationSpace`

Whether live particles stay where they were emitted or move with the emitter.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleEmitter.Size

`vector`

The range a new particle's size is drawn from, in metres: (minimum, maximum).

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleEmitter.SizeOverLife

`{{Time: number, Size: number}}`

At most eight size factors over a particle's life, in ascending Time, interpolated linearly; empty keeps the start size.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleEmitter.Speed

`vector`

The range a new particle's speed is drawn from, in metres per second: (minimum, maximum).

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleEmitter.Texture

`AssetRef?`

The particle's texture; null uses the built-in soft disc (engine://Textures/Particle).

All modes; Runtime|Test; pure/read; setter mutates.

## ParticleLook

How the entity's ParticleEmitter's particles look: a flipbook from a sprite sheet, rotation and spin, soft edges against the scene, alignment and HDR intensity. Presentation only, like the emitter.

### ParticleLook.Alignment

`ParticleAlignment`

How each particle's quad is laid: facing the camera, along its velocity, or flat.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleLook.Anisotropy

`number`

How a Lit particle scatters its lights: above 0 toward the eye (backlit spray glows), below 0 back toward the light, 0 evenly.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleLook.BlendFrames

`boolean`

Whether OverLife cross-fades each frame into the next, so a short range plays smoothly.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleLook.FirstFrame

`number`

The first frame of the flipbook's range, an index into the sheet's frames.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleLook.FrameCount

`number`

The number of frames in the flipbook's range; 0 takes every frame from FirstFrame to the sheet's last.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleLook.FrameCycles

`number`

How many times OverLife plays the frame range over a particle's life.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleLook.FrameMode

`ParticleFrameMode`

Whether the range plays over each particle's life or one frame is picked per particle.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleLook.Intensity

`number`

Multiplies the particles' colour (not their opacity), so above 1 they are brighter than white and bloom.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleLook.Lighting

`ParticleLighting`

Whether the particles take the view's lights (Lit: the sun, its shadows, spot and point lights and the ambient light) or draw their colour as it is (Unlit, the default).

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleLook.SoftDistance

`number`

The depth over which a particle fades out as it nears the surface behind it, in metres; 0 cuts it hard where it meets it.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleLook.Spin

`vector`

The range a new particle's spin is drawn from, in degrees per second: (minimum, maximum); positive turns counter-clockwise as seen.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleLook.SpriteSheet

`AssetRef?`

The flipbook's sprite sheet, whose frames replace the emitter's Texture; null draws the emitter's Texture whole.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleLook.StartRotation

`vector`

The range a new particle's angle is drawn from, in degrees: (minimum, maximum); positive turns counter-clockwise as seen.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleLook.VelocityStretch

`number`

With Velocity alignment, the quad's length is its size plus its speed across the view times this, in seconds.

All modes; Runtime|Test; pure/read; setter mutates.

## ParticleWorld

How the entity's ParticleEmitter's particles meet the world: collision with terrains, water and a plane (never meshes), bounce, sub-emitted particles at each contact and the scene wind. Presentation only, like the emitter.

### ParticleWorld.Bounce

`number`

The share of a bouncing particle's speed into the ground that it keeps away from it, along the ground's normal.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleWorld.CollidePlane

`boolean`

Whether particles reach the horizontal plane at PlaneHeight.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleWorld.CollideTerrain

`boolean`

Whether particles reach the surface of every enabled Terrain (its holes let them through).

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleWorld.CollideWater

`boolean`

Whether particles reach the surface of the water that holds them.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleWorld.Friction

`number`

The share of a bouncing particle's speed along the ground that the contact takes away.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleWorld.PlaneHeight

`number`

The world height of the plane CollidePlane enables, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleWorld.Response

`ParticleCollisionResponse`

Whether a particle that reaches the ground dies or bounces.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleWorld.SubEmitCount

`number`

The particles each contact sub-emits.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleWorld.SubEmitter

`Entity?`

An entity with a ParticleEmitter that spawns SubEmitCount particles at each contact, at the tick after it; null: none.

All modes; Runtime|Test; pure/read; setter mutates.

### ParticleWorld.WindInfluence

`number`

How quickly the scene Wind carries the particles: the share per second of the difference between their horizontal velocity and the wind's that they take; 0 ignores the wind.

All modes; Runtime|Test; pure/read; setter mutates.

## PathJoint

Makes a point of the body ride a Hermite path held by another body or the world, like a mine cart on its track; the path is fixed where it stands when the joint is first made, and the body attaches at the path point nearest its anchor.

### PathJoint.Anchor

`vector`

The point of this body that rides the path, in this entity's space, in metres (its scale applies). The motor's spring forms from the body's effective mass at this point, its rotation included, so an anchor far from the centre of a light body softens a Position motor a lot: keep it near the centre.

All modes; Runtime|Test; pure/read; setter mutates.

### PathJoint.BreakForce

`number`

The force, in newtons, beyond which the joint breaks, measured over the last collision step after each physics step; 0 never breaks.

All modes; Runtime|Test; pure/read; setter mutates.

### PathJoint.BreakTorque

`number`

The torque, in newton metres, beyond which the joint breaks, measured as BreakForce is; 0 never breaks.

All modes; Runtime|Test; pure/read; setter mutates.

### PathJoint.Broken

`boolean`

Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until Broken is set false again, which mends it where it was first made.

All modes; Runtime|Test; pure/read; setter mutates.

### PathJoint.CollideConnected

`boolean`

Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into.

All modes; Runtime|Test; pure/read; setter mutates.

### PathJoint.ConnectedBody

`Entity?`

The entity whose body holds the path: the body of the RigidBody at or above it, else the static body its colliders belong to; null fixes the path in the world.

All modes; Runtime|Test; pure/read; setter mutates.

### PathJoint.GetForce

`(self: PathJoint) -> number`

The force the joint applied over the last collision step of the last physics step, in newtons, as the break test measures it against BreakForce.

All modes; Runtime|Test; pure/read.

### PathJoint.GetPathLength

`(self: PathJoint) -> number`

The path's length in metres (a looping path's back to its first point).

All modes; Runtime|Test; pure/read.

### PathJoint.GetPathPosition

`(self: PathJoint) -> number`

Where the body rides, in metres along the path from its first point, after the last physics step.

All modes; Runtime|Test; pure/read.

### PathJoint.GetTorque

`(self: PathJoint) -> number`

The torque the joint applied over the last collision step of the last physics step, in newton metres, as the break test measures it against BreakTorque. It leaves out the turning the path does at each position step, so a body a ToPath track turns at a steady rate reads near 0.

All modes; Runtime|Test; pure/read.

### PathJoint.Looping

`boolean`

Whether the path closes from its last point back to its first.

All modes; Runtime|Test; pure/read; setter mutates.

### PathJoint.MaxFrictionForce

`number`

The friction force, in newtons, that resists riding the path while the motor is Off.

All modes; Runtime|Test; pure/read; setter mutates.

### PathJoint.Motor

`JointMotorMode`

What the motor does: Off, drive to a target velocity, or drive to a target through a spring.

All modes; Runtime|Test; pure/read; setter mutates.

### PathJoint.MotorDamping

`number`

The damping ratio of the Position motor's spring: 0 oscillates, 1 is critically damped.

All modes; Runtime|Test; pure/read; setter mutates.

### PathJoint.MotorDirection

`JointMotorDirection`

Which way the motor may push: Both, or only the Positive or Negative way, so it drives the joint one way and lets it go the other.

All modes; Runtime|Test; pure/read; setter mutates.

### PathJoint.MotorFrequency

`number`

The frequency of the spring a Position motor drives with, in hertz: higher is stiffer (2 Hz is Jolt's default).

All modes; Runtime|Test; pure/read; setter mutates.

### PathJoint.MotorMaxForce

`number`

The most force the motor applies, in newtons.

All modes; Runtime|Test; pure/read; setter mutates.

### PathJoint.MotorTargetPosition

`number`

The place a Position motor drives to, in metres along the path from its first point; wrapped by a looping path's length, clamped to another's.

All modes; Runtime|Test; pure/read; setter mutates.

### PathJoint.MotorTargetVelocity

`number`

The speed a Velocity motor drives along the path, in metres per second.

All modes; Runtime|Test; pure/read; setter mutates.

### PathJoint.Points

`{{Position: vector, Tangent: vector, Normal: vector}}`

The path's points in this entity's space: at least 2, consecutive ones (and a looping path's ends) at least 1 mm apart, every tangent nonzero and every normal across its tangent.

All modes; Runtime|Test; pure/read; setter mutates.

### PathJoint.PositionSteps

`number`

The joint's solver position steps: 0 is the world's 2; more corrects its drift harder.

All modes; Runtime|Test; pure/read; setter mutates.

### PathJoint.Rotation

`PathJointRotation`

What the joint does with the body's rotation.

All modes; Runtime|Test; pure/read; setter mutates.

### PathJoint.VelocitySteps

`number`

The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear train firmer, at a cost for its whole island (an island takes the largest of its joints').

All modes; Runtime|Test; pure/read; setter mutates.

## PixelPerfectCamera

Renders the entity's camera at a reference resolution, upscaled by the largest whole factor that fits the view in a letterbox.

### PixelPerfectCamera.LetterboxColor

`Color`

The linear colour of the bars around the upscaled image.

All modes; Runtime|Test; pure/read; setter mutates.

### PixelPerfectCamera.PixelsPerUnit

`number`

How many scene pixels make one world unit; sprites of the same PixelsPerUnit map each texel to one pixel.

All modes; Runtime|Test; pure/read; setter mutates.

### PixelPerfectCamera.ReferenceHeight

`number`

The height the scene renders at, in pixels; the orthographic view is this many pixels of PixelsPerUnit high.

All modes; Runtime|Test; pure/read; setter mutates.

### PixelPerfectCamera.ReferenceWidth

`number`

The width the scene renders at, in pixels.

All modes; Runtime|Test; pure/read; setter mutates.

## PlanarReflection

Makes the flat surface this entity's MeshRenderer draws a true mirror: each view renders the scene again from its camera mirrored in the plane, clipped at the plane, and the surface reflects that image in place of its probe and screen-space reflections, blurred by its roughness. At most 4 mirrors a view render, the largest on screen first; the others, and those out of view or seen from behind, reflect the probes and screen-space reflections as before. On an entity with a Water, the water reflects in its base plane (its Normal and Offset are not read).

### PlanarReflection.Normal

`vector`

The plane's normal, pointing out of the reflecting side, in this entity's local axes (the built-in Quad faces +Z, the Plane +Y). Normalized when used; it must not be zero. Not read on a Water, which reflects in its base plane.

All modes; Runtime|Test; pure/read; setter mutates.

### PlanarReflection.Offset

`number`

The plane's distance from the entity's origin along Normal, in metres of the entity's local space (its scale applies): the mirror's surface for a glass that does not pass through its origin, such as one face of a thin box. Not read on a Water.

All modes; Runtime|Test; pure/read; setter mutates.

### PlanarReflection.ResolutionScale

`number`

The reflection's size as a share of the view's scene resolution: 0.5 renders it at half the width and height, a quarter of the pixels.

All modes; Runtime|Test; pure/read; setter mutates.

## PointJoint

Holds a point of the body of the RigidBody at or above the entity to another body or the world, every rotation free: a ball and socket, like a sling's leg or a chain link.

### PointJoint.Anchor

`vector`

The ball's centre in this entity's space, in metres (its scale applies).

All modes; Runtime|Test; pure/read; setter mutates.

### PointJoint.BreakForce

`number`

The force, in newtons, beyond which the joint breaks, measured over the last collision step after each physics step; 0 never breaks.

All modes; Runtime|Test; pure/read; setter mutates.

### PointJoint.Broken

`boolean`

Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until Broken is set false again, which mends it where it was first made.

All modes; Runtime|Test; pure/read; setter mutates.

### PointJoint.CollideConnected

`boolean`

Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into.

All modes; Runtime|Test; pure/read; setter mutates.

### PointJoint.ConnectedBody

`Entity?`

The entity whose body this one is joined to: the body of the RigidBody at or above it, else the whole static body its own colliders belong to (an ancestor's, when the ancestor gathers them); null joins the body to the world.

All modes; Runtime|Test; pure/read; setter mutates.

### PointJoint.GetForce

`(self: PointJoint) -> number`

The force the joint applied over the last collision step of the last physics step, in newtons, as the break test measures it against BreakForce.

All modes; Runtime|Test; pure/read.

### PointJoint.PositionSteps

`number`

The joint's solver position steps: 0 is the world's 2; more corrects its drift harder.

All modes; Runtime|Test; pure/read; setter mutates.

### PointJoint.VelocitySteps

`number`

The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear train firmer, at a cost for its whole island (an island takes the largest of its joints').

All modes; Runtime|Test; pure/read; setter mutates.

## PointLight

A light shining in every direction from the entity.

### PointLight.CastShadows

`boolean`

Whether the light casts soft shadows (a view shadows its 16 most important point lights, the four most important at full resolution; the shadow budget applies).

All modes; Runtime|Test; pure/read; setter mutates.

### PointLight.Color

`Color`

The linear light colour.

All modes; Runtime|Test; pure/read; setter mutates.

### PointLight.Intensity

`number`

The unitless brightness multiplied with Color.

All modes; Runtime|Test; pure/read; setter mutates.

### PointLight.Range

`number`

The distance at which the light's falloff reaches zero, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### PointLight.SourceRadius

`number`

The radius of the emitting sphere, in metres; widens highlights and shadow penumbrae.

All modes; Runtime|Test; pure/read; setter mutates.

## PolygonCollider2D

A convex polygon collider in the entity's XY plane.

### PolygonCollider2D.Angle

`number`

The polygon's rotation about the entity's Z axis, counter-clockwise, in degrees.

All modes; Runtime|Test; pure/read; setter mutates.

### PolygonCollider2D.IsTrigger

`boolean`

Whether the collider only detects overlaps instead of colliding.

All modes; Runtime|Test; pure/read; setter mutates.

### PolygonCollider2D.Offset

`vector`

Where the polygon's origin sits relative to the entity, in its XY plane.

All modes; Runtime|Test; pure/read; setter mutates.

### PolygonCollider2D.Points

`{vector}`

The points whose convex hull is the collider, 3 to 64 of them, in the collider's own space before Offset and Angle.

All modes; Runtime|Test; pure/read; setter mutates.

## PostProcess

The scene's exposure (manual or automatic), tone mapping and grading, ambient occlusion, reflections, bloom and anti-aliasing (one per scene).

### PostProcess.AntiAliasing

`AntiAliasing`

How edges are anti-aliased: none, FXAA (the default) or TAA.

All modes; Runtime|Test; pure/read; setter mutates.

### PostProcess.AutoExposureMaxEV

`number`

The most exposure automatic exposure may adapt to, in stops: how far it may brighten a dark scene. Lower it to keep a night dark, since the metered exposure lifts any scene toward middle grey.

All modes; Runtime|Test; pure/read; setter mutates.

### PostProcess.AutoExposureMinEV

`number`

The least exposure automatic exposure may adapt to, in stops: it lifts only a scene whose metered exposure is below it, so lowering it never darkens a night (AutoExposureMaxEV bounds a night's brightening).

All modes; Runtime|Test; pure/read; setter mutates.

### PostProcess.AutoExposureSpeedDown

`number`

How many stops per second automatic exposure adapts towards a brighter or a darker exposure.

All modes; Runtime|Test; pure/read; setter mutates.

### PostProcess.AutoExposureSpeedUp

`number`

How many stops per second automatic exposure adapts towards a brighter or a darker exposure.

All modes; Runtime|Test; pure/read; setter mutates.

### PostProcess.BloomEnabled

`boolean`

Whether bright areas bloom.

All modes; Runtime|Test; pure/read; setter mutates.

### PostProcess.BloomIntensity

`number`

How much of the bloom is blended into the image.

All modes; Runtime|Test; pure/read; setter mutates.

### PostProcess.ExposureEV

`number`

The exposure compensation in stops: the image is multiplied by 2^EV.

All modes; Runtime|Test; pure/read; setter mutates.

### PostProcess.ExposureMode

`ExposureMode`

Manual exposure, or automatic exposure from the image's luminance histogram.

All modes; Runtime|Test; pure/read; setter mutates.

### PostProcess.Lut

`AssetRef?`

The colour-grading LUT applied after the tone mapping curve; null grades nothing.

All modes; Runtime|Test; pure/read; setter mutates.

### PostProcess.LutIntensity

`number`

How much of the graded colour replaces the ungraded one, from 0 to 1.

All modes; Runtime|Test; pure/read; setter mutates.

### PostProcess.SsaoEnabled

`boolean`

Whether screen-space ambient occlusion (GTAO) is applied. It darkens the environment's image-based light only (the Environment's FallbackColor ambient without a map), never direct lights.

All modes; Runtime|Test; pure/read; setter mutates.

### PostProcess.SsaoIntensity

`number`

The strength of the ambient occlusion, which darkens the environment's image-based light only, never direct lights.

All modes; Runtime|Test; pure/read; setter mutates.

### PostProcess.SsaoQuality

`SsaoQuality`

The ambient occlusion sample count.

All modes; Runtime|Test; pure/read; setter mutates.

### PostProcess.SsaoRadius

`number`

The world-space radius within which ambient occlusion is sampled, in metres. An occluder further than this in front of a surface casts little occlusion on it: set it above the depth gap between the pieces and the surface behind them.

All modes; Runtime|Test; pure/read; setter mutates.

### PostProcess.SsrEnabled

`boolean`

Whether glossy surfaces reflect what is on screen (screen-space reflections), falling back to the probes where a ray misses.

All modes; Runtime|Test; pure/read; setter mutates.

### PostProcess.SsrIntensity

`number`

How strongly screen-space reflections replace the probes' reflection, from 0 to 1.

All modes; Runtime|Test; pure/read; setter mutates.

### PostProcess.SsrMaxDistance

`number`

How far a reflected ray travels, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### PostProcess.SsrMaxRoughness

`number`

The perceptual roughness above which only the probes reflect.

All modes; Runtime|Test; pure/read; setter mutates.

### PostProcess.SsrThickness

`number`

How thick a surface is assumed behind its depth when a ray passes it, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### PostProcess.Tonemap

`Tonemapper`

The tone mapping curve.

All modes; Runtime|Test; pure/read; setter mutates.

## PulleyJoint

Hangs the body and another one on one rope over two fixed points, like a funicular's car and its counterweight or a block and tackle: the connected side's segment plus Ratio times this body's stays within MinLength and MaxLength.

### PulleyJoint.Anchor

`vector`

Where the rope holds this body, in this entity's space, in metres (its scale applies).

All modes; Runtime|Test; pure/read; setter mutates.

### PulleyJoint.BreakForce

`number`

The force, in newtons, beyond which the joint breaks, measured over the last collision step after each physics step; 0 never breaks.

All modes; Runtime|Test; pure/read; setter mutates.

### PulleyJoint.Broken

`boolean`

Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until Broken is set false again, which mends it where it was first made.

All modes; Runtime|Test; pure/read; setter mutates.

### PulleyJoint.CollideConnected

`boolean`

Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into.

All modes; Runtime|Test; pure/read; setter mutates.

### PulleyJoint.ConnectedAnchor

`vector`

Where the rope holds the other body, in ConnectedBody's space, in metres (its scale applies); in world space when ConnectedBody is null.

All modes; Runtime|Test; pure/read; setter mutates.

### PulleyJoint.ConnectedBody

`Entity?`

The entity whose body this one is joined to: the body of the RigidBody at or above it, else the whole static body its own colliders belong to (an ancestor's, when the ancestor gathers them); null joins the body to the world.

All modes; Runtime|Test; pure/read; setter mutates.

### PulleyJoint.ConnectedFixedPoint

`vector`

The fixed point the other body's segment runs to, in this entity's space, in metres; fixed in the world where it stands when the joint is first made.

All modes; Runtime|Test; pure/read; setter mutates.

### PulleyJoint.FixedPoint

`vector`

The fixed point this body's segment runs to, in this entity's space, in metres; fixed in the world where it stands when the joint is first made.

All modes; Runtime|Test; pure/read; setter mutates.

### PulleyJoint.GetForce

`(self: PulleyJoint) -> number`

The force the joint applied over the last collision step of the last physics step, in newtons, as the break test measures it against BreakForce.

All modes; Runtime|Test; pure/read.

### PulleyJoint.GetLength

`(self: PulleyJoint) -> number`

The rope's length in metres after the last physics step: the connected side's segment plus Ratio times this body's.

All modes; Runtime|Test; pure/read.

### PulleyJoint.MaxLength

`number`

The longest the rope's length gets, in metres; -1 is its length when the joint is first made.

All modes; Runtime|Test; pure/read; setter mutates.

### PulleyJoint.MinLength

`number`

The shortest the rope's length gets, in metres; above a MaxLength that is not -1 the joint is invalid.

All modes; Runtime|Test; pure/read; setter mutates.

### PulleyJoint.PositionSteps

`number`

The joint's solver position steps: 0 is the world's 2; more corrects its drift harder.

All modes; Runtime|Test; pure/read; setter mutates.

### PulleyJoint.Ratio

`number`

How many times this body's segment counts in the length: 2 for a block and tackle on this side.

All modes; Runtime|Test; pure/read; setter mutates.

### PulleyJoint.VelocitySteps

`number`

The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear train firmer, at a cost for its whole island (an island takes the largest of its joints').

All modes; Runtime|Test; pure/read; setter mutates.

## Quat

A local nonzero quaternion, stored as finite float x, y, z, w components. Angles are degrees.

### Quat.AngleAxis

`(degrees: number, axis: vector) -> Quat`

Creates a unit rotation around a nonzero axis, normalizing its length.

All modes; LoadTime|Runtime|Test; pure/read.

### Quat.FromEuler

`(x: number, y: number, z: number) -> Quat`

Creates a unit rotation from degrees, applying Z, then X, then Y, matching Transform.EulerAngles.

All modes; LoadTime|Runtime|Test; pure/read.

### Quat.Identity

`() -> Quat`

Creates the identity rotation (0, 0, 0, 1).

All modes; LoadTime|Runtime|Test; pure/read.

### Quat.Inverse

`(self: Quat) -> Quat`

Returns the algebraic inverse, preserving reciprocal magnitude; an unrepresentable result is an error.

All modes; LoadTime|Runtime|Test; pure/read.

### Quat.LookRotation

`(forward: vector, up: vector?) -> Quat`

Points local -Z along forward and aligns +Y to projected up (default +Y). Zero or nearly parallel directions are errors.

All modes; LoadTime|Runtime|Test; pure/read.

### Quat.New

`(x: number, y: number, z: number, w: number) -> Quat`

Creates an unnormalized quaternion; at least one component must be nonzero.

All modes; LoadTime|Runtime|Test; pure/read.

### Quat.Normalized

`(self: Quat) -> Quat`

Returns a new unit quaternion with the same rotation.

All modes; LoadTime|Runtime|Test; pure/read.

### Quat.Rotate

`(self: Quat, value: vector) -> vector`

Rotates a vector using the normalized quaternion; does not scale the vector.

All modes; LoadTime|Runtime|Test; pure/read.

### Quat.Slerp

`(a: Quat, b: Quat, t: number) -> Quat`

Interpolates normalized rotations along the shortest arc, with t clamped to [0, 1].

All modes; LoadTime|Runtime|Test; pure/read.

### Quat.ToEuler

`(self: Quat) -> vector`

Returns Z-X-Y Euler degrees with X in [-90, 90] and Y/Z in (-180, 180], matching the inspector.

All modes; LoadTime|Runtime|Test; pure/read.

### Quat.__eq

`(self: Quat, other: Quat) -> boolean`

Compares the four components exactly, like vector equality; q and -q are the same rotation but compare unequal.

All modes; LoadTime|Runtime|Test; pure/read.

### Quat.__mul

`((a: Quat, b: Quat) -> Quat) & ((rotation: Quat, value: vector) -> vector)`

Composes quaternions (right operand applied first), or rotates a vector as Rotate does.

All modes; LoadTime|Runtime|Test; pure/read.

### Quat.w

`number`

The local w component; writes preserve a nonzero finite quaternion.

All modes; LoadTime|Runtime|Test; pure/read; local setter.

### Quat.x

`number`

The local x component; writes preserve a nonzero finite quaternion.

All modes; LoadTime|Runtime|Test; pure/read; local setter.

### Quat.y

`number`

The local y component; writes preserve a nonzero finite quaternion.

All modes; LoadTime|Runtime|Test; pure/read; local setter.

### Quat.z

`number`

The local z component; writes preserve a nonzero finite quaternion.

All modes; LoadTime|Runtime|Test; pure/read; local setter.

## RackAndPinionJoint

Couples a HingeJoint (the pinion) to a SliderJoint (the rack) so the rack travels MetresPerTurn for each turn of the pinion, carrying force both ways, like a sluice gate's hand wheel or a funicular's drum and car. Put it on its own entity, usually a child of the mechanism.

### RackAndPinionJoint.BreakForce

`number`

The force, in newtons, beyond which the joint breaks, measured over the last collision step after each physics step; 0 never breaks.

All modes; Runtime|Test; pure/read; setter mutates.

### RackAndPinionJoint.Broken

`boolean`

Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until Broken is set false again, which mends it where it was first made.

All modes; Runtime|Test; pure/read; setter mutates.

### RackAndPinionJoint.CollideConnected

`boolean`

Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into.

All modes; Runtime|Test; pure/read; setter mutates.

### RackAndPinionJoint.GetError

`(self: RackAndPinionJoint) -> number`

How far the rack is out of mesh after the last physics step, in metres: the pinion's turns times MetresPerTurn less the rack's travel, from where they meshed (0 in mesh).

All modes; Runtime|Test; pure/read.

### RackAndPinionJoint.GetForce

`(self: RackAndPinionJoint) -> number`

The force the coupling applied along the rack over the last collision step of the last physics step, in newtons, as the break test measures it against BreakForce.

All modes; Runtime|Test; pure/read.

### RackAndPinionJoint.Hinge

`Entity?`

The entity of the pinion's HingeJoint.

All modes; Runtime|Test; pure/read; setter mutates.

### RackAndPinionJoint.MetresPerTurn

`number`

The rack's travel along its slider's Axis, in metres, for each turn of the pinion about its hinge's Axis: 2 pi R for a drum of radius R; negative turns it the other way.

All modes; Runtime|Test; pure/read; setter mutates.

### RackAndPinionJoint.PositionSteps

`number`

The joint's solver position steps: 0 is the world's 2; more corrects its drift harder.

All modes; Runtime|Test; pure/read; setter mutates.

### RackAndPinionJoint.Slider

`Entity?`

The entity of the rack's SliderJoint, on another body.

All modes; Runtime|Test; pure/read; setter mutates.

### RackAndPinionJoint.VelocitySteps

`number`

The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear train firmer, at a cost for its whole island (an island takes the largest of its joints').

All modes; Runtime|Test; pure/read; setter mutates.

## RandomGenerator

An independent value-owned seeded stream; its methods never change session randomness.

### RandomGenerator.Bool

`(self: RandomGenerator, probability: number?) -> boolean`

Draws a boolean with the given probability, default one half.

All modes; Runtime|Test; pure/read.

### RandomGenerator.Choice

`<T>(self: RandomGenerator, array: {T}) -> T`

Chooses from a nonempty dense array using only this stream.

All modes; Runtime|Test; pure/read.

### RandomGenerator.Integer

`(self: RandomGenerator, min: number, max: number) -> number`

Draws an inclusive bounded integer from this stream.

All modes; Runtime|Test; pure/read.

### RandomGenerator.Number

`(self: RandomGenerator, min: number?, max: number?) -> number`

Draws in [min,max); no arguments means [0,1), one means [0,max).

All modes; Runtime|Test; pure/read.

### RandomGenerator.Seed

`(self: RandomGenerator, seed: number) -> ()`

Reseeds this local generator with a nonnegative exact integer.

All modes; Runtime|Test; pure/read.

### RandomGenerator.Shuffle

`<T>(self: RandomGenerator, array: {T}) -> {T}`

Shuffles a mutable dense array in place using only this stream.

All modes; Runtime|Test; pure/read.

### RandomGenerator.UnitVector

`(self: RandomGenerator) -> vector`

Draws a uniform direction from this stream with deterministic trigonometry.

All modes; Runtime|Test; pure/read.

## ReflectionProbe

A baked reflection of the probe's surroundings that glossy surfaces inside its box reflect instead of the Environment; lighting.bake bakes it.

### ReflectionProbe.BlendDistance

`number`

The distance inside the box's faces over which its reflection fades to the Environment's, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### ReflectionProbe.BoxProjection

`boolean`

Whether reflections are corrected for the box (parallax-corrected), so a room's reflection lines up with its walls.

All modes; Runtime|Test; pure/read; setter mutates.

### ReflectionProbe.Data

`AssetRef?`

The baked reflection, an Environment that lighting.bake writes beside the scene and assigns; null (not baked) reflects nothing.

All modes; Runtime|Test; pure/read; setter mutates.

### ReflectionProbe.Intensity

`number`

The unitless strength of the reflection.

All modes; Runtime|Test; pure/read; setter mutates.

### ReflectionProbe.Resolution

`number`

The bake's capture cube face, in texels: a power of two.

All modes; Runtime|Test; pure/read; setter mutates.

### ReflectionProbe.Size

`vector`

The box whose surfaces reflect the probe, in metres, centred on the entity in its local axes.

All modes; Runtime|Test; pure/read; setter mutates.

## RenderDistance

How far and in which level of detail the MeshRenderer on this entity draws: a cull distance, a bias on its mesh's level switches, the shadow's coarser level and the width of the cross-fades. A MeshRenderer without one takes the defaults.

### RenderDistance.CullDistance

`number`

Beyond this distance from a view's camera, in metres, the mesh draws and casts nothing in that view, fading out across the last FadeWidth of it; 0 takes the mesh's own draw distance (its import setting CullDistance), and 0 on both leaves only the camera's FarClip.

All modes; Runtime|Test; pure/read; setter mutates.

### RenderDistance.FadeWidth

`number`

The band around each level switch, and before CullDistance, as a share of the switch size or the distance, across which two levels cross-fade by dither (or the last fades out); 0 switches sharply.

All modes; Runtime|Test; pure/read; setter mutates.

### RenderDistance.LodBias

`number`

Multiplies the mesh's screen size before its levels' switch sizes compare it: 2 keeps each finer level until half its switch size, 0.5 switches to coarser levels twice as early.

All modes; Runtime|Test; pure/read; setter mutates.

### RenderDistance.ShadowLodOffset

`number`

How many levels coarser than its view's level the mesh's shadow draws, clamped to its last level; 0 casts from the drawn level.

All modes; Runtime|Test; pure/read; setter mutates.

## RenderLayer

The render layer the entity and its descendants down to the next RenderLayer draw in.

### RenderLayer.Layer

`string`

A name of the project's RenderLayers; a camera draws the entity only when its CameraLayers name it, and an undeclared name draws in Default (RENDER_LAYER_UNKNOWN). A value a script writes holds at most 4096 bytes of text.

All modes; Runtime|Test; pure/read; setter mutates.

## RigidBody

Simulates the entity with Jolt physics.

### RigidBody.AddAngularImpulse

`(self: RigidBody, impulse: vector) -> ()`

Apply an angular impulse to a Dynamic body.

All modes; Runtime|Test; mutates.

### RigidBody.AddForce

`(self: RigidBody, force: vector) -> ()`

Apply force to a Dynamic body.

All modes; Runtime|Test; mutates.

### RigidBody.AddForceAtPosition

`(self: RigidBody, force: vector, position: vector) -> ()`

Apply force at a world position to a Dynamic body.

All modes; Runtime|Test; mutates.

### RigidBody.AddImpulse

`(self: RigidBody, impulse: vector) -> ()`

Apply an impulse to a Dynamic body.

All modes; Runtime|Test; mutates.

### RigidBody.AddTorque

`(self: RigidBody, torque: vector) -> ()`

Apply torque to a Dynamic body.

All modes; Runtime|Test; mutates.

### RigidBody.AllowSleeping

`boolean`

Whether the body may sleep when it comes to rest.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody.AngularDamping

`number`

How quickly angular velocity decays, per second.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody.EnhancedInternalEdgeRemoval

`boolean`

Removes ghost collisions with internal edges of compound shapes; set it on rolling bodies.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody.Friction

`number`

The friction coefficient of the body's colliders; a ColliderSurface replaces it for the colliders on its entity. A contact uses the geometric mean of its two sides' values, so 0 removes friction from every contact of those colliders.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody.GetAngularVelocity

`(self: RigidBody) -> vector`

Read the body's current angular velocity in radians per second: a Dynamic body's as the last physics step left it, or as SetAngularVelocity or AddAngularImpulse has changed it since, at once; a Kinematic body's that of its last sweep, following a MoveKinematic as GetLinearVelocity's does.

All modes; Runtime|Test; pure/read.

### RigidBody.GetLinearVelocity

`(self: RigidBody) -> vector`

Read the body's current linear velocity. A Dynamic body's is the one the last physics step left, or the one SetLinearVelocity or AddImpulse has given it since, at once. A Kinematic body's is that of its last sweep to its Transform's pose, so a MoveKinematic shows here only once the next physics pre-step has swept the body: the fixed step that called it (OnFixedUpdate, tasks, test cases) still reads the previous sweep's.

All modes; Runtime|Test; pure/read.

### RigidBody.GravityFactor

`number`

The multiplier of the project's gravity for this body (0 floats).

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody.InitialAngularVelocity

`vector`

The world-space angular velocity the body starts with, in radians per second.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody.InitialLinearVelocity

`vector`

The world-space velocity the body starts with, in metres per second.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody.IsSleeping

`(self: RigidBody) -> boolean`

Whether the body is sleeping.

All modes; Runtime|Test; pure/read.

### RigidBody.Layer

`string`

Physics layer name from project settings. A value a script writes holds at most 4096 bytes of text.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody.LinearDamping

`number`

How quickly linear velocity decays, per second.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody.LockRotation

`{boolean}`

Per world axis: whether the body cannot rotate about it.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody.LockTranslation

`{boolean}`

Per world axis: whether the body cannot move along it.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody.Mass

`number`

Mass in kilograms (Dynamic only).

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody.MaxAngularVelocity

`number`

The angular speed the body is clamped to, in radians per second; raise it for fast rolling balls.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody.MaxLinearVelocity

`number`

The speed the body is clamped to, in metres per second.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody.MotionQuality

`MotionQuality`

Discrete or continuous (LinearCast) collision detection.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody.MoveKinematic

`(self: RigidBody, position: vector, rotation: Quat) -> ()`

Set a Kinematic target: the entity's world pose changes at once, and the next physics pre-step (the same tick's when called from OnFixedUpdate, a task or a test case) sweeps the body there in one fixed step, with the velocities that take it there.

All modes; Runtime|Test; mutates.

### RigidBody.Restitution

`number`

The bounciness of the body's colliders, from no bounce (0) to a perfectly elastic bounce (1); a ColliderSurface replaces it for the colliders on its entity. A contact uses the larger of its two sides' values, so 1 on a ball makes it bounce elastically off every surface.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody.SetAngularVelocity

`(self: RigidBody, velocity: vector) -> ()`

Set a Dynamic body's angular velocity.

All modes; Runtime|Test; mutates.

### RigidBody.SetLinearVelocity

`(self: RigidBody, velocity: vector) -> ()`

Set a Dynamic body's linear velocity.

All modes; Runtime|Test; mutates.

### RigidBody.Teleport

`(self: RigidBody, position: vector, rotation: Quat?) -> ()`

Place a body immediately, preserving velocity and resetting interpolation.

All modes; Runtime|Test; mutates.

### RigidBody.Type

`BodyType`

Static never moves; Kinematic is moved by script; Dynamic is simulated.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody.WakeUp

`(self: RigidBody) -> ()`

Wake a sleeping body.

All modes; Runtime|Test; mutates.

## RigidBody2D

Simulates the entity in the 2D world: moves along world X and Y and rotates about world Z.

### RigidBody2D.AddAngularImpulse

`(self: RigidBody2D, impulse: number) -> ()`

Apply an angular impulse about +Z to a Dynamic 2D body.

All modes; Runtime|Test; mutates.

### RigidBody2D.AddForce

`(self: RigidBody2D, force: vector) -> ()`

Apply a force in the XY plane to a Dynamic 2D body.

All modes; Runtime|Test; mutates.

### RigidBody2D.AddForceAtPosition

`(self: RigidBody2D, force: vector, position: vector) -> ()`

Apply a force in the XY plane at a world position of the plane to a Dynamic 2D body.

All modes; Runtime|Test; mutates.

### RigidBody2D.AddImpulse

`(self: RigidBody2D, impulse: vector) -> ()`

Apply an impulse in the XY plane to a Dynamic 2D body.

All modes; Runtime|Test; mutates.

### RigidBody2D.AddTorque

`(self: RigidBody2D, torque: number) -> ()`

Apply a torque about +Z, in newton metres, to a Dynamic 2D body.

All modes; Runtime|Test; mutates.

### RigidBody2D.AllowSleeping

`boolean`

Whether the body may sleep when it comes to rest.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody2D.AngularDamping

`number`

How quickly angular velocity decays, per second.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody2D.EnhancedInternalEdgeRemoval

`boolean`

Removes ghost collisions with internal edges of compound shapes; set it on bodies that roll or slide across tiles.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody2D.FixedRotation

`boolean`

Whether a Dynamic body is kept from rotating.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody2D.Friction

`number`

The friction coefficient of the body's surfaces; a contact uses the geometric mean of both bodies' values.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody2D.GetAngularVelocity

`(self: RigidBody2D) -> number`

Read the 2D body's current angular velocity about +Z in radians per second: a Dynamic body's as the last 2D physics step left it, or as SetAngularVelocity or AddAngularImpulse has changed it since, at once; a Kinematic body's that of its last sweep, following a MoveKinematic as GetLinearVelocity's does.

All modes; Runtime|Test; pure/read.

### RigidBody2D.GetLinearVelocity

`(self: RigidBody2D) -> vector`

Read the 2D body's current linear velocity in the XY plane (Z is 0). A Dynamic body's is the one the last 2D physics step left, or the one SetLinearVelocity or AddImpulse has given it since, at once. A Kinematic body's is that of its last sweep to its Transform's planar pose, so a MoveKinematic shows here only once the next 2D physics pre-step has swept the body: the fixed step that called it (OnFixedUpdate, tasks, test cases) still reads the previous sweep's.

All modes; Runtime|Test; pure/read.

### RigidBody2D.GravityFactor

`number`

The multiplier of the project's 2D gravity for this body (0 floats).

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody2D.InitialAngularVelocity

`number`

The angular velocity about world Z the body starts with, in radians per second, counter-clockwise seen from +Z.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody2D.InitialLinearVelocity

`vector`

The velocity along world X and Y the body starts with, in metres per second.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody2D.IsSleeping

`(self: RigidBody2D) -> boolean`

Whether the 2D body is sleeping.

All modes; Runtime|Test; pure/read.

### RigidBody2D.Layer

`string`

Physics layer name from project settings (the 3D world's layers). A value a script writes holds at most 4096 bytes of text.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody2D.LinearDamping

`number`

How quickly linear velocity decays, per second.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody2D.Mass

`number`

Mass in kilograms (Dynamic only).

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody2D.MaxAngularVelocity

`number`

The angular speed the body is clamped to, in radians per second.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody2D.MaxLinearVelocity

`number`

The speed the body is clamped to, in metres per second.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody2D.MotionQuality

`MotionQuality`

Discrete or continuous (LinearCast) collision detection.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody2D.MoveKinematic

`(self: RigidBody2D, position: vector, angle: number) -> ()`

Set a Kinematic 2D target in the plane, the angle in degrees about +Z: the entity's world pose changes at once (it keeps its Z), and the next 2D physics pre-step (the same tick's when called from OnFixedUpdate, a task, a test case or a 3D physics callback) sweeps the body there in one fixed step, with the velocities that take it there.

All modes; Runtime|Test; mutates.

### RigidBody2D.Restitution

`number`

Bounciness, from no bounce (0) to a perfectly elastic bounce (1); a contact uses the larger of both bodies' values.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody2D.SetAngularVelocity

`(self: RigidBody2D, velocity: number) -> ()`

Set a Dynamic 2D body's angular velocity about +Z in radians per second.

All modes; Runtime|Test; mutates.

### RigidBody2D.SetLinearVelocity

`(self: RigidBody2D, velocity: vector) -> ()`

Set a Dynamic 2D body's linear velocity from the vector's X and Y.

All modes; Runtime|Test; mutates.

### RigidBody2D.Teleport

`(self: RigidBody2D, position: vector, angle: number?) -> ()`

Place a 2D body at once in the plane (the entity keeps its Z), the angle in degrees about +Z kept when omitted, preserving velocity and resetting interpolation.

All modes; Runtime|Test; mutates.

### RigidBody2D.Type

`BodyType`

Static never moves; Kinematic is moved by script; Dynamic is simulated.

All modes; Runtime|Test; pure/read; setter mutates.

### RigidBody2D.WakeUp

`(self: RigidBody2D) -> ()`

Wake a sleeping 2D body.

All modes; Runtime|Test; mutates.

## Rope

A cable from a point of the body of the RigidBody at or above the entity (the hoist's sheave) to a point of another body or of the world, or hanging free: it sags and swings, stretches under load, winds on a winch, rests on, slides over and wraps round bodies, terrains and other ropes with friction, and lets go of its connected end above its BreakForce.

### Rope.Anchor

`vector`

The rope's start in this entity's space, in metres (its scale applies): the hoist's sheave.

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.Attached

`boolean`

Whether the end is held (by ConnectedBody or at the world point); false lets it hang free. Attaching a rope shorter than the path between its ends lengthens Length to the path (at most MaxLength), so attaching never yanks.

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.BendStiffness

`number`

How much the cable resists bending, from limp (0) to stiff (1).

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.BreakForce

`number`

The span tension, in newtons, above which the rope lets go of its connected end (OnRopeBreak); 0 never breaks.

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.Broken

`boolean`

Whether the rope has let go of its end: the physics sets it when the rope breaks; writing false attaches it again (lengthened to the path when shorter), writing true lets go without OnRopeBreak.

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.Collide

`boolean`

Whether the cable rests on, slides over and wraps round bodies and terrains.

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.CollideConnected

`boolean`

Whether the two end bodies still collide with each other (a load hits its aircraft); false keeps them apart, as a joint's CollideConnected does.

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.CollideRopes

`boolean`

Whether the cable meets other ropes and itself; false lets it pass through them.

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.CollisionLayer

`string`

Physics layer name from project settings, of the cable's contacts. A value a script writes holds at most 4096 bytes of text.

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.ConnectedAnchor

`vector`

The rope's end in ConnectedBody's space, in metres (its scale applies); in world space when ConnectedBody is null.

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.ConnectedBody

`Entity?`

The entity whose body holds the rope's end: the body of the RigidBody at or above it, else the whole static body its own colliders belong to; null holds the end at the world point ConnectedAnchor. An entity that leaves play frees the end, and its return attaches it again.

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.Damping

`number`

The damping ratio of the stretch and of the taut cable's ringing: 0 rings, 1 is critically damped.

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.DragCoefficient

`number`

The cable's cross-flow drag coefficient against the air (the scene's Wind), which damps its swing and blows it sideways.

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.Friction

`number`

The cable's friction, combined as sqrt(f1 f2) with a surface's at its contacts and wraps: a wrap holds until its sides' tensions part by e^(mu theta) (a capstan), then slips.

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.GetContacts

`(self: Rope) -> {RopeContact}`

Where the cable touched colliders and other ropes in the last physics step, from its start to its end.

All modes; Runtime|Test; pure/read.

### Rope.GetEndForce

`(self: Rope) -> vector`

The force the rope pulls its end's body with after the last physics step, in newtons (world space).

All modes; Runtime|Test; pure/read.

### Rope.GetEndPosition

`(self: Rope) -> vector`

The rope's end in world space after the last physics step: the hook on ConnectedBody, the world point, or the free end.

All modes; Runtime|Test; pure/read.

### Rope.GetEndVelocity

`(self: Rope) -> vector`

The velocity of the rope's end in metres per second after the last physics step.

All modes; Runtime|Test; pure/read.

### Rope.GetPathLength

`(self: Rope) -> number`

The length of the path the load hangs on after the last physics step, in metres, along its wraps (the stretched length of a taut rope); the cable's length while the end hangs free. Length is the unstretched length the winch sets.

All modes; Runtime|Test; pure/read.

### Rope.GetPoints

`(self: Rope) -> {vector}`

The cable's points in world space after the last physics step, from its start to its end.

All modes; Runtime|Test; pure/read.

### Rope.GetStartForce

`(self: Rope) -> vector`

The force the rope pulls its start's body with after the last physics step, in newtons (world space): the load's pull and the cable's weight and drag.

All modes; Runtime|Test; pure/read.

### Rope.GetStartPosition

`(self: Rope) -> vector`

The rope's start in world space after the last physics step (the sheave on its body).

All modes; Runtime|Test; pure/read.

### Rope.GetStartVelocity

`(self: Rope) -> vector`

The velocity of the rope's start in metres per second after the last physics step.

All modes; Runtime|Test; pure/read.

### Rope.GetTension

`(self: Rope) -> number`

The tension at the rope's start after the last physics step, in newtons: the load's pull along the cable and the cable's own weight (what a hoist's drum feels, and what WinchMaxForce compares); 0 while the rope is slack or its end hangs free.

All modes; Runtime|Test; pure/read.

### Rope.GetWinchSpeed

`(self: Rope) -> number`

The winch's speed after the last physics step, in metres per second (positive paying out): it ramps toward WinchSpeed and is 0 at a stop or while stalled.

All modes; Runtime|Test; pure/read.

### Rope.IsTouching

`(self: Rope) -> boolean`

Whether the cable touched a collider or another rope in the last physics step.

All modes; Runtime|Test; pure/read.

### Rope.Length

`number`

The unstretched length now, in metres, within [MinLength, MaxLength]; the winch writes it each tick as it pays out or reels in.

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.MassPerMetre

`number`

The cable's mass per metre, in kilograms: its weight sags it and pulls on its ends.

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.MaxLength

`number`

The longest the winch pays the rope out to (the drum's capacity), in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.MinLength

`number`

The shortest the winch reels the rope in to (the drum's stop), in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.PositionSteps

`number`

The load path's position solver iterations; 0 uses the world's (2).

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.Radius

`number`

The cable's radius, in metres: its contact radius and the drawn tube's.

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.SegmentLength

`number`

The spacing of the cable's points, in metres; a cable longer than 256 of them spaces them further apart.

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.Stiffness

`number`

The cable's axial stiffness EA, in newtons: a span of length L under tension T stretches by T L / EA (steel cable about 1e7, rope about 1e5).

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.VelocitySteps

`number`

The load path's velocity solver iterations; 0 uses the world's (10). Raise it for a heavy load on a light hook.

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.WinchAcceleration

`number`

How fast the winch's speed ramps toward WinchSpeed, in metres per second squared.

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.WinchMaxForce

`number`

The start's tension, in newtons, above which reeling in stalls (the hoist jams) until the load lightens; 0 never stalls.

All modes; Runtime|Test; pure/read; setter mutates.

### Rope.WinchSpeed

`number`

The speed the winch runs at, in metres per second: positive pays out, negative reels in, 0 holds; it ramps to it at WinchAcceleration and stops at MinLength and MaxLength.

All modes; Runtime|Test; pure/read; setter mutates.

## RopeRenderer

Draws the entity's Rope as a lit, shadowed tube of the rope's Radius along its cable, smooth between physics steps, and never narrower on screen than MinScreenWidth pixels, so a thin cable stays visible far away. Presentation only.

### RopeRenderer.CastShadows

`boolean`

Whether the tube casts shadows (as wide as it is drawn).

All modes; Runtime|Test; pure/read; setter mutates.

### RopeRenderer.Material

`AssetRef?`

The tube's material; null uses the Default material.

All modes; Runtime|Test; pure/read; setter mutates.

### RopeRenderer.MinScreenWidth

`number`

The narrowest the tube is drawn on screen, in pixels: farther away it widens past its Radius to keep this width; 0 draws the Radius alone. Presentation only.

All modes; Runtime|Test; pure/read; setter mutates.

### RopeRenderer.ReceiveShadows

`boolean`

Whether the tube receives shadows.

All modes; Runtime|Test; pure/read; setter mutates.

## Script (component)

Attaches Behaviour scripts to the entity, an ordered list of slots.

### Script.Scripts

`{{Script: AssetRef?, Fields: {[string]: any}, ExecutionOrder: number}}`

The behaviours of the entity, in slot order; each slot is its own instance. A value a script writes holds at most 4096 bytes of text.

All modes; Runtime|Test; pure/read; setter mutates.

## SixDofJoint

Joins the body with each of its three translations and three rotations free, limited or fixed, each with its own motor, like a drawer, a crane's trolley or a shock absorber. Its axes are the entity's X (the twist axis), Y and Z.

### SixDofJoint.Anchor

`vector`

The joint's point in this entity's space, in metres (its scale applies).

All modes; Runtime|Test; pure/read; setter mutates.

### SixDofJoint.BreakForce

`number`

The force, in newtons, beyond which the joint breaks, measured over the last collision step after each physics step; 0 never breaks.

All modes; Runtime|Test; pure/read; setter mutates.

### SixDofJoint.BreakTorque

`number`

The torque, in newton metres, beyond which the joint breaks, measured as BreakForce is; 0 never breaks.

All modes; Runtime|Test; pure/read; setter mutates.

### SixDofJoint.Broken

`boolean`

Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until Broken is set false again, which mends it where it was first made.

All modes; Runtime|Test; pure/read; setter mutates.

### SixDofJoint.CollideConnected

`boolean`

Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into.

All modes; Runtime|Test; pure/read; setter mutates.

### SixDofJoint.ConnectedBody

`Entity?`

The entity whose body this one is joined to: the body of the RigidBody at or above it, else the whole static body its own colliders belong to (an ancestor's, when the ancestor gathers them); null joins the body to the world.

All modes; Runtime|Test; pure/read; setter mutates.

### SixDofJoint.GetForce

`(self: SixDofJoint) -> number`

The force the joint applied over the last collision step of the last physics step, in newtons, as the break test measures it against BreakForce.

All modes; Runtime|Test; pure/read.

### SixDofJoint.GetRotation

`(self: SixDofJoint) -> vector`

The joint's rotation in degrees from the pose it was made in, after the last physics step: its twist about X and its swing about Y and Z.

All modes; Runtime|Test; pure/read.

### SixDofJoint.GetTorque

`(self: SixDofJoint) -> number`

The torque the joint applied over the last collision step of the last physics step, in newton metres, as the break test measures it against BreakTorque.

All modes; Runtime|Test; pure/read.

### SixDofJoint.GetTranslation

`(self: SixDofJoint) -> vector`

The joint's translation in metres along its X, Y and Z axes from the pose it was made in, after the last physics step.

All modes; Runtime|Test; pure/read.

### SixDofJoint.MotorDamping

`number`

The damping ratio of the Position motor's spring: 0 oscillates, 1 is critically damped.

All modes; Runtime|Test; pure/read; setter mutates.

### SixDofJoint.MotorFrequency

`number`

The frequency of the spring a Position motor drives with, in hertz: higher is stiffer (2 Hz is Jolt's default).

All modes; Runtime|Test; pure/read; setter mutates.

### SixDofJoint.MotorMaxForce

`number`

The most force each translation motor applies, in newtons.

All modes; Runtime|Test; pure/read; setter mutates.

### SixDofJoint.MotorMaxTorque

`number`

The most torque each rotation motor applies, in newton metres.

All modes; Runtime|Test; pure/read; setter mutates.

### SixDofJoint.PositionSteps

`number`

The joint's solver position steps: 0 is the world's 2; more corrects its drift harder.

All modes; Runtime|Test; pure/read; setter mutates.

### SixDofJoint.RotationX

`{Mode: SixDofAxisMode, LowerAngle: number, UpperAngle: number, MaxFriction: number, Motor: JointMotorMode, MotorDirection: JointMotorDirection, MotorTargetVelocity: number, MotorTargetAngle: number}`

Rotation about the entity's X axis (the twist).

All modes; Runtime|Test; pure/read; setter mutates.

### SixDofJoint.RotationY

`{Mode: SixDofAxisMode, LowerAngle: number, UpperAngle: number, MaxFriction: number, Motor: JointMotorMode, MotorDirection: JointMotorDirection, MotorTargetVelocity: number, MotorTargetAngle: number}`

Rotation about the entity's Y axis.

All modes; Runtime|Test; pure/read; setter mutates.

### SixDofJoint.RotationZ

`{Mode: SixDofAxisMode, LowerAngle: number, UpperAngle: number, MaxFriction: number, Motor: JointMotorMode, MotorDirection: JointMotorDirection, MotorTargetVelocity: number, MotorTargetAngle: number}`

Rotation about the entity's Z axis.

All modes; Runtime|Test; pure/read; setter mutates.

### SixDofJoint.SwingType

`JointSwingType`

How the Y and Z rotation limits combine: an elliptic Cone (symmetric) or a Pyramid.

All modes; Runtime|Test; pure/read; setter mutates.

### SixDofJoint.TranslationX

`{Mode: SixDofAxisMode, LowerLimit: number, UpperLimit: number, LimitFrequency: number, LimitDamping: number, MaxFriction: number, Motor: JointMotorMode, MotorDirection: JointMotorDirection, MotorTargetVelocity: number, MotorTargetPosition: number}`

Translation along the entity's X axis.

All modes; Runtime|Test; pure/read; setter mutates.

### SixDofJoint.TranslationY

`{Mode: SixDofAxisMode, LowerLimit: number, UpperLimit: number, LimitFrequency: number, LimitDamping: number, MaxFriction: number, Motor: JointMotorMode, MotorDirection: JointMotorDirection, MotorTargetVelocity: number, MotorTargetPosition: number}`

Translation along the entity's Y axis.

All modes; Runtime|Test; pure/read; setter mutates.

### SixDofJoint.TranslationZ

`{Mode: SixDofAxisMode, LowerLimit: number, UpperLimit: number, LimitFrequency: number, LimitDamping: number, MaxFriction: number, Motor: JointMotorMode, MotorDirection: JointMotorDirection, MotorTargetVelocity: number, MotorTargetPosition: number}`

Translation along the entity's Z axis.

All modes; Runtime|Test; pure/read; setter mutates.

### SixDofJoint.VelocitySteps

`number`

The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear train firmer, at a cost for its whole island (an island takes the largest of its joints').

All modes; Runtime|Test; pure/read; setter mutates.

## SkinnedMesh

Deforms the entity's MeshRenderer mesh: its skin follows the nearest Animator on the entity or above it, and its morph targets take weights.

### SkinnedMesh.MorphWeights

`{number}`

One weight in [-1, 1] per morph target of the mesh, in order; a missing weight is the target's default, and an animated weight overrides it.

All modes; Runtime|Test; pure/read; setter mutates.

### SkinnedMesh.SetMorphWeight

`(self: SkinnedMesh, target: string, weight: number) -> ()`

Set the weight of the mesh's morph target named target, growing MorphWeights with the targets' default weights; an error names the target when the mesh has no such target, and a weight outside [-1, 1] raises one.

All modes; Runtime|Test; mutates.

## Sky

The scene's procedural sky (one per scene): an atmosphere lit by its Sun light, with the sun's disc, a moon, stars and a cloud layer; it lights the scene in the Environment's place.

### Sky.CloudSpeed

`vector`

How fast the cloud layer drifts, in metres per second of simulation time along world X and Z.

All modes; Runtime|Test; pure/read; setter mutates.

### Sky.Clouds

`number`

The cloud layer's coverage, from 0 (none) to 1 (all); the layer casts no shadows.

All modes; Runtime|Test; pure/read; setter mutates.

### Sky.DriveLights

`boolean`

Whether the Sun's and the Moon light's rendered colours take the atmosphere's transmittance (reddening at dusk, dark below the horizon; the moon's also its illuminated fraction). The components keep their authored Color, which scripts read.

All modes; Runtime|Test; pure/read; setter mutates.

### Sky.GroundAlbedo

`Color`

The linear albedo of the atmosphere's ground, which brightens the sky above it.

All modes; Runtime|Test; pure/read; setter mutates.

### Sky.Haze

`number`

The density of the atmosphere's aerosols, a multiple of a clear day's (1).

All modes; Runtime|Test; pure/read; setter mutates.

### Sky.Intensity

`number`

The unitless strength of the sky's radiance and of the image-based light it gives.

All modes; Runtime|Test; pure/read; setter mutates.

### Sky.Latitude

`number`

The elevation of the celestial pole above the northern horizon, in degrees: the stars turn about it with the Sun.

All modes; Runtime|Test; pure/read; setter mutates.

### Sky.Moon

`Entity?`

The moon: an entity turned as a DirectionalLight is, the moon toward its local +Z, normally a dim DirectionalLight (the moonlight), which owns the shadow cascades while the Sun is below the horizon; its phase follows its angle from the Sun. Null: no moon.

All modes; Runtime|Test; pure/read; setter mutates.

### Sky.MoonSize

`number`

The angular diameter of the moon's disc, in degrees.

All modes; Runtime|Test; pure/read; setter mutates.

### Sky.NorthAngle

`number`

The direction of north, in degrees about +Y from -Z (counter-clockwise seen from above).

All modes; Runtime|Test; pure/read; setter mutates.

### Sky.Overcast

`number`

How far the sky turns toward a grey overcast, from 0 (clear) to 1 (a storm's); it dims the sun's and the moon's discs and, with DriveLights, the sun.

All modes; Runtime|Test; pure/read; setter mutates.

### Sky.Stars

`number`

The brightness of the stars, faded by the sky's own brightness; 0 draws none.

All modes; Runtime|Test; pure/read; setter mutates.

### Sky.Sun

`Entity?`

The sun: an entity with a DirectionalLight, whose direction, Color and Intensity light the atmosphere; null takes the scene's first DirectionalLight. It owns the fog's glow, and the shadow cascades while it is above the horizon.

All modes; Runtime|Test; pure/read; setter mutates.

### Sky.SunDisc

`number`

The brightness of the sun's disc, a multiple of its physical radiance (1: the Sun light's illuminance over the disc); its size is the Sun light's LightAngle; 0 draws no disc.

All modes; Runtime|Test; pure/read; setter mutates.

## SliderJoint

Joins the body of the RigidBody at or above the entity to another body or the world so it only moves along an axis without turning, like a piston or a rail, with optional limits, motor and breaking.

### SliderJoint.Anchor

`vector`

The joint's point in this entity's space, in metres (its scale applies).

All modes; Runtime|Test; pure/read; setter mutates.

### SliderJoint.Axis

`vector`

The axis the body moves along, in this entity's space; positive positions move it along the axis. Normalized when used; a zero axis makes the joint invalid.

All modes; Runtime|Test; pure/read; setter mutates.

### SliderJoint.BreakForce

`number`

The force, in newtons, beyond which the joint breaks, measured over the last collision step after each physics step; 0 never breaks.

All modes; Runtime|Test; pure/read; setter mutates.

### SliderJoint.BreakTorque

`number`

The torque, in newton metres, beyond which the joint breaks, measured as BreakForce is; 0 never breaks.

All modes; Runtime|Test; pure/read; setter mutates.

### SliderJoint.Broken

`boolean`

Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until Broken is set false again, which mends it where it was first made.

All modes; Runtime|Test; pure/read; setter mutates.

### SliderJoint.CollideConnected

`boolean`

Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into.

All modes; Runtime|Test; pure/read; setter mutates.

### SliderJoint.ConnectedBody

`Entity?`

The entity whose body this one is joined to: the body of the RigidBody at or above it, else the whole static body its own colliders belong to (an ancestor's, when the ancestor gathers them); null joins the body to the world.

All modes; Runtime|Test; pure/read; setter mutates.

### SliderJoint.GetForce

`(self: SliderJoint) -> number`

The force the joint applied over the last collision step of the last physics step, in newtons, as the break test measures it against BreakForce.

All modes; Runtime|Test; pure/read.

### SliderJoint.GetPosition

`(self: SliderJoint) -> number`

The slider's position in metres along Axis from the pose it was made in, after the last physics step.

All modes; Runtime|Test; pure/read.

### SliderJoint.GetTorque

`(self: SliderJoint) -> number`

The torque the joint applied over the last collision step of the last physics step, in newton metres, as the break test measures it against BreakTorque.

All modes; Runtime|Test; pure/read.

### SliderJoint.LimitDamping

`number`

The damping ratio of the limits' spring: 0 oscillates, 1 is critically damped.

All modes; Runtime|Test; pure/read; setter mutates.

### SliderJoint.LimitFrequency

`number`

The frequency of the spring that softens the limits, in hertz: 0 holds them rigidly; above 0 the joint gives past a limit and springs back, and equal limits hold it to that pose like a spring.

All modes; Runtime|Test; pure/read; setter mutates.

### SliderJoint.LowerLimit

`number`

The smallest position, in metres from the authored pose, while UseLimits holds.

All modes; Runtime|Test; pure/read; setter mutates.

### SliderJoint.MaxFrictionForce

`number`

The friction force, in newtons, that resists sliding while the motor is Off.

All modes; Runtime|Test; pure/read; setter mutates.

### SliderJoint.Motor

`JointMotorMode`

What the motor does: Off, drive to a target velocity, or drive to a target through a spring.

All modes; Runtime|Test; pure/read; setter mutates.

### SliderJoint.MotorDamping

`number`

The damping ratio of the Position motor's spring: 0 oscillates, 1 is critically damped.

All modes; Runtime|Test; pure/read; setter mutates.

### SliderJoint.MotorDirection

`JointMotorDirection`

Which way the motor may push: Both, or only the Positive or Negative way, so it drives the joint one way and lets it go the other.

All modes; Runtime|Test; pure/read; setter mutates.

### SliderJoint.MotorFrequency

`number`

The frequency of the spring a Position motor drives with, in hertz: higher is stiffer (2 Hz is Jolt's default).

All modes; Runtime|Test; pure/read; setter mutates.

### SliderJoint.MotorMaxForce

`number`

The most force the motor applies, in newtons.

All modes; Runtime|Test; pure/read; setter mutates.

### SliderJoint.MotorTargetPosition

`number`

The position a Position motor drives to, in metres from the authored pose; clamped to the limits while UseLimits holds.

All modes; Runtime|Test; pure/read; setter mutates.

### SliderJoint.MotorTargetVelocity

`number`

The velocity a Velocity motor drives to, in metres per second.

All modes; Runtime|Test; pure/read; setter mutates.

### SliderJoint.PositionSteps

`number`

The joint's solver position steps: 0 is the world's 2; more corrects its drift harder.

All modes; Runtime|Test; pure/read; setter mutates.

### SliderJoint.UpperLimit

`number`

The largest position, in metres from the authored pose, while UseLimits holds; equal limits without a LimitFrequency make the joint invalid (use a FixedJoint).

All modes; Runtime|Test; pure/read; setter mutates.

### SliderJoint.UseLimits

`boolean`

Whether the position stays between LowerLimit and UpperLimit.

All modes; Runtime|Test; pure/read; setter mutates.

### SliderJoint.VelocitySteps

`number`

The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear train firmer, at a cost for its whole island (an island takes the largest of its joints').

All modes; Runtime|Test; pure/read; setter mutates.

## SphereCollider

A sphere-shaped collider in the entity's space.

### SphereCollider.IsTrigger

`boolean`

Whether the collider only detects overlaps instead of colliding.

All modes; Runtime|Test; pure/read; setter mutates.

### SphereCollider.Offset

`vector`

The sphere centre relative to the entity, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### SphereCollider.Radius

`number`

The sphere radius, in metres; at least 1 mm.

All modes; Runtime|Test; pure/read; setter mutates.

## SpotLight

A cone of light shining down the entity's local -Z axis.

### SpotLight.CastShadows

`boolean`

Whether the light casts soft shadows (shadow atlas budget applies).

All modes; Runtime|Test; pure/read; setter mutates.

### SpotLight.Color

`Color`

The linear light colour.

All modes; Runtime|Test; pure/read; setter mutates.

### SpotLight.InnerConeAngle

`number`

The angle from the axis inside which the light is at full strength, in degrees; below OuterConeAngle.

All modes; Runtime|Test; pure/read; setter mutates.

### SpotLight.Intensity

`number`

The unitless brightness multiplied with Color.

All modes; Runtime|Test; pure/read; setter mutates.

### SpotLight.OuterConeAngle

`number`

The angle from the axis at which the light fades to zero, in degrees.

All modes; Runtime|Test; pure/read; setter mutates.

### SpotLight.Range

`number`

The distance at which the light's falloff reaches zero, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### SpotLight.SourceRadius

`number`

The radius of the emitting disc, in metres; widens highlights and shadow penumbrae.

All modes; Runtime|Test; pure/read; setter mutates.

## SpriteAnimator

Plays a clip of the SpriteRenderer's sprite sheet, one step per clip frame for its ticks, driven by the fixed step.

### SpriteAnimator.Clip

`string`

The name of the sheet's clip to play; empty plays nothing. A value a script writes holds at most 4096 bytes of text.

All modes; Runtime|Test; pure/read; setter mutates.

### SpriteAnimator.Play

`(self: SpriteAnimator, clip: string) -> ()`

Play the sheet's clip named clip from its first step, which shows at the next fixed step's SpriteAnimation phase.

All modes; Runtime|Test; mutates.

### SpriteAnimator.Playing

`boolean`

Whether the clip advances each fixed step; a clip without Loop clears it after its last step and holds its last frame.

All modes; Runtime|Test; pure/read; setter mutates.

### SpriteAnimator.Step

`number`

The index of the clip step shown.

All modes; Runtime|Test; pure/read; setter mutates.

### SpriteAnimator.StepTicks

`number`

How many fixed steps the current clip step has been shown.

All modes; Runtime|Test; pure/read; setter mutates.

### SpriteAnimator.Stop

`(self: SpriteAnimator) -> ()`

Stop advancing the clip; the frame shown stays.

All modes; Runtime|Test; mutates.

## SpriteRenderer

Draws a sprite: a sprite sheet frame or a texture in the entity's XY plane.

### SpriteRenderer.Color

`Color`

The linear colour every texel is multiplied with, with opacity in the fourth component.

All modes; Runtime|Test; pure/read; setter mutates.

### SpriteRenderer.FlipX

`boolean`

Whether the image is mirrored left to right about its pivot.

All modes; Runtime|Test; pure/read; setter mutates.

### SpriteRenderer.FlipY

`boolean`

Whether the image is mirrored top to bottom about its pivot.

All modes; Runtime|Test; pure/read; setter mutates.

### SpriteRenderer.Frame

`number`

The index of the sheet's frame to draw; an index the sheet lacks draws nothing (SPRITE_FRAME_OUT_OF_RANGE).

All modes; Runtime|Test; pure/read; setter mutates.

### SpriteRenderer.Lit

`boolean`

Whether 2D lights light the sprite; an unlit sprite keeps its texels unchanged.

All modes; Runtime|Test; pure/read; setter mutates.

### SpriteRenderer.NormalMap

`AssetRef?`

A lit sprite's tangent-space normal map, laid like its image; point lights then light it by the angle to the light. Null: flat.

All modes; Runtime|Test; pure/read; setter mutates.

### SpriteRenderer.OrderInLayer

`number`

The draw order within the sorting layer: higher values draw over lower ones, equal values in canonical entity order.

All modes; Runtime|Test; pure/read; setter mutates.

### SpriteRenderer.PixelsPerUnit

`number`

How many texels of the image make one unit of the entity's local space; the sprite's size is its texels divided by this.

All modes; Runtime|Test; pure/read; setter mutates.

### SpriteRenderer.SetFrameByName

`(self: SpriteRenderer, name: string) -> ()`

Set Frame to the index of the sprite sheet's frame named name; an error names the sheet when it has no such frame.

All modes; Runtime|Test; mutates.

### SpriteRenderer.Sheet

`AssetRef?`

The sprite sheet whose frame Frame is drawn; null draws Texture whole.

All modes; Runtime|Test; pure/read; setter mutates.

### SpriteRenderer.SortingLayer

`string`

The sorting layer name from project settings; later layers draw over earlier ones, and an undeclared name draws in the first. A value a script writes holds at most 4096 bytes of text.

All modes; Runtime|Test; pure/read; setter mutates.

### SpriteRenderer.Texture

`AssetRef?`

The texture drawn whole, pivoted at its centre, when Sheet is null; null draws the built-in white square.

All modes; Runtime|Test; pure/read; setter mutates.

## Static

Marks scenery that rarely moves, so the renderer keeps its meshes in the static set instead of extracting them every frame; moving a static entity is correct but rebuilds its cell and renders it without interpolation.

### Static.Scope

`StaticScope`

What the component covers: the entity and its descendants, the entity alone, or nothing below it (an opt-out inside a static subtree).

All modes; Runtime|Test; pure/read; setter mutates.

## SubScene

An anchor whose island, another scene, a play session places under it at a tick the simulation fixes, by script, by distance or at the start, and destroys again at an unload; the island's entities get ids derived from the anchor's.

### SubScene.ActivationDelayTicks

`number`

World ticks from a load request to the island's placement: the window its preparation has.

All modes; Runtime|Test; pure/read; setter mutates.

### SubScene.ActivationTick

`number`

The world tick the pending or last load placed, or places, the island at; written by the engine only.

All modes; Runtime|Test; pure/read.

### SubScene.Center

`vector`

The point Distance measures to, in the anchor's space.

All modes; Runtime|Test; pure/read; setter mutates.

### SubScene.Load

`(self: SubScene) -> ()`

Request this anchor's island: an Unloaded or Failed anchor goes Preparing with ActivationTick the world's tick now plus ActivationDelayTicks, and the SubScenes phase of that tick places it (OnSubSceneLoaded then follows); a load while Unloading keeps the island. Preparing and Loaded anchors are unchanged. Works in a play session.

All modes; Runtime|Test; mutates.

### SubScene.LoadDistance

`number`

Distance loads the island when Source comes within this distance of Center.

All modes; Runtime|Test; pure/read; setter mutates.

### SubScene.LoadOnStart

`boolean`

A Manual anchor's island is placed at the session's start, with the world.

All modes; Runtime|Test; pure/read; setter mutates.

### SubScene.Mode

`SubSceneMode`

What loads the island: scripts (Manual) or the Source entity's distance (Distance).

All modes; Runtime|Test; pure/read; setter mutates.

### SubScene.Proxy

`Entity?`

The island's far silhouette, which the engine disables while the island is loaded; null for none.

All modes; Runtime|Test; pure/read; setter mutates.

### SubScene.Scene

`AssetRef?`

The island: a scene authored in world space, placed under this anchor (keep the anchor's transform the identity).

All modes; Runtime|Test; pure/read; setter mutates.

### SubScene.Source

`Entity?`

Distance's moving entity (the boat, the player), whose world position is measured.

All modes; Runtime|Test; pure/read; setter mutates.

### SubScene.State

`SubSceneState`

Where the island is; written by the engine only.

All modes; Runtime|Test; pure/read.

### SubScene.Unload

`(self: SubScene) -> ()`

Release this anchor's island: a Loaded anchor goes Unloading and the next SubScenes phase destroys the island (OnSubSceneUnloaded then follows); a Preparing one is cancelled to Unloaded. Unloaded, Unloading and Failed anchors are unchanged. Works in a play session.

All modes; Runtime|Test; mutates.

### SubScene.UnloadDistance

`number`

Distance unloads the island when Source goes beyond this distance of Center; at least LoadDistance.

All modes; Runtime|Test; pure/read; setter mutates.

## SwingTwistJoint

A ball and socket whose swing and twist are limited and can be motorized, like a shoulder or a bucket's bail. The entity's X axis is the twist axis; PlaneHalfConeAngle limits its swing about the entity's Y axis and NormalHalfConeAngle about its Z axis (Jolt's plane axis is the entity's Z).

### SwingTwistJoint.Anchor

`vector`

The joint's point in this entity's space, in metres (its scale applies); the entity's X axis is its twist axis, and PlaneHalfConeAngle limits its swing about the entity's Y axis and NormalHalfConeAngle about its Z axis.

All modes; Runtime|Test; pure/read; setter mutates.

### SwingTwistJoint.BreakForce

`number`

The force, in newtons, beyond which the joint breaks, measured over the last collision step after each physics step; 0 never breaks.

All modes; Runtime|Test; pure/read; setter mutates.

### SwingTwistJoint.BreakTorque

`number`

The torque, in newton metres, beyond which the joint breaks, measured as BreakForce is; 0 never breaks.

All modes; Runtime|Test; pure/read; setter mutates.

### SwingTwistJoint.Broken

`boolean`

Whether the joint is broken: the physics sets it when the joint breaks (OnJointBreak), and a broken joint joins nothing until Broken is set false again, which mends it where it was first made.

All modes; Runtime|Test; pure/read; setter mutates.

### SwingTwistJoint.CollideConnected

`boolean`

Whether the two joined bodies still collide with each other; false keeps them apart, with no contact or collision event between them, over all of each body: every collider of a static body an ancestor gathers the connected entity's colliders into.

All modes; Runtime|Test; pure/read; setter mutates.

### SwingTwistJoint.ConnectedBody

`Entity?`

The entity whose body this one is joined to: the body of the RigidBody at or above it, else the whole static body its own colliders belong to (an ancestor's, when the ancestor gathers them); null joins the body to the world.

All modes; Runtime|Test; pure/read; setter mutates.

### SwingTwistJoint.GetForce

`(self: SwingTwistJoint) -> number`

The force the joint applied over the last collision step of the last physics step, in newtons, as the break test measures it against BreakForce.

All modes; Runtime|Test; pure/read.

### SwingTwistJoint.GetSwingAngles

`(self: SwingTwistJoint) -> (number, number)`

The joint's swing in degrees from the pose it was made in, after the last physics step: about the entity's Y axis (limited by PlaneHalfConeAngle) and about its Z axis (limited by NormalHalfConeAngle).

All modes; Runtime|Test; pure/read.

### SwingTwistJoint.GetTorque

`(self: SwingTwistJoint) -> number`

The torque the joint applied over the last collision step of the last physics step, in newton metres, as the break test measures it against BreakTorque.

All modes; Runtime|Test; pure/read.

### SwingTwistJoint.GetTwistAngle

`(self: SwingTwistJoint) -> number`

The joint's twist about its twist axis (the entity's X axis) in degrees from the pose it was made in, after the last physics step.

All modes; Runtime|Test; pure/read.

### SwingTwistJoint.MaxFrictionTorque

`number`

The friction torque, in newton metres, that resists turning while the motors are Off.

All modes; Runtime|Test; pure/read; setter mutates.

### SwingTwistJoint.MotorDamping

`number`

The damping ratio of the Position motor's spring: 0 oscillates, 1 is critically damped.

All modes; Runtime|Test; pure/read; setter mutates.

### SwingTwistJoint.MotorFrequency

`number`

The frequency of the spring a Position motor drives with, in hertz: higher is stiffer (2 Hz is Jolt's default).

All modes; Runtime|Test; pure/read; setter mutates.

### SwingTwistJoint.MotorMaxTorque

`number`

The most torque each motor applies, in newton metres.

All modes; Runtime|Test; pure/read; setter mutates.

### SwingTwistJoint.MotorTargetAngularVelocity

`vector`

The angular velocity Velocity motors drive to, in degrees per second about the joint's X, Y and Z axes.

All modes; Runtime|Test; pure/read; setter mutates.

### SwingTwistJoint.MotorTargetRotation

`Quat`

The rotation Position motors drive to, relative to the authored pose, in the joint's frame (X the twist axis); normalized when used.

All modes; Runtime|Test; pure/read; setter mutates.

### SwingTwistJoint.NormalHalfConeAngle

`number`

The most the twist axis swings about the entity's Z axis, in degrees.

All modes; Runtime|Test; pure/read; setter mutates.

### SwingTwistJoint.PlaneHalfConeAngle

`number`

The most the twist axis swings about the entity's Y axis, in degrees.

All modes; Runtime|Test; pure/read; setter mutates.

### SwingTwistJoint.PositionSteps

`number`

The joint's solver position steps: 0 is the world's 2; more corrects its drift harder.

All modes; Runtime|Test; pure/read; setter mutates.

### SwingTwistJoint.SwingMotor

`JointMotorMode`

What the swing motor does: Off, drive to a target angular velocity, or to MotorTargetRotation.

All modes; Runtime|Test; pure/read; setter mutates.

### SwingTwistJoint.SwingType

`JointSwingType`

How the swing is limited: an elliptic Cone or a Pyramid of the two half angles.

All modes; Runtime|Test; pure/read; setter mutates.

### SwingTwistJoint.TwistMaxAngle

`number`

The largest twist about the twist axis, in degrees from the authored pose.

All modes; Runtime|Test; pure/read; setter mutates.

### SwingTwistJoint.TwistMinAngle

`number`

The smallest twist about the twist axis, in degrees from the authored pose; above TwistMaxAngle the joint is invalid.

All modes; Runtime|Test; pure/read; setter mutates.

### SwingTwistJoint.TwistMotor

`JointMotorMode`

What the twist motor does: Off, drive to a target angular velocity, or to MotorTargetRotation.

All modes; Runtime|Test; pure/read; setter mutates.

### SwingTwistJoint.VelocitySteps

`number`

The joint's solver velocity steps: 0 is the world's 10; more makes a long chain, a heavy load on a light link or a jammed gear train firmer, at a cost for its whole island (an island takes the largest of its joints').

All modes; Runtime|Test; pure/read; setter mutates.

## TaskHandle

An opaque coroutine handle owned by one script VM.

## Terrain

A heightfield laid out under the entity and drawn with up to eight material layers blended by two splat maps; sculpt, paint and cut holes in it with terrain.edit.

### Terrain.CastShadows

`boolean`

Whether the terrain casts shadows from its lights, within each light's ShadowDistance (a terrain made before version 2 casts none until set).

All modes; Runtime|Test; pure/read; setter mutates.

### Terrain.HeightScale

`number`

The height of the largest heightfield sample above the entity's origin, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### Terrain.Heightfield

`AssetRef?`

The heightfield whose samples shape the terrain, its holes cut from what is drawn and what collides; null draws nothing.

All modes; Runtime|Test; pure/read; setter mutates.

### Terrain.Layers

`{{BaseColorMap: AssetRef?, NormalMap: AssetRef?, Tint: Color, Tiling: number, Roughness: number, Metallic: number, Triplanar: boolean, Surface: string, Friction: number, Restitution: number}}`

At most eight material layers: the first four weighed by SplatMap's red, green, blue and alpha channels, the next four by SplatMap2's; empty draws one white layer. A value a script writes holds at most 4096 bytes of text.

All modes; Runtime|Test; pure/read; setter mutates.

### Terrain.LodBias

`number`

Scales the distances at which the terrain's chunks drop detail; above 1 keeps detail farther.

All modes; Runtime|Test; pure/read; setter mutates.

### Terrain.ReceiveShadows

`boolean`

Whether shadows fall on the terrain.

All modes; Runtime|Test; pure/read; setter mutates.

### Terrain.SampleHeight

`(self: Terrain, position: vector) -> number?`

Read the world-space height of the terrain's surface under the world point position (its XZ in the terrain's local space, the surface there, back to world space); nil outside the terrain, over a hole or without a loaded heightfield.

All modes; Runtime|Test; pure/read.

### Terrain.SampleLayer

`(self: Terrain, position: vector) -> number?`

Read the layer (1-based) of the terrain cell under the world point position: the layer whose splat weight is largest at the cell's centre, ties to the lower, the one a TerrainCollider's contacts use there when it names a Surface; nil where SampleHeight is nil or when a splat map is not a raw data texture.

All modes; Runtime|Test; pure/read.

### Terrain.SampleNormal

`(self: Terrain, position: vector) -> vector?`

Read the world-space unit normal of the terrain's surface under the world point position; nil where SampleHeight is nil.

All modes; Runtime|Test; pure/read.

### Terrain.ShadowLodOffset

`number`

How many levels of detail coarser than its view's level each chunk casts its shadow with, clamped to the coarsest level: fewer triangles for the shadow maps.

All modes; Runtime|Test; pure/read; setter mutates.

### Terrain.Size

`vector`

The terrain's extent along its local X and Z axes from the entity's origin, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### Terrain.SplatMap

`AssetRef?`

The texture whose channels weigh the first four layers per point (a data texture, imported with Usage Linear and Compression None); null draws the first layer alone.

All modes; Runtime|Test; pure/read; setter mutates.

### Terrain.SplatMap2

`AssetRef?`

The texture whose channels weigh the fifth to eighth layers per point, a data texture of SplatMap's size (terrain.edit makes it at the first paint of one of them); null weighs them nothing.

All modes; Runtime|Test; pure/read; setter mutates.

### Terrain.TriplanarSlope

`number`

The slope from level, in degrees, past which a Triplanar layer blends from its top projection to its side projections, which it takes alone 10 degrees steeper.

All modes; Runtime|Test; pure/read; setter mutates.

## TerrainCollider

The entity's Terrain as a static height field in the physics world, colliding with exactly the surface that is drawn.

### TerrainCollider.Friction

`number`

The friction coefficient of the terrain's own static body (unused when the terrain joins another body, as Layer, and replaced by a ColliderSurface on the entity); a contact uses the geometric mean of its two sides' values.

All modes; Runtime|Test; pure/read; setter mutates.

### TerrainCollider.Layer

`string`

Physics layer name from project settings, of the terrain's own static body (unused when the terrain joins another body: a RigidBody on or above the entity, or a collider-only ancestor's). A value a script writes holds at most 4096 bytes of text.

All modes; Runtime|Test; pure/read; setter mutates.

### TerrainCollider.Restitution

`number`

The bounciness of the terrain's own static body, from 0 to 1 (unused when the terrain joins another body, as Layer, and replaced by a ColliderSurface on the entity); a contact uses the larger of its two sides' values.

All modes; Runtime|Test; pure/read; setter mutates.

## Text

Draws a text string on the screen or in the world.

### Text.Alignment

`TextAlignment`

How the lines are aligned to each other.

All modes; Runtime|Test; pure/read; setter mutates.

### Text.Anchor

`vector`

Screen space: the point of the viewport the text is placed at, normalized: (0, 0) is the top-left corner and (1, 1) the bottom-right, X to the right and Y down; (0.5, 0.5) is the centre.

All modes; Runtime|Test; pure/read; setter mutates.

### Text.Billboard

`boolean`

Whether world-space text always faces the camera.

All modes; Runtime|Test; pure/read; setter mutates.

### Text.Color

`Color`

The linear text colour with opacity in the fourth component.

All modes; Runtime|Test; pure/read; setter mutates.

### Text.Font

`AssetRef?`

The font; null uses the default font.

All modes; Runtime|Test; pure/read; setter mutates.

### Text.Offset

`vector`

Screen space: a further offset from the anchor in pixels at the 1080p reference resolution (scaled with the viewport's height), X to the right and Y down.

All modes; Runtime|Test; pure/read; setter mutates.

### Text.Pivot

`vector`

The point of the text block that sits on the anchor (Screen space) or at the entity's origin (World space), normalized to the block: (0, 0) is its top-left corner and (1, 1) its bottom-right.

All modes; Runtime|Test; pure/read; setter mutates.

### Text.Size

`number`

The em size. Screen space: pixels at the 1080p reference resolution, scaled by the viewport's height / 1080. World space: an em of Size / 100 metres (100 world-text pixels per metre) before the entity's scale, in the entity's local XY plane or facing the camera with Billboard, so the default 32 is 0.32 m.

All modes; Runtime|Test; pure/read; setter mutates.

### Text.Space

`TextSpace`

Whether the text is placed on the screen or in the world.

All modes; Runtime|Test; pure/read; setter mutates.

### Text.Text

`string`

The UTF-8 text; a line feed starts a new line. A value a script writes holds at most 4096 bytes of text.

All modes; Runtime|Test; pure/read; setter mutates.

## TilemapCollider

The solid cells of a tilemap as 2D colliders: each chunk's solid cells merged into boxes, one static compound without a RigidBody2D.

### TilemapCollider.IsTrigger

`boolean`

Whether the collider only detects overlaps instead of colliding.

All modes; Runtime|Test; pure/read; setter mutates.

### TilemapCollider.Tilemap

`AssetRef?`

The tilemap whose solid cells collide; null takes the entity's TilemapRenderer.Tilemap.

All modes; Runtime|Test; pure/read; setter mutates.

## TilemapRenderer

Draws a tilemap's tiles in the entity's XY plane, each tile as a sprite of its palette entry's sheet frame.

### TilemapRenderer.Color

`Color`

The linear colour every tile's texels are multiplied with, with opacity in the fourth component.

All modes; Runtime|Test; pure/read; setter mutates.

### TilemapRenderer.Lit

`boolean`

Whether 2D lights light the tiles; unlit tiles keep their texels unchanged.

All modes; Runtime|Test; pure/read; setter mutates.

### TilemapRenderer.OrderInLayer

`number`

The draw order within the sorting layer, among the sprites: higher values draw over lower ones, equal values in canonical entity order.

All modes; Runtime|Test; pure/read; setter mutates.

### TilemapRenderer.PixelsPerUnit

`number`

How many texels of a tile's frame make one unit of the entity's local space, as a sprite's.

All modes; Runtime|Test; pure/read; setter mutates.

### TilemapRenderer.SortingLayer

`string`

The sorting layer name from project settings; the tilemap sorts with the sprites, and an undeclared name draws in the first. A value a script writes holds at most 4096 bytes of text.

All modes; Runtime|Test; pure/read; setter mutates.

### TilemapRenderer.Tilemap

`AssetRef?`

The tilemap whose tiles are drawn; null draws nothing.

All modes; Runtime|Test; pure/read; setter mutates.

## Trail

Draws a ribbon behind the entity from the positions it recorded, unlit and fogged, after the particles: width and colour over its age or length, a texture along it, facing the camera or lying on a surface. Presentation only, like particles.

### Trail.Alignment

`TrailAlignment`

Whether the ribbon faces the camera or lies flat across SurfaceNormal.

All modes; Runtime|Test; pure/read; setter mutates.

### Trail.Blend

`ParticleBlend`

How the ribbon is blended into the image.

All modes; Runtime|Test; pure/read; setter mutates.

### Trail.Clear

`(self: Trail) -> ()`

Drop every recorded point of the trail; it records on from its entity's next position.

All modes; Runtime|Test; mutates.

### Trail.Color

`Color`

The ribbon's linear colour with opacity in the fourth component.

All modes; Runtime|Test; pure/read; setter mutates.

### Trail.ColorKeys

`{{Time: number, Color: Color}}`

At most eight colours multiplying Color along the trail, in ascending Time (by CurveAxis), interpolated linearly; empty keeps Color.

All modes; Runtime|Test; pure/read; setter mutates.

### Trail.CurveAxis

`TrailCurveAxis`

Whether the keys' Time is a point's age over Lifetime or its distance from the head over the trail's length.

All modes; Runtime|Test; pure/read; setter mutates.

### Trail.Emitting

`boolean`

Whether the trail records new points; its recorded points age out either way.

All modes; Runtime|Test; pure/read; setter mutates.

### Trail.GetPointCount

`(self: Trail) -> number`

Read the trail's recorded points after the last Particles phase (0 before the first). Trails are presentation state the frame phase records, so the count depends on frame pacing: it raises an error in a fixed-step callback (OnFixedUpdate, a task, a physics, animation or UI event) and is read in OnUpdate, OnLateUpdate or a test case; never let it drive gameplay.

All modes; Runtime|Test; pure/read.

### Trail.Intensity

`number`

Multiplies the colour (not its opacity), so above 1 the ribbon is brighter than white and blooms.

All modes; Runtime|Test; pure/read; setter mutates.

### Trail.Interval

`number`

The distance in metres (Distance) or the time in seconds (Time) between points; 0 records one every tick.

All modes; Runtime|Test; pure/read; setter mutates.

### Trail.Lifetime

`number`

How long a point lives on the world's clock, in seconds.

All modes; Runtime|Test; pure/read; setter mutates.

### Trail.MaxPoints

`number`

The most points held; past it the oldest drops.

All modes; Runtime|Test; pure/read; setter mutates.

### Trail.Spacing

`TrailSpacing`

Whether a new point is recorded by the distance moved or by the time passed since the last.

All modes; Runtime|Test; pure/read; setter mutates.

### Trail.SurfaceNormal

`vector`

The world-space normal of the plane a Surface ribbon lies in (up for a wake); not zero.

All modes; Runtime|Test; pure/read; setter mutates.

### Trail.Texture

`AssetRef?`

The ribbon's texture, its U across and V along the trail; null draws it white.

All modes; Runtime|Test; pure/read; setter mutates.

### Trail.TextureMode

`TrailTextureMode`

Whether the texture stretches once over the trail or repeats every TileLength metres.

All modes; Runtime|Test; pure/read; setter mutates.

### Trail.TileLength

`number`

The length one repeat of the texture covers with Tile, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### Trail.Width

`number`

The ribbon's width in metres, which WidthKeys scale along it.

All modes; Runtime|Test; pure/read; setter mutates.

### Trail.WidthKeys

`{{Time: number, Size: number}}`

At most eight factors of Width along the trail, in ascending Time (by CurveAxis), interpolated linearly; empty keeps Width.

All modes; Runtime|Test; pure/read; setter mutates.

## Transform

Positions, rotates and scales the entity relative to its parent.

### Transform.EulerAngles

`vector`

Rotation relative to the parent as Euler angles in degrees, applied Z, then X, then Y.

All modes; Runtime|Test; pure/read; setter mutates.

### Transform.Forward

`(self: Transform) -> vector`

World direction of local -Z.

All modes; Runtime|Test; pure/read.

### Transform.InverseTransformPoint

`(self: Transform, point: vector) -> vector`

Transform a world point into local space.

All modes; Runtime|Test; pure/read.

### Transform.LookAt

`(self: Transform, target: vector, up: vector?) -> ()`

Face the target using world up +Y by default; reject coincident or parallel directions.

All modes; Runtime|Test; mutates.

### Transform.RenderPosition

`vector`

The rendered world position, interpolated between fixed steps, in metres (read-only).

All modes; Runtime|Test; pure/read.

### Transform.RenderRotation

`Quat`

The rendered world rotation, interpolated between fixed steps (read-only).

All modes; Runtime|Test; pure/read.

### Transform.Right

`(self: Transform) -> vector`

World direction of local +X.

All modes; Runtime|Test; pure/read.

### Transform.Rotate

`(self: Transform, eulerDegrees: vector, space: Space?) -> ()`

Rotate using deterministic Z-X-Y Euler degrees in Local space by default.

All modes; Runtime|Test; mutates.

Argument 3: Space (optional); default Local.

### Transform.Rotation

`Quat`

Rotation relative to the parent: a unit quaternion written [x, y, z, w].

All modes; Runtime|Test; pure/read; setter mutates.

### Transform.Scale

`vector`

Scale along the local axes; each component's magnitude is at least 0.0001.

All modes; Runtime|Test; pure/read; setter mutates.

### Transform.Teleport

`(self: Transform, position: vector?, rotation: Quat?) -> ()`

Set optional world pose and reset interpolation.

All modes; Runtime|Test; mutates.

### Transform.TransformDirection

`(self: Transform, direction: vector) -> vector`

Rotate a direction into world space without translation or scale.

All modes; Runtime|Test; pure/read.

### Transform.TransformPoint

`(self: Transform, point: vector) -> vector`

Transform a point using world translation, rotation and scale.

All modes; Runtime|Test; pure/read.

### Transform.Translate

`(self: Transform, delta: vector, space: Space?) -> ()`

Translate in Local orientation by default, or World axes.

All modes; Runtime|Test; mutates.

Argument 3: Space (optional); default Local.

### Transform.Translation

`vector`

Position relative to the parent, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### Transform.Up

`(self: Transform) -> vector`

World direction of local +Y.

All modes; Runtime|Test; pure/read.

### Transform.WorldPosition

`vector`

Position in world space, in metres; writing it moves the entity through its parent.

All modes; Runtime|Test; pure/read; setter mutates.

### Transform.WorldRotation

`Quat`

Rotation in world space; writing it rotates the entity through its parent.

All modes; Runtime|Test; pure/read; setter mutates.

### Transform.WorldScale

`vector`

Approximate scale in world space (read-only: a sheared parent chain has no exact one).

All modes; Runtime|Test; pure/read.

## UiButton

A UI button: a pointer click or Submit while focused raises OnUiClick.

### UiButton.Focusable

`boolean`

Whether the widget takes keyboard and gamepad focus, from navigation, Ui.SetFocus or a pointer press; false: a press still activates it.

All modes; Runtime|Test; pure/read; setter mutates.

### UiButton.Interactable

`boolean`

Whether the widget takes the pointer, focus and input; false shows its Disabled tint and raises no event.

All modes; Runtime|Test; pure/read; setter mutates.

## UiCanvas

The root of a UI tree, laid out over the whole scene image in scene pixels and drawn after the game's text, or, in World mode, laid out in its own canvas pixels and drawn as a rectangle in the world.

### UiCanvas.DefaultFocus

`Entity?`

The UI widget keyboard and gamepad navigation focuses first while nothing has focus; null: navigation starts only from a pointer press or Ui.SetFocus.

All modes; Runtime|Test; pure/read; setter mutates.

### UiCanvas.Font

`AssetRef?`

The font of the canvas's texts whose own Font is null; null uses the default font.

All modes; Runtime|Test; pure/read; setter mutates.

### UiCanvas.PixelSnap

`boolean`

Rounds every element's corners to whole scene pixels, so images and clips land on pixel corners.

All modes; Runtime|Test; pure/read; setter mutates.

### UiCanvas.PixelsPerUnit

`number`

A World canvas's canvas pixels per world unit: its rectangle is WorldWidth x WorldHeight over this, centred on the entity.

All modes; Runtime|Test; pure/read; setter mutates.

### UiCanvas.ReferenceHeight

`number`

MatchHeight: the canvas's height in canvas units, so one unit is the scene's height / ReferenceHeight scene pixels.

All modes; Runtime|Test; pure/read; setter mutates.

### UiCanvas.RenderMode

`UiCanvasRenderMode`

Screen draws the canvas over the scene image; World draws it as a rectangle in the world at the entity's transform, depth-tested against the scene.

All modes; Runtime|Test; pure/read; setter mutates.

### UiCanvas.ScaleFactor

`number`

ConstantPixelSize: the scene pixels per canvas unit.

All modes; Runtime|Test; pure/read; setter mutates.

### UiCanvas.ScaleMode

`UiScaleMode`

How canvas units map to scene pixels.

All modes; Runtime|Test; pure/read; setter mutates.

### UiCanvas.SortOrder

`number`

Canvases draw in ascending SortOrder, ties in entity order; a later canvas draws over earlier ones.

All modes; Runtime|Test; pure/read; setter mutates.

### UiCanvas.Theme

`{Normal: Color, Hovered: Color, Pressed: Color, Focused: Color, Disabled: Color}`

The state tints of the canvas's widgets (buttons, toggles, sliders, scroll views and text inputs).

All modes; Runtime|Test; pure/read; setter mutates.

### UiCanvas.WorldHeight

`number`

A World canvas's height in canvas pixels (its layout's scene resolution); Screen canvases ignore it.

All modes; Runtime|Test; pure/read; setter mutates.

### UiCanvas.WorldWidth

`number`

A World canvas's width in canvas pixels (its layout's scene resolution); Screen canvases ignore it.

All modes; Runtime|Test; pure/read; setter mutates.

## UiImage

Draws a sprite sheet frame, or a plain colour, over a UI element's rectangle.

### UiImage.BorderScale

`number`

Sliced: the canvas units each border texel takes.

All modes; Runtime|Test; pure/read; setter mutates.

### UiImage.Color

`Color`

The linear tint multiplied with the frame's texels, with opacity in the fourth component.

All modes; Runtime|Test; pure/read; setter mutates.

### UiImage.Filter

`UiImageFilter`

How the frame's texture is sampled.

All modes; Runtime|Test; pure/read; setter mutates.

### UiImage.Frame

`number`

The index of the frame in the sheet's Frames; a frame the sheet lacks draws nothing.

All modes; Runtime|Test; pure/read; setter mutates.

### UiImage.RaycastTarget

`boolean`

Whether the image catches the pointer for its nearest widget; false lets the pointer pass through it.

All modes; Runtime|Test; pure/read; setter mutates.

### UiImage.Sheet

`AssetRef?`

The sprite sheet whose frame is drawn; null draws a plain rectangle of Color.

All modes; Runtime|Test; pure/read; setter mutates.

### UiImage.Type

`UiImageType`

Whether the frame stretches or keeps its 9-slice borders.

All modes; Runtime|Test; pure/read; setter mutates.

## UiLayout

A container that places its children's rectangles in a stack, a grid or a flexible row or column.

### UiLayout.CellSize

`vector`

Grid: the size of each cell in canvas units.

All modes; Runtime|Test; pure/read; setter mutates.

### UiLayout.Columns

`number`

Grid: the cells per row (Horizontal, HorizontalReverse) or per column (Vertical); 0 fits as many as the container holds.

All modes; Runtime|Test; pure/read; setter mutates.

### UiLayout.CrossAlignment

`UiCrossAlignment`

Where each child sits across the main axis.

All modes; Runtime|Test; pure/read; setter mutates.

### UiLayout.Direction

`UiLayoutDirection`

The main axis the children follow.

All modes; Runtime|Test; pure/read; setter mutates.

### UiLayout.Kind

`UiLayoutKind`

How the children are placed.

All modes; Runtime|Test; pure/read; setter mutates.

### UiLayout.MainAlignment

`UiMainAlignment`

Where the children sit along the main axis when they do not fill it.

All modes; Runtime|Test; pure/read; setter mutates.

### UiLayout.Padding

`{Left: number, Top: number, Right: number, Bottom: number}`

Insets of the container's rectangle that the children are placed in.

All modes; Runtime|Test; pure/read; setter mutates.

### UiLayout.Spacing

`vector`

The gaps between children, lines and cells along x and y, in canvas units.

All modes; Runtime|Test; pure/read; setter mutates.

### UiLayout.Wrap

`boolean`

Flex: whether a child that does not fit the line starts a new line.

All modes; Runtime|Test; pure/read; setter mutates.

## UiLayoutElement

How a UI element takes part in its parent's layout container: flex weights, a minimum size, or none.

### UiLayoutElement.Grow

`number`

Flex: the element's share of the main axis's free space.

All modes; Runtime|Test; pure/read; setter mutates.

### UiLayoutElement.IgnoreLayout

`boolean`

Whether the element keeps its own placement and takes no space in the container.

All modes; Runtime|Test; pure/read; setter mutates.

### UiLayoutElement.MinSize

`vector`

The size the element never goes below in a Stack or Flex container, in canvas units.

All modes; Runtime|Test; pure/read; setter mutates.

### UiLayoutElement.Shrink

`number`

Flex: the element's share, times its preferred size, of the main axis's overflow.

All modes; Runtime|Test; pure/read; setter mutates.

## UiMask

Clips a UI element's descendants, not the element itself, to a shape.

### UiMask.Shape

`UiMaskShape`

The shape the descendants are clipped to; a descendant takes its nearest mask's shape, and the masks above that one bound it by their rectangles.

All modes; Runtime|Test; pure/read; setter mutates.

### UiMask.ShowGraphic

`boolean`

Whether the element's own UiImage or UiRawImage draws; false still masks by it and still catches the pointer by its RaycastTarget.

All modes; Runtime|Test; pure/read; setter mutates.

## UiRawImage

Draws a texture, a camera's texture view or a plain colour over a UI element's rectangle, through a UV rectangle.

### UiRawImage.Camera

`Entity?`

A camera with a CameraTarget whose texture view is drawn; without an image this render (no target, past a view's four) the element draws Color.

All modes; Runtime|Test; pure/read; setter mutates.

### UiRawImage.Color

`Color`

The linear tint multiplied with the texels, with opacity in the fourth component; the colour drawn without a source.

All modes; Runtime|Test; pure/read; setter mutates.

### UiRawImage.Filter

`UiImageFilter`

How the texture is sampled.

All modes; Runtime|Test; pure/read; setter mutates.

### UiRawImage.GetPresentationImage

`(self: UiRawImage) -> string?`

Returns the photo SetPresentationImage shows, or nil. Frame-paced: a fixed-step gameplay callback raises an error.

All modes; Runtime|Test; pure/read.

### UiRawImage.RaycastTarget

`boolean`

Whether the image catches the pointer for its nearest widget; false lets the pointer pass through it.

All modes; Runtime|Test; pure/read; setter mutates.

### UiRawImage.SetPresentationImage

`(self: UiRawImage, photo: string?) -> ()`

Shows the photo named photo (Photos.Take's name; loaded from the photo folder when this session did not take it) in place of the element's Texture or Camera until it is cleared with nil, the element or its UiRawImage is removed, or the scene is replaced; never serialized, hashed or recorded. Until the photo is loaded, and when it is missing or unreadable, the element draws its Texture, its camera's view or its Color as authored. A fixed-step gameplay callback (OnFixedUpdate, a task, a physics, animation or UI event) raises an error: set it in OnUpdate or OnLateUpdate.

All modes; Runtime|Test; mutates.

### UiRawImage.Texture

`AssetRef?`

The texture drawn; one that does not load draws nothing. Camera wins over it.

All modes; Runtime|Test; pure/read; setter mutates.

### UiRawImage.UvRect

`Color`

The texture rectangle drawn, in normalized texture coordinates: x and y its corner (-16 to 16), z and w its width and height (1/4096 to 16), clamped to the edge outside 0 to 1. Scripts read and write it as a Color, whose r, g, b and a are x, y, width and height.

All modes; Runtime|Test; pure/read; setter mutates.

## UiRect

A UI element's rectangle in its parent's (or its canvas's), in canvas units, x right and y down.

### UiRect.AnchorMax

`vector`

The anchor rectangle's bottom-right corner, normalized in the parent's rectangle; equal to AnchorMin for a fixed-size element.

All modes; Runtime|Test; pure/read; setter mutates.

### UiRect.AnchorMin

`vector`

The anchor rectangle's top-left corner, normalized in the parent's rectangle: (0, 0) its top-left corner, (1, 1) its bottom-right.

All modes; Runtime|Test; pure/read; setter mutates.

### UiRect.ClipChildren

`boolean`

Whether the element's descendants are clipped to its rectangle.

All modes; Runtime|Test; pure/read; setter mutates.

### UiRect.Pivot

`vector`

The point of the element that Position places, normalized to the element: (0, 0) its top-left corner, (1, 1) its bottom-right.

All modes; Runtime|Test; pure/read; setter mutates.

### UiRect.Position

`vector`

The pivot's offset from its point in the anchor rectangle, in canvas units, x right and y down.

All modes; Runtime|Test; pure/read; setter mutates.

### UiRect.Size

`vector`

The element's size in canvas units, added to the anchor rectangle's size (negative values inset stretched anchors); a container's child takes it as its preferred size.

All modes; Runtime|Test; pure/read; setter mutates.

## UiRotation

Turns a UI element, with its descendants, clockwise on screen about its pivot point.

### UiRotation.Angle

`number`

The turn in degrees, clockwise on screen about the UiRect's pivot point; a child turns with its parent and by its own Angle about its own pivot. Hit tests, navigation and drags follow the turned rectangle.

All modes; Runtime|Test; pure/read; setter mutates.

## UiScrollView

A UI scroll view: clips its descendants and moves its Content by the scroll position, which the wheel, a drag and focus change.

### UiScrollView.Content

`Entity?`

The UI element below the scroll view that scrolls; null scrolls nothing.

All modes; Runtime|Test; pure/read; setter mutates.

### UiScrollView.Focusable

`boolean`

Whether the widget takes keyboard and gamepad focus, from navigation, Ui.SetFocus or a pointer press; false: a press still activates it.

All modes; Runtime|Test; pure/read; setter mutates.

### UiScrollView.Horizontal

`boolean`

Whether the content scrolls along x.

All modes; Runtime|Test; pure/read; setter mutates.

### UiScrollView.Interactable

`boolean`

Whether the widget takes the pointer, focus and input; false shows its Disabled tint and raises no event.

All modes; Runtime|Test; pure/read; setter mutates.

### UiScrollView.ScrollPosition

`vector`

Canvas units the content is moved left (x) and up (y), read clamped to the content's overflow.

All modes; Runtime|Test; pure/read; setter mutates.

### UiScrollView.ScrollStep

`number`

Canvas units per wheel step and per navigation press.

All modes; Runtime|Test; pure/read; setter mutates.

### UiScrollView.Vertical

`boolean`

Whether the content scrolls along y.

All modes; Runtime|Test; pure/read; setter mutates.

## UiSlider

A UI slider: the pointer drags its value between Min and Max and the directions along it step it, raising OnUiValueChanged.

### UiSlider.Direction

`UiLayoutDirection`

Horizontal puts Min at the left edge; Vertical puts it at the bottom edge; HorizontalReverse at the right edge.

All modes; Runtime|Test; pure/read; setter mutates.

### UiSlider.Fill

`Entity?`

A UI element below the slider stretched from the Min edge to the value; null for none.

All modes; Runtime|Test; pure/read; setter mutates.

### UiSlider.Focusable

`boolean`

Whether the widget takes keyboard and gamepad focus, from navigation, Ui.SetFocus or a pointer press; false: a press still activates it.

All modes; Runtime|Test; pure/read; setter mutates.

### UiSlider.Handle

`Entity?`

A UI element below the slider placed at the value; null for none.

All modes; Runtime|Test; pure/read; setter mutates.

### UiSlider.Interactable

`boolean`

Whether the widget takes the pointer, focus and input; false shows its Disabled tint and raises no event.

All modes; Runtime|Test; pure/read; setter mutates.

### UiSlider.Max

`number`

The value at the end edge (right; top when Vertical, left when HorizontalReverse).

All modes; Runtime|Test; pure/read; setter mutates.

### UiSlider.Min

`number`

The value at the start edge (left; bottom when Vertical, right when HorizontalReverse); below Max.

All modes; Runtime|Test; pure/read; setter mutates.

### UiSlider.Step

`number`

The change per navigation press along the slider; 0 is a tenth of the range. With WholeNumbers it is rounded to a whole number of at least 1.

All modes; Runtime|Test; pure/read; setter mutates.

### UiSlider.Value

`number`

The value, read clamped to Min and Max (and rounded with WholeNumbers).

All modes; Runtime|Test; pure/read; setter mutates.

### UiSlider.WholeNumbers

`boolean`

Whether the value is rounded to whole numbers.

All modes; Runtime|Test; pure/read; setter mutates.

## UiText

Draws text in a UI element's rectangle, wrapped and aligned in it.

### UiText.Alignment

`TextAlignment`

How each line is aligned within the rectangle's width.

All modes; Runtime|Test; pure/read; setter mutates.

### UiText.Color

`Color`

The linear text colour with opacity in the fourth component.

All modes; Runtime|Test; pure/read; setter mutates.

### UiText.Font

`AssetRef?`

The font; null uses its canvas's Font, or the default font when the canvas names none.

All modes; Runtime|Test; pure/read; setter mutates.

### UiText.GetPresentationText

`(self: UiText) -> string?`

Returns the presentation text SetPresentationText set, or nil. Frame-paced: a fixed-step gameplay callback raises an error.

All modes; Runtime|Test; pure/read.

### UiText.LineSpacing

`number`

Multiplies the font's line height.

All modes; Runtime|Test; pure/read; setter mutates.

### UiText.RaycastTarget

`boolean`

Whether the text catches the pointer for its nearest widget; false lets the pointer pass through it.

All modes; Runtime|Test; pure/read; setter mutates.

### UiText.SetPresentationText

`(self: UiText, text: string?) -> ()`

Shows text (at most 4096 bytes of UTF-8) in place of the element's Text until it is cleared with nil, the element or its UiText is removed, or the scene is replaced: frame-paced text such as a frame time or a performance readout, never serialized, hashed or recorded, so it never splits a replay. Layout and hit testing keep the authored Text's element. A fixed-step gameplay callback (OnFixedUpdate, a task, a physics, animation or UI event) raises an error: set it in OnUpdate or OnLateUpdate.

All modes; Runtime|Test; mutates.

### UiText.Size

`number`

The em size in canvas units.

All modes; Runtime|Test; pure/read; setter mutates.

### UiText.Text

`string`

The UTF-8 text; a line feed starts a new line. Scripts read localized strings with Loc.Get. A value a script writes holds at most 4096 bytes of text.

All modes; Runtime|Test; pure/read; setter mutates.

### UiText.VerticalAlignment

`UiTextVerticalAlignment`

Where the text block sits in the rectangle's height.

All modes; Runtime|Test; pure/read; setter mutates.

### UiText.Wrap

`boolean`

Whether lines break at UAX #14's line-break opportunities, such as between words and between ideographs, to fit the rectangle's width.

All modes; Runtime|Test; pure/read; setter mutates.

## UiTextInput

A UI text field: while focused, typed characters insert at its caret and the editing keys edit it, raising OnUiTextChanged; Enter raises OnUiSubmit.

### UiTextInput.Caret

`number`

The caret, in codepoints from the start of Text, read clamped to Text's length; typing and the editing keys move it.

All modes; Runtime|Test; pure/read; setter mutates.

### UiTextInput.Focusable

`boolean`

Whether the widget takes keyboard and gamepad focus, from navigation, Ui.SetFocus or a pointer press; false: a press still activates it.

All modes; Runtime|Test; pure/read; setter mutates.

### UiTextInput.Interactable

`boolean`

Whether the widget takes the pointer, focus and input; false shows its Disabled tint and raises no event.

All modes; Runtime|Test; pure/read; setter mutates.

### UiTextInput.MaxLength

`number`

The most codepoints typing reaches; characters typed past it are dropped.

All modes; Runtime|Test; pure/read; setter mutates.

### UiTextInput.Placeholder

`Entity?`

A UI element below the input shown only while its Text is empty (a hint); null for none.

All modes; Runtime|Test; pure/read; setter mutates.

### UiTextInput.Text

`string`

The field's UTF-8 text: typing inserts at the caret; a script's write raises no OnUiTextChanged. A value a script writes holds at most 4096 bytes of text.

All modes; Runtime|Test; pure/read; setter mutates.

### UiTextInput.TextElement

`Entity?`

A UI element below the input whose UiText shows the input's Text, with the caret while focused; null shows nothing.

All modes; Runtime|Test; pure/read; setter mutates.

## UiToggle

A UI toggle: a pointer click or Submit while focused flips IsOn and raises OnUiValueChanged; Graphic shows while it is on.

### UiToggle.Focusable

`boolean`

Whether the widget takes keyboard and gamepad focus, from navigation, Ui.SetFocus or a pointer press; false: a press still activates it.

All modes; Runtime|Test; pure/read; setter mutates.

### UiToggle.Graphic

`Entity?`

A UI element below the toggle (its check mark) that is drawn and hit only while the toggle is on; null for none.

All modes; Runtime|Test; pure/read; setter mutates.

### UiToggle.Interactable

`boolean`

Whether the widget takes the pointer, focus and input; false shows its Disabled tint and raises no event.

All modes; Runtime|Test; pure/read; setter mutates.

### UiToggle.IsOn

`boolean`

Whether the toggle is on.

All modes; Runtime|Test; pure/read; setter mutates.

## VehicleWheel

Makes the entity a wheel of the nearest WheeledVehicle above it: in play the engine writes its pose at each step, so its mesh rides the suspension, steers and spins.

### VehicleWheel.AngularDamping

`number`

How quickly the wheel's spin slows down by itself, per second.

All modes; Runtime|Test; pure/read; setter mutates.

### VehicleWheel.GetAngularVelocity

`(self: VehicleWheel) -> number`

The wheel's spin speed about its axle in degrees per second after the last physics step, positive rolling forward.

All modes; Runtime|Test; pure/read.

### VehicleWheel.GetContact

`(self: VehicleWheel) -> (vector?, vector?, Entity?)`

Where the wheel touched the ground in the last physics step: the world point, the ground's normal and the collider entity (nil when that collider or its body's owner is disabled or destroyed); three nils while the wheel is in the air. Physics.GetSurface reads that collider's friction.

All modes; Runtime|Test; pure/read.

### VehicleWheel.GetContactSurface

`(self: VehicleWheel) -> SurfaceInfo?`

The surface the wheel touched in the last physics step, as Physics.GetSurface reads its collider, and on a terrain whose layers name surfaces the layer of the cell under the tyre (its Layer and Name, whose Friction the tyre's grip combined with); nil while the wheel is in the air or that collider is disabled or destroyed.

All modes; Runtime|Test; pure/read.

### VehicleWheel.GetRotation

`(self: VehicleWheel) -> number`

The wheel's spin about its axle in degrees, in [0, 360), after the last physics step.

All modes; Runtime|Test; pure/read.

### VehicleWheel.GetSlip

`(self: VehicleWheel) -> (number, number)`

The tyre's slip in the last physics step, 0 and 0 in the air: the longitudinal slip ratio (how far the tread's speed differs from the ground's, relative to it: 0 rolling freely, larger as the wheel spins or locks) and the lateral slip angle in degrees, in [0, 90], which LongitudinalFriction and LateralFriction turn into grip.

All modes; Runtime|Test; pure/read.

### VehicleWheel.GetSteerAngle

`(self: VehicleWheel) -> number`

The wheel's steer angle in degrees after the last physics step, positive to the right as Steering is (Steering times MaxSteerAngle).

All modes; Runtime|Test; pure/read.

### VehicleWheel.GetSuspensionForce

`(self: VehicleWheel) -> number`

The force the suspension pushed the body with in the last physics step, in newtons (0 in the air).

All modes; Runtime|Test; pure/read.

### VehicleWheel.GetSuspensionLength

`(self: VehicleWheel) -> number`

The suspension's length in metres after the last physics step, from its attachment point to the wheel's centre: SuspensionMaxLength in the air, shorter as the spring compresses, never below SuspensionMinLength.

All modes; Runtime|Test; pure/read.

### VehicleWheel.Inertia

`number`

The wheel's moment of inertia about its axle.

All modes; Runtime|Test; pure/read; setter mutates.

### VehicleWheel.IsTouching

`(self: VehicleWheel) -> boolean`

Whether the wheel's cast found ground within its suspension in the last physics step.

All modes; Runtime|Test; pure/read.

### VehicleWheel.LateralFriction

`{{X: number, Y: number}}`

The tyre's grip sideways by its slip angle in degrees (X), which the ground's friction scales; at most eight keys.

All modes; Runtime|Test; pure/read; setter mutates.

### VehicleWheel.LongitudinalFriction

`{{X: number, Y: number}}`

The tyre's grip forward and back by its slip ratio (X), which the ground's friction scales; at most eight keys.

All modes; Runtime|Test; pure/read; setter mutates.

### VehicleWheel.MaxBrakeTorque

`number`

The brake's torque at a full Brake, in newton metres.

All modes; Runtime|Test; pure/read; setter mutates.

### VehicleWheel.MaxHandBrakeTorque

`number`

The hand brake's torque at a full HandBrake, in newton metres; 0 for a wheel without one.

All modes; Runtime|Test; pure/read; setter mutates.

### VehicleWheel.MaxSteerAngle

`number`

The wheel's steer at full lock, in degrees; 0 for a wheel that does not steer.

All modes; Runtime|Test; pure/read; setter mutates.

### VehicleWheel.Radius

`number`

The wheel's radius, in metres (never scaled).

All modes; Runtime|Test; pure/read; setter mutates.

### VehicleWheel.SpringDamping

`number`

The suspension's damping ratio: 0 bounces, 1 is critically damped.

All modes; Runtime|Test; pure/read; setter mutates.

### VehicleWheel.SpringFrequency

`number`

The suspension spring's natural frequency, in hertz, above 0: higher is stiffer.

All modes; Runtime|Test; pure/read; setter mutates.

### VehicleWheel.SuspensionMaxLength

`number`

The suspension's longest length, at full droop, in metres: the wheel hangs at its authored place at this length.

All modes; Runtime|Test; pure/read; setter mutates.

### VehicleWheel.SuspensionMinLength

`number`

The suspension's shortest length, fully compressed, in metres; at most SuspensionMaxLength.

All modes; Runtime|Test; pure/read; setter mutates.

### VehicleWheel.SuspensionPreload

`number`

How far the spring is compressed at full droop, in metres, so it pushes already there.

All modes; Runtime|Test; pure/read; setter mutates.

### VehicleWheel.Width

`number`

The wheel's width, in metres (never scaled); a Cylinder cast uses it.

All modes; Runtime|Test; pure/read; setter mutates.

## VolumetricFog

The light the scene's Fog scatters: the sun's shafts, a spot light's cone and a lamp's halo in the fog, in a froxel volume out to MaxDistance, beyond which the Fog goes on without them (one per scene, on the Fog's entity). Presentation only.

### VolumetricFog.Anisotropy

`number`

How much the fog scatters light forward: 0 alike in every direction, toward 0.9 a bright halo looking into a light, negative backward.

All modes; Runtime|Test; pure/read; setter mutates.

### VolumetricFog.LightIntensity

`number`

A multiplier of the point and spot lights' light in the fog: a brighter beam or halo without a thicker fog.

All modes; Runtime|Test; pure/read; setter mutates.

### VolumetricFog.MaxDistance

`number`

The view depth, in metres, the volume reaches (the camera's far clip if nearer); beyond it the Fog is drawn without shafts.

All modes; Runtime|Test; pure/read; setter mutates.

### VolumetricFog.Quality

`VolumetricFogQuality`

The froxels' size and the depth slices: Low is cheapest, High finest in depth, Ultra finest across the view. Removing the component turns the volume off.

All modes; Runtime|Test; pure/read; setter mutates.

### VolumetricFog.Scattering

`number`

The share of the Fog's extinction that scatters the lights toward the eye, from none (0) to all (1).

All modes; Runtime|Test; pure/read; setter mutates.

### VolumetricFog.SunIntensity

`number`

A multiplier of the directional lights' light in the fog: brighter shafts without a thicker fog.

All modes; Runtime|Test; pure/read; setter mutates.

## Water

A body of water at the entity's world height: an unbounded Ocean or a bounded Rectangle, with Gerstner waves of the world's time that scripts, the physics and the renderer sample alike.

### Water.Clarity

`number`

The metres of water column over which the bottom fades toward DeepColor.

All modes; Runtime|Test; pure/read; setter mutates.

### Water.Current

`vector`

The water's horizontal flow along its local X and Z axes, in metres per second; it carries floating bodies and moves no wave.

All modes; Runtime|Test; pure/read; setter mutates.

### Water.DeepColor

`Color`

The linear colour deep water absorbs toward.

All modes; Runtime|Test; pure/read; setter mutates.

### Water.Density

`number`

The fluid's density, which Buoyancy floats bodies against, in kilograms per cubic metre.

All modes; Runtime|Test; pure/read; setter mutates.

### Water.Depth

`number`

How far a Rectangle's volume reaches below its base, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### Water.DetailDrift

`vector`

How fast the detail normals drift along the water's local X and Z axes, in metres per second.

All modes; Runtime|Test; pure/read; setter mutates.

### Water.DetailNormalStrength

`number`

How strongly the small-scale detail normals ripple the surface.

All modes; Runtime|Test; pure/read; setter mutates.

### Water.DetailScale

`number`

The metres one repeat of the detail normal map covers.

All modes; Runtime|Test; pure/read; setter mutates.

### Water.FoamAmount

`number`

How much foam the crests and the shallows show: 0 none.

All modes; Runtime|Test; pure/read; setter mutates.

### Water.FoamTexture

`AssetRef?`

The foam's texture; null takes the built-in WaterFoam.

All modes; Runtime|Test; pure/read; setter mutates.

### Water.Headroom

`number`

How far a Rectangle's volume reaches above its base, in metres; reach a cave's ceiling so the Ocean is masked in the cave.

All modes; Runtime|Test; pure/read; setter mutates.

### Water.IsUnderwater

`(self: Water, position: vector, time: number?) -> boolean`

Whether the world point position lies under this water's own surface at time (default Time.GetTime()), and within a Rectangle's volume; other waters' masks aside. A position beyond 1e9 m in any coordinate is an error.

All modes; Runtime|Test; pure/read.

### Water.NormalMap

`AssetRef?`

The detail normal map; null takes the built-in WaterNormal.

All modes; Runtime|Test; pure/read; setter mutates.

### Water.RefractionStrength

`number`

How far the waves bend the view of what lies under the surface.

All modes; Runtime|Test; pure/read; setter mutates.

### Water.Roughness

`number`

The surface's perceptual roughness: low is a sharp sun glint and clear reflections.

All modes; Runtime|Test; pure/read; setter mutates.

### Water.SampleHeight

`(self: Water, position: vector, time: number?) -> number?`

Read the world height of this water's own surface under the world point position at time seconds of world time (default Time.GetTime()), masking aside; nil outside a Rectangle's footprint. A position beyond 1e9 m in any coordinate is an error.

All modes; Runtime|Test; pure/read.

### Water.SampleNormal

`(self: Water, position: vector, time: number?) -> vector?`

Read the world unit normal of this water's own surface under the world point position at time (default Time.GetTime()); nil where SampleHeight is nil. A position beyond 1e9 m in any coordinate is an error.

All modes; Runtime|Test; pure/read.

### Water.SampleVelocity

`(self: Water, position: vector, time: number?) -> vector?`

Read the velocity of this water's surface under the world point position at time (default Time.GetTime()): the waves' motion there plus the water's Current, in metres per second; nil where SampleHeight is nil. A position beyond 1e9 m in any coordinate is an error.

All modes; Runtime|Test; pure/read.

### Water.ShallowColor

`Color`

The linear colour of shallow water, over the bottom it shows.

All modes; Runtime|Test; pure/read; setter mutates.

### Water.Shape

`WaterShape`

Ocean (unbounded, one a scene) or Rectangle (a box; it masks the Ocean inside its volume, so a cave lake below the sea is dry above its surface).

All modes; Runtime|Test; pure/read; setter mutates.

### Water.ShoreFoamDepth

`number`

The water column, in metres, under which foam gathers where the surface meets the ground or an object.

All modes; Runtime|Test; pure/read; setter mutates.

### Water.Size

`vector`

A Rectangle's extent along the entity's local X and Z axes, centred on it, in local units (its scale applies).

All modes; Runtime|Test; pure/read; setter mutates.

### Water.UnderwaterColor

`Color`

The unlit linear radiance the view under the surface fades to, and the surface's colour seen from below outside Snell's window: make it about as bright as the lit scene it veils (the default suits daylight; dim it at dusk, at night and in caves).

All modes; Runtime|Test; pure/read; setter mutates.

### Water.UnderwaterVisibility

`number`

The distance, in metres, over which the fog under the surface veils about 63 % (1 - 1/e) of what lies behind.

All modes; Runtime|Test; pure/read; setter mutates.

### Water.WaveScale

`number`

Multiplies every wave's amplitude: 0 is calm, above 1 a storm.

All modes; Runtime|Test; pure/read; setter mutates.

### Water.Waves

`{{Direction: number, Wavelength: number, Amplitude: number, Steepness: number, Speed: number, Phase: number}}`

At most eight Gerstner waves summed over the base; empty is a calm surface.

All modes; Runtime|Test; pure/read; setter mutates.

## Weather

The scene's rain or snow round the camera, which stops at what casts a shadow and at terrains, and its wetness, which darkens and glosses the surfaces open to the sky (one per scene). Presentation only.

### Weather.Area

`number`

The half side of the box of drops round the camera, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### Weather.Color

`Color`

The linear colour of the drops and splashes, lit by the view's lights, with their opacity in the fourth component.

All modes; Runtime|Test; pure/read; setter mutates.

### Weather.DropLength

`number`

The length of a rain streak, in metres; snow ignores it.

All modes; Runtime|Test; pure/read; setter mutates.

### Weather.DropWidth

`number`

The width of a rain streak or the diameter of a snow flake, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### Weather.FallSpeed

`number`

How fast the drops fall, in metres per second: rain about 9, snow about 1.

All modes; Runtime|Test; pure/read; setter mutates.

### Weather.Precipitation

`WeatherPrecipitation`

What falls: nothing, rain or snow.

All modes; Runtime|Test; pure/read; setter mutates.

### Weather.Rate

`number`

The share of the most drops (65,536) that fall round the camera, from none (0) to all (1).

All modes; Runtime|Test; pure/read; setter mutates.

### Weather.Seed

`number`

Seeds where the drops and splashes fall, so a capture at one time is the same in every build.

All modes; Runtime|Test; pure/read; setter mutates.

### Weather.SplashSize

`number`

The width of a splash's crown, in metres.

All modes; Runtime|Test; pure/read; setter mutates.

### Weather.Splashes

`boolean`

Whether rain splashes on the tops it lands on.

All modes; Runtime|Test; pure/read; setter mutates.

### Weather.Wetness

`number`

How wet the surfaces facing up and open to the sky are, from dry (0) to soaked (1): they darken and gloss. Ramp it with the rain.

All modes; Runtime|Test; pure/read; setter mutates.

## WheeledVehicle

Makes the entity's Dynamic RigidBody a wheeled vehicle, driven by an engine through a transmission and differentials on the VehicleWheel entities below it; scripts or graphs set its Throttle, Steering, Brake and HandBrake every tick.

### WheeledVehicle.AntiRollBars

`{{LeftWheel: Entity?, RightWheel: Entity?, Stiffness: number}}`

The anti-roll bars between pairs of wheels, at most eight.

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.Brake

`number`

The brake pedal, from 0 to 1, on every wheel's MaxBrakeTorque.

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.Clutch

`number`

Manual only: the clutch, from 0 (released) to 1 (engaged).

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.ClutchReleaseTime

`number`

Auto: how long the clutch takes to engage after a gear change.

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.ClutchStrength

`number`

How strongly the engaged clutch couples the engine to the wheels, above 0.

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.DifferentialLimitedSlipRatio

`number`

Between the differentials: 0 open, else above 1, the largest ratio of the fastest differential's speed to the slowest's.

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.Differentials

`{{LeftWheel: Entity?, RightWheel: Entity?, Ratio: number, LeftRightSplit: number, LimitedSlipRatio: number, EngineTorqueRatio: number}}`

The differentials the engine drives wheels through, at most eight, at least one naming a wheel; a vehicle that drives none (a trailer) has one, in Manual at Gear 0.

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.EngineDamping

`number`

How quickly the engine slows down by itself, per second.

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.EngineInertia

`number`

The moment of inertia of the engine's turning parts.

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.Gear

`number`

Manual only: the selected gear, negative for a reverse gear and 0 for neutral, clamped to the gears the vehicle has.

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.GearRatios

`{number}`

The forward gears' ratios of the engine's rotation over the gear box's, each above 0, first gear first: one to eight gears.

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.GetEngineRpm

`(self: WheeledVehicle) -> number`

The engine's revolutions per minute after the last physics step, between MinRpm and MaxRpm.

All modes; Runtime|Test; pure/read.

### WheeledVehicle.GetGear

`(self: WheeledVehicle) -> number`

The gear the transmission is in after the last physics step: 1 and up forward, -1 and down reverse, 0 neutral. In Manual it follows Gear (clamped to the ratios); in Auto the transmission chooses it.

All modes; Runtime|Test; pure/read.

### WheeledVehicle.GetSpeed

`(self: WheeledVehicle) -> number`

The body's speed along its forward (local -Z) in metres per second after the last physics step, negative while it rolls backward.

All modes; Runtime|Test; pure/read.

### WheeledVehicle.HandBrake

`number`

The hand brake, from 0 to 1, on every wheel's MaxHandBrakeTorque.

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.IsShifting

`(self: WheeledVehicle) -> boolean`

Whether a gear change is in progress after the last physics step (an Auto shift's SwitchTime and ClutchReleaseTime).

All modes; Runtime|Test; pure/read.

### WheeledVehicle.MaxPitchRollAngle

`number`

How far the vehicle may tilt from upright, in degrees, before it is held there; 180 never holds it.

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.MaxRpm

`number`

The engine's largest RPM, which it never exceeds.

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.MaxTorque

`number`

The engine's largest torque, in newton metres, which TorqueCurve scales by its RPM.

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.MinRpm

`number`

The engine's idle RPM, the least it turns at; at most MaxRpm.

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.ReverseGearRatios

`{number}`

The reverse gears' ratios, each below 0: at most eight; none, and an Auto vehicle never reverses.

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.ShiftDownRpm

`number`

Auto: the RPM below which it shifts down; above 0.

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.ShiftUpRpm

`number`

Auto: the RPM above which it shifts up; above ShiftDownRpm and below MaxRpm.

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.Steering

`number`

The steering, from -1 (full left lock) to 1 (full right lock).

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.SwitchLatency

`number`

Auto: the least time between two gear changes, in seconds.

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.SwitchTime

`number`

Auto: how long a gear change takes, in seconds.

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.Throttle

`number`

The accelerator, from -1 to 1. In Auto a negative Throttle reverses (with a reverse gear); in Manual it counts from 0 to 1 and the Gear gives the direction. Applies at the next physics step.

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.TorqueCurve

`{{X: number, Y: number}}`

The fraction of MaxTorque by the engine's RPM over MaxRpm (X from 0 to 1, at most eight keys). The torque at X = 1 stays in force at MaxRpm, so a curve that falls to 0 there is a rev limiter, which caps the speed in each gear.

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.Transmission

`VehicleTransmissionMode`

Whether the gears change by themselves (Auto) or as Gear says (Manual).

All modes; Runtime|Test; pure/read; setter mutates.

### WheeledVehicle.WheelCast

`VehicleWheelCast`

How the wheels find the ground under them.

All modes; Runtime|Test; pure/read; setter mutates.

## Wind

The scene's wind (one per scene): it bends, sways and flutters the meshes whose material has wind enabled, and scripts read it with Wind:Sample.

### Wind.Direction

`vector`

Where the wind blows, in world axes; only its horizontal part (X and Z) counts, normalized, and it must not be zero.

All modes; Runtime|Test; pure/read; setter mutates.

### Wind.GustFrequency

`number`

How many gusts pass a point each second; they travel with the wind, so their wavelength is Strength / GustFrequency. 0 holds the gusts still.

All modes; Runtime|Test; pure/read; setter mutates.

### Wind.GustStrength

`number`

The speed gusts add to Strength at their peak, in metres per second.

All modes; Runtime|Test; pure/read; setter mutates.

### Wind.Sample

`(self: Wind, position: vector, time: number?) -> vector`

Read the wind's velocity, in metres per second, at the world point position and the world time in seconds (the world's clock, Time.GetTime, when time is nil): the steady Strength along the horizontal Direction plus the gusts, which travel with the wind, and Turbulence's sideways part. The same bits in every configuration, so gameplay may use it.

All modes; Runtime|Test; pure/read.

### Wind.Strength

`number`

The steady wind speed, in metres per second; a gale is about 20.

All modes; Runtime|Test; pure/read; setter mutates.

### Wind.Turbulence

`number`

How much the gusts vary across positions and turn the wind sideways: 0 blows straight and in step everywhere, 1 is most unsteady.

All modes; Runtime|Test; pure/read; setter mutates.

## AlphaMode

How a material's base colour alpha is used (the glTF 2.0 alpha modes).

- `Opaque`: Alpha is ignored: the surface is fully opaque.

- `Mask`: Pixels whose alpha is below AlphaCutoff are discarded; the others are opaque.

- `Blend`: The surface is blended over what lies behind it by its alpha.

## AnimatorRootMotion (enum)

What an Animator does with its skeleton's root motion.

- `None`: The root motion stays in the pose, so the mesh moves away from the entity.

- `Apply`: The root motion moves the entity's Transform each fixed step; the mesh stays at the entity.

- `Extract`: The root motion is held out of the pose and only reported by Animator:GetRootMotion, for a script to apply.

## AntiAliasing

How edges are anti-aliased.

- `None`: No anti-aliasing.

- `Fxaa`: FXAA on the final image (the default).

- `Taa`: Temporal anti-aliasing: the jittered image resolved against its history (off in pixel-art mode).

## AssetCreateType

What asset.create makes.

- `Material`: A .material file: a PBR material.

- `Scene`: A .scene file: an empty scene named after the file.

- `Prefab`: A .prefab file with one empty root entity named after the file; it takes no values (prefab.create saves an entity built in a scene, its components and children, as a prefab).

- `SoundEffect`: A .sfx sound effect: synthesized layers of oscillators, imported as an AudioClip.

- `Folder`: A folder below Assets/; one that already exists is left as it is (created: false).

- `SpriteSheet`: A .spritesheet sprite sheet: frames of a texture with pivots and 9-slice borders, and clips; without values an empty sheet.

- `Tilemap`: A .tilemap tilemap: a palette of sprite sheet frames and cells in chunks; without values an empty map of unit cells in 16-cell chunks.

- `StringTable`: A .stringtable string table: keyed strings in several locales, read by Loc.Get; without values the locale en and no entries.

- `Heightfield`: A .heightfield heightfield for a Terrain: a flat square of 129 x 129 samples at height 0; takes no values (terrain.importHeightmap converts a heightmap, terrain.edit sculpts it).

- `Foliage`: A .foliage instance set for a Foliage: empty, no layer; takes no values (foliage.edit places its instances, and makes one at a Foliage's first edit).

## AssetState

Where an asset is in its life (§7.2).

- `Unloaded`: Registered, not loaded.

- `Loading`: A load or the import it needs is running.

- `Loaded`: The current version is loaded.

- `Failed`: The last load failed; uses get the placeholder and a diagnostic is recorded.

## AssetType

The kind of a loadable asset (§7.1).

- `None`: No type; as a filter, every type.

- `Scene`: A scene (.scene).

- `Prefab`: A prefab (.prefab, or the hierarchy of a glTF model).

- `Mesh`: A mesh (a glTF's mesh sub-asset, or a built-in mesh).

- `Material`: A PBR material (.material, or a glTF's material sub-asset).

- `Texture`: A texture (PNG, JPEG, TGA, BMP, or a glTF's texture sub-asset).

- `Environment`: An image-based lighting environment (.hdr or .exr).

- `AudioClip`: A sound (WAV, FLAC, MP3, Ogg Vorbis, Ogg Opus, or a .sfx preset).

- `Script`: A Luau script (.luau).

- `Font`: A font (TTF, OTF) as a signed distance field atlas.

- `Replay`: An input replay (.replay).

- `SpriteSheet`: A sprite sheet (.spritesheet): frames of a texture with pivots and 9-slice borders, and clips.

- `Tilemap`: A tilemap (.tilemap): a grid of cells in chunks, each empty or a palette entry's sprite sheet frame.

- `StringTable`: A string table (.stringtable): keyed strings in several locales, read by Loc.Get.

- `Skeleton`: A skeleton (a glTF's skin sub-asset): named joints in a hierarchy with their rest pose and inverse binds.

- `AnimationClip`: An animation clip (a glTF's animation sub-asset): keyed joint transforms and morph weights, with named events.

- `IrradianceVolume`: A baked irradiance volume (.irradiance, written by lighting.bake): a grid of probes' SH9 irradiance that an IrradianceVolume component lights with.

- `Lut`: A colour-grading 3D lookup table (.cube, or a built-in LUT) that a PostProcess applies after its tonemap curve.

- `Heightfield`: A terrain's heightfield (.heightfield): a square grid of at most 1025 x 1025 16-bit height samples that a Terrain lays out.

- `NavMesh`: A scene's baked navigation mesh (.navmesh, written by navigation.bake): each agent type's walkable polygons, which the Navigation script namespace's queries read.

- `Foliage`: A terrain's foliage instances (.foliage, written by foliage.edit): per layer of its Foliage component, where each instance stands, its rotation and its scale.

## Attenuation

How a spatial sound's volume falls off with distance.

- `None`: No distance attenuation.

- `Inverse`: Inverse-distance falloff, like sound in open air (the default).

- `Linear`: Linear falloff from MinDistance to silence at MaxDistance.

- `Exponential`: Exponential falloff, steeper than inverse-distance.

## AudioDeviceState

The state of the audio engine's playback device.

- `None`: No device by configuration (headless processes): the host pulls the frames.

- `Running`: The device exists and plays.

- `Recreating`: The device stopped unexpectedly; a re-creation is scheduled.

- `Failed`: No device could be created: the engine runs without one.

## AudioGroup

The mixer group a sound plays in.

- `Music`: Background music.

- `Sfx`: Sound effects (the default).

- `Ui`: User-interface sounds.

- `Ambience`: Environmental loops (surf, wind, rain, birds), with their own volume; held by the world pause.

## AudioOccluderMaterial (enum)

What a crossed collider lets a sound through.

- `Custom`: The occluder's own Transmission and LowPass.

- `Stone`: Stone or brick: lets 6 % through, muffled below 350 Hz (the default).

- `Wood`: A plank door or a wooden wall: lets 35 % through, muffled below 1,200 Hz.

- `Glass`: A window: lets half through, muffled below 3,000 Hz.

- `Cloth`: A curtain or a tent's canvas: lets 70 % through, muffled below 5,000 Hz.

- `Metal`: An iron door or a grate's plate: lets 15 % through, muffled below 600 Hz.

## AudioReverbPreset

The reverb an AudioReverbZone stands for.

- `Custom`: The zone's own RoomSize, Damping, Width and Wet.

- `OpenAir`: Open ground: a short, faint, damped echo.

- `Cave`: A cave: a long, bright, strong echo (the default).

- `Hall`: A hall: a long, warm echo.

- `Room`: A room: a short echo.

- `Underwater`: Under water: a dull, narrow echo.

## AudioStreamMode

Whether an imported audio clip decodes when it loads or streams while it plays.

- `Auto`: Stream clips longer than 10 seconds and decode the shorter ones when they load.

- `Stream`: Always stream the clip while it plays.

- `Decode`: Always decode the whole clip when it loads.

## AudioTimeSource

Who advances the audio engine's voices.

- `Device`: The playback device, in real time.

- `Simulation`: The play session's ticks (lockstep or a test run): one tick of frames per tick.

- `Host`: The host's frames, without a device.

## AudioZoneShape

The volume of an AudioReverbZone.

- `Box`: A box of HalfExtents along the entity's axes (the default).

- `Sphere`: A sphere of Radius.

## BodyType

How a rigid body moves.

- `Static`: Never moves; the cheapest body, used for level geometry.

- `Kinematic`: Moved by script or animation; pushes dynamic bodies but is not pushed back, and static bodies never stop it (clamp its motion in the script).

- `Dynamic`: Simulated: moved by gravity, forces and collisions.

## CameraTargetPath (enum)

How a camera target's texture view is post-processed.

- `Simple`: The scene's tonemapper and grading LUT, exposed as the view that shows it; no ambient occlusion, reflections, bloom, anti-aliasing or shadows.

- `Full`: The scene's PostProcess with the texture view's own TAA and exposure history, its own shadows and planar reflections.

## ClearMode

What a camera draws behind the scene's geometry.

- `Skybox`: The scene's Sky, or its Environment skybox (its fallback colour when none is shown).

- `Color`: The camera's ClearColor.

## CommandOrigin

Who issued an undoable command.

- `User`: The editor's user, through its panels.

- `Agent`: An automation client; the undo label carries the prefix "[agent] ".

## CursorMode

Native cursor visibility and capture.

- `Normal`: The Normal input value.

- `Hidden`: The Hidden input value.

- `Locked`: The Locked input value.

## DepthOfFieldQuality

How many taps a camera lens's depth-of-field blur gathers.

- `Low`: 16 taps: fastest, grainiest at large blurs.

- `Medium`: 32 taps (the default).

- `High`: 48 taps: smoothest, slowest.

## DiagnosticSeverity

How serious a diagnostic is.

- `Warning`: Worth fixing; nothing is blocked by it.

- `Error`: Must be fixed; it can block play or export.

## EngineEventType

The kind of an engine event (§4.9).

- `EntityCreated`: An entity was created.

- `EntityDestroyed`: An entity was destroyed.

- `ComponentChanged`: A component of an entity changed.

- `SceneOpened`: A scene became the open scene.

- `SceneChangedOnDisk`: The open scene's file, or a prefab it uses, changed on disk.

- `PlayStateChanged`: Play mode started, paused, resumed or stopped.

- `AssetReloaded`: An asset was reloaded after a change.

- `AssetImportFailed`: Importing an asset failed.

- `ScriptErrorRaised`: A script raised an error.

- `DiagnosticsChanged`: The project's diagnostics changed.

- `AutomationClientDisconnected`: An automation client disconnected.

- `GpuDeviceLost`: The GPU device was lost and has been recovered, so the frames after it render again (message: the loss's report). A failed recovery ends the process, so it never appears.

- `SceneActivated`: The editor's active scene changed.

- `SceneClosed`: The editor closed an open scene.

## ExportConfiguration

The build configuration an export targets (§2.2).

- `Debug`: Engine asserts on, unoptimized, with the automation server.

- `Release`: Engine asserts on, optimized, with the automation server.

- `Dist`: The shipping configuration: asserts off, no automation server.

## ExportPhase

A step of an export (§14.2), in the order the steps run.

- `Validate`: The project, its scenes, scripts and settings and the build outputs are checked; nothing is written.

- `Cook`: Every included asset is cooked through the asset manager.

- `WritePaks`: Data/Engine.pak and Data/Game.pak are written and verified.

- `NativeBuild`: A game with a Native/ folder gets a Runtime built with its native module linked in; other games skip it.

- `CopyRuntime`: The configuration's Runtime is copied, renamed after the project, with what it needs.

- `PatchResources`: The executable's icon and version (Windows) or Info.plist (macOS) are written.

- `WriteManifest`: Game.json and THIRD_PARTY_NOTICES.txt are written.

- `Sign`: The macOS bundle is signed; nothing happens elsewhere.

- `SmokeTest`: The staged game runs headless when smokeTest asks for it.

- `FeatureTest`: The staged testing export runs --feature-test when featureTest asks for it, and its replays' hashes are read.

- `MoveToOutput`: The staged package replaces the output directory.

- `Done`: The export finished.

## ExportReachReason

Why an export put an asset into its paks (the first reason its walk found).

- `StartScene`: Game.pak: the project's StartScene.

- `BuildScene`: Game.pak: an Export.BuildScenes entry.

- `Testing`: Game.pak: content a testing export packages whatever Export.Exclude says.

- `Dependency`: Another packaged asset (from) references it or one of its sub-assets: an import dependency or a Script field value.

- `LiteralLoad`: A packaged script (from) loads it with Assets.Load and a string literal (at line).

- `Required`: Engine.pak: the exported game asks for this built-in by handle, so every export holds it.

- `ComputedLoad`: Engine.pak: kept with every built-in, because a packaged script (from) computes an Assets.Load reference (at line).

## ExposureMode

How the image is exposed.

- `Manual`: The image is multiplied by 2^ExposureEV.

- `Auto`: A histogram of the image's luminance adapts the exposure towards middle grey, ExposureEV added as compensation.

## FieldType

The underlying reflected value kind.

- `Bool`: A reflected Bool value.

- `Int32`: A reflected Int32 value.

- `UInt32`: A reflected UInt32 value.

- `Float`: A reflected Float value.

- `Vec2`: A reflected Vec2 value.

- `Vec3`: A reflected Vec3 value.

- `Vec4`: A reflected Vec4 value.

- `Quat`: A reflected Quat value.

- `Color3`: A reflected Color3 value.

- `Color4`: A reflected Color4 value.

- `Bool3`: A reflected Bool3 value.

- `String`: A reflected String value.

- `EntityRef`: A reflected EntityRef value.

- `AssetRef`: A reflected AssetRef value.

- `Enum`: A reflected Enum value.

- `Array`: A reflected Array value.

- `Struct`: A reflected Struct value.

- `Map`: A reflected Map value.

- `Variant`: A reflected Variant value.

## FingerprintBody

What physics state an entity fingerprint holds (Entity:GetFingerprint, Scene.GetFingerprints).

- `Full`: Every byte of its physics state but its own id, as the state hash reads it: its bodies' poses, velocities and sleep flags, its character, kept joint and vehicle frames, a placed wheel's authored pose and its foliage bodies.

- `Pose`: Only its bodies' positions and rotations: no velocity, sleep flag or kept state, so a prop at rest in either loop compares by where it lies.

- `None`: No physics state: its components and members alone.

## FoliageCollider

The static collider each instance of a foliage layer gives its Foliage's physics bodies.

- `None`: The layer collides with nothing.

- `Capsule`: A capsule along the instance's up axis, ColliderRadius wide and ColliderHeight tall in all, centred at ColliderOffset: a trunk.

- `Box`: A box of ColliderHalfExtents centred at ColliderOffset.

- `Mesh`: The layer mesh's full-detail triangles, exactly as drawn at level 0: a rock.

## FoliageTool

What a foliage stroke does to one layer of a Foliage.

- `Fill`: Makes the layer's instances every grid cell's candidate its rules keep over the whole terrain (replacing what the layer held), Strength scaling the density.

- `Paint`: Adds the candidates the layer's rules keep in the grid cells under the brush that hold none of its instances yet, so painting twice adds nothing.

- `Place`: Adds one instance at each point, on the surface, its yaw and scale seeded by the point.

- `Erase`: Removes the layer's instances under the brush, each with the chance Strength (1 removes them all).

- `Snap`: Puts the layer's instances under the brush (every one without points) back on the surface and re-tilts them, keeping their yaw: after a resculpt.

- `Clear`: Removes every instance of the layer.

## GamepadAxis

Up-positive stick axes and zero-to-one triggers.

- `LeftX`: The LeftX input value.

- `LeftY`: The LeftY input value.

- `RightX`: The RightX input value.

- `RightY`: The RightY input value.

- `LeftTrigger`: The LeftTrigger input value.

- `RightTrigger`: The RightTrigger input value.

## GamepadButton

Gamepad button positions.

- `South`: The South input value.

- `East`: The East input value.

- `West`: The West input value.

- `North`: The North input value.

- `LeftBumper`: The LeftBumper input value.

- `RightBumper`: The RightBumper input value.

- `Back`: The Back input value.

- `Start`: The Start input value.

- `Guide`: The Guide input value.

- `LeftThumb`: The LeftThumb input value.

- `RightThumb`: The RightThumb input value.

- `DPadUp`: The DPadUp input value.

- `DPadRight`: The DPadRight input value.

- `DPadDown`: The DPadDown input value.

- `DPadLeft`: The DPadLeft input value.

## GltfLodSource

Where an imported glTF mesh's further levels of detail come from.

- `None`: No further level: every mesh draws its full detail at every distance.

- `FromGltf`: The levels the file authors: a node's MSFT_lod extension, else sibling nodes named <name>_LOD0, <name>_LOD1, ... (as Blender exports them).

- `Generate`: Levels simplified from each mesh at import (meshoptimizer) at LodTriangleRatios, sharing its vertices; leaf cards simplify poorly, so author a tree's far levels instead.

## GraphNodeCategory

Where the graph editor's node menu lists a node kind.

- `Event`: A behaviour callback or a graph method: where a flow starts (Event.*, Method.*).

- `Flow`: Branches, sequences, loops, delays and returns (Flow.*, Return.*).

- `Member`: This or another behaviour's members: the entity, fields, variables and instance (Self.*), and any value's (Script.*).

- `Operator`: Arithmetic, comparison, logic, vector and text operators.

- `Call`: A script API function, method or constructor (Call.*).

- `Property`: A script API property or component field (Get.*, Set.*).

- `Constant`: A script API constant (Const.*).

## GraphPinDirection

Whether a graph pin takes or gives its value.

- `Input`: The pin takes a value (or, for Exec, is where the flow enters).

- `Output`: The pin gives a value (or, for Exec, is where the flow continues).

## GraphPinType

What a graph pin carries.

- `Exec`: Control flow, no value.

- `Any`: Any value (Luau's any): links to every data pin.

- `Bool`: A boolean.

- `Number`: A number.

- `String`: A string.

- `Vector`: A native three-component vector.

- `Color`: A linear RGBA Color.

- `Quat`: A quaternion.

- `Entity`: An Entity.

- `Asset`: An AssetRef; typeName names its AssetType when the member restricts it.

- `Enum`: One choice of a registered enum, a string; typeName names the enum.

- `Object`: A value of another named type (a component, a TaskHandle, a record such as CollisionContact); typeName names it.

## GraphValueKind

The kind of a graph field, variable or method parameter or result: its Luau Field constructor, or Any.

- `Number`: A finite f32 number (Field.Number); Default a number.

- `Integer`: An exact signed 32-bit integer (Field.Integer); Default an integer.

- `Bool`: A boolean (Field.Bool); Default true or false.

- `String`: A string (Field.String); Default a string.

- `Vector`: A native three-component vector (Field.Vector); Default [x, y, z].

- `Color`: A linear RGBA colour (Field.Color); Default [r, g, b, a].

- `Quat`: A quaternion (Field.Quat); Default [x, y, z, w], nonzero, and of unit length for a field.

- `Entity`: An Entity (Field.Entity); Default null.

- `Asset`: An asset reference of one AssetType (Field.Asset); Default null.

- `Enum`: One of EnumValues (Field.Enum); Default one of them.

- `Array`: An array of Element values (Field.Array); Default [].

- `Any`: Any value, a table included: a variable's (Default null), a method parameter's or a method result's; never a field's.

## InputActionType

How an input action reads its controls.

- `Button`: Pressed or released, driven by the action's Bindings.

- `Axis`: A value in [-1, 1] from the Positive and Negative controls and the Gamepad axis.

## InputDevice

The devices a pressed control comes from.

- `Key`: The Key input value.

- `Mouse`: The Mouse input value.

- `Gamepad`: The Gamepad input value.

## InputEventState

The state of a button-like input event (§13.6).

- `Down`: Pressed on its tick.

- `Up`: Released on its tick.

- `Tap`: Pressed on its tick and released on the next, so both edges are observed.

## InputEventType

The type of an input event (§13.6).

- `Action`: A project action: a button use (state) or an axis value (value).

- `Key`: A keyboard key going down or up.

- `MouseButton`: A mouse button going down or up, optionally at a position.

- `MouseMove`: The cursor moving to a position in view coordinates (the session's view: the game view's image in ordinary play, Window.Width x Window.Height in lockstep, recording, replay and test sessions).

- `MouseDelta`: The cursor moving by a delta.

- `Scroll`: Scrolling by a delta (x right-positive, y up-positive).

- `GamepadButton`: A gamepad button going down or up.

- `GamepadAxis`: A gamepad axis taking a value.

- `Text`: Typed text, one character event per code point.

- `Signal`: A frame-time signal (name): a decision a script took on frame-paced observations (Input.PostSignal), which the tick latches for Input.WasSignalled. Replays from version 4 carry it.

## InputRecordAction

Start a fresh recording or stop and save it.

- `Start`: Start at tick zero.

- `Stop`: Validate and save the completed recording.

## JointMotorDirection

Which way a joint's motor may push.

- `Both`: The motor pushes either way.

- `Positive`: The motor only pushes the positive way, and lets the joint go the other.

- `Negative`: The motor only pushes the negative way, and lets the joint go the other.

## JointMotorMode

What a joint's motor does: a HingeJoint's, SliderJoint's or PathJoint's, a SwingTwistJoint's swing and twist motors, and each SixDofJoint axis's.

- `Off`: No drive: the joint moves freely, against its friction (MaxFrictionTorque or MaxFrictionForce).

- `Velocity`: Drives the joint at its target velocity, with at most its motor's torque or force.

- `Position`: Drives the joint to its target angle, position or rotation through a spring of MotorFrequency and MotorDamping, with at most its motor's torque or force.

## JointSwingType

How a SwingTwistJoint or SixDofJoint limits its swing.

- `Cone`: Within an elliptic cone of the two half angles (symmetric about Y and Z).

- `Pyramid`: Each swing angle, about Y and about Z, within its own limits.

## JointType

Which joint component a joint is (physics.jointInfo's type).

- `Hinge`: A HingeJoint: the body turns about an axis.

- `Slider`: A SliderJoint: the body moves along an axis.

- `Distance`: A DistanceJoint: the distance between two points stays within limits.

- `Fixed`: A FixedJoint: the two bodies move as one.

- `Point`: A PointJoint: a ball and socket, every rotation free.

- `SwingTwist`: A SwingTwistJoint: a ball and socket whose swing and twist are limited and motorized.

- `Cone`: A ConeJoint: a ball and socket whose axis stays within a cone.

- `SixDof`: A SixDofJoint: each translation and rotation free, limited or fixed.

- `Path`: A PathJoint: the body rides a path.

- `Pulley`: A PulleyJoint: two bodies on one rope over two fixed points.

- `Gear`: A GearJoint: two hinges turning at a ratio.

- `RackAndPinion`: A RackAndPinionJoint: a hinge's turns moving a slider.

## Key

Keyboard keys by their US-layout position.

- `Space`: The Space input value.

- `Apostrophe`: The Apostrophe input value.

- `Comma`: The Comma input value.

- `Minus`: The Minus input value.

- `Period`: The Period input value.

- `Slash`: The Slash input value.

- `D0`: The D0 input value.

- `D1`: The D1 input value.

- `D2`: The D2 input value.

- `D3`: The D3 input value.

- `D4`: The D4 input value.

- `D5`: The D5 input value.

- `D6`: The D6 input value.

- `D7`: The D7 input value.

- `D8`: The D8 input value.

- `D9`: The D9 input value.

- `Semicolon`: The Semicolon input value.

- `Equal`: The Equal input value.

- `A`: The A input value.

- `B`: The B input value.

- `C`: The C input value.

- `D`: The D input value.

- `E`: The E input value.

- `F`: The F input value.

- `G`: The G input value.

- `H`: The H input value.

- `I`: The I input value.

- `J`: The J input value.

- `K`: The K input value.

- `L`: The L input value.

- `M`: The M input value.

- `N`: The N input value.

- `O`: The O input value.

- `P`: The P input value.

- `Q`: The Q input value.

- `R`: The R input value.

- `S`: The S input value.

- `T`: The T input value.

- `U`: The U input value.

- `V`: The V input value.

- `W`: The W input value.

- `X`: The X input value.

- `Y`: The Y input value.

- `Z`: The Z input value.

- `LeftBracket`: The LeftBracket input value.

- `Backslash`: The Backslash input value.

- `RightBracket`: The RightBracket input value.

- `GraveAccent`: The GraveAccent input value.

- `World1`: The World1 input value.

- `World2`: The World2 input value.

- `Escape`: The Escape input value.

- `Enter`: The Enter input value.

- `Tab`: The Tab input value.

- `Backspace`: The Backspace input value.

- `Insert`: The Insert input value.

- `Delete`: The Delete input value.

- `Right`: The Right input value.

- `Left`: The Left input value.

- `Down`: The Down input value.

- `Up`: The Up input value.

- `PageUp`: The PageUp input value.

- `PageDown`: The PageDown input value.

- `Home`: The Home input value.

- `End`: The End input value.

- `CapsLock`: The CapsLock input value.

- `ScrollLock`: The ScrollLock input value.

- `NumLock`: The NumLock input value.

- `PrintScreen`: The PrintScreen input value.

- `Pause`: The Pause input value.

- `F1`: The F1 input value.

- `F2`: The F2 input value.

- `F3`: The F3 input value.

- `F4`: The F4 input value.

- `F5`: The F5 input value.

- `F6`: The F6 input value.

- `F7`: The F7 input value.

- `F8`: The F8 input value.

- `F9`: The F9 input value.

- `F10`: The F10 input value.

- `F11`: The F11 input value.

- `F12`: The F12 input value.

- `F13`: The F13 input value.

- `F14`: The F14 input value.

- `F15`: The F15 input value.

- `F16`: The F16 input value.

- `F17`: The F17 input value.

- `F18`: The F18 input value.

- `F19`: The F19 input value.

- `F20`: The F20 input value.

- `F21`: The F21 input value.

- `F22`: The F22 input value.

- `F23`: The F23 input value.

- `F24`: The F24 input value.

- `F25`: The F25 input value.

- `Keypad0`: The Keypad0 input value.

- `Keypad1`: The Keypad1 input value.

- `Keypad2`: The Keypad2 input value.

- `Keypad3`: The Keypad3 input value.

- `Keypad4`: The Keypad4 input value.

- `Keypad5`: The Keypad5 input value.

- `Keypad6`: The Keypad6 input value.

- `Keypad7`: The Keypad7 input value.

- `Keypad8`: The Keypad8 input value.

- `Keypad9`: The Keypad9 input value.

- `KeypadDecimal`: The KeypadDecimal input value.

- `KeypadDivide`: The KeypadDivide input value.

- `KeypadMultiply`: The KeypadMultiply input value.

- `KeypadSubtract`: The KeypadSubtract input value.

- `KeypadAdd`: The KeypadAdd input value.

- `KeypadEnter`: The KeypadEnter input value.

- `KeypadEqual`: The KeypadEqual input value.

- `LeftShift`: The LeftShift input value.

- `LeftControl`: The LeftControl input value.

- `LeftAlt`: The LeftAlt input value.

- `LeftSuper`: The LeftSuper input value.

- `RightShift`: The RightShift input value.

- `RightControl`: The RightControl input value.

- `RightAlt`: The RightAlt input value.

- `RightSuper`: The RightSuper input value.

- `Menu`: The Menu input value.

## Light2DType (enum)

What a 2D light lights.

- `Point`: A circle of light around the entity, fading to nothing at its Radius.

- `Global`: The same light at every lit pixel of the view, wherever the entity is.

## LogChannel

The logger an entry came from.

- `Engine`: The engine's own messages.

- `App`: The editor's or the game executable's messages.

- `Script`: Luau Log.* calls and print.

## LogLevel

The level of a log entry.

- `Trace`: Detailed tracing, compiled out in Dist.

- `Info`: Normal operation.

- `Warn`: Something unexpected that the engine handled.

- `Error`: An operation failed.

- `Critical`: The process cannot continue normally.

## MotionQuality

How a moving body is checked for collisions between steps.

- `Discrete`: Collisions are checked at the end of each step (fast bodies can tunnel through thin ones).

- `LinearCast`: Continuous collision detection along the step's motion; prevents tunnelling.

## MouseButton

Mouse button names.

- `Left`: The Left input value.

- `Right`: The Right input value.

- `Middle`: The Middle input value.

- `Button4`: The Button4 input value.

- `Button5`: The Button5 input value.

- `Button6`: The Button6 input value.

- `Button7`: The Button7 input value.

- `Button8`: The Button8 input value.

## NativeTypeRole

What a type of a game's native module is.

- `Component`: Data on entities, saved in scenes and prefabs as Native.<Name>.

- `Resource`: One value per play session, part of the state hash, never saved.

## NavAgentMove (enum)

How the engine moves a NavAgent at its avoidance velocity each tick.

- `Engine`: Along its agent type's navigation mesh: the entity is placed on the mesh's surface, sliding along walls.

- `Character`: Through its CharacterController: the avoidance velocity is the character's walk.

- `Report`: Nowhere: the engine only writes Velocity, and the script moves the entity (a leap across a link).

## NavModifierKind

What a NavModifier does to the navigation mesh inside its box.

- `NotWalkable`: No agent walks there: the box cuts a hole in the navigation mesh.

- `Cost`: Walkable at Cost times the distance, so paths avoid it unless no cheaper way exists.

- `HeightBands`: Walkable as around it, its polygons cut along height contours every 0.25 m, so a query's MinY (a tide's line) follows the surface closely.

## NavObstacleShape (enum)

The shape of a NavObstacle.

- `Cylinder`: Radius and Height, centred on the entity: a moving obstacle, avoided at its velocity.

- `Box`: HalfExtents, centred on the entity and turned by its yaw: a parked vehicle, avoided as standing still.

## ParticleAlignment

How a particle's quad is laid in the world.

- `Camera`: A square facing the camera, turned by the particle's angle.

- `Velocity`: Stretched along the particle's velocity across the view, for sparks, embers and rain; its angle is not used.

- `Flat`: A square in the emitter's local XZ plane (its normal the emitter's +Y), for ground rings and ripples, turned about that normal by the particle's angle.

## ParticleBlend

How a particle's colour reaches the image.

- `Alpha`: Straight-alpha blending, the emitter's particles drawn back to front.

- `Additive`: Added to the image (colour times alpha): glows, sparks and fire, in any order.

## ParticleCollisionResponse

What a ParticleWorld does to a particle that reaches the ground.

- `Kill`: The particle dies at once.

- `Bounce`: The particle is put on the surface, its velocity reflected about the ground's normal by Bounce and Friction.

## ParticleEmitterShape (enum)

Where a ParticleEmitter's new particles start and which way they move.

- `Point`: At the emitter's origin, moving in a uniformly random direction.

- `Sphere`: Uniformly inside a sphere of ShapeRadius, moving away from its centre.

- `Cone`: On a disc of ShapeRadius in the local XY plane, moving within ConeAngle of the local -Z axis.

- `Box`: Uniformly inside a box of BoxHalfExtents, moving down the local -Z axis.

## ParticleFrameMode

Which frame of a ParticleLook's flipbook range a particle shows.

- `OverLife`: The range played over the particle's life, FrameCycles times.

- `Random`: One frame of the range picked per particle at its birth and held.

## ParticleLighting

Whether a ParticleLook's particles take the view's lights.

- `Unlit`: Drawn in their colour as it is, as bright at night as at noon.

- `Lit`: Lit at their corners by the sun, its shadows, spot and point lights and the ambient light, through Anisotropy's phase.

## ParticleSimulationSpace

Which space a ParticleEmitter's live particles move in.

- `World`: Spawned at the emitter's pose, then independent of it: a moving emitter leaves a trail.

- `Local`: Simulated in the emitter's local space, so they move with the emitter.

## PathJointRotation (enum)

What a PathJoint does with its body's rotation.

- `Free`: Every rotation is free.

- `AroundTangent`: The body turns only about the path's tangent.

- `AroundNormal`: The body turns only about the path's normal.

- `AroundBinormal`: The body turns only about the path's binormal.

- `ToPath`: The body keeps its rotation relative to the path's frame where it rides, as a cart on a track.

- `Fixed`: The body keeps its rotation relative to ConnectedBody.

## Physics2DQueryShape

The shape of a 2D overlap query.

- `Circle`: A circle of radius `radius` around `center`.

- `Box`: A rectangle of half extents `halfExtents` around `center`, rotated by `angle` degrees.

## PhysicsBodyOrigin

Why a physics body exists (§5.3 composition rules).

- `RigidBody`: The owner's RigidBody, with its own colliders and those of collider-only descendants.

- `ImplicitStatic`: Solid colliders without a RigidBody above them: a static body.

- `ImplicitSensor`: Trigger colliders on an entity without its own RigidBody: a kinematic sensor that follows the entity.

- `Character`: The owner's CharacterController; its body is the controller's inner capsule.

- `Foliage`: One 32 m cell of a Foliage's instance colliders: a static compound body beside the composition's, which physics.bodyInfo never reports.

## PlayMode

How a play session runs (§5.6).

- `Play`: The game as it ships: scripts and audio run.

- `Simulate`: Play without scripts and audio, viewed through the editor camera.

## PlayRunState

The play state, in the vocabulary of _meta.playState.

- `Edit`: No play session (the editor edits its scene).

- `Play`: A running Play session.

- `Simulate`: A running Simulate session.

- `Paused`: A paused session of either mode.

## PlayStepRender

Which ticks of a play.step extract the play scene's game view (its primary camera) for rendering.

- `Every`: Every tick, one tick per frame.

- `Last`: Only the last tick; the ticks before it run as fast as the frame budget allows.

- `None`: No tick.

## PrefabOverrideKind

What a prefab override changes on one prefab entity of an instance.

- `Field`: One field of one component; Value is the field's value.

- `AddComponent`: A component added to the prefab entity; Value is the whole component.

- `RemoveComponent`: A component of the prefab entity removed from it; Value is null.

- `EntityKey`: An entity key (Name, Active or Tags); Value is the key's value.

- `RemoveEntity`: A prefab entity removed from the instance with its prefab descendants; Value is null.

## ProjectTemplate

What a new project starts with.

- `Empty`: The folder skeleton, .luaurc, .gitignore and an AGENTS.md stub; no scene.

- `Basic3D`: A camera with audio listener, sun, Studio environment and ground collider in a ready-to-edit scene.

## ProjectionType

How a camera projects the scene onto the screen.

- `Perspective`: Perspective projection with the vertical field of view VerticalFov.

- `Orthographic`: Parallel projection whose half height is OrthographicSize.

## RenderDebugView

What a view renders instead of the lit image (a debug view).

- `Lit`: The shaded image.

- `Albedo`: The base colour (factor times map), alpha ignored, sRGB-encoded.

- `Normals`: The shading normal (normal-mapped, world space) as N * 0.5 + 0.5.

- `Roughness`: The perceptual roughness (after its 0.045 clamp) as grey.

- `Metallic`: Metallic as grey.

- `Emissive`: The emitted radiance (Emissive times map times EmissiveStrength), clamped to [0, 1], sRGB-encoded.

- `AO`: The final ambient occlusion (GTAO, before the material's occlusion) as grey; white where it is off and on the background.

- `ShadowCascades`: Each surface coloured by the directional shadow cascade its view distance falls in: 1 red, 2 green, 3 blue, 4 yellow, blended across the blend bands; black means no surface, no shadow-casting directional light, or beyond the shadow distance (ShadowDistance or the camera's far clip, whichever is nearer), into which the last cascade fades over the last tenth of that distance. A uniform colour over an orthographic board means it lies in one cascade, which CascadeCount 1 suits.

- `Overdraw`: The fragments each pixel accepted before depth rejection: 1 blue, 2 cyan, 3 green, 4 yellow, 5 or more red; black where none.

- `LightCount`: The number of lights each pixel's light cluster holds, as a heat map.

## ReplayDivergence

The form of a recording's divergence record, which names what diverged when a replay's state hash differs.

- `Sketch`: A sketch of 1,217 bytes at every checkpoint, which names about a dozen differing entities.

- `Exact`: Delta tables of the entities whose fingerprints changed since the previous checkpoint, about 9 bytes each, which name every differing entity.

## ReplayDivergenceKind

How an entity a failed replay names differs from its recording.

- `Changed`: Its fingerprint differs.

- `Added`: Only the playback holds it (in an incomplete sketch, divergedComplete false, it may also be an entity whose recorded state the sketch could not pair).

- `Removed`: Only the recording held it.

## SaveDataTarget

Which save-data store savedata.get reads.

- `Editor`: The play store: what a live play session starts with and its SaveData.Commit writes.

- `Play`: The running play session's store, as its scripts see it now.

## SceneDiffAgainst

What scene.diff compares the open scene with.

- `Saved`: The scene's file on disk.

- `Revision`: The scene as it was at an earlier revision the undo history holds.

## SceneEntityChangeKind

How one entity changed.

- `Created`: The entity did not exist before.

- `Destroyed`: The entity no longer exists.

- `Modified`: The entity exists in both and differs.

## SceneTarget

Which scene a request reads or changes (§13.4 "Target").

- `Edit`: The scene open in the editor; changes are undoable commands.

- `Play`: The running play session's scene; changes are transient and never undone.

## SceneTemplate

What a new scene starts with.

- `Empty`: No entities.

## SceneTreeFormat

How scene.tree reports the hierarchy.

- `Text`: A token-efficient outline with names, short ids, components and translations.

- `Json`: A flat list of entries in canonical order, with depth and parent.

## ScriptEvaluationContext

The scene and VM used by script.eval.

- `Edit`: Fresh read-only editor VM without lifecycle callbacks.

- `Play`: The live Play VM, subject to lockstep ownership.

## ScriptKind

Authenticated kind of the script's load-time return value.

- `Behaviour`: An attachable Script.Define class.

- `Module`: A required module.

- `TestSuite`: A Test.Suite definition.

## ScriptTemplate

The shipped template used to create a source file.

- `Behaviour`: An attachable behaviour class.

- `Module`: A reusable required module.

- `Test`: A Test.Suite source.

## SixDofAxisMode

What one axis of a SixDofJoint allows.

- `Free`: The axis moves freely.

- `Limited`: The axis moves between its lower and upper limit.

- `Fixed`: The axis does not move.

## SoundWave

The oscillator of a sound effect layer.

- `Sine`: A pure sine tone.

- `Square`: A square wave with an adjustable duty cycle: hollow, chiptune-like.

- `Triangle`: A triangle wave: soft, flute-like.

- `Saw`: A sawtooth wave: bright and buzzy.

- `Noise`: Seeded noise, resampled at the frequency: hiss, hits and explosions.

## Space

Coordinates relative to the entity's orientation or the world axes.

- `Local`: Entity orientation.

- `World`: World axes.

## SsaoQuality

The sample count of screen-space ambient occlusion (GTAO).

- `Low`: Fewest samples: fastest, noisiest.

- `Medium`: Balanced sample count (the default).

- `High`: Most samples: smoothest, slowest.

## StaticScope (enum)

The part of the hierarchy a Static component covers.

- `Subtree`: The entity and its descendants are static.

- `EntityOnly`: The entity alone is static; its descendants follow the Static components above it.

- `NotStatic`: The entity and its descendants are not static, even below a static ancestor.

## SubSceneMode (enum)

What loads a SubScene anchor's island.

- `Manual`: SubScene:Load and SubScene:Unload, or LoadOnStart at the session's start.

- `Distance`: The Source entity coming within LoadDistance of Center loads it, and going beyond UnloadDistance unloads it.

## SubSceneState (enum)

Where a SubScene anchor's island is; written by the engine only.

- `Unloaded`: No island is under the anchor.

- `Preparing`: A load was requested: the island is placed at ActivationTick.

- `Loaded`: The island is placed under the anchor.

- `Unloading`: An unload was requested: the island is destroyed at the next SubScenes phase.

- `Failed`: The last load failed (a null or unreadable scene, the entity cap); a new load retries.

## TerrainTool

What a terrain stroke does.

- `Raise`: Raises the surface under the brush by Strength times the falloff, in metres.

- `Lower`: Lowers the surface under the brush by Strength times the falloff, in metres.

- `Smooth`: Moves each sample under the brush towards the mean of its neighbours.

- `Flatten`: Moves the surface under the brush towards Height.

- `Paint`: Paints Layer's weight into the splat map under the brush, keeping the weights normalized.

- `Hole`: Cuts a hole: every heightfield sample within the brush's radius becomes a hole, and every triangle touching one has no surface.

- `Fill`: Fills holes: every heightfield sample within the brush's radius stops being a hole.

## TestIsolation

How much state the cases of a test suite share.

- `Suite`: Every case of the suite runs in one play session.

- `Case`: Every case runs in a fresh play session.

## TestMode

A run mode a test suite runs in.

- `Editor`: The editor's play mode, headless lockstep included.

- `Release`: An exported Release build.

- `Dist`: An exported Dist build.

## TestPauseOnError

A suite's PauseOnError override. A script error never pauses a test run, so no value changes the run's time.

- `Inherit`: Use the project's Scripting.PauseOnError, which pauses ordinary play only.

- `Pause`: Accepted for compatibility; the test run still keeps running after a script error.

- `Continue`: Keep running after a script error, as every test run does.

## TextAlignment (enum)

How the lines of a text element are aligned to each other.

- `Left`: Lines start at the left edge of the text block.

- `Center`: Lines are centred in the text block.

- `Right`: Lines end at the right edge of the text block.

- `Start`: Each line starts where its paragraph's direction starts: at the left edge for a left-to-right paragraph, at the right edge for a right-to-left one (Arabic, Hebrew); a paragraph without a strong character reads left to right. The Text component reads it as Left.

- `End`: Each line ends where its paragraph's direction ends: at the right edge for a left-to-right paragraph, at the left edge for a right-to-left one. The Text component reads it as Right.

## TextSpace (enum)

Where a text element is placed.

- `Screen`: On the screen, positioned by Anchor, Pivot and Offset.

- `World`: In the world, at the entity's transform.

## TextureCompression

Whether an imported texture or environment is stored block-compressed for the GPU.

- `Auto`: Compress by usage: BC7 for colour and linear data, BC5 for normal maps; BC6H for an environment's cubes.

- `None`: Keep the texels uncompressed (RGBA8, or RGBA16F for an environment): sprite, tile and UI art.

## TextureCoordinateSet

The texture coordinates a material map samples (glTF textureInfo.texCoord).

- `UV0`: The mesh's first texture coordinates.

- `UV1`: The mesh's second texture coordinates (glTF TEXCOORD_1); (0, 0) on a mesh without them.

## TextureUsage

How a texture's texels are interpreted.

- `Color`: Colour data (base colour, emissive): sRGB, mips filtered in linear light.

- `Linear`: Linear data (metallic-roughness, occlusion, masks): mips filtered on the stored values.

- `NormalMap`: Tangent-space normals: linear, every generated mip renormalized to unit vectors.

## Tonemapper

The curve that maps HDR scene colours to the display.

- `AgX`: AgX: filmic, hue-preserving highlight roll-off (the default).

- `ACES`: The ACES filmic approximation: higher contrast and saturation.

- `PbrNeutral`: Khronos PBR Neutral: keeps base colours faithful up to the highlights.

- `Linear`: No curve: exposure only, then clamped to the display range.

## TrailAlignment (enum)

How a Trail's ribbon is laid.

- `Camera`: Each segment's width across the view direction, facing the camera.

- `Surface`: Each segment's width across SurfaceNormal, lying flat on that plane, as a wake on water.

## TrailCurveAxis (enum)

What a Trail's width and colour keys' Time measures.

- `Age`: A point's age over the trail's Lifetime: 0 new, 1 dying.

- `Length`: A point's distance from the head over the trail's length: 0 the head, 1 the tail.

## TrailSpacing (enum)

When a Trail records a new point.

- `Distance`: Once its entity is Interval metres from the last point.

- `Time`: Interval seconds after the last point.

## TrailTextureMode (enum)

How a Trail's texture runs along it.

- `Stretch`: Once over the whole trail, head to tail.

- `Tile`: Repeating every TileLength metres from the head.

## UiCanvasRenderMode (enum)

Where a UI canvas is drawn: over the scene image, or in the world.

- `Screen`: Over the scene image, after the scene and its texts, laid out in scene pixels.

- `World`: As a rectangle in the world at the canvas entity's transform, depth-tested against the scene, laid out in its own canvas pixels.

## UiCrossAlignment

Where each child of a container sits across its main axis.

- `Start`: At the start of its line: the top (Horizontal, HorizontalReverse) or the left edge (Vertical).

- `Center`: Centred across the main axis.

- `End`: At the end of its line: the bottom (Horizontal, HorizontalReverse) or the right edge (Vertical).

- `Stretch`: Stretched to fill its line's cross size (a Grid child: its cell's).

## UiImageFilter (enum)

How a UI image samples its texture.

- `Point`: The nearest texel: pixel art, and a 1:1 image reproduces its texels exactly.

- `Linear`: Bilinear filtering between texels.

## UiImageType (enum)

How a UI image fills its element's rectangle.

- `Simple`: The sprite frame is stretched over the rectangle.

- `Sliced`: The frame's 9-slice borders keep their size; the edges and the centre stretch.

## UiLayoutDirection (enum)

The main axis of a UI layout container.

- `Horizontal`: Children follow each other from left to right.

- `Vertical`: Children follow each other from top to bottom.

- `HorizontalReverse`: Children follow each other from right to left, Horizontal mirrored inside the padding (a right-to-left row; MainAlignment Start at the right edge); a slider's Min is at the right edge.

## UiLayoutKind (enum)

How a UI layout container places its children.

- `Stack`: One after another along Direction, each at its own size.

- `Grid`: In cells of CellSize, Columns cells per row (Horizontal, HorizontalReverse) or per column (Vertical).

- `Flex`: A stack whose children grow into free space and shrink when they overflow, wrapping with Wrap.

## UiMainAlignment

Where a container's children sit along its main axis when they do not fill it.

- `Start`: At the start: the left edge (Horizontal), the right edge (HorizontalReverse) or the top (Vertical).

- `Center`: Centred along the main axis.

- `End`: At the end: the right edge (Horizontal), the left edge (HorizontalReverse) or the bottom (Vertical).

## UiMaskShape (enum)

The shape a UI mask clips its element's descendants to.

- `Rectangle`: The element's rectangle, turned with it.

- `Ellipse`: The ellipse inscribed in the element's rectangle.

- `Image`: The alpha of the element's own image: its UiImage frame stretched over the rectangle, or its UiRawImage texture over its UvRect; without one, the rectangle. The pointer is tested against the rectangle.

## UiScaleMode

How a UI canvas maps its units to scene pixels.

- `ConstantPixelSize`: ScaleFactor scene pixels per canvas unit, whatever the scene resolution.

- `MatchHeight`: The canvas is ReferenceHeight units high, so it scales with the scene's height.

## UiTextVerticalAlignment (enum)

Where a UI text block sits in its element's rectangle.

- `Top`: The first line starts at the rectangle's top edge.

- `Middle`: The block is centred vertically in the rectangle.

- `Bottom`: The last line ends at the rectangle's bottom edge.

## UiWidgetKind

The UI widget ui.createWidget builds.

- `Canvas`: A UI canvas, the root of a UI tree.

- `Panel`: An image stretched over its parent: a background for a group of elements.

- `Image`: A 100 by 100 image.

- `Text`: A centred text.

- `Button`: A button with an image and a Label child.

- `Toggle`: A toggle box with a Check child that shows while it is on, and a Label child.

- `Slider`: A horizontal slider with Fill and Handle children.

- `ScrollView`: A vertical scroll view whose Content child stacks its children.

- `TextInput`: A single-line text field with a Text child that shows what is typed and a Placeholder child.

## ValidationScope

What project.validate checks.

- `Project`: The settings and every scene file under Assets/ (each open scene as it is in memory).

- `Scene`: The scene the request addresses only (the active scene without a scene target).

## VehicleTransmissionMode

Whether a WheeledVehicle's gears change by themselves.

- `Auto`: Shifts up above ShiftUpRpm and down below ShiftDownRpm, and into reverse for a negative Throttle, releasing the clutch on its own.

- `Manual`: Drives in the component's Gear with its Clutch, as a script or graph sets them.

## VehicleWheelCast

How a WheeledVehicle's wheels find the ground under them.

- `Ray`: One ray down each suspension: the cheapest, and a wheel drops into a crack narrower than it.

- `Sphere`: A sphere of the vehicle's smallest wheel Radius swept down each suspension.

- `Cylinder`: Each wheel's own cylinder, its Radius and Width, swept down its suspension: the wide tyre.

## ViewportView

Which view viewport.screenshot renders.

- `Scene`: The target scene through the editor's scene-view camera (the editor only).

- `Game`: The target scene through its primary camera: what the game shows.

## VolumetricFogQuality (enum)

The size of a VolumetricFog's froxels and the number of its depth slices.

- `Low`: 16-pixel froxels and 64 slices: the cheapest, with softer shafts.

- `Medium`: 8-pixel froxels and 64 slices.

- `High`: 8-pixel froxels and 128 slices: the finest in depth.

- `Ultra`: 4-pixel froxels and 64 slices: the finest columns, at twice High's froxels.

## WaterShape (enum)

What a Water covers.

- `Ocean`: An unbounded sea: all of X and Z and everything below its surface; one a scene.

- `Rectangle`: A bounded water (a pool, a canal, a cave lake): Size along the entity's local X and Z centred on it, from Depth below its base to Headroom above it.

## WeatherPrecipitation (enum)

What a Weather lets fall round the camera.

- `None`: Nothing falls; Wetness still wets the surfaces.

- `Rain`: Streaks DropLength long that splash where they land.

- `Snow`: Soft flakes DropWidth wide that sway as they fall, without splashes.

## WorldPauseSounds

What a world pause does to the world's playing voices, those of every group but Music and Ui (the Sfx and Ambience groups'); the Music and Ui groups' play on either way.

- `Pause`: The world's voices (every group's but Music and Ui) pause until the world resumes.

- `Finish`: The voices play on to their end.

## AnimationEvent

`{Name: string, Layer: number, Clip: AssetRef, Time: number}`

An animation clip's named event that an Animator layer's time passed: its name, the 1-based layer, the layer's clip and the event's time in it.

## AudioFilter

`{LowPass: number, HighPass: number}`

A group's filter as scripts last asked for it with Audio.SetGroupFilter: its cutoffs in Hz, 0 for a section that is off.

## AudioFilterOptions

`{LowPass: number?, HighPass: number?, Seconds: number?}`

Audio.SetGroupFilter's filter: LowPass and HighPass, cutoffs in Hz (10 to 20000; nil or 0 is off), and Seconds, the ramp to them (0 to 60; default 0, at once). No other key is accepted.

## AudioPropagation

`{Gain: number, LowPass: number, Distance: number, Position: vector, Portal: Entity?, Direct: boolean}`

How a sound reaches the listener through walls and rooms (Audio.GetPropagation): Gain, its level (0 to 1); LowPass, the cutoff in Hz it is muffled to (0 none); Distance, the path's length in metres; Position, where it is heard from (the point itself, or along the doorway its path enters the listener's room through, at the path's length); Portal, that doorway's AudioPortal (nil for the direct path); Direct, whether it came straight through the walls between.

## CollisionContact

`{Point: vector, Normal: vector, RelativeSpeed: number, Collider: Entity, OtherCollider: Entity}`

First contact from the receiving body's side, with collider identities for compounds.

## DisplayMode

`{Width: number, Height: number, RefreshRate: number}`

One video mode of the monitor: its size in pixels and refresh rate in Hz.

## DisplaySettings

`{WindowMode: "Windowed" | "Borderless" | "Exclusive", Width: number, Height: number, RefreshRate: number, VSync: boolean}`

A window's display settings: WindowMode Windowed, Borderless or Exclusive; the window's size in screen units (the video mode's in the full-screen modes); the refresh rate of a full-screen mode (0 windowed); and vertical sync.

## DisplaySettingsRequest

`{WindowMode: ("Windowed" | "Borderless" | "Exclusive")?, Width: number?, Height: number?, RefreshRate: number?, VSync: boolean?}`

A request of Application.SetDisplaySettings: the DisplaySettings members to change; a member left out keeps its current value.

## FieldOptions

`{Min: number?, Max: number?, Step: number?, Tooltip: string?}`

Editor metadata and numeric validation bounds for a field.

## FingerprintOptions

`{Subtree: boolean?, Include: {string}?, Exclude: {string}?, Members: boolean?, Body: FingerprintBody?}`

What a fingerprint covers: Subtree the entity and its descendants (default false: the entity alone); Include only these components and Exclude these, by registry name, at most 64 each (default: every component, unknown preserved ones included); Members its name, parent, active flag and tags (default true); Body its physics state, Full (the default), Pose or None.

## GameVersion

`{Version: string, Major: number, Minor: number, Patch: number, Label: string, Development: boolean, EngineVersion: string, Build: string}`

The game's version (Application.GetGameVersion): the project's Export.Version and its three parts, the export's build label ("" without one and in the editor), Development (true in the editor, false in an exported game), the engine version Application.GetVersion returns and the running binary's build id.

## GamepadRumble

`{Low: number, High: number, Remaining: number}`

A gamepad's running rumble request (Input.GetGamepadRumble): the low-frequency (left) and high-frequency (right) motor speeds from 0 to 1, and the seconds left at the fixed rate.

## InputBindings

`{Type: "Button" | "Axis", Bindings: {string}, Positive: {string}, Negative: {string}, Gamepad: string, Invert: boolean}`

An input action's bindings in force (Input.GetBindings), by canonical binding name: a Button action's Bindings; an Axis action's Positive and Negative keys and buttons, its Gamepad axis (empty for none) and whether Invert flips that axis. The lists of the other type are empty.

## InputBindingsRequest

`{Bindings: {string}?, Positive: {string}?, Negative: {string}?, Gamepad: string?, Invert: boolean?}`

A rebinding of Input.SetBindings: the InputBindings members to replace, each list at most 32 binding names; a member left out keeps its value in force. An action keeps its type.

## MusicOptions

`{Volume: number?, FadeSeconds: number?, Loop: boolean?, Intro: AssetRef?, Pitch: number?}`

Audio.PlayMusic's options: Volume, the music's linear level (0 to 1; default 1; louder music raises the Music group with SetGroupVolume); FadeSeconds, the fade to it (0 to 60; default 0, at once); Loop (default true), which loops the clip after its intro; Intro, a clip played once before the clip, which follows it from the first frame after its last (both of one sample rate, channel count and sample format: two sound effects or two imported files); Pitch, a multiplier of the clip's speed (0.01 to 16; default 1): a voice that starts plays at it and the music already playing takes it at once, while a voice fading out keeps its own (ramp the Music group with SetGroupPitch to slide it). No other key is accepted.

## MusicState

`{Clip: AssetRef, Intro: AssetRef?, Volume: number, Loop: boolean, Pitch: number}`

The session's music as scripts last asked for it with Audio.PlayMusic: its clip, intro, Volume, Loop and Pitch.

## NavigationAgentType

`{Name: string, Radius: number, Height: number, MaxSlope: number, MaxStep: number}`

An agent type of the scene's navigation mesh as it was baked: its name, clearance, headroom, steepest slope (degrees) and highest step, in metres.

## NavigationLinkCrossing

`{Corner: number, Link: Entity, Kind: string}`

An off-mesh link a path crosses: corners[Corner] is where it starts and corners[Corner + 1] where it ends, Link the NavLink's entity and Kind its Kind (Jump, Leap, Drop), so the script plays the leap. A link of a world's SubScene island, which the world's bake joins, names the id its placement under the anchor gives it, an entity that exists only while the island is loaded.

## NavigationPassageCrossing

`{Corner: number, Passage: Entity, Key: string, Open: boolean}`

A NavPassage a path crosses: corners[Corner] is the last corner before the path enters it, Passage its entity, Key its key and Open whether it was open when the path was found (a closed one is crossed with its key). Re-plan in OnNavPassageChanged when one changes.

## NavigationQueryOptions

`{MinY: number?, AroundObstacles: boolean?, Keys: {string}?, Avoid: {string}?, AvoidPassages: {Entity}?, Access: Entity?}`

A navigation query's options: MinY leaves out every polygon of the surface that dips below it (a tide's water line), so nothing the query returns lies below it. AroundObstacles, FindPath's only (the other queries refuse it), routes the path round the scene's NavObstacles where the way round is walkable (a parked vehicle in the open), also from a start or to a goal right beside one; an obstacle that closes the only way, or one the start or the goal lies in, leaves the path across it (mark a lane it may block with a ClosedByObstacles NavPassage). The walking queries' passage keys (FindPath, Raycast, RandomPoint's spread, IsReachable; ClosestPoint refuses them): Keys pass the closed NavPassages holding one of them, Avoid keeps out of the NavPassages holding one of them and AvoidPassages out of those NavPassages, open or not (each at most 32 entries, keys of 1 to 32 bytes), and Access adds that entity's NavAccess to them.

## NavigationRaycast (type)

`{Clear: boolean, Point: vector, Normal: vector, Fraction: number}`

A walk along the navigation surface: Clear when nothing blocks it, Point where it ends on the surface, the blocking edge's horizontal Normal (pointing back along the walk; zero when Clear) and the Fraction of the way it got in XZ.

## OneShotOptions

`{Pitch: number?, Occluded: boolean?, LowPass: number?, HighPass: number?, Send: number?}`

Audio.PlayOneShot's options: Pitch, a multiplier of the clip's speed (at least 0.01; default 1; played at its pitch times its group's, at most 16, as an AudioSource's Pitch); Occluded, whether a spatial one-shot is heard through walls and rooms as Audio.GetPropagation describes (default nil: the project's Audio.Occlusion.Enabled; a one-shot names no entity, so a collider its position lies inside muffles it: play it just outside the surface); LowPass and HighPass, the one-shot's own filter cutoffs in Hz (10 to 20000; nil or 0 is off; occlusion muffles further); Send, its reverb send, a multiplier of its group's (0 to 4; default 1). No other key is accepted.

## PerformanceStats

`{RenderAvailable: boolean, GpuAvailable: boolean, Fps: number, CpuMilliseconds: number, GpuMilliseconds: number, VisibleLights: number, DroppedLights: number, ShadowedLights: number, DrawCalls: number, Triangles: number, Particles: number, SkinnedMeshes: number, Bodies: number, ActiveBodies: number, Entities: number, ScriptHeapBytes: number, MaxShadedLights: number, CachedPointShadows: number, CachedSpotShadows: number, SsrTiles: number, SsrTracedTiles: number, SsrTracedPixels: number, PlanarReflections: number, DroppedPlanarReflections: number, TransformsUpdated: number, EntitiesVisited: number, StaticCellRebuilds: number, StaticItems: number, StaticCellsVisible: number, SkyUpdates: number, LodCrossFades: number, DistanceCulledMeshes: number, WaterSurfaces: number, SubScenesLoaded: number, SubSceneEntities: number, FoliageInstances: number, FoliageInstancesVisible: number, TextureViews: number, DroppedTextureViews: number, ProcessHeapAvailable: boolean, ProcessHeapBytes: number, Voices: number, PhysicsCompositions: number, SubScenesPreparing: number, SubSceneStalls: number, SubSceneStallMilliseconds: number, ReleasedAssets: number}`

The performance readout of Application.GetStats: frame-paced observations, never simulation state.

## PhotoOptions

`{Width: number?, Height: number?, Ui: boolean?, Camera: Entity?}`

A photo's options: its Width and Height in pixels (16 to 8192; one given, the other follows the view's aspect; neither, the view's size), Ui (true draws the Screen canvases too; World canvases are always drawn) and Camera (an entity with a Camera; the primary camera by default).

## PhotoStatus

`"Pending" | "Saved" | "Failed" | "Unavailable"`

A photo's state: Pending until its image is written, Saved once it is, Failed or Unavailable with a reason.

## RaycastHit

`{Entity: Entity, Body: Entity, Point: vector, Normal: vector, Distance: number}`

A query hit distinguishes the collider entity from its body owner.

## RopeContact

`{Point: vector, Normal: vector, Entity: Entity?, Distance: number, Wrap: boolean}`

Where a rope's cable touches a collider or another rope after the last physics step: the world point, the surface's normal (toward the cable), the collider's entity or the other rope's (nil when it is disabled or destroyed), the distance along the cable from its start in metres, and whether the taut cable wraps round it there, carrying its load along the wrapped path.

## ScriptError

`{id: number, kind: string, script: string, line: number, column: number, message: string, callback: string, entity: string, entityName: string, tick: number, count: number, jsonPointer: string, traceback: {{script: string, line: number, ["function"]: string}}}`

Owned script diagnostic with exclusive occurrence cursor.

## ScriptInstance

`{Entity: Entity}`

Every behaviour instance owns an Entity identity and copies its declared field defaults.

## SurfaceInfo

`{Friction: number, Restitution: number, SurfaceVelocity: vector, Layer: number?, Name: string?}`

The values contacts with a collider use: its ColliderSurface's friction and restitution and its surface velocity in world space (m/s), or its body's friction and restitution with no velocity. On a terrain cell, Layer is the cell's terrain layer (1-based) and Name that layer's Surface, whose Friction and Restitution then apply with no velocity; both are nil elsewhere, and Name for a layer without one.

## TestAudioLevels

`{RmsLeft: number, RmsRight: number, Peak: number}`

Stereo RMS and absolute peak of the requested simulation sample interval.

## TestAudioSource

`{Voice: string, CursorFrames: number, LengthFrames: number, StartFrame: number, LowPass: number, HighPass: number, Send: number, Pitch: number, Gain: number, OcclusionLowPass: number, OcclusionDistance: number, OcclusionPortal: Entity?}`

An AudioSource's voice now: its engine handle as 16 hexadecimal digits, its position and length and the frame it started at, in its clip's frames, its filter's cutoffs (Hz, 0 off; an occluded voice's low-pass the lower of its own and its occlusion's) and reverb send, the pitch it plays at (its own times its group's, Audio.SetGroupPitch's ramp included), its gain (the level occlusion lets through, 0 to 1; 1 unoccluded) and, while it is occluded, the low-pass its occlusion muffles it to (Hz, 0 none), the length of the path it is heard along (metres) and the AudioPortal that path enters the listener's room through (nil for the direct path); 0, 0 and nil while it is not occluded.

## TestCaseOptions

`{TimeoutTicks: number?}`

Positive tick timeout overriding the suite default.

## TestExtraction

`{Alpha: number, Frame: number}`

The last completed render extraction: its interpolation Alpha, and Frame, the number of extractions completed so far.

## TestMusic

`{Voice: string, Clip: AssetRef, Intro: AssetRef?, InIntro: boolean, CursorFrames: number, LengthFrames: number, FadeVolume: number, FadingOut: number}`

The session's music voice as of the last AudioUpdate phase: its engine handle as 16 hexadecimal digits, its clip, the intro it started with and whether it still plays it, its position and length in the frames of the clip it plays (the intro's while InIntro), its level and the music voices still fading out.

## TestReverb

`{RoomSize: number, Damping: number, Width: number, Wet: number}`

The listener's reverb as the last AudioUpdate phase blended it from the scene's AudioReverbZones.

## TestSuite (type)

`{Name: string, Body: () -> (), Options: TestSuiteOptions}`

Authenticated suite constructor result.

## TestSuiteOptions

`{CaseTimeoutTicks: number?}`

Default positive tick timeout for cases in a suite.

## UiElementRect

`{Min: vector, Max: vector, Canvas: Entity}`

A UI element's laid-out rectangle: its top-left (Min) and bottom-right (Max) corners as (x, y, 0), x right and y down, in scene pixels for an element of a Screen canvas and in its canvas's own pixels for one of a World canvas, and the canvas it belongs to (Canvas).

## WaterSample

`{Water: Entity, Height: number, Normal: vector, Velocity: vector, Depth: number}`

The surface of the water that holds a point: the Water's entity, the surface's world height, unit normal and velocity (with the current) under the point, and Depth, the height minus the point's y: positive under water.
