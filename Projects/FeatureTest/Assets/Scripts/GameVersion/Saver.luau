--!strict
-- GameVersion.scene's saver (M71, Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decisions 3G and 3K;
-- GameVersionReplay.jsonl, IdSeed 6804): Fire saves the game's version (Application.GetGameVersion's Version, Label,
-- Development and EngineVersion, never Build) into SaveData and shows it in the Readout's UiText, both hashed, as a game
-- records the version that wrote a save. GameVersion.replay's playbacks present the recorded version, so the replay
-- verifies at one hash in the editor and in every export, and after an Export.Version bump.
export type VersionSaver = ScriptInstance & {
	Saves: number,
	Readout: Entity?,
}

local VersionSaver = {}

function VersionSaver.OnCreate(self: VersionSaver)
	self.Saves = 0
end

function VersionSaver.OnStart(self: VersionSaver)
	self.Readout = Scene.FindByPath("/Hud/Readout")
end

function VersionSaver.OnFixedUpdate(self: VersionSaver, dt: number)
	if not Input.IsActionPressed("Fire") then
		return
	end
	local version = Application.GetGameVersion()
	local saved = `{version.Version}|{version.Label}|{if version.Development then "dev" else "release"}|{version.EngineVersion}`
	SaveData.Set("GameVersion", saved)
	self.Saves += 1
	local readout = self.Readout
	if readout then
		local text = readout.UiText :: UiText
		text.Text = saved
	end
end

return Script.Define("VersionSaver", VersionSaver)
