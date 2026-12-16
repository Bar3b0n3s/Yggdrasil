--!strict
-- AudioOcclusion.scene's walker (M72; Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3K;
-- AudioOcclusion.jsonl, IdSeed 6901): the primary AudioListener, moved only in the fixed step, so the subtitles
-- Audio.GetAudibility drives are simulation state (correction 5). Key N steps to the next of its stops, key B back to the
-- one before: the corridor's north end, the parlour's door, the water tunnel under the parlour's grate. A suite case may
-- place it itself: it moves only on a key.
export type Walker = ScriptInstance & {
	Stop: number,
}

local STOPS = {
	vector.create(0, 1.2, -4),
	vector.create(0, 1.2, 0),
	vector.create(8, -1.4, 1.5),
}

local Walker = {}

Walker.Fields = {
	Stop = Field.Integer(1, { Min = 1, Max = 3, Tooltip = "The stop the walker stands at: 1 the corridor's end, 2 the door, 3 the tunnel" }),
}

function Walker.OnFixedUpdate(self: Walker)
	local stop = self.Stop
	if Input.IsKeyPressed("N") then
		stop = math.min(stop + 1, #STOPS)
	end
	if Input.IsKeyPressed("B") then
		stop = math.max(stop - 1, 1)
	end
	if stop ~= self.Stop then
		self.Stop = stop
		self.Entity.Transform.Translation = STOPS[stop]
	end
end

return Script.Define("Walker", Walker)
