# Joints in scripts

Joints (M37 and M69, Architecture §9.10) join a body to another body or to the world: `HingeJoint` (a door, a trap
door, a wheel), `SliderJoint` (a piston, a rail), `DistanceJoint` (a rope, a chain link, a rod), `FixedJoint` (a weld
that breaks), `PointJoint` (a ball and socket: a sling's leg), `SwingTwistJoint` (a shoulder, a bucket's bail),
`ConeJoint` (a pendulum held within a cone), `SixDofJoint` (each axis free, limited or fixed: a drawer, a trolley),
`PathJoint` (a mine cart on its track) and `PulleyJoint` (a car and its counterweight on one rope). Each is a component on
the body's entity, or on a child of it; `ConnectedBody` names the other end (null: the world). One joint per entity:
put a second joint of the same body on a child entity. Two more couple joints, not bodies: `GearJoint` (two hinges
turning at a ratio) and `RackAndPinionJoint` (a hinge's turns moving a slider); see "Gears, racks and pulleys".

## Making one

Add the component as any other (`entity.create`, `entity.update`, or `Entity:AddComponent` in a script). What the
fields mean:
- **Where.** `Anchor` is the joint's point in its entity's space (metres; the entity's scale applies); `Axis` the
  hinge's or slider's axis in the same space. The pose the bodies have when the joint is first made is the hinge's angle
  0 and the slider's position 0, so author the door closed and the piston retracted.
- **Limits.** `UseLimits` with `LowerAngle`/`UpperAngle` (degrees, −180 to 0 and 0 to 180) or `LowerLimit`/`UpperLimit`
  (metres). `LimitFrequency` (Hz) and `LimitDamping` soften them into a spring that gives past a limit and pushes back;
  equal limits with a `LimitFrequency` hold the joint at that pose like a spring (a sprung flap), and without one make
  the joint invalid (`PHYSICS_JOINT_INVALID`): use a `FixedJoint` for a joint that does not move. A `DistanceJoint`
  keeps the distance between `Anchor` and `ConnectedAnchor` (in `ConnectedBody`'s space, world space when it is null)
  between `MinDistance` and `MaxDistance`; equal values make a rod, and `Frequency` and `Damping` soften the limits into
  an elastic rope.
- **Motors.** `Motor` `Velocity` drives at `MotorTargetVelocity` (deg/s or m/s); `Position` drives to `MotorTargetAngle`
  or `MotorTargetPosition` through a spring of `MotorFrequency` (Hz) and `MotorDamping`; both apply at most
  `MotorMaxTorque` (N m) or `MotorMaxForce` (N). With the motor `Off`, `MaxFrictionTorque`/`MaxFrictionForce` resist the
  motion. A target is clamped to the limits while `UseLimits` holds. `MotorDirection` `Positive` or `Negative` lets the
  motor push one way only and lets the joint go the other (a ratchet's pawl, a winch that only hauls in).
- **Solver steps.** `VelocitySteps` and `PositionSteps` (0: the world's 10 and 2, at most 255) make a joint firmer: a
  long chain under a heavy load, a light hook between heavy bodies (or make the hook at least a tenth of the load), a
  jammed gear train. Its whole island solves at the largest of its joints' steps, so raise them only where it shows.
- **Collisions.** While `CollideConnected` is false (the default) the two joined bodies never collide with each other,
  and no collision callback runs between them. The connected end is a whole body: a `ConnectedBody` whose colliders an
  ancestor gathers into one static body (a level root's) keeps the joined body apart from every collider of that body,
  the floor included; give the anchor its own `RigidBody` (Static) or set `CollideConnected`.
- **Breaking.** `BreakForce` (N) and `BreakTorque` (N m; not on a `DistanceJoint`), 0 never breaking.

Jolt solves a joint only while one of its bodies is Dynamic and awake: a joint between two Static or Kinematic bodies
does nothing. A trap door at least as heavy as the character takes the character's whole weight, so its motor torque
must carry it (its `CharacterController.Mass` times gravity, at the lever arm). A door lighter than the character
still supports a character standing on it and lifts it as it swings up, but takes at most its own weight from it, so
its motor need not carry the character's (`skills/luau-gameplay/characters-and-input`).

## Driving and reading

Every field is read and written through the proxy. A write takes effect at the next physics pre-step: the same tick's
from `OnFixedUpdate`, a task or a test case, the next tick's from `OnUpdate` or a physics callback. Changing a motor,
a target, a limit or a threshold every tick changes the live joint and wakes its bodies, so a trap door opens and
closes by its motor:

```luau
--!strict
export type TrapDoor = ScriptInstance & {
	Open: boolean,
}

local TrapDoor = {}

function TrapDoor.OnCreate(self: TrapDoor)
	self.Open = false
end

function TrapDoor.OnFixedUpdate(self: TrapDoor, dt: number)
	local hinge = self.Entity.HingeJoint
	if hinge == nil then
		return
	end
	-- Drop what stands on the door when it is told to, and close it again.
	hinge.MotorTargetAngle = if self.Open then -80 else 0
	if self.Open and hinge:GetAngle() < -75 then
		self.Open = false
	end
end

return Script.Define("TrapDoor", TrapDoor)
```

The reads report the joint after the last physics step (and a teleport since), in every callback:
`HingeJoint:GetAngle()` (degrees from the authored pose), `SliderJoint:GetPosition()` (metres along `Axis`),
`DistanceJoint:GetDistance()` (metres between the anchors), `SwingTwistJoint:GetTwistAngle()` and `GetSwingAngles()`
(two numbers: about Y and about Z, degrees), `ConeJoint:GetAngle()`, `SixDofJoint:GetTranslation()` and `GetRotation()`
(vectors: metres and degrees per axis), `PathJoint:GetPathPosition()` and `GetPathLength()` (metres along the path),
`PulleyJoint:GetLength()`, `GearJoint:GetError()` (degrees out of mesh) and `RackAndPinionJoint:GetError()` (metres),
and each type's `GetForce()` (N) and `GetTorque()` (N m) where it carries them, the last collision step's as the break
test measures them. They raise "entity has no joint in force" for a joint that is refused, broken, disabled or not made
yet, and "physics is unavailable" outside a play session.

## The other joint types

- **`PointJoint`** holds `Anchor` to where the other body has it when the joint is made; every rotation is free.
- **`SwingTwistJoint`**: the entity's X axis is the twist axis. The swing stays within `PlaneHalfConeAngle` about the
  entity's Y axis and `NormalHalfConeAngle` about its Z axis (Jolt's plane axis is the entity's Z) (`SwingType` `Cone`: an ellipse of the two, symmetric;
  `Pyramid`: each on its own), the twist within `TwistMinAngle` to `TwistMaxAngle`. `SwingMotor` and `TwistMotor` drive to
  `MotorTargetRotation` (the frame's rotation from the authored pose) or `MotorTargetAngularVelocity` (deg/s about X, Y,
  Z) with at most `MotorMaxTorque`.
- **`ConeJoint`** keeps its `Axis` within `HalfConeAngle` of where the other body holds it, twisting freely.
- **`SixDofJoint`**: `TranslationX`, `TranslationY`, `TranslationZ` and `RotationX`, `RotationY`, `RotationZ`, each with a
  `Mode` (`Free`, `Limited` between its lower and upper limit, `Fixed`), friction and its own motor and
  `MotorDirection`; a translation limit gives by its `LimitFrequency`. The rotation axes' `MotorTargetAngle`s make one
  orientation (the twist about X, then the swing). With `SwingType` `Cone` the Y and Z rotation limits are symmetric.
- **`PathJoint`**: `Points` (each a `Position`, a `Tangent` whose length shapes the curve, and a `Normal` across it, in
  the entity's space when the joint is first made) is a Hermite path held by `ConnectedBody` (null: the world), closed
  when `Looping`. The body's `Anchor` rides it, attaching at the path point nearest the anchor whenever the joint is made.
  `Rotation` `ToPath` keeps a cart upright on its track. The motor drives at `MotorTargetVelocity` (m/s) or to
  `MotorTargetPosition` (metres along the path from its first point; wrapped by a looping path's length, the shorter way
  round).
- **`PulleyJoint`**: one rope from `Anchor` over `FixedPoint` and `ConnectedFixedPoint` (in the entity's space, fixed in the
  world where they stand when the joint is made) to `ConnectedAnchor` on `ConnectedBody`. Its length, the connected
  side's segment plus `Ratio` times this body's (a block and tackle on this side: 2), stays within `MinLength` and
  `MaxLength`; `MaxLength` -1 is the length when it is first made, and stays that length when its body is made again.

## Gears, racks and pulleys

A `GearJoint` couples two `HingeJoint`s named by entity (`Hinge`, `ConnectedHinge`, on two different bodies); a
`RackAndPinionJoint` couples a `HingeJoint` (`Hinge`, the pinion) and a `SliderJoint` (`Slider`, the rack). Put the
coupling on its own entity, usually a child of the mechanism; a gear meshing with two neighbours has two couplings.
- **Ratio.** `GearJoint.Ratio` is `Hinge`'s turn per turn of `ConnectedHinge`, each about its own hinge's `Axis`, negative
  when they turn opposite ways: two meshing gears with parallel axes, `-teethConnected / teethThis`.
  `RackAndPinionJoint.MetresPerTurn` is the rack's travel along its slider's `Axis` per pinion turn: `2 * math.pi * R` for a
  drum of radius R winding a cable.
- **Where it meshes.** A coupling meshes where its two joints are when it is made, counts their whole turns exactly
  (no drift over any loop, at any ratio and speed) and carries torque both ways: drive the first gear by a motor or by
  forces (a crank) and the train follows; hold any gear and the train and the crank stop. It meshes again where its
  joints then are when it is mended, when its names or ratio change, when a joint it names is mended, when its entity is
  enabled again, and when a body of it is teleported (a placed gear does not pull the train back).
- **In force** only while both named joints are (a broken hinge takes its couplings with it until it is mended).
  `GearJoint:GetError()` and `RackAndPinionJoint:GetError()` read how far the train is out of mesh: near 0 while it holds.
- **Colliders.** `CollideConnected` false (the default) keeps the two coupled bodies apart, so meshing gears' colliders
  may overlap.
- **Slipping.** `BreakTorque` on a `GearJoint` (`BreakForce` on a rack) slips it: `Broken`, `OnJointBreak`.

A crank turned by forces drives a meshing train (the sacristy lock): each gear on a `HingeJoint` to the frame, each mesh
a `GearJoint` child, the crank turned by a torque on its body, and `VelocitySteps` 20 on the couplings so a jam holds
firm:

```luau
--!strict
export type Crank = ScriptInstance & {
	Torque: number,
}

local Crank = {}

function Crank.OnCreate(self: Crank)
	self.Torque = 40
end

function Crank.OnFixedUpdate(self: Crank, dt: number)
	local body = self.Entity.RigidBody
	if body == nil then
		return
	end
	-- Turn the crank while the key is held; the train's load resists it, and a jammed gear stops it.
	if Input.IsKeyDown("C") then
		body:AddTorque(vector.create(0, 0, self.Torque))
	end
end

return Script.Define("Crank", Crank)
```

**The wedge.** To jam a gear, add a `FixedJoint` to an entity on the gear's body (a child, since the gear's entity holds
its hinge) with `ConnectedBody` null: it is made where the gear stands, so it holds it there. Remove the `FixedJoint` to
free it. Never wedge by mending a broken `FixedJoint`: a mended joint pulls its body back to where it was first made.

```luau
--!strict
export type Wedge = ScriptInstance & {}

local Wedge = {}

function Wedge.OnFixedUpdate(self: Wedge, dt: number)
	-- This entity is a child of the gear's entity, on the gear's body.
	if Input.IsKeyPressed("W") and self.Entity.FixedJoint == nil then
		self.Entity:AddComponent("FixedJoint")
	elseif Input.IsKeyPressed("U") and self.Entity.FixedJoint ~= nil then
		self.Entity:RemoveComponent("FixedJoint")
	end
end

return Script.Define("Wedge", Wedge)
```

- **The sluice.** A hand wheel on a `HingeJoint`, the gate on a vertical `SliderJoint` with its limits at shut and open,
  a `RackAndPinionJoint` between them (`MetresPerTurn` the gate's rise a turn); turn the wheel by a torque or its motor.
- **The funicular.** The drum on a `HingeJoint` with a `Velocity` motor, the car on a `SliderJoint` along the slope with
  its limits at the two stations, a `RackAndPinionJoint` of `MetresPerTurn` `2 * math.pi * R` from the drum to the car's
  slider, and the counterweight on a `PulleyJoint` with the car (`ConnectedBody` the car, the fixed points at the top
  station): the car stops at a station when its slider reaches the limit, and no drift builds over the trips.
- **A four-point sling.** A spreader bar hung from the hook by a `PointJoint`, four leg bodies each with a `PointJoint` to
  the spreader at its top and, on a child entity, a `PointJoint` to the stretcher's corner at its bottom. Keep the hook at
  least a tenth of the load, or give its joints `VelocitySteps`.
- **A bucket's bail.** A `SwingTwistJoint` on the bucket at the bail's pivot (its `ConnectedBody` the hook or post), the
  bucket's entity turned so its X axis, the twist axis, points up through the pivot, both half angles the swing it may
  make (30) and the twist limits -180 to 180, so it swings within its cone and turns freely on the bail.
- **A mine cart.** A `PathJoint` on the cart, `ConnectedBody` the track's body (or null), `Looping` for a loop of track,
  `Rotation` `ToPath`, and its motor's `MotorTargetVelocity` to drive it round.

## Breaking and mending

After each physics step, a joint whose force passes `BreakForce` or whose torque passes `BreakTorque` breaks: it is
removed, `Broken` becomes true and `OnJointBreak(self, force, torque)` runs on the behaviours of the joint's entity,
after that step's collision and trigger callbacks. Writing `Broken = false` mends it where it was first made; the solver
pulls the bodies back together over the next ticks, not at once. Writing `Broken = true` removes a joint without the
callback.

```luau
--!strict
export type Weld = ScriptInstance & {
	BrokeAt: number,
}

local Weld = {}

function Weld.OnCreate(self: Weld)
	self.BrokeAt = -1
end

function Weld.OnJointBreak(self: Weld, force: number, torque: number)
	self.BrokeAt = Time.GetTick()
	Log.Info(string.format("the weld broke under %.0f N and %.0f N m", force, torque))
end

return Script.Define("Weld", Weld)
```

The force is measured per collision step, so set a threshold well away from the load the joint carries at rest (read
it with `GetForce` first): a joint near its threshold breaks on a step's peak, and at a `Simulation.FixedHz` below 60 a
tick holds several collision steps. A script that wants damage accumulated over several hits sums `GetForce` itself.

## Things to know

- Destroying a joint's connected entity leaves the joint naming nothing: it reports `PHYSICS_JOINT_INVALID` once (a
  script error). Clear `ConnectedBody`, remove the joint or destroy the joint's entity first.
- A body created again (its RigidBody changed, its entity switched off and on) gets its joints back where they were
  made, so a door keeps its zero and its limits. A change of `ConnectedBody`, `Anchor` or `Axis`, or moving the joint's
  entity to another body, makes the joint again from the poses of that moment; a `DistanceJoint`'s new `Anchor` or
  `ConnectedAnchor` applies at the next physics step.
- Long chains of very different masses stretch at the solver's default steps: keep link masses alike, or raise the
  joints' `VelocitySteps` and `PositionSteps`.
- A long gear train jammed against a strong crank gives a little at the crank's first steps and creeps back; the
  couplings' `VelocitySteps` make it firm. A train run into a limit (a tumbler at its stop) rebounds a few times before it
  settles: wait for it before reading the hold. Jolt's pulley and path limits act once passed at a step's start, so a fast
  approach overshoots by a step before it is pushed back.
- A path joint's motor forms its spring from the body's effective mass at the anchor's path point, its rotation included:
  an anchor far from the centre of a light body makes a `Position` motor soft and slow. Keep the anchor near the body's
  centre (or hold its rotation with `Rotation`).
- A path joint's `GetTorque` leaves out the turning its track does at each position step, so a cart a `ToPath` track
  turns steadily reads near 0 N m; read the cart's facing to see the track turn it.
