--!strict
-- The recording suite of Assets/Tests/Replays/Fingerprints.replay and FingerprintsExact.replay (Architecture §13.6 "Recording
-- suites"; M71, Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3K). Its one case only injects
-- input, so the replays that test.run {filter: "Record.Fingerprints", record} records from it (the second with
-- recordDivergence "Exact") reproduce it without the suite. Fire twice nudges PropA 2 cm (FingerprintLens.luau), which changes
-- its fingerprint in the Readout; without that input PropA rests where it stands. Re-recording is the two calls
-- Scaffold/FingerprintsReplay.jsonl makes.

return Test.Suite("Record.Fingerprints", function()
	Test.Case("nudge PropA twice and let the lens show its fingerprint", function()
		Test.WaitTicks(10)
		Test.InjectKey("F", "Tap")
		Test.WaitTicks(40)
		Test.InjectKey("F", "Tap")
		Test.WaitTicks(80)
		local lens = Scene.FindByName("Lens")
		assert(lens, "Fingerprints.scene has its Lens")
		Test.ExpectEqual((lens:GetScript() :: any).Nudges, 2, "the lens nudged PropA twice")
	end)
end)
