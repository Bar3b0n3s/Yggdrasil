#pragma once

#include "Engine/Audio/AudioTypes.h"
#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Core/UUID.h"
#include "Engine/Physics/PhysicsLayers.h"
#include "Engine/Physics/PhysicsTypes.h"
#include "Engine/Scene/Components/AudioOccluderComponent.h"

#include <entt/entity/fwd.hpp>
#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

// Sound through walls (Architecture §10.2; M72, Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3D):
// the one first-party model behind the gameplay queries (Audio.GetPropagation and GetAudibility: the simulation's
// transforms, the fixed step) and the voices' occlusion (AudioSystem::UpdateOcclusion: the heard poses, frame step 3).
//   - Rooms. R(p) is the effectively enabled AudioRoom whose box (HalfExtents along the entity's axes, each scaled by its
//     axis) holds p, the highest Priority first, ties in canonical order; none is Outside. A point is outdoors when it is
//     Outside or its room is Outdoor.
//   - The direct path P -> L. PhysicsSystem::CastOcclusion both ways over the model's layers (sensors, characters and the
//     bodies of the two ignored entities left out); per collider entity, its crossings are the larger of its front-face hits
//     each way, so a single-sided wall occludes from either side and a closed shape counts once. A crossing's material is
//     the collider entity's AudioOccluder, else its body entity's, else its layer's LayerMaterials entry, else Default. Gain
//     is the product of Transmission^crossings in collider-UUID order, the low-pass the lowest non-zero LowPass. Both ends
//     outdoors: the gain is at least Diffraction's Transmission and the low-pass at least Diffraction's LowPass (0, none,
//     counting as the highest: the floor never muffles a path more than it is).
//   - The portal path, when R(P) != R(L). The nodes are the effectively enabled AudioPortals with Openness above 0 whose
//     centre lies within MaxDistance of L; each joins the rooms at its centre +- (its scaled half depth + AudioPortalSideMargin)
//     along its Z (Outside where none). MaxPortals rounds of relaxation from L (a portal bordering R(L) starts at |L - C|; a
//     portal sharing a room with a reached one adds |C_p - C_q|), ties by portal UUID; the best path ends at a portal
//     bordering R(P), adding |C - P|. Its gain is the product of the path's Openness, with no low-pass; it is heard at
//     L + normalize(C_first - L) x its length (C_first the path's portal in the listener's room; with the listener at that
//     portal's centre, along P - L; at L when P is L too).
//   - The result is the path of the higher gain, ties to the direct one; in the same room the direct path only. Beyond
//     MaxDistance from L nothing is searched or cast: gain 1, no low-pass, the straight distance.
// Determinism: Jolt's casts (cross-platform deterministic, §9.1), products in canonical order, square roots and divisions
// under the precise model, DetMath::Pow, canonical order for rooms and portals, UUID tie-breaks. The voices' pass builds
// its AudioPropagationGraph once per Update; the gameplay queries keep the listener side in a memo in the scene (see
// ComputeAudioPropagation), whose result equals a fresh build's. Main thread, between physics steps.

namespace Engine {

	class ConstEntity;
	class PhysicsSystem;
	class Scene;

	// How far beyond its half depth, in metres, a portal's two sides lie along its Z.
	inline constexpr double AudioPortalSideMargin = 0.05;

	// An acoustic material: the level one crossing lets through (0 to 1) and the low-pass cutoff it muffles to (Hz; 0 none).
	struct AudioMaterial
	{
		float Transmission = 1.0f;
		float LowPass = 0.0f;

		bool operator==(const AudioMaterial&) const = default;
	};

	// The material `occluder` stands for: its preset (the engine's constants, decision 3D: Stone 0.06 / 350 Hz, Wood 0.35 /
	// 1,200, Glass 0.5 / 3,000, Cloth 0.7 / 5,000, Metal 0.15 / 600, which the owner's listening check may retune) or, for
	// Custom, its own Transmission (clamped to 0 to 1; not finite: 0) and LowPass (not finite or below 0: none).
	[[nodiscard]] AudioMaterial GetAudioOccluderMaterial(const AudioOccluderComponent& occluder);

	// The runtime form of the project's Audio.Occlusion settings (Project/ProjectSettings.h AudioOcclusionSettings), which the
	// play session builds from its Audio and Physics sections, layer names resolved to the physics layers' indices (an
	// unknown name is dropped). Enabled is the voices' switch only: the propagation never reads it.
	struct AudioOcclusionModel
	{
		bool Enabled = false;
		// The physics layers whose colliders occlude (bit i: Physics.Layers[i]).
		PhysicsLayerMask LayerMask = AllPhysicsLayers;
		// The material of each physics layer's colliders, by layer index; none: Default.
		std::array<std::optional<AudioMaterial>, MaxPhysicsLayers> LayerMaterials{};
		AudioMaterial Default{ .Transmission = 0.25f, .LowPass = 1200.0f };
		AudioMaterial Diffraction{ .Transmission = 0.35f, .LowPass = 2500.0f };
		float MaxDistance = 100.0f;
		uint32_t MaxPortals = 4;

		bool operator==(const AudioOcclusionModel&) const = default;
	};

	// Where the model reads its rooms' and portals' poses: their simulation world matrices (TransformSystem::ComputeWorldMatrix,
	// the gameplay queries) or their heard, interpolated ones (ComputeRenderedWorldMatrix at the scene's alpha, the voices).
	enum class AudioPoseRule : uint8_t
	{
		Simulation,
		Heard
	};

	// How a sound at a point reaches the listener (§11.5's AudioPropagation).
	struct AudioPropagation
	{
		float Gain = 1.0f;          // 0 to 1: the path's level
		float LowPass = 0.0f;       // Hz; 0 none
		float Distance = 0.0f;      // metres along the path
		glm::vec3 Position{ 0.0f }; // where the sound is heard from: the source, or along the doorway's direction
		UUID Portal{};              // the path's portal in the listener's room; invalid for the direct path
		bool Direct = true;

		bool operator==(const AudioPropagation&) const = default;
	};

	namespace Detail {

		// An AudioRoom at a pose, as the model tests points against it.
		struct AudioRoomBox
		{
			UUID Entity{};
			glm::dvec3 Centre{ 0.0 };
			std::array<glm::dvec3, 3> Axes{}; // unit axes of the entity's world matrix
			glm::dvec3 HalfExtents{ 0.0 };    // along Axes, scaled
			double RadiusSquared = 0.0;       // of the box's bounding sphere
			int32_t Priority = 0;
			bool Outdoor = false;
		};

	}

	// The listener side of the model at one point: the rooms, the open portals within MaxDistance and the relaxed paths from
	// the listener, built once for one query or one voices' pass, then asked for any number of sources. Holds back-references
	// to the scene and the model passed to Build, valid until the next structural change of the scene.
	class AudioPropagationGraph
	{
	public:
		// Collects the scene's AudioRooms and AudioPortals in canonical order (counted in its EntitiesVisited, M43's rule) at
		// the poses `poses` names and relaxes the portal paths from `listener` (finite; otherwise Compute reports
		// InvalidArgument). Reuses its buffers.
		void Build(Scene& scene, const AudioOcclusionModel& model, const glm::vec3& listener, AudioPoseRule poses);

		// The propagation from `source` to the built listener. `ignoredEntities` are the entities whose own bodies the direct
		// path's casts leave out (the source's and the listener's; an invalid UUID ignores none). Errors: InvalidArgument for
		// a non-finite source or listener, and the cast's errors (a point beyond MaxPhysicsCoordinate) when the source is
		// within MaxDistance.
		[[nodiscard]] Result<AudioPropagation> Compute(const PhysicsSystem& physics, const glm::vec3& source, const std::array<UUID, 2>& ignoredEntities) const;

		[[nodiscard]] const glm::vec3& GetListener() const { return m_Listener; }
	private:
		// The room index of a point outside every room.
		static constexpr int32_t Outside = -1;

		struct Portal
		{
			UUID Id{};
			glm::dvec3 Centre{ 0.0 };
			double Openness = 0.0;
			std::array<int32_t, 2> Rooms{ Outside, Outside };
			// The relaxation's best path from the listener to this portal: its length, the product of its Openness and the
			// index of its first portal (in the listener's room); Distance is infinite for a portal no path reaches.
			double Distance = 0.0;
			double Gain = 0.0;
			uint32_t First = 0;
		};

		[[nodiscard]] bool IsOutdoors(int32_t room) const;

		const Scene* m_Scene = nullptr;
		const AudioOcclusionModel* m_Model = nullptr;
		glm::vec3 m_Listener{ 0.0f };
		int32_t m_ListenerRoom = Outside;
		std::vector<Detail::AudioRoomBox> m_Rooms;
		std::vector<Portal> m_Portals; // by UUID
		std::vector<Portal> m_Relaxed; // the previous round's paths
		std::vector<entt::entity> m_Handles;
	};

	// The rooms an AudioPortal joins (AUDIO_PORTAL_ONE_ROOM; the editor's outlines): the entities of the rooms found at its
	// two sides at its simulation pose, the -Z side first (an invalid UUID: Outside); nullopt when `portal` (a valid entity
	// holding an AudioPortal, asserted) has a degenerate pose or extents.
	[[nodiscard]] std::optional<std::array<UUID, 2>> FindAudioPortalRooms(ConstEntity portal);

	// One gameplay query: from `From` to the listener point `To`, the entities whose own colliders the casts leave out, the
	// poses' rule and the caller's tick (the play session's; the queries' memo holds for one tick).
	struct AudioPropagationRequest
	{
		glm::vec3 From{ 0.0f };
		glm::vec3 To{ 0.0f };
		std::array<UUID, 2> IgnoredEntities{};
		AudioPoseRule Poses = AudioPoseRule::Simulation;
		uint64_t Tick = 0;
	};

	// An AudioPropagationGraph built at `request.To` and asked for `request.From` (its errors). M72's W72.3 (decision 3G's
	// per-tick lever, taken for Perf's audio/Audibility25/tickMs): a request at the simulation poses keeps its graph in a memo
	// in the scene's registry context, built again unless the tick, the scene's revision (every tracked write: a room's or
	// portal's fields, a script's Transform write), its structure revision (creation, destruction, parents, enabling), its
	// Transform write count (every Transform write, the physics' direct ones too: the step's write-back, MoveKinematic,
	// Teleport), the model and the listener point all equal the memo's, so a tick's subtitles sharing a listener build the
	// listener side once. Those are everything the build reads, so a query's result equals a fresh build's and never depends
	// on the queries before it. A request at the heard poses (the interpolation alpha, which no key follows) builds a graph
	// of its own. The rooms and portals a build visits count in the scene's EntitiesVisited once per build.
	[[nodiscard]] Result<AudioPropagation> ComputeAudioPropagation(Scene& scene, const PhysicsSystem& physics, const AudioOcclusionModel& model,
		const AudioPropagationRequest& request);

	// The propagation's gain times the distance law of `spatialization` at its Distance, clamped to 0 to 1: a first-party
	// copy of miniaudio's inverse, linear and exponential laws (the distance clamped to MinDistance to MaxDistance; a range
	// with MinDistance at or above MaxDistance does not attenuate), the exponential through DetMath::Pow; None is 1.
	[[nodiscard]] float ComputeAudioAudibility(const AudioPropagation& propagation, const AudioSpatialization& spatialization);

}
