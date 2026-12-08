--!strict
-- The misplaced calls of RumbleRebinding.scene (M63, Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3K), on two
-- entities since a callback's error stops its instance: armed by the suite, OnFixedUpdate reads a rumble request back
-- (frame-paced: it raises) or OnUpdate rebinds Jump (the fixed step's: it raises), once.
export type RumbleProbe = ScriptInstance & {
	ArmFixed: boolean,
	ArmUpdate: boolean,
}

local RumbleProbe = {}

RumbleProbe.Fields = {
	ArmFixed = Field.Bool(false),
	ArmUpdate = Field.Bool(false),
}

function RumbleProbe.OnFixedUpdate(self: RumbleProbe)
	if self.ArmFixed then
		self.ArmFixed = false
		local _ = Input.GetGamepadRumble(0)
	end
end

function RumbleProbe.OnUpdate(self: RumbleProbe)
	if self.ArmUpdate then
		self.ArmUpdate = false
		Input.SetBindings("Jump", { Bindings = { "Key.J" } })
	end
end

return Script.Define("RumbleProbe", RumbleProbe)
