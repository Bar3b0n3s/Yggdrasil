--!strict
-- The controls row of RumbleRebinding.scene (M63, Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3K): R opens a
-- "press a key" row, which from the next tick captures the first key pressed (Input.GetPressedControl) and rebinds Jump to
-- it, in the fixed step, so a recording replays the rebinding. Captured, which the state hash holds, names the key.
export type Rebinder = ScriptInstance & {
	Captured: string,
	Listening: boolean,
}

local Rebinder = {}

Rebinder.Fields = {
	Captured = Field.String(""),
}

function Rebinder.OnCreate(self: Rebinder)
	self.Listening = false
end

function Rebinder.OnFixedUpdate(self: Rebinder)
	if self.Listening then
		local control = Input.GetPressedControl("Key")
		if control then
			Input.SetBindings("Jump", { Bindings = { control } })
			self.Captured = control
			self.Listening = false
		end
	elseif Input.IsKeyPressed("R") then
		-- The press that opens the row is this tick's; the row listens from the next one.
		self.Listening = true
	end
end

return Script.Define("Rebinder", Rebinder)
