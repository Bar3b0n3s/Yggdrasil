--!strict
-- A crab of NavigationCrowd.scene (M62; Docs/Decisions/0083-m62-wildlife-crowds.md decision 3J): while the Cartographer
-- is within FleeDistance, the crab wants to run straight away from it at its NavAgent's MaxSpeed; otherwise it wants to
-- stand. It only writes DesiredVelocity: the engine's crowd avoids the other crabs and the Cartographer's cylinder,
-- moves the crab along the mesh (Move Engine) and keeps it above its MinY, the tide's water line. A standing crab writes
-- nothing.
export type CrabFlee = ScriptInstance & {
	FleeDistance: number,
	Cartographer: Entity?,
	Fleeing: boolean,
}

local CrabFlee = {}

CrabFlee.Fields = {
	FleeDistance = Field.Number(4, { Min = 0, Max = 30, Tooltip = "Metres from the Cartographer within which it flees" }),
}

function CrabFlee.OnCreate(self: CrabFlee)
	self.Fleeing = false
end

function CrabFlee.OnStart(self: CrabFlee)
	self.Cartographer = Scene.FindByName("Cartographer")
end

function CrabFlee.OnFixedUpdate(self: CrabFlee, _dt: number)
	local agent = self.Entity.NavAgent
	local cartographer = self.Cartographer
	if agent == nil or cartographer == nil then
		return
	end
	local away = self.Entity.Transform.WorldPosition - cartographer.Transform.WorldPosition
	away = vector.create(away.x, 0, away.z)
	local distance = vector.magnitude(away)
	if distance < self.FleeDistance and distance > 0.001 then
		agent.DesiredVelocity = away * (agent.MaxSpeed / distance)
		self.Fleeing = true
	elseif self.Fleeing then
		agent.DesiredVelocity = vector.zero
		self.Fleeing = false
	end
end

return Script.Define("CrabFlee", CrabFlee)
