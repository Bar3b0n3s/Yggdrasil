--!strict
-- Counts the UI clicks that reach CameraTargets.scene's Hud canvas (M52;
-- Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3O): a click bubbles from its element to the
-- canvas, so the CameraTargets suite reads what its injected pointer clicked. One tally an element name, so a long
-- session (the soak) does not grow the script heap.
export type MapClicks = ScriptInstance & {
	Clicks: { [string]: number },
}

local MapClicks = {}

function MapClicks.OnCreate(self: MapClicks)
	self.Clicks = {}
end

function MapClicks.OnUiClick(self: MapClicks, element: Entity): boolean?
	self.Clicks[element.Name] = (self.Clicks[element.Name] or 0) + 1
	return nil
end

return Script.Define("MapClicks", MapClicks)
