--!strict
-- NavigationLinks.scene's guide (M51; Docs/Decisions/0070-m51-tiled-navigation.md decision 3L): the autopilot the goat
-- (LinkGoat.luau) follows. NavigationLinks.replay's planned input moves it, MoveX along +X and MoveY along -Z, over the
-- terraces at the height of the one below it, so the goat's path, its drop and its leap depend on that input; without
-- input it stands still beside the goat.
export type LinkGuide = ScriptInstance

local SPEED = 8 -- metres per second at full input

local LinkGuide = {}

local function terraceHeight(x: number): number
	if x < -20 then
		return 0
	elseif x < 20 then
		return 2
	end
	return 4
end

function LinkGuide.OnFixedUpdate(self: LinkGuide, dt: number)
	local move = vector.create(Input.GetAxis("MoveX"), 0, -Input.GetAxis("MoveY"))
	if move ~= vector.zero then
		local transform = self.Entity.Transform
		local position = transform.Translation + move * (SPEED * dt)
		transform.Translation = vector.create(position.x, terraceHeight(position.x), position.z)
	end
end

return Script.Define("LinkGuide", LinkGuide)
