--!strict
-- Foliage.scene's Walker (M49; Docs/Decisions/0068-m49-scatter.md decision 3M): walks along X with the MoveX axis (D and A)
-- and along Z with the MoveY axis (W and S) at Speed, so the pine trunks the Island's Foliage placed, colliders of its
-- foliage bodies, stop it. Without input it stands still.
export type ForestWalker = ScriptInstance & {
	Speed: number,
}

local ForestWalker = {}

ForestWalker.Fields = {
	Speed = Field.Number(4, { Min = 0 }),
}

function ForestWalker.OnFixedUpdate(self: ForestWalker, dt: number)
	local character = self.Entity.CharacterController
	if character == nil then
		return
	end
	character:Move(vector.create(Input.GetAxis("MoveX") * self.Speed, 0, Input.GetAxis("MoveY") * self.Speed))
end

return Script.Define("ForestWalker", ForestWalker)
