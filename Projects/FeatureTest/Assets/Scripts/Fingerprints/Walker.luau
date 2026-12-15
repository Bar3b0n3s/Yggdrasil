--!strict
-- The walker of Fingerprints.scene (M71, Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3K;
-- Fingerprints.jsonl, IdSeed 6801): a rail-driven citizen without a NavAgent. WalkTo moves its Kinematic root to a
-- target over a number of fixed steps, writing the Transform each step and the exact target on the last, as Ninth Bell's
-- rails place a citizen. Its walk is script state (self), which no fingerprint holds (correction 2).
export type Walker = ScriptInstance & {
	From: vector,
	Target: vector,
	Steps: number,
	Step: number,
}

local Walker = {}

function Walker.OnCreate(self: Walker)
	self.From = vector.zero
	self.Target = vector.zero
	self.Steps = 0
	self.Step = 0
end

function Walker.WalkTo(self: Walker, target: vector, steps: number)
	local transform = self.Entity.Transform :: Transform
	self.From = transform.Translation
	self.Target = target
	self.Steps = steps
	self.Step = 0
end

function Walker.IsWalking(self: Walker): boolean
	return self.Step < self.Steps
end

function Walker.OnFixedUpdate(self: Walker)
	if self.Step >= self.Steps then
		return
	end
	self.Step += 1
	local transform = self.Entity.Transform :: Transform
	if self.Step == self.Steps then
		transform.Translation = self.Target
	else
		transform.Translation = self.From + (self.Target - self.From) * (self.Step / self.Steps)
	end
end

return Script.Define("Walker", Walker)
