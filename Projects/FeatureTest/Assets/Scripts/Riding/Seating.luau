--!strict
local Seating = {}

-- The CharacterController fields a game sets, kept while the character is seated.
local FIELDS = { "Height", "Radius", "MaxSlopeAngle", "StepHeight", "Mass", "GravityFactor", "Layer", "InheritGroundVelocity", "RideGround" }
local COLLIDERS = { "BoxCollider", "SphereCollider", "CapsuleCollider", "MeshCollider" }

-- A hit names the collider entity, not which of its colliders: it is a trigger only when it is no character, terrain or
-- foliage (whose solid shapes are no collider component) and every collider it holds is one.
local function isTrigger(entity: Entity): boolean
	local proxy = entity :: any
	if proxy.CharacterController ~= nil or proxy.TerrainCollider ~= nil or proxy.Foliage ~= nil then
		return false
	end
	local found = false
	for _, name in COLLIDERS do
		local collider = (entity :: any)[name]
		if collider ~= nil then
			if not collider.IsTrigger then
				return false
			end
			found = true
		end
	end
	return found
end

-- Step 1: out of the physics, under the seat. The rig (the entity of the character's AnimatorIk, if any) stops grounding
-- its feet on the vehicle's floor: its Ground.Weight is kept for Stand and set to 0. Returns the kept fields for Stand.
function Seating.Sit(character: Entity, seat: Entity, rig: Entity?): { [string]: any }
	local controller = character.CharacterController :: any
	local kept = {}
	for _, field in FIELDS do
		kept[field] = controller[field]
	end
	local ik = if rig ~= nil then rig.AnimatorIk else nil
	if ik ~= nil then
		local placement = table.clone(ik.Ground)
		kept.GroundWeight = placement.Weight
		placement.Weight = 0
		ik.Ground = placement
	end
	character:RemoveComponent("CharacterController")
	character:SetParent(seat, false)
	character.Transform.Translation = vector.zero
	character.Transform.Rotation = Quat.Identity()
	return kept
end

-- Step 3's check: the ground under the first exit point with room for the capsule there, triggers left out.
function Seating.FindExit(exits: { Entity }, kept: { [string]: any }, clearance: number): vector?
	local up = vector.create(0, 1, 0)
	for _, exit in exits do
		local ground: vector? = nil
		for _, hit in Physics.RaycastAll(exit.Transform.WorldPosition + up, -up, 3) do
			if not isTrigger(hit.Entity) then
				ground = hit.Point
				break
			end
		end
		if ground ~= nil then
			local free = true
			for _, other in Physics.OverlapCapsule(ground + up * clearance, kept.Height, kept.Radius) do
				if not isTrigger(other) then
					free = false
					break
				end
			end
			if free then
				return ground
			end
		end
	end
	return nil
end

-- Step 3: back in the world, upright and facing the seat's heading, with the rig's Ground.Weight back; false when no exit
-- point is free.
function Seating.Stand(character: Entity, exits: { Entity }, kept: { [string]: any }, clearance: number, rig: Entity?): boolean
	local ground = Seating.FindExit(exits, kept, clearance)
	if ground == nil then
		return false
	end
	local turn = character.Transform.WorldRotation
	local yaw = if math.abs(turn.y) + math.abs(turn.w) > 1e-6 then Quat.New(0, turn.y, 0, turn.w):Normalized() else Quat.Identity()
	character:SetParent(nil, false)
	character.Transform.Translation = ground + vector.create(0, clearance, 0)
	character.Transform.Rotation = yaw
	local fields = {}
	for _, field in FIELDS do
		fields[field] = kept[field]
	end
	character:AddComponent("CharacterController", fields)
	local ik = if rig ~= nil then rig.AnimatorIk else nil
	if ik ~= nil and kept.GroundWeight ~= nil then
		local placement = table.clone(ik.Ground)
		placement.Weight = kept.GroundWeight :: number
		ik.Ground = placement
	end
	return true
end

return Seating
