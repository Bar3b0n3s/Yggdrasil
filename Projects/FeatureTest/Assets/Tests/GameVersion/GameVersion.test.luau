--!strict
-- The game's version (M71, Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decisions 3G and 3K; Ninth
-- Bell's brief N06) in GameVersion.scene (GameVersion.jsonl, IdSeed 6802), in every run mode: Application.GetGameVersion
-- names FeatureTest's Export.Version "1.0.0" and its parts, the engine version Application.GetVersion returns and a build
-- id that starts with it; the editor reads a development build without a label, an exported game its export's label and
-- no development flag. The Release and Dist runs read the label "FeatureTest", which the export suite gives its exports
-- (project.export {label}, Scripts/Lib/exports.py's FEATURE_TEST_EXPORT_LABEL): an export of FeatureTest without it fails
-- the last case. A game shows the title the cases build through UiText:SetPresentationText, which no state hash holds
-- (correction 10).
local function title(game: GameVersion): string
	local suffix = if game.Development then " (dev)" elseif game.Label ~= "" then " (" .. game.Label .. ")" else ""
	return "FeatureTest " .. game.Version .. suffix
end

return Test.Suite("GameVersion", function()
	Test.Case("the game's version is the project's Export.Version and its parts", function()
		local game = Application.GetGameVersion()
		Test.ExpectEqual(game.Version, "1.0.0")
		Test.ExpectEqual(game.Major, 1)
		Test.ExpectEqual(game.Minor, 0)
		Test.ExpectEqual(game.Patch, 0)
	end)

	Test.Case("the engine version is Application.GetVersion's and the build id starts with it", function()
		local game = Application.GetGameVersion()
		Test.ExpectEqual(game.EngineVersion, Application.GetVersion())
		Test.Expect(string.sub(game.Build, 1, #game.EngineVersion) == game.EngineVersion, "the build id names the engine version")
	end)

	Test.Case("the editor reads a development build without a label, an export its label", function()
		local game = Application.GetGameVersion()
		if Application.IsEditor() then
			Test.Expect(game.Development, "editor play is a development build")
			Test.ExpectEqual(game.Label, "")
			Test.ExpectEqual(title(game), "FeatureTest 1.0.0 (dev)")
		else
			Test.Expect(not game.Development, "an exported game is no development build")
			Test.ExpectEqual(game.Label, "FeatureTest")
			Test.ExpectEqual(title(game), "FeatureTest 1.0.0 (FeatureTest)")
		end
	end)
end)
