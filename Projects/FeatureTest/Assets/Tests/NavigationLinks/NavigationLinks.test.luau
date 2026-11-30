--!strict
-- NavigationLinks.scene (M51; Docs/Decisions/0070-m51-tiled-navigation.md decisions 3D to 3G and 3L): three terraces 2 m
-- apart in height across the four 64 m tiles that meet at the origin (0.25 m cells), a beach sloping 10 degrees into the
-- sea under a HeightBands NavModifier on the low terrace's +Z side, a bidirectional Leap for every agent type from the low
-- terrace to the middle one and a one-way Drop for the Goat alone from the high terrace to the middle one, under a
-- Navigation component of two agent types, Goat (0.35 m, 0.4 m steps) and Crab (0.2 m, 0.2 m steps); navigation.bake
-- baked it (NavigationLinks.jsonl, IdSeed 4801). The scene holds every NavLink field at a non-default value (gate 1) and
-- the HeightBands kind (gate 1b); the cases call GetAgentTypes and every query with MinY (gate 2).
-- NavigationLinksReplay.jsonl (IdSeed 4802) adds the guide and the goat that NavigationLinks.replay records.
local TIDE = -0.75
local HIGH = vector.create(40, 4, 0)
local LOW = vector.create(-40, 0, 0)

return Test.Suite("NavigationLinks", function()
	Test.Case("the committed bake loads as a NavMesh", function()
		local mesh = Assets.Load("Assets/Navigation/Scenes/NavigationLinks.navmesh")
		assert(mesh, "the scene's bake is committed")
		Test.ExpectEqual(Assets.GetType(mesh), "NavMesh")
	end)

	Test.Case("GetAgentTypes lists the Goat and the Crab as baked", function()
		local types = Navigation.GetAgentTypes()
		Test.ExpectEqual(#types, 2)
		Test.ExpectEqual(types[1].Name, "Goat")
		Test.ExpectNear(types[1].Radius, 0.35, 1e-6)
		Test.ExpectNear(types[1].Height, 1.2, 1e-6)
		Test.ExpectNear(types[1].MaxSlope, 42, 1e-6)
		Test.ExpectNear(types[1].MaxStep, 0.4, 1e-6)
		Test.ExpectEqual(types[2].Name, "Crab")
		Test.ExpectNear(types[2].Radius, 0.2, 1e-6)
		Test.ExpectNear(types[2].MaxStep, 0.2, 1e-6)
	end)

	Test.Case("a Goat paths across the tiles, dropping then leaping, and each crossing names its link", function()
		local path, complete, crossings = Navigation.FindPath(HIGH, LOW, "Goat")
		assert(path and crossings, "both ends are on the mesh and the path crosses links")
		Test.ExpectEqual(complete, true)
		Test.ExpectEqual(#crossings, 2)
		local drop, leap = crossings[1], crossings[2]
		Test.ExpectEqual(drop.Kind, "Drop")
		Test.ExpectEqual(drop.Link, Scene.FindByName("Drop"))
		Test.ExpectEqual(leap.Kind, "Leap")
		Test.ExpectEqual(leap.Link, Scene.FindByName("Leap"))
		Test.Expect(drop.Corner < leap.Corner, "the crossings are in path order")
		Test.Expect(path[drop.Corner].x > 20 and path[drop.Corner + 1].x < 20, "the drop goes down the high ledge")
		Test.Expect(path[leap.Corner].x > -20 and path[leap.Corner + 1].x < -20, "the leap goes down the low ledge")
		local east, west = false, false
		for _, corner in path do
			east = east or corner.x > 0
			west = west or corner.x < 0
		end
		Test.Expect(east and west, "the path crosses the tile border x = 0")
	end)

	Test.Case("no link serves the Crab off the high terrace", function()
		local path, complete, crossings = Navigation.FindPath(HIGH, LOW, "Crab")
		assert(path, "both ends are on the Crab's mesh")
		Test.ExpectEqual(complete, false)
		Test.ExpectEqual(crossings, nil)
	end)

	Test.Case("the drop is never walked back", function()
		local path, complete, crossings = Navigation.FindPath(LOW, HIGH, "Goat")
		assert(path, "both ends are on the mesh")
		Test.ExpectEqual(complete, false)
		for _, crossing in crossings or {} do
			Test.Expect(crossing.Kind ~= "Drop", "only the leap is taken, up")
		end
	end)

	Test.Case("MinY keeps every query above the tide on the beach", function()
		local options: NavigationQueryOptions = { MinY = TIDE }
		local wet = vector.create(-40, -1.5, 38.5)
		local dry = vector.create(-40, 0, 20)
		local below = Navigation.ClosestPoint(wet, 2, "Goat")
		assert(below, "the wet sand is on the mesh without MinY")
		Test.Expect(below.y < TIDE, "the wet sand lies below the tide")
		local shore = Navigation.ClosestPoint(wet, 10, "Goat", options)
		assert(shore, "the shore above the tide is within 10 m")
		Test.Expect(shore.y >= TIDE, "the closest point lies above the tide")
		local path = Navigation.FindPath(dry, shore, "Goat", options)
		assert(path, "both ends are above the tide")
		for _, corner in path do
			Test.Expect(corner.y >= TIDE, "no corner lies below the tide")
		end
		local walk = Navigation.Raycast(dry, wet, "Goat", options)
		assert(walk, "the walk starts on the mesh")
		Test.ExpectEqual(walk.Clear, false)
		Test.Expect(walk.Point.y >= TIDE, "the walk stops above the tide")
		local generator = Random.New(4801)
		for _ = 1, 40 do
			local anywhere = Navigation.RandomPoint(nil, nil, "Goat", generator, options)
			local around = Navigation.RandomPoint(shore, 3, "Goat", generator, options)
			assert(anywhere and around, "the mesh above the tide has area")
			Test.Expect(anywhere.y >= TIDE and around.y >= TIDE, "no random point lies below the tide")
		end
	end)
end)
