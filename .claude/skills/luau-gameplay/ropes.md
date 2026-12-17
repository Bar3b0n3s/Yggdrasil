# Ropes in scripts

Ropes (M70, Architecture §9.14) are cables: a `Rope` on the entity whose body holds its start (the hoist's sheave at
`Anchor`), its end on `ConnectedBody` at `ConnectedAnchor` (null: a world point), or hanging free (`Attached` false).
The load hangs on a load path Jolt solves with every body's mass, so a 300 kg load under a 2,250 kg aircraft pulls the
aircraft as it should; the cable beside it sags, swings in the scene's `Wind`, stretches (`Stiffness` is EA), rests on
and wraps round bodies, and slides over them by a capstan's rule. A `RopeRenderer` beside it draws the cable as a tube
that keeps `MinScreenWidth` pixels however far away.

## A hoist and its winch

`WinchSpeed` (m/s, positive paying out) is the winch's command: the rope ramps to it at `WinchAcceleration` and writes
`Length` each tick, stopping at `MinLength` and `MaxLength`. Reeling in stalls while the start's tension is above
`WinchMaxForce` (0 never stalls). `GetWinchSpeed` reads what it does, `GetTension` what the drum feels (0 while slack).

```luau
--!strict
export type Hoist = ScriptInstance & {
	Rate: number,
}

local Hoist = {}

Hoist.Fields = {
	Rate = Field.Number(1, { Tooltip = "The winch's speed in metres per second" }),
}

function Hoist.OnFixedUpdate(self: Hoist, dt: number)
	local rope = self.Entity.Rope
	local body = self.Entity.RigidBody
	if rope == nil or body == nil then
		return
	end
	if Input.IsKeyPressed("J") then
		rope.WinchSpeed = self.Rate
	elseif Input.IsKeyPressed("K") then
		rope.WinchSpeed = -self.Rate
	end
	-- Hold the aircraft up against its load: its weight and the rope's pull on it after the last step, fed forward.
	local pull = rope:GetStartForce()
	body:AddForce(-pull - Physics.GetGravity() * body.Mass)
end

return Script.Define("Hoist", Hoist)
```

The rope's reads come from the last physics step: `GetStartForce` and `GetEndForce` (the pull on each end's body, N,
world space), `GetStartPosition`, `GetEndPosition`, `GetStartVelocity`, `GetEndVelocity`, `GetPathLength` (the stretched
path the load hangs on, along its wraps), `GetPoints` (the cable) and `GetContacts`. A rope not in force (disabled, its
start's body gone) has no reading: its methods raise.

## Lines and buckets

- **A long line.** A 60 m line under a free aircraft swings as a two-body pendulum; give the aircraft its own hover and
  feed the rope's pull forward, as above, or it sinks with its load.
- **A filling bucket.** Write the bucket's `RigidBody.Mass` each tick as it fills (a body's mass changes in place,
  keeping its handle, contacts, joints and ropes); the rope reads the new weight at the next step.
- **Power lines.** A slack `Rope` between two posts (`MassPerMetre`, `Damping` for the swing's decay) sags as a
  catenary and comes to rest; it wakes when a body moves into it.
- **A stretcher sling.** Put the rope's end on a light ring (`ConnectedBody` the ring) and hang the stretcher from it by
  four straps, each a light capsule body with a `PointJoint` to the ring at its top and, on a child entity, a
  `PointJoint` to its corner of the stretcher at its bottom ([joints.md](joints.md)'s four-point sling without the
  spreader). Give the straps' joints `VelocitySteps` 16 when the ring is much lighter than its load, and keep each
  strap's capsule clear of the ring, where the four meet: lowered and winched back at 1 m/s, the stretcher stays level
  (FeatureTest's `RopeSling.scene`).

## Wraps and the capstan

A cable over a body wraps it: the load path bends there, and the run holds the cable until one side's tension passes
`e^(mu theta)` times the other's, `mu` the combined friction `sqrt(Rope.Friction * surface friction)` and `theta` the
cable's turning round the body; then it slips toward the heavier side. A taut cable pressed over an edge holds against a
crosswind by the same friction, and the load path pulls the run along the edge toward its shortest path, so a load
hung over a ledge sways in the wind not much farther than on a free cable, and never drifts along the ledge. `GetContacts` lists where the cable touched
(`RopeContact`: `Point`, `Normal`, `Entity`, `Distance`, `Wrap` for a contact the load path bends round);
`IsTouching` says whether it touched anything. `CollideRopes` lets ropes rest on and wrap each other.

## Breaking and picking up

Above `BreakForce` (N) the rope lets go of its end: `Broken` turns true and every `Behaviour` on the rope's entity gets
`OnRopeBreak(self, tension)`. Writing `Broken` false attaches it again, lengthened to the path when shorter (at most
`MaxLength`), so a mend never yanks. Picking up a load is the same rule: a free rope (`Attached` false) whose script
sets `ConnectedBody` to the load in reach and then `Attached` true picks it up without a jerk.

## Wind

The cable's drag (`DragCoefficient` on `Radius`) blows in the scene's `Wind`, sampled at each point at the tick's time
(the field `Wind:Sample` reads). Phase 15's local wind will reach it through the session's air hook (Architecture
§9.14), with the same result where no zone blows; scripts set neither.

## Things to know

- One rope per entity: put a second rope on a child entity.
- A rope's start is on the body of the `RigidBody` at or above its entity (or the solid collider there).
- `VelocitySteps` raises the load path's solver iterations for a heavy load on a light hook.
- A rope with no body at its start, a `ConnectedBody` that resolves to no body, both ends on one body or a `Length`
  outside [`MinLength`, `MaxLength`] is not made: validation reports `PHYSICS_ROPE_INVALID`.
