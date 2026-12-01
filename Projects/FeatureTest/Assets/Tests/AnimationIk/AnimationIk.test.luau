--!strict
-- Inverse kinematics and additive layers in every run mode (M57; Docs/Decisions/0077-m57-ik-and-additive-layers.md
-- decision 3M; AnimationIk.jsonl, IdSeed 5401). AnimationIk.scene holds four IkRig.gltf instances. The Stander, under a
-- CharacterController on the 30-degree Dune, grounds both legs; the Walker beside it walks up the Dune once Jump starts it.
-- The Driver rides the Cart's lap (IkDirector) with its hands on the Wheel's grips, an additive Lean layer weighted by the
-- Wheel's turn and a Lamp on its right hand. The Goat looks at the Visitor through its neck, head and eyes, with a Bell on
-- its head. Each case starts the scene afresh (Isolation "Case"). A case resumes in a tick's Tasks phase, after that
-- tick's OnFixedUpdate (IkDirector has already moved the Cart for the tick's solve) and before its AnimationSystem phase,
-- so Animator:GetJointTransform reads the last tick's solved pose: a check compares the hands with the grips as they
-- were at that solve (read one tick earlier, GripGoals), or holds the world for a tick (Time.PauseWorld) to read the
-- Lamp with its hand in one frame. The seated driver's case (M57's merge over M55, decision 3K) seats the Stander in the
-- Driver's place by M55's seating recipe (Assets/Scripts/Riding/Seating.luau, the luau-gameplay skill's), with the
-- Driver's arms on the grips, for a lap of the Cart, then stands it at an exit.

local MILLIMETRE = 1e-3
-- S12's tolerance: a sole on the ground, a hand on its grip.
local TOLERANCE = 0.02
-- The rig's ankles stand FootHeight (8 cm) above its soles.
local FOOT_HEIGHT = 0.08
-- The Driver's hands sit at their limbs' Position in their grips' axes, 2 cm toward the Driver.
local GRIP_OFFSET = vector.create(0, 0, -0.02)
local DRIVER = "/Cart/Driver/Armature"
local GOAT = "/Goat/Armature"
-- IkDirector's loop: the Cart turns round it at 0.6 rad/s.
local LOOP_SPEED = 0.6

local Seating = require("../../Scripts/Riding/Seating")

local function Find(path: string): Entity
	local entity = Scene.FindByPath(path)
	assert(entity, `{path} exists`)
	return entity :: Entity
end

local function Ik(path: string): AnimatorIk
	local ik = Find(path).AnimatorIk
	assert(ik, `{path} holds an AnimatorIk`)
	return ik :: AnimatorIk
end

local function Joint(animatorPath: string, joint: string): (vector, Quat)
	local animator = Find(animatorPath).Animator
	assert(animator, `{animatorPath} holds an Animator`)
	local position, rotation = (animator :: Animator):GetJointTransform(joint)
	assert(position and rotation, `{animatorPath} poses {joint}`)
	return position :: vector, rotation :: Quat
end

local function Degrees(a: vector, b: vector): number
	return math.deg(math.acos(math.clamp(vector.dot(vector.normalize(a), vector.normalize(b)), -1, 1)))
end

-- The angle of a rotation, from its vector part (precise near 0).
local function RotationDegrees(rotation: Quat): number
	return math.deg(2 * math.asin(math.min(vector.magnitude(vector.create(rotation.x, rotation.y, rotation.z)), 1)))
end

local function HeadForward(): vector
	local _, rotation = Joint(GOAT, "Head")
	return rotation * vector.create(0, 0, 1)
end

-- The Dune's hit straight down through `position` (the queries also hit the character's own capsule).
local function DuneBelow(position: vector): RaycastHit
	for _, hit in Physics.RaycastAll(position + vector.create(0, 0.5, 0), vector.create(0, -1, 0), 2) do
		if hit.Entity.Name == "Dune" then
			return hit
		end
	end
	error(`no Dune under {position}`)
end

-- Where the hands' limbs aim this tick: each grip's position plus its rotation times the limb's Position, as the tick's
-- solve, still to come, reads them.
local function GripGoals(): { vector }
	local goals = {}
	for _, side in { "L", "R" } do
		local grip = Find(`/Cart/Wheel/Grip{side}`).Transform
		table.insert(goals, grip.WorldPosition + grip.WorldRotation * GRIP_OFFSET)
	end
	return goals
end

-- The hands of the last solve (the Driver's, or those of the rig at `animatorPath`) against the goals GripGoals read
-- before it.
local function ExpectHandsOn(goals: { vector }, tolerance: number, animatorPath: string?)
	for index, side in { "L", "R" } do
		local distance = vector.magnitude(Joint(animatorPath or DRIVER, `Hand{side}`) - goals[index])
		Test.Expect(distance <= tolerance, `Hand{side} is {distance} m from its grip`)
	end
end

-- Holds the world for one tick, so the next reads see the Cart, the solved pose and the attachments of one tick.
local function HoldWorld()
	Time.PauseWorld()
	Test.WaitTicks(1)
end

-- An attachment's world position against its bone's: the joint's position plus its rotation times the Offset.
local function ExpectOnBone(path: string, animatorPath: string, bone: string)
	local attachment = Find(path).BoneAttachment
	assert(attachment, `{path} holds a BoneAttachment`)
	local position, rotation = Joint(animatorPath, bone)
	local expected = position + rotation * (attachment :: BoneAttachment).Offset
	local actual = Find(path).Transform.WorldPosition
	Test.Expect(vector.magnitude(actual - expected) <= MILLIMETRE, `{path} is within 1 mm of {bone} ({actual} against {expected})`)
end

return Test.Suite("AnimationIk", function()
	Test.Case("the scene holds its AnimatorIks as authored, and GetJointNames lists the rig's joints", function()
		local names = (Find(GOAT).Animator :: Animator):GetJointNames()
		Test.ExpectEqual(#names, 18)
		Test.ExpectEqual(names[1], "Pelvis")
		Test.ExpectEqual(names[4], "Head")
		Test.ExpectEqual(names[18], "FootR")
		local stander = Ik("/Stander/Rig/Armature")
		Test.ExpectEqual(#stander.Limbs, 2)
		Test.Expect(stander.Limbs[1].Ground and stander.Limbs[2].Ground, "the Stander's legs are grounded")
		Test.ExpectEqual(stander.Ground.Pelvis, "Pelvis")
		Test.ExpectEqual(stander.Ground.Layers[1], "Default")
		local driver = Ik(DRIVER)
		local target = driver.Limbs[1].Target
		Test.Expect(target ~= nil and (target :: Entity).Name == "GripL", "the Driver's left hand holds GripL")
		Test.ExpectNear(driver.Limbs[1].Position, GRIP_OFFSET, 1e-6)
		Test.ExpectNear(driver.Limbs[2].RotationWeight, 0.5, 1e-6)
		local layers = (Find(DRIVER).Animator :: Animator).Layers
		Test.Expect(layers[2].Additive and not layers[1].Additive, "the Driver's Lean is its additive second layer")
		local goat = Ik(GOAT)
		Test.ExpectEqual(goat.LookAt.Neck, "Neck")
		Test.ExpectEqual(goat.LookAt.RightEye, "EyeR")
		Test.ExpectNear(goat.LookAt.Forward, vector.create(0, 0, 2), 1e-6)
		Test.ExpectNear(goat.LookAt.MaxYaw, 60, 1e-6)
	end)

	Test.Case("the Stander's soles rest on the Dune within 2 cm and its pelvis lowers", function()
		Test.WaitTicks(90)
		for _, foot in { "FootL", "FootR" } do
			local position = Joint("/Stander/Rig/Armature", foot)
			local hit = DuneBelow(position)
			local height = vector.dot(position - hit.Point, hit.Normal)
			Test.Expect(math.abs(height - FOOT_HEIGHT) <= TOLERANCE, `{foot} stands {height} m above the Dune along its normal`)
		end
		local left = Joint("/Stander/Rig/Armature", "FootL")
		local right = Joint("/Stander/Rig/Armature", "FootR")
		Test.Expect(left.y > right.y + 0.05, "the left foot stands uphill of the right one")
		local offset = Ik("/Stander/Rig/Armature").PelvisOffset
		Test.Expect(offset < 0 and offset >= -0.5, `the pelvis dropped {offset} m, within MaxPelvisDrop`)
	end)

	Test.Case("the Driver's hands stay on the Wheel's grips through 120 ticks of the lap", function()
		Test.InjectKey("D", "Down")
		local goals = GripGoals()
		for tick = 1, 120 do
			Test.WaitTicks(1)
			if tick == 60 then
				Test.InjectKey("D", "Up")
				Test.InjectKey("A", "Down")
			end
			-- S12's check is 2 cm; the solve puts each hand on its grip within 1 mm at every tick.
			ExpectHandsOn(goals, MILLIMETRE)
			goals = GripGoals()
		end
		Test.InjectKey("A", "Up")
	end)

	Test.Case("a driver seated by M55's recipe holds its hands within 2 cm of the grips through a lap, and stands on grounded feet after its exit", function()
		-- The Stander takes the Driver's place: a Seat where the Driver sat, the recipe's Sit with the Stander's rig (its
		-- Ground.Weight 0 while seated), and the rig's grounded legs joined by the Driver's arms, whose targets are the grips.
		local arms = Ik(DRIVER).Limbs
		Find("/Cart/Driver"):Destroy()
		local stander = Find("/Stander")
		local rig = Find("/Stander/Rig/Armature")
		local ik = Ik("/Stander/Rig/Armature")
		local legs = ik.Limbs
		local seat = Scene.CreateEntity("Seat", Find("/Cart"))
		seat.Transform.Translation = vector.create(0, 0.05, -0.3)
		local kept = Seating.Sit(stander, seat, rig)
		Test.ExpectEqual(ik.Ground.Weight, 0, "seated, the rig's feet ground nothing")
		local limbs = table.clone(legs)
		table.insert(limbs, arms[1])
		table.insert(limbs, arms[2])
		ik.Limbs = limbs

		-- One whole lap of the Cart, the hands checked at every tick against the grips one tick earlier (S12's 2 cm).
		local rider = "/Cart/Seat/Stander/Rig/Armature"
		local ticks = math.ceil(2 * math.pi / LOOP_SPEED / Time.GetFixedDeltaTime())
		local goals = GripGoals()
		for _ = 1, ticks do
			Test.WaitTicks(1)
			ExpectHandsOn(goals, TOLERANCE, rider)
			goals = GripGoals()
		end
		Test.ExpectEqual(ik.Ground.Weight, 0, "the feet stay ungrounded through the lap")
		Test.ExpectNear(ik.PelvisOffset, 0, 1e-6, "and the pelvis is not lowered toward the Cart's floor")

		-- The exit: a point on the Ground beside the loop, clear of the Cart. The recipe's Stand gives the weight back.
		local exit = Scene.CreateEntity("Exit")
		exit.Transform.Translation = vector.create(5, 0, 5.5)
		Test.Expect(Seating.Stand(stander, { exit }, kept, 0.05, rig), "the exit point is free")
		ik.Limbs = legs
		Test.ExpectEqual(ik.Ground.Weight, 1, "standing, the rig's feet ground again")
		Test.WaitTicks(90)
		Test.Expect(stander.CharacterController ~= nil and stander:GetParent() == nil, "the Stander is a character again")
		for _, foot in { "FootL", "FootR" } do
			local position = Joint("/Stander/Rig/Armature", foot)
			Test.Expect(math.abs(position.y - FOOT_HEIGHT) <= TOLERANCE, `{foot} stands {position.y} m above the Ground`)
		end
	end, { TimeoutTicks = 900 })

	Test.Case("the additive Lean turns the Driver's spine by its delta at the Wheel's turn and leaves the base pose at weight 0", function()
		local director = Find("/Director"):GetScript("IkDirector")
		local function SpineDegrees(): number
			local _, pelvis = Joint(DRIVER, "Pelvis")
			local _, spine = Joint(DRIVER, "Spine")
			return RotationDegrees(pelvis:Inverse() * spine)
		end
		Test.WaitTicks(2)
		Test.ExpectNear(SpineDegrees(), 0, 0.05, "without a turn the spine keeps the base pose")
		Test.InjectKey("D", "Down")
		Test.WaitTicks(30)
		Test.ExpectEqual(director.Steer, 30)
		-- At the full turn the Lean's weight is 0.5: half its 20 degrees about the spine's Z.
		Test.ExpectNear(SpineDegrees(), 10, 0.1, "the Lean adds half its delta")
		local _, pelvis = Joint(DRIVER, "Pelvis")
		local _, spine = Joint(DRIVER, "Spine")
		local relative = pelvis:Inverse() * spine
		Test.Expect(math.abs(relative.z) > 0.08 and math.abs(relative.x) < 1e-3 and math.abs(relative.y) < 1e-3, "about Z")
		Test.InjectKey("D", "Up")
		Test.WaitTicks(30)
		Test.ExpectEqual(director.Steer, 0)
		Test.ExpectNear(SpineDegrees(), 0, 0.05, "at weight 0 the spine is back at the base pose")
	end)

	Test.Case("the Goat's head follows the Visitor inside its limits and holds at its limit beyond", function()
		Test.WaitTicks(30)
		local head = Joint(GOAT, "Head")
		local toVisitor = Find("/Visitor").Transform.WorldPosition - head
		Test.Expect(Degrees(HeadForward(), toVisitor) <= 1, "the head faces the Visitor within 1 degree")
		Test.Expect(Degrees(Ik(GOAT).LookDirection, toVisitor) <= 1, "LookDirection points at the Visitor")
		-- Far to the Goat's left (+X), 85 degrees round: the head turns to its MaxYaw, 60 degrees, and holds there.
		Find("/Visitor").Transform.Translation = vector.create(8, head.y, -2)
		Test.WaitTicks(30)
		local forward = HeadForward()
		Test.ExpectNear(math.deg(math.atan2(forward.x, forward.z)), 60, 1, "the head holds at MaxYaw")
		Test.WaitTicks(10)
		Test.ExpectNear(math.deg(math.atan2(HeadForward().x, HeadForward().z)), 60, 1, "and stays there")
	end)

	Test.Case("SetLimbTarget, SetLimbWeight and SetLookAt are in force at the tick a task wrote them", function()
		local driver = Ik(DRIVER)
		Test.WaitTicks(2)
		local point = Find("/Cart/Wheel/GripL").Transform.WorldPosition + vector.create(0, 0.08, 0)
		driver:SetLimbTarget(1, point)
		Test.Expect(driver.Limbs[1].Target == nil, "a point clears the limb's Target")
		Test.ExpectNear(driver.Limbs[1].Position, point, 1e-5)
		Test.WaitTicks(1)
		Test.Expect(vector.magnitude(Joint(DRIVER, "HandL") - point) <= MILLIMETRE, "the hand reached the point")
		driver:SetLimbTarget(1, Find("/Cart/Wheel/GripL"), Quat.Identity())
		local grip = Find("/Cart/Wheel/GripL").Transform.WorldPosition
		Test.WaitTicks(1)
		Test.Expect(vector.magnitude(Joint(DRIVER, "HandL") - grip) <= MILLIMETRE, "the hand holds the grip itself")
		driver:SetLimbWeight(1, 0)
		grip = Find("/Cart/Wheel/GripL").Transform.WorldPosition
		Test.WaitTicks(1)
		Test.Expect(vector.magnitude(Joint(DRIVER, "HandL") - grip) > 0.1, "at weight 0 the hand keeps its animated pose")
		driver:SetLimbWeight(1, 1, 0.25)
		Test.ExpectNear(driver.Limbs[1].RotationWeight, 0.25, 1e-6)
		grip = Find("/Cart/Wheel/GripL").Transform.WorldPosition
		Test.WaitTicks(1)
		Test.Expect(vector.magnitude(Joint(DRIVER, "HandL") - grip) <= MILLIMETRE, "back on the grip")
		-- The rotation weight turns the hand toward its goal's rotation (the grip's: the limb's Rotation is the identity) a
		-- part of the way at 0.25 and all of it at 1; each grip rotation read before the tick that solves on it.
		local turned = {}
		for _, rotationWeight in { 0, 0.25, 1 } do
			driver:SetLimbWeight(1, 1, rotationWeight)
			local gripRotation = Find("/Cart/Wheel/GripL").Transform.WorldRotation
			Test.WaitTicks(1)
			local _, hand = Joint(DRIVER, "HandL")
			table.insert(turned, RotationDegrees(hand:Inverse() * gripRotation))
		end
		Test.Expect(turned[2] < turned[1] - 1 and turned[2] > turned[3] + 1,
			`RotationWeight 0.25 turns the hand a part of the way ({turned[1]}, {turned[2]}, {turned[3]} degrees)`)
		Test.Expect(turned[3] < 0.5, "RotationWeight 1 turns it all the way")

		local goat = Ik(GOAT)
		goat:SetLookAt(nil)
		Test.ExpectEqual(goat.LookAt.Weight, 0)
		Test.Expect(goat.LookAt.Target ~= nil, "nil keeps the target")
		Test.WaitTicks(1)
		local held = goat.LookDirection
		Test.WaitTicks(5)
		Test.ExpectEqual(goat.LookDirection, held, "a look at weight 0 holds its direction")
		local head = Joint(GOAT, "Head")
		goat:SetLookAt(head + vector.create(0, 0, 3), 1)
		Test.WaitTicks(30)
		Test.Expect(Degrees(HeadForward(), vector.create(0, 0, 1)) <= 1, "the head looks at the point ahead")
		goat:SetLookAt(Find("/Visitor"), 0.5)
		Test.ExpectNear(goat.LookAt.Weight, 0.5, 1e-6)
		Test.ExpectEqual((goat.LookAt.Target :: Entity).Name, "Visitor")
		-- At weight 0.5 the head turns a part of the way from its animated forward (+Z) to the Visitor, about 39 degrees round.
		Test.WaitTicks(30)
		local toVisitor = Find("/Visitor").Transform.WorldPosition - Joint(GOAT, "Head")
		Test.Expect(Degrees(HeadForward(), toVisitor) > 5 and Degrees(HeadForward(), vector.create(0, 0, 1)) > 5,
			"at weight 0.5 the head turns a part of the way")
	end)

	Test.Case("the world pause holds the solved pose and the state", function()
		Test.WaitTicks(10)
		Time.PauseWorld()
		Test.WaitTicks(1)
		local hand = Joint(DRIVER, "HandL")
		local offset = Ik("/Stander/Rig/Armature").PelvisOffset
		local look = Ik(GOAT).LookDirection
		local lamp = Find(DRIVER .. "/Lamp").Transform.WorldPosition
		Test.WaitTicks(10)
		Test.ExpectEqual(Joint(DRIVER, "HandL"), hand, "the pause holds the solved hand")
		Test.ExpectEqual(Ik("/Stander/Rig/Armature").PelvisOffset, offset, "and PelvisOffset")
		Test.ExpectEqual(Ik(GOAT).LookDirection, look, "and LookDirection")
		Test.ExpectEqual(Find(DRIVER .. "/Lamp").Transform.WorldPosition, lamp, "and the Lamp")
		Time.ResumeWorld()
		Test.WaitTicks(2)
		local goals = GripGoals()
		Test.WaitTicks(1)
		Test.Expect(Joint(DRIVER, "HandL") ~= hand, "resumed, the lap moves the hand again")
		ExpectHandsOn(goals, MILLIMETRE)
	end)

	Test.Case("the Lamp and the Bell ride the solved joints within 1 mm", function()
		Test.InjectKey("D", "Down")
		for _ = 1, 4 do
			Test.WaitTicks(14)
			HoldWorld()
			ExpectOnBone(DRIVER .. "/Lamp", DRIVER, "HandR")
			ExpectOnBone(GOAT .. "/Bell", GOAT, "Head")
			Time.ResumeWorld()
		end
		Test.InjectKey("D", "Up")
	end)

	Test.Case("every AnimatorIk field reads and writes through the proxy, and the engine's fields refuse writes", function()
		local ik = Ik("/Walker/Rig/Armature")
		local limbs = ik.Limbs
		limbs[1].Weight = 0.5
		ik.Limbs = limbs
		Test.ExpectNear(ik.Limbs[1].Weight, 0.5, 1e-6)
		local lookAt = table.clone(ik.LookAt)
		lookAt.MaxYaw = 45
		ik.LookAt = lookAt
		Test.ExpectNear(ik.LookAt.MaxYaw, 45, 1e-6)
		local ground = table.clone(ik.Ground)
		ground.FootHeight = 0.07
		ik.Ground = ground
		Test.ExpectNear(ik.Ground.FootHeight, 0.07, 1e-6)
		Test.WaitTicks(2)
		Test.Expect(ik.PelvisOffset <= 0, "PelvisOffset reads the Walker's drop")
		Test.Expect(vector.magnitude(ik.LookDirection) > 0.99, "LookDirection reads the Walker's look")
		Test.Expect(not pcall(function()
			(ik :: any).PelvisOffset = -0.1
		end), "PelvisOffset is the engine's")
		Test.Expect(not pcall(function()
			(ik :: any).LookDirection = vector.create(1, 0, 0)
		end), "LookDirection is the engine's")
	end)
end)
