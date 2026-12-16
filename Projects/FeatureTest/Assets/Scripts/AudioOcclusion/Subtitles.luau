--!strict
-- AudioOcclusion.scene's subtitles (M72; ADR 0096 decision 3K; AudioOcclusion.jsonl, IdSeed 6901): every fixed step it
-- reads how audible TalkerA is at the listener (Audio.GetAudibility: the simulation's transforms and the physics world, so
-- the same in every configuration, the listener being the walker moved in the fixed step) and shows the line in full,
-- faded, as "[muffled voices]" or not at all. The UiText is scene state, so the state hash and the replay follow it.
export type Subtitles = ScriptInstance & {
	State: string,
	Speaker: Entity?,
}

local FULL = 0.5
local FADED = 0.15
local MUFFLED = 0.02
local LINE = "The ninth bell rings at nine."

local Subtitles = {}

Subtitles.Fields = {}

function Subtitles.OnStart(self: Subtitles)
	self.State = ""
	self.Speaker = Scene.FindByName("TalkerA")
end

function Subtitles.OnFixedUpdate(self: Subtitles)
	local speaker = self.Speaker
	if speaker == nil then
		return
	end
	local audibility = Audio.GetAudibility(speaker)
	local state = if audibility >= FULL then "Full" elseif audibility >= FADED then "Faded" elseif audibility > MUFFLED then "Muffled" else "None"
	if state == self.State then
		return
	end
	self.State = state
	local text = self.Entity.UiText :: UiText
	if state == "Full" then
		text.Text = LINE
	elseif state == "Faded" then
		text.Text = "(faint) " .. LINE
	elseif state == "Muffled" then
		text.Text = "[muffled voices]"
	else
		text.Text = ""
	end
end

return Script.Define("Subtitles", Subtitles)
