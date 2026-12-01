--!strict
-- Terrain for islands in every run mode (M54; Docs/Decisions/0074-m54-terrain-for-islands.md decision 3M; Skerries' S05;
-- TerrainIslands.jsonl, IdSeed 5101). TerrainIslands.scene's Island is a 64 m Terrain 2 over a heightfield of format 2 (its
-- hole) and two splat maps, its six layers grass; sand (Surface "sand", Friction 0.35, Restitution 0.05); dirt; moss; rock
-- (Surface "rock", Friction 1, Restitution 0.1, Triplanar: a cliff drawn from the side past its TriplanarSlope of 40
-- degrees, painted through SplatMap2); and snow on the cliff's top; it casts shadows with a ShadowLodOffset of 1. Its
-- TerrainCollider's friction is 0.6, which the unnamed layers keep. A sand strip along Z at x = 6 and a rock strip at x = -6
-- cross it; a hole at (-18, 0, 0) opens over a mesh cave whose collar covers the hole's stepped edge. The Walker (its
-- IslandWalker behaviour, moved by MoveX) walks west from x = 12 across the strips and the dirt round the hole, over the
-- collar and through the hole onto the cave floor; the Buggy brakes on each strip. Each case starts from a fresh load of
-- the scene (Isolation "Case").
local Support = require("../Api/Support")

local SAND = vector.create(6, 0, 0)
local ROCK = vector.create(-6, 0, 0)
local GRASS = vector.create(12, 0, 0)
local DIRT = vector.create(-18, 0, -3.5)
local MOSS = vector.create(-18, 0, -20)
local SNOW = vector.create(18, 0, 18)
local HOLE = vector.create(-18, 0, 0)
local OFF_ISLAND = vector.create(40, 0, 0)

local function find(path: string): Entity
	local entity = Scene.FindByPath(path)
	assert(entity, `{path} is in the scene`)
	return entity
end

local function island(): Terrain
	return find("/Island").Terrain :: Terrain
end

-- A ground's key: "<layer>" for an unnamed terrain layer, "<layer>:<name>" for a named one (1-based layers).
local function key(surface: SurfaceInfo): string
	return if surface.Name ~= nil then `{surface.Layer}:{surface.Name}` else tostring(surface.Layer)
end

return Test.Suite("TerrainIslands", function()
	Test.Case("the island's Terrain 2 fields and its six layers hold their authored values", function()
		local terrain = island()
		Test.Expect(terrain.Heightfield ~= nil, "the holed heightfield loads")
		Test.Expect(terrain.SplatMap ~= nil and terrain.SplatMap2 ~= nil, "terrain.edit made both splat maps")
		Test.ExpectEqual(terrain.CastShadows, true)
		Test.ExpectEqual(terrain.ShadowLodOffset, 1)
		Test.ExpectEqual(terrain.TriplanarSlope, 40)
		local layers = terrain.Layers
		Test.ExpectEqual(#layers, 6)
		Test.ExpectEqual(layers[2].Surface, "sand")
		Test.ExpectEqual(layers[2].Friction, Support.F32(0.35))
		Test.ExpectEqual(layers[2].Restitution, Support.F32(0.05))
		Test.ExpectEqual(layers[5].Surface, "rock")
		Test.ExpectEqual(layers[5].Friction, 1)
		Test.ExpectEqual(layers[5].Restitution, Support.F32(0.1))
		Test.ExpectEqual(layers[5].Triplanar, true, "the rock is drawn from the side on the cliff")
		for _, index in { 1, 3, 4, 6 } do
			Test.ExpectEqual(layers[index].Surface, "", `layer {index} keeps the collider's surface`)
			Test.ExpectEqual(layers[index].Triplanar, false, `layer {index} is drawn from above`)
		end
	end)

	Test.Case("SampleLayer names each cell's layer, and the hole has no height, normal or layer", function()
		local terrain = island()
		Test.ExpectEqual(terrain:SampleLayer(GRASS), 1, "grass")
		Test.ExpectEqual(terrain:SampleLayer(SAND), 2, "the sand strip")
		Test.ExpectEqual(terrain:SampleLayer(DIRT), 3, "the dirt round the hole")
		Test.ExpectEqual(terrain:SampleLayer(MOSS), 4, "the moss")
		Test.ExpectEqual(terrain:SampleLayer(ROCK), 5, "the rock strip, weighed by SplatMap2")
		Test.ExpectEqual(terrain:SampleLayer(SNOW), 6, "the snow on the cliff's top, weighed by SplatMap2")
		Test.ExpectNear(terrain:SampleHeight(SAND) :: number, 0, 1e-4, "the strips lie on the flat ground")
		Test.Expect((terrain:SampleHeight(SNOW) :: number) > 6, "the cliff rises")
		Test.ExpectEqual(terrain:SampleHeight(HOLE), nil, "no surface over the hole")
		Test.ExpectEqual(terrain:SampleNormal(HOLE), nil, "no normal over the hole")
		Test.ExpectEqual(terrain:SampleLayer(HOLE), nil, "no layer over the hole")
		Test.ExpectEqual(terrain:SampleLayer(OFF_ISLAND), nil, "no layer off the island")
	end)

	Test.Case("Physics.GetSurface with a point reads the surface of the cell under it", function()
		local entity = find("/Island")
		local sand = Physics.GetSurface(entity, SAND)
		assert(sand, "the sand strip has a surface")
		Test.ExpectEqual(sand.Layer, 2)
		Test.ExpectEqual(sand.Name, "sand")
		Test.ExpectEqual(sand.Friction, Support.F32(0.35))
		Test.ExpectEqual(sand.Restitution, Support.F32(0.05))
		local rock = Physics.GetSurface(entity, ROCK)
		assert(rock, "the rock strip has a surface")
		Test.ExpectEqual(rock.Layer, 5)
		Test.ExpectEqual(rock.Name, "rock")
		Test.ExpectEqual(rock.Friction, 1)
		Test.ExpectEqual(rock.Restitution, Support.F32(0.1))
		local grass = Physics.GetSurface(entity, GRASS)
		assert(grass, "the grass has a surface")
		Test.ExpectEqual(grass.Layer, 1, "an unnamed layer is still named by its number")
		Test.ExpectEqual(grass.Name, nil)
		Test.ExpectEqual(grass.Friction, Support.F32(0.6), "an unnamed layer keeps the collider's friction")
		local collider = Physics.GetSurface(entity)
		assert(collider, "the collider has a surface")
		Test.ExpectEqual(collider.Layer, nil, "without a point, the collider's surface")
		Test.ExpectEqual(collider.Friction, Support.F32(0.6))
		Test.ExpectEqual(Physics.GetSurface(entity, HOLE), nil, "no surface over the hole")
		Test.ExpectEqual(Physics.GetSurface(entity, OFF_ISLAND), nil, "no surface off the island")
	end)

	Test.Case("the walker's ground names each layer it crosses, and the hole drops it onto the cave floor", function()
		local walker = find("/Walker")
		local character = walker.CharacterController :: CharacterController
		local ground = find("/Island")
		local floor = find("/Cave/Floor")
		local state = walker:GetScript("IslandWalker")
		Test.WaitUntil(function(): boolean
			return character:IsGrounded()
		end, 64)
		-- The keys of the terrain cells underfoot in the order the walk meets them, each run of one key once.
		local seen: { string } = {}
		local landed = false
		Test.InjectKey("A", "Down")
		for _ = 1, 768 do
			Test.WaitTicks(1)
			local surface = character:GetGroundSurface()
			local collider = character:GetGroundCollider()
			if surface ~= nil and collider == ground then
				local current = key(surface)
				if seen[#seen] ~= current then
					table.insert(seen, current)
				end
			elseif surface ~= nil and collider == floor then
				Test.ExpectEqual(surface.Layer, nil, "the cave floor is no terrain layer")
				Test.ExpectEqual(surface.Name, nil)
				landed = true
				break
			end
		end
		Test.InjectKey("A", "Up")
		Test.Expect(landed, `the walker fell through the hole onto the cave floor (at {walker.Transform.WorldPosition})`)
		Test.Expect(walker.Transform.WorldPosition.y < -3.5, "the cave floor lies 4 m under the island")
		local function first(wanted: string): number
			return table.find(seen, wanted) or math.huge
		end
		local order = table.concat(seen, ", ")
		Test.ExpectEqual(seen[1], "1", `the walk starts on grass ({order})`)
		Test.Expect(first("2:sand") < first("5:rock") and first("5:rock") < first("3"), `sand, then rock, then dirt ({order})`)
		Test.Expect(first("3") < math.huge, `the dirt round the hole ({order})`)
		Test.Expect(state.SandSteps > 0 and state.RockSteps > 0 and state.OtherSteps > 0, "the footsteps named the sand and the rock")
	end, { TimeoutTicks = 900 })

	Test.Case("the buggy stops shorter on the rock strip than on the sand strip, its wheels reading each strip's surface", function()
		local entity = find("/Buggy")
		local buggy = entity.WheeledVehicle :: WheeledVehicle
		local rear = find("/Buggy/RL").VehicleWheel :: VehicleWheel
		local function stop(x: number, name: string): number
			entity.Transform:Teleport(vector.create(x, 0.72, 24))
			Test.WaitTicks(64)
			local surface = rear:GetContactSurface()
			assert(surface, `the rear wheel touches the {name}`)
			Test.ExpectEqual(surface.Name, name)
			Test.ExpectEqual(surface.Layer, if name == "sand" then 2 else 5)
			local body = entity.RigidBody :: RigidBody
			body:SetLinearVelocity(entity.Transform:Forward() * 12)
			buggy.Brake = 1
			local start = entity.Transform.WorldPosition
			Test.WaitUntil(function(): boolean
				return math.abs(buggy:GetSpeed()) < 0.1
			end, 640)
			buggy.Brake = 0
			return vector.magnitude(entity.Transform.WorldPosition - start)
		end
		local sand = stop(6, "sand")
		local rock = stop(-6, "rock")
		Test.Expect(rock < sand * 0.8, `the rock strip stops it in {rock} m, the sand strip in {sand} m`)
	end, { TimeoutTicks = 1100 })
end)
