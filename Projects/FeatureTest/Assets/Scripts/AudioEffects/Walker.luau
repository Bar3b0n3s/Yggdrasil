--!strict
-- AudioEffects.scene's walker (M56; Docs/Decisions/0076-m56-audio-effects-and-ambience.md decision 3M; AudioEffects.jsonl,
-- IdSeed 5301), the primary camera and listener and the Source of the Distance anchor Grotto. On autopilot it walks along X
-- between -Range and Range at Speed: from the beach at the origin across the Cave zone's blend into it, then back over the
-- beach to the grotto, whose island loads and unloads on every walk, which is the soak's loop. A suite case that sets
-- Autopilot to false places the walker itself.
export type Walker = ScriptInstance & {
	Autopilot: boolean,
	Speed: number,
	Range: number,
	Heading: number,
}

local Walker = {}

Walker.Fields = {
	Autopilot = Field.Bool(true, { Tooltip = "Whether the walker walks its loop by itself" }),
	Speed = Field.Number(4, { Min = 0, Max = 50, Tooltip = "Metres per second on autopilot" }),
	Range = Field.Number(30, { Min = 1, Max = 500, Tooltip = "How far from the origin along X the walk turns back" }),
}

function Walker.OnCreate(self: Walker)
	self.Heading = 1
end

function Walker.OnFixedUpdate(self: Walker, dt: number)
	if not self.Autopilot then
		return
	end
	local transform = self.Entity.Transform
	local at = transform.Translation
	local x = at.x + self.Heading * self.Speed * dt
	if x >= self.Range then
		x = self.Range
		self.Heading = -1
	elseif x <= -self.Range then
		x = -self.Range
		self.Heading = 1
	end
	transform.Translation = vector.create(x, at.y, at.z)
end

return Script.Define("Walker", Walker)
