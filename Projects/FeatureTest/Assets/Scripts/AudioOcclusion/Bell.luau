--!strict
-- AudioOcclusion.scene's bell (M72; ADR 0096 decision 3K; AudioOcclusion.jsonl, IdSeed 6901): every Period ticks it strikes
-- an occluded spatial one-shot of the chime at its own position, with every option (a slow, low, filtered stroke with half
-- its group's reverb send). A Period of 0 silences it (the suite's captures).
export type Bell = ScriptInstance & {
	Period: number,
	Ticks: number,
	Strikes: number,
	Clip: AssetRef?,
}

local Bell = {}

Bell.Fields = {
	Period = Field.Integer(128, { Min = 0, Max = 100000, Tooltip = "Ticks between strokes; 0 is silent" }),
}

function Bell.OnStart(self: Bell)
	self.Ticks = 0
	self.Strikes = 0
	self.Clip = Assets.Load("Assets/Audio/AudioOcclusion/Chime.sfx")
end

function Bell.OnFixedUpdate(self: Bell)
	local clip = self.Clip
	if self.Period <= 0 or clip == nil then
		return
	end
	self.Ticks += 1
	if self.Ticks < self.Period then
		return
	end
	self.Ticks = 0
	self.Strikes += 1
	Audio.PlayOneShot(clip, self.Entity.Transform.WorldPosition, 0.6, "Sfx", { Pitch = 0.75, Occluded = true, LowPass = 4000, HighPass = 80, Send = 0.5 })
end

return Script.Define("Bell", Bell)
