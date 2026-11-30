--!strict
-- Foliage in every run mode (M49; Docs/Decisions/0068-m49-scatter.md decision 3M; Foliage.jsonl, IdSeed 4601).
-- Foliage.scene's Island is a 96 m terrain at (-48, 0, -48) whose hill (around (30, 0)) and grove (beyond z = -20, its second
-- splat layer) terrain.edit made. Its Foliage, on the Track layer, holds four layers that foliage.edit placed with every
-- tool: grass (cones without shadows that fade out before 30 m, filled, then snapped back onto a resculpted mound), pines
-- (LodTree's levels and wind, a capsule trunk each, filled in the grove and thinned by Erase, two placed at (-8, 20) and
-- (4, 23)), rocks (LodRock, their level 0 triangles as colliders, painted on the hill, three placed round a hollow at
-- (12, 30)) and pebbles (Pebble.gltf, imported with a CullDistance of 40 m, a box each, filled in the grove). The Walker
-- (ForestWalker.luau) walks with MoveX and MoveY, the Ball falls into the rocks' hollow, and FarPebble, a pebble renderer
-- 55 m from the camera without a RenderDistance, takes its model's 40 m. Where the game view renders (the exported Release
-- and Dist runs, headless) it draws the scatter. Each case starts the scene afresh (Isolation "Case").
local Support = require("../Api/Support")

-- The fixed steps in a second of world time (64 in FeatureTest).
local function TicksPerSecond(): number
	return math.round(1 / Time.GetFixedDeltaTime())
end

local function IslandFoliage(): Foliage
	local foliage = Support.Find("Island").Foliage
	assert(foliage, "the Island has a Foliage")
	return foliage
end

return Test.Suite("Foliage", function()
	Test.Case("the Island's Foliage holds its four layers, and every Foliage field reads and writes through the proxy", function()
		local foliage = IslandFoliage()
		local layers = foliage.Layers
		Test.ExpectEqual(#layers, 4)
		Test.ExpectEqual(layers[1].Collider, "None", "grass has no collider")
		Test.ExpectEqual(layers[1].CastShadows, false, "grass casts no shadow")
		Test.ExpectEqual(layers[1].CullDistance, 30)
		Test.ExpectEqual(layers[2].Collider, "Capsule", "a pine's trunk is a capsule")
		Test.ExpectEqual(layers[2].ColliderRadius, Support.F32(0.2))
		Test.ExpectEqual(layers[3].Collider, "Mesh", "a rock collides with its level 0 triangles")
		Test.ExpectEqual(layers[3].SinkDepth, Support.F32(0.15))
		Test.ExpectEqual(layers[4].Collider, "Box", "a pebble is a box")
		Test.ExpectEqual(layers[4].CullDistance, 0, "the pebbles take their model's draw distance")
		Test.ExpectEqual(#layers[4].LayerDensities, 2)

		-- The layers as one list: a field of one layer written, read back; a seventeenth layer refused.
		layers[2].ColliderRadius = 0.5
		layers[2].Spacing = 7
		foliage.Layers = layers
		Test.ExpectEqual(foliage.Layers[2].ColliderRadius, 0.5)
		Test.ExpectEqual(foliage.Layers[2].Spacing, 7)
		local many = {}
		for _ = 1, 17 do
			table.insert(many, layers[1])
		end
		Test.Expect(not pcall(function()
			foliage.Layers = many
		end), "a seventeenth layer is refused")
		Test.ExpectEqual(#foliage.Layers, 4, "a refused list keeps the layers")

		local instances = foliage.Instances
		Test.Expect(instances ~= nil, "foliage.edit's first edit assigned the instances")
		Test.ExpectEqual(Support.RoundTrip(foliage, "Instances", nil), instances)
		Test.ExpectEqual(Support.RoundTrip(foliage, "CollisionLayer", "Default"), "Track")
		Test.ExpectEqual(Support.RoundTrip(foliage, "Friction", 0.25), Support.F32(0.7))
		Test.ExpectEqual(Support.RoundTrip(foliage, "Restitution", 0.5), Support.F32(0.1))
		Test.Expect(not pcall(function()
			foliage.Restitution = 2
		end), "a Restitution above 1 is refused")
		Test.ExpectEqual(foliage.Restitution, 0.5, "a refused Restitution keeps the field")
		Test.Expect(not pcall(function()
			foliage.Friction = -1
		end), "a negative Friction is refused")
	end)

	Test.Case("a ray along the walker's path hits the first pine trunk and names the Island", function()
		Test.WaitTicks(1)
		local island = Support.Find("Island")
		local hit = Physics.Raycast(vector.create(-12, 1, 20), vector.create(1, 0, 0), 10)
		Test.Expect(hit ~= nil, "the ray meets the trunk the Foliage placed at (-8, 20)")
		if hit == nil then
			return
		end
		Test.Expect(hit.Entity == island and hit.Body == island, "a hit on a foliage body names the Foliage's entity")
		-- The trunk's capsule is 0.2 m times the instance's scale (1 to 1.25) about x = -8.
		Test.Expect(hit.Distance > 3.7 and hit.Distance < 3.81, `the trunk's surface ({hit.Distance} m)`)
		Test.ExpectNear(hit.Normal, vector.create(-1, 0, 0), 1e-3, "head on")
	end)

	Test.Case("a pine trunk stops the walker", function()
		local walker = Support.Find("Walker")
		Test.WaitTicks(8)
		Test.InjectKey("D", "Down")
		Test.WaitTicks(3 * TicksPerSecond())
		local at = walker.Transform.WorldPosition
		-- Its 0.3 m radius against the trunk's 0.2 to 0.25 m about x = -8.
		Test.Expect(at.x > -8.6 and at.x < -8.45, `the walker stands against the trunk ({at.x})`)
		Test.ExpectNear(at.z, 20, 0.01, "head on, it does not slide round the trunk")
		Test.Expect((walker.CharacterController :: CharacterController):IsGrounded(), "it stands on the terrain")
		Test.InjectKey("D", "Up")
	end)

	Test.Case("the ball dropped into the hollow of three rocks rests on them, above the ground", function()
		local ball = Support.Find("Ball")
		Test.WaitTicks(4 * TicksPerSecond())
		local at = ball.Transform.WorldPosition
		-- On the flat ground its centre would be 0.5 m up; in the hollow it rests on the three rocks' sides.
		Test.Expect(at.y > 1.1 and at.y < 2.2, `the ball rests on the rocks ({at.y} m up)`)
		Test.Expect(math.abs(at.x - 12) < 0.4 and math.abs(at.z - 30) < 0.4, `it stays in the hollow ({at.x}, {at.z})`)
		local body = ball.RigidBody :: RigidBody
		Test.ExpectNear(body:GetLinearVelocity(), vector.zero, 0.05, "it is at rest")
	end)

	Test.Case("where the game view renders, it draws part of the scatter and culls the far pebble by its model's distance", function()
		Test.WaitTicks(4)
		local stats = Application.GetStats()
		if stats.RenderAvailable then
			Test.Expect(stats.FoliageInstances > 1000, `the frame holds the scatter ({stats.FoliageInstances} instances)`)
			Test.Expect(stats.FoliageInstancesVisible > 0 and stats.FoliageInstancesVisible < stats.FoliageInstances,
				`the view draws part of it ({stats.FoliageInstancesVisible} of {stats.FoliageInstances})`)
			Test.Expect(stats.DistanceCulledMeshes > 0, "the far pebble and the far grass are culled by their draw distance")
		else
			Test.ExpectEqual(stats.FoliageInstances, 0, "nothing is drawn without a renderer")
			Test.ExpectEqual(stats.FoliageInstancesVisible, 0)
		end
	end)
end)
