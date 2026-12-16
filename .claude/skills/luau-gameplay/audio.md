# Audio effects and ambience in scripts

M56 (Architecture §10.1 "Effects", §10.2 "Effects, zones and offsets") adds filters, reverb sends and one reverb at the
listener to the mixer, a fixed `Ambience` group, and start offsets; M72 (§10.1 "Group pitch and the voice's gain") adds a
pitch per group, one-shot options and the music's pitch, and sound through walls (§10.2 "Sound through walls"). Audio
is presentation: nothing here reaches the state hash, so a replay verifies whatever the mix does; the gameplay queries
`Audio.GetPropagation` and `Audio.GetAudibility` are simulation state, for the subtitles a replay hashes.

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
  off, the default sends and every pitch at 1, and the editor's mix comes back when the session ends.
- `Audio.SetGroupPitch(group, pitch, seconds?)` (0.01 to 16; `seconds` 0 to 60, default 0) slides every voice of the
  group, linearly, to its own pitch times `pitch`: a voice plays at `AudioSource.Pitch` x its group's pitch, at most 16.
  `Audio.GetGroupPitch(group)` reads the request, never the ramp's progress. A ramp in progress goes on through
  `Scene.Load` and `Scene.Reload`, as the rest of the mix.
- A one-shot takes options as its fifth argument: `Audio.PlayOneShot(clip, position, volume, group, { Pitch = 0.5,
  LowPass = 900, HighPass = 40, Send = 2 })` (its own pitch, filter and reverb send; no other key). `Audio.PlayMusic`
  takes `Pitch` too: a track that starts plays at it, the track already playing takes it at once, and
  `Audio.GetMusic().Pitch` reads it.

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

## Sound through walls

Only physics colliders occlude. A voice is occluded when it is spatial and its source's `AudioOcclusion` says
`Occluded` (`Audio.PlayOneShot`'s `{Occluded = true}`), or, without that, the project's `Audio.Occlusion.Enabled`;
an `AudioOcclusion` with `Occluded = false` is the opt-out. An occluded voice is muffled by every collider between it
and the listener, cast both ways (a single-sided wall still counts): each one's material is its `AudioOccluder`'s (a
preset, `Stone` quietest, then `Metal`, `Wood`, `Glass`, `Cloth`, or `Custom`), else its body entity's, else its
layer's `LayerMaterials` entry, else the project's `Default`. Rooms are `AudioRoom` boxes; from another room a sound
also comes round through open `AudioPortal`s (at most `MaxPortals` of them, within `MaxDistance`), heard from the
doorway at the path's length when that is louder. Between two outdoor points (no room, or `Outdoor` rooms) the direct
path never drops below the project's `Diffraction`.

- **A door is a portal on its frame.** Keep the `AudioPortal` on the doorway's frame (its Z through the wall, its
  depth about half the wall's) and write its `Openness` from the door's script as the leaf swings; the leaf itself is a
  collider with its own `AudioOccluder`. A door that also changes paths holds a `NavPassage` on the same frame, its
  `Open` written by the same script (`skills/luau-gameplay/navigation`, "Doors").
- **Subtitles read the model in `OnFixedUpdate`.** `Audio.GetAudibility(speaker)` is the path's gain times the
  speaker's distance law, 0 to 1; it reads the simulation's transforms and the physics world, so it is the same in
  every configuration provided the listener is simulation state too: an `AudioListener` on an entity moved only in the
  fixed step, or the player's position passed as `listener`. A camera moved in `OnLateUpdate` to its `RenderPosition`
  would make the subtitles depend on the frame rate, and a recording would not verify.

```luau
--!strict
export type Subtitles = ScriptInstance & {
	Speaker: Entity?,
	State: string,
}

local Subtitles = {}

Subtitles.Fields = {
	Speaker = Field.Entity(),
}

function Subtitles.OnCreate(self: Subtitles)
	self.State = ""
end

function Subtitles.OnFixedUpdate(self: Subtitles, dt: number)
	local speaker = self.Speaker
	local text = self.Entity.UiText
	if speaker == nil or text == nil then
		return
	end
	local heard = Audio.GetAudibility(speaker)
	local state = if heard >= 0.5 then "Full" elseif heard >= 0.15 then "Faded" elseif heard > 0.02 then "Muffled" else ""
	if state == self.State then
		return
	end
	self.State = state
	text.Text = if state == "Full" then "The ninth bell rings at nine."
		elseif state == "Faded" then "(faint) The ninth bell rings at nine."
		elseif state == "Muffled" then "[muffled voices]"
		else ""
end

return Script.Define("Subtitles", Subtitles)
```

`Audio.GetPropagation(from, to?)` gives the path itself (`Gain`, `LowPass`, `Distance`, `Position`, `Portal`,
`Direct`). A test suite reads what a voice plays with `Test.GetAudioSource(entity)` (`Gain`, `OcclusionLowPass`,
`OcclusionDistance`, `OcclusionPortal`); FeatureTest's `AudioOcclusion` suite and replay are the pattern.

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

The ninth bell: at 21:00 the world winds down. `Time.SetTimeScale` never moves audio (a live run plays on the
device's clock), so slide every group beside it; a pitch never reaches 0, so hold what must fall silent with the world
pause (`skills/luau-gameplay/world-pause`):

```luau
--!strict
local NinthBell = {}

local GROUPS: { AudioGroup } = { "Music", "Sfx", "Ui", "Ambience" }

function NinthBell.Toll(bell: AssetRef)
	Time.SetTimeScale(0.25)
	for _, group in GROUPS do
		Audio.SetGroupPitch(group, 0.25, 3)
	end
	-- The last stroke, slow and low, darker with a low-pass.
	Audio.PlayOneShot(bell, nil, 1, "Sfx", { Pitch = 0.5, LowPass = 2000 })
end

function NinthBell.Stop()
	Time.PauseWorld("Pause")
end

return NinthBell
```

## Pitfalls

- A filter on a group filters its send too: a muffled `Sfx` group echoes muffled.
- `Music` and `Ui` send nothing by default; give the score a send (`Audio.SetGroupSend("Music", 0.3)`) only on purpose.
- A cutoff between 0 and 10 Hz is refused (`SetGroupFilter` raises; an `AudioSourceEffects` with one fails
  validation).
- One reverb: two zones in different places never echo at once; the listener hears only where it stands.
- A listener inside a collider is muffled by it: the source's and the listener's own colliders are left out, a
  player's body round a camera is not. Keep the `AudioListener` outside colliders, or pass `listener`.
- A one-shot names no entity, so no collider is its own: a creak played at the door leaf's centre is muffled by the
  leaf. Play it a few centimetres in front of the surface.
- A portal's width and height are drawn, never heard: a doorway and a keyhole carry sound alike, as `Openness` says.
- Preset materials are engine constants a listening check may retune: a replay whose subtitles hear through a preset
  re-records after a retune; a `Custom` occluder's and `LayerMaterials`' values are the game's own.
- A group's pitch multiplies the voice: a source at `Pitch = 2` in a group at 0.25 plays at 0.5. Read the result with
  `Test.GetAudioSource(entity).Pitch` in a test run, or `audio.stats`' `effectivePitch`.
