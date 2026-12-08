--!strict
-- The shutter of Photos.scene (M60; Docs/Decisions/0081-m60-photo-mode.md decision 3K; Photos.jsonl, IdSeed 5701), the
-- journal's camera button. A click takes a photo named Shot<n> in the fixed step (Photos.Take raises only for its
-- arguments, so any callback may call it) and records the name as game state, in the button's Label (a serialized field,
-- so it reaches the state hash, and a replay without its input differs). OnUpdate, frame-paced, asks the journal's Page to
-- show the last photo taken: the page keeps its authored texture until the photo is captured or loaded. A session that
-- takes no photo (a replay, no renderer) counts and names the same shots, and its page keeps its texture.
export type Shutter = ScriptInstance & {
	Shots: number,
	LastShot: string?,
	Shown: number,
}

local Shutter = {}

function Shutter.OnCreate(self: Shutter)
	self.Shots = 0
	self.LastShot = nil
	self.Shown = 0
end

function Shutter.OnUiClick(self: Shutter, element: Entity): boolean?
	self.Shots += 1
	local name = "Shot" .. tostring(self.Shots)
	Photos.Take(name, { Width = 256, Height = 144, Ui = true })
	self.LastShot = name
	local label = Scene.FindByName("Label")
	if label ~= nil and label.UiText ~= nil then
		(label.UiText :: UiText).Text = name
	end
	return true
end

function Shutter.OnUpdate(self: Shutter)
	if self.LastShot == nil or self.Shown == self.Shots then
		return
	end
	self.Shown = self.Shots
	local page = Scene.FindByName("Page")
	if page ~= nil and page.UiRawImage ~= nil then
		(page.UiRawImage :: UiRawImage):SetPresentationImage(self.LastShot)
	end
end

return Script.Define("Shutter", Shutter)
