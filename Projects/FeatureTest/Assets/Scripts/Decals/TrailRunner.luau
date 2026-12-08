--!strict
-- Decals.scene's Dust runner (M59; Docs/Decisions/0080-m59-decals-and-trails.md decision 3L; Decals.jsonl, IdSeed 5601):
-- moves its entity along +X at SPEED metres a second in the fixed step, so its Trail records a point every Interval metres,
-- and probes Trail:GetPointCount, which a trail's frame-paced points refuse in the fixed step (FixedRefused) and give in the
-- frame phase (FramePoints).
export type TrailRunner = ScriptInstance & {
	FixedRefused: boolean,
	FramePoints: number,
}

local SPEED = 4

local TrailRunner = {}

function TrailRunner.OnCreate(self: TrailRunner)
	self.FixedRefused = false
	self.FramePoints = 0
end

function TrailRunner.OnFixedUpdate(self: TrailRunner, dt: number)
	local transform = self.Entity.Transform
	if transform then
		transform.Translation += vector.create(SPEED * dt, 0, 0)
	end
	local trail = self.Entity.Trail
	if trail then
		self.FixedRefused = not pcall(function()
			return trail:GetPointCount()
		end)
	end
end

function TrailRunner.OnUpdate(self: TrailRunner)
	local trail = self.Entity.Trail
	if trail then
		self.FramePoints = trail:GetPointCount()
	end
end

return Script.Define("TrailRunner", TrailRunner)
