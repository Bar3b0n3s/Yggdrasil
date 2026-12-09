--!strict
-- IslandStreaming.scene's toggler (M65; Docs/Decisions/0087-m65-island-streaming.md decision 3K; IslandStreaming.jsonl, IdSeed
-- 6201): the patterns of Skerries' brief S06's every-tick finding. Every fixed step it turns the Hud and the Buoy (a
-- static body) off and on again, and writes the Walker's CharacterController Height and Radius and its MeshRenderer Mesh
-- with their own values. None of it changes what the physics composition or the scripts' name index read, so from M65
-- none composes physics or rebuilds the index: the IslandStreaming suite reads Application.GetStats().PhysicsCompositions
-- across it.
export type IslandToggler = ScriptInstance & {
	Toggles: number,
	Hud: Entity?,
	Buoy: Entity?,
	Walker: Entity?,
}

local IslandToggler = {}

function IslandToggler.OnCreate(self: IslandToggler)
	self.Toggles = 0
end

function IslandToggler.OnStart(self: IslandToggler)
	self.Hud = Scene.FindByPath("/Canvas/Hud")
	self.Buoy = Scene.FindByPath("/Buoy")
	self.Walker = Scene.FindByPath("/Walker")
end

function IslandToggler.OnFixedUpdate(self: IslandToggler, _dt: number)
	local hud, buoy, walker = self.Hud, self.Buoy, self.Walker
	if hud == nil or buoy == nil or walker == nil then
		return
	end
	hud:SetActive(false)
	buoy:SetActive(false)
	hud:SetActive(true)
	buoy:SetActive(true)
	local character = walker.CharacterController :: CharacterController
	character.Height = character.Height
	character.Radius = character.Radius
	local renderer = walker.MeshRenderer :: MeshRenderer
	renderer.Mesh = renderer.Mesh
	self.Toggles += 1
end

return Script.Define("IslandToggler", IslandToggler)
