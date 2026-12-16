--!strict
-- Entity fingerprints (M71, Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decisions 3A to 3C; Ninth
-- Bell's brief N01) in Fingerprints.scene (Fingerprints.jsonl, IdSeed 6801), in every run mode: equal state at two ticks
-- gives equal fingerprints; a prop moved 1 cm changes its own only; the lens's filter ignores a MaterialParameters tint; a
-- subtree's fingerprint follows its members and its shape; Body Full, Pose and None; the skip checks, compared one tick
-- after the placement (a rail-driven citizen and its placed twin with Body None; a prop that neither loop touches, equal
-- with Body Full in a living loop and, after a Scene.Reload, a skipping loop where the citizen is placed rather than
-- walked; a re-placed resting prop is never compared, correction 3); Scene.GetFingerprints in order; and the refusals. The cases share one play session (Isolation Suite) and restore what they change; the last ones see the
-- scene replacement: a case that requests it returns in the requesting tick, and the next checks the reloaded scene in
-- its new VM, what it compares carried in the load parameters.
local LENS = { "NavAgent", "MaterialParameters", "RenderLayer" }

local function find(name: string): Entity
	local entity = Scene.FindByName(name)
	assert(entity, "the scene holds " .. name)
	return entity
end

local function body(name: string): RigidBody
	return find(name).RigidBody :: RigidBody
end

return Test.Suite("Fingerprints", function()
	Test.Case("equal state at two ticks gives equal fingerprints", function()
		Test.WaitUntil(function()
			return body("PropA"):IsSleeping() and body("PileTop"):IsSleeping()
		end, 240)
		local names = { "Ground", "PropA", "PropB", "PileBottom", "PileMiddle", "PileTop", "Citizen" }
		local before = {}
		for index, name in names do
			before[index] = find(name):GetFingerprint()
		end
		Test.WaitTicks(30)
		for index, name in names do
			Test.ExpectEqual(find(name):GetFingerprint(), before[index])
		end
		Test.ExpectEqual(#before[1], 16)
	end)

	Test.Case("a prop moved 1 cm changes its own fingerprint only", function()
		local a, b = find("PropA"), find("PropB")
		local pile = { find("PileBottom"), find("PileMiddle"), find("PileTop") }
		local beforeA, beforeB = a:GetFingerprint(), b:GetFingerprint()
		local beforePile = Scene.GetFingerprints(pile)
		local transform = a.Transform :: Transform
		transform.Translation += vector.create(0.01, 0, 0)
		Test.Expect(a:GetFingerprint() ~= beforeA, "the moved prop's fingerprint changes")
		Test.ExpectEqual(b:GetFingerprint(), beforeB)
		Test.WaitTicks(1)
		Test.Expect(a:GetFingerprint() ~= beforeA, "and stays changed after the step that teleports it")
		Test.ExpectEqual(b:GetFingerprint(), beforeB)
		local pileNow = Scene.GetFingerprints(pile)
		for index = 1, 3 do
			Test.ExpectEqual(pileNow[index], beforePile[index])
		end
	end)

	Test.Case("a MaterialParameters tint leaves the lens's filtered fingerprint unchanged", function()
		local citizen = find("Citizen")
		local lens: FingerprintOptions = { Subtree = true, Exclude = LENS, Body = "Pose" }
		local filtered = citizen:GetFingerprint(lens)
		local whole = citizen:GetFingerprint({ Subtree = true })
		local tint = find("Head").MaterialParameters :: MaterialParameters
		tint.EmissiveStrength = 2
		Test.ExpectEqual(citizen:GetFingerprint(lens), filtered)
		Test.Expect(citizen:GetFingerprint({ Subtree = true }) ~= whole, "the unfiltered subtree sees the tint")
		tint.EmissiveStrength = 0
		Test.ExpectEqual(citizen:GetFingerprint({ Subtree = true }), whole)
	end)

	Test.Case("a subtree's fingerprint changes with a member and with its shape", function()
		local citizen, head, arm = find("Citizen"), find("Head"), find("Arm")
		local subtree: FingerprintOptions = { Subtree = true }
		local shape: FingerprintOptions = { Subtree = true, Members = false }
		local original, originalShape = citizen:GetFingerprint(subtree), citizen:GetFingerprint(shape)
		Test.Expect(original ~= citizen:GetFingerprint(), "the subtree is not the root alone")
		local transform = arm.Transform :: Transform
		local at = transform.Translation
		transform.Translation = at + vector.create(0, 0.1, 0)
		Test.Expect(citizen:GetFingerprint(subtree) ~= original, "a member's component counts")
		transform.Translation = at
		Test.ExpectEqual(citizen:GetFingerprint(subtree), original)
		arm:SetParent(head, false)
		Test.Expect(citizen:GetFingerprint(shape) ~= originalShape, "the shape counts without members")
		arm:SetParent(citizen, false)
		Test.ExpectEqual(citizen:GetFingerprint(shape), originalShape)
		Test.ExpectEqual(citizen:GetFingerprint(subtree), original)
	end)

	Test.Case("Body Pose ignores velocities and sleep, None ignores the body", function()
		local prop = find("PropB")
		Test.WaitUntil(function()
			return body("PropB"):IsSleeping()
		end, 240)
		local full, pose, none = prop:GetFingerprint({ Body = "Full" }), prop:GetFingerprint({ Body = "Pose" }), prop:GetFingerprint({ Body = "None" })
		Test.ExpectEqual(prop:GetFingerprint(), full)
		Test.Expect(pose ~= full and none ~= pose, "each form reads its own part")
		body("PropB"):WakeUp()
		Test.Expect(prop:GetFingerprint({ Body = "Full" }) ~= full, "the sleep byte is Full's")
		Test.ExpectEqual(prop:GetFingerprint({ Body = "Pose" }), pose)
		Test.ExpectEqual(prop:GetFingerprint({ Body = "None" }), none)
	end)

	Test.Case("a rail-driven citizen and its placed twin agree with Body None a tick after the placement", function()
		local citizen, twin = find("Citizen"), find("Twin")
		local target = vector.create(3, 0.5, 2)
		local walker = citizen:GetScript("Walker")
		walker:WalkTo(target, 10)
		Test.WaitUntil(function()
			return not walker:IsWalking()
		end, 60)
		local transform = twin.Transform :: Transform
		transform.Translation = target
		Test.WaitTicks(1)
		local rail: FingerprintOptions = { Subtree = true, Members = false, Body = "None" }
		Test.ExpectEqual(citizen:GetFingerprint(rail), twin:GetFingerprint(rail))
		Test.Expect(citizen:GetFingerprint({ Subtree = true, Body = "None" }) ~= twin:GetFingerprint({ Subtree = true, Body = "None" }),
			"with members their names differ")
	end)

	Test.Case("Scene.GetFingerprints answers in order, as one call each", function()
		local entities = { find("PropB"), find("Ground"), find("PropA") }
		local options: FingerprintOptions = { Include = { "Transform", "RigidBody" }, Body = "Pose" }
		local listed = Scene.GetFingerprints(entities, options)
		Test.ExpectEqual(#listed, 3)
		-- Body None in the list's call too, so each FingerprintBody value of its options is counted.
		local bare = Scene.GetFingerprints(entities, { Body = "None" })
		for index, entity in entities do
			Test.ExpectEqual(listed[index], entity:GetFingerprint(options))
			Test.ExpectEqual(bare[index], entity:GetFingerprint({ Body = "None" }))
		end
		Test.ExpectEqual(#Scene.GetFingerprints({}), 0)
	end)

	Test.Case("fingerprints refuse unknown components, bad options and destroyed entities", function()
		local prop = find("PropA")
		local function refuses(call: () -> (), text: string)
			local ok, message = pcall(call)
			Test.Expect(not ok and string.find(tostring(message), text, 1, true) ~= nil, "refused: " .. tostring(message))
		end
		refuses(function()
			prop:GetFingerprint({ Include = { "MaterialParameter" } })
		end, "MaterialParameter")
		refuses(function()
			prop:GetFingerprint({ Body = "Velocity" } :: any)
		end, "Body")
		refuses(function()
			prop:GetFingerprint({ Members = 1 } :: any)
		end, "Members")
		refuses(function()
			prop:GetFingerprint({ Colour = true } :: any)
		end, "Colour")
		local many = {}
		for index = 1, 65 do
			many[index] = "Transform"
		end
		refuses(function()
			prop:GetFingerprint({ Exclude = many })
		end, "64")
		-- An entity pending destruction is read until the flush, as every Entity read is (M20); Scene.GetFingerprints takes
		-- live entities only. After the flush both refuse it.
		local temporary = Scene.CreateEntity("Temporary")
		Scene.Destroy(temporary)
		Test.ExpectEqual(#temporary:GetFingerprint(), 16)
		refuses(function()
			Scene.GetFingerprints({ prop, temporary })
		end, "entities[2]")
		Test.WaitTicks(1)
		refuses(function()
			temporary:GetFingerprint()
		end, "was destroyed")
		refuses(function()
			Scene.GetFingerprints({ prop, temporary })
		end, "entities[2]")
	end)

	Test.Case("an untouched prop at rest is recorded in the living loop", function()
		Test.WaitUntil(function()
			return body("Rester"):IsSleeping()
		end, 600)
		-- The next case runs in the reloaded scene's VM, so the value travels in the load parameters.
		Scene.Reload({ Rester = find("Rester"):GetFingerprint({ Body = "Full" }) })
	end)

	Test.Case("in the skipping loop the citizen is placed and the untouched prop agrees with Body Full", function()
		local citizen = find("Citizen")
		local transform = citizen.Transform :: Transform
		Test.Expect(transform.Translation.x < 0.1, "the reloaded scene starts the citizen at home")
		transform.Translation = vector.create(3, 0.5, 2)
		Test.WaitTicks(1)
		Test.WaitUntil(function()
			return body("Rester"):IsSleeping()
		end, 600)
		local lived = Scene.GetLoadParameters().Rester
		Test.Expect(type(lived) == "string", "the living loop's value came with the reload")
		Test.ExpectEqual(find("Rester"):GetFingerprint({ Body = "Full" }), lived)
	end)
end)
