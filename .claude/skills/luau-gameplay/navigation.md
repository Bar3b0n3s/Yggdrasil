# Navigation in scripts

A reference page of the `luau-gameplay` skill (`skills/luau-gameplay`): the `Navigation` module, which queries the play session's baked navigation mesh so enemies path around walls, up ramps and away from hazards. The signatures are in `reference/ScriptAPI` (section `Navigation`); how a scene declares and bakes its mesh is `skills/game-building/navigation`.

**What it reads.** The mesh `navigation_bake` baked for the scene's `Navigation` component, one per agent type (`"Small"`, `"Large"`, ...: the names of its `AgentTypes`). The session builds it when it loads the scene, and again at `Scene.Load` and `Scene.Reload`. A scene without a baked mesh (no component, never baked, or a mesh that does not load: `NAV_MESH_NOT_BAKED`) finds nothing: every query returns nil. The bake's components (`Navigation`, `NavModifier`, `NavLink`) are not visible to scripts, and there are no run-time rebakes; the crowd's `NavAgent` and `NavObstacle` are (below), and so are a door's `NavPassage` and an entity's `NavAccess` (below, "Doors").

**The queries,** each taking an optional agent type name (default: the component's first agent type; an unknown name raises) and, last, optional `NavigationQueryOptions` (below):
- `Navigation.FindPath(from, to, agent?, options?)` returns five values: the path's corners, a `{vector}` from `from`'s point on the mesh to `to`'s, whether it reaches `to`, the off-mesh links it crosses (nil when none), whether a cap cut it and the passages it crosses (nil when none; below, "Doors"). The crossings are each `{Corner, Link, Kind}`, `path[Corner]` where the link starts, `path[Corner + 1]` where it ends, `Link` the `NavLink`'s entity and `Kind` its `Kind` ("Jump", "Leap", "Drop"). A link of a world's `SubScene` island, which the world's bake joins, names the id its placement under the anchor gives it: an entity that exists only while the island is loaded, so `Scene.FindByID` finds nothing for it otherwise. The engine moves nothing across a link: when an agent reaches `path[Corner]`, the script plays the leap to `path[Corner + 1]` (an arc, an animation) and walks on. A goal the agent cannot reach (an island, a platform without a ramp) gives the partial path to the reachable point closest to it and `false`; an end more than 2 m from the mesh gives `nil, false`. At most 256 corners: a longer path is cut there. The search also has limits: it visits the polygons of a tiled mesh it can reach (at most 65,535; 8,192 on a mesh baked before engine 0.10.0) and keeps a corridor of at most 4,096, so a search that runs out ends at the polygon nearest the goal it reached, and a longer corridor where it is cut. A cut path is reported as not reaching its goal and as cut (the fourth value true): walk it and plan on from its end. An unreachable goal is not cut (false, false): it never gets nearer. With `AroundObstacles` the path goes round the crowd's obstacles (below).
- `Navigation.ClosestPoint(position, maxDistance?, agent?, options?)` returns the surface point nearest to `position` within `maxDistance` metres (default 2), or nil: snap a spawn or a click to the floor an agent can stand on.
- `Navigation.Raycast(from, to, agent?, options?)` walks straight along the surface from `from`'s point toward `to`: `{Clear, Point, Normal, Fraction}`, `Clear` when nothing blocks the walk, else `Point` where it stops (at the agent's clearance from the wall) and the wall's horizontal `Normal`. Use it to tell whether an agent can walk straight to its target, or to skip corners of a path; it is not a line of sight (`Physics.Raycast` is).
- `Navigation.RandomPoint(center?, radius?, agent?, generator?, options?)` returns a random point of the surface, uniform over its area: anywhere, or within `radius` metres of `center` on floor reachable from it by walking, never across an off-mesh link (wandering, spawn spots; an agent that should leap while it wanders draws its own points beyond the link and paths to them). It draws from `generator` (a `Random.New` stream) or, without one, the session's `Random` stream, like `Random.Number`.
- `Navigation.GetAgentTypes()` lists the mesh's agent types in order, each `{Name, Radius, Height, MaxSlope, MaxStep}` as baked (empty without a mesh): size an agent's capsule or pick a type by its step.
- `Navigation.IsReachable(from, to, agent?, options?)` answers whether a path joins the two points under the options, without a search (a walk of a graph of the mesh's regions, doors and links built when the session loads the scene); nil when either end is more than 2 m from the mesh. It agrees with `FindPath`'s second value wherever no cap cuts the search. Ask it first where the goal may be shut away: a search for an unreachable goal explores everything it can reach before it gives up.
- `Navigation.IsPassageOpen(passage)` reads a door's state as the last sync left it (below), nil for an entity the mesh holds no passage of.
- **Keys and avoidances** (`FindPath`, `Raycast`, `RandomPoint` round a center and `IsReachable`; `ClosestPoint`, which only locates, raises for them): `{Keys = {"Inn"}}` passes the closed doors that hold one of the keys, `{Avoid = {"Cellar"}}` keeps out of the doors that hold one, open or not, `{AvoidPassages = {bridge}}` out of those entities' doors, and `{Access = entity}` adds that entity's `NavAccess` lists (a citizen's keys). Each list holds at most 32 entries, each key 1 to 32 bytes; anything else raises before the query.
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

**Doors.** A `NavPassage` (a doorway, gate or bridge the bake marked, `skills/game-building/navigation`) opens and closes at run time without a rebake: write its `Open` (`door.NavPassage.Open = false`), rekey it (`Key`; an empty key: no key passes it closed, so "jam the lock" is `Key = ""`), or set `ClosedByObstacles` to close it while a `Box` `NavObstacle` (a handcart) covers it. A closed door is a wall to `FindPath`'s search, `Raycast`, `RandomPoint`'s spread, `IsReachable` and the crowd's `Engine` agents, except for queries and agents holding its key; a `Character` agent meets the door's own collider instead, and a `Report` agent only its script. Ends are found whatever the doors' state, so a goal behind a locked door is unreachable (`complete == false and cut == false`), never moved to the nearest open floor. A start in front of a locked door (inside its marked box, which reaches a little past the wall) walks from the door's edge on its own side, so a citizen never slips through; a start whose own side of the door meets only another locked door (a porch between two doors in series) stays where it stands, each query answering from its spot (`FindPath` returns that point alone, `IsReachable` is false); only a start with nothing bordering its side of the door within 2 m (deep inside a long closed passage, a bridge) leaves it either way. `FindPath`'s fifth value lists each door the path crosses, in order: `{Corner, Passage, Key, Open}`, `path[Corner]` the last corner before it. **Timing:** a write in a tick's `OnFixedUpdate` reaches the crowd in that tick and every query from then on; each change of a door's open state or key calls `OnNavPassageChanged(passage, open)` on every started behaviour that defines it, in execution order, the changes in the passages' table order, so an errand plans again the moment a door on its way changes. The world pause holds the doors' sync and its events. The doors' state is component data, so a replay of a morning of locked and unlocked doors verifies at one hash in every configuration. **A door that does not stop or let through:** `navigation_bake`'s `emptyPassages` and `NAV_PASSAGE_EMPTY` name a door that marked nothing (its box off the floor, or a doorway narrower than twice the agent's radius, which the bake erodes away), `NAV_MESH_STALE` one moved since the bake; `script_eval` of `Navigation.IsPassageOpen(door)` reads the state the last sync left (a write lands at the next fixed step, a world pause holds it); `ClosedByObstacles` needs a `Box` `NavObstacle` overlapping the door's baked box. An agent walking through a closed door holds its key (its `NavAccess`; `NAV_ACCESS_UNKNOWN_KEY` names a key no door has) or is a `Character` agent; one that will not pass an open door avoids it (`Avoid`, `AvoidPassages`).

An errand that asks `IsReachable` first, then `FindPath` under its own `NavAccess`, and plans again when a door on its way changes (FeatureTest's `Errand.luau`, shortened):

```luau path=Assets/Scripts/Errand.luau
--!strict
export type Errand = ScriptInstance & {
	Goal: vector,
	Corners: { vector }?,
	Crossed: { string },
	Next: number,
	Unreachable: boolean,
}

local Errand = {}

Errand.Fields = {
	Goal = Field.Vector(vector.zero, { Tooltip = "Where the citizen goes, in world space" }),
}

local function plan(self: Errand)
	local position = self.Entity.Transform.WorldPosition
	local options: NavigationQueryOptions = { Access = self.Entity }
	self.Crossed = {}
	self.Next = 2
	if not Navigation.IsReachable(position, self.Goal, nil, options) then
		-- Every way is shut: the authored branch (wait, complain, give up) runs here.
		self.Unreachable = true
		self.Corners = nil
		return
	end
	self.Unreachable = false
	local path, _, _, _, passages = Navigation.FindPath(position, self.Goal, nil, options)
	self.Corners = path
	for _, crossing in passages or {} do
		table.insert(self.Crossed, crossing.Passage.ID)
	end
end

function Errand.OnStart(self: Errand)
	self.Crossed = {}
	self.Next = 2
	self.Unreachable = false
	plan(self)
end

function Errand.OnNavPassageChanged(self: Errand, passage: Entity, _open: boolean)
	if self.Unreachable or table.find(self.Crossed, passage.ID) ~= nil then
		plan(self)
	end
end

function Errand.OnFixedUpdate(self: Errand, _dt: number)
	local agent = self.Entity.NavAgent
	local corners = self.Corners
	if agent == nil or corners == nil or self.Next > #corners then
		if agent ~= nil then
			agent.DesiredVelocity = vector.zero
		end
		return
	end
	local toward = corners[self.Next] - self.Entity.Transform.WorldPosition
	toward = vector.create(toward.x, 0, toward.z)
	local distance = vector.magnitude(toward)
	if distance < 0.3 then
		self.Next += 1
		return
	end
	agent.DesiredVelocity = toward * (agent.MaxSpeed / distance)
end

return Script.Define("Errand", Errand)
```

**Obstacles in paths.** `FindPath(from, to, agent, {AroundObstacles = true})` goes round the scene's `NavObstacle`s: each straight leg across an obstacle (grown by the agent type's radius) takes the shorter way round it whose corners are on the mesh and whose legs are clear, also from a start or to a goal right beside it. An obstacle that closes the only way (a buggy on a ledge) leaves the path across it, where the crowd stops the agents at it: the mesh is never carved. Beside a cylinder, a leg whose two ends lie on one side of it, and the leg from an end right beside it, may cut into it by up to about 8 % of its radius; the crowd keeps agents out, so steer agents through `NavAgent` rather than walking a path's corners yourself. Re-plan a few times a second, since obstacles move.

**Seeing it.** `engine_call {method: "viewport.setOptions", params: {navMesh: true}}` draws the baked mesh's polygon edges in the scene view, one colour per agent type, and `viewport_screenshot {annotate: {navMesh: true}}` draws them into a capture, in edit and play alike, with each agent's circle and its `Velocity` over a second (green) and each obstacle's outline (red); each door's box is outlined, and its polygons and links drawn, in green while it is open and red while it is closed, following a switch within a tick.
