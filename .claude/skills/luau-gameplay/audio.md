# Audio effects and ambience in scripts

M56 (Architecture §10.1 "Effects", §10.2 "Effects, zones and offsets") adds filters, reverb sends and one reverb at the
listener to the mixer, a fixed `Ambience` group, and start offsets. Audio is presentation: nothing here reaches the state
hash, so a replay verifies whatever the mix does.

## Groups, filters and sends

Four fixed groups: `Music`, `Sfx`, `Ui` and `Ambience`. Put a level's beds and loops (surf, wind, a cave's drips) in
`Ambience` (an `AudioSource`'s `Group`, or `Audio.PlayOneShot(clip, position, volume, "Ambience")`), so an options menu's
ambience slider is `Audio.SetGroupVolume("Ambience", value)`.

- `Audio.SetGroupFilter(group, { LowPass = hz, HighPass = hz, Seconds = s })` filters the group, its reverb send
  included: a low-pass muffles everything above its cutoff, a high-pass thins everything below. A cutoff is nil or 0
  (off), else 10 to 20,000 Hz; `Seconds` (0 to 60, default 0: at once) is the ramp to the new cutoffs. No other key is
  accepted, so `{ Q = 2 }` raises.
- `Audio.GetGroupFilter(group)` reads the cutoffs as scripts last asked for them, never a ramp's progress, so it reads
  the same in every run.
- `Audio.SetGroupSend(group, level)` (0 to 1) sets how much of the group reaches the reverb; `GetGroupSend` reads it.
  The default mix sends `Sfx` and `Ambience` at 1, `Music` and `Ui` at 0, so the score and the menus stay dry.
- The mix is the session's: it holds through `Scene.Load` and `Scene.Reload`, every session starts with every filter
  off and the default sends, and the editor's mix comes back when the session ends. One-shots take their group's filter
  and send; filters and sends on a one-shot of its own are not available.

A source's own effects are an `AudioSourceEffects` beside its `AudioSource`: `LowPass` and `HighPass` (as above, in Hz),
`ReverbSend` (0 to 4, a multiplier of its group's send: 0 keeps a radio dry, 2 puts a drip deep in the cave's echo),
`StartOffset` and `RandomStartOffset` (below). Scripts read and write its fields through the proxy
(`entity.AudioSourceEffects`); a change reaches the voice at the next update. Q is fixed (1/√2), so there is no
resonance to set.

## Reverb zones

One reverb serves the session, at the listener (the primary `AudioListener`, else the primary camera). Where it echoes is
an `AudioReverbZone` on an entity: a `Box` of `HalfExtents` along the entity's axes or a `Sphere` of `Radius`, both
scaled by the entity's scale. The listener hears all of a zone deeper than `BlendDistance` inside it, fading to none at
its surface: give a cave mouth a `BlendDistance` of a few metres and walking in fades the echo up. `Preset` picks the
sound (`OpenAir`, `Cave`, `Hall`, `Room`, `Underwater`; `Custom` uses the zone's own `RoomSize`, `Damping`, `Width`
and `Wet`, each 0 to 1). Overlapping zones blend by `Priority`, the highest first: a room inside a hall gets a higher
`Priority`, so inside the room the room wins and in its doorway the two mix. Outside every zone the reverb is dry.

- The blend follows the listener at every update (a change ramps over 50 ms); scripts never set the reverb directly.
- An island's zones (`SubScene`, `skills/luau-gameplay/sub-scenes`) join the blend at its activation and leave it at its
  unload, like its sources.
- The scene view outlines each zone in green; `audio.stats` (through `engine_call`) lists the reverb and the zones it
  blends with their weights.

## Start offsets

- `source:Play(offset)` starts or restarts the source `offset` seconds into its clip (0 to 3,600; modulo the clip for a
  looping source; past a once-played clip's end it plays nothing).
- `StartOffset` starts the source at that many seconds whenever it starts (`PlayOnStart`, `Play()`, a changed clip).
- `RandomStartOffset` starts it at a frame picked from the entity's id and the clip, so three copies of one surf loop
  never play in phase. It draws from no `Random`, so the frame is the same in every session and at every restart, and
  an island's copies (derived ids) differ by anchor.

Gameplay never reads a playback position. A test suite reads a source's voice with `Test.GetAudioSource(entity)`
(`StartFrame`, `CursorFrames`, `LengthFrames` in the clip's frames, its cutoffs and `Send`) and the reverb with
`Test.GetReverb()`; both are deterministic in a test run, which owns audio time.

## Recipes

Under water: muffle the world while the camera is below the surface (`skills/luau-gameplay/water`), on the camera's
entity:

```luau
--!strict
export type Muffle = ScriptInstance & {
	Under: boolean,
}

local Muffle = {}

function Muffle.OnCreate(self: Muffle)
	self.Under = false
end

function Muffle.OnFixedUpdate(self: Muffle, dt: number)
	local sample = Physics.SampleWater(self.Entity.Transform.WorldPosition)
	local under = sample ~= nil and sample.Depth > 0
	if under == self.Under then
		return
	end
	self.Under = under
	-- 0 turns the low-pass off again; the ramp hides the step.
	local cutoff = if under then 600 else 0
	Audio.SetGroupFilter("Sfx", { LowPass = cutoff, Seconds = 0.2 })
	Audio.SetGroupFilter("Ambience", { LowPass = cutoff, Seconds = 0.2 })
end

return Script.Define("Muffle", Muffle)
```

For a deep dive, add an `Underwater` zone under the sea as well, so the muffled world also takes the water's dull echo.

A pause menu: the world's sounds play on, muffled, behind the menu, whose own sounds play in `Ui`
(`skills/luau-gameplay/world-pause`):

```luau
--!strict
local PauseMuffle = {}

function PauseMuffle.Open()
	Time.PauseWorld("Finish")
	Audio.SetGroupFilter("Sfx", { LowPass = 800, Seconds = 0.15 })
	Audio.SetGroupFilter("Ambience", { LowPass = 800, Seconds = 0.15 })
end

function PauseMuffle.Close()
	Time.ResumeWorld()
	Audio.SetGroupFilter("Sfx", { Seconds = 0.15 })
	Audio.SetGroupFilter("Ambience", { Seconds = 0.15 })
end

return PauseMuffle
```

## Pitfalls

- A filter on a group filters its send too: a muffled `Sfx` group echoes muffled.
- `Music` and `Ui` send nothing by default; give the score a send (`Audio.SetGroupSend("Music", 0.3)`) only on purpose.
- A cutoff between 0 and 10 Hz is refused (`SetGroupFilter` raises; an `AudioSourceEffects` with one fails
  validation).
- One reverb: two zones in different places never echo at once; the listener hears only where it stands.
