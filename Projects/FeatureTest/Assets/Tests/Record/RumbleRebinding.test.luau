--!strict
-- The recording suite of Assets/Tests/Replays/RumbleRebinding.replay (Architecture §13.6 "Recording suites";
-- Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 3K; RumbleRebindingReplay.jsonl, IdSeed 6002): its one case only
-- injects keys and waits, so the replay it records with test.run {filter: "Record.RumbleRebinding", record} reproduces it
-- without the suite. Two Space taps jump; R opens the Rebinder's "press a key" row and K, the key pressed next, becomes
-- Jump's binding without jumping; a Space tap then does not jump, and two K taps do: the game's own rebinding, made in the
-- fixed step, replays at one hash.
return Test.Suite("Record.RumbleRebinding", function()
	Test.Case("Space jumps, R and K rebind Jump to K, then Space does not jump and K does", function()
		local function tap(key: Key)
			Test.InjectKey(key, "Tap")
			Test.WaitTicks(8)
		end
		Test.WaitTicks(4)
		tap("Space")
		tap("Space")
		tap("R")
		tap("K")
		tap("Space")
		tap("K")
		tap("K")
		Test.WaitTicks(8)
	end)
end)
