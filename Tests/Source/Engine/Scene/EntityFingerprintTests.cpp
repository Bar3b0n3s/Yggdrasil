#include "TestsPCH.h"

#include "Engine/Scene/EntityFingerprint.h"

#include "Engine/Core/Hash.h"
#include "Engine/Core/Json/JsonWriter.h"
#include "Engine/Reflection/ComponentInfo.h"
#include "Engine/Reflection/RandomValueGenerator.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/Components/HingeJointComponent.h"
#include "Engine/Scene/Components/MaterialParametersComponent.h"
#include "Engine/Scene/Components/MeshRendererComponent.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Components/UnknownComponentsComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Session/PlaySession.h"
#include "Support/PhysicsTestScene.h"
#include "Support/SceneTestFixture.h"
#include "Support/TestTimeout.h"

#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>

// Entity fingerprints (M71, Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3A; Architecture §5.1,
// §9.7): a pure function of an entity's or subtree's simulated state, without the tick, its own id or world-level blocks,
// filtered by component, with its body's state in full, by pose or not at all; equal state gives equal values at different
// ticks, in every configuration and at Jolt thread counts 0, 1 and 8 (the pile's committed constants).

namespace Engine {

	namespace {

		// The fingerprints of a small pile after PileTicks ticks: every box's (Body Full, in creation order) and every box's
		// pose (Body Pose, Members false), each list combined by XXH64 of its values' little-endian bytes. Recorded by M71's
		// W71.1 from the Debug build and verified equal in Release (§9.1, §9.7); a change of physics or of the fingerprint's
		// layout that legitimately changes them updates them with the reason in the change's review.
		constexpr uint64_t CommittedPileFingerprints = 0x429a44467373b13b;
		constexpr uint64_t CommittedPilePoseFingerprints = 0xc1d70e3b7a6c98fb;
		constexpr uint32_t PileTicks = 240;

		uint64_t Fingerprint(const PlaySession& session, UUID entity, const EntityFingerprintOptions& options = {})
		{
			const UUID entities[] = { entity };
			const Result<std::vector<uint64_t>> fingerprints = session.ComputeEntityFingerprints(entities, options);
			REQUIRE_MESSAGE(fingerprints.has_value(), fingerprints.error().ToString());
			return fingerprints->front();
		}

		// The fingerprint of `entity` in an edit scene (no physics).
		uint64_t Fingerprint(const Scene& scene, UUID entity, const EntityFingerprintOptions& options = {})
		{
			const Result<EntityFingerprintFilter> filter = ResolveEntityFingerprintFilter(scene.GetTypeRegistry(), {}, options);
			REQUIRE_MESSAGE(filter.has_value(), filter.error().ToString());
			const UUID entities[] = { entity };
			const Result<std::vector<uint64_t>> fingerprints = ComputeEntityFingerprints({ .RuntimeScene = &scene }, entities, *filter);
			REQUIRE_MESSAGE(fingerprints.has_value(), fingerprints.error().ToString());
			return fingerprints->front();
		}

		Scope<PlaySession> StartSession(Test::SceneTestFixture& fixture)
		{
			Result<Scope<PlaySession>> session = Test::StartPhysicsSession(fixture, Test::MakePhysicsSessionSpecification(fixture));
			REQUIRE_MESSAGE(session.has_value(), session.error().ToString());
			return std::move(*session);
		}

		bool IsSleeping(const PlaySession& session, UUID entity)
		{
			const Result<bool> sleeping = session.GetPhysics().IsSleeping(entity);
			REQUIRE(sleeping.has_value());
			return *sleeping;
		}

		void PatchTransform(PlaySession& session, UUID entity, const std::function<void(TransformComponent&)>& patch)
		{
			Entity found = session.GetScene().FindEntityByID(entity);
			REQUIRE(found.IsValid());
			found.Patch<TransformComponent>(patch);
		}

		uint64_t CombineFingerprints(std::span<const uint64_t> fingerprints)
		{
			XXH64Hasher hasher(0);
			for (const uint64_t fingerprint : fingerprints)
				hasher.UpdateU64(fingerprint);
			return hasher.Digest();
		}

		struct PileFingerprints
		{
			uint64_t Full = 0;
			uint64_t Pose = 0;
		};

		// 27 boxes in a 3 x 3 x 3 stack, each layer offset a little so it settles with many contacts, over a ground.
		PileFingerprints RunFingerprintPile(uint32_t workerThreads)
		{
			const Test::ScopedWorkerThreadCount threads(workerThreads);
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(Test::AddGround(scene));
			std::vector<UUID> boxes;
			for (int layer = 0; layer < 3; ++layer)
			{
				for (int row = 0; row < 3; ++row)
				{
					for (int column = 0; column < 3; ++column)
					{
						const glm::vec3 position(static_cast<float>(column) * 1.125f + 0.125f * static_cast<float>(layer % 2), 0.5f + static_cast<float>(layer) * 1.0625f,
							static_cast<float>(row) * 1.125f - 0.0625f * static_cast<float>(layer));
						boxes.push_back(Test::AddBoxBody(scene, "Box", position, glm::vec3(0.5f), BodyType::Dynamic).GetUUID());
					}
				}
			}
			const Scope<PlaySession> session = StartSession(fixture);
			Test::RunTicks(*session, PileTicks);
			const Result<std::vector<uint64_t>> full = session->ComputeEntityFingerprints(boxes, {});
			REQUIRE_MESSAGE(full.has_value(), full.error().ToString());
			const Result<std::vector<uint64_t>> pose = session->ComputeEntityFingerprints(boxes, { .Members = false, .Body = FingerprintBody::Pose });
			REQUIRE_MESSAGE(pose.has_value(), pose.error().ToString());
			return { .Full = CombineFingerprints(*full), .Pose = CombineFingerprints(*pose) };
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("EntityFingerprint: equal states at different ticks give equal fingerprints")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			const UUID ground = Test::AddGround(scene).GetUUID();
			const UUID box = Test::AddBoxBody(scene, "Box", glm::vec3(0.0f, 0.5f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic).GetUUID();
			const UUID marker = scene.CreateEntity("Marker").GetUUID();
			const Scope<PlaySession> session = StartSession(fixture);
			Test::RunTicks(*session, 120);
			REQUIRE(IsSleeping(*session, box));

			const uint64_t hash = session->ComputeStateHash();
			const std::vector<uint64_t> before = { Fingerprint(*session, ground), Fingerprint(*session, box), Fingerprint(*session, marker) };
			Test::RunTicks(*session, 60);
			const std::vector<uint64_t> after = { Fingerprint(*session, ground), Fingerprint(*session, box), Fingerprint(*session, marker) };
			CHECK(after == before);
			// The world hash holds the tick; a fingerprint never does.
			CHECK(session->ComputeStateHash() != hash);
			CHECK(FormatEntityFingerprint(0x0123456789abcdefull) == "0123456789abcdef");
		}

		TEST_CASE("EntityFingerprint: moving an isolated body by 1 cm changes only its fingerprint")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			const UUID ground = Test::AddGround(scene).GetUUID();
			const UUID moved = Test::AddBoxBody(scene, "Moved", glm::vec3(-5.0f, 0.5f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic).GetUUID();
			const UUID still = Test::AddBoxBody(scene, "Still", glm::vec3(5.0f, 0.5f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic).GetUUID();
			const Scope<PlaySession> session = StartSession(fixture);
			Test::RunTicks(*session, 120);
			REQUIRE(IsSleeping(*session, still));
			const uint64_t groundBefore = Fingerprint(*session, ground);
			const uint64_t movedBefore = Fingerprint(*session, moved);
			const uint64_t stillBefore = Fingerprint(*session, still);

			PatchTransform(*session, moved, [](TransformComponent& transform)
			{
				transform.Translation.x += 0.01f;
			});
			CHECK(Fingerprint(*session, moved) != movedBefore);
			CHECK(Fingerprint(*session, still) == stillBefore);
			CHECK(Fingerprint(*session, ground) == groundBefore);
			// And after the step that teleports it: still only its own.
			Test::RunTicks(*session, 1);
			CHECK(Fingerprint(*session, moved) != movedBefore);
			CHECK(Fingerprint(*session, still) == stillBefore);
			CHECK(Fingerprint(*session, ground) == groundBefore);
		}

		TEST_CASE("EntityFingerprint: an excluded component never changes the fingerprint")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity citizen = scene.CreateEntity("Citizen");
			citizen.AddComponent<MeshRendererComponent>();
			citizen.AddComponent<MaterialParametersComponent>();
			const UUID id = citizen.GetUUID();
			const Scope<PlaySession> session = StartSession(fixture);
			const EntityFingerprintOptions lens{ .Exclude = { "MaterialParameters", "RenderLayer" } };
			const uint64_t filtered = Fingerprint(*session, id, lens);
			uint64_t unfiltered = Fingerprint(*session, id);
			// The lens writes the tint every tick: the filtered fingerprint never moves, the full one does.
			for (int tick = 1; tick <= 5; ++tick)
			{
				session->GetScene().FindEntityByID(id).Patch<MaterialParametersComponent>([tick](MaterialParametersComponent& parameters)
				{
					parameters.EmissiveStrength = static_cast<float>(tick);
				});
				Test::RunTicks(*session, 1);
				CHECK(Fingerprint(*session, id, lens) == filtered);
				const uint64_t now = Fingerprint(*session, id);
				CHECK(now != unfiltered);
				unfiltered = now;
			}
			// Include keeps only what it names: a Transform-only fingerprint ignores the tint too.
			const EntityFingerprintOptions transformOnly{ .Include = std::vector<std::string>{ "Transform" } };
			const uint64_t transform = Fingerprint(*session, id, transformOnly);
			session->GetScene().FindEntityByID(id).Patch<MaterialParametersComponent>([](MaterialParametersComponent& parameters)
			{
				parameters.Opacity = 0.5f;
			});
			CHECK(Fingerprint(*session, id, transformOnly) == transform);
		}

		TEST_CASE("EntityFingerprint: a subtree fingerprint changes with any member and with its shape")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity root = scene.CreateEntity("Root");
			Entity a = scene.CreateEntity("A", root);
			Entity b = scene.CreateEntity("B", root);
			Entity c = scene.CreateEntity("C", b);
			const EntityFingerprintOptions subtree{ .Subtree = true };
			const uint64_t original = Fingerprint(scene, root.GetUUID(), subtree);
			CHECK(original != Fingerprint(scene, root.GetUUID()));

			c.SetName("C2"); // a member's member
			CHECK(Fingerprint(scene, root.GetUUID(), subtree) != original);
			c.SetName("C");
			CHECK(Fingerprint(scene, root.GetUUID(), subtree) == original);
			a.Patch<TransformComponent>([](TransformComponent& transform) // a member's component
			{
				transform.Translation.y = 1.0f;
			});
			CHECK(Fingerprint(scene, root.GetUUID(), subtree) != original);
			a.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation.y = 0.0f;
			});
			CHECK(Fingerprint(scene, root.GetUUID(), subtree) == original);

			// Its shape: C moved under A changes the depths' order even where no member's own stream (without members) does.
			const EntityFingerprintOptions shapeOnly{ .Subtree = true, .Members = false };
			const uint64_t shape = Fingerprint(scene, root.GetUUID(), shapeOnly);
			REQUIRE(scene.SetParent(c, a, std::nullopt, false).has_value());
			CHECK(Fingerprint(scene, root.GetUUID(), shapeOnly) != shape);
			REQUIRE(scene.SetParent(c, b, std::nullopt, false).has_value());
			CHECK(Fingerprint(scene, root.GetUUID(), shapeOnly) == shape);
			CHECK(Fingerprint(scene, root.GetUUID(), subtree) == original);
			// A member added changes it; a disabled member is kept (its flag counts with Members).
			Entity d = scene.CreateEntity("D", a);
			CHECK(Fingerprint(scene, root.GetUUID(), subtree) != original);
			scene.DestroyEntity(d);
			CHECK(Fingerprint(scene, root.GetUUID(), subtree) == original);
			a.SetActive(false);
			CHECK(Fingerprint(scene, root.GetUUID(), subtree) != original);
			CHECK(Fingerprint(scene, root.GetUUID(), shapeOnly) == shape);
		}

		TEST_CASE("EntityFingerprint: Body Pose ignores velocities, sleep and kept state; None ignores bodies")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			static_cast<void>(Test::AddGround(scene));
			const UUID box = Test::AddBoxBody(scene, "Box", glm::vec3(0.0f, 0.5f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic).GetUUID();
			Entity door = Test::AddBoxBody(scene, "Door", glm::vec3(6.0f, 1.0f, 0.0f), glm::vec3(0.5f, 1.0f, 0.05f), BodyType::Dynamic);
			door.AddComponent<HingeJointComponent>(HingeJointComponent{ .Anchor = glm::vec3(-0.5f, 0.0f, 0.0f), .Axis = glm::vec3(0.0f, 1.0f, 0.0f) });
			const UUID doorId = door.GetUUID();
			const Scope<PlaySession> session = StartSession(fixture);
			Test::RunTicks(*session, 120);
			REQUIRE(IsSleeping(*session, box));

			const EntityFingerprintOptions full{};
			const EntityFingerprintOptions pose{ .Body = FingerprintBody::Pose };
			const EntityFingerprintOptions none{ .Body = FingerprintBody::None };
			const uint64_t fullBefore = Fingerprint(*session, box, full);
			const uint64_t poseBefore = Fingerprint(*session, box, pose);
			const uint64_t noneBefore = Fingerprint(*session, box, none);
			CHECK(poseBefore != fullBefore);
			CHECK(noneBefore != poseBefore);

			// Woken, the sleep byte moves: only Full sees it.
			REQUIRE(session->GetPhysics().WakeUp(box).has_value());
			const uint64_t fullAwake = Fingerprint(*session, box, full);
			CHECK(fullAwake != fullBefore);
			CHECK(Fingerprint(*session, box, pose) == poseBefore);
			CHECK(Fingerprint(*session, box, none) == noneBefore);
			// A velocity set before the step that moves the pose: only Full sees it.
			REQUIRE(session->GetPhysics().SetLinearVelocity(box, glm::vec3(0.0f, 0.0f, 2.0f)).has_value());
			CHECK(Fingerprint(*session, box, full) != fullAwake);
			CHECK(Fingerprint(*session, box, pose) == poseBefore);
			CHECK(Fingerprint(*session, box, none) == noneBefore);
			// The step moves the body and its Transform: every form changes.
			Test::RunTicks(*session, 1);
			CHECK(Fingerprint(*session, box, pose) != poseBefore);
			CHECK(Fingerprint(*session, box, none) != noneBefore);

			// Kept state: a disabled door keeps its joint frames and no body. Full holds the frames; Pose holds nothing of them,
			// so it equals the fingerprint read without any physics; None never reads physics at all.
			session->GetScene().FindEntityByID(doorId).SetActive(false);
			Test::RunTicks(*session, 1);
			const Scene& runtime = session->GetScene();
			const auto withoutPhysics = [&runtime, doorId](FingerprintBody body)
			{
				const Result<EntityFingerprintFilter> filter = ResolveEntityFingerprintFilter(runtime.GetTypeRegistry(), {}, { .Body = body });
				REQUIRE(filter.has_value());
				const UUID entities[] = { doorId };
				const Result<std::vector<uint64_t>> fingerprints = ComputeEntityFingerprints({ .RuntimeScene = &runtime }, entities, *filter);
				REQUIRE(fingerprints.has_value());
				return fingerprints->front();
			};
			CHECK(Fingerprint(*session, doorId, full) != withoutPhysics(FingerprintBody::Full));
			CHECK(Fingerprint(*session, doorId, pose) == withoutPhysics(FingerprintBody::Pose));
			CHECK(Fingerprint(*session, doorId, none) == withoutPhysics(FingerprintBody::None));
		}

		TEST_CASE("EntityFingerprint: a kinematic body moved to a pose and one placed there agree with Body None")
		{
			// The kinematic walker and its twin, compared one tick after the placement (correction 3: a placement read in the
			// same tick sees the body's old pose).
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			const UUID walker = Test::AddBoxBody(scene, "Walker", glm::vec3(0.0f, 0.5f, 0.0f), glm::vec3(0.5f), BodyType::Kinematic).GetUUID();
			const UUID twin = Test::AddBoxBody(scene, "Twin", glm::vec3(0.0f, 0.5f, 20.0f), glm::vec3(0.5f), BodyType::Kinematic).GetUUID();
			const glm::vec3 target(2.0f, 0.5f, 3.0f);
			const Scope<PlaySession> session = StartSession(fixture);
			for (int step = 1; step <= 10; ++step)
			{
				PatchTransform(*session, walker, [step, &target](TransformComponent& transform)
				{
					transform.Translation = step == 10 ? target : glm::vec3(0.0f, 0.5f, 0.0f) + (target - glm::vec3(0.0f, 0.5f, 0.0f)) * (0.1f * static_cast<float>(step));
				});
				Test::RunTicks(*session, 1);
			}
			PatchTransform(*session, twin, [&target](TransformComponent& transform)
			{
				transform.Translation = target;
			});
			Test::RunTicks(*session, 1);
			const EntityFingerprintOptions rail{ .Members = false, .Body = FingerprintBody::None };
			CHECK(Fingerprint(*session, walker, rail) == Fingerprint(*session, twin, rail));
			// With members their names differ.
			CHECK(Fingerprint(*session, walker, { .Body = FingerprintBody::None }) != Fingerprint(*session, twin, { .Body = FingerprintBody::None }));

			// A Dynamic prop the game leaves alone (correction 3): a crate resting on a ground under gravity, untouched in a living
			// loop, where the citizen walks, and in a skipping loop, where the citizen is placed by a Transform write. After the
			// same ticks its Full fingerprints are equal.
			const EntityFingerprintOptions full{};
			const EntityFingerprintOptions bodyPose{ .Exclude = { "Transform" }, .Body = FingerprintBody::Pose };
			const glm::vec3 home(0.0f, 0.5f, 0.0f);
			const auto runLoop = [&full, &target, &home](bool skip)
			{
				Test::SceneTestFixture loop;
				static_cast<void>(Test::AddGround(loop.GetScene()));
				const UUID crate = Test::AddBoxBody(loop.GetScene(), "Crate", glm::vec3(-6.0f, 0.5f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic).GetUUID();
				const UUID citizen = Test::AddBoxBody(loop.GetScene(), "Citizen", home, glm::vec3(0.5f), BodyType::Kinematic).GetUUID();
				const Scope<PlaySession> live = StartSession(loop);
				for (int step = 1; step <= 10; ++step)
				{
					if (!skip || step == 10)
					{
						PatchTransform(*live, citizen, [step, skip, &target, &home](TransformComponent& transform)
						{
							transform.Translation = skip || step == 10 ? target : home + (target - home) * (0.1f * static_cast<float>(step));
						});
					}
					Test::RunTicks(*live, 1);
				}
				Test::RunTicks(*live, 120);
				REQUIRE(IsSleeping(*live, crate));
				return Fingerprint(*live, crate, full);
			};
			CHECK(runLoop(true) == runLoop(false));

			// The limit correction 3 documents: a placement wakes a resting Dynamic body, which settles again under gravity and
			// contact from a state the living body never had, so a crate nudged to rest in one loop and re-placed at its rest
			// pose in another does not reach its bits, even by its body's pose alone (the W71.1 record's measured pair).
			const auto restOnGround = [&bodyPose](const std::function<void(PlaySession&, UUID)>& act, PhysicsPose* restPose)
			{
				Test::SceneTestFixture loop;
				static_cast<void>(Test::AddGround(loop.GetScene()));
				Entity crate = Test::AddBoxBody(loop.GetScene(), "Crate", glm::vec3(0.0f, 0.5f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic);
				Test::PatchRigidBody(crate, [](RigidBodyComponent& rigidBody)
				{
					rigidBody.LinearDamping = 5.0f;
					rigidBody.AngularDamping = 5.0f;
				});
				const UUID id = crate.GetUUID();
				const Scope<PlaySession> live = StartSession(loop);
				const auto rest = [&live, id]()
				{
					Test::RunTicks(*live, 1);
					for (int tick = 0; tick < 600 && !IsSleeping(*live, id); ++tick)
						Test::RunTicks(*live, 1);
					REQUIRE(IsSleeping(*live, id));
					Test::RunTicks(*live, 1);
				};
				rest();
				act(*live, id);
				rest();
				if (restPose != nullptr)
				{
					const std::optional<PhysicsBodyReport> body = live->GetPhysics().GetBodyInfo(id);
					REQUIRE(body.has_value());
					*restPose = body->Pose;
				}
				return Fingerprint(*live, id, bodyPose);
			};
			PhysicsPose rest;
			const uint64_t nudged = restOnGround([](PlaySession& session, UUID id)
			{
				REQUIRE(session.GetPhysics().SetLinearVelocity(id, glm::vec3(3.0f, 0.0f, 0.0f)).has_value());
			}, &rest);
			CHECK(rest.Position.x > 0.1f);
			const uint64_t replaced = restOnGround([&rest](PlaySession& session, UUID id)
			{
				PatchTransform(session, id, [&rest](TransformComponent& transform)
				{
					transform.Translation = rest.Position;
					transform.Rotation = rest.Rotation;
				});
			}, nullptr);
			CHECK_NE(replaced, nudged);
		}

		TEST_CASE("EntityFingerprint: the entity's own id is left out, and Members false leaves its name, parent, flag and tags out")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity parent = scene.CreateEntity("Parent");
			Entity other = scene.CreateEntity("Other");
			Entity first = scene.CreateEntity("Crate", parent);
			Entity second = scene.CreateEntity("Crate", parent);
			for (const Entity& crate : { first, second })
			{
				crate.AddTag("Prop");
				crate.AddComponent<MaterialParametersComponent>();
			}
			const EntityFingerprintOptions bare{ .Members = false };
			// Equal content under another id compares equal.
			CHECK(first.GetUUID() != second.GetUUID());
			CHECK(Fingerprint(scene, first.GetUUID()) == Fingerprint(scene, second.GetUUID()));

			second.SetName("Barrel");
			CHECK(Fingerprint(scene, first.GetUUID()) != Fingerprint(scene, second.GetUUID()));
			CHECK(Fingerprint(scene, first.GetUUID(), bare) == Fingerprint(scene, second.GetUUID(), bare));
			REQUIRE(scene.SetParent(second, other, std::nullopt, false).has_value());
			second.SetActive(false);
			second.AddTag("Moved");
			CHECK(Fingerprint(scene, first.GetUUID(), bare) == Fingerprint(scene, second.GetUUID(), bare));
			second.SetName("Crate");
			REQUIRE(scene.SetParent(second, parent, std::nullopt, false).has_value());
			CHECK(Fingerprint(scene, first.GetUUID()) != Fingerprint(scene, second.GetUUID())); // the flag and the tag
			second.SetActive(true);
			second.RemoveTag("Moved");
			CHECK(Fingerprint(scene, first.GetUUID()) == Fingerprint(scene, second.GetUUID()));
			// A component still counts without members.
			second.Patch<MaterialParametersComponent>([](MaterialParametersComponent& parameters)
			{
				parameters.Opacity = 0.25f;
			});
			CHECK(Fingerprint(scene, first.GetUUID(), bare) != Fingerprint(scene, second.GetUUID(), bare));
		}

		TEST_CASE("EntityFingerprint: every serialized field reaches the fingerprint")
		{
			// Over every component the serializer writes, with random values (Reflection/RandomValueGenerator): an object and a
			// copy with one field taken from another random object give differing field streams exactly when their canonical
			// JSON differs; equal objects equal streams. The fingerprint's filter holds every such component.
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			RandomValueGenerator generator(*registry, 0x71f1);
			const Result<EntityFingerprintFilter> filter = ResolveEntityFingerprintFilter(*registry, {}, {});
			REQUIRE(filter.has_value());
			size_t written = 0;
			size_t compared = 0;
			for (const ComponentInfo* info : registry->GetComponents())
			{
				if (!info->HasFlag(ComponentFlags::Serializable) || info->HasFlag(ComponentFlags::EntityLevel) || info->GetHostOps() == nullptr)
					continue;
				++written;
				CAPTURE(info->GetName());
				const auto stream = [info](const void* object)
				{
					std::vector<std::byte> bytes;
					const Status appended = info->AppendHashBytes(object, bytes);
					REQUIRE_MESSAGE(appended.has_value(), appended.error().ToString());
					return XXH64(std::span<const std::byte>(bytes));
				};
				const auto json = [info](const void* object)
				{
					const Result<Json> value = info->ToJson(object);
					REQUIRE_MESSAGE(value.has_value(), value.error().ToString());
					const Result<std::string> text = JsonWriter::Write(*value, JsonStyle::Minified);
					REQUIRE(text.has_value());
					return *text;
				};
				const TypeOps& ops = info->GetType().GetOps();
				for (int round = 0; round < 4; ++round)
				{
					const ObjectPtr base = info->CreateDefault();
					generator.Randomize(*info, base.get());
					const ObjectPtr copy = info->CreateDefault();
					ops.Copy(copy.get(), base.get());
					CHECK(stream(copy.get()) == stream(base.get()));
					const ObjectPtr donor = info->CreateDefault();
					generator.Randomize(*info, donor.get());
					for (const StructInfo::HashPlanStep& step : info->GetHashPlan())
					{
						CAPTURE(step.Field->GetName());
						const ObjectPtr mixed = info->CreateDefault();
						ops.Copy(mixed.get(), base.get());
						step.Type->GetOps().Copy(step.Field->GetAddress(mixed.get()), step.Field->GetAddress(donor.get()));
						CHECK((json(mixed.get()) == json(base.get())) == (stream(mixed.get()) == stream(base.get())));
						++compared;
					}
				}
			}
			CHECK(filter->Components.size() == written);
			CHECK(compared > 1000);
		}

		TEST_CASE("EntityFingerprint: native and unknown components are fingerprinted by their canonical text")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			Entity entity = scene.CreateEntity("Spinner");
			UnknownComponentsComponent preserved;
			preserved.Components.push_back({ .Name = "Native.Spinner", .Version = 1, .Data = VariantValue(Json{ { "Speed", 90 }, { "Axis", "Y" } }) });
			preserved.Components.push_back({ .Name = "FutureComponent", .Version = 1, .Data = VariantValue(Json{ { "Size", 2 } }) });
			entity.AddComponent<UnknownComponentsComponent>(preserved);
			const UUID id = entity.GetUUID();
			const std::vector<std::string> natives = { "Native.Spinner" };
			const auto fingerprint = [&scene, &natives, id](const EntityFingerprintOptions& options)
			{
				const Result<EntityFingerprintFilter> filter = ResolveEntityFingerprintFilter(scene.GetTypeRegistry(), natives, options);
				REQUIRE_MESSAGE(filter.has_value(), filter.error().ToString());
				const UUID entities[] = { id };
				const Result<std::vector<uint64_t>> fingerprints = ComputeEntityFingerprints({ .RuntimeScene = &scene }, entities, *filter);
				REQUIRE(fingerprints.has_value());
				return fingerprints->front();
			};
			const auto rewrite = [&entity, &preserved](size_t index, Json value)
			{
				preserved.Components[index].Data = VariantValue(std::move(value));
				entity.RemoveComponent<UnknownComponentsComponent>();
				entity.AddComponent<UnknownComponentsComponent>(preserved);
			};
			const EntityFingerprintOptions everything{};
			const EntityFingerprintOptions withoutNative{ .Exclude = natives };
			const EntityFingerprintOptions nativeOnly{ .Include = natives };
			const EntityFingerprintOptions transformOnly{ .Include = std::vector<std::string>{ "Transform" } };
			const uint64_t all = fingerprint(everything);
			const uint64_t excluded = fingerprint(withoutNative);
			const uint64_t only = fingerprint(nativeOnly);
			const uint64_t transform = fingerprint(transformOnly);

			// The same text again changes nothing.
			rewrite(0, Json{ { "Speed", 90 }, { "Axis", "Y" } });
			CHECK(fingerprint(everything) == all);
			// The native component's text changes: what holds it changes.
			rewrite(0, Json{ { "Speed", 91 }, { "Axis", "Y" } });
			CHECK(fingerprint(everything) != all);
			CHECK(fingerprint(nativeOnly) != only);
			CHECK(fingerprint(withoutNative) == excluded);
			CHECK(fingerprint(transformOnly) == transform);
			// The unknown component counts only without Include.
			const uint64_t allBefore = fingerprint(everything);
			const uint64_t onlyBefore = fingerprint(nativeOnly);
			rewrite(1, Json{ { "Size", 3 } });
			CHECK(fingerprint(everything) != allBefore);
			CHECK(fingerprint(withoutNative) != excluded);
			CHECK(fingerprint(nativeOnly) == onlyBefore);
			// An unknown component cannot be named.
			const Result<EntityFingerprintFilter> named = ResolveEntityFingerprintFilter(scene.GetTypeRegistry(), natives, { .Exclude = { "FutureComponent" } });
			CHECK_FALSE(named.has_value());
		}

		TEST_CASE("EntityFingerprint: an unknown component name, a list over 64 names and a non-finite value are refused, located")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			const TypeRegistry& registry = scene.GetTypeRegistry();
			const Result<EntityFingerprintFilter> unknown = ResolveEntityFingerprintFilter(registry, {}, { .Include = std::vector<std::string>{ "Transform", "MaterialParameter" } });
			REQUIRE_FALSE(unknown.has_value());
			CHECK(unknown.error().GetCode() == ErrorCode::InvalidArgument);
			CHECK(unknown.error().GetLocation().JsonPointer == "/Include/1");
			REQUIRE_FALSE(unknown.error().GetIssues().empty());
			CHECK(unknown.error().GetIssues().front().Suggestions.front() == "MaterialParameters");
			// An entity-level component is no fingerprinted component either: Members covers it.
			const Result<EntityFingerprintFilter> entityLevel = ResolveEntityFingerprintFilter(registry, {}, { .Exclude = { "Name" } });
			REQUIRE_FALSE(entityLevel.has_value());
			CHECK(entityLevel.error().GetLocation().JsonPointer == "/Exclude/0");

			EntityFingerprintOptions tooMany;
			tooMany.Exclude.assign(MaxFingerprintComponentNames + 1, "Transform");
			const Result<EntityFingerprintFilter> over = ResolveEntityFingerprintFilter(registry, {}, tooMany);
			REQUIRE_FALSE(over.has_value());
			CHECK(over.error().GetCode() == ErrorCode::InvalidArgument);
			CHECK(over.error().GetLocation().JsonPointer == "/Exclude");
			tooMany.Exclude.resize(MaxFingerprintComponentNames);
			CHECK(ResolveEntityFingerprintFilter(registry, {}, tooMany).has_value());

			const Result<EntityFingerprintFilter> filter = ResolveEntityFingerprintFilter(registry, {}, {});
			REQUIRE(filter.has_value());
			Entity good = scene.CreateEntity("Good");
			Entity bad = scene.CreateEntity("Bad");
			bad.AddComponent<MaterialParametersComponent>();
			bad.Patch<MaterialParametersComponent>([](MaterialParametersComponent& parameters)
			{
				parameters.Opacity = std::numeric_limits<float>::infinity();
			});
			const UUID entities[] = { good.GetUUID(), bad.GetUUID() };
			const Result<std::vector<uint64_t>> nonFinite = ComputeEntityFingerprints({ .RuntimeScene = &scene }, entities, *filter);
			REQUIRE_FALSE(nonFinite.has_value());
			CHECK(nonFinite.error().GetCode() == ErrorCode::Validation);
			CHECK(nonFinite.error().GetLocation().JsonPointer == "/1/Components/MaterialParameters/Opacity");
			CHECK(nonFinite.error().GetMessageText().find("/Bad") != std::string::npos);

			const UUID missing[] = { good.GetUUID(), UUID(0x71ull) };
			const Result<std::vector<uint64_t>> notFound = ComputeEntityFingerprints({ .RuntimeScene = &scene }, missing, *filter);
			REQUIRE_FALSE(notFound.has_value());
			CHECK(notFound.error().GetCode() == ErrorCode::NotFound);
			CHECK(notFound.error().GetLocation().JsonPointer == "/1");
			const std::vector<UUID> many(MaxFingerprintEntities + 1, good.GetUUID());
			const Result<std::vector<uint64_t>> tooManyEntities = ComputeEntityFingerprints({ .RuntimeScene = &scene }, many, *filter);
			REQUIRE_FALSE(tooManyEntities.has_value());
			CHECK(tooManyEntities.error().GetCode() == ErrorCode::InvalidArgument);
		}

		TEST_CASE("EntityFingerprint: a pile's fingerprints match committed constants at Jolt thread counts 0, 1 and 8")
		{
			Test::SetTestCaseTimeLimit(240.0);
			const PileFingerprints none = RunFingerprintPile(0);
			const PileFingerprints one = RunFingerprintPile(1);
			const PileFingerprints eight = RunFingerprintPile(8);
			INFO("pile fingerprints: ", std::format("{:016x} {:016x}", none.Full, none.Pose));
			CHECK(one.Full == none.Full);
			CHECK(eight.Full == none.Full);
			CHECK(one.Pose == none.Pose);
			CHECK(eight.Pose == none.Pose);
			// One committed value for every configuration (§9.1: a configuration-dependent result is a bug).
			CHECK(none.Full == CommittedPileFingerprints);
			CHECK(none.Pose == CommittedPilePoseFingerprints);
		}
	}

}
