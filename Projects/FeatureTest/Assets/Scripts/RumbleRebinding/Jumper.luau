--!strict
-- The jumper of RumbleRebinding.scene (M63, Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3K): it counts Jump's
-- presses in its field Jumps, which the state hash holds, and rumbles pad 0 briefly on each, from the fixed step.
export type Jumper = ScriptInstance & {
	Jumps: number,
}

local Jumper = {}

Jumper.Fields = {
	Jumps = Field.Integer(0),
}

function Jumper.OnFixedUpdate(self: Jumper)
	if Input.IsActionPressed("Jump") then
		self.Jumps += 1
		Input.SetGamepadRumble(0, 0.6, 0.3, 0.125)
	end
end

return Script.Define("Jumper", Jumper)
