--!strict
-- Rumble and rebinding in every run mode (M63; Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3K;
-- RumbleRebinding.jsonl, IdSeed 6001). RumbleRebinding.scene holds the Jumper (Jump's presses, each a short rumble of pad
-- 0), the Rebinder (R opens a "press a key" row that rebinds Jump) and two RumbleProbes. Each case starts from a fresh load
-- of the scene with the project's bindings (Isolation "Case"): a test run never starts with the player's bindings, saves
-- none and drives no pad, while its requests are kept and read back.
local function instance(name: string, class: string): any
	local entity = Scene.FindByName(name)
	assert(entity, `{name} is in the scene`)
	local script = entity:GetScript(class)
	assert(script, `{name} runs {class}`)
	return script
end

local function list(values: { string }): string
	return table.concat(values, ",")
end

-- The message of the error `call` raises.
local function raised(call: () -> ()): string
	local ok, message = pcall(call)
	Test.Expect(not ok, "the call raises")
	return tostring(message)
end

local function jumpBindings(): string
	return list(Input.GetBindings("Jump").Bindings)
end

return Test.Suite("RumbleRebinding", function()
	Test.Case("the actions and the project's bindings read back, with no load error", function()
		Test.ExpectEqual(list(Input.GetActions()), "Attack,Fire,Jump,MoveX,MoveY")
		local jump = Input.GetBindings("Jump")
		Test.ExpectEqual(jump.Type, "Button")
		Test.ExpectEqual(list(jump.Bindings), "Key.Space,Gamepad.South")
		Test.ExpectEqual(#jump.Positive + #jump.Negative, 0)
		local moveY = Input.GetBindings("MoveY")
		Test.ExpectEqual(moveY.Type, "Axis")
		Test.ExpectEqual(list(moveY.Positive), "Key.W,Key.Up")
		Test.ExpectEqual(list(moveY.Negative), "Key.S,Key.Down")
		Test.ExpectEqual(moveY.Gamepad, "Gamepad.LeftY")
		Test.ExpectEqual(moveY.Invert, true)
		Test.ExpectEqual(Input.GetBindingsLoadError(), nil)
	end)

	Test.Case("a rebinding reads back at once, its key drives Jump and the old key no longer does", function()
		Input.SetBindings("Jump", { Bindings = { "key.k" } })
		Test.ExpectEqual(jumpBindings(), "Key.K")
		local jumper = instance("Jumper", "Jumper")
		Test.InjectKey("K", "Tap")
		Test.WaitTicks(2)
		Test.ExpectEqual(jumper.Jumps, 1, "K jumps")
		Test.InjectKey("Space", "Tap")
		Test.WaitTicks(2)
		Test.ExpectEqual(jumper.Jumps, 1, "Space no longer jumps")
		-- An Axis action keeps what a request leaves out.
		Input.SetBindings("MoveX", { Invert = true })
		local moveX = Input.GetBindings("MoveX")
		Test.ExpectEqual(list(moveX.Positive), "Key.D,Key.Right")
		Test.ExpectEqual(moveX.Invert, true)
	end)

	Test.Case("FindBindingConflicts names the other actions that use a control", function()
		Test.ExpectEqual(list(Input.FindBindingConflicts("Key.F")), "Fire")
		Test.ExpectEqual(list(Input.FindBindingConflicts("Key.F", "Fire")), "")
		Input.SetBindings("Jump", { Bindings = { "Key.F", "Gamepad.RightTrigger" } })
		Test.ExpectEqual(list(Input.FindBindingConflicts("key.f")), "Fire,Jump")
		Test.ExpectEqual(list(Input.FindBindingConflicts("Gamepad.RightTrigger", "Jump")), "Attack")
		Test.ExpectEqual(list(Input.FindBindingConflicts("Gamepad.LeftY")), "MoveY")
	end)

	Test.Case("an unknown action and a misplaced or malformed binding raise and change nothing", function()
		-- Built at run time: project.validate reports literal unknown action names (INPUT_UNKNOWN_ACTION).
		local undeclared = table.concat({ "Da", "sh" })
		local unknown = raised(function()
			local _ = Input.GetBindings(undeclared)
		end)
		Test.Expect(string.find(unknown, "INPUT_UNKNOWN_ACTION", 1, true) ~= nil, unknown)
		local refusals = {
			function() Input.SetBindings("Jump", { Positive = { "Key.K" } }) end,
			function() Input.SetBindings("Jump", { Bindings = { "Gamepad.LeftX" } }) end,
			function() Input.SetBindings("Jump", { Bindings = { "Space" } }) end,
			function() Input.SetBindings("MoveX", { Gamepad = "Gamepad.South" }) end,
		}
		for _, refusal in refusals do
			raised(refusal)
		end
		raised(function()
			local _ = Input.FindBindingConflicts("Key.Nope")
		end)
		Test.ExpectEqual(jumpBindings(), "Key.Space,Gamepad.South")
		Test.ExpectEqual(Input.GetBindings("MoveX").Gamepad, "Gamepad.LeftX")
	end)

	Test.Case("ResetBindings restores one action, then every one", function()
		Input.SetBindings("Jump", { Bindings = { "Key.K" } })
		Input.SetBindings("Fire", { Bindings = { "Key.G" } })
		Input.ResetBindings("Jump")
		Test.ExpectEqual(jumpBindings(), "Key.Space,Gamepad.South")
		Test.ExpectEqual(list(Input.GetBindings("Fire").Bindings), "Key.G")
		Input.ResetBindings()
		Test.ExpectEqual(list(Input.GetBindings("Fire").Bindings), "Mouse.Left,Key.F,Gamepad.RightBumper")
	end)

	Test.Case("GetPressedControl reads the first control pressed in the step, by device", function()
		Test.ExpectEqual(Input.GetPressedControl(), nil)
		Test.InjectKey("G", "Down")
		Test.InjectMouse("Right", "Down")
		Test.InjectGamepad(0, "North", "Down")
		Test.WaitTicks(1)
		Test.ExpectEqual(Input.GetPressedControl(), "Key.G")
		Test.ExpectEqual(Input.GetPressedControl("Key"), "Key.G")
		Test.ExpectEqual(Input.GetPressedControl("Mouse"), "Mouse.Right")
		Test.ExpectEqual(Input.GetPressedControl("Gamepad"), "Gamepad.North")
		Test.WaitTicks(1)
		Test.ExpectEqual(Input.GetPressedControl(), nil, "a held control is no new press")
		Test.InjectGamepad(0, "RightY", 0.8)
		Test.WaitTicks(1)
		Test.ExpectEqual(Input.GetPressedControl("Gamepad"), "Gamepad.RightY", "a held stick is reported")
		Test.ExpectEqual(Input.GetPressedControl("Key"), nil)
		Test.InjectKey("G", "Up")
		Test.InjectMouse("Right", "Up")
		Test.InjectGamepad(0, "North", "Up")
		Test.InjectGamepad(0, "RightY", 0)
		Test.WaitTicks(1)
	end)

	Test.Case("a press-a-key row captures the key pressed from the tick after it opened, which is no jump", function()
		local rebinder = instance("Rebinder", "Rebinder")
		local jumper = instance("Jumper", "Jumper")
		Test.InjectKey("R", "Tap")
		Test.WaitTicks(2)
		Test.ExpectEqual(rebinder.Captured, "", "the press that opened the row is not captured")
		Test.InjectKey("L", "Tap")
		Test.WaitTicks(1)
		Test.ExpectEqual(rebinder.Captured, "Key.L")
		Test.ExpectEqual(jumpBindings(), "Key.L")
		Test.ExpectEqual(jumper.Jumps, 0, "the capturing press is no jump")
		Test.WaitTicks(1)
		Test.InjectKey("L", "Tap")
		Test.WaitTicks(2)
		Test.ExpectEqual(jumper.Jumps, 1)
	end)

	Test.Case("SaveBindings succeeds in a test run and keeps nothing", function()
		Input.SetBindings("Jump", { Bindings = { "Key.K" } })
		local saved, reason = Input.SaveBindings()
		Test.ExpectEqual(saved, true)
		Test.ExpectEqual(reason, nil)
	end)

	Test.Case("a rumble request reads back and counts down, ending at its duration, a stop and a world pause; no pad rumbles", function()
		for index = 0, 3 do
			Test.ExpectEqual(Input.IsGamepadRumbleSupported(index), false, "a test run drives no pad")
		end
		-- 0.25 s is 16 ticks at FeatureTest's 64 Hz.
		Input.SetGamepadRumble(1, 0.5, 1, 0.25)
		local rumble = Input.GetGamepadRumble(1)
		assert(rumble, "the request is kept")
		Test.ExpectEqual(rumble.Low, 0.5)
		Test.ExpectEqual(rumble.High, 1)
		Test.ExpectNear(rumble.Remaining, 0.25, 1e-9)
		Test.WaitTicks(4)
		local running = Input.GetGamepadRumble(1)
		assert(running, "the request runs")
		Test.ExpectNear(running.Remaining, 12 / 64, 1e-9)
		Test.WaitTicks(12)
		Test.ExpectEqual(Input.GetGamepadRumble(1), nil, "ended at its duration")
		Input.SetGamepadRumble(2, 1, 1, 1)
		Input.SetGamepadRumble(3, 1, 1, 1)
		Input.StopGamepadRumble(2)
		Test.ExpectEqual(Input.GetGamepadRumble(2), nil, "a stop ends one pad's")
		Test.Expect(Input.GetGamepadRumble(3) ~= nil)
		Input.StopGamepadRumble()
		Test.ExpectEqual(Input.GetGamepadRumble(3), nil, "and every pad's")
		Input.SetGamepadRumble(0, 1, 0, 1)
		Time.PauseWorld()
		Test.WaitTicks(1)
		Test.ExpectEqual(Input.GetGamepadRumble(0), nil, "a world pause taking effect ends it")
		Input.SetGamepadRumble(0, 0.25, 0.25, 1)
		Test.WaitTicks(1)
		Test.Expect(Input.GetGamepadRumble(0) ~= nil, "one made during the pause runs")
		Time.ResumeWorld()
		-- The Jumper's thump: a short request from the fixed step on each jump.
		Input.StopGamepadRumble()
		Test.InjectKey("Space", "Tap")
		Test.WaitTicks(1)
		local thump = Input.GetGamepadRumble(0)
		assert(thump, "a jump rumbles pad 0")
		Test.ExpectNear(thump.Low, 0.6, 1e-6)
		Test.ExpectNear(thump.High, 0.3, 1e-6)
	end)

	Test.Case("the fixed step cannot read a rumble request back, nor the frame phase rebind", function()
		instance("FixedProbe", "RumbleProbe").ArmFixed = true
		Test.ExpectScriptError("GetGamepadRumble", 2)
		instance("UpdateProbe", "RumbleProbe").ArmUpdate = true
		Test.ExpectScriptError("SetBindings", 2)
		Test.ExpectEqual(jumpBindings(), "Key.Space,Gamepad.South")
	end)
end)
