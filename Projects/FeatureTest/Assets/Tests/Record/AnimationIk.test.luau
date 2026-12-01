--!strict
-- The recording suite of Assets/Tests/Replays/AnimationIk.replay (Architecture §13.6 "Recording suites";
-- Docs/Decisions/0077-m57-ik-and-additive-layers.md decision 3M): its one case only injects input and reads the scene, so
-- the replay it records with test.run {filter: "Record.AnimationIk", record} reproduces it without the suite. Jump starts
-- the Walker up the Dune; D turns the Cart's Wheel right (the Driver's hands on its grips, its Lean weighted by the turn);
-- W moves the Visitor along +X, the Goat's look following it; A turns the Wheel left. The solved pose reaches the state
-- hash through the Lamp and the Bell (BoneAttachments on the Driver's right hand and the Goat's head), PelvisOffset and
-- LookDirection, so the replay fails without its input. The replay is TICKS long. Re-recording is the one call
-- Scaffold/AnimationIkReplay.jsonl makes.

local TICKS = 240

local function Find(path: string): Entity
	local entity = Scene.FindByPath(path)
	assert(entity, `AnimationIk.scene has {path}`)
	return entity :: Entity
end

return Test.Suite("Record.AnimationIk", function()
	Test.Case("walk the Walker, steer the Cart and move the Visitor", function()
		local walker = Find("/Walker").Transform.WorldPosition
		local visitor = Find("/Visitor").Transform.WorldPosition
		Test.WaitTicks(10)
		Test.InjectKey("Space", "Tap")
		Test.WaitTicks(20)
		Test.InjectKey("D", "Down")
		Test.WaitTicks(40)
		Test.InjectKey("D", "Up")
		Test.InjectKey("W", "Down")
		Test.WaitTicks(40)
		Test.InjectKey("W", "Up")
		Test.InjectKey("A", "Down")
		Test.WaitTicks(40)
		Test.InjectKey("A", "Up")
		Test.WaitTicks(TICKS - 150)
		Test.Expect(Find("/Walker").Transform.WorldPosition.x > walker.x + 1, "the Walker walked up the Dune")
		Test.Expect(Find("/Visitor").Transform.WorldPosition.x > visitor.x + 0.9, "the Visitor moved")
		Test.Expect(Find("/Director"):GetScript("IkDirector").Steer == 0, "the Wheel turned back")
	end)
end)
