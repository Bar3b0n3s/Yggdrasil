--!strict
-- TerrainIslands.scene's Walker (M54; Docs/Decisions/0074-m54-terrain-for-islands.md decision 3M and correction 5): walks
-- along X with the MoveX axis (D and A) at Speed, so a planned walk west carries it across the Island's sand and rock strips
-- and its dirt, over the cave's collar and through the hole onto the cave floor. Its footsteps are a game's: every
-- STEP_TICKS fixed steps of a walk on the ground it reads CharacterController:GetGroundSurface, the surface of the terrain
-- cell underfoot (its layer's Name where the layer names one), and counts the step by that name, as a footstep sound would
-- be chosen; the engine adds no footstep event. Without input it stands still.
export type IslandWalker = ScriptInstance & {
	Speed: number,
	Ticks: number,
	SandSteps: number,
	RockSteps: number,
	OtherSteps: number,
}

-- Fixed steps between two footsteps (a quarter of a second at FeatureTest's 64 Hz).
local STEP_TICKS = 16

local IslandWalker = {}

IslandWalker.Fields = {
	Speed = Field.Number(4, { Min = 0 }),
}

function IslandWalker.OnCreate(self: IslandWalker)
	self.Ticks = 0
	self.SandSteps = 0
	self.RockSteps = 0
	self.OtherSteps = 0
end

function IslandWalker.OnFixedUpdate(self: IslandWalker, _dt: number)
	local character = self.Entity.CharacterController
	if character == nil then
		return
	end
	local move = Input.GetAxis("MoveX")
	character:Move(vector.create(move * self.Speed, 0, 0))
	if move == 0 or not character:IsGrounded() then
		return
	end
	self.Ticks += 1
	if self.Ticks % STEP_TICKS ~= 0 then
		return
	end
	local surface = character:GetGroundSurface()
	local name = if surface ~= nil then surface.Name else nil
	if name == "sand" then
		self.SandSteps += 1
	elseif name == "rock" then
		self.RockSteps += 1
	else
		self.OtherSteps += 1
	end
end

return Script.Define("IslandWalker", IslandWalker)
