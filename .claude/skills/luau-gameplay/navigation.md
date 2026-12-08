# Navigation in scripts

A reference page of the `luau-gameplay` skill (`skills/luau-gameplay`): the `Navigation` module, which queries the play session's baked navigation mesh so enemies path around walls, up ramps and away from hazards. The signatures are in `reference/ScriptAPI` (section `Navigation`); how a scene declares and bakes its mesh is `skills/game-building/navigation`.

**What it reads.** The mesh `navigation_bake` baked for the scene's `Navigation` component, one per agent type (`"Small"`, `"Large"`, ...: the names of its `AgentTypes`). The session builds it when it loads the scene, and again at `Scene.Load` and `Scene.Reload`. A scene without a baked mesh (no component, never baked, or a mesh that does not load: `NAV_MESH_NOT_BAKED`) finds nothing: every query returns nil. The bake's components (`Navigation`, `NavModifier`, `NavLink`) are not visible to scripts, and there are no run-time rebakes; the crowd's `NavAgent` and `NavObstacle` are (below).

**The queries,** each taking an optional agent type name (default: the component's first agent type; an unknown name raises) and, last, optional `NavigationQueryOptions` (below):
- `Navigation.FindPath(from, to, agent?, options?)` returns four values: the path's corners, a `{vector}` from `from`'s point on the mesh to `to`'s, whether it reaches `to`, the off-mesh links it crosses (nil when none) and whether a cap cut it. The crossings are each `{Corner, Link, Kind}`, `path[Corner]` where the link starts, `path[Corner + 1]` where it ends, `Link` the `NavLink`'s entity and `Kind` its `Kind` ("Jump", "Leap", "Drop"). A link of a world's `SubScene` island, which the world's bake joins, names the id its placement under the anchor gives it: an entity that exists only while the island is loaded, so `Scene.FindByID` finds nothing for it otherwise. The engine moves nothing across a link: when an agent reaches `path[Corner]`, the script plays the leap to `path[Corner + 1]` (an arc, an animation) and walks on. A goal the agent cannot reach (an island, a platform without a ramp) gives the partial path to the reachable point closest to it and `false`; an end more than 2 m from the mesh gives `nil, false`. At most 256 corners: a longer path is cut there. The search also has limits: it visits the polygons of a tiled mesh it can reach (at most 65,535; 8,192 on a mesh baked before engine 0.10.0) and keeps a corridor of at most 4,096, so a search that runs out ends at the polygon nearest the goal it reached, and a longer corridor where it is cut. A cut path is reported as not reaching its goal and as cut (the fourth value true): walk it and plan on from its end. An unreachable goal is not cut (false, false): it never gets nearer. With `AroundObstacles` the path goes round the crowd's obstacles (below).
- `Navigation.ClosestPoint(position, maxDistance?, agent?, options?)` returns the surface point nearest to `position` within `maxDistance` metres (default 2), or nil: snap a spawn or a click to the floor an agent can stand on.
- `Navigation.Raycast(from, to, agent?, options?)` walks straight along the surface from `from`'s point toward `to`: `{Clear, Point, Normal, Fraction}`, `Clear` when nothing blocks the walk, else `Point` where it stops (at the agent's clearance from the wall) and the wall's horizontal `Normal`. Use it to tell whether an agent can walk straight to its target, or to skip corners of a path; it is not a line of sight (`Physics.Raycast` is).
- `Navigation.RandomPoint(center?, radius?, agent?, generator?, options?)` returns a random point of the surface, uniform over its area: anywhere, or within `radius` metres of `center` on floor reachable from it by walking, never across an off-mesh link (wandering, spawn spots; an agent that should leap while it wanders draws its own points beyond the link and paths to them). It draws from `generator` (a `Random.New` stream) or, without one, the session's `Random` stream, like `Random.Number`.
- `Navigation.GetAgentTypes()` lists the mesh's agent types in order, each `{Name, Radius, Height, MaxSlope, MaxStep}` as baked (empty without a mesh): size an agent's capsule or pick a type by its step.
- **The tide.** `options = {MinY = y}` (every query) keeps it above the height `y`: no polygon whose surface dips below it and no link whose lower end does is entered, so no point or corner returned lies below it. Pass the water line each tick, and crabs never path into the sea. A polygon counts by its lowest point, so on a slope give the bake a `HeightBands` `NavModifier` box over the beach, which cuts its polygons along 0.25 m height contours.

**Determinism.** The queries read only the baked mesh, their arguments and, with `AroundObstacles`, the scene's obstacles, and keep no state, so the same calls give the same results in every configuration: call them from `OnFixedUpdate` and a replay of agents following paths verifies at one hash in Debug, Release and Dist. `RandomPoint` without a generator advances the session's stream, which the state hash covers. Re-plan a few times a second rather than every step: 150 agents each finding a path every 24 fixed steps, with their scripts, took about 1.7 ms per step in a Release editor, a ninth of a 64 Hz step (`Perf.py`'s navigation case). The crowd is deterministic too: its avoidance uses tick-start values in canonical order, so a replay of a herd verifies at one hash in every configuration.

A chaser that finds a path to its target every 20 fixed steps (three times a second at 60 Hz) and walks its corners:

```luau path=Assets/Scripts/Chaser.luau
--!strict
export type Chaser = ScriptInstance & {
	Target: Entity?,
	Agent: string,
	Speed: number,
	Ticks: number,
	Corners: { vector }?,
	Next: number,
}

local Chaser = {}

Chaser.Fields = {
	Target = Field.Entity(),
	Agent = Field.String("Small"),
	Speed = Field.Number(3, { Min = 0 }),
}

function Chaser.OnCreate(self: Chaser)
	self.Ticks = 0
	self.Corners = nil
	self.Next = 2
end

function Chaser.OnFixedUpdate(self: Chaser, dt: number)
	local target = self.Target
	if target == nil then
		return
	end
	if self.Ticks % 20 == 0 then
		-- corners[1] is where the agent stands on the mesh: walk toward corners[2] first.
		self.Corners = Navigation.FindPath(self.Entity.Transform.Translation, target.Transform.Translation, self.Agent)
		self.Next = 2
	end
	self.Ticks += 1
	local corners = self.Corners
	if corners == nil or self.Next > #corners then
		return
	end
	local position = self.Entity.Transform.Translation
	local goal = corners[self.Next]
	local distance = vector.magnitude(goal - position)
	local step = self.Speed * dt
	if distance <= step then
		self.Entity.Transform.Translation = goal
		self.Next += 1
	else
		self.Entity.Transform.Translation = position + (goal - position) * (step / distance)
	end
end

return Script.Define("Chaser", Chaser)
```

**The crowd** (M62). A `NavAgent` makes its entity an agent of the crowd, and a `NavObstacle` (a `Cylinder` or a `Box` centred on the entity) something every agent avoids; neither changes the mesh. A script steers its agent by writing `NavAgent.DesiredVelocity` each fixed step, toward its path's next corner; the engine follows no path itself. Each step, after the scripts and the animation, the engine gives every agent the velocity nearest its desired one (within `MaxSpeed` and `MaxAcceleration`) that keeps it clear of its 10 nearest neighbours and the obstacles, moves it by its `Move`, and writes `Velocity` (read only):
- `Engine` slides the entity along its `AgentType`'s mesh, walls included, standing it on the surface and never below `MinY` (a crab above the tide); it never turns it (face a child model along `Velocity`) and never crosses an off-mesh link.
- `Character` hands the velocity to the entity's `CharacterController` as its walk, so the character climbs, falls and rides decks as usual; never call `Move` on it too.
- `Report` moves nothing and only writes `Velocity`: set it while the script moves the agent itself, during a leap across a link or a swim, then set it back.

Every agent avoids every other, whatever its agent type. Of two agents apart, the lower `Priority` takes the whole avoidance and equals take half each; one with `Avoidance` false walks straight and the others make way. An obstacle's velocity is its body's or character's, so a walking cartographer with a `Cylinder` obstacle is avoided ahead of where it is; a `Box` (a parked vehicle) is avoided as standing still. The world pause holds the crowd. A herd goat that plans round the parked buggy and steers toward each corner:

```luau path=Assets/Scripts/Goat.luau
--!strict
export type Goat = ScriptInstance & {
	Goal: vector,
	Ticks: number,
	Corners: { vector }?,
	Next: number,
}

local Goat = {}

Goat.Fields = {
	Goal = Field.Vector(vector.zero),
}

local AROUND: NavigationQueryOptions = { AroundObstacles = true }

function Goat.OnCreate(self: Goat)
	self.Ticks = 0
	self.Corners = nil
	self.Next = 2
end

function Goat.OnFixedUpdate(self: Goat, _dt: number)
	local agent = self.Entity.NavAgent
	if agent == nil then
		return
	end
	local position = self.Entity.Transform.WorldPosition
	if self.Ticks % 30 == 0 then
		-- A cut path (the fourth value) ends short of the goal: walking it, the next plan goes on from its end.
		self.Corners = Navigation.FindPath(position, self.Goal, "Goat", AROUND)
		self.Next = 2
	end
	self.Ticks += 1
	local corners = self.Corners
	if corners == nil or self.Next > #corners then
		agent.DesiredVelocity = vector.zero
		return
	end
	local toward = corners[self.Next] - position
	toward = vector.create(toward.x, 0, toward.z)
	local distance = vector.magnitude(toward)
	if distance < 0.3 then
		self.Next += 1
		return
	end
	agent.DesiredVelocity = toward * (agent.MaxSpeed / distance)
end

return Script.Define("Goat", Goat)
```

**Obstacles in paths.** `FindPath(from, to, agent, {AroundObstacles = true})` goes round the scene's `NavObstacle`s: each straight leg across an obstacle (grown by the agent type's radius) takes the shorter way round it whose corners are on the mesh and whose legs are clear, also from a start or to a goal right beside it. An obstacle that closes the only way (a buggy on a ledge) leaves the path across it, where the crowd stops the agents at it: the mesh is never carved. Beside a cylinder, a leg whose two ends lie on one side of it, and the leg from an end right beside it, may cut into it by up to about 8 % of its radius; the crowd keeps agents out, so steer agents through `NavAgent` rather than walking a path's corners yourself. Re-plan a few times a second, since obstacles move.

**Seeing it.** `engine_call {method: "viewport.setOptions", params: {navMesh: true}}` draws the baked mesh's polygon edges in the scene view, one colour per agent type, and `viewport_screenshot {annotate: {navMesh: true}}` draws them into a capture, in edit and play alike, with each agent's circle and its `Velocity` over a second (green) and each obstacle's outline (red).
