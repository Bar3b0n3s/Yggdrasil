#include "TestsPCH.h"

#include "Engine/Scene/Components/RelationshipComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Support/SceneTestFixture.h"

#include <doctest/doctest.h>

#include <vector>

// M65 (Docs/Decisions/0087-m65-island-streaming.md decision 3B): the scene's structure change list, which the physics
// composition and the scripts' name and tag index read instead of the whole scene.

namespace Engine {

	namespace {

		// The list's changes since its last take; fails the case when it holds "everything".
		std::vector<StructureChange> TakeListed(Scene& scene, uint32_t list)
		{
			std::vector<StructureChange> changes;
			REQUIRE(scene.TakeStructureChanges(list, changes));
			return changes;
		}

		bool Names(const StructureChange& change, UUID entity, StructureChangeKind kind, UUID formerParent = UUID())
		{
			return change.Entity == entity && change.Kind == kind && change.FormerParent == formerParent;
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("Scene: the structure change list names each created, destroyed, moved, enabled and disabled entity and overflows to everything")
		{
			for (const bool runtime : { false, true })
			{
				CAPTURE(runtime);
				Test::SceneTestFixture fixture(1, runtime);
				Scene& scene = fixture.GetScene();
				const Entity before = scene.CreateEntity("Before");
				const uint32_t list = scene.OpenStructureChangeList();
				// Only what happens after the list opens.
				CHECK(TakeListed(scene, list).empty());

				// Creations, in order.
				const Entity root = scene.CreateEntity("Root");
				const Entity first = scene.CreateEntity("First", root);
				const Entity second = scene.CreateEntity("Second", root);
				std::vector<StructureChange> changes = TakeListed(scene, list);
				REQUIRE(changes.size() == 3);
				CHECK(Names(changes[0], root.GetUUID(), StructureChangeKind::Created));
				CHECK(Names(changes[1], first.GetUUID(), StructureChangeKind::Created));
				CHECK(Names(changes[2], second.GetUUID(), StructureChangeKind::Created));
				CHECK(TakeListed(scene, list).empty());

				// A move to another parent and a sibling move, each with the parent it had; a move to where it is is none.
				REQUIRE(scene.SetParent(second, before).has_value());
				REQUIRE(scene.SetParent(second, before).has_value());
				REQUIRE(scene.SetParent(before, Entity{}).has_value());
				REQUIRE(scene.SetParent(before, Entity{}).has_value());
				changes = TakeListed(scene, list);
				REQUIRE(changes.size() == 2);
				CHECK(Names(changes[0], second.GetUUID(), StructureChangeKind::Moved, root.GetUUID()));
				CHECK(Names(changes[1], before.GetUUID(), StructureChangeKind::Moved));

				// The entity whose own DisabledTag changed, each time.
				root.SetActive(false);
				root.SetActive(true);
				first.SetActive(false);
				changes = TakeListed(scene, list);
				REQUIRE(changes.size() == 3);
				CHECK(Names(changes[0], root.GetUUID(), StructureChangeKind::Disabled));
				CHECK(Names(changes[1], root.GetUUID(), StructureChangeKind::Enabled));
				CHECK(Names(changes[2], first.GetUUID(), StructureChangeKind::Disabled));

				// A destruction names every entity of the subtree, children first, each with its parent.
				const Entity grandchild = scene.CreateEntity("Grandchild", first);
				static_cast<void>(TakeListed(scene, list));
				const UUID rootID = root.GetUUID();
				const UUID firstID = first.GetUUID();
				const UUID grandchildID = grandchild.GetUUID();
				scene.DestroyEntity(root);
				changes = TakeListed(scene, list);
				REQUIRE(changes.size() == 3);
				CHECK(Names(changes[0], grandchildID, StructureChangeKind::Destroyed, firstID));
				CHECK(Names(changes[1], firstID, StructureChangeKind::Destroyed, rootID));
				CHECK(Names(changes[2], rootID, StructureChangeKind::Destroyed));
				scene.FlushPendingDestroys();

				// Two lists keep their own changes; a data write is no structure change.
				const uint32_t other = scene.OpenStructureChangeList();
				CHECK(other != list);
				const Entity late = scene.CreateEntity("Late");
				late.SetName("Renamed");
				CHECK(TakeListed(scene, list).size() == 1);
				CHECK(TakeListed(scene, other).size() == 1);
				scene.CloseStructureChangeList(other);
				CHECK(scene.OpenStructureChangeList() == other);
				CHECK(TakeListed(scene, other).empty());
				scene.CloseStructureChangeList(other);

				// More changes than the list holds (four an entity, at least 4,096): everything, once.
				for (int index = 0; index < 2050; ++index)
				{
					late.SetActive(false);
					late.SetActive(true);
				}
				std::vector<StructureChange> overflowed;
				CHECK_FALSE(scene.TakeStructureChanges(list, overflowed));
				CHECK(overflowed.empty());
				CHECK(TakeListed(scene, list).empty());

				// A Relationship write the scene cannot attribute to one tree is everything, once.
				static_cast<void>(TakeListed(scene, list));
				late.Patch<RelationshipComponent>([](RelationshipComponent&) {});
				CHECK_FALSE(scene.TakeStructureChanges(list, overflowed));
				CHECK(TakeListed(scene, list).empty());

				// Clear is everything too.
				static_cast<void>(scene.CreateEntity("Counted"));
				scene.Clear();
				CHECK_FALSE(scene.TakeStructureChanges(list, overflowed));
				CHECK(TakeListed(scene, list).empty());
				scene.CloseStructureChangeList(list);
			}
		}
	}

}
