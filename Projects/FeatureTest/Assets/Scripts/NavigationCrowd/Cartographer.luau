--!strict
-- NavigationCrowd.scene's cartographer (M62; Docs/Decisions/0083-m62-wildlife-crowds.md decision 3J): MoveX walks its
-- CharacterController along +X and MoveY along -Z at Speed. Its cylinder NavObstacle moves with it, so every NavAgent
-- avoids it at the character's velocity: the crabs (CrabFlee.luau) scatter from its feet. Without input it stands.
export type Cartographer = ScriptInstance & {
	Speed: number,
}

local Cartographer = {}

Cartographer.Fields = {
	Speed = Field.Number(3, { Min = 0, Max = 10, Tooltip = "Metres per second at full input" }),
}

function Cartographer.OnFixedUpdate(self: Cartographer, _dt: number)
	local controller = self.Entity.CharacterController
	if controller == nil then
		return
	end
	local move = vector.create(Input.GetAxis("MoveX"), 0, -Input.GetAxis("MoveY"))
	controller:Move(move * self.Speed)
end

return Script.Define("Cartographer", Cartographer)
