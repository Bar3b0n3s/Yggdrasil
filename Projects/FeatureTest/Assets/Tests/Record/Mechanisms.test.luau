--!strict
-- The recording suite of Assets/Tests/Replays/Mechanisms.replay (Architecture §13.6 "Recording suites"; M69,
-- Docs/Decisions/0093-m69-joints-ii.md decision 3I). Its one case only injects input and reads the scene, so the replay that
-- test.run {filter: "Record.Mechanisms", record} records from it reproduces it without the suite. C turns the sacristy
-- lock's crank, W wedges its last gear and C pushes the crank against the wedge, U frees it; F twice sends the funicular's
-- car up to its upper station and down to its lower one; G opens the sluice's gate and H shuts it; P starts the mine cart.
-- Without that input the lock, the funicular, the sluice and the cart stand still and the controller counts nothing.
-- Re-recording is the one call Scaffold/MechanismsReplay.jsonl makes.

local function find(path: string): Entity
	local entity = Scene.FindByPath(path)
	assert(entity, `Mechanisms.scene has {path}`)
	return entity
end

return Test.Suite("Record.Mechanisms", function()
	Test.Case("turn the crank, wedge and free the train, run the funicular up and down, open and shut the sluice, start the cart", function()
		local controller = find("/Controller"):GetScript("MechanismController")
		assert(controller, "the controller drives the mechanisms")
		Test.WaitTicks(4)
		Test.InjectKey("C", "Down")
		Test.WaitTicks(40)
		Test.InjectKey("C", "Up")
		Test.InjectKey("W", "Tap")
		Test.WaitTicks(20)
		Test.InjectKey("C", "Down")
		Test.WaitTicks(40)
		Test.InjectKey("C", "Up")
		Test.InjectKey("U", "Tap")
		Test.WaitTicks(10)
		Test.InjectKey("F", "Tap")
		Test.WaitTicks(160)
		Test.InjectKey("F", "Tap")
		Test.WaitTicks(160)
		Test.InjectKey("G", "Down")
		Test.WaitTicks(150)
		Test.InjectKey("G", "Up")
		Test.WaitTicks(40)
		Test.InjectKey("H", "Down")
		Test.WaitTicks(150)
		Test.InjectKey("H", "Up")
		Test.WaitTicks(40)
		Test.InjectKey("P", "Tap")
		Test.WaitTicks(120)
		Test.ExpectEqual(controller.Wedged, 1)
		Test.ExpectEqual(controller.Freed, 1)
		Test.ExpectEqual(controller.Arrivals, 2)
		Test.Expect(controller.CartStarted, "the cart runs")
	end, { TimeoutTicks = 1200 })
end)
