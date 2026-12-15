#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/UUID.h"
#include "Engine/Scene/PhysicsStateSink.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

// Entity fingerprints (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3A; Architecture §5.1, §11.5):
// a 64-bit value of one entity's simulated state, or of its subtree's, that gameplay reads in the fixed step
// (Entity:GetFingerprint, Scene.GetFingerprints), automation through play.state {fingerprints} and a replay's divergence
// record (replay format 6). A pure function of the state the world hash reads (§5.1): equal state
// gives an equal value in every configuration and at Jolt thread counts 0, 1 and 8 (§1.3, §9.7). It is never part of the
// world hash, holds no tick, Random state, id draws or other world-level block, and leaves the entity's own id out.
//
// Layout 1 (EntityFingerprintLayout): the XXH64 (seed 0) of a typed little-endian stream, shown as 16 lowercase hex digits
// (FormatEntityFingerprint).
//   - One entity's stream: (a) with Members (the default): its name (u32 length, bytes), its parent's UUID (u64, 0 for a
//     root), its active byte (IsActiveSelf), its tag count (u32) and each tag (length-prefixed); never its own id;
//     (b) the components the filter keeps, in the serializer's order (registered ones in registry order, then the native
//     and unknown ones as the entity holds them, Scene/SceneSerializer.h): a u32 count, then each component's registry name
//     (length-prefixed) and its field stream: a registered component's hash plan (StructInfo::AppendHashBytes: every
//     stored serialized field in declaration order, exactly what the serializer writes), a native or unknown one's canonical
//     minified JSON text, length-prefixed; (c) unless Body is None: a u32 byte count and the entity's physics bytes
//     (PhysicsSystem::AppendEntityState, then Physics2DSystem::AppendEntityState, through PhysicsStateSink).
//   - A subtree's stream: a u32 member count, then for each member in canonical order (the entity, then its descendants
//     depth-first by sibling order; disabled members kept, members pending destruction not, unless the root itself is
//     pending: then its pending subtree is read until the flush) its depth below the root (u32) and its entity stream; one
//     XXH64 of the whole.
// What it reads: the components as they are now, and bodies as the last physics step left them, as the world hash at a tick
// boundary does (a body whose component was added this tick before PhysicsPreStep has no part yet).
//
// Main thread only (the scene's rule, §4.11); pure.

namespace Engine {

	class ComponentInfo;
	class Physics2DSystem;
	class PhysicsSystem;
	class Scene;
	class TypeRegistry;

	// The layout of the stream above; a change of it is a change of every fingerprint (a reviewed change, §9.7's constants).
	inline constexpr uint32_t EntityFingerprintLayout = 1;
	// The most component names one Include or Exclude list may hold.
	inline constexpr size_t MaxFingerprintComponentNames = 64;
	// The most entities one call fingerprints (Scene.GetFingerprints, play.state {fingerprints}).
	inline constexpr size_t MaxFingerprintEntities = 4096;

	// What a fingerprint covers (the script alias FingerprintOptions; play.state's fingerprints parameter).
	struct EntityFingerprintOptions
	{
		// The entity and its descendants, as the subtree stream above; false: the entity alone.
		bool Subtree = false;
		// Only these components (registry names: the engine's, or the loaded native module's "Native.<Name>"); absent: every
		// component, unknown preserved ones included. Applied before Exclude.
		std::optional<std::vector<std::string>> Include = std::nullopt;
		// These components left out (registry names, as Include).
		std::vector<std::string> Exclude = {};
		// The entity's members (name, parent, active flag, tags); false leaves them out, so equal content under another name
		// or parent compares equal.
		bool Members = true;
		// The physics part: Full, Pose or None (PhysicsStateSink.h).
		FingerprintBody Body = FingerprintBody::Full;
	};

	// Options resolved against a registry once for any number of entities (ResolveEntityFingerprintFilter).
	struct EntityFingerprintFilter
	{
		// The registered components the fingerprint keeps (written under an entity's "Components"), in registry order.
		std::vector<const ComponentInfo*> Components{};
		// With Include absent: every preserved component (native or unknown) but ExcludedPreserved; with Include present: only
		// IncludedPreserved. Both sorted byte-wise.
		bool IncludeAbsent = true;
		std::vector<std::string> IncludedPreserved{};
		std::vector<std::string> ExcludedPreserved{};
		bool Subtree = false;
		bool Members = true;
		FingerprintBody Body = FingerprintBody::Full;
	};

	// Resolves `options` against `registry` and `nativeComponentNames` (the loaded native module's registered component names,
	// "Native.<Name>"; empty without a module). Errors: InvalidArgument for a list over MaxFingerprintComponentNames names,
	// located at "/Include" or "/Exclude", and for a name that is neither a component the serializer writes nor a native
	// component of the module, located at "/Include/<i>" or "/Exclude/<i>", with "did you mean" suggestions. Pure.
	[[nodiscard]] Result<EntityFingerprintFilter> ResolveEntityFingerprintFilter(const TypeRegistry& registry,
		std::span<const std::string> nativeComponentNames, const EntityFingerprintOptions& options);

	// What a fingerprint reads: the runtime scene and its physics systems (null for none: no body part then).
	struct EntityFingerprintSources
	{
		const Scene* RuntimeScene = nullptr;
		const PhysicsSystem* Physics = nullptr;
		const Physics2DSystem* Physics2D = nullptr;
	};

	// The fingerprints of `entities` under `filter`, in order. An entity pending destruction is read until the flush, as every
	// read of one is (Scene.h), with its pending descendants; a live entity's subtree leaves pending members out. Errors:
	// InvalidArgument for more than MaxFingerprintEntities entities; NotFound for an entity that does not exist, located at
	// "/<index>"; Validation for a non-finite value, naming the entity, its component and the field, located at
	// "/<index>/Components/<Name>/<field>".
	[[nodiscard]] Result<std::vector<uint64_t>> ComputeEntityFingerprints(const EntityFingerprintSources& sources, std::span<const UUID> entities,
		const EntityFingerprintFilter& filter);

	// M71 (decision 3E): ComputeEntityFingerprints without the MaxFingerprintEntities cap, for a replay's divergence table
	// (PlaySession::ComputeDivergenceTable), which fingerprints every entity of the scene. Errors: as ComputeEntityFingerprints'
	// but the cap.
	[[nodiscard]] Result<std::vector<uint64_t>> ComputeEntityFingerprintTable(const EntityFingerprintSources& sources, std::span<const UUID> entities,
		const EntityFingerprintFilter& filter);
	// `fingerprint` as 16 lowercase hex digits (as Test.GetStateHash shows the world hash).
	[[nodiscard]] std::string FormatEntityFingerprint(uint64_t fingerprint);

}
