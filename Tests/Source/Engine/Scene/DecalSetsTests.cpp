#include "TestsPCH.h"

#include "Engine/Scene/DecalSets.h"

#include "Engine/Core/Error.h"
#include "Engine/Scene/Components/DecalSetComponent.h"
#include "Engine/Scene/Components/DecalSetStateComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Support/SceneTestFixture.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

// Decal sets (M59, Docs/Decisions/0080-m59-decals-and-trails.md decision 3B): the ring, its fades by the world's time, Clear
// and the live count.

namespace Engine {

	namespace {

		DecalPlacement MakePlacement(float x)
		{
			return DecalPlacement{ .Position = glm::vec3(x, 0.0f, 0.0f) };
		}

		// The held placements' serials, oldest first.
		std::vector<uint64_t> HeldSerials(const Entity& entity)
		{
			std::vector<uint64_t> serials;
			const DecalSetComponent& set = entity.GetComponent<DecalSetComponent>();
			ForEachDecalPlacement(entity.GetComponent<DecalSetStateComponent>(), set.Capacity, [&serials](const DecalPlacement& placement, uint32_t /*rank*/)
			{
				serials.push_back(placement.Serial);
			});
			return serials;
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("DecalSets: a placement past Capacity recycles the oldest, and the oldest RecycleFade of a full ring fade out by rank")
		{
			Test::SceneTestFixture fixture;
			Entity tracks = fixture.GetScene().CreateEntity("Tracks");
			tracks.AddComponent<DecalSetComponent>(DecalSetComponent{ .Capacity = 4, .Lifetime = 0.0f, .FadeOutTime = 0.0f, .RecycleFade = 0.5f });
			for (uint64_t expected = 1; expected <= 4; ++expected)
			{
				const Result<uint64_t> serial = PlaceDecal(tracks, MakePlacement(static_cast<float>(expected)), 0.0);
				REQUIRE(serial.has_value());
				CHECK(*serial == expected);
			}
			CHECK(HeldSerials(tracks) == std::vector<uint64_t>{ 1, 2, 3, 4 });
			// Full: the oldest share (RecycleFade 0.5 of 4: ranks 0 and 1) fades by rank, the oldest invisible.
			const DecalSetComponent& set = tracks.GetComponent<DecalSetComponent>();
			const DecalSetStateComponent& state = tracks.GetComponent<DecalSetStateComponent>();
			std::vector<float> opacities;
			ForEachDecalPlacement(state, set.Capacity, [&](const DecalPlacement& placement, uint32_t rank)
			{
				opacities.push_back(ComputeDecalOpacity(set, placement, 1.0, rank, 4).value_or(-1.0f));
			});
			CHECK(opacities == std::vector<float>{ 0.0f, 0.5f, 1.0f, 1.0f });
			// A ring not yet full fades none.
			CHECK(ComputeDecalOpacity(set, state.Ring[0], 1.0, 0, 3) == 1.0f);

			// Two more recycle the two oldest, in order.
			CHECK(PlaceDecal(tracks, MakePlacement(5.0f), 0.0).value_or(0) == 5);
			CHECK(PlaceDecal(tracks, MakePlacement(6.0f), 0.0).value_or(0) == 6);
			CHECK(HeldSerials(tracks) == std::vector<uint64_t>{ 3, 4, 5, 6 });
			CHECK(tracks.GetComponent<DecalSetStateComponent>().Ring.size() == 4);

			// A lowered Capacity keeps the newest; the next placement trims the ring to it.
			tracks.Patch<DecalSetComponent>([](DecalSetComponent& component)
			{
				component.Capacity = 2;
			});
			CHECK(HeldSerials(tracks) == std::vector<uint64_t>{ 5, 6 });
			CHECK(PlaceDecal(tracks, MakePlacement(7.0f), 0.0).value_or(0) == 7);
			CHECK(HeldSerials(tracks) == std::vector<uint64_t>{ 6, 7 });
			CHECK(tracks.GetComponent<DecalSetStateComponent>().Ring.size() == 2);

			// Refused inputs leave the ring as it was.
			CHECK_FALSE(PlaceDecal(tracks, MakePlacement(std::numeric_limits<float>::quiet_NaN()), 0.0).has_value());
			CHECK_FALSE(PlaceDecal(tracks, DecalPlacement{ .Rotation = glm::quat(0.0f, 0.0f, 0.0f, 0.0f) }, 0.0).has_value());
			CHECK_FALSE(PlaceDecal(tracks, DecalPlacement{ .Size = glm::vec3(1.0f, 0.0f, 1.0f) }, 0.0).has_value());
			CHECK_FALSE(PlaceDecal(tracks, DecalPlacement{ .Opacity = 1.5f }, 0.0).has_value());
			CHECK(HeldSerials(tracks) == std::vector<uint64_t>{ 6, 7 });
			// A placement's rotation is normalized (the newest is the slot before Next once the ring is full).
			REQUIRE(PlaceDecal(tracks, DecalPlacement{ .Rotation = glm::quat(2.0f, 0.0f, 0.0f, 0.0f) }, 0.0).has_value());
			const DecalSetStateComponent& ring = tracks.GetComponent<DecalSetStateComponent>();
			CHECK(ring.Ring[(ring.Next + ring.Ring.size() - 1) % ring.Ring.size()].Rotation == glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
			// A Capacity of 0 (a C++ write past the registry's range) holds one placement.
			tracks.Patch<DecalSetComponent>([](DecalSetComponent& component)
			{
				component.Capacity = 0;
			});
			CHECK(PlaceDecal(tracks, MakePlacement(1.0f), 0.0).value_or(0) == 9);
			CHECK(tracks.GetComponent<DecalSetStateComponent>().Ring.size() == 1);
			// An entity without a DecalSet holds no ring.
			Entity plain = fixture.GetScene().CreateEntity("Plain");
			const Result<uint64_t> refused = PlaceDecal(plain, MakePlacement(0.0f), 0.0);
			REQUIRE_FALSE(refused.has_value());
			CHECK(refused.error().GetCode() == ErrorCode::NotFound);
		}

		TEST_CASE("DecalSets: a placement fades in and out by the world's time, holds under a world pause and dies at its Lifetime")
		{
			Test::SceneTestFixture fixture;
			Entity tracks = fixture.GetScene().CreateEntity("Tracks");
			tracks.AddComponent<DecalSetComponent>(
				DecalSetComponent{ .Capacity = 8, .Opacity = 0.5f, .Lifetime = 10.0f, .FadeInTime = 2.0f, .FadeOutTime = 4.0f, .RecycleFade = 0.0f });
			REQUIRE(PlaceDecal(tracks, DecalPlacement{ .Opacity = 0.5f }, 100.0).has_value());
			const DecalSetComponent& set = tracks.GetComponent<DecalSetComponent>();
			const DecalPlacement& placement = tracks.GetComponent<DecalSetStateComponent>().Ring[0];
			CHECK(placement.Time == 100.0);
			const auto at = [&](double time)
			{
				return ComputeDecalOpacity(set, placement, time, 0, 1);
			};
			// Before its time (a view between the last two ticks) it counts as age 0.
			CHECK(at(99.5) == 0.0f);
			CHECK(at(101.0) == doctest::Approx(0.125));
			CHECK(at(102.0) == doctest::Approx(0.25));
			CHECK(at(105.0) == doctest::Approx(0.25));
			CHECK(at(108.0) == doctest::Approx(0.125));
			REQUIRE(at(109.999).has_value());
			CHECK_FALSE(at(110.0).has_value());
			CHECK_FALSE(at(500.0).has_value());
			// A world pause holds the world's time, so the opacity at a held time is the same at every frame.
			CHECK(at(103.0) == at(103.0));
			CHECK(CountLiveDecals(tracks, 109.0) == 1);
			CHECK(CountLiveDecals(tracks, 110.0) == 0);
			// Lifetime 0 keeps a placement for ever, unfaded out.
			tracks.Patch<DecalSetComponent>([](DecalSetComponent& component)
			{
				component.Lifetime = 0.0f;
			});
			CHECK(at(1.0e6) == doctest::Approx(0.25));
			CHECK(CountLiveDecals(tracks, 1.0e6) == 1);
		}

		TEST_CASE("DecalSets: Clear empties the ring and GetCount counts the live placements")
		{
			Test::SceneTestFixture fixture;
			Entity tracks = fixture.GetScene().CreateEntity("Tracks");
			tracks.AddComponent<DecalSetComponent>(DecalSetComponent{ .Capacity = 3, .Lifetime = 5.0f });
			CHECK(CountLiveDecals(tracks, 0.0) == 0);
			CHECK_FALSE(FindDecalSetDigest(tracks).has_value());
			for (int index = 0; index < 4; ++index)
				REQUIRE(PlaceDecal(tracks, MakePlacement(static_cast<float>(index)), static_cast<double>(index)).has_value());
			// Placed at 1, 2 and 3 (the one at 0 recycled): at 6.5 those at 1 are dead.
			CHECK(CountLiveDecals(tracks, 3.0) == 3);
			CHECK(CountLiveDecals(tracks, 6.5) == 2);
			const std::optional<uint64_t> digest = FindDecalSetDigest(tracks);
			REQUIRE(digest.has_value());
			REQUIRE(ClearDecals(tracks).has_value());
			CHECK(CountLiveDecals(tracks, 3.0) == 0);
			CHECK(FindDecalSetDigest(tracks) != digest);
			// Serials go on after a Clear.
			CHECK(PlaceDecal(tracks, MakePlacement(0.0f), 3.0).value_or(0) == 5);
			CHECK(CountLiveDecals(tracks, 3.0) == 1);
			Entity plain = fixture.GetScene().CreateEntity("Plain");
			CHECK_FALSE(ClearDecals(plain).has_value());
			CHECK(CountLiveDecals(plain, 0.0) == 0);
		}
	}

}
