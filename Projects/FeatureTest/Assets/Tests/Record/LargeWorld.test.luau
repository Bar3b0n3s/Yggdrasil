--!strict
-- The recording suite of Assets/Tests/Replays/LargeWorld.replay (Architecture §13.6 "Recording suites"; M68,
-- Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3O). Its one case only injects input and reads the scene,
-- so the replay that test.run {filter: "Record.LargeWorld", record} records from it reproduces it without the suite.
-- LargeWorld.scene's aircraft flies its cockpit rig along -Z 21.2 km out (LargeWorldPilot.luau): D slides it 4 m east over
-- 32 ticks and A 2 m back west over 16. Without that input it keeps its line, so the replay fails its input check.
-- Re-recording is the one call Scaffold/LargeWorldReplay.jsonl makes.

return Test.Suite("Record.LargeWorld", function()
	Test.Case("fly the cockpit rig 21.2 km out, slide it east and part of the way back", function()
		local aircraft = Scene.FindByName("Aircraft")
		assert(aircraft, "LargeWorld.scene has an entity named Aircraft")
		local start = aircraft.Transform.Translation
		Test.WaitTicks(8)
		Test.InjectKey("D", "Down")
		Test.WaitTicks(32)
		Test.InjectKey("D", "Up")
		Test.WaitTicks(8)
		Test.InjectKey("A", "Down")
		Test.WaitTicks(16)
		Test.InjectKey("A", "Up")
		Test.WaitTicks(16)
		local moved = aircraft.Transform.Translation - start
		Test.ExpectNear(moved.x, 2, 0.2, "4 m east and 2 m back west")
		Test.Expect(moved.z < -30, "the aircraft flew on along -Z")
	end)
end)
