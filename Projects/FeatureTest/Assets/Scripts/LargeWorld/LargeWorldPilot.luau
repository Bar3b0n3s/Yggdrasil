--!strict
-- LargeWorld.scene's aircraft (M68; Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3O; LargeWorld.jsonl, IdSeed
-- 6501): the cockpit rig's scripted root path, 21.2 km out. Each fixed step it flies the aircraft Speed metres a second
-- along -Z with its children, the cockpit eye (the primary camera) and the panel 0.7 m before it, and MoveX slides it along
-- X at SideSpeed, which LargeWorld.replay's recorded input does (LargeWorldReplay.jsonl, IdSeed 6502). The aircraft is never
-- turned, so the flight moves its children rigidly.
export type LargeWorldPilot = ScriptInstance & {
	Speed: number,
	SideSpeed: number,
}

local LargeWorldPilot = {}

LargeWorldPilot.Fields = {
	Speed = Field.Number(31.25, { Min = 0, Max = 200, Tooltip = "Metres per second along -Z" }),
	SideSpeed = Field.Number(8, { Min = 0, Max = 50, Tooltip = "Metres per second along X under MoveX" }),
}

function LargeWorldPilot.OnFixedUpdate(self: LargeWorldPilot, dt: number)
	local transform = self.Entity.Transform
	local side = Input.GetAxis("MoveX") * self.SideSpeed
	transform.Translation = transform.Translation + vector.create(side * dt, 0, -self.Speed * dt)
end

return Script.Define("LargeWorldPilot", LargeWorldPilot)
