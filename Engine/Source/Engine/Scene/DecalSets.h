#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Scene/Components/DecalSetStateComponent.h"

#include <cstdint>
#include <optional>
#include <string_view>

// Decal sets (M59; Docs/Decisions/0080-m59-decals-and-trails.md decision 3B): a DecalSet's ring of placements, which scripts
// make at run time (DecalSet:Place, Clear, GetCount) and render extraction draws (Scene/RenderExtraction.h).
//
// The ring holds at most the set's Capacity placements (Components/DecalSetStateComponent.h): PlaceDecal appends one while
// it holds fewer and otherwise overwrites the oldest; a Capacity lowered since keeps the newest Capacity at the next
// placement, and every reader reads only the newest Capacity before that. A placement's age at a world time t is t minus the
// world time it was placed at, a negative age counting as 0 (a view between the last two ticks renders before a placement of
// the last one); it is dead once its age reaches the set's Lifetime (0: never). Its opacity at t (ComputeDecalOpacity) is the
// set's Opacity times its own, times its fade in (age over FadeInTime, at most 1), its fade out (its Lifetime's remainder over
// FadeOutTime, at most 1) and, while the ring is full, its recycle fade: rank over RecycleFade times Capacity, at most 1, rank
// 0 the oldest, so the placement the next Place overwrites is invisible. Everything follows the world's time, which holds
// under a world pause, so the ring has no per-tick step and a lockstep capture draws the same placements in every
// configuration. The ring is runtime state: nothing here changes the scene's revision or a state hash. Main thread only, like
// the scene (§4.11).

namespace Engine {

	class ConstEntity;
	class Entity;
	class Scene;
	struct DecalSetComponent;

	// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 4, question 1; Architecture §5.3's Tags row): the engine's
	// reserved tag that keeps decals off its entity's subtree.
	inline constexpr std::string_view NoDecalsTag = "NoDecals";

	// Whether `entity` (valid, asserted) receives decals: false when it or an ancestor holds the tag NoDecals. Walks the
	// entity's ancestors up to the first tagged one. Pure read.
	[[nodiscard]] bool ResolveReceiveDecals(const ConstEntity& entity);

	// Whether `scene` holds a Decal or a DecalSet: without one, extraction resolves no receiver (one view emptiness check each).
	[[nodiscard]] bool HasDecals(const Scene& scene);

	// Writes `placement` (its Position, Rotation, Size and Opacity; Time and Serial are set here) as the next placement of
	// `entity`'s DecalSet at the world time `worldTime`, making the ring at its first placement, and returns its serial (one more
	// than the set's last, from 1). The rotation is normalized. Errors: NotFound when `entity` is not valid or holds no
	// DecalSet; InvalidArgument for a position not finite or past MaxPhysicsCoordinate on an axis (the world's range), a
	// non-finite time, a rotation that is not finite or of length zero, a size
	// outside [MinDecalSize, MaxDecalSize] on any axis or an opacity outside [0, 1].
	[[nodiscard]] Result<uint64_t> PlaceDecal(Entity entity, DecalPlacement placement, double worldTime);

	// DecalSet:Clear: empties the ring; serials go on from the last. NotFound when `entity` is not valid or holds no DecalSet.
	[[nodiscard]] Status ClearDecals(Entity entity);

	// The placements of `entity`'s DecalSet alive at `worldTime` (0 without a DecalSet or before its first placement).
	[[nodiscard]] uint32_t CountLiveDecals(const ConstEntity& entity, double worldTime);

	// The opacity at `worldTime` of `placement`, of rank `rank` (0 the oldest) among the `held` placements the ring holds for
	// `set` (held <= set.Capacity), or nullopt when it is dead (the file comment's rule).
	[[nodiscard]] std::optional<float> ComputeDecalOpacity(const DecalSetComponent& set, const DecalPlacement& placement, double worldTime, uint32_t rank,
		uint32_t held);

	// The placements `state` holds for a set of `capacity` (0 counting as 1), oldest first: the newest min(Ring.size(), capacity)
	// of them. Calls `visit(placement, rank)` for each, rank 0 the oldest.
	template<typename Visit>
	void ForEachDecalPlacement(const DecalSetStateComponent& state, uint32_t capacity, Visit&& visit)
	{
		const auto size = static_cast<uint32_t>(state.Ring.size());
		const uint32_t slots = capacity > 0 ? capacity : 1; // PlaceDecal's rule for a Capacity past the registry's range
		const uint32_t held = size < slots ? size : slots;
		for (uint32_t rank = 0; rank < held; ++rank)
		{
			// Slot order from the oldest (Next), skipping the size - held oldest.
			const uint32_t slot = static_cast<uint32_t>((static_cast<uint64_t>(state.Next) + (size - held) + rank) % size);
			visit(state.Ring[slot], rank);
		}
	}

	// The placements' hash of `entity`'s DecalSet (Test.GetDecalSetDigest): the XXH64 of the held placements oldest first
	// (position, rotation, size, opacity, time and serial each) and the last serial; nullopt without a DecalSet or before its
	// first placement. The same in every configuration. Pure read.
	[[nodiscard]] std::optional<uint64_t> FindDecalSetDigest(const ConstEntity& entity);

}
