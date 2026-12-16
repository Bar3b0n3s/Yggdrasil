--!strict
-- The recording suite of Assets/Tests/Replays/GameVersion.replay (Architecture §13.6 "Recording suites"; M71,
-- Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3K). Its one case only injects input, so the
-- replay that test.run {filter: "Record.GameVersion", record} records from it reproduces it without the suite. Fire saves the
-- game's version (VersionSaver.luau); without that input nothing is saved. The replay's header pins the recorded version, so
-- the Release and Dist exports' playbacks save the editor's "1.0.0", "" and development flag too. Re-recording is the one
-- call Scaffold/GameVersionReplay.jsonl makes.

return Test.Suite("Record.GameVersion", function()
	Test.Case("save the game's version", function()
		Test.WaitTicks(5)
		Test.InjectKey("F", "Tap")
		Test.WaitTicks(70)
		Test.ExpectEqual(SaveData.Get("GameVersion"), `1.0.0||dev|{Application.GetVersion()}`, "the editor's version was saved")
	end)
end)
