#include "TestsPCH.h"

#include "Engine/Scene/PhysicsSystem.h"

#include "Engine/Core/Profiler.h"
#include "Engine/Scene/Components/BoxColliderComponent.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/MeshColliderComponent.h"
#include "Engine/Scene/Components/MeshRendererComponent.h"
#include "Engine/Scene/Components/RelationshipComponent.h"
#include "Engine/Scene/Components/RigidBodyComponent.h"
#include "Engine/Scene/Components/SphereColliderComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Support/DeathTest.h"
#include "Support/ExpectLog.h"
#include "Support/PhysicsTestScene.h"
#include "Support/SceneTestFixture.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

// M65 (Docs/Decisions/0087-m65-island-streaming.md decisions 3A and 3B): the structure's marks, the incremental
// composition by units, its whole compositions and the cause record. The names are the Roadmap's M65 acceptance, verbatim.

namespace Engine {

	namespace {

		// A runtime scene and its PhysicsSystem, stepped as the session steps them (a transform update, the step hooks, the
		// destroy flush).
		class CompositionRig
		{
		public:
			CompositionRig()
				: m_Fixture(1, true)
			{
			}

			[[nodiscard]] Scene& GetScene() { return m_Fixture.GetScene(); }
			[[nodiscard]] PhysicsSystem& GetPhysics() { return *m_Physics; }
			[[nodiscard]] const PhysicsCompositionStats& GetStats() const { return m_Physics->GetCompositionStats(); }

			// Creates the system over the scene as it is, with at most `maxBodies` bodies.
			void Start(uint32_t maxBodies = PhysicsWorldLimits::DefaultMaxBodies)
			{
				TransformSystem::Update(GetScene());
				PhysicsSystemSpecification specification;
				specification.RuntimeScene = &GetScene();
				specification.Limits.MaxBodies = maxBodies;
				Result<Scope<PhysicsSystem>> created = PhysicsSystem::Create(specification);
				REQUIRE_MESSAGE(created.has_value(), created.error().ToString());
				m_Physics = std::move(*created);
			}

			// One tick: the transform update, the step hooks and the destroy flush.
			void Step()
			{
				TransformSystem::Update(GetScene());
				const SimStep step = SimStep::FromTick(m_Tick, 1.0 / 60.0);
				m_Physics->PreStep(step);
				m_Physics->Step(step);
				m_Physics->PostStep(step);
				m_Physics->FlushDestroyed(m_Tick);
				GetScene().FlushPendingDestroys();
				++m_Tick;
			}

			// The destroy flush of the last tick again, as a script's change after the tick's PreStep meets it.
			void FlushInTick()
			{
				m_Physics->FlushDestroyed(m_Tick == 0 ? 0 : m_Tick - 1);
				GetScene().FlushPendingDestroys();
			}

			// Destroys `entity` as a script does after a tick's PreStep: its bodies go at the tick's flush.
			void DestroyInTick(Entity entity)
			{
				GetScene().DestroyEntity(entity);
				m_Physics->FlushDestroyed(m_Tick == 0 ? 0 : m_Tick - 1);
				GetScene().FlushPendingDestroys();
			}

			// The PhysicsSystem::Rebuild zones (one a composition) of `steps` ticks.
			[[nodiscard]] size_t CountRebuilds(uint32_t steps)
			{
				REQUIRE(Profiler::IsInitialized());
				const uint64_t since = Profiler::GetTimeNs();
				for (uint32_t index = 0; index < steps; ++index)
					Step();
				const std::vector<ProfileZone> zones = Profiler::CollectZones(since);
				return static_cast<size_t>(std::ranges::count_if(zones, [](const ProfileZone& zone)
				{
					return zone.Name == "PhysicsSystem::Rebuild";
				}));
			}

			// The body of `entity` as the system reports it; fails the case without one.
			[[nodiscard]] PhysicsBodyReport GetBody(const Entity entity) const
			{
				const std::optional<PhysicsBodyReport> report = m_Physics->GetBodyInfo(entity.GetUUID());
				REQUIRE_MESSAGE(report.has_value(), "no body for ", entity.GetName());
				return *report;
			}
		private:
			Test::SceneTestFixture m_Fixture;
			Scope<PhysicsSystem> m_Physics;
			uint64_t m_Tick = 0;
		};

		// Adds an entity with a MeshCollider whose mesh nothing gives (no Mesh, no MeshRenderer, no asset manager): the
		// composition plans its body and the world refuses it (PHYSICS_INVALID_SHAPE), a refusal the state keeps.
		Entity AddRefusedBody(Scene& scene, std::string_view name)
		{
			Entity entity = scene.CreateEntity(name);
			entity.AddComponent<MeshColliderComponent>();
			return entity;
		}

		void PatchBox(Entity entity, const std::function<void(BoxColliderComponent&)>& patch)
		{
			entity.Patch<BoxColliderComponent>(patch);
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("PhysicsSystem: an entity turned off and on again within a tick composes nothing")
		{
			CompositionRig rig;
			Scene& scene = rig.GetScene();
			static_cast<void>(Test::AddGround(scene));
			const Entity crate = Test::AddBoxBody(scene, "Crate", glm::vec3(0.0f, 0.5f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic);
			const Entity group = scene.CreateEntity("Group");
			static_cast<void>(Test::AddBoxBody(scene, "Wall", glm::vec3(4.0f, 1.0f, 0.0f), glm::vec3(0.5f), std::nullopt, group));
			const Entity hud = scene.CreateEntity("Hud");
			static_cast<void>(scene.CreateEntity("Prompt", hud));
			rig.Start();
			const uint64_t compositions = rig.GetStats().Compositions;

			// A body, a group holding one and an entity without physics, each off and on again before the tick's PreStep:
			// no composition, and every body where it was.
			for (int tick = 0; tick < 10; ++tick)
			{
				for (const Entity entity : { crate, group, hud })
				{
					entity.SetActive(false);
					entity.SetActive(true);
				}
				CHECK(rig.CountRebuilds(1) == 0);
			}
			CHECK(rig.GetStats().Compositions == compositions);
			CHECK(rig.GetPhysics().GetStats().BodyCount == 3);

			// Turned off for a tick, then on: the group's wall goes at the flush and comes back, each a composition.
			group.SetActive(false);
			CHECK(rig.CountRebuilds(1) == 1);
			CHECK(rig.GetPhysics().GetStats().BodyCount == 2);
			group.SetActive(true);
			CHECK(rig.CountRebuilds(1) == 1);
			CHECK(rig.GetPhysics().GetStats().BodyCount == 3);
			CHECK(rig.GetStats().Compositions == compositions + 2);
			CHECK(rig.GetStats().LastComposition.Cause == PhysicsCompositionCause::Enabled);
		}

		TEST_CASE("PhysicsSystem: an entity turned off before the destroy flush and on again before the next look keeps its body")
		{
			// The W65.1 review's finding 1: off in a callback after the tick's PreStep (OnTriggerEnter), the flush takes the body,
			// on again in the frame (OnUpdate): the next look's toggles cancel out, and the body comes back all the same.
			CompositionRig rig;
			Scene& scene = rig.GetScene();
			static_cast<void>(Test::AddGround(scene));
			const Entity crate = Test::AddBoxBody(scene, "Crate", glm::vec3(0.0f, 0.5f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic);
			const Entity group = scene.CreateEntity("Group");
			const Entity wall = Test::AddBoxBody(scene, "Wall", glm::vec3(4.0f, 1.0f, 0.0f), glm::vec3(0.5f), std::nullopt, group);
			Entity walker = scene.CreateEntity("Walker");
			walker.AddComponent<CharacterControllerComponent>();
			Entity other = Test::AddBoxBody(scene, "Other", glm::vec3(-4.0f, 0.5f, 0.0f), glm::vec3(0.5f), std::nullopt);
			rig.Start();
			rig.Step();
			for (const Entity entity : { crate, group, walker })
				entity.SetActive(false);
			rig.FlushInTick();
			CHECK_FALSE(rig.GetPhysics().GetBodyInfo(crate.GetUUID()).has_value());
			for (const Entity entity : { crate, group, walker })
				entity.SetActive(true);
			rig.Step();
			CHECK(rig.GetPhysics().GetBodyInfo(crate.GetUUID()).has_value());
			CHECK(rig.GetPhysics().GetBodyInfo(wall.GetUUID()).has_value());
			CHECK(rig.GetPhysics().GetBodyInfo(walker.GetUUID()).has_value());
			CHECK(rig.GetPhysics().GetStats().CharacterCount == 1);
			CHECK(rig.GetStats().LastComposition.Cause == PhysicsCompositionCause::Enabled);
			// A later composition by units elsewhere passes Debug's full-composition check.
			PatchBox(other, [](BoxColliderComponent& box)
			{
				box.HalfExtents = glm::vec3(0.25f);
			});
			rig.Step();
			CHECK(rig.GetStats().LastUnits == 1);
		}

		TEST_CASE("PhysicsSystem: a physics component written with its own values, or a field the composition never reads, composes nothing and is counted as ignored")
		{
			CompositionRig rig;
			Scene& scene = rig.GetScene();
			static_cast<void>(Test::AddGround(scene));
			Entity crate = Test::AddBoxBody(scene, "Crate", glm::vec3(0.0f, 0.5f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic);
			crate.AddComponent<MeshRendererComponent>();
			Entity walker = scene.CreateEntity("Walker");
			walker.AddComponent<CharacterControllerComponent>();
			rig.Start();
			const PhysicsCompositionStats before = rig.GetStats();

			// Each tick: the crate's collider and body written with their own values, its MeshRenderer's materials (no
			// MeshCollider reads it), and the walker's controller with its own description.
			for (int tick = 0; tick < 5; ++tick)
			{
				PatchBox(crate, [](BoxColliderComponent& box)
				{
					box.HalfExtents = glm::vec3(0.5f);
				});
				Test::PatchRigidBody(crate, [](RigidBodyComponent& body)
				{
					body.Mass = 1.0f;
				});
				walker.Patch<CharacterControllerComponent>([](CharacterControllerComponent& controller)
				{
					controller.Height = 1.8f;
				});
				CHECK(rig.CountRebuilds(1) == 0);
				crate.Patch<MeshRendererComponent>([](MeshRendererComponent& renderer)
				{
					renderer.CastShadows = !renderer.CastShadows;
				});
				CHECK(rig.CountRebuilds(1) == 0);
			}
			const PhysicsCompositionStats& after = rig.GetStats();
			CHECK(after.Compositions == before.Compositions);
			// One mark an entity a look: the crate and the walker in the first tick of each pair, the crate in the second.
			CHECK(after.WritesIgnored == before.WritesIgnored + 15);
			CHECK(after.LastIgnored.Entity == crate.GetUUID());
			CHECK(after.LastIgnored.Component == "MeshRenderer");
			CHECK(after.LastIgnored.Cause == PhysicsCompositionCause::Written);

			// A value that differs composes the crate's unit, and its body follows it.
			PatchBox(crate, [](BoxColliderComponent& box)
			{
				box.HalfExtents = glm::vec3(0.25f);
			});
			CHECK(rig.CountRebuilds(1) == 1);
			CHECK(rig.GetStats().LastUnits == 1);
			CHECK(rig.GetBody(crate).Bounds.Max.x - rig.GetBody(crate).Bounds.Min.x == doctest::Approx(0.5f).epsilon(0.05));
		}

		TEST_CASE("PhysicsSystem: a CharacterController's GravityFactor, InheritGroundVelocity and RideGround apply in place without a composition")
		{
			CompositionRig rig;
			Scene& scene = rig.GetScene();
			Entity walker = scene.CreateEntity("Walker");
			walker.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f, 10.0f, 0.0f);
			});
			walker.AddComponent<CharacterControllerComponent>();
			rig.Start();
			const uint64_t compositions = rig.GetStats().Compositions;

			// Without gravity the walker floats where it is; with it again it falls. Neither write composes.
			walker.Patch<CharacterControllerComponent>([](CharacterControllerComponent& controller)
			{
				controller.GravityFactor = 0.0f;
				controller.InheritGroundVelocity = true;
				controller.RideGround = true;
			});
			CHECK(rig.CountRebuilds(10) == 0);
			CHECK(rig.GetBody(walker).Pose.Position.y == doctest::Approx(10.0f));
			walker.Patch<CharacterControllerComponent>([](CharacterControllerComponent& controller)
			{
				controller.GravityFactor = 1.0f;
			});
			CHECK(rig.CountRebuilds(10) == 0);
			CHECK(rig.GetBody(walker).Pose.Position.y < 9.9f);
			CHECK(rig.GetStats().Compositions == compositions);
			CHECK(rig.GetStats().WritesIgnored == 2);
		}

		TEST_CASE("PhysicsSystem: a change composes only the subtrees it can alter, and its bodies, handles and settings equal a whole composition's")
		{
			// Two scenes built and changed alike; the second keeps a refused body (no mesh for its MeshCollider), so every
			// composition of its is whole. The refused body takes no handle, so the two agree body for body.
			Test::ExpectLog invalidShape(LogLevel::Error, "PHYSICS_INVALID_SHAPE");
			CompositionRig incremental;
			CompositionRig whole;
			struct Content
			{
				Entity Ball, Sliding, Walker, Left, Right, Piece, Scaled;
			};
			const auto build = [](Scene& scene)
			{
				Content content;
				static_cast<void>(Test::AddGround(scene));
				content.Ball = Test::AddSphereBody(scene, "Ball", glm::vec3(-6.0f, 2.0f, 0.0f), 0.5f, BodyType::Dynamic);
				content.Sliding = Test::AddBoxBody(scene, "Sliding", glm::vec3(-3.0f, 0.5f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic);
				content.Walker = scene.CreateEntity("Walker");
				content.Walker.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Translation = glm::vec3(0.0f, 0.1f, 3.0f);
				});
				content.Walker.AddComponent<CharacterControllerComponent>();
				// Two compounds: the left one gathers a collider-only piece, the right one gathers none yet.
				content.Left = Test::AddBoxBody(scene, "Left", glm::vec3(3.0f, 0.5f, 0.0f), glm::vec3(0.5f), BodyType::Kinematic);
				content.Piece = Test::AddBoxBody(scene, "Piece", glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.25f), std::nullopt, content.Left);
				content.Right = Test::AddBoxBody(scene, "Right", glm::vec3(6.0f, 0.5f, 0.0f), glm::vec3(0.5f), BodyType::Kinematic);
				content.Scaled = Test::AddBoxBody(scene, "Scaled", glm::vec3(9.0f, 0.5f, 0.0f), glm::vec3(0.5f), std::nullopt);
				return content;
			};
			const Content a = build(incremental.GetScene());
			const Content b = build(whole.GetScene());
			static_cast<void>(AddRefusedBody(whole.GetScene(), "Refused"));
			incremental.Start();
			whole.Start();
			REQUIRE(whole.GetStats().WholeCompositions == 1);

			// Each body's handle, settings, pose, colliders and bounds alike in both.
			const auto compare = [&](const std::vector<std::pair<Entity, Entity>>& pairs)
			{
				for (const auto& [left, right] : pairs)
				{
					CAPTURE(left.GetName());
					const std::optional<PhysicsBodyReport> first = incremental.GetPhysics().GetBodyInfo(left.GetUUID());
					const std::optional<PhysicsBodyReport> second = whole.GetPhysics().GetBodyInfo(right.GetUUID());
					REQUIRE(first.has_value() == second.has_value());
					if (!first.has_value())
						continue;
					CHECK(first->Handle == second->Handle);
					CHECK(first->MotionType == second->MotionType);
					CHECK(first->IsSensor == second->IsSensor);
					CHECK(first->Layer == second->Layer);
					// Entities made after the second scene's refused one have other ids there.
					if (left.GetUUID() == right.GetUUID())
						CHECK(first->Colliders == second->Colliders);
					CHECK(first->Colliders.size() == second->Colliders.size());
					CHECK(first->Pose.Position == second->Pose.Position);
					CHECK(first->LinearVelocity == second->LinearVelocity);
					CHECK(first->Bounds.Min == second->Bounds.Min);
					CHECK(first->Bounds.Max == second->Bounds.Max);
					CHECK(first->CenterOfMass == second->CenterOfMass);
				}
			};
			const std::vector<std::pair<Entity, Entity>> all = { { a.Ball, b.Ball }, { a.Sliding, b.Sliding }, { a.Walker, b.Walker }, { a.Left, b.Left },
				{ a.Right, b.Right }, { a.Scaled, b.Scaled } };
			const auto both = [&](const std::function<void(const Content&)>& change)
			{
				change(a);
				change(b);
				incremental.Step();
				whole.Step();
			};
			for (int tick = 0; tick < 5; ++tick)
				both([](const Content&) {});
			compare(all);

			// A settings change: the ball's body is created again with its velocity, its unit alone composed.
			both([](const Content& content)
			{
				Test::PatchRigidBody(content.Ball, [](RigidBodyComponent& body)
				{
					body.Mass = 4.0f;
				});
			});
			CHECK(incremental.GetStats().LastUnits == 1);
			CHECK(incremental.GetStats().LastComposition.Entity == a.Ball.GetUUID());
			compare(all);

			// A character re-created for a description change.
			both([](const Content& content)
			{
				content.Walker.Patch<CharacterControllerComponent>([](CharacterControllerComponent& controller)
				{
					controller.Radius = 0.4f;
				});
			});
			CHECK(incremental.GetStats().LastUnits == 1);
			compare(all);

			// A reparent between two compounds: the piece leaves the left body for the right one, both composed.
			both([](const Content& content)
			{
				REQUIRE(content.Piece.GetScene()->SetParent(content.Piece, content.Right).has_value());
			});
			CHECK(incremental.GetStats().LastUnits == 2);
			CHECK(incremental.GetStats().LastComposition.Cause == PhysicsCompositionCause::Moved);
			CHECK(incremental.GetBody(a.Right).Colliders.size() == 2);
			CHECK(incremental.GetBody(a.Left).Colliders.size() == 1);
			compare(all);

			// In one tick, a transform written on another body (its shape changes; the finders name its owner) beside a
			// component change that composes.
			const uint64_t wholeBefore = incremental.GetStats().WholeCompositions;
			both([](const Content& content)
			{
				content.Scaled.Patch<TransformComponent>([](TransformComponent& transform)
				{
					transform.Scale = glm::vec3(2.0f, 1.0f, 2.0f);
				});
				PatchBox(content.Sliding, [](BoxColliderComponent& box)
				{
					box.HalfExtents = glm::vec3(0.4f);
				});
			});
			CHECK(incremental.GetStats().WholeCompositions == wholeBefore);
			compare(all);

			// A reshape the world refuses (a scale below the smallest collider), beside a new body created after it in canonical
			// order in the same composition: the refused body's handle goes to the new one in both, Debug's check names the
			// refusal, and the refusal makes the next composition whole.
			const auto shrink = [](const Entity scaled, float scale)
			{
				scaled.Patch<TransformComponent>([scale](TransformComponent& transform)
				{
					transform.Scale = glm::vec3(scale);
				});
			};
			shrink(a.Scaled, 1.0e-6f);
			shrink(b.Scaled, 1.0e-6f);
			const std::pair<Entity, Entity> late = { Test::AddBoxBody(incremental.GetScene(), "Late", glm::vec3(12.0f, 0.5f, 0.0f), glm::vec3(0.5f), std::nullopt),
				Test::AddBoxBody(whole.GetScene(), "Late", glm::vec3(12.0f, 0.5f, 0.0f), glm::vec3(0.5f), std::nullopt) };
			incremental.Step();
			whole.Step();
			CHECK(incremental.GetStats().WholeCompositions == wholeBefore);
			CHECK_FALSE(incremental.GetPhysics().GetBodyInfo(a.Scaled.GetUUID()).has_value());
			compare(all);
			compare({ late });

			// The scale back, beside a change that composes: whole, and the body is made again.
			const uint64_t wholeAfterRefusal = incremental.GetStats().WholeCompositions;
			shrink(a.Scaled, 1.0f);
			shrink(b.Scaled, 1.0f);
			both([](const Content& content)
			{
				PatchBox(content.Sliding, [](BoxColliderComponent& box)
				{
					box.HalfExtents = glm::vec3(0.45f);
				});
			});
			CHECK(incremental.GetStats().WholeCompositions == wholeAfterRefusal + 1);
			CHECK(incremental.GetPhysics().GetBodyInfo(a.Scaled.GetUUID()).has_value());
			compare(all);
			compare({ late });

			// A body the world refuses at its creation by units (Debug's check names it), then a whole composition.
			static_cast<void>(AddRefusedBody(incremental.GetScene(), "Refused"));
			static_cast<void>(AddRefusedBody(whole.GetScene(), "Refused2"));
			incremental.Step();
			whole.Step();
			CHECK(incremental.GetStats().WholeCompositions == wholeAfterRefusal + 1);
			CHECK(incremental.GetStats().LastUnits == 1);
			both([](const Content& content)
			{
				PatchBox(content.Sliding, [](BoxColliderComponent& box)
				{
					box.HalfExtents = glm::vec3(0.5f);
				});
			});
			CHECK(incremental.GetStats().WholeCompositions == wholeAfterRefusal + 2);
			CHECK(incremental.GetStats().LastUnits == 0);
			compare(all);
			compare({ late });
		}

		TEST_CASE("PhysicsSystem: a look that composes nothing reshapes written bodies in canonical order, as a whole composition does")
		{
			// The W65.1 review's watch item: a tick with a structure change and nothing to compose reshapes the bodies whose
			// shapes were written as a whole pass did, in canonical order (SetShape wakes a body, so the order is the bodies').
			// The second scene makes the same tick whole ("everything"); the two then step alike.
			CompositionRig incremental;
			CompositionRig reference;
			std::vector<Entity> boxes[2];
			for (int side = 0; side < 2; ++side)
			{
				Scene& scene = (side == 0 ? incremental : reference).GetScene();
				static_cast<void>(Test::AddGround(scene));
				for (int index = 0; index < 4; ++index)
				{
					boxes[side].push_back(Test::AddBoxBody(scene, "Box", glm::vec3(0.0f, 0.5f + 1.0f * static_cast<float>(index), 0.0f), glm::vec3(0.5f),
						BodyType::Dynamic));
				}
				// Canonical order against UUID order: the boxes' roots sorted by descending id.
				std::vector<Entity> sorted = boxes[side];
				std::ranges::sort(sorted, [](const Entity a, const Entity b)
				{
					return b.GetUUID() < a.GetUUID();
				});
				for (const Entity box : sorted)
					REQUIRE(scene.SetParent(box, Entity{}).has_value());
			}
			incremental.Start();
			reference.Start();
			for (int tick = 0; tick < 180; ++tick)
			{
				incremental.Step();
				reference.Step();
			}
			for (int side = 0; side < 2; ++side)
			{
				CompositionRig& rig = side == 0 ? incremental : reference;
				for (const Entity box : boxes[side])
				{
					box.Patch<TransformComponent>([](TransformComponent& transform)
					{
						transform.Scale = glm::vec3(0.98f);
					});
				}
				const Entity marker = rig.GetScene().CreateEntity("Marker");
				if (side == 1)
					marker.Patch<RelationshipComponent>([](RelationshipComponent&) {});
			}
			const uint64_t compositions = incremental.GetStats().Compositions;
			for (int tick = 0; tick < 60; ++tick)
			{
				incremental.Step();
				reference.Step();
			}
			CHECK(incremental.GetStats().Compositions == compositions);
			CHECK(reference.GetStats().LastComposition.Cause == PhysicsCompositionCause::Everything);
			for (size_t index = 0; index < boxes[0].size(); ++index)
			{
				CAPTURE(index);
				const PhysicsBodyReport first = incremental.GetBody(boxes[0][index]);
				const PhysicsBodyReport second = reference.GetBody(boxes[1][index]);
				CHECK(first.Handle.GetValue() == second.Handle.GetValue());
				CHECK(first.Pose.Position == second.Pose.Position);
				CHECK(first.LinearVelocity == second.LinearVelocity);
				CHECK(first.IsSleeping == second.IsSleeping);
			}
		}

		TEST_CASE("PhysicsSystem: a composition that would reach MaxBodies composes the whole scene, as before")
		{
			Test::ExpectLog limit(LogLevel::Error, "PHYSICS_LIMIT_EXCEEDED");
			CompositionRig rig;
			Scene& scene = rig.GetScene();
			for (int index = 0; index < 3; ++index)
				static_cast<void>(Test::AddBoxBody(scene, "Wall", glm::vec3(2.0f * static_cast<float>(index), 0.5f, 0.0f), glm::vec3(0.5f), std::nullopt));
			rig.Start(4);
			const uint64_t whole = rig.GetStats().WholeCompositions;
			// The fourth body fits: by units.
			static_cast<void>(Test::AddBoxBody(scene, "Fourth", glm::vec3(8.0f, 0.5f, 0.0f), glm::vec3(0.5f), std::nullopt));
			rig.Step();
			CHECK(rig.GetStats().WholeCompositions == whole);
			CHECK(rig.GetPhysics().GetStats().BodyCount == 4);
			// The fifth would pass the limit: the whole scene is composed, and it is refused in canonical order.
			const Entity fifth = Test::AddBoxBody(scene, "Fifth", glm::vec3(10.0f, 0.5f, 0.0f), glm::vec3(0.5f), std::nullopt);
			rig.Step();
			CHECK(rig.GetStats().WholeCompositions == whole + 1);
			CHECK(rig.GetPhysics().GetStats().BodyCount == 4);
			CHECK_FALSE(rig.GetPhysics().GetBodyInfo(fifth.GetUUID()).has_value());
			// While the limit refuses one, every composition is whole: a wall destroyed in a tick (its body gone at the tick's
			// flush) makes room for the fifth at the next.
			rig.DestroyInTick(scene.FindEntityByPath("/Wall[0]"));
			rig.Step();
			CHECK(rig.GetStats().WholeCompositions == whole + 2);
			CHECK(rig.GetPhysics().GetBodyInfo(fifth.GetUUID()).has_value());
		}

		TEST_CASE("PhysicsSystem: the composition stats name the cause, entity and component of the last composition and of the last ignored mark")
		{
			CompositionRig rig;
			Scene& scene = rig.GetScene();
			Entity crate = Test::AddBoxBody(scene, "Crate", glm::vec3(0.0f, 0.5f, 0.0f), glm::vec3(0.5f), BodyType::Dynamic);
			Entity holder = scene.CreateEntity("Holder");
			rig.Start();
			CHECK(rig.GetStats().Compositions == 1);
			CHECK(rig.GetStats().WholeCompositions == 1);
			CHECK(rig.GetStats().LastComposition.Cause == PhysicsCompositionCause::Setup);
			CHECK(rig.GetStats().LastComposition.Tick == 0);

			for (int tick = 0; tick < 3; ++tick)
				rig.Step();
			// An ignored write at tick 3, then a sphere added at tick 4.
			PatchBox(crate, [](BoxColliderComponent& box)
			{
				box.Offset = glm::vec3(0.0f);
			});
			rig.Step();
			holder.AddComponent<SphereColliderComponent>();
			rig.Step();
			const PhysicsCompositionStats& stats = rig.GetStats();
			CHECK(stats.Compositions == 2);
			CHECK(stats.WholeCompositions == 1);
			CHECK(stats.LastUnits == 1);
			CHECK(stats.LastComposition.Tick == 4);
			CHECK(stats.LastComposition.Cause == PhysicsCompositionCause::Added);
			CHECK(stats.LastComposition.Entity == holder.GetUUID());
			CHECK(stats.LastComposition.Component == "SphereCollider");
			CHECK(stats.WritesIgnored == 1);
			CHECK(stats.LastIgnored.Tick == 3);
			CHECK(stats.LastIgnored.Cause == PhysicsCompositionCause::Written);
			CHECK(stats.LastIgnored.Entity == crate.GetUUID());
			CHECK(stats.LastIgnored.Component == "BoxCollider");

			// A removal and a disable name theirs; a destroyed gathered collider names the destroyed entity.
			holder.RemoveComponent<SphereColliderComponent>();
			rig.Step();
			CHECK(rig.GetStats().LastComposition.Cause == PhysicsCompositionCause::Removed);
			crate.SetActive(false);
			rig.Step();
			CHECK(rig.GetStats().LastComposition.Cause == PhysicsCompositionCause::Disabled);
			CHECK(rig.GetStats().LastComposition.Entity == crate.GetUUID());
			CHECK(rig.GetStats().LastComposition.Component == "Active");
			const Entity piece = Test::AddBoxBody(scene, "Piece", glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.25f), std::nullopt, crate);
			crate.SetActive(true);
			rig.Step();
			const UUID pieceID = piece.GetUUID();
			rig.DestroyInTick(piece);
			rig.Step();
			CHECK(rig.GetStats().LastComposition.Cause == PhysicsCompositionCause::Destroyed);
			CHECK(rig.GetStats().LastComposition.Entity == pieceID);
			CHECK(PhysicsCompositionCauseToString(PhysicsCompositionCause::Destroyed) == "Destroyed");

			// One rule: a destroyed gathered collider and a real write in one look name the write.
			const Entity second = Test::AddBoxBody(scene, "Second", glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.25f), std::nullopt, crate);
			rig.Step();
			rig.DestroyInTick(second);
			holder.AddComponent<SphereColliderComponent>();
			rig.Step();
			CHECK(rig.GetStats().LastComposition.Cause == PhysicsCompositionCause::Added);
			CHECK(rig.GetStats().LastComposition.Entity == holder.GetUUID());

			// "Everything" (a Relationship write the scene cannot attribute) composes the whole scene.
			const uint64_t whole = rig.GetStats().WholeCompositions;
			holder.Patch<RelationshipComponent>([](RelationshipComponent&) {});
			rig.Step();
			CHECK(rig.GetStats().LastComposition.Cause == PhysicsCompositionCause::Everything);
			CHECK(rig.GetStats().WholeCompositions == whole + 1);
			CHECK(rig.GetStats().LastUnits == 0);
		}

#if defined(ENGINE_DEBUG)
		TEST_CASE("PhysicsSystem: Debug builds check every incremental composition against a whole one")
		{
			ENGINE_CHECK_DEATH("Scene/IncrementalCompositionMiss", "the incremental composition differs from a whole one");
		}
#endif
	}

#if defined(ENGINE_DEBUG)
	// M65: a collider written past its marks (no signal) is a plan the incremental composition keeps and a whole one does not:
	// the next incremental composition's Debug check fails.
	ENGINE_DEATH_TEST("Scene/IncrementalCompositionMiss")
	{
		// A death test's body runs outside doctest, so it asserts nothing itself.
		Test::SceneTestFixture fixture(1, true);
		Scene& scene = fixture.GetScene();
		const Entity planted = Test::AddBoxBody(scene, "Planted", glm::vec3(0.0f, 0.5f, 0.0f), glm::vec3(0.5f), std::nullopt);
		Entity other = Test::AddBoxBody(scene, "Other", glm::vec3(3.0f, 0.5f, 0.0f), glm::vec3(0.5f), std::nullopt);
		TransformSystem::Update(scene);
		PhysicsSystemSpecification specification;
		specification.RuntimeScene = &scene;
		Result<Scope<PhysicsSystem>> created = PhysicsSystem::Create(specification);
		if (!created)
			return;
		// Deliberately past the marks: a write through the component's storage raises no signal.
		scene.GetRegistry().storage<BoxColliderComponent>().get(planted.GetHandle()).IsTrigger = true;
		PatchBox(other, [](BoxColliderComponent& box)
		{
			box.HalfExtents = glm::vec3(0.25f);
		});
		TransformSystem::Update(scene);
		(*created)->PreStep(SimStep::FromTick(0, 1.0 / 60.0));
	}
#endif

}
