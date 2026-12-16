--!strict
-- The lens of Fingerprints.scene's recordings (M71, Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision
-- 3K; FingerprintsReplay.jsonl, IdSeed 6803): Fire nudges PropA 1 cm along X, and every fixed step the lens writes PropA's
-- and PropB's pose fingerprints (Scene.GetFingerprints, Body Pose) into the Readout's UiText, whose Text the state hash
-- holds, so Fingerprints.replay and FingerprintsExact.replay depend on that input and fail without it.
export type FingerprintLens = ScriptInstance & {
	Nudges: number,
	Props: { Entity },
	Readout: Entity?,
}

local FingerprintLens = {}

function FingerprintLens.OnCreate(self: FingerprintLens)
	self.Nudges = 0
	self.Props = {}
end

function FingerprintLens.OnStart(self: FingerprintLens)
	local propA = Scene.FindByPath("/PropA")
	local propB = Scene.FindByPath("/PropB")
	assert(propA and propB, "Fingerprints.scene has PropA and PropB")
	self.Props = { propA, propB }
	self.Readout = Scene.FindByPath("/Hud/Readout")
end

function FingerprintLens.OnFixedUpdate(self: FingerprintLens, dt: number)
	if Input.IsActionPressed("Fire") then
		local transform = self.Props[1].Transform
		transform.Translation += vector.create(0.01, 0, 0)
		self.Nudges += 1
	end
	local readout = self.Readout
	if readout then
		local prints = Scene.GetFingerprints(self.Props, { Body = "Pose" })
		local text = readout.UiText :: UiText
		text.Text = `{prints[1]} {prints[2]}`
	end
end

return Script.Define("FingerprintLens", FingerprintLens)
