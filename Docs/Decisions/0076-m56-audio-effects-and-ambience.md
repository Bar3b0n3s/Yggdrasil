# 0076 — M56 Audio effects and ambience

- **Status:** accepted. M56's plan and milestone record, in phase 10 of the Skerries program (`Docs/Decisions/0060-skerries-engine-program.md`).
  - **The record.** M56's builder amends this record on `milestone/m56` as each wave lands, in "The W56.1 record" to "The W56.3 record", making decision 3 exact where it leaves a choice to the milestone. The lead's reviews and the landing follow.
  - **Closes** the start-offset half of `Docs/Backlog.md` §2's row `:117` (a position that gameplay reads stays out) and the effects half of `:118` (reverb, filters); reopens no §6 limit.
  - Lead-owned.
- **Date:** 2026-11-30.
- **Decided by:**
  - the product owner: the program, M56's design default and its gate (ADR 0060 decisions 2, 4 and 7), verblib (decision 5, the owner's answer 2; `Docs/Decisions/0001-approvals.md:35`) and the research's recommendations (the owner's answer 8);
  - the lead: the waves, the design defaults below, the research's questions (decision 4) and the ledger needs; recorded by the lead.
- **Base:** main `8338a426`, engine 0.10.0 (`Engine/Source/Engine/Core/BuildId.h:41`), phase 9's gated tree, with phase 10's setup (`Docs/Decisions/0073-phase-10-setup-follow-ups.md`) to land before the fork. Every value this record calls today's was read at `8338a426`. Of the setup, M56 meets only item 3 (Perf.py's GPU sampling in a fixed state): M56's perf part appends after the setup's `Scripts/Perf.py` and measures CPU only (decision 3L). It touches none of `Sky.slang`, `EnvironmentBaker`, `BloomPass`, `DepthPyramidPass` or `PlanarReflectionPass`. `Docs/Backlog.md`'s lines are cited at phase 10's documents commit (`4ad300c1`), after its §1 rows, so four lines past those at `8338a426` from its line 55 on.
- **Authority:**
  - Roadmap "Rules for every milestone"; ADR 0023; ADR 0028 decisions 10, 11 and 17;
  - ADR 0060 decisions 1, 2, 4 to 9 and its risk "The device-thread hand-off in M56" (`0060:710`);
  - ADR 0015 (M12's contract: `AudioTypes.h`, `AudioEngine.h`, `AudioSystem.h` and `AudioMethods.h` are frozen, so every change below to them is a reviewed one); ADR 0057 decisions 2, 3, 6, 8 and 14 (M40: the one-setting-per-pull hand-off, fades, engine-less sessions, no hash, the world pause's groups); ADR 0043 decision 9 (the session's mix); ADR 0050 decision 3 (the world pause); ADR 0069 decisions 3B, 3D and 3F (M50: islands in one world);
  - Architecture §5.3, §10.1, §10.2, §10.4, §11.5, §13.5 and §15.5.
- **Brief:** Skerries' S09 (`Projects/Skerries/Design/EngineTasks/S09-AudioEffects.md`), Expected items 1 to 5.
- **Research:** `bin/Reviews/P8/research/life.md`, its S09 section (`:13-251`) and "Across the group" (`:802-868`), re-verified at `8338a426`. Where it and this record differ, this record is the rule (decision 4).

## Context

- **The brief.** Caves, ruins' halls and the open sea must sound different (reverb zones or a per-source send, with cave, hall and open-air presets); falling into the sea and the pause menu muffle the world (low-pass and high-pass per group and per source, set by script); copies of one loop must not play in phase (start offsets, random for loops, and a readable position); an `Ambience` group with its own volume beside `Music`, `Sfx` and `Ui`; all of it off the state hash, Simulate and device-less headless runs unchanged. Its checks: a suite reads back the reverb, the filters, the positions and the offsets; an OBS recording of a walk from the beach into a cave and of a fall into the sea; an ambience slider in the options.
- **What the engine has today** (each fact checked at `8338a426`):
  - **The graph.** `ma_engine` is device-less at 48 kHz stereo (`Audio/AudioEngine.cpp:740-750`); Master, then one `ma_sound_group` per `AudioGroup` (`:752-757`, `SoundNode::CreateGroup` `:115-125`); each voice is one `ma_sound` created in its group (`:1447-1471`) and moved by `ApplyGroup` (`:1067-1071`). No effect node exists anywhere in `Engine/`, `Editor/` or `Runtime/`. Pulls run in chunks of at most 480 frames (`:34`, `:949`) and replace every non-finite sample with silence (`:225-233`, `:974`).
  - **The groups.** `AudioGroup {Music, Sfx, Ui}`, `AudioGroupCount = 3` (`Audio/AudioTypes.h:48-56`), registered at `Scene/Registration/AudioRegistration.cpp:42-45`. Per-group arrays: `AudioEngine.cpp:576` and `:608`, `Scene/AudioSystem.cpp:29` and `:189`, `Automation/Methods/AudioMethods.cpp:67` (a literal list of the three), `EditorCore/Play/EditorPlayController.cpp:68-84` (the editor's mixer baseline, `:191`).
  - **M40's hand-off.** A fader setting is handed to miniaudio at most once per voice per pull and per `Update`, the last one winning (`FlushFaders`, `AudioEngine.cpp:1243-1262`, called at each pull's start `:943` and in `Update` `:1697`; `AudioEngine.h:107-121`; ADR 0057 decisions 2 and 3), because miniaudio's fader hand-off is four separate atomics. miniaudio documents only `ma_node_graph_read_pcm_frames` as lock-free (`Vendor/miniaudio/miniaudio.h:2425-2426`) and advises scheduling state changes from a processing callback (`:2410-2412`); an output bus's volume is one atomic float (`:73922-73933`).
  - **miniaudio** 0.11.25 at `9634bedb` (`Vendor/miniaudio/VENDOR.md:6-7`) keeps its core nodes (`ma_splitter_node_init` `miniaudio.h:10893`, `ma_lpf_node_reinit` `:10939`, `ma_hpf_node_init` `:10961`) and has no reverb: the vendoring removed "extra nodes" (`VENDOR.md:29`), where upstream's `extras/nodes/ma_reverb_node/verblib.h` lives (verblib 0.5, 2022-10-25, MIT-0 or the Unlicense, a single header with no allocation: about 101,800 inline floats, about 0.4 MB, per instance; 1 or 2 channels at 22,050 to 176,400 Hz; read upstream at the pinned commit).
  - **Seek and position.** Every voice starts at frame 0 (`PlayVoice`, `AudioEngine.cpp:1418-1515`, `ma_sound_start` `:1500-1504`); `ma_sound_seek_to_pcm_frame` exists (`miniaudio.h:11465`). `AudioVoiceInfo::CursorFrames` (`AudioEngine.h:316-324`), `audio.stats`' `cursorFrames` and `lengthFrames` (`Automation/Methods/AudioMethods.h:42-43`) and `Test.GetMusic` (`Resources/Scripting/Engine.d.luau:2732`; `Scripting/Bindings/Test.cpp:431-462`) already report positions; no script reads an `AudioSource`'s. A clip's length is known at load (`AudioClipData::FrameCount`, `SampleRate`, `Asset/AudioClipData.h:49-51`; `ResolvedAudioClip::Data`, `Scene/Private/AudioClipRegistry.h:28-33`).
  - **Sources and the system.** `AudioSourceComponent` (`Scene/Components/AudioSourceComponent.h:16-30`); `AudioSystem` maps it to a voice (`MakeVoiceSettings` `AudioSystem.cpp:129-145`, `StartSourceVoice` `:277-296`), plays `PlayOnStart` at `Start` (`:583-616`) and later sources at the next `Update` (`:618-635`, over M43's canonical view counted in `EntitiesVisited`, `:625-628`), hears from the listener's rendered pose (`UpdateListener` `:309`). The session's mix: `InitializeMix`, `TakeMix`, `AdoptMix` over the three volumes (`AudioSystem.h:164-174`; `.cpp:527-580`), handed over at a transition (`Session/PlaySession.cpp:1249-1252`, `:1282-1292`). The frame phase updates the system, then pulls (`PlaySession.cpp:1701-1722`).
  - **The world pause** holds every group but `Music` and `Ui` (`AudioSystem.cpp:203-208`; `AudioSystem.h:137-144`; ADR 0057 decision 14): a fourth group is held without a code change. The descriptions say "today the Sfx group's" (`Scripting/Bindings/Time.cpp:131`, `Automation/Methods/PlayMethods.cpp:511`, `:588`, `Scripting/ScriptHost.h:40`).
  - **Scripts.** `Audio` has six functions (`Engine.d.luau:2386-2400`; `Bindings/Audio.cpp:220-272`); `AudioSource` has `Play`, `Stop`, `Pause`, `Resume`, `IsPlaying` (`Bindings/Components.cpp:562-567`); the bindings reach the system through `IScriptHost::GetAudio` (`ScriptHost.h:111`), and in a session without an engine the mixer calls are checked and ignored (`Bindings/Audio.cpp:25-36`; ADR 0057 decision 6).
  - **Islands (M50).** A session holds one scene, into which `SubScene` anchors place islands with ids `DeriveSubSceneEntityID(anchor, id)` (`Scene/SubScenes.h:73`); its one `AudioSystem` serves every island's sources: a `PlayOnStart` one starts at the `Update` after its activation and stops at its unload (`AudioSystem.h:21-25`; Architecture §10.2, `Docs/Architecture.md:1573`; "AudioSystem: an island's PlayOnStart sources start after its activation and stop at its unload", `Tests/Source/Engine/Scene/SubScenesTests.cpp:903`). Placement leaves out only `UniquePerScene` components, `SubScene` and an Ocean, and demotes a primary camera or listener (`Scene/SubScenes.cpp:148-158`).
  - **The editor's overlays** outline a Rectangle Water with `DebugDrawList::AddBox` (`Scene/RenderAnnotations.cpp:152-159`; `AddBox` and `AddSphere`, `Renderer/DebugDrawList.h:160-163`).
- **Corrections to the brief** (each goes to the Skerries session through the product owner at the phase's end; the first five are ADR 0060 decision 9's, `0060:320-323`, `:342`):
  1. **Simulate has no audio at all** (§10.2); "Simulate unchanged" holds by construction, and zones and filters do nothing there.
  2. **Positions are already observable:** `audio.stats` reports each voice's cursor and length. A start offset lands; gameplay never reads a playback position (it follows the device in live play, so a replay would diverge, ADR 0052's reason); only test runs read it (`Test.GetAudioSource`).
  3. **"Off the state hash" holds for voices only.** The new components are serialized and hashed like any component; no committed hash moves because no scene holds them yet.
  4. **Pause muffling** is `Time.PauseWorld("Finish")` plus `Audio.SetGroupFilter` on `Sfx` and `Ambience`; `"Pause"` holds the world's voices, now those of `Sfx` and `Ambience`.
  5. **One reverb, the listener's.** The listener's space echoes: zones blend into one reverb at the listener, so a surf source heard from inside the cave takes the cave's reverb; a per-source send scales a source's share (a radio stays dry). Scripts set the zones' fields, not the reverb itself.
  6. **Groups:** one fixed `Ambience` group, not groups declared in settings (no migration, no re-hash).
  7. **Ambience layers** are `AudioSource`s in the `Ambience` group: their crossfade with place is spatial attenuation and the zones, with weather a script's `Volume` ramp; no layer component (ADR 0060 decision 4's M56 row says so, amended in phase 10's documents commit).
  8. **Underwater** is the game's: `Water:IsUnderwater(position)` (M47, `Engine.d.luau:2236`) on the camera, then a group low-pass.
  9. **Random offsets** come from the entity's UUID and its clip, never the session's `Random`, so no hash or replay moves; an island's copies differ by anchor, through their derived ids.

## Decisions

### 1. Scope

S09, items 1 to 5, as one milestone M56 in phase 10 (ADR 0060 decision 2). It delivers:
- low-pass and high-pass filters per group and per source, and per-group and per-source reverb sends, on first-party nodes behind M40's one-setting-per-pull hand-off;
- one reverb (verblib's Freeverb behind a first-party node) that follows the listener across `AudioReverbZone`s, with six presets;
- start offsets (`AudioSource:Play(offset)`, `StartOffset`, `RandomStartOffset`) and a position that only test runs read;
- a fixed `Ambience` group; the session's mix carrying filters and sends;
- `audio.stats` fields, a zone outline in the scene view, two perf metrics, FeatureTest coverage in every mode.

**Out** (`Docs/Backlog.md` §2 at landing):
- a playback position that gameplay reads (ADR 0060 decision 1; the row `:117` keeps it);
- groups declared in the project's settings; a reverb bus per zone; a reverb that scripts set directly over the zones;
- filters and sends on one-shots (they take their group's); a fade of an `AudioSource`'s level (`AudioSource:FadeTo`); a filter's resonance (Q is fixed, decision 4);
- occlusion, early reflections, convolution reverb; a reverb in edit mode or Simulate.

**Accepted at landing** (§6):
- one reverb per session, at the listener's pose: a zone's removal (an island's unload, a disable) moves the blend within one ramp (50 ms);
- a random offset is fixed per entity and clip: the same phase every session and every restart;
- the group filter applies alike to a group's dry signal and its send;
- a streamed voice started at an offset under threaded decoding (windowed runs) may be silent until its seek job runs, as `:400`'s short streamed loop is, if W56.1 measures it;
- a chained voice (the session's music) starts at frame 0.

### 2. Structure: one milestone, three waves

| Phase | # | Name | Brief | Lands | Gate | Size (builder-sessions) |
|---|---|---|---|---|---|---|
| 10 | M56 | Audio effects and ambience | S09 | "any" (ADR 0060 decision 2): **second** in phase 10's fixed train order (M55, M56, M57, M58, M54; ADR 0060's phase 10 ledger), with no adaptation at its merge beyond appends in the regions of decision 8; its one build change (verblib's translation unit) lands early, and its `PlaySession.cpp` mix hunks before M57's | phase 10's batch `CI.py --require-clang-cl` | ~6.5 (W56.1 ~3, W56.2 ~2, W56.3 ~1.5), +0.5 at risk (the device-thread hand-off) |

One builder, on `milestone/m56` in `D:/Engine/.claude/worktrees/m56`, works the waves in order. No contract (ADR 0060 decision 7 gives one only to M47).
- **W56.1, the engine (Audio; CPU, device-less and Null-backend):** `Ambience`; verblib vendored; the filter, voice and reverb nodes with their mailbox; the graph; start frames; the mix; `AudioEngine`'s API; the unit cases, the bit-identity digest first (recorded on the base before any change).
- **W56.2, the scene, scripts and automation (CPU):** the two components and their enums; `Scene/AudioReverbZones`; `AudioSystem`'s blend, effects, offsets and mix; the world pause's descriptions; the script API and `Test` reads; `audio.stats`; the zone outline; the fuzz seeds; the island cases.
- **W56.3, coverage and documents:** FeatureTest's scaffold, scenes and suite; `test_audio.py`; Perf.py's part; Architecture, the Roadmap, the Backlog, the skills, the generated references.

### 3. Design defaults: M56 Audio effects and ambience

**What M56 adds:** two components and two registry enums in the Audio category, an `AudioGroup` value, engine types and members, first-party nodes, four `Audio` functions, two `Test` functions, an optional argument, four aliases, `audio.stats` fields, a zone outline, two perf metrics and a capture part, one FeatureTest scaffold.
**What it does not add:** a category, a validation code, a settings section, a namespace, an `IScriptHost` or `IScriptTestHost` member, a callback, a readout member, an automation method or MCP tool, a `PlaySessionPhase`, a state-hash block, a format version, an `AssetType`, a render pass, pipeline, shader or snapshot member, a golden, a fuzz target, a module, a `ModuleRules.json` entry or a vendored library directory.

**A. `Ambience`** (`Audio/AudioTypes.h`, reviewed): `AudioGroup::Ambience` = 3, appended; `AudioGroupCount` 4; `AudioGroupToString` "Ambience"; registered after `Ui` (`AudioRegistration.cpp:45`): "Environmental loops (surf, wind, rain, birds), with their own volume; held by the world pause." Enums serialize by name, so no scene changes. Every per-group array above takes four, and `AudioMethods.cpp:67`'s literal list names the four. Default mix: volume 1, filters off, sends `Music` 0, `Sfx` 1, `Ui` 0, `Ambience` 1.

**B. The graph** (`Audio/AudioEngine.cpp`; nodes in `Audio/Private/AudioEffectNodes.{h,cpp}`, new, miniaudio custom `ma_node` vtables):
- **Every voice** is created with an `AudioVoiceNode` attached before `ma_sound_start` (a voice is never re-wired while it plays): one input, two outputs, its optional low-pass and high-pass. Output 0 (dry) goes to its group; output 1 (send) to its group's send bus at the voice's `ReverbSend` (an output-bus volume, one atomic). `ApplyGroup` re-attaches the node's two outputs instead of the sound's. The node is declared before `Sound` in `AudioVoice` (`AudioEngine.cpp:515-555`), so the sound is uninitialized first.
- **Each group:** its `ma_sound_group` (the volume, as today) → an `AudioFilterNode` (the group's filter) → Master; and a send bus (an `ma_sound_group` whose volume is the group's volume times its send) → a second `AudioFilterNode` with the same filter → the reverb.
- **The reverb:** one `AudioReverbNode` per engine, its input the four send buses, its output Master. Master's volume covers it.
- **Bit identity.** A section that is off is an exact copy; the reverb writes exact silence at wet 0. A voice without effects therefore mixes bit-identically to today (W56.1 commits the digest of a fixed capture taken on the base before any change).
- **Filters:** RBJ second-order low-pass and high-pass sections at Q = 1/√2, coefficients from `Core/DetMath` (the same captured PCM in every configuration). 0 Hz is off; any other cutoff is 10 to 20,000 Hz (`MinAudioFilterHz`, `MaxAudioFilterHz`, `AudioTypes.h`). A cutoff moves geometrically per 32-frame block over its ramp; a section turned on or off ramps from or to 20,000 Hz (low-pass) or 10 Hz (high-pass) and copies exactly only while off; a section entering bypass zeroes its history. Denormal states are flushed.
- **Failure:** a node whose output holds a non-finite sample resets its state and writes silence for that block, counted in `AudioEngineStats::EffectResets`.

**C. The hand-off** (M40's rule for every new node, ADR 0060's risk): the main thread keeps each node's wanted setting (filter target and ramp; reverb target and ramp; a reset) in the engine's record, and `FlushEffects` (beside `FlushFaders`, at each pull's start and in `Update`) hands at most one setting per node per pull and per `Update`, the last one winning, through a triple buffer the node reads whole at the start of its process call, so the mixing thread never takes a half-written coefficient set (a torn biquad can go unstable, and its state would stay non-finite). Volumes and send levels stay single atomics, set at once. Ramps count the node's processed frames: exact in Simulation and Host time, within a device period while a device reads.

**D. The reverb node** (`AudioReverbNode`, over verblib): `verblib_initialize(48000, 2)` once (Freeverb's tunings, scaled by verblib); verblib's dry at 0 and its wet at unity, the node applying the setting's `Wet` to its output itself, ramped, so wet 0 is exact silence; room size, damping and width through verblib's setters inside the process call, per 32-frame block of a ramp. It keeps processing its input at wet 0, so its tail never holds stale sound. Its ~0.4 MB lives on the heap in the engine's state.

**E. Engine API** (`Audio/AudioTypes.h`, `Audio/AudioEngine.h`; reviewed, appended; main thread):
- `AudioFilterSettings {float LowPass = 0; float HighPass = 0;}` (Hz, 0 off); `AudioReverbSettings {float RoomSize = 0.5f; float Damping = 0.5f; float Width = 1.0f; float Wet = 0.0f;}` (each 0 to 1); `AudioMix {std::array<float, AudioGroupCount> Volumes; std::array<AudioFilterSettings, AudioGroupCount> Filters; std::array<float, AudioGroupCount> Sends;}` with `MakeDefaultAudioMix()`; `AudioEffectRampFrames` 2,400 (50 ms); `MaxAudioReverbSend` 4.
- `AudioVoiceSettings` gains `Filter` and `ReverbSend` (multiplier of its group's send, 0 to `MaxAudioReverbSend`, default 1); `AudioVoiceDescription` gains `StartFrame` (the clip's own frames: seek before `ma_sound_start`, so no frame plays from 0; InvalidArgument at or past a known length, and on a chained voice unless 0); `AudioVoiceInfo` gains `StartFrame`; `AudioEngineStats` gains `EffectResets`.
- `SetGroupFilter(AudioGroup, const AudioFilterSettings&, uint64_t rampFrames)`, `GetGroupFilter` (the target); `SetGroupSend(AudioGroup, float)` (0 to 1), `GetGroupSend`; `SetReverb(const AudioReverbSettings&, uint64_t rampFrames)`, `GetReverb` (the target); `GetMix()`, `SetMix(const AudioMix&)` (at once; clears every group filter's and the reverb's state, so each session's captures start from one state). Errors: InvalidArgument for a value out of range or not finite, an unknown group, a ramp over `MaxFadeFrames`.

**F. Components** (`Scene/Components/AudioSourceEffectsComponent.h`, `AudioReverbZoneComponent.h`, new; registered after `AudioListener` in `AudioRegistration.cpp`, after `:70-74`; version 1, category Audio, default flags):
- **`AudioSourceEffects`**, requires `AudioSource` (`.Requires<AudioSourceComponent>()`):
  - `LowPass` (Float, Hz, 0, 0 to 20,000) and `HighPass` (Float, Hz, 0, 0 to 20,000): 0 off; a type rule refuses a value between 0 and 10 Hz;
  - `ReverbSend` (Float, 1, 0 to 4): a multiplier of the group's send;
  - `StartOffset` (Float, s, 0, 0 to 3,600): where the voice starts, in the clip's seconds;
  - `RandomStartOffset` (Bool, false): the start frame is `Hash64(entity UUID, clip handle)` modulo the clip's `FrameCount` (`Core/Hash.h:51-53`), over `StartOffset`.
  A component of its own rather than `AudioSource` fields: a field written with its default would change the canonical form and the hash of every scene with an `AudioSource` (ADR 0042's rule, the research `:129`).
- **`AudioReverbZone`**, requires `Transform`:
  - `Shape` (`AudioZoneShape` {Box, Sphere}, Box); `HalfExtents` (Vec3, m, (5, 3, 5), min 0.01 each); `Radius` (Float, m, 5, min 0.01);
  - `BlendDistance` (Float, m, 2, min 0): the fade inside the shape's edge;
  - `Preset` (`AudioReverbPreset` {Custom, OpenAir, Cave, Hall, Room, Underwater}, Cave);
  - `RoomSize`, `Damping`, `Width`, `Wet` (Float, 0 to 1; 0.5, 0.5, 1, 0.3): used with `Custom` only;
  - `Priority` (Int32, 0, -1,000 to 1,000).
  The presets' values are engine constants (`Scene/AudioReverbZones.h`), starting at OpenAir {0.2, 0.8, 1, 0.05}, Room {0.4, 0.5, 1, 0.2}, Hall {0.8, 0.3, 1, 0.3}, Cave {0.9, 0.2, 1, 0.45}, Underwater {0.5, 0.9, 0.5, 0.35}; W56.2 tunes them by ear and records them.

**G. The `AudioSystem`** (`Scene/AudioSystem.{h,cpp}`, reviewed; `Scene/AudioReverbZones.{h,cpp}`, new, pure):
- **The listener's reverb**, in `Update` before the frame's pulls (`PlaySession.cpp:1715-1720`): over the effectively enabled zones in canonical order (`Scene::CollectCanonical`, counted in `EntitiesVisited`, M43's rule), each zone's weight at the listener's heard position (the pose the listener rule already uses, `AudioSystem.cpp:309`): 1 at least `BlendDistance` inside the shape, falling linearly to 0 at its surface, 0 outside; a box in the zone's world frame with `HalfExtents` scaled by its axes' scales, a sphere's `Radius` by its largest; arithmetic and `sqrt` only (Scene is on the simulation path). Zones blend by `Priority` (highest first), then canonical order: each takes `weight × remaining` of the share still unclaimed, so a zone at weight 1 wins outright and lower ones fill the rest. `Wet` is the sum of shares times wets; `RoomSize`, `Damping` and `Width` the share-weighted mean; with no share the wet goes to 0 and the other three hold their last values. `SetReverb` with `AudioEffectRampFrames`. Presentation only: no script reads it (it follows the frame's interpolation alpha), only test runs and `audio.stats`.
- **Effects and offsets.** `MakeVoiceSettings` takes the source's `AudioSourceEffects` (filter, send), applied at every `Update` like the other fields. Every start (`Start`, a pending `PlayOnStart`, `Play`, a changed `Clip`) computes the start frame from the clip's data: an explicit offset, else `RandomStartOffset`, else `StartOffset` × the clip's rate, rounded; modulo the length for a looping source; a once-played source whose frame is at or past its end starts no voice, without an error.
- **Members** (appended): `PlayAt(Entity, double offsetSeconds)` beside `Play` (whose member pointer `Bindings/Components.cpp:563` keeps); `SetGroupFilter(AudioGroup, AudioFilterSettings, double seconds)`, `GetGroupFilter`, `SetGroupSend`, `GetGroupSend`; `GetReverb() -> const AudioReverbBlend&` (`{AudioReverbSettings Settings; std::vector<AudioZoneWeight> Zones}`, the last `Update`'s); `GetSourceVoice(ConstEntity) -> AudioVoiceHandle`.
- **The mix** is the session's (M28): `InitializeMix` records the engine's whole `AudioMix` and sets the default one; `TakeMix` and `AdoptMix` carry `AudioMix` (`PlaySession.cpp:1251`, `:1287-1291` take the type); destroying the system restores it and sets the reverb dry. The editor's baseline (`EditorPlayController.cpp:68-84`) reads and restores `GetMix`/`SetMix`.
- **The world pause** holds `Ambience` through today's rule (`AudioSystem.cpp:207`, unchanged); its four descriptions and `AudioSystem.h:137-144` say "the Sfx and Ambience groups'", identically in `Time.cpp:131` and `PlayMethods.cpp:511` and `:588` (the registry merges identical enums).
- **Islands (M50).** An island's zones and `AudioSourceEffects` are ordinary entities of the session's scene: kept by placement (not a setting, `SubScenes.cpp:148-158` unchanged), joining the blend at the `Update` after the activation and leaving it at the unload's destroy flush; an island source's `RandomStartOffset` follows its derived id, so two anchors placing one island start their copies at different phases, the same in every session.

**H. Scripts** (`Bindings/Audio.cpp` `RegisterAudio`, `Bindings/Test.cpp`, `Bindings/Components.cpp`; no `RegisterBindings.cpp` change):
- `Audio.SetGroupFilter(group: AudioGroup, filter: AudioFilterOptions)` (`{LowPass: number?, HighPass: number?, Seconds: number?}`; nil is off, `Seconds` 0 to 60, default 0; unknown keys raise as `MusicOptions`' do); `Audio.GetGroupFilter(group) -> AudioFilter` (`{LowPass: number, HighPass: number}`, the request, never the ramp's progress, so it reads the same in every run); `Audio.SetGroupSend(group, level)` (0 to 1); `Audio.GetGroupSend(group) -> number`. Appended after `GetGroupVolume`; validated, then `PrepareHostMutation`; in a session without an engine checked and ignored, the getters reading the default mix (ADR 0057 decision 6).
- `AudioSource:Play(offset: number?)`: seconds, finite, 0 to 3,600, over the source's own offsets.
- `Test.GetAudioSource(entity: Entity) -> TestAudioSource?` (`{Voice: string, CursorFrames: number, LengthFrames: number, StartFrame: number, LowPass: number, HighPass: number, Send: number}`, the source's voice now, nil without one) and `Test.GetReverb() -> TestReverb?` (`{RoomSize, Damping, Width, Wet}`, the last `AudioUpdate`'s blend; nil without an `AudioSystem`), after `Test.GetMusic` (`Test.cpp:772`): test suites only, deterministic because test runs own audio time.
- The generated proxies `AudioSourceEffects` and `AudioReverbZone` with their `Entity.<Name>` shortcuts; the `AudioGroup` alias gains `"Ambience"` (`Engine.d.luau:27`). Graph nodes follow the registry (M39).

**I. Automation and stats.** No method (129 methods, 87 MCP tools stay). `audio.stats` (`AudioMethods.{h,cpp}`, M12's frozen wire format, appended): `AudioGroupVolume` gains `lowPass`, `highPass`, `send` (four groups); `AudioVoiceSummary` gains `lowPass`, `highPass`, `send`, `startFrame`; `AudioStatsResult` gains `effectResets` and `reverb`, the registry struct `AudioReverbSummary {roomSize, damping, width, wet, zones: [AudioReverbZoneWeight {entity, weight}]}` (the engine's target; zones from `PlaySession::GetAudioSystem`, `PlaySession.h:613`, empty outside play). Agents set filters through `script.eval` in the play context and zones through `entity.*`. No `stats.get`, `RenderStats`, readout or Stats panel change.

**J. The editor.** The generic inspector. With the editor's overlays (`RenderViewFlags::EditorOverlays`), each `AudioReverbZone` is outlined in the scene view at its rendered pose (`AddBox` or `AddSphere`), after M47's Water outline in `RenderAnnotations.cpp:152-159`; no new flag, snapshot member or golden. The options' ambience slider is the game's UI over `Audio.SetGroupVolume("Ambience", v)`.

**K. Validation.** No code: the registry's ranges, the two type rules (`LowPass`/`HighPass` below 10 Hz; none else) and `.Requires` cover every authored value. `AUDIO_NO_LISTENER` stays about spatial sources.

**L. Perf** (`Scripts/Perf.py`, `Scripts/Lib/perf.py`, warning-only), a capture part `audio` appended after `foliage` (`Perf.py:191`), the first of phase 10's parts, over the setup's Perf.py; CPU only, so ADR 0073's GPU-state rule does not apply: its metrics go through the setup's `cpu_metric` (`look_metric`'s new name; the builder re-reads the setup's `Scripts/Perf.py` and `Scripts/Lib/perf.py` on the fork base, UNVERIFIED until `p10s-perf` lands). A generated `Assets/Perf/Audio64.scene` (64 looping spatial sources on a 48 kHz `.sfx` clip, a listener inside a `Cave` zone) in a lockstep `--renderer none` editor; a new profiler zone `AudioEngine::Pull` (compiled out in Dist):
- `audio/Voices64/pullMs`, no budget: the zone's median per tick without an `AudioSourceEffects`, a zone or a group filter (the baseline, M43's twin precedent; the default mix sends Sfx and Ambience at 1 and the always-on reverb processes those sends at wet 0, decision 3D, so the baseline includes them);
- `audio/Effects64/pullCostMs`, budget 0.5 ms (about 3 % of a 15.6 ms tick; UNVERIFIED until W56.3 measures it): every voice filtered with a send, every group filtered, the reverb at its Cave wet; each pull less the median of the baseline's pulls, in `fog/Fog/gpuCostMs`'s cost form: what the per-voice filters, the group filters and the Cave's wet add over the always-on reverb at wet 0, whose own cost is in `audio/Voices64/pullMs` (the baseline sends Sfx and Ambience at 1 by the default mix, and the reverb processes at wet 0, decision 3D: the lead keeps it so, the cost every game pays) (amended in W56.3 by the lead's decision, ledger amendment `7c85f282`: the pull of 64 voices alone measured 0.548 ms, above a 0.5 ms budget on the whole pull; the W56.3 record).

**M. FeatureTest and Python** (IdSeed 5301 in M56's block 5300-5399, phase 10's ledger's blocks by milestone number; the scaffold listed after M55's, second in the train order; every gate in each mode the feature supports):
- **`AudioEffects.jsonl`** (5301) makes `AudioEffects.scene`: a primary listener on `Walker.luau` (a fixed loop in the fixed step from a beach across a `Cave` box zone's blend into it and back); one zone of each preset and shape (gate 1b), the `Custom` one with every field non-default (gate 1); three `Surf` loops in `Ambience` with `RandomStartOffset` (gate 1b's `Ambience`); a `Drip` with every `AudioSourceEffects` field non-default; a `Radio` with `ReverbSend` 0; a 5 kHz-rich `.sfx` tone; and a Distance `SubScene` anchor `Grotto` (Source the walker) naming `AudioEffects/Grotto.scene` (an island with a `Cave` zone and a looping drip with `RandomStartOffset`), so the soak loads and unloads it each loop.
- **Its suite** `Assets/Tests/AudioEffects/AudioEffects.test.luau` (Editor, Release, Dist): `SetGroupFilter`, `GetGroupFilter`, `SetGroupSend`, `GetGroupSend` (gate 2); `Play(offset)` read back through `Test.GetAudioSource`'s `StartFrame` and cursor; the three surf copies at distinct start frames; the walk into the cave with `Test.GetReverb`'s `Wet` at the blend's midpoint and at the Cave preset's inside; `Test.CaptureAudio`'s RMS drop under a `Sfx` low-pass; `PauseWorld("Finish")` with an `Ambience` low-pass (the loops' cursors advance), `PauseWorld("Pause")` holding them; `SetGroupVolume("Ambience")`; the `Grotto`'s zone joining the blend after its activation and leaving at its unload, its drip at its derived id's frame.
- **No replay:** audio is unhashed; every committed replay still verifies, which guards that nothing reached the hash.
- **`Tests/Automation/test_audio.py`:** `test_audio_stats_reports_effects_the_reverb_and_ambience`: in lockstep play a group filter and send through `script.eval`, a zone and an `AudioSourceEffects` through `entity.update`, then `audio.stats`: `Ambience` among four groups, the groups' and the voice's effects, `startFrame`, the `reverb` block with the zone's weight.
- Gates: 1 (the two components), 1b (`AudioGroup::Ambience`, `AudioZoneShape`'s two, `AudioReverbPreset`'s six), 2 (the four `Audio` functions, `Test.GetAudioSource`, `Test.GetReverb`, the two shortcuts), 4 (every proxy field), 7 (descriptions). Gates 3, 5, 6, 8 and 9: nothing new.

**N. Documents.**
- **Architecture:** §5.3 (the two rows, `AudioGroup`'s value, `Docs/Architecture.md:559-560`); §10.1 (the graph, the nodes, the hand-off, the reverb, start frames, the mix; `:1561`'s group list); §10.2 (zones, the listener's reverb, effects, offsets, the mix, the world pause's groups, islands); §10.4 (the tests); §11.5 (`:1710` `AudioSource:Play(offset?)`, `:1727` the `Audio` functions, `Test`); §13.5 (`audio.stats`' fields); §15.5 (`AudioEffects.scene` beside `:2289`); §18 (M56's row).
- **The Roadmap's M56 section;** `Docs/Backlog.md` (decision 1; §1's M56 row (`:56`) takes its landed note; §2 `:117` and `:118` narrowed).
- **`Vendor/miniaudio/VENDOR.md`** (decision 5).
- **Skills:** luau-gameplay a new `audio.md` page (filters, sends, zones, offsets, the pause and underwater recipes) with one index line, one short line (`SKILL.md` has about 0.9 KB of room under `docs.get`'s 49,152-byte offload, `DefaultOffloadThresholdBytes`, `Automation/Protocol/ResultOffload.h:35`, as "DocExamples: every skill document has the docs.get frontmatter and fits inline" measures the escaped JSON; M56's line is the first of the phase's two additions, and M57, the later lander, extends its own line in place after it and runs the case at its merge) and `world-pause.md` (the muffle); game-building `game-services.md` (the ambience slider) and `effects.md` (zones); game-debugging `SKILL.md` (`audio.stats`' reverb, `effectResets`).
- **Header comments** of `AudioTypes.h`, `AudioEngine.h` ("Effects"), `AudioSystem.h` ("Reverb", "Mixer"); the generated references.

### 4. The research's questions, decided

1. **The pause menu muffles** (question 1): `PauseWorld("Finish")` plus `Audio.SetGroupFilter`, no new pause choice (ADR 0060 decision 9).
2. **One listener-driven reverb with zones and a per-source send** (question 2), as recommended. **Departure in the graph:** the research put the send on a splitter after each group's filter and made a voice's node lazily. A per-source send scales the voice's own share, which a group's shared tap cannot, and wiring a node into a playing voice stalls the main thread on miniaudio's spinlocks (`miniaudio.h:2417-2450`); so every voice is born with its node, whose send output feeds its group's send bus.
3. **No gameplay-readable position** (question 3): offsets are written; positions are read by `Test.GetAudioSource` and `audio.stats` only.
4. **A fixed `Ambience` group** (question 4).
5. **verblib behind a first-party node** (question 5), vendored inside `Vendor/miniaudio` (decision 5).
6. **Smaller departures,** each with its reason: Q is fixed at 1/√2 (no `Resonance`: fewer settings to hand off, and the brief asks for none); a chained voice refuses a non-zero start frame (only the session's music chains, and it takes no offset); the zone blend ramps over a fixed 2,400 frames rather than a frame's (a frame-grouping-free ramp); `Test.GetAudioSource` reports frames, as `Test.GetMusic` does; the fields are `LowPass` and `HighPass` with the unit in their metadata (the house naming); the perf metrics are named by part, scene and unit, with a baseline twin.
7. **No validation code** (the research's optional `AUDIO_REVERB_ZONE_EMPTY` is the `min 0.01` ranges).

### 5. Approvals

verblib, approved (ADR 0060 decision 5; `Docs/Decisions/0001-approvals.md:35`: "beside miniaudio, ... at the commit `Vendor/miniaudio/VENDOR.md` pins"). W56.1's duties, as M23's libopus backend was kept (`VENDOR.md` "Ogg Opus (M23)"):
- **Pin and checksum:** `extras/nodes/ma_reverb_node/verblib.h` from `https://raw.githubusercontent.com/mackron/miniaudio/9634bedb5b5a2ca38c1ee7108a9358a4e233f14d/extras/nodes/ma_reverb_node/`, byte-identical at its upstream path, its SHA-256 and size in `VENDOR.md`'s kept list; `:29`'s removed list names the rest of `extras/nodes/`.
- **Licence:** MIT-0 or the Unlicense, as the header states and miniaudio's own (`LICENSE`); the Notices row (`Unlicense OR MIT-0`, `VENDOR.md:170-182`) covers it, no notice text being required; `VENDOR.md` says so.
- **Build:** a local addition `verblib_implementation.c` (`#define VERBLIB_IMPLEMENTATION` + the header, as `miniaudio_vorbis.c` is) in `Vendor/miniaudio/premake5.lua`'s `files`; `Audio/Private` includes the header through miniaudio's external include directory (`Dependencies.lua:61`, `:319`; Audio's `ThirdParty.Private` `miniaudio`, `Scripts/ModuleRules.json:256-260`), its struct never in a public header. No define is set: `verblib_max_sample_rate_multiplier` sizes the struct's arrays, so it keeps its default everywhere (if the header lets a define override it, the miniaudio family in `Scripts/CheckBuildConfig.py:131` names it; UNVERIFIED until W56.1 reads the header). A warning upstream's file raises is handled as `miniaudio_vorbis.c`'s C4244 was, recorded, never by editing the file. `CheckBuildConfig.py` runs after the change.
- **Fallback:** a first-party Freeverb in `Audio/Private` (eight combs and four allpasses per channel, Jezar's tunings scaled by 48,000 / 44,100), about the same work, only if verblib fails W56.1's cases.

### 6. Determinism, platforms and goldens

- **No committed hash moves** (ADR 0060 decision 6's row): the two components are new and in no scene; `Ambience` is an appended enum value written by name; audio is never hashed (ADR 0057 decision 8); random offsets draw from no `Random`. `Scaffold.py --check` and the determinism and games suites confirm it.
- **No `project.upgrade`,** no format change: the entity document, the replay and every asset format stay as they are; the demos and FeatureTest's existing scenes are byte-identical.
- **Captures.** Captured PCM of a fixed scene stays bit-identical across runs (§10.4), effects included (`SetMix` resets the state each session), and a scene without effects mixes bit-identically to today.
- **Platforms.** Windows only is verified (ADR 0028 decision 10); no platform capability; verblib and the nodes are portable C and C++.
- **Goldens.** None added; the 66 on `nvidia-62x` stay byte-identical (no golden scene holds a zone; the outline needs `EditorOverlays`), the six editor-UI images included.
- **Fuzz.** No new target (54 stay): "SceneSerializer: 10,000 seeded mutations of a scene file never crash" (`Tests/Source/Engine/Scene/SceneSerializerTests.cpp:376`) through its seed `Tests/Data/Scenes/AllComponents.scene`, which gains the two components, and "Bindings: 10,000 seeded play-session calls reject invalid inputs before physics" (`Tests/Source/Engine/Session/ScriptBindingFuzzTests.cpp:317`), which gains the new calls.

### 7. Process

As ADR 0060 decision 7:
- **One builder,** its own worktree, the waves in order, one independent review per wave with every confirmed finding fixed, nits included.
- **Frozen headers.** `AudioTypes.h`, `AudioEngine.h`, `AudioSystem.h` and `AudioMethods.h` (ADR 0015) change only as decision 3 names, as reviewed changes.
- **GPU discipline.** W56.1 and W56.2 are CPU only (device-less and Null-backend engines); W56.3 runs the feature, automation and perf runs through `Test.py` and `Perf.py` under the machine locks.
- **Checkpoint commits** run their targeted checks; the feature suite is red from W56.1 (gate 1b's `Ambience`) to W56.3's scaffold, as M50's was.
- **The landing.** Phase 10's one batch, in the train order the ledger fixes (M55, M56, M57, M58, M54), M56 second, with one merge review; the gate is phase 10's `CI.py --require-clang-cl`. M56 needs no adaptation at its merge beyond the shared lists' appends after M55's. It runs `CheckBuildConfig.py` after verblib's translation unit, the audio unit cases (`AudioEngine:*`, `AudioTypes:*`, `AudioReverbZones:*`, `AudioSystem:*`, `AudioBindings:*`, `AudioMethods:*`, `TestBindings:*`, `EditorPlayController:*`, `RenderAnnotations:*`, the PlaySession mix case), the fuzz cases, `test_audio.py`, `Scaffold.py` and `--check`, and the feature suite filtered to `AudioEffects` in the editor. M57 rebases its `ConsumeRequests` hunk over M56's at its merge. The last lander's duties (`EngineVersionString` 0.11.0, FeatureTest's regeneration, the demos' recorded upgrade) are M54's. The hardening runs once, at the program's end.

### 8. Reservation needs

Today's values at `8338a426`; "M56" what it adds, counted on its branch. ADR 0060's "Phase 10 reservation ledger" is the rule: it gives the merged totals and places M56's entries second in the train order, after M55's and before M57's, M58's and M54's.

| Allocation | Today | M56 |
|---|---|---|
| ADR | 0073 the last on main | 0076 |
| Components and categories | 80 in 20 (`Tests/Source/Engine/Scene/Components/BuiltinComponentsTests.cpp:54`, `:909-911`); Audio holds `AudioSource`, `AudioListener` (`Scene/Components/BuiltinComponents.h:112-113`) | `AudioSourceEffects`, `AudioReverbZone` after `AudioListener` (mid-list), 82 on its branch, **85 after phase 10**; no category; enums `AudioZoneShape`, `AudioReverbPreset`; `AudioGroup::Ambience` appended (`AudioGroupCount` 4); `COMPONENT_ORDER` gains both after `"AudioListener"` (`Tests/Data/Generate/MakeValidationFixtures.py:91`); `COMPONENT_VERSIONS` unchanged |
| Validation codes | 93, `RENDER_LAYER_UNKNOWN` last (`Editor/Source/EditorCore/Project/ProjectValidator.cpp:280`) | none (97 after phase 10) |
| Settings sections | 13, `RenderLayers` last (`Project/ProjectSettings.h:315`) | none |
| Script namespaces, proxies | 22 namespaces (`Engine.d.luau:688-2806`); `Audio` 6 functions (`:2386-2400`); `Test` 30 (`TestTests.cpp:900`); 30 callbacks; `RegisterSubScenes` last (`RegisterBindings.cpp:69`) | no namespace; `Audio` +4 (**10**), `Test` +2 after `GetMusic` (**32**); `AudioSource:Play`'s optional `offset`; aliases +4 (`AudioFilterOptions`, `AudioFilter`, `TestAudioSource`, `TestReverb`), the phase's only aliases; `AudioGroup` gains `"Ambience"`; proxies +2 with their shortcuts; callbacks 30 |
| `IScriptHost`, `IScriptTestHost` | end with `RequestSubScene` (`ScriptHost.h:265`), `OnDebugBreak` (`ScriptTestHost.h:114`) | none (the world pause's comment at `ScriptHost.h:40` reworded, text only) |
| `ScriptPerformanceStats` | 39, `DroppedTextureViews` last (`ScriptPerformanceStats.h:85`) | none |
| Automation methods, MCP tools | 129 (`Docs/Reference/Methods.json`; `Docs/Architecture.md:1998`), 87 (`Tools/MCP/catalog.json`) | unchanged (129 and 87 after phase 10); `audio.stats` appended (decision 3I); the world pause's descriptions (`PlayMethods.cpp:511`, `:588`) |
| `stats.get`, `RenderStats`, Stats panel, pass rows | 23 and 51 fields; 52 rows | none |
| Stages, passes, pipelines, programs | 39 declarations, 52 rows, 91 pipelines (`SceneRendererTests.cpp:477`), 36 programs | none |
| `ViewConstants`, `DrawConstants`, draw flags | 512 (`Resources/Shaders/Shared/ViewConstants.h:82`), 16 (`DrawConstants.h:96`), 1 to 32 (`:34-39`) | unchanged |
| Snapshot, `PlaySessionPhase`, state-hash blocks, formats, `AssetType` | as phase 9 left them | none (audio is unhashed) |
| Goldens | 66 (`Tests/Golden/nvidia-62x/`) | none (70 after phase 10) |
| Perf metrics | 16 budgets (`Scripts/Lib/perf.py:65-69`), 24 metrics; 9 parts, `foliage` last (`Scripts/Perf.py:191`) | +2 (`audio/Voices64/pullMs`, `audio/Effects64/pullCostMs` 0.5): 17 budgets, 26 metrics, part `audio` (10 parts) on its branch; **21, 31 and 12 after phase 10**, M56's budget the first of phase 10's in `BUDGETS` and `audio` the first of its parts |
| Fuzz targets | 54 (`Tests/Data/Fuzz/Targets.json`) | none; two seeds extended |
| FeatureTest | 128 scaffolds, highest IdSeed 5001 (`FontsFromText.jsonl`), none at 5100 or above; 131 suites; 35 replays; 125 scenes | `AudioEffects.jsonl` 5301 (M56's block 5300-5399, the ledger's), listed after M55's; +1 suite, +2 scenes (`AudioEffects`, `AudioEffects/Grotto`), no replay; after phase 10 141 scaffolds, 140 suites, 39 replays, 135 scenes |
| Vendored libraries | 27 directories; 26 `ThirdParty` entries; 23 `Tests/Data/BuildConfig/` fixtures | none: verblib's header and its translation unit join `Vendor/miniaudio` (27, 26 and 23 after phase 10) |

**Contended files and M56's regions** (line numbers at `8338a426`; the ledger's "Contended files" is the rule):
- **M56's for phase 10:** `Session/PlaySession.{h,cpp}`, as the first of its two phase 10 landers (ADR 0060 decision 8's fifth hottest file, with M57): the transition's mix hand-over only (`.cpp:1251`, `:1287-1291`) and the `AudioMix` type; no phase, specification or host member. M57's regions (the two `AnimationSystem::Create` calls, `:1998` and `:1204` moved after `:1214`, and the header's comments) follow, M57 rebasing its `ConsumeRequests` hunk over M56's at its merge.
- **M56 alone, expected:** `Audio/AudioTypes.h`, `Audio/AudioEngine.{h,cpp}`, `Audio/Private/AudioEffectNodes.{h,cpp}` (new); `Scene/AudioSystem.{h,cpp}`, `Scene/AudioReverbZones.{h,cpp}` and the two component headers (new); `Scene/Registration/AudioRegistration.cpp`; `Automation/Methods/AudioMethods.{h,cpp}`; `Scripting/Bindings/Audio.cpp`; `Scripting/Bindings/Test.cpp` (two functions after `GetMusic`, `:772`); `EditorCore/Play/EditorPlayController.cpp` (the mixer baseline's type and helpers, `:68-84`, `:191`); `Scene/RenderAnnotations.cpp` (the zone outline after M47's Water outline, `:152-159`); `Vendor/miniaudio/{premake5.lua, VENDOR.md}`, the kept header and the local translation unit (the vendor project, the one shared build file phase 10 changes); `Scripts/CheckBuildConfig.py:131` only if decision 5's define check applies; the world pause's descriptions, text only: `Scripting/ScriptHost.h:40`, `Scripting/Bindings/Time.cpp:131`, `Automation/Methods/PlayMethods.cpp:511`, `:588`.
- **Shared, M56's region in each:** `Scripting/Bindings/Components.cpp`, by type: `AudioSource`'s `Play` (`:563`); M55's and M54's `CharacterController` methods are another type's region.
- **Shared, appended in train order:** `BuiltinComponents.{h,cpp}` and `BuiltinComponentsTests.cpp` (mid-list in Audio); `MakeValidationFixtures.py`'s `COMPONENT_ORDER`; `Tests/Data/Scenes/AllComponents.scene`, `ScriptBindingFuzzTests.cpp`, `ScriptProxyTests.cpp`; `TestTests.cpp`'s frozen availability list (`:900`, 32 names); `Scripts/Perf.py`, `Scripts/Lib/perf.py`, `test_perf.py` (over the setup's `p10s-perf`); FeatureTest's `Scaffolds.json` and `Suites.jsonl`; Architecture, the Roadmap, the Backlog, the skills (luau-gameplay `SKILL.md`'s index line before M57's extension).
- **Not touched:** `ProjectValidator.cpp`, `RegisterBindings.cpp`, `RegisterMethods.cpp`, the premake root files, `Dependencies.lua`, `ModuleRules.json`, `RenderSnapshot.h`, `SceneRenderer*.cpp`, `ShadowPass.*`, the shaders, `PhysicsSystem*.cpp`, `Scene/SubScenes.*`. One that must change is a ledger amendment on main.
- **The generated references** are regenerated, never merged.

## Acceptance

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
- "AudioSystem: the world pause holds the Sfx and Ambience groups" (M40's "AudioSystem: the world pause holds the Sfx group only", `AudioSystemTests.cpp:565`, amended and renamed as ADR 0057 decision 14 renamed M35's)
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
- Amended, never weakened: "TestBindings: every registered member has its frozen availability and mutation metadata" (the new members), "EditorPlayController: failed recording replacement preserves the original session and mixer" (filters and sends), the `BuiltinComponents` count (82) and name list.
- "SceneSerializer: 10,000 seeded mutations of a scene file never crash" and "Bindings: 10,000 seeded play-session calls reject invalid inputs before physics" with their new seeds; every golden byte-identical (66), the six editor-UI images included; every committed replay at its hash.
- `test_audio.py`'s new case; the `AudioEffects` suite in the editor, Release and Dist.
- Perf.py's `audio/Effects64/pullCostMs` within 0.5 ms at the gate's capture and `audio/Voices64/pullMs` recorded (warning-only).

**S09's "How the game will check it":**
- **A suite reads back the reverb and filter state a script set, and the source positions and offsets:** "AudioBindings: SetGroupFilter and SetGroupSend ...", "AudioBindings: Test.GetAudioSource and Test.GetReverb ...", and the `AudioEffects` suite in every mode.
- **An OBS recording of walking from the beach into a cave and of falling into the sea:** the owner's to hear. The engine's side: the blend ("AudioSystem: the listener's reverb follows the zones ..."), the filters ("AudioEngine: a 500 Hz low-pass ..."), the reverb ("AudioEngine: the reverb at wet 0 ..."), a live device's reads ("AudioEngine: a burst of effect settings while a Null-backend device reads ..."), and `AudioEffects.scene`'s walk into its cave.
- **The options' audio tab has an ambience slider:** `Audio.SetGroupVolume("Ambience", v)`: "AudioEngine: GetMix and SetMix carry every group's volume, filter and send, the Ambience group's included" and the suite's `SetGroupVolume("Ambience")`.

## Risks

- **The device-thread hand-off** (ADR 0060's risk). A torn filter setting can go unstable and stay non-finite. The mailbox, the reset on a non-finite block, the burst case on the Null backend and "two effect settings before a pull ..." cover it; +0.5 session at risk.
- **Bit identity of today's audio.** Every voice now passes a node and every group two chains; the digest committed from the base proves an effect-free mix unchanged.
- **Cost.** 64 voice nodes, eight group filters and the reverb in every pull; the baseline twin and the 0.5 ms budget measure it. verblib costs about 24 taps per stereo sample and 0.4 MB once.
- **Streamed offsets** under threaded decoding may start silent until the seek job runs; a §6 row if W56.1 sees it.
- **Islands.** A listener inside an island's zone when it unloads hears the blend step within one 50 ms ramp; zones and random offsets need no M50 change (decision 3G), proven by the two island cases.
- **Determinism.** The blend reads the rendered pose, so it never feeds a script; offsets are pure functions of data. No hash moves.
- **Phase 10 neighbours.** `PlaySession.cpp` (M57's region is elsewhere), `BuiltinComponents.h` (every lander), `RenderAnnotations.cpp`: M56's regions are a few lines each, appended at a later merge.
- **Hardening.** No fuzzed reader; the sharded ASan unit run gains about 40 cases; the soak sees the `Grotto`'s loads at the program's hardened gate.

## The W56.1 record

W56.1, the engine (Audio; CPU, device-less and Null-backend engines), on `milestone/m56` over main `de62c070` (engine
0.10.0, phase 9 and ADR 0073's setup landed).

- **The bit-identity digest first.** `Tests/Source/Engine/Audio/AudioEngineEffectsTests.cpp`'s fixed capture (four voices
  in Music, Sfx and Ui: a looping 44.1 kHz stereo stream fading in, a pitched spatial voice moved and re-set, a looping
  22,050 Hz PCM voice paused and resumed, a Ui voice stopped half-way; group, master and listener settings; tick-sized and
  odd pulls, 46,454 frames) was built and run on the base before any engine change: XXH64 `0x18ae6f35196215f7`, with no
  negative zero among its samples (log: `bin/Reviews/P10/scratch/M56-builder/base-digest-de62c070.log`). "AudioEngine:
  voices without effects mix exactly as before effects existed" pins it.
- **`Ambience`** (decision 3A) as decided: `AudioGroup::Ambience` = 3, `AudioGroupCount` 4, "Ambience", registered after
  `Ui` with decision 3A's description. Every per-group array takes four: `AudioEngine.cpp`'s, `AudioSystem.cpp`'s
  `AllAudioGroups` and `RecordedGroupVolumes` (W56.2 turns the latter into the `AudioMix`), `AudioMethods.cpp`'s list.
  Tests that list the groups take the fourth on purpose: "AudioTypes: the enums name themselves with their registry
  spelling", "AudioMethods: audio.stats reports the device, the groups and no voices in Edit mode" (four groups),
  "GraphNodeLibrary: a statement's output read where it may not have run is incomplete, and an enum literal must be one of
  its choices" (the registry's `AudioGroup` choices), "AudioBindings: one-shots and enum group mixing drive a
  device-free mixer" (`Ambience` in its Luau group loop: five voices, four spatial) and `test_audio.py`'s group list.
- **verblib** (decision 5), vendored as decided: `Vendor/miniaudio/extras/nodes/ma_reverb_node/verblib.h` byte-identical at
  its upstream path (SHA-256 `486ba61d414ab1bbb32060c05228a8563ad953e4b548e5b593e145cc126faf8a`, 27,704 bytes, git blob
  `459b102d...`, fetched from the pinned commit and checked against GitHub's blob id), the local
  `Vendor/miniaudio/verblib_implementation.c`, both in `premake5.lua`'s `files`; `VENDOR.md` gains the kept file, the
  removed list's `ma_reverb_node` sources, the local addition, a "Reverb (M56)" section (licence, configuration, use,
  warnings) and the update step. **The header lets a define size it:** `verblib_max_sample_rate_multiplier` is
  `#ifndef`-guarded and sizes the struct's arrays, so decision 5's conditional applies: `Scripts/CheckBuildConfig.py`'s
  miniaudio family names it and `VERBLIB_IMPLEMENTATION` (no define is set anywhere). `Scripts/Lint.py`'s
  `banned-abi-macro` pattern is not extended (the ledger keeps `Lint.py` unchanged in phase 10); a first-party
  `#define verblib_...` would need that rule, recorded here as the one gap. AGENTS.md's ABI list keeps `MA_NO_*` (the
  ledger: no new family).
- **The nodes** (`Audio/Private/AudioEffectNodes.{h,cpp}`), decisions 3B to 3D made exact:
  - `AudioEffectMailbox<T>`, a single-writer, single-reader triple buffer (one `std::atomic<uint8_t>` holding the middle
    slot's index and a fresh bit); `AudioFilterCommand {AudioFilterSettings Target; uint64_t RampFrames; uint32_t
    ResetGeneration}` and `AudioReverbCommand` alike. A reset is a generation, so a reset is never lost when a later
    request overwrites the slot before the node reads it; a node that sees a new generation clears its history and takes
    the target at once (a request made after a reset and before the same flush is taken at once too).
  - The main thread's side lives in each node object (`Request`, `Reset`, `Flush`; `Request` of the target the node
    already goes to does nothing), the mixing thread's (the mailbox's reader, the DSP state) beside it; `FlushEffects`
    flushes every node at each pull's start, after `FlushFaders`, and in `Update`.
  - `AudioFilterProcessor`: two `Section`s (low-pass first), transposed direct form II in double per channel, RBJ at
    Q = 1/√2 through `DetMath::SinCos`, the geometric ramp through `DetMath::Pow`, `AudioEffectBlockFrames` 32, each block
    at the cutoff its end reaches; a ramp to off ends with the section off (exact copy, history cleared) at the first block
    boundary after the ramp; denormal floor 1e-30 after every call; a non-finite output clears both histories, silences the
    call and counts.
  - `AudioVoiceNode` (1 in, 2 out, no flags), `AudioFilterNode` (1 in, 1 out), `AudioReverbNode` (1 in, 1 out,
    `MA_NODE_FLAG_CONTINUOUS_PROCESSING`), each an `AudioNodeHeader<T>` (standard layout: `ma_node_base`, then the owner)
    on the heap. The reverb: `verblib_initialize(48000, 2)`, dry 0, wet `1 / verblib_scalewet` (verblib's internal gain 1:
    the "unity" of decision 3D), its four settings ramped linearly per 32-frame block, room size, damping and width through
    verblib's setters when they change, the output scaled by `Wet` and exact zeros at a block whose wet is 0; a reset
    re-runs `verblib_initialize` (it clears every buffer).
  - **A voice's filter change ramps over `AudioEffectRampFrames`** (decision 3E names no ramp for it; a step would click).
- **The graph** as decision 3B. **The attachment order is part of bit identity:** miniaudio mixes an input bus's
  attachments newest first (the first one copied, the rest added), so `Initialize` attaches the reverb first and the
  groups' filters in the order Ambience, Music, Sfx, Ui: Master mixes Ui, Sfx and Music as before, then Ambience and the
  reverb. Every group now sends frames (its filter pads silence) and the reverb always does, so a negative zero reaching
  Master becomes positive; the base capture holds none. A group's ma_sound_group is created at the engine's endpoint and
  moved to its filter; a voice's sound is created with `ma_sound_init_ex` attached to its node (`pInitialAttachment`).
  A two-output node is processed once per period and read whole by both paths only while every period is at most a node's
  cache (480 frames): the engine's pulls are (480-frame chunks) and so are the device's reads below Master's own 480-frame
  processing.
- **Start frames** as decision 3E, seeked on the data source (`ma_data_source_seek_to_pcm_frame`) rather than with
  `ma_sound_seek_to_pcm_frame`, which runs on the mixing thread and sets the sound's clock to the frame (the clock a fade
  counts). Under deterministic decoding a streamed voice's seek job runs in `PlayVoice`, so the stream's first mixed frame
  is the start frame; under threaded decoding the job thread runs it (decision 1's §6 row stands, not measured in a
  windowed run). **"First mixed frame" made exact:** miniaudio's linear resampler (every voice resamples, at pitch 1 too)
  outputs its zero history first, so a voice started at frame 0 mixes frame n of its clip at output frame n + 1; a voice
  started at F mixes as that voice shifted by F, frame F at its output frame 1, bit for bit (the case compares both, decoded
  and streamed).
- **Observed, not M56's (fixed in W56.2):** miniaudio's sound node drops the last read of a once-played clip whose data
  source is not f32. In `ma_engine_node_process_pcm_frames__sound`'s conversion path, the read that returns `MA_AT_END`
  after earlier reads filled part of the processing cache marks the sound at its end, and the node breaks before mixing
  those frames; the f32 path never meets `MA_AT_END` with frames. In the engine only `AudioClipFormat::Pcm16` clips take
  that path (they were registered as `ma_format_s16`; decoded files and streams are f32), and they lost their last
  `length mod 512` frames (the cache is 512 frames on a device-less engine): a 480-frame click was silent. It is the base's
  behaviour; the W56.2 record has the fix.
- **API** as decision 3E: the three structs, `MakeDefaultAudioMix()` (constexpr), the constants and
  `AudioEffectRampFrames` in `AudioTypes.h`; `SetMix` checks the whole mix first; `SetGroupVolume` and `SetGroupSend` set
  the send bus's volume (volume × send). `audio.stats`' `groups` lists the fourth group (its description says so); its new
  fields are W56.2's.
- **Documents:** the engine's header comments (`AudioTypes.h`, `AudioEngine.h` "Effects") and the regenerated references
  (`AudioGroup`'s `Ambience` in the registry, the Luau alias and the method's description) land here; Architecture, the
  Roadmap, the Backlog and the skills follow in W56.3, as decision 2 places them. The feature suite's gate 1b is red
  (`AudioGroup::Ambience` uncovered) until W56.3's scaffold (decision 7).
- **Runs** (corrected by the review below): the Debug Tests and Editor builds; the miniaudio vendor project in Release and
  Dist (verblib compiles without warnings in all three); the Debug unit suite unfiltered (W56.1 touches Scene): 29 shards,
  27 passed (5,084 cases); shard 28 (309 cases) passed but for three child-process cases that hit their 60 s waits under
  the machine's build load and passed alone; shard 25 (443 cases) stopped at the ScriptApi coverage case's 120 s limit
  without a report, so 96 of its cases never ran. Shard 25's whole range was then run to completion on the commit's own
  tree (`b2a8ccc7`, its clean build stamp `b2a8ccc7fa4c`, `Tests.exe --first/--last` over the same listing, and its last
  case alone): every case passed, "AudioBindings: one-shots and enum group mixing drive a device-free mixer" (the case this
  commit amends) included (`bin/Reviews/P10/scratch/M56-builder/w1-shard25-rerun.log`). `CheckBuildConfig.py`,
  `Lint.py`, `Format.py --check`; `GenerateDocs.py --check` on the commit's tree from the worktree, its root named in the
  log (`gendocs-check-w1-worktree.log`; the run the commit's trailer cites checked main, see the review). `test_audio.py`
  (its group list) runs with W56.2's case.

### The review of W56.1 and its fixes

The lead's review (`bin/Reviews/P10/M56-W1-review.md`): changes requested, 0 blocker, 1 major, 5 minor, 4 nit; the six
departures accepted. Every finding is fixed in W56.2's commit:
1. **major, the gate's evidence:** shard 25's lost cases rerun on the commit's tree and the count corrected ("Runs"
   above).
2. **minor:** `GenerateDocs.py --check` rerun from the worktree on the commit's tree (it passed). The 03:04 build and check
   had run in `D:\Engine`: a backgrounded `cd ... && (...) &` took its `cd` with it, so the next line ran in the shell's
   own directory. Every later command runs its `cd` inside its own subshell.
3. **minor, test:** "AudioEngine: two effect settings before a pull leave exactly the last" now hands two commands to
   each node's mailbox before one take (an `Update` without a pull between the settings), and adds the reset path: a
   `SetMix` and a later request in the mailbox before one take equal a `SetMix` with the request, bit for bit.
4. **minor, test:** "AudioEngine: an effect node whose output holds a non-finite sample silences that call, resets and
   counts it" (a streamed float WAV with a NaN and an infinity; the group's filter, then the voice's).
5. **minor, the reverb at wet 0:** `AudioReverbNode::Process` checks verblib's own output before the wet scales it, so a
   non-finite input resets the reverb at a wet of 0 too. Regression case "AudioEngine: the reverb resets on a non-finite
   input at a wet of 0, so its tail is clean when the wet rises", which fails without the fix.
6. **minor, test:** "AudioEngine: a filter's cutoff moves over its ramp's frames" also changes a playing voice's filter and
   sees it fall over `AudioEffectRampFrames`.
7. **nits:** `GetOwner` converts from `void*` with `static_cast`; `PlayVoice`'s node creation is wrapped; the two
   `AudioEngine.h` paragraphs are refilled.
8. **nit:** the filter error reads "the low-pass cutoff of the audio group 'Sfx' must be ...".
9. **nit:** the observation's scope (non-f32 sources, the engine's Pcm16 clips, `length mod 512`) above and in W56.2's
   regression case.
10. **nit:** "W56.1 committed" ticked; the AudioBindings case named among the amended tests.

## The W56.2 record

W56.2, the scene, scripts and automation (CPU), over W56.1.

- **Components** as decision 3F: `AudioSourceEffects` {`LowPass` Float Hz 0 (0 to 20,000), `HighPass` Float Hz 0
  (0 to 20,000), `ReverbSend` Float 1 (0 to 4), `StartOffset` Float s 0 (0 to `MaxAudioStartOffsetSeconds` 3,600,
  `Scene/AudioSystem.h`), `RandomStartOffset` Bool false}, requires `AudioSource`, with the type rule refusing a cutoff
  between 0 and 10 Hz (`Validate`, and `Generate` turning one off); `AudioReverbZone` {`Shape` `AudioZoneShape` Box,
  `HalfExtents` Vec3 m (5, 3, 5) min 0.01, `Radius` m 5 min 0.01, `BlendDistance` m 2 min 0, `Preset` `AudioReverbPreset`
  Cave, `RoomSize` 0.5, `Damping` 0.5, `Width` 1, `Wet` 0.3 (each 0 to 1), `Priority` Int32 0 (-1,000 to 1,000)}, requires
  `Transform`; both version 1, category Audio, after `AudioListener` (82 components). The enums live in
  `AudioReverbZoneComponent.h`.
- **Presets** as decision 3F's starting values, not tuned by ear: the builder has no listening device (an agent hears no
  audio); the owner's OBS check (S09's second item) is where they are tuned, a value change being a constant edit in
  `Scene/AudioReverbZones.cpp` that moves no hash.
- **`Scene/AudioReverbZones`** as decision 3G: the weight in double, a box's depth the smallest distance to a face along the
  world matrix's normalized axes (shear ignored), a sphere's radius times the longest axis; `BlendAudioReverbZones` stable
  by Priority, the share `min(weight, 1) × remaining`; the blend lists the zones with a weight above 0 in blend order.
- **`AudioSystem`**: the reverb in `Update` right after the listener (Start: at once), from `HeardPosition` (the pose the
  listener rule sets, the origin when that pose is unusable); a source's effects through `MakeVoiceSettings`, clamped as
  the other fields are (a cutoff below 10 Hz to 10, above 20,000 to 20,000, a send to 0 to 4); `ComputeStartFrame` from the
  resolved clip's data (the placeholder's for a missing clip); a once-played source past its end records its settings and
  starts no voice; `PlayAt` validates the offset (finite, >= 0) and shares `Play`'s path (`State::PlaySource`).
  **Departure** (the lead accepted it on W56.1): `GetSourceVoice(ConstEntity)` returns the engine's
  `std::optional<AudioVoiceInfo>`, not a handle: the script host reaches no `AudioEngine` (decision 3 adds no
  `IScriptHost` member), and `Test.GetAudioSource` needs the voice's cursor, length, start frame and effects.
- **The mix**: `InitializeMix` records `GetMix()` and sets `MakeDefaultAudioMix()` (clearing the filters' and the reverb's
  state); destruction restores it and sets the reverb dry (`GetReverb()` with `Wet` 0, at once); `TakeMix`/`AdoptMix`
  carry `AudioMix` (`PlaySession.cpp`'s one line); the editor's baseline is `GetMix`/`SetMix`.
- **Scripts** as decision 3H; `Seconds` at most `MaxGroupFilterSeconds` 60 (`Bindings/Audio.cpp`); the getters without an
  engine read `MakeDefaultAudioMix()`; `AudioSource:Play(offset)` checks its offset (0 to 3,600, finite) before the
  audio system is reached, so an invalid offset is refused alike with or without audio.
- **`audio.stats`** as decision 3I; `startFrame` and `effectResets` saturate like the other counters (`uint32`).
- **The outline** as decision 3J, in the audio icons' green.
- **The short sound effects (the lead's question on W56.1's observation), fixed in the engine.** The silence is
  miniaudio's slow path: `ma_engine_node_process_pcm_frames__sound` converts a data source that is not f32 on the mixing
  thread in a loop that stops at the source's end, marks the sound at its end and returns before mixing what that fill
  read, and its next call stops the sound. Only once-played 16-bit clips take that path (decoded files and streams are
  f32, looping clips never reach an end), and they lost their last `n mod 512` frames, all of them below the sound's
  512-frame processing cache (`processingCacheCap`, the graph's processing size or 512): a 480-frame click played
  nothing. `RegisterClip` now registers a Pcm16 clip as f32, converted with miniaudio's own `ma_pcm_s16_to_f32` (exact:
  x / 32768), so the sound reads the fast path and every frame plays, the conversion the slow path made on every mix done
  once at registration (the payload keeps the shared bytes too, for an empty clip). Every frame that played before plays
  as before; the clips' end now plays. The chain rule M40 made (a sound effect's 16-bit PCM never chains with a decoded
  file) keeps comparing the clips' own sample formats (`AudioClipRecord::SourceFormat`), since both now play as f32.
  **The cost:** a Pcm16 clip's registration holds f32 samples, 4 bytes a sample instead of the s16 bytes' 2 (a second of
  48 kHz mono sound effect: 192 KB instead of 96 KB, besides the asset's own s16 bytes, which the payload shares), and its
  conversion runs once at registration instead of on every mix. The lead approved it as a recorded departure (the review
  of W56.1). The bit-identity digest does not move: its capture's looping 22,050 Hz Pcm16 voice is converted as miniaudio
  converted it ("AudioEngine: voices without effects mix exactly as before effects existed" passes at the fixed tree).
  Regression case: "AudioEngine: a once-played sound effect shorter than the mixer's processing cache plays every frame"
  (480 and 1,000 frames, bit for bit as the same samples decoded from a WAV file), which fails without the fix (run alone
  before it: the 480-frame click silent, the 1,000-frame one cut 488 frames short;
  `bin/Reviews/P10/scratch/M56-builder/unit-w2-pcm16-without-fix.log`). No Backlog row: no limit remains.
- **Tests:** `AudioReverbZonesTests.cpp` (new: the weights, the blend, the presets); `AudioSystemTests.cpp` (the reverb
  at the rendered pose, the source effects, StartOffset, RandomStartOffset, PlayAt, the update's visits, the mix restored
  and handed over); `SubScenesTests.cpp` (an island's zones join and leave the blend; its RandomStartOffset sources start
  at their derived ids' phases, one per anchor); `AudioRegistrationTests.cpp` (the registrations, the cutoff type rule
  with its repair); `AudioTests.cpp` (four `AudioBindings` cases: the mix calls and their refusals, `Play(offset)`,
  `Test.GetAudioSource` and `Test.GetReverb`); `AudioMethodsTests.cpp` (audio.stats' new fields);
  `RenderAnnotationsTests.cpp` (the outline); `PlaySessionWorldPauseTests.cpp` (the mix through `Scene.Load` and back at
  the end); `AudioEngineEffectsTests.cpp` (the sound-effect regression case and the review's three cases). Amended: the
  world pause case ("... holds the Sfx and Ambience groups"), the mix hand-over and `EditorPlayController` mixer cases
  (`AudioMix`), `BuiltinComponentsTests` (82 components, their names and defaults), the frozen `Test` list (32), the
  fuzz seeds (`Tests/Data/Scenes/AllComponents.scene`, `MakeValidationFixtures.py`'s order, the binding fuzz's radio
  entity and families). `test_audio.py`'s audio.stats case lands with W56.3's scaffold, as decision 7 places it.
- **The builder's review** (`commit-review`, one pass over the W56.2 diff): 5 findings, all fixed. Minor, tests: the
  `AudioSourceEffects` type rule and the two registrations had no direct case (the two `AudioRegistration` cases). Minor,
  correctness: an offset above `MaxAudioStartOffsetSeconds` (`PlayAt` from C++, or a `StartOffset` a runtime system
  wrote) reached an out-of-range conversion from double to integer; `PlayAt` now refuses it and a component's offset is
  clamped to it (the StartOffset and PlayAt cases cover both). Nits: the destructor's comment on the dry reverb;
  `State::PlaySource` without its `state` alias. Style: three unused lambda captures in `AudioSystemTests.cpp` (Lint's
  clang-tidy).
- **Observed:** the feature suite's gates stay red for the new registry entries (`AudioSourceEffects`, `AudioReverbZone`,
  their enums, the new script functions and the audio.stats fields) until W56.3's scaffold, as decision 7 plans.
- **Runs:** the full Debug build (29 projects, 0 warnings) after the last code edit; the W56.2 filter in Debug
  (`*Audio*`, `BuiltinComponents*`, `SceneSerializer*`, the binding fuzz, `TestBindings*`, `ScriptProxy*`, `ScriptApi*`,
  `RenderAnnotations*`, `SubScenes*`, `PlaySession*`, `EditorPlayController*`, `GraphNodeLibrary*`: 553 cases passed)
  before the review's fixes, and `AudioRegistration*`, `AudioSystem*`, `AudioBindings*` (61 passed) after them; the Debug
  unit suite unfiltered (W56.2 touches Scene) on the final tree: 34 shards, 5,860 cases, every shard but one passed, and
  shard 27 passed 660 of its 661: "CrashHandler: a stack overflow on a thread started before Install is reported on
  Windows" read the early thread's stack guarantee as 65,536 instead of 0 under the run's load and passed alone (a
  platform case M56 does not touch; reported to the lead); the two regression cases above run alone without their fixes
  (each 1 case, failing); `MakeValidationFixtures.py --check`; `GenerateDocs.py --config Debug` then `--check` from the
  worktree; `Lint.py` and `Format.py --check` on the whole tree last.

### The review of W56.2 and its fixes

The lead's review (`bin/Reviews/P10/M56-W2-review.md`): changes requested, 0 blocker, 0 major, 2 minor, 7 nit; the
departures accepted (the unlisted ones included). Every finding is fixed in W56.3's commit:
1. **minor, test:** "AudioSystem: the listener's reverb follows the zones at its rendered pose at every update" now gives
   the listener a previous pose and an interpolation alpha of 0.5 (heard 1 m inside the cave's face while its current
   pose is deep inside), then the cave its own previous pose (its drawn face 0.5 m from the listener, a weight of 0.25),
   so a blend at the current poses fails it.
2. **minor, documents:** Architecture §10.1's "Clips" (the bytes shared, a Pcm16 clip's f32 samples beside them) and
   "Chained voices" (the rule compares each clip's own sample format), and `AudioEngine.h`'s registration paragraph and
   `AudioClipSource::Bytes` say what the Pcm16 change made true.
3. **nit:** the includes of `AudioSystemTests.cpp`, `RenderAnnotationsTests.cpp` and `Bindings/Test.cpp` sorted.
4. **nit:** `IsHeld`'s comment and the world pause case's name the Sfx and Ambience groups.
5. **nit:** M56's fuzz families follow M50's comment and cases.
6. **nit:** `AudioEngine.h`'s "Voices" and "Chained voices" paragraphs refilled.
7. **nit:** the `Test.GetAudioSource` case's comment says what it checks (nil without a voice, and without audio).
8. **nit:** `effectResets` (and `AudioEngineStats::EffectResets`, `AudioStatsResult::EffectResets`) described as the
   number of resets; the references regenerated.
9. **nit:** "W56.2 committed" ticked.

The review's departure 2 (the presets untuned by ear) is recorded in `Docs/Backlog.md` §2's audio effects row for the
owner's listening check, beside S09's report at the landing.

## The W56.3 record

W56.3, coverage and documents, over W56.2.

- **FeatureTest** as decision 3M: `Scaffold/AudioEffects.jsonl` (IdSeed 5301, listed before `Suites.jsonl`, where M55's
  goes first at the landing) makes four sound effects (`Assets/Audio/AudioEffects/`: a 2 s noise `Surf`, a 0.5 s
  1.2 kHz `Drip` that dies away in 0.1 s, a 1 s 5 kHz sine `Chime`, a 1 s 300 Hz saw `Radio`), `Walker.luau` (on
  autopilot along X between -30 and 30 m at 4 m/s, a loop of 30 s), `AudioEffects/Grotto.scene` (the `Chamber`, a
  `Cave` box of half extents (12, 8, 8) around (-28, 0, 0), the `Seep`, a looping drip with `RandomStartOffset`, and,
  since the W56.3 review, a primary camera `View` that placement demotes) and
  `AudioEffects.scene`: the `Walker` (primary camera and listener), the `Cave` zone (a box of half extents 8 m at
  (30, 0, 0), a 4 m blend), five zones 60 m off the walk (`OpenAir`, `Hall`, `Room`, an `Underwater` sphere and the
  `Custom` sphere with every field set), three `Surf` loops in `Ambience` with `RandomStartOffset`, the `Drip` with
  every `AudioSourceEffects` field set, the `Radio` (`ReverbSend` 0), the non-spatial `Chime` in `Sfx`, and the
  Distance anchor `Grotto` (Center (-28, 0, 0), LoadDistance 6, UnloadDistance 8, ActivationDelayTicks 8; Source the
  walker), so the soak loads and unloads the island on every walk. The `AudioEffects` suite (`Isolation: "Case"`, every
  mode) has nine cases: every group's filter and send read back as asked for (the four functions with each of the four
  groups, and their refusals); `Play(offset)` through `Test.GetAudioSource`'s start frame and cursor; the surf copies'
  distinct start frames; the reverb across the cave's blend (half the Cave's wet at its midpoint, all of it inside, none
  on the beach); a `Sfx` low-pass's cut of the chime; `PauseWorld("Finish")` with an `Ambience` low-pass (the loops
  advance) and `PauseWorld("Pause")` (they hold); the `Ambience` volume and an `Ambience` one-shot; every proxy field of
  the two components, read and written, reaching the voice and the reverb; and the grotto's zone joining the blend at
  its island's activation and leaving at its unload, its drip at the same start frame at every load. No replay (audio is
  unhashed); every committed replay still verifies. The `PauseWorld` case waits two ticks after taking the walker: in
  the first run the walker, still drawn moving, shifted the spatial surf's cursor by 3 frames through its Doppler pitch
  (88,084 for 88,087, the same in all three modes). Scaffolding needs the worktree's `bin/EngineCache` baked first
  (`Editor --bake-engine-assets` with a renderer, as `CI.py`'s bake stage does): a first run without the built-in
  environments dropped `engine://Environments/Sky` from three replays' asset lists, and the run after the bake
  reproduces them byte for byte.
- **`test_audio.py`:** `test_audio_stats_reports_effects_the_reverb_and_ambience` as decision 3M (a `Hall` zone and an
  `AudioSourceEffects` added through `entity.update` in play, a restart at `StartOffset`), and the editor's mix back at
  the session's end.
- **Perf** as decision 3L: the part `audio` after `foliage` in the `--renderer none` editor (`--audio-device none`, so the
  engine mixes on the main thread), the profiler zone `AudioEngine::Pull` (compiled out in Dist), the clip
  `Assets/Perf/Audio64.sfx` (a 4 s 220 Hz saw), `Assets/Perf/Audio64.scene` and `AudioEffects64.scene` (64 looping
  spatial voices on an 8 x 8 grid 4 m apart, alternately in `Sfx` and `Ambience`; the second with an
  `AudioSourceEffects` each and a `Cave` zone around the listener, and every group filtered with its send at 1 by a
  `script.eval`), each played in real time under a 128-frame `profiler.capture`, through `cpu_metric`, which takes where
  a median was measured for its line: `audio/Voices64/pullMs` (no budget), the median of the first scene's pulls, and
  `audio/Effects64/pullCostMs` (0.5 ms), the median of the second scene's pulls each less the first's median
  (`cost_samples`, `fog/Fog/gpuCostMs`'s form on CPU samples). The baseline is not effect-free: the default mix sends
  `Sfx` and `Ambience` at 1, and the reverb processes at wet 0 (decision 3D), so `audio/Voices64/pullMs` holds the
  always-on reverb's cost, and the effects' cost is what the per-voice filters, the group filters and the Cave's wet
  add over it (the lead keeps that baseline: it is what every game pays). The scenes play in real time, where decision
  3L says lockstep, which measures the same: a headless editor's `ManualClock` frame runs one fixed step, and the engine
  pulls that tick's 750 frames per frame (the lead's W56.3 review). **The budget's form** (the lead's decision on
  W56.3, ledger amendment `7c85f282`): the first capture measured the whole pull with the effects,
  `audio/Effects64/pullMs`, at a median of 0.980 ms (p95 1.69) beside the baseline's 0.548 ms (p95 1.09), on this
  machine under the other builders' load, so a 0.5 ms budget on the whole pull sat below the baseline's own pull and
  could never hold; the metric became the effects' cost, the budget kept at 0.5 ms, the counts unchanged. **Measured**
  in that form (`Perf.py --config Release --only audio`, under the same load): `audio/Voices64/pullMs` median 0.559 ms
  (p95 0.83), `audio/Effects64/pullCostMs` median 0.457 ms (p95 2.11), within its budget
  (`bin/Reviews/P10/scratch/M56-builder/perf-w3-cost.log`); again after the W56.3 review's fixes (the third GPU hold below, `gpu-perf-w3.log`): `audio/Voices64/pullMs` median
  0.629 ms (p95 0.80), `audio/Effects64/pullCostMs` median 0.433 ms (p95 1.98), within its budget.
  The landing's Perf run measures it again on an idle machine.
- **W56.1's watch item 3** (the W56.1 review: the always-on reverb's Debug cost): closed, no Debug cost shows. This
  wave's unfiltered Debug run timed "ScriptApi: every registered function, method, property, operator and constructor
  has a test" at 27.6 s (`.git/test-costs/Unit-Debug.xml`), against the 29.8 s the lead's W56.3 review reads on
  `p10s-firstuse`, under the same load; the reverb's Release cost is in `audio/Voices64/pullMs`.
- **Documents:** Architecture §5.3 (the two rows, `Ambience`), §8.10 (the zone outline), §10.1 (the groups, a Pcm16
  clip's f32 samples, the priorities, the chain rule's reason, "Effects"), §10.2 (the world pause's groups, the mix,
  "Effects, zones and offsets"), §10.4, §11.5 (`Play(offset?)`, the four `Audio` functions), §13.5 (`audio.stats`) and
  §15.5 (`AudioEffects.scene`); the Roadmap's M56 section (the sound effects' ends and the cases the waves added);
  `Docs/Backlog.md` §2's two audio rows narrowed (the offsets and the effects closed, decision 1's "Out" kept, the presets
  for the owner's listening check) and §6's row of decision 1's limits; the skills: luau-gameplay's new `audio.md` (its
  index line in `SKILL.md`, 306 bytes), `world-pause.md` and `game-services.md`, game-building's `game-services.md` (the
  ambience slider) and `effects.md` ("Reverb zones"), game-debugging's `SKILL.md` (`audio.stats`' new fields,
  `effectResets`). `Vendor/miniaudio/VENDOR.md` landed with W56.1. `Docs/Backlog.md` §1's M56 row takes its landed note
  at the landing.
- **Runs:** the Release, Debug and Dist builds (0 warnings), each after the last code edit; the Debug filter
  `AudioSystem*`, `AudioBindings*`, `AudioEngine*`, `AudioMethods*`, `AudioRegistration*`, `AudioReverbZones*`,
  `RenderAnnotations*`, the binding fuzz, `DocExample*` (the skills' Luau fences and sizes), `TestBindings*`,
  `SubScenes*`, `PlaySession*` (334 cases passed); the review's finding 1 proven: the extended case run alone fails with
  the blend at the listener's current pose and again with the zones at their current matrices (1 case each,
  `bin/Reviews/P10/scratch/M56-builder/unit-w3-reverbpose-{listener,zone}-without-fix.log`); the Debug unit suite
  unfiltered on the final tree (27 shards, 5,860 cases, all passed); `test_perf.py` (38 tests; its log is the review
  fix pass's, below); `GenerateDocs.py --config Debug` then `--check` from the worktree; two holds of the GPU lock
  (corrected by the lead's W56.3 review, which read "one"): the first (`gpu-session-w3-run1.log`) the engine cache's
  bake, `Scaffold.py`, `Scaffold.py --check`, the feature suite in Release and the export suite in Release and Dist
  (both failed on the `PauseWorld` case, above), the automation suite's `test_audio` (12 tests) and
  `Perf.py --config Release --only audio`; the second (`gpu-session-w3-run2.log`), after the suite's two-tick fix,
  `Scaffold.py`, `Scaffold.py --check` (byte-identical outside `Library/`), the feature suite in Release (551 cases, the
  six editor-mode gates green, the project unchanged) and the export suite in Release and Dist (each mode's gates green,
  the merge of the three runs green); `test_audio` and Perf read no part of the `AudioEffects` suite, so the first
  hold's results stood; `Format.py --check` and `Lint.py` on the whole tree last.

### The review of W56.3 and its fixes

The lead's review (`bin/Reviews/P10/M56-W3-review.md`): changes requested, 0 blocker, 0 major, 2 minor, 7 nit; the
nine W56.2 fixes rechecked and correct; the departures accepted. Every finding is fixed in one checkpoint with the
lead's budget decision (ledger amendment `7c85f282`: `audio/Effects64/pullCostMs`, above):
1. **minor, W56.1's watch item 3:** its outcome recorded above and in `Docs/Backlog.md` §2's effects row; the baseline
   and the cost described as the lead decided (the always-on reverb at wet 0 in `audio/Voices64/pullMs`, the effects'
   cost over it) in Perf.py's docstring, decision 3L and this record; the real-time play recorded.
2. **minor, the claimed runs:** `test_perf.py` run with a log; the GPU holds corrected above; `test_audio` and Perf run
   again after the fixes, in the third hold below.
3. **nit:** game-debugging's `effectResets` counts how many times a node reset.
4. **nit:** `audio.md`'s underwater recipe samples the camera's `Transform.WorldPosition`.
5. **nit:** the suite's filter case reads `HighPass` 0 back; its Ambience volume case mutes `Ambience` while the `Sfx`
   chime plays on (the `Sfx` volume read 1, a capture above 0), then stops the chime and finds silence.
6. **nit:** `test_audio.py` checks the Music send the session set is restored too.
7. **nit:** `Grotto.scene` has a primary `Camera` on a `View` entity, as M50's islands do; placement demotes it, so
   FeatureTest's validation gains no `SCENE_NO_PRIMARY_CAMERA` or `AUDIO_NO_LISTENER`. The new entity takes the next id
   IdSeed 5301 draws, so every id the scaffold draws after it moved: `Grotto.scene`'s `Chamber` and `Seep`, both scenes'
   `.meta` handles (and with `Grotto.scene`'s the anchor's `SubScene.Scene`), `AudioEffects.scene`'s entities and the
   suite's `.meta` handle; no replay moved. The suite's header names the `View` (the last-fixes recheck's finding 4).
8. **nit:** the Roadmap's accepted limits name the streamed offset as Backlog §6 does.
9. **nit:** `test_perf.py`'s comment names the sustain its assertion checks.

**Runs of the fix pass:** `test_perf.py` (38 tests, `bin/Reviews/P10/scratch/M56-builder/test-perf-w3.log`);
`DocExample*` in Debug (7 cases, `unit-w3-docexamples.log`); a third hold of the GPU lock (`gpu-session-w3.log`):
`Scaffold.py`, `Scaffold.py --check` (byte-identical outside `Library/`), the feature suite in Debug (551 cases, the six
editor-mode gates green, the project unchanged) and in Release (551 cases, the same), the export suite in Release and
Dist (each mode's gates green, the merge green), the automation suite's `test_audio` (12 tests) and
`Perf.py --config Release --only audio` (above); `Format.py --check` and `Lint.py` on the whole tree last. No C++
changed, so no build or unit run beyond `DocExample*`.

## Before milestone completion

- [x] W56.1 committed (`b2a8ccc7`); [x] the lead's review pass taken and every finding fixed (in W56.2's commit).
- [x] W56.2 committed (`2130a40c`); [x] the lead's review pass taken and every finding fixed (in W56.3's commit).
- [x] W56.3 committed (`99fb2962`); [x] the lead's review pass taken and every finding fixed (in its own checkpoint, with
  the lead's budget decision).
- [ ] The landing: second in phase 10's batch (M55, M56, M57, M58, M54), the merge review's findings fixed, FeatureTest regenerated, every golden byte-identical against main's build, `CI.py --require-clang-cl` green, main fast-forwarded and pushed.
- [x] Architecture, the Roadmap, `Vendor/miniaudio/VENDOR.md`, the skills, the Backlog (§1, §2 `:117` and `:118` narrowed, decision 1's rows) and the generated references describe what landed (at the landing, 2026-12-01: merged on `landing/phase10`, Backlog §1's landed note added, the references regenerated on the merged tree).
- [ ] S09's "How the game will check it" mapped to the cases, suites and metrics above, and reported to the Skerries session through the product owner, with the corrections above.
