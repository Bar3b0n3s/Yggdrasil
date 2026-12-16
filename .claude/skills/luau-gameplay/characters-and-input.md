# Characters, Dynamic bodies and input

A reference page of the `luau-gameplay` skill (`skills/luau-gameplay`): how a `CharacterController` meets Dynamic bodies (M34, World Tree's brief 11; M48's light bodies that support it, Skerries' brief S19), swimming, climbing and gliding with free moves (M48, Skerries' brief S17), what it stands on and the surfaces that carry it, Kinematic bodies that push it and the squeeze (`IsSqueezed`, `GetSqueezingBody`) (M36, World Tree's briefs 15 and 16), riding a moving deck and seating a character (M55, Skerries' brief S13), triggers as buttons and aiming in the fixed step (World Tree's brief 10). The signatures are in `reference/ScriptAPI` (sections `CharacterController`, `Physics`, `Camera` and `Input`); the rules are Architecture §9.2's, §9.6's and §4.3's.

## Characters and Dynamic bodies

- **A character pushes, it is not a wall.** A character pushes the Dynamic bodies its move runs into with at most `Mass` × 9.81 N (the force of its weight; there is no separate push-strength field), so an 80 kg character kicks 0.35 kg debris aside at about its own speed and leans into a heavy crate. Its inner body, the kinematic capsule that raycasts, overlaps and triggers see, never takes part in the solver's contacts, so what stops a Dynamic body moving into a character is the character's own push: a light body thrown at a standing character is stopped by it, but passes into the capsule when it outruns the character's look-ahead (0.1 m) within one tick or something drives it harder than the push, and a body heavier than the character shoves it aside, overlapping it only when the character is pinned against a wall or under the body. A projectile that must hit a character is a trigger or a cast (`Physics.SphereCast`, `Physics.Raycast`), which see the inner body.
- **Light bodies hold a character up, and never move it otherwise.** A Dynamic body whose mass is below the character's `Mass` supports a character standing on it (M48): its walkable surface holds the character on top, so a rope bridge, a raft or a jetty of light planks holds it up, rising and sinking with the deck without the character sinking into it, and the deck still gives under it. It gives the character none of its velocity (so a shard under its feet never launches it, and a light platform lifts but never carries a character along: make a moving platform Kinematic, or heavier than its riders, for that), cannot push it with its steep faces or when it is not what the character stands on, does not carry it up its own slopes and edges from the floor (a character already on a light body walks across it, up a tilted plank too, and onto the next light plank of a bridge), is never a stair (the character pushes a light box below its `StepHeight` instead of climbing it) and carries at most its own weight from the character, so it is never driven through the floor. Those two rules, the slopes and edges from the floor and the stairs, are for loose debris. A light body is held when any joint, whatever its type and limits, joins it to the world or to a Static or Kinematic body, directly or through other joined bodies: a rope bridge's planks, a hinged ramp or a trap door, and also a crate on a tether (a `DistanceJoint`, slack or not) or a cart on a rail (a `SliderJoint`, limits or not). The character walks up a held light body's slopes and steps onto its edges within `StepHeight` from any ground, as onto a heavy body, while the body still holds the character up only where it stands on it and never pushes or carries it. Light bodies joined only to other Dynamic bodies are still debris. The water holds a light body too when it could float the character aboard (M55: a raft or a dinghy, not a barrel; "Riding and seating" below), and with `RideGround` a held light body carries its rider. A light body the character steps onto passes into the capsule until the next update stands on it, which then lifts it onto the top. A Dynamic body at least as heavy as the character pushes it, carries the character standing on it (up and down, and along with `InheritGroundVelocity`), is climbed like a step and takes the character's full weight.
- **Tune it with `Mass`.** `Mass` decides both how hard the character pushes and which bodies are light for it: raise it for a character that should shoulder through heavier props, lower it for one that should climb crates rather than push them. Debris that a character must walk through without climbing stays below the character's mass and joined by no joint to the world or to a Static or Kinematic body (a tether or a rail counts).
- **Collision events** between a character and a Dynamic body come from the character's own contacts: `OnCollisionEnter` reaches both when the character's move runs into the body or it stands on it.
- **Layers.** Put debris on a layer of its own and the characters' layer–debris pair in the collision matrix (`Physics.Collisions`); the pushing above needs the pair, and a character on a layer that does not collide with the debris walks through it untouched.

## Off the ground: swimming, climbing and gliding

- **`CharacterController:MoveFree(velocity)`** (M48) is `Move` for a character off the ground: in the air the next fixed update takes the whole velocity, its vertical part included, with no gravity and no floor sticking; while the character is grounded as the update begins (on walkable ground and not leaving it faster than 0.1 m/s) it is exactly `Move`, so a swimmer that reaches the bottom stands, and an upward part leaves the ground as a jump does. `IsGrounded()` reads the ground after the last update, so in the update in which a free mover lands, or the one after a jump, it can differ from what decides the next `MoveFree`; `physics.bodyInfo`'s `lastMove` says which the last update was. Call it in every `OnFixedUpdate` you want it, as `Move`: the last `Move` or `MoveFree` of a tick wins, also in a tick whose field write (`Height`, `Radius`) creates the character again, and a character that stops calling it in the air falls from its last velocity, which a `Move` continues with gravity (a swimmer surging out of the water keeps rising briefly). A new character (at the scene's start, a spawn, or a `Height` or `Radius` write that creates it again) is not grounded in its first update, so a `MoveFree` there is free even on the floor, and a ledge hold keeps it where it was created. A climber that holds while it is not grounded starts off its ladder, or calls `Move` in its first tick.
- **Swim:** the target height is the surface less the depth to hold; ask for the vertical velocity that reaches it in one step, `(target - y) / dt`, clamped, with the horizontal swim beside it. Free moves track it exactly, so the engine adds no oscillation. Where the bottom is higher than the target (the shallows), the character stands and walks with `Move`.
- **Climb:** a trigger marks the ladder; on it, `MoveFree(intoWall * 0.5 + up * climbSpeed)` presses the character to the wall and rises or comes down; at the top a forward `Move` steps off onto the floor. **Ledge hold:** `MoveFree(vector.zero)`. **Glide:** `MoveFree` with the sink rate you choose.
- A light Dynamic body (below the character's `Mass`) holds a character standing on it, so a raft, a rope bridge or a jetty of light planks holds it up, pressed with at most the body's own weight: a 25 kg raft under a 70 kg character is pressed as by 25 kg, not 70 ("Characters and Dynamic bodies" above).

```luau path=Assets/Scripts/Swimmer.luau
--!strict
export type Swimmer = ScriptInstance & {
	Depth: number,
	Speed: number,
}

local Swimmer = {}

Swimmer.Fields = {
	Depth = Field.Number(1.3, { Min = 0 }),
	Speed = Field.Number(4, { Min = 0 }),
}

-- The sea's surface: a swell about y 0 here, the water's height where the game has water.
local function surface(ticks: number): number
	return 0.15 * math.sin(ticks * Time.GetFixedDeltaTime() * 0.9)
end

function Swimmer.OnFixedUpdate(self: Swimmer, dt: number)
	local controller = self.Entity.CharacterController
	if not controller then
		return
	end
	local horizontal = vector.create(Input.GetAxis("MoveX"), 0, -Input.GetAxis("MoveY")) * self.Speed
	local target = surface(Time.GetSessionTick() + 1) - self.Depth
	local y = self.Entity.Transform.WorldPosition.y
	if controller:IsGrounded() and y >= target then
		-- The bottom is higher than the depth held: stand and walk.
		controller:Move(horizontal)
		return
	end
	local rise = math.clamp((target - y) / dt, -3, 3)
	controller:MoveFree(horizontal + vector.create(0, rise, 0))
end

return Script.Define("Swimmer", Swimmer)
```

## What a character stands on: surfaces and belts

- **The ground collider.** `CharacterController:GetGroundCollider()` is the collider entity the character's last update stood on (a piece of a level compound, another character's entity), or nil in the air; it comes from the update itself, so it costs no ray. `Physics.GetSurface(collider)` gives the values that collider's contacts use, `{Friction, Restitution, SurfaceVelocity}`: its `ColliderSurface`'s, the velocity in world space, or its body's friction and restitution with no velocity; it takes nil and returns nil, so `Physics.GetSurface(controller:GetGroundCollider())` is nil in the air. Together they replace a downward ray and a tag for footing.
- **Footsteps name the layer underfoot.** The engine adds no footstep event: a game's footstep is an animation event (`OnAnimationEvent`, "Footstep") or a timer of its own while the character walks, and `CharacterController:GetGroundSurface()` names what it stands on: `Physics.GetSurface(GetGroundCollider())`, and on a terrain whose layers name surfaces the layer of the cell underfoot, its 1-based `Layer` and its `Name` ("sand", "rock"; nil for an unnamed layer), nil in the air (M54). Pick the sound by `Name`; `Terrain:SampleLayer(position)` reads the same cell's layer at any point (`skills/game-building/terrain`).
- **Mixed floors in one compound.** Give each piece of a floor its own `ColliderSurface` (ice at friction 0.02, marble keeping the level's 0.5): a piece's contacts take its surface, so debris slides on the ice and stops on the marble beside it, with one Static `/Level` and no seam (`skills/game-building/prefabs-and-levels`). A surface applies to the solid colliders on its own entity only, never to its children's, a trigger or a character's capsule (`PHYSICS_SURFACE_UNUSED`).
- **Characters do not slide by themselves.** A character has no friction: the engine never slides it on ice. A game that wants slipping reads the ground's friction and changes the velocity it gives `Move`.
- **Belts.** A `ColliderSurface`'s `SurfaceVelocity` (m/s along the entity's own axes, so a turned belt carries along its length) carries what lies on it through friction, without moving the collider, and carries a grounded character whatever its `InheritGroundVelocity` says, added to what its `Move` asks for. Only its part along the surface carries anything (a character's projected onto its ground plane), so a velocity pointing out of the surface neither lifts nor presses what lies on it. Write it from a behaviour to stop, reverse or speed up a belt: a write takes effect at the next physics step (the same tick's from `OnFixedUpdate`), never rebuilds the body, and wakes what sleeps on the belt only when the value changes, so writing the same speed every tick costs nothing.

```luau path=Assets/Scripts/Footing.luau
--!strict
export type Footing = ScriptInstance & {
	Slipping: boolean,
}

local Footing = {}

function Footing.OnCreate(self: Footing)
	self.Slipping = false
end

function Footing.OnFixedUpdate(self: Footing, dt: number)
	local controller = self.Entity.CharacterController
	if not controller then
		return
	end
	local ground = controller:GetGroundCollider()
	local surface = if ground then Physics.GetSurface(ground) else nil
	-- Ice: the game slides its own character.
	self.Slipping = surface ~= nil and surface.Friction < 0.1
end

return Script.Define("Footing", Footing)
```

```luau path=Assets/Scripts/Conveyor.luau
--!strict
export type Conveyor = ScriptInstance & {
	Speed: number,
	Running: boolean,
}

local Conveyor = {}

Conveyor.Fields = {
	Speed = Field.Number(2.5),
	Running = Field.Bool(true),
}

function Conveyor.OnFixedUpdate(self: Conveyor, dt: number)
	local surface = self.Entity.ColliderSurface
	if surface then
		surface.SurfaceVelocity = vector.create(if self.Running then self.Speed else 0, 0, 0)
	end
end

return Script.Define("Conveyor", Conveyor)
```

## Pushes and the squeeze

- **Kinematic bodies push characters.** A piston, a press or a door moved with `RigidBody:MoveKinematic` (or a Dynamic body at least as heavy as the character) pushes a character it moves into at its own velocity, up to about 6 m/s at 60 Hz without ever entering the capsule; a faster one overlaps it for one tick first, and one moving more than about 0.4 m a tick can pass through a 0.3 m character. Keep machines below that, or make the fast part a trigger that deals the hit. A pushed character's `GetVelocity()` stays what its `Move` asked for; read how far it was pushed from its position. The pushing part needs a Kinematic `RigidBody` of its own moved with `MoveKinematic`: a collider moved under its body pushes nothing. Within the fixed step, such a body's Transform holds its target as soon as `MoveKinematic` is called, a step ahead of the body; to compare it with where a character is, read where the body is with `Physics.GetBodyBounds`.
- **The squeeze.** A character the body cannot move out of the way (pinned under a press, against a wall by a piston) is squeezed: `CharacterController:IsSqueezed()` is true from the next fixed update, and `GetSqueezingBody()` names the body's entity. The engine does nothing else: there is no callback, no escape and no damage, and under a flat face it never shoves the character sideways. Read it in `OnFixedUpdate` and crush or shove the character yourself. A resting body (a hammer the belt carries the character into), the character's own walk into a wall and a press still above its head are never a squeeze.

```luau path=Assets/Scripts/Crushable.luau
--!strict
export type Crushable = ScriptInstance & {
	Crushed: boolean,
}

local Crushable = {}

function Crushable.OnCreate(self: Crushable)
	self.Crushed = false
end

function Crushable.OnFixedUpdate(self: Crushable, dt: number)
	local controller = self.Entity.CharacterController
	if not controller or self.Crushed or not controller:IsSqueezed() then
		return
	end
	self.Crushed = true
	local press = controller:GetSqueezingBody()
	Log.Info(`{self.Entity.Name} was crushed by {if press then press.Name else "something"}`)
end

return Script.Define("Crushable", Crushable)
```

## Riding and seating

- **Ride a moving deck with `RideGround`** (M55, Skerries' brief S13). A character with `CharacterController.RideGround` on, grounded on a Kinematic body, a Dynamic body at least as heavy as it, or a lighter one that joints or the water hold, rides it: each physics step moves and turns it with the deck (its pose change after the step, so a boat turned by its rudder, pitching on a swell or climbing a ramp carries its crew exactly), and after a jump or a step off it keeps the deck's velocity in the air until it lands, is teleported or makes a free move (`MoveFree`). `Move` is the walk in the deck's frame, so `GetVelocity()` reads it relative to the deck; `GetRideBody()` is the entity whose body it rode in its last step (nil on Static ground, on a loose light body, on another character and in the air, but for the step that leaves a deck, which it rode). `InheritGroundVelocity` adds nothing while it rides, and keeps its limits elsewhere: on a Dynamic deck that pitches or whose rise slows it falls behind, which `RideGround` does not.
- **Rafts and dinghies.** A light floating body that the water could float with the character aboard (its `Buoyancy`'s `BuoyancyScale` × the water's `Density` × its whole volume, in kg, at least its mass plus the character's `Mass`) is held by the water: the character steps onto it from a beach or a jetty within `StepHeight` and walks across it, and with `RideGround` rides it. From the water a swimmer (`MoveFree`) whose feet are within `StepHeight` under the deck climbs onto it as onto a jetty, pushing the light raft a little; from deeper the raft's side is a wall the swimmer pushes, so rise over the edge (a free move up until the feet are above the deck, then across) and `Move` once over the deck. A barrel or a plank too small to float the character stays debris it pushes aside; a light body jointed to one the water holds (a plank fixed on a floating hull) is held too, and moorings (a joint to the world) still hold any light body.
- **Face the walk with a child, never the rider's own `Transform`.** Any write to a character's own `Transform`, its rotation alone included, is a teleport (`SetPose`): that physics step carries it with nothing, so a rider whose script turns its entity every tick to face its walk is never carried, and its air momentum ends. Turn the visible model, a child entity, to face the walk; the ride already turns the rider with the deck (an accepted limit, Backlog §3).
- **The ride is not swept** (an accepted limit): a deck that carries its rider into a jetty overlaps it for a step and the next update pushes it out, and a lift carrying its rider into a ceiling never reports it squeezed.

**Seating** is a recipe, with no engine state: take the character out of the physics while it sits, parent it to the seat, and put it back at the first free exit point.
1. **Sit.** Keep the `CharacterController` fields the game sets, `RemoveComponent("CharacterController")`, then `SetParent(seat, false)` with the seat's local pose, in that order (a live character under a moving parent simulates in world space and is written back through the parent, so it would not follow the seat). The character, its `Animator` included, follows the seat through the hierarchy and is interpolated as any child of a body. A character with an `AnimatorIk` (M57) would ground its feet on the vehicle's floor: `Sit` takes its rig (the entity holding the `AnimatorIk`), keeps its `Ground.Weight` and sets it to 0, and `Stand` gives it back.
2. **Seated.** It has no inner body: triggers, casts and overlaps do not see it, and its `CharacterController` is nil. Its trigger colliders stay its own; give a passenger no solid collider, which would join the vehicle's body and change its mass. Make the seat an unscaled node: a seated character renders with its seat's scale. Seated, its path is its seat's (`.../Seat/Sit/<name>`): hold it by entity, never find it by path while it may sit. A `NavAgent` of `Move` `Character` sits out the crowd while its `CharacterController` is gone (M62).
3. **Stand.** For each exit point in order: a ray down for the ground there (triggers left out), then `Physics.OverlapCapsule(ground + up × clearance, Height, Radius)` with the triggers among its hits left out; the first with no solid hit is free. A hit names the collider entity, not which of its colliders, so a hit is a trigger only when it is not a character, a terrain or a foliage (whose solid shapes are no collider component) and every collider on its entity is one (a crate without its own `RigidBody` holding a solid box and an interaction trigger blocks, and so do a character carrying a pickup trigger and a tree of a foliage whose entity holds a trigger zone). Then `SetParent(nil, false)` (the character keeps its own scale, not the seat's), the ground point raised by `clearance` (where the capsule was checked), the seat's yaw (the twist about up of its rotation: `Quat.New(0, q.y, 0, q.w):Normalized()`), `AddComponent("CharacterController", ...)` with the kept fields, and the rig's `Ground.Weight` back. The new character is not grounded in its first update: until the next physics step makes the character, its queries answer as in the air (`IsGrounded()` false, the up normal, no ground, no ride body) and its `Move` waits for that first update (M62), so the game's update, its footsteps and its boat need no guard in the tick it stands. With no free exit point the character stays seated.
4. **A seat that goes** (its vehicle destroyed, or its island unloaded, which leaves a seated world character at the world's root where the seat last was): the script sees its seat gone and stands by step 3 from where the character is.

Seating changes the hierarchy, so the next physics step recomposes the scene once; the vehicle keeps its body and its drive. `Physics.OverlapCapsule(base, height, radius, rotation?, layerMask?)` takes a `CharacterController`'s capsule: standing on `base` along the rotation's up axis, `height` its total height (above twice `radius`).

```luau path=Assets/Scripts/Seating.luau
--!strict
local Seating = {}

-- The CharacterController fields a game sets, kept while the character is seated.
local FIELDS = { "Height", "Radius", "MaxSlopeAngle", "StepHeight", "Mass", "GravityFactor", "Layer", "InheritGroundVelocity", "RideGround" }
local COLLIDERS = { "BoxCollider", "SphereCollider", "CapsuleCollider", "MeshCollider" }

-- A hit names the collider entity, not which of its colliders: it is a trigger only when it is no character, terrain or
-- foliage (whose solid shapes are no collider component) and every collider it holds is one.
local function isTrigger(entity: Entity): boolean
	local proxy = entity :: any
	if proxy.CharacterController ~= nil or proxy.TerrainCollider ~= nil or proxy.Foliage ~= nil then
		return false
	end
	local found = false
	for _, name in COLLIDERS do
		local collider = (entity :: any)[name]
		if collider ~= nil then
			if not collider.IsTrigger then
				return false
			end
			found = true
		end
	end
	return found
end

-- Step 1: out of the physics, under the seat. The rig (the entity of the character's AnimatorIk, if any) stops grounding
-- its feet on the vehicle's floor: its Ground.Weight is kept for Stand and set to 0. Returns the kept fields for Stand.
function Seating.Sit(character: Entity, seat: Entity, rig: Entity?): { [string]: any }
	local controller = character.CharacterController :: any
	local kept = {}
	for _, field in FIELDS do
		kept[field] = controller[field]
	end
	local ik = if rig ~= nil then rig.AnimatorIk else nil
	if ik ~= nil then
		local placement = table.clone(ik.Ground)
		kept.GroundWeight = placement.Weight
		placement.Weight = 0
		ik.Ground = placement
	end
	character:RemoveComponent("CharacterController")
	character:SetParent(seat, false)
	character.Transform.Translation = vector.zero
	character.Transform.Rotation = Quat.Identity()
	return kept
end

-- Step 3's check: the ground under the first exit point with room for the capsule there, triggers left out.
function Seating.FindExit(exits: { Entity }, kept: { [string]: any }, clearance: number): vector?
	local up = vector.create(0, 1, 0)
	for _, exit in exits do
		local ground: vector? = nil
		for _, hit in Physics.RaycastAll(exit.Transform.WorldPosition + up, -up, 3) do
			if not isTrigger(hit.Entity) then
				ground = hit.Point
				break
			end
		end
		if ground ~= nil then
			local free = true
			for _, other in Physics.OverlapCapsule(ground + up * clearance, kept.Height, kept.Radius) do
				if not isTrigger(other) then
					free = false
					break
				end
			end
			if free then
				return ground
			end
		end
	end
	return nil
end

-- Step 3: back in the world, upright and facing the seat's heading, with the rig's Ground.Weight back; false when no exit
-- point is free.
function Seating.Stand(character: Entity, exits: { Entity }, kept: { [string]: any }, clearance: number, rig: Entity?): boolean
	local ground = Seating.FindExit(exits, kept, clearance)
	if ground == nil then
		return false
	end
	local turn = character.Transform.WorldRotation
	local yaw = if math.abs(turn.y) + math.abs(turn.w) > 1e-6 then Quat.New(0, turn.y, 0, turn.w):Normalized() else Quat.Identity()
	character:SetParent(nil, false)
	character.Transform.Translation = ground + vector.create(0, clearance, 0)
	character.Transform.Rotation = yaw
	local fields = {}
	for _, field in FIELDS do
		fields[field] = kept[field]
	end
	character:AddComponent("CharacterController", fields)
	local ik = if rig ~= nil then rig.AnimatorIk else nil
	if ik ~= nil and kept.GroundWeight ~= nil then
		local placement = table.clone(ik.Ground)
		placement.Weight = kept.GroundWeight :: number
		ik.Ground = placement
	end
	return true
end

return Seating
```

## Triggers as buttons

A Button action binds a trigger like any button: `{"Attack": {"Type": "Button", "Bindings": ["Gamepad.RightTrigger", "Mouse.Left"]}}`. The trigger is down once it is pulled to 0.5 and up again only when it falls below 0.4, so a trigger held near the threshold never chatters; `Input.IsActionDown`, `IsActionPressed` and `IsActionReleased` work as for a button, and an Axis action's `Positive` and `Negative` take a trigger the same way. A suite pulls it with `Test.InjectGamepad(0, "RightTrigger", 0.6)` and lets go with a value below 0.4. A stick (`Gamepad.LeftX` and the like) is no button: it belongs in an Axis action's `Gamepad`.

`project.setSettings` checks the actions of a patch that writes `Input` as `play.start` does and refuses one it would refuse, each problem located under `/patch` (an unknown binding, a stick in a button list, a field the action's type does not have); nothing is written then. (The editor's own Project Settings panel commits such a patch, so a binding added empty can be filled in, and shows each problem beside its binding until it is fixed.) `project.validate` reports such an action a project already holds as `INPUT_INVALID_ACTION` (`skills/game-debugging/validation-codes`).

## Aiming in the fixed step

**A first-person camera.** A cockpit or first-person camera is a child entity of the body it rides (M68, `Docs/Decisions/0092-m68-camera-relative-rendering.md` decision 4.3): rendering is camera-relative to at least 100 km from the origin, and a child's rendered pose is composed in double from its parent's, so the cockpit holds still around the eye far out. A script that places the camera each frame writes a float world position, which rounds at the float step (1 mm at 8 to 16 km, 2 mm at 16 to 33 km), a pixel within a metre of the eye 8 km out.

Gameplay never reads the camera's pose in the fixed step (the camera moves in the frame phase), and `Camera:ScreenToWorldRay` projects from the camera's rendered, interpolated pose. To aim at the cursor in `OnFixedUpdate` (a ground-targeted ability, a mouse-aimed attack), keep the camera rig's pose in the fixed step and give it to `Camera:ScreenToWorldRayFrom(x, y, position, rotation)`, which builds the same ray from that pose; the frame phase then places the rendered camera from the same rig state, as a follow camera does. The view size is the session's, fixed in every suite, replay and recording, so the aim is deterministic:

```luau path=Assets/Scripts/GroundAim.luau
--!strict
export type GroundAim = ScriptInstance & {
	Yaw: number,
	Target: vector?,
}

local GroundAim = {}

function GroundAim.OnCreate(self: GroundAim)
	self.Yaw = 0
	self.Target = nil
end

function GroundAim.OnFixedUpdate(self: GroundAim, dt: number)
	self.Yaw += Input.GetAxis("TurnCamera") * 90 * dt
	-- The rig's pose, kept here: 14 m from the player, looking down at 45 degrees.
	local rotation = Quat.FromEuler(-45, self.Yaw, 0)
	local position = self.Entity.Transform.WorldPosition + rotation:Rotate(vector.create(0, 0, 14))
	local camera = Scene.GetPrimaryCamera()
	local lens = camera and camera.Camera
	if not lens then
		return
	end
	local cursor = Input.GetMousePosition()
	local size = Application.GetWindowSize()
	if cursor.x < 0 or cursor.y < 0 or cursor.x >= size.x or cursor.y >= size.y then
		return
	end
	local origin, direction = lens:ScreenToWorldRayFrom(cursor.x, cursor.y, position, rotation)
	local hit = Physics.Raycast(origin, direction, 100)
	self.Target = if hit then hit.Point else nil
end

return Script.Define("GroundAim", GroundAim)
```

## Rumble

`Input.SetGamepadRumble(index, low, high, duration)` rumbles pad `index` (0 to 3): the low-frequency (left, heavy) and high-frequency (right, buzzing) motors at `low` and `high` from 0 to 1, for `duration` seconds (at most 10), counted in the session's ticks. Make short requests from the fixed step where the event happens (a landing's thump: `Input.SetGamepadRumble(0, math.clamp(impact / 12, 0, 1), 0.2, 0.15)`; an engine at full revs, refreshed each tick with a short duration) rather than holding long ones: a request replaces the pad's, `Input.StopGamepadRumble(index?)` ends one or all, and a world pause taking effect, a session pause and the session's end stop them. A request made in the tick that calls `Time.PauseWorld()` is ended when the pause takes effect at the next step, after one frame; a pause menu's own feedback is requested once the pause is in force (from `OnUpdate`, a UI event or a later tick) and runs while the world is paused. It is presentation: it returns nothing, and every session keeps and counts its requests, which `Input.GetGamepadRumble(index)` reads in `OnUpdate`, test cases and evaluations (`{Low, High, Remaining}`; a fixed-step read raises), but only live play reaches a pad: an Xbox-compatible one, on Windows, while the window has focus (editor play, while the Game view holds input). `Input.IsGamepadRumbleSupported(index)` says so, and is false in every test run, replay, recording and lockstep session, so a fixed-step branch on it replays alike; a vibration option in a menu can grey itself out with it.
