#include "EnginePCH.h"
#include "Engine/Physics/PhysicsWorld.h"

#include "Engine/Core/Assert.h"
#include "Engine/Core/DetMath.h"
#include "Engine/Core/Profiler.h"
#include "Engine/Physics/PhysicsJoint.h"
#include "Engine/Physics/PhysicsLayers.h"
#include "Engine/Physics/Private/PhysicsConversions.h"
#include "Engine/Physics/Private/PhysicsEngineState.h"
#include "Engine/Physics/Private/PhysicsWorldState.h"

// Jolt/Jolt.h must be included before any other Jolt header (Vendor/JoltPhysics/VENDOR.md).
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Body/BodyLockInterface.h>
#include <Jolt/Physics/Body/MotionProperties.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseQuery.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollidePointResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/CollisionDispatch.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/SubShapeIDPair.h>
#include <Jolt/Physics/PhysicsSettings.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <numeric>
#include <optional>
#include <span>
#include <tuple>
#include <string_view>
#include <utility>

// The physics world's ropes (M70, Docs/Decisions/0094-m70-ropes.md decisions 3B to 3E; PhysicsWorld.h's ropes section): the
// load path (Private/PhysicsRopeConstraint.h) solved inside Jolt's update, and the cable (Private/PhysicsRopeCable.h) after
// it. Every value is checked before Jolt sees it (§9.1).

namespace Engine {

	namespace Utils {

		[[nodiscard]] static JPH::Body* FindRopeBody(const JPH::PhysicsSystem& system, BodyHandle body)
		{
			const std::optional<JPH::BodyID> id = Detail::ToJoltBodyID(body);
			if (!id.has_value())
				return nullptr;
			return system.GetBodyLockInterfaceNoLock().TryGetBody(*id);
		}

		[[nodiscard]] static JPH::Body* FindRopeBody(const JPH::PhysicsSystem& system, const JPH::BodyID& body)
		{
			if (body.IsInvalid())
				return nullptr;
			return system.GetBodyLockInterfaceNoLock().TryGetBody(body);
		}

		[[nodiscard]] static Status CheckRopePoint(const glm::vec3& point, std::string_view what)
		{
			if (!Detail::IsFinite(point) || !IsWithinPhysicsRange(point))
				return MakeError(ErrorCode::InvalidArgument, "the {} ({}, {}, {}) is not finite or beyond {} m", what, point.x, point.y, point.z, MaxPhysicsCoordinate);
			return {};
		}

		[[nodiscard]] static Status CheckRopeRange(std::string_view name, float value, float minimum, float maximum)
		{
			if (!Detail::IsFinite(value) || value < minimum || value > maximum)
				return MakeError(ErrorCode::InvalidArgument, "{} must be in [{}, {}] (got {})", name, minimum, maximum, value);
			return {};
		}

		// InvalidArgument unless `settings` is within PhysicsRope.h's ranges and `layerCount`.
		[[nodiscard]] static Status CheckRopeSettings(const PhysicsRopeSettings& settings, uint32_t layerCount)
		{
			ENGINE_TRY(CheckRopeRange("MinLength", settings.MinLength, MinRopeLength, MaxRopeLength));
			ENGINE_TRY(CheckRopeRange("MaxLength", settings.MaxLength, MinRopeLength, MaxRopeLength));
			if (settings.MinLength > settings.MaxLength)
				return MakeError(ErrorCode::InvalidArgument, "MinLength ({}) must be at most MaxLength ({})", settings.MinLength, settings.MaxLength);
			ENGINE_TRY(CheckRopeRange("Length", settings.Length, settings.MinLength, settings.MaxLength));
			ENGINE_TRY(CheckRopeRange("WinchSpeed", settings.WinchSpeed, -MaxRopeWinchSpeed, MaxRopeWinchSpeed));
			ENGINE_TRY(CheckRopeRange("WinchAcceleration", settings.WinchAcceleration, MinRopeWinchAcceleration, MaxRopeWinchAcceleration));
			ENGINE_TRY(CheckRopeRange("WinchMaxForce", settings.WinchMaxForce, 0.0f, MaxRopeForce));
			ENGINE_TRY(CheckRopeRange("MassPerMetre", settings.MassPerMetre, MinRopeMassPerMetre, MaxRopeMassPerMetre));
			ENGINE_TRY(CheckRopeRange("Stiffness", settings.Stiffness, MinRopeStiffness, MaxRopeStiffness));
			ENGINE_TRY(CheckRopeRange("Damping", settings.Damping, 0.0f, MaxRopeDamping));
			ENGINE_TRY(CheckRopeRange("BendStiffness", settings.BendStiffness, 0.0f, 1.0f));
			ENGINE_TRY(CheckRopeRange("Radius", settings.Radius, MinRopeRadius, MaxRopeRadius));
			ENGINE_TRY(CheckRopeRange("SegmentLength", settings.SegmentLength, MinRopeSegmentLength, MaxRopeSegmentLength));
			ENGINE_TRY(CheckRopeRange("DragCoefficient", settings.DragCoefficient, 0.0f, MaxRopeDragCoefficient));
			ENGINE_TRY(CheckRopeRange("Friction", settings.Friction, 0.0f, MaxPhysicsFriction));
			ENGINE_TRY(CheckRopeRange("BreakForce", settings.BreakForce, 0.0f, MaxRopeForce));
			if (settings.VelocitySteps > MaxRopeSolverSteps || settings.PositionSteps > MaxRopeSolverSteps)
			{
				return MakeError(ErrorCode::InvalidArgument, "VelocitySteps and PositionSteps must be at most {} (got {} and {})", MaxRopeSolverSteps,
					settings.VelocitySteps, settings.PositionSteps);
			}
			if (settings.Layer >= layerCount)
				return MakeError(ErrorCode::InvalidArgument, "layer {} is not one of the world's {} layers", settings.Layer, layerCount);
			return {};
		}

		// InvalidArgument unless `end` is a valid connected end for a rope that starts on `start` (null: a start DestroyBody
		// freed); `connected` gets its body (the world's fixed body for a world point, null for a free end).
		[[nodiscard]] static Status CheckRopeEnd(const JPH::PhysicsSystem& system, const PhysicsRopeEndDescription& end, const JPH::Body* start, JPH::Body*& connected)
		{
			connected = nullptr;
			if (!end.Attached)
				return {};
			ENGINE_TRY(CheckRopePoint(end.ConnectedAnchor, "connected anchor"));
			connected = &JPH::Body::sFixedToWorld;
			if (end.ConnectedBody.IsValid())
			{
				connected = FindRopeBody(system, end.ConnectedBody);
				if (connected == nullptr)
					return MakeError(ErrorCode::InvalidArgument, "the connected body 0x{:08x} names no live body of this world", end.ConnectedBody.GetValue());
				if (connected == start)
					return MakeError(ErrorCode::InvalidArgument, "a rope joins two bodies, and both of its ends are 0x{:08x}", end.ConnectedBody.GetValue());
			}
			return {};
		}

		// The cable's polyline from its first point to each of `points` (the first 0).
		[[nodiscard]] static std::vector<float> GetRopePolyline(const std::vector<glm::vec3>& points)
		{
			std::vector<float> along(points.size(), 0.0f);
			for (size_t point = 1; point < points.size(); ++point)
				along[point] = along[point - 1] + glm::length(points[point] - points[point - 1]);
			return along;
		}

		// `anchor`'s (relative to the body's origin) arm from the body's centre of mass, world space.
		[[nodiscard]] static JPH::Vec3 GetRopeArm(const JPH::Body& body, const glm::vec3& anchor)
		{
			return body.GetRotation() * (Detail::ToJolt(anchor) - body.GetShape()->GetCenterOfMass());
		}

		// `anchor` (relative to the body's origin) on `body`, in world space, double: the body's centre of mass plus the arm,
		// added in double, so the attachment keeps the arm's precision far from the origin (a float sum there would round it to
		// the coordinate's float step).
		[[nodiscard]] static glm::dvec3 GetRopeAttachment(const JPH::Body& body, const glm::vec3& anchor)
		{
			const JPH::RVec3 centre = body.GetCenterOfMassPosition();
			const JPH::Vec3 arm = GetRopeArm(body, anchor);
			return glm::dvec3(centre.GetX(), centre.GetY(), centre.GetZ()) + glm::dvec3(arm.GetX(), arm.GetY(), arm.GetZ());
		}

		// The world point `point` in `body`'s centre-of-mass space (its offset from the centre of mass formed in double).
		[[nodiscard]] static glm::vec3 ToRopeBodyPoint(const JPH::Body& body, const glm::dvec3& point)
		{
			const JPH::RVec3 centre = body.GetCenterOfMassPosition();
			const glm::vec3 offset(point - glm::dvec3(centre.GetX(), centre.GetY(), centre.GetZ()));
			return Detail::ToGlm(body.GetRotation().Conjugated() * Detail::ToJolt(offset));
		}

		// The load path's point for `anchor` on `body`: relative to its centre of mass (world space for the fixed body).
		[[nodiscard]] static Detail::RopePathPoint MakePathPoint(JPH::Body& body, const glm::vec3& anchor)
		{
			if (&body == &JPH::Body::sFixedToWorld)
				return Detail::MakeFixedRopePathPoint(glm::dvec3(anchor));
			return Detail::RopePathPoint{ .Body = &body, .LocalPoint = Detail::ToJolt(anchor) - body.GetShape()->GetCenterOfMass() };
		}

		static void WakeRopeBody(JPH::PhysicsSystem& system, const JPH::BodyID& id)
		{
			if (id.IsInvalid())
				return;
			const JPH::Body* body = system.GetBodyLockInterfaceNoLock().TryGetBody(id);
			if (body != nullptr && !body->IsStatic())
				system.GetBodyInterface().ActivateBody(id);
		}

		// The broad-phase side of a rope's contact query: every layer but the sensors'.
		class RopeBroadPhaseLayerFilter final : public JPH::BroadPhaseLayerFilter
		{
		public:
			bool ShouldCollide(JPH::BroadPhaseLayer layer) const override
			{
				constexpr JPH::BroadPhaseLayer SensorLayer(static_cast<JPH::BroadPhaseLayer::Type>(PhysicsBroadPhaseLayer::Sensor));
				return layer != SensorLayer;
			}
		};

		// The object-layer side: the project matrix between the rope's layer and the body's, sensors never (a character's inner
		// body pairs by its layer as a moving body would).
		class RopeObjectLayerFilter final : public JPH::ObjectLayerFilter
		{
		public:
			RopeObjectLayerFilter(const PhysicsLayerTable& layers, uint32_t ropeLayer)
				: m_Layers(layers), m_Rope(MakePhysicsObjectLayer(ropeLayer, PhysicsObjectKind::Moving))
			{
			}

			bool ShouldCollide(JPH::ObjectLayer layer) const override
			{
				const auto objectLayer = static_cast<PhysicsObjectLayer>(layer);
				const PhysicsObjectKind kind = GetPhysicsObjectKind(objectLayer);
				if (kind == PhysicsObjectKind::Sensor)
					return false;
				const uint32_t index = GetPhysicsLayerIndex(objectLayer);
				if (index >= m_Layers.GetLayerCount())
					return false;
				const PhysicsObjectKind as = kind == PhysicsObjectKind::Character ? PhysicsObjectKind::Moving : kind;
				return m_Layers.ShouldCollide(m_Rope, MakePhysicsObjectLayer(index, as));
			}
		private:
			const PhysicsLayerTable& m_Layers;
			PhysicsObjectLayer m_Rope{};
		};

		// A candidate body's canonical key, never its BodyID: its owner's UUID (user data), its origin's bits, then (a Foliage's
		// cell bodies share their owner and its pose, each cell's colliders offset inside its shape) its centre of mass's bits and
		// its world bounds' lower corner's: a history-free order for every body the session makes.
		struct RopeCandidate
		{
			uint64_t Owner = 0;
			std::array<uint32_t, 3> Origin{};
			std::array<uint32_t, 3> Centre{};
			std::array<uint32_t, 3> Low{};
			JPH::BodyID Body{};

			[[nodiscard]] auto GetKey() const { return std::tie(Owner, Origin, Centre, Low); }
			bool operator<(const RopeCandidate& other) const { return GetKey() < other.GetKey(); }
		};

		static std::array<uint32_t, 3> GetRopeVectorBits(JPH::Vec3Arg vector)
		{
			return { std::bit_cast<uint32_t>(vector.GetX()), std::bit_cast<uint32_t>(vector.GetY()), std::bit_cast<uint32_t>(vector.GetZ()) };
		}

		// No runs, folds or materials: the load path straight between the attachments until the next wraps.
		static void ResetRopeLayout(Detail::PhysicsRopeRecord& record)
		{
			record.Runs.clear();
			record.Materials.clear();
			record.BreakFromEnd.clear();
			record.MaterialExcess = 0.0f;
			record.StartFold = 0;
			record.EndFold = static_cast<uint32_t>(record.Cable.GetPoints().size() - 1);
			record.EndFolded = false;
			record.PathStartFolded = false;
			record.PathEndFolded = false;
			record.StartFoldFromEnd = -1.0f;
			record.StartFoldArc = 0.0f;
			record.EndFoldFromEnd = -1.0f;
			record.EndFoldArc = 0.0f;
		}

	}

	namespace {

		// A point lies on a body when its nearest contact's gap after the step is within this many radii (decision 3D's
		// "contacted points"), or within RopeWrapStayGap radii for a point of a run of that body the step before, so a run
		// whose cable lifts a hair holds.
		constexpr float RopeWrapEnterGap = 0.5f;
		constexpr float RopeWrapStayGap = 2.0f;
		// The halvings of the search for a run's statics along its body (PullRopeRuns): its bracket over 2^24.
		constexpr int RopeRunStaticsHalvings = 24;
		// The shortest mean of a run's contacts' normals (unit) that takes the load path's pull (PullRopeRuns, the lead's rule at
		// W70.4): a wrap under about 130 degrees.
		constexpr float RopeRunPullCone = 0.75f;

		// Two bodies' contacts at one cable point hold it from opposite sides (it is squashed between them) when their normals lie
		// more than 120 degrees apart (GatherRopeContacts, the W70.4 pinch fixes).
		constexpr float RopePinchNormalDot = -0.5f;

		// The depth below which an end's attachment lies on its body's surface, not inside it (the fold rule's attachedInside, the
		// lead's rule for the W70.4 physics review's finding 8): 0.1 mm, Jolt's collision tolerance.
		constexpr float RopeAttachedInsideDepth = 1.0e-4f;

		// How deep `relative` (a point less `body`'s centre of mass, in world axes) lies inside `body`: the body's shape holds it
		// (Shape::CollidePoint), and its depth is how far a sphere of radius `probe` (> 0) there sinks into the body less the
		// probe (Jolt's sphere contact is only the means of measuring the point's own depth). A point the shape does not hold reads
		// the lowest float, as does every point of a height field, which has no inside. A point on the surface reads 0 (to
		// Jolt's collision tolerance): CollidePoint alone counts a point on a box's face, or within Jolt's tolerance of a convex
		// shape's, as inside.
		[[nodiscard]] float GetRopePointDepth(const JPH::Body& body, const glm::vec3& relative, float probe)
		{
			const JPH::Mat44 frame = JPH::Mat44::sRotation(body.GetRotation());
			JPH::AnyHitCollisionCollector<JPH::CollidePointCollector> holds;
			body.GetShape()->CollidePoint(frame.Multiply3x3Transposed(Detail::ToJolt(relative)), JPH::SubShapeIDCreator(), holds);
			float deepest = -std::numeric_limits<float>::max();
			if (!holds.HadHit())
				return deepest;
			JPH::SphereShape sphere(probe);
			sphere.SetEmbedded();
			const JPH::CollideShapeSettings settings;
			JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> hits;
			JPH::CollisionDispatch::sCollideShapeVsShape(&sphere, body.GetShape(), JPH::Vec3::sOne(), JPH::Vec3::sOne(), JPH::Mat44::sTranslation(Detail::ToJolt(relative)),
				frame, JPH::SubShapeIDCreator(), JPH::SubShapeIDCreator(), settings, hits);
			for (const JPH::CollideShapeResult& hit : hits.mHits)
				deepest = std::max(deepest, hit.mPenetrationDepth - probe);
			return deepest;
		}

		// A sphere of `radius` at the world point `at`: its deepest contact with `body` within 0.1 mm (RopeAttachedInsideDepth) of
		// touching, the normal (unit) from the body toward the sphere's centre, the way the body pushes it out; none when it lies
		// clear (ClearRopeFormation's pinch test).
		[[nodiscard]] std::optional<glm::vec3> GetRopeSpherePush(const JPH::Body& body, const glm::dvec3& at, float radius)
		{
			const JPH::RVec3 centreOfMass = body.GetCenterOfMassPosition();
			const glm::dvec3 relative = at - glm::dvec3(centreOfMass.GetX(), centreOfMass.GetY(), centreOfMass.GetZ());
			JPH::SphereShape sphere(radius);
			sphere.SetEmbedded();
			JPH::CollideShapeSettings settings;
			settings.mMaxSeparationDistance = RopeAttachedInsideDepth;
			JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> hits;
			JPH::CollisionDispatch::sCollideShapeVsShape(&sphere, body.GetShape(), JPH::Vec3::sOne(), JPH::Vec3::sOne(),
				JPH::Mat44::sTranslation(Detail::ToJolt(glm::vec3(relative))), JPH::Mat44::sRotation(body.GetRotation()), JPH::SubShapeIDCreator(),
				JPH::SubShapeIDCreator(), settings, hits);
			std::optional<glm::vec3> push;
			float deepest = -std::numeric_limits<float>::max();
			for (const JPH::CollideShapeResult& hit : hits.mHits)
			{
				if (hit.mPenetrationAxis.LengthSq() <= 1.0e-12f || hit.mPenetrationDepth <= deepest)
					continue;
				deepest = hit.mPenetrationDepth;
				push = Detail::ToGlm(-hit.mPenetrationAxis.Normalized());
			}
			return push;
		}

		// Whether `relative` (as GetRopePointDepth's) lies inside `body` at least `depth` (> 0) deep, to Jolt's collision
		// tolerance: a point on the surface, or less than `depth` inside it, lies outside. Whether a free end still lies inside
		// the body it was let go from (GatherRopeContacts).
		[[nodiscard]] bool IsRopePointInside(const JPH::Body& body, const glm::vec3& relative, float depth)
		{
			return GetRopePointDepth(body, relative, depth) > depth - JPH::cDefaultCollisionTolerance;
		}

		// The cable point `fromEnd` of `cable`'s material from its end lies at (the nearest spacing; signed: material beyond the
		// cable's start lies before point 0).
		[[nodiscard]] int64_t GetRopePointAt(const Detail::RopeCable& cable, float fromEnd)
		{
			const auto steps = static_cast<int64_t>(std::floor(fromEnd / cable.GetSpacing() + 0.5f));
			return static_cast<int64_t>(cable.GetPoints().size()) - 1 - steps;
		}

		// Where `run`'s entry and exit points lie on `cable` now (signed, as GetRopePointAt): its entry at the material it was
		// found at (EntryFromEnd), its exit its extent after it. A winch's split or merge at the start, or a new spacing, since
		// the run was found moves them along the cable with its material; the press and the pull both read a run through it (the
		// W70.4 physics review's finding 6: the press read the run's old points, one off after each winch insertion).
		[[nodiscard]] std::pair<int64_t, int64_t> MapRopeRun(const Detail::RopeCable& cable, const Detail::PhysicsRopeRun& run)
		{
			const int64_t entry = GetRopePointAt(cable, run.EntryFromEnd);
			return { entry, entry + (static_cast<int64_t>(run.Exit) - static_cast<int64_t>(run.Entry)) };
		}

		// Whether `contact` lies along a run on `body` from the cable point `entry` to `exit` (MapRopeRun's): on its links from
		// its entry to its exit point, or at an edge (its entry its exit) on the two links that meet there.
		[[nodiscard]] bool IsRopeContactOnRun(const Detail::PhysicsRopeRecord& record, const JPH::BodyID& body, int64_t entry, int64_t exit,
			const Detail::RopeBodyContact& contact)
		{
			if (record.ContactBodies[contact.Target] != body)
				return false;
			const auto link = static_cast<int64_t>(contact.Link);
			if (entry == exit)
				return link + 1 == entry || link == entry;
			return link >= entry && link < exit;
		}

	}

	std::vector<Detail::PhysicsRopeRecord*> PhysicsWorld::State::OrderRopes()
	{
		std::vector<std::pair<uint32_t, Detail::PhysicsRopeRecord*>> ordered;
		ordered.reserve(Ropes.size());
		for (auto& [handle, record] : Ropes)
			ordered.emplace_back(handle, &record);
		std::stable_sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b)
		{
			return a.second->Priority < b.second->Priority;
		});
		std::vector<Detail::PhysicsRopeRecord*> records;
		records.reserve(ordered.size());
		for (const auto& [handle, record] : ordered)
			records.push_back(record);
		return records;
	}

	// Removes `record`'s load path from the system (and its pair from the jointed pairs), waking its bodies.
	void PhysicsWorld::State::RemoveRopeConstraint(Detail::PhysicsRopeRecord& record)
	{
		if (record.KeepsPairApart)
		{
			JointedPairs.Remove(record.Body, record.ConnectedBody);
			System->SetSimShapeFilter(JointedPairs.IsEmpty() ? nullptr : &JointedPairFilter);
			if (System->GetBodyLockInterfaceNoLock().TryGetBody(record.Body) != nullptr)
				System->GetBodyInterface().InvalidateContactCache(record.Body);
			record.KeepsPairApart = false;
		}
		if (record.Constraint != nullptr)
		{
			System->RemoveConstraint(record.Constraint.get());
			record.Constraint.reset();
		}
		Utils::ResetRopeLayout(record);
		Utils::WakeRopeBody(*System, record.Body);
		Utils::WakeRopeBody(*System, record.ConnectedBody);
		record.Tension = 0.0f;
		record.PathTension = 0.0f;
		record.EndTension = 0.0f;
		record.MaxTension = 0.0f;
	}

	// Makes `record`'s load path when both of its ends are attached (its start's body live), with its settings and
	// priority, and keeps its end bodies apart when CollideConnected is false.
	void PhysicsWorld::State::AddRopeConstraint(Detail::PhysicsRopeRecord& record)
	{
		JPH::Body* start = Utils::FindRopeBody(*System, record.Body);
		if (start == nullptr || !record.Attached)
			return;
		JPH::Body* end = record.ConnectedBody.IsInvalid() ? &JPH::Body::sFixedToWorld : Utils::FindRopeBody(*System, record.ConnectedBody);
		if (end == nullptr)
			return;
		Detail::RopeConstraintSettings settings;
		settings.mConstraintPriority = record.Priority;
		settings.mNumVelocityStepsOverride = record.Settings.VelocitySteps;
		settings.mNumPositionStepsOverride = record.Settings.PositionSteps;
		record.Constraint = CreateScope<Detail::RopeConstraint>(settings, Utils::MakePathPoint(*start, record.Anchor), Utils::MakePathPoint(*end, record.ConnectedAnchor),
			record.Settings.Length, record.Settings.Stiffness, record.Settings.Damping);
		record.Constraint->SetEmbedded();
		System->AddConstraint(record.Constraint.get());
		if (!record.Settings.CollideConnected && !record.ConnectedBody.IsInvalid())
		{
			JointedPairs.Add(record.Body, record.ConnectedBody);
			System->SetSimShapeFilter(&JointedPairFilter);
			System->GetBodyInterface().InvalidateContactCache(record.Body);
			record.KeepsPairApart = true;
		}
		Utils::WakeRopeBody(*System, record.Body);
		Utils::WakeRopeBody(*System, record.ConnectedBody);
	}

	// Where `record`'s ends are now (world space): the start's attachment (the cable's first point while the start is
	// free) and the end's (null for a free end).
	bool PhysicsWorld::State::GetRopeEnds(const Detail::PhysicsRopeRecord& record, glm::dvec3& start, glm::dvec3& end) const
	{
		const JPH::Body* startBody = Utils::FindRopeBody(*System, record.Body);
		start = startBody != nullptr ? Utils::GetRopeAttachment(*startBody, record.Anchor) : record.Cable.GetWorldPoint(0);
		if (!record.Attached)
			return false;
		if (record.ConnectedBody.IsInvalid())
		{
			end = glm::dvec3(record.ConnectedAnchor);
			return true;
		}
		const JPH::Body* endBody = Utils::FindRopeBody(*System, record.ConnectedBody);
		if (endBody == nullptr)
			return false;
		end = Utils::GetRopeAttachment(*endBody, record.ConnectedAnchor);
		return true;
	}

	// The attach rule (decision 3E): a path longer than Length sets Length to it, at most MaxLength.
	void PhysicsWorld::State::ApplyRopeAttachRule(const glm::dvec3& start, const glm::dvec3& end, PhysicsRopeSettings& settings)
	{
		const glm::dvec3 delta = end - start;
		const float path = static_cast<float>(std::sqrt(glm::dot(delta, delta)));
		if (path > settings.Length)
			settings.Length = std::min(path, settings.MaxLength);
	}

	// Forms `record`'s cable again at rest between its ends now.
	void PhysicsWorld::State::FormRopeCable(Detail::PhysicsRopeRecord& record) const
	{
		glm::dvec3 start(0.0);
		glm::dvec3 end(0.0);
		const bool attached = GetRopeEnds(record, start, end);
		record.Cable.Form(start, attached ? &end : nullptr, record.Settings, Detail::ToGlm(System->GetGravity()));
		ClearRopeFormation(record);
		record.StillTicks = 0;
		record.Sleeping = false;
	}

	// A cable formed through a body (the rest catenary of a slack line between two loads on a floor dips into the floor, or
	// through it) would be pushed out of it by its contacts the shortest way, which for a point deeper than half a floor's
	// thickness, or beneath it, is out of its underside, and the load path then dragged the loads through the floor after it.
	// So each point after the first, but a pinned end's, whose link from the point before it runs through a body other than its
	// ends' own for more than four radii (to the point inside it or beneath its surface, or through it to the point beyond)
	// moves onto the face that link enters by: along that face's normal to its plane plus the radius and a hair, at rest. The
	// first point has no link before it and stays (the start's attachment, or where a free start's cable began). The point
	// before is out already, so the cable lies on the side it came from, keeping its layout along the face (a line formed into a
	// floor lies on it). A point beyond a body (its link through it) moves only if the cable as formed comes back into that body
	// after it, as a catenary dipping through a floor slab does, never because the point before it moved; and a point inside a
	// body that another body touches from the opposite side (a cable formed under a box resting on a floor) stays where it
	// formed, pinched, for its contacts to squash (the W70.4 pinch fixes). Three passes over the cable, for a point a first move
	// put into another body; the cable's constraints settle the rest (its links shorter than their material are slack). The bodies are the rope's layer's, sensors skipped,
	// in canonical order (RopeCandidate); the rays are cast in each body's frame from the point before and back from the point,
	// against front faces only with convex shapes solid (a height field or a mesh has no inside: a point beneath one has no
	// front face toward the point before), its pose relative to the body formed in double. Main thread.
	void PhysicsWorld::State::ClearRopeFormation(Detail::PhysicsRopeRecord& record) const
	{
		if (!record.Settings.Collide)
			return;
		const float radius = record.Settings.Radius;
		const glm::dvec3 anchor = record.Cable.GetAnchor();
		glm::dvec3 start(0.0);
		glm::dvec3 end(0.0);
		const bool pinned = GetRopeEnds(record, start, end);
		const size_t count = record.Cable.GetPoints().size();
		const size_t last = pinned ? count - 1 : count;
		const JPH::BodyLockInterfaceNoLock& locks = System->GetBodyLockInterfaceNoLock();
		const Utils::RopeBroadPhaseLayerFilter broadPhaseFilter;
		const Utils::RopeObjectLayerFilter objectFilter(Specification.Layers, record.Settings.Layer);
		JPH::RayCastSettings raySettings;
		raySettings.SetBackFaceMode(JPH::EBackFaceMode::IgnoreBackFaces);
		raySettings.mTreatConvexAsSolid = true;
		// The points as formed: a point beyond a body moves only if the cable as formed comes back into that body after it.
		const std::vector<glm::vec3> formed = record.Cable.GetPoints();
		for (uint32_t pass = 0; pass < 3; ++pass)
		{
			bool moved = false;
			for (size_t index = 1; index < last; ++index)
			{
				const glm::dvec3 point = anchor + glm::dvec3(record.Cable.GetPoints()[index]);
				const glm::dvec3 before = anchor + glm::dvec3(record.Cable.GetPoints()[index - 1]);
				const glm::dvec3 low = glm::min(point, before) - glm::dvec3(radius);
				const glm::dvec3 high = glm::max(point, before) + glm::dvec3(radius);
				const JPH::AABox box(JPH::Vec3(static_cast<float>(low.x), static_cast<float>(low.y), static_cast<float>(low.z)),
					JPH::Vec3(static_cast<float>(high.x), static_cast<float>(high.y), static_cast<float>(high.z)));
				JPH::AllHitCollisionCollector<JPH::CollideShapeBodyCollector> found;
				System->GetBroadPhaseQuery().CollideAABox(box, found, broadPhaseFilter, objectFilter);
				std::vector<Utils::RopeCandidate> candidates;
				for (const JPH::BodyID& id : found.mHits)
				{
					const JPH::Body* body = locks.TryGetBody(id);
					if (body == nullptr || body->IsSensor() || id == record.Body || (pinned && id == record.ConnectedBody))
						continue;
					candidates.push_back(Utils::RopeCandidate{ .Owner = body->GetUserData(),
						.Origin = Utils::GetRopeVectorBits(body->GetPosition()),
						.Centre = Utils::GetRopeVectorBits(body->GetCenterOfMassPosition()),
						.Low = Utils::GetRopeVectorBits(body->GetWorldSpaceBounds().mMin),
						.Body = id });
				}
				std::sort(candidates.begin(), candidates.end());
				glm::dvec3 placed = point;
				for (const Utils::RopeCandidate& candidate : candidates)
				{
					const JPH::Body& body = *locks.TryGetBody(candidate.Body);
					const JPH::RVec3 centreOfMass = body.GetCenterOfMassPosition();
					const glm::dvec3 center(centreOfMass.GetX(), centreOfMass.GetY(), centreOfMass.GetZ());
					const JPH::Quat inverse = body.GetRotation().Conjugated();
					const JPH::Vec3 origin = inverse * Detail::ToJolt(glm::vec3(before - center));
					const JPH::Vec3 direction = inverse * Detail::ToJolt(glm::vec3(placed - before));
					// Front faces only, a convex shape solid (the W70.4 physics review's finding 3): a height field's or a mesh's
					// triangles are surfaces without an inside, and the back ray from a point beneath a terrain hit the triangle the
					// forward ray entered by, from behind, so its chord read nothing however deep the point lay.
					const auto cast = [&body, &raySettings](const JPH::Vec3& from, const JPH::Vec3& along, JPH::RayCastResult& hit)
					{
						JPH::ClosestHitCollisionCollector<JPH::CastRayCollector> collector;
						body.GetShape()->CastRay(JPH::RayCast{ from, along }, raySettings, JPH::SubShapeIDCreator(), collector);
						if (!collector.HadHit())
							return false;
						hit = collector.mHit;
						return true;
					};
					JPH::RayCastResult hit;
					if (!cast(origin, direction, hit))
						continue;
					// The link's chord through the body: from where it enters to the point, or to where it leaves when the point lies
					// beyond it (no front face toward the point before: it lies inside the body, or beneath a surface). A chord of a
					// few radii is a link cutting an edge or corner the cable bends round, which the contacts keep it off.
					JPH::RayCastResult back;
					const float leaves = cast(origin + direction, -direction, back) ? back.mFraction : 0.0f;
					if (static_cast<double>(1.0f - hit.mFraction - leaves) * glm::length(placed - before) <= 4.0 * static_cast<double>(radius))
						continue;
					if (leaves > 0.0f)
					{
						// A point beyond the body, its link through it: only when the cable as formed comes back into the body after it (a
						// catenary dipping through a floor slab and out of its underside, whose later points rise through it again). Tested
						// by its link from the moved point before alone, a point outside every body moved because the one before it had:
						// the first point formed inside a box moved to its entry face, the next point's link from there ran through the
						// box, and every later point piled at that face (the W70.4 pinch fixes).
						bool returns = false;
						for (size_t later = index + 1; later < formed.size() && !returns; ++later)
						{
							const glm::dvec3 from = anchor + glm::dvec3(formed[later - 1]);
							const glm::dvec3 to = anchor + glm::dvec3(formed[later]);
							JPH::RayCastResult again;
							returns = cast(inverse * Detail::ToJolt(glm::vec3(from - center)), inverse * Detail::ToJolt(glm::vec3(to - from)), again) && again.mFraction > 0.0f;
						}
						if (!returns)
							continue;
					}
					else
					{
						// A point inside the body (or beneath its surface) that another body touches from the opposite side (their pushes'
						// normals more than 120 degrees apart: a cable formed under a box resting on a floor) stays where it formed,
						// pinched between them, and its contacts squash it there (decision 3D): moved onto the box's entry face, it left
						// a link through the box that its load path read as stretch.
						const std::optional<glm::vec3> push = GetRopeSpherePush(body, placed, radius);
						const bool pinched = push.has_value() && std::any_of(candidates.begin(), candidates.end(), [&locks, &candidate, &placed, &push, radius](const Utils::RopeCandidate& other)
						{
							if (other.Body == candidate.Body)
								return false;
							const std::optional<glm::vec3> otherPush = GetRopeSpherePush(*locks.TryGetBody(other.Body), placed, radius);
							return otherPush.has_value() && glm::dot(*push, *otherPush) < RopePinchNormalDot;
						});
						if (pinched)
							continue;
					}
					const JPH::Vec3 entry = origin + direction * hit.mFraction;
					const JPH::Vec3 normal = body.GetRotation() * body.GetShape()->GetSurfaceNormal(hit.mSubShapeID2, entry);
					if (normal.LengthSq() <= 1.0e-12f)
						continue;
					const glm::dvec3 face(Detail::ToGlm(normal.Normalized()));
					const glm::dvec3 surface = center + glm::dvec3(Detail::ToGlm(body.GetRotation() * entry));
					const double lift = glm::dot(surface - placed, face) + static_cast<double>(radius) + 1.0e-4;
					if (lift > 0.0)
						placed += face * lift;
				}
				if (placed != point)
				{
					record.Cable.PlacePoint(index, glm::vec3(placed - anchor));
					moved = true;
				}
			}
			if (!moved)
				break;
		}
	}

	bool PhysicsWorld::State::IsRopePointNear(const glm::dvec3& a, const glm::dvec3& b, double distance)
	{
		const glm::dvec3 delta = a - b;
		return glm::dot(delta, delta) <= distance * distance;
	}

	void PhysicsWorld::State::WakeRope(Detail::PhysicsRopeRecord& record)
	{
		record.Sleeping = false;
		record.StillTicks = 0;
		Utils::WakeRopeBody(*System, record.Body);
		Utils::WakeRopeBody(*System, record.ConnectedBody);
	}

	void PhysicsWorld::State::FreeRopeEndsOf(const JPH::BodyID& body)
	{
		for (auto& [handle, record] : Ropes)
		{
			// A free end let go from the destroyed body hangs free of it.
			if (record.ReleasedFrom == body)
				record.ReleasedFrom = JPH::BodyID();
			if (record.Body != body && !(record.Attached && record.ConnectedBody == body))
				continue;
			RemoveRopeConstraint(record);
			if (record.Body == body)
				record.Body = JPH::BodyID();
			if (record.Attached && record.ConnectedBody == body)
			{
				record.Attached = false;
				record.ConnectedBody = JPH::BodyID();
			}
			record.Sleeping = false;
			record.StillTicks = 0;
		}
	}

	void PhysicsWorld::State::NotifyRopesShapeChanged(const JPH::BodyID& body, JPH::Vec3Arg deltaCenterOfMass)
	{
		// The runs' and folds' points on the body are in its centre-of-mass space, as the load path's are: each moves by the
		// change, so a sticking run or a fold stays where it lies on the body.
		const glm::vec3 delta = Detail::ToGlm(deltaCenterOfMass);
		for (Detail::PhysicsRopeRecord* record : OrderRopes())
		{
			if (record->Constraint != nullptr)
				record->Constraint->NotifyShapeChanged(body, deltaCenterOfMass);
			for (Detail::PhysicsRopeRun& run : record->Runs)
			{
				if (run.Node >= 0 || run.Body != body)
					continue;
				run.LocalEntry -= delta;
				run.LocalExit -= delta;
			}
			if (record->Body == body)
				record->StartFoldPoint -= delta;
			if (record->Attached && record->ConnectedBody == body)
				record->EndFoldPoint -= delta;
		}
	}

	void PhysicsWorld::State::MarkRopesPlaced(const JPH::BodyID& body)
	{
		for (Detail::PhysicsRopeRecord* record : OrderRopes())
		{
			if (record->Body == body || (record->Attached && record->ConnectedBody == body))
				record->Reform = true;
		}
		// A teleported body carries no run with it: the cable meets it again where it is now.
		DropRopeRunsOn(body);
	}

	void PhysicsWorld::State::DropRopeRunsOn(const JPH::BodyID& body)
	{
		for (Detail::PhysicsRopeRecord* record : OrderRopes())
		{
			bool dropped = false;
			for (size_t index = record->Runs.size(); index-- > 0;)
			{
				const Detail::PhysicsRopeRun& run = record->Runs[index];
				if (run.Node >= 0 || run.Body != body)
					continue;
				// A segment holds the arc of the run after it, so the merged segment holds the run's arc.
				if (record->Materials.size() == record->Runs.size() + 1)
				{
					record->Materials[index] += record->Materials[index + 1];
					record->Materials.erase(record->Materials.begin() + static_cast<std::ptrdiff_t>(index) + 1);
				}
				if (record->BreakFromEnd.size() == record->Runs.size() + 2)
					record->BreakFromEnd.erase(record->BreakFromEnd.begin() + static_cast<std::ptrdiff_t>(index) + 1);
				record->Runs.erase(record->Runs.begin() + static_cast<std::ptrdiff_t>(index));
				dropped = true;
			}
			if (!dropped)
				continue;
			// The runs left are the ones whose materials Materials holds from the last ApplyRopePath, so the path keeps them as
			// the same layout, whatever the last step formed (a run formed then reads Continues false until the next step, and
			// a new layout would base every segment on the cable's raw material, undoing the strain carry: the W70.3 physics
			// review's finding 1).
			for (Detail::PhysicsRopeRun& run : record->Runs)
				run.Continues = true;
			ApplyRopePath(*record, 0.0f);
			WakeRope(*record);
		}
	}

	void ComputeRopeCatenary(const glm::dvec3& start, const glm::dvec3& end, double length, const glm::dvec3& down, std::span<glm::dvec3> points)
	{
		ENGINE_CORE_ASSERT(points.size() >= 2, "ComputeRopeCatenary: at least two points");
		std::vector<double> arcs(points.size());
		const double last = static_cast<double>(points.size() - 1);
		for (size_t index = 0; index < points.size(); ++index)
			arcs[index] = length * (static_cast<double>(index) / last);
		Detail::FormRopeCatenary(start, end, length, down, arcs, points);
	}

	bool Detail::GetRopeHoldingEdge(const PhysicsRopeRecord& record, const JPH::BodyID& current, JPH::BodyID& other)
	{
		// A rope holds through its load path: both ends attached and its start's body live (a start DestroyBody freed holds
		// nothing until SetRopeStart).
		if (!record.Attached || record.Body.IsInvalid())
			return false;
		if (record.Body == current)
		{
			other = record.ConnectedBody;
			return true;
		}
		if (record.ConnectedBody == current)
		{
			other = record.Body;
			return true;
		}
		return false;
	}

	void PhysicsWorld::State::DestroyAllRopes()
	{
		for (auto& [handle, record] : Ropes)
		{
			if (record.Constraint != nullptr)
				System->RemoveConstraint(record.Constraint.get());
		}
		Ropes.clear();
	}

	void PhysicsWorld::State::PrepareRopes()
	{
		ENGINE_PROFILE_SCOPE("PhysicsWorld::PrepareRopes");
		// What each cable gave the Dynamic bodies it holds and touches in the last step, at the start of this one (so a body's
		// velocity between steps is its solve's): a sleeping body takes it only when it would move faster than Jolt's sleep
		// threshold, smaller pulls on a resting body being what its contacts hold anyway.
		const JPH::BodyLockInterfaceNoLock& locks = System->GetBodyLockInterfaceNoLock();
		const float wakeSpeed = System->GetPhysicsSettings().mPointVelocitySleepThreshold;
		for (Detail::PhysicsRopeRecord* record : OrderRopes())
		{
			for (const Detail::PhysicsRopeImpulse& pending : record->Pending)
			{
				const JPH::BodyLockWrite lock(locks, pending.Body);
				if (!lock.Succeeded() || !lock.GetBody().IsDynamic())
					continue;
				JPH::Body& body = lock.GetBody();
				if (!body.IsActive() && glm::length(pending.Impulse) * body.GetMotionProperties()->GetInverseMass() < wakeSpeed)
					continue;
				const JPH::Vec3 impulse = Detail::ToJolt(pending.Impulse);
				body.AddImpulse(impulse);
				body.AddAngularImpulse(Detail::ToJolt(pending.Arm).Cross(impulse));
				if (!body.IsActive())
					System->GetBodyInterfaceNoLock().ActivateBody(pending.Body);
			}
			record->Pending.clear();
		}
		PlaceRopeNodes();
		for (Detail::PhysicsRopeRecord* record : OrderRopes())
		{
			glm::dvec3 start(0.0);
			glm::dvec3 end(0.0);
			const bool attached = GetRopeEnds(*record, start, end);
			record->StartFrom = start;
			record->EndFrom = attached ? end : record->Cable.GetWorldPoint(record->Cable.GetPoints().size() - 1);
			if (record->Constraint != nullptr)
				record->Constraint->ClearSolved();
		}
	}

	void PhysicsWorld::State::StepRopes(float deltaTime)
	{
		ENGINE_PROFILE_SCOPE("PhysicsWorld::StepRopes");
		const glm::vec3 gravity = Detail::ToGlm(System->GetGravity());
		const JPH::BodyLockInterfaceNoLock& locks = System->GetBodyLockInterfaceNoLock();
		// What the cable gives a Dynamic body (its ends, what it touches) at a world point, kept for the next step's start (its
		// arm from the body's centre of mass formed in double).
		const auto give = [&locks](Detail::PhysicsRopeRecord& record, const JPH::BodyID& id, const glm::vec3& impulse, const glm::dvec3& at)
		{
			if (id.IsInvalid() || impulse == glm::vec3(0.0f))
				return;
			const JPH::Body* body = locks.TryGetBody(id);
			if (body == nullptr || !body->IsDynamic())
				return;
			const JPH::RVec3 centre = body->GetCenterOfMassPosition();
			record.Pending.push_back(Detail::PhysicsRopeImpulse{ .Body = id, .Impulse = impulse, .Arm = glm::vec3(at - glm::dvec3(centre.GetX(), centre.GetY(), centre.GetZ())) });
		};
		// The start's tension: the load path's pull along its first segment and the cable's weight and drag the start takes
		// (a sleeping cable keeps its last step's), 0 while the load path is slack or free.
		const auto readTension = [](Detail::PhysicsRopeRecord& record)
		{
			record.Tension = 0.0f;
			if (record.PathTension > 0.0f)
				record.Tension = glm::length(record.PathTension * record.StartDirection + record.StartImpulse / record.StepDelta);
		};
		const auto isAwake = [](const JPH::Body* body)
		{
			return body != nullptr && body->IsActive();
		};

		// Each rope's readings, break, capstan, ends and contacts, then its step's start, in priority order.
		struct Stepping
		{
			Detail::PhysicsRopeRecord* Record = nullptr;
			glm::dvec3 Start = glm::dvec3(0.0);
			glm::dvec3 End = glm::dvec3(0.0);
			bool EndPinned = false;
			const JPH::Body* StartBody = nullptr;
			const JPH::Body* EndBody = nullptr;
			// Its place in the solve order.
			size_t Order = 0;
		};
		std::vector<Stepping> stepping;
		std::vector<Stepping> sleepers;
		// Whether a body other than its ends that can move and is awake lies within reach of a sleeping cable (its points' box
		// grown by two radii and a centimetre, on its layer): one broad phase query, whose hits' order decides nothing.
		const auto isBodyMovingNear = [this](const Detail::PhysicsRopeRecord& record, const JPH::Body* start, const JPH::Body* end)
		{
			const std::vector<glm::vec3>& points = record.Cable.GetPoints();
			if (points.empty() || !record.Settings.Collide)
				return false;
			glm::vec3 low(std::numeric_limits<float>::max());
			glm::vec3 high(-std::numeric_limits<float>::max());
			for (const glm::vec3& point : points)
			{
				low = glm::min(low, point);
				high = glm::max(high, point);
			}
			const double margin = 2.0 * static_cast<double>(record.Settings.Radius) + 0.01;
			const glm::dvec3 worldLow = record.Cable.GetAnchor() + glm::dvec3(low) - glm::dvec3(margin);
			const glm::dvec3 worldHigh = record.Cable.GetAnchor() + glm::dvec3(high) + glm::dvec3(margin);
			const JPH::AABox box(JPH::Vec3(static_cast<float>(worldLow.x), static_cast<float>(worldLow.y), static_cast<float>(worldLow.z)),
				JPH::Vec3(static_cast<float>(worldHigh.x), static_cast<float>(worldHigh.y), static_cast<float>(worldHigh.z)));
			JPH::AllHitCollisionCollector<JPH::CollideShapeBodyCollector> found;
			const Utils::RopeBroadPhaseLayerFilter broadPhaseFilter;
			const Utils::RopeObjectLayerFilter objectFilter(Specification.Layers, record.Settings.Layer);
			System->GetBroadPhaseQuery().CollideAABox(box, found, broadPhaseFilter, objectFilter);
			const JPH::BodyLockInterfaceNoLock& locks = System->GetBodyLockInterfaceNoLock();
			return std::any_of(found.mHits.begin(), found.mHits.end(), [&locks, start, end](const JPH::BodyID& id)
			{
				const JPH::Body* body = locks.TryGetBody(id);
				return body != nullptr && body != start && body != end && !body->IsSensor() && !body->IsStatic() && body->IsActive();
			});
		};

		for (Detail::PhysicsRopeRecord* pointer : OrderRopes())
		{
			Detail::PhysicsRopeRecord& record = *pointer;
			record.Broke = false;
			record.StepDelta = deltaTime;
			record.Pending.clear();

			// The load path's readings: its segments' tensions (their rows' impulses over the last collision step, or a span
			// Jolt did not solve its spring's pull).
			if (record.Constraint != nullptr)
			{
				const std::vector<float> tensions = record.Constraint->GetSegmentTensions(CollisionStepDelta);
				record.PathTension = tensions.front();
				record.EndTension = tensions.back();
				record.MaxTension = *std::max_element(tensions.begin(), tensions.end());
				record.RunPresses.assign(record.Runs.size(), 0.0f);
				record.RunPulls.assign(record.Runs.size(), glm::vec2(0.0f));
				if (tensions.size() == record.Runs.size() + 1)
				{
					for (size_t run = 0; run < record.Runs.size(); ++run)
					{
						if (record.Runs[run].Node >= 0)
							continue;
						record.RunPresses[run] = 0.5f * (tensions[run] + tensions[run + 1]) * record.Runs[run].Theta;
						record.RunPulls[run] = glm::vec2(tensions[run], tensions[run + 1]);
					}
				}
				record.PathLength = record.Constraint->ComputePathLength();
				record.Constraint->RefreshDirections();
				record.StartDirection = Detail::ToGlm(record.Constraint->GetStartDirection());
				record.EndDirection = Detail::ToGlm(record.Constraint->GetEndDirection());
			}
			else
			{
				record.PathTension = 0.0f;
				record.EndTension = 0.0f;
				record.MaxTension = 0.0f;
				record.RunPresses.clear();
				record.RunPulls.clear();
			}

			// The break (decision 3E): above BreakForce the connected end lets go; the cable hangs from its start.
			if (record.Attached && record.Settings.BreakForce > 0.0f && record.MaxTension > record.Settings.BreakForce)
			{
				record.BreakTension = record.MaxTension;
				RemoveRopeConstraint(record);
				record.Attached = false;
				record.ReleasedFrom = record.ConnectedBody;
				record.ConnectedBody = JPH::BodyID();
				record.Broke = true;
				record.Sleeping = false;
				record.StillTicks = 0;
				ClearRopePath(record);
			}
			// The capstan: which runs stick and slide from the next step, and the sliding spans' material.
			UpdateRopeCapstan(record);
			KeepRopeNodeStates(record);

			Stepping entry;
			entry.Record = &record;
			entry.Order = stepping.size() + sleepers.size();
			entry.EndPinned = GetRopeEnds(record, entry.Start, entry.End);
			entry.StartBody = Utils::FindRopeBody(*System, record.Body);
			entry.EndBody = entry.EndPinned ? Utils::FindRopeBody(*System, record.ConnectedBody) : nullptr;
			record.Cable.Reanchor(entry.Start);
			if (record.Reform)
			{
				record.Reform = false;
				record.Cable.Form(entry.Start, entry.EndPinned ? &entry.End : nullptr, record.Settings, gravity);
				ClearRopeFormation(record);
				record.Sleeping = false;
				record.StillTicks = 0;
				record.StartFrom = entry.Start;
				record.EndFrom = entry.End;
				ClearRopePath(record);
			}
			if (!entry.EndPinned || record.Constraint == nullptr)
				record.PathLength = record.Cable.ComputeLength();

			// Sleep: a still cable whose ends sleep or cannot move stays as it is until an end, its air, a setting or a body moving
			// near it wakes it (the W70.2 review's finding 5: a crate, a character or an aircraft moving into a sleeping power line
			// meets it).
			const bool endsAwake = isAwake(entry.StartBody) || isAwake(entry.EndBody);
			if (record.Sleeping && !endsAwake && !record.AirChanged && !isBodyMovingNear(record, entry.StartBody, entry.EndBody))
			{
				sleepers.push_back(entry);
				continue;
			}
			stepping.push_back(entry);
		}

		// A sleeping cable a stepping one may touch this step wakes (its rope pairs need both stepping).
		if (!sleepers.empty() && !stepping.empty())
		{
			std::vector<Detail::PhysicsRopeRecord*> all;
			for (const Stepping& entry : stepping)
				all.push_back(entry.Record);
			for (const Stepping& entry : sleepers)
				all.push_back(entry.Record);
			const std::vector<Detail::RopeLinkPair> near = GatherRopePairs(all, deltaTime);
			const auto isStepping = [&stepping](const Detail::PhysicsRopeRecord* record)
			{
				return std::any_of(stepping.begin(), stepping.end(), [record](const Stepping& other)
				{
					return other.Record == record;
				});
			};
			for (Stepping& entry : sleepers)
			{
				const bool touched = std::any_of(near.begin(), near.end(), [&entry, &isStepping](const Detail::RopeLinkPair& pair)
				{
					return (pair.A == entry.Record && isStepping(pair.B)) || (pair.B == entry.Record && isStepping(pair.A));
				});
				if (touched)
				{
					entry.Record->Sleeping = false;
					entry.Record->StillTicks = 0;
				}
			}
		}
		for (const Stepping& entry : sleepers)
		{
			if (entry.Record->Sleeping)
			{
				entry.Record->Cable.Hold();
				readTension(*entry.Record);
			}
			else
				stepping.push_back(entry);
		}
		// The stepping ropes in solve order (a woken sleeper joins at its place).
		std::stable_sort(stepping.begin(), stepping.end(), [](const Stepping& a, const Stepping& b)
		{
			return a.Order < b.Order;
		});
		for (const Stepping& entry : stepping)
		{
			Detail::PhysicsRopeRecord& record = *entry.Record;
			// A cable woken (by its air, an end or a body moving near it) counts its still ticks again.
			if (record.Sleeping)
			{
				record.Sleeping = false;
				record.StillTicks = 0;
			}
			record.AirChanged = false;
			record.RopeTouches.clear();
			GatherRopeContacts(record, deltaTime, entry.Start, entry.EndPinned ? &entry.End : nullptr);
			// Each sticking run's press, shared evenly over the cable's contacts on its body that lie along it: on its links from its
			// entry to its exit point, or at an edge (its entry its exit) on the two links that meet there. A sliding run's press
			// holds nothing across the cable (decision 3D): its cable's points do not carry the material's flow through it.
			for (size_t run = 0; run < record.Runs.size() && run < record.RunPresses.size(); ++run)
			{
				const Detail::PhysicsRopeRun& held = record.Runs[run];
				if (held.Slips || !(record.RunPresses[run] > 0.0f))
					continue;
				const auto [from, to] = MapRopeRun(record.Cable, held);
				const auto onRun = [&record, &held, from, to](const Detail::RopeBodyContact& contact)
				{
					return IsRopeContactOnRun(record, held.Body, from, to, contact);
				};
				const auto count = std::count_if(record.Contacts.begin(), record.Contacts.end(), onRun);
				if (count == 0)
					continue;
				const float share = record.RunPresses[run] / static_cast<float>(count);
				for (Detail::RopeBodyContact& contact : record.Contacts)
				{
					if (onRun(contact))
						contact.Press += share;
				}
			}
			PullRopeRuns(record, gravity);
			Detail::RopeCableStepInput input;
			input.DeltaTime = deltaTime;
			input.Gravity = gravity;
			input.Start = Detail::RopeCableEnd{ .Pinned = entry.StartBody != nullptr, .From = record.StartFrom, .To = entry.Start };
			input.End = Detail::RopeCableEnd{ .Pinned = entry.EndPinned, .From = record.EndFrom, .To = entry.End };
			input.PathLength = record.Constraint != nullptr ? record.PathLength : 0.0f;
			input.Tension = record.PathTension;
			input.Taut = record.Constraint != nullptr && record.PathTension > 0.0f;
			input.Pulls = record.Pulls;
			record.Cable.BeginStep(input, record.Settings, record.Contacts);
		}

		// The cables in lockstep: each substep every cable's own constraints and body contacts in priority order, then the rope
		// contacts in canonical order, then their velocities. A pair's touch is its last substep's that touched.
		std::vector<Detail::PhysicsRopeRecord*> records;
		records.reserve(stepping.size());
		for (const Stepping& entry : stepping)
			records.push_back(entry.Record);
		std::vector<Detail::RopeLinkPair> pairs = GatherRopePairs(records, deltaTime);
		for (uint32_t substep = 0; substep < RopeSubsteps; ++substep)
		{
			for (Detail::PhysicsRopeRecord* record : records)
				record->Cable.Substep(substep);
			for (Detail::RopeLinkPair& pair : pairs)
			{
				const std::optional<Detail::RopeLinkTouch> touch = Detail::RopeCable::SolveLinkPair(pair.A->Cable, pair.LinkA, pair.B->Cable, pair.LinkB,
					pair.Offset, pair.Side);
				if (touch.has_value())
					pair.Touch = touch;
			}
			for (Detail::PhysicsRopeRecord* record : records)
				record->Cable.FinishSubstep();
		}
		for (const Detail::RopeLinkPair& pair : pairs)
		{
			if (!pair.Touch.has_value())
				continue;
			pair.A->RopeTouches.push_back(Detail::PhysicsRopeTouch{ .Link = pair.LinkA, .Along = pair.Touch->AlongA, .Other = pair.HandleB, .Normal = pair.Touch->Normal });
			if (pair.A != pair.B)
				pair.B->RopeTouches.push_back(
					Detail::PhysicsRopeTouch{ .Link = pair.LinkB, .Along = pair.Touch->AlongB, .Other = pair.HandleA, .Normal = -pair.Touch->Normal });
		}

		for (const Stepping& entry : stepping)
		{
			Detail::PhysicsRopeRecord& record = *entry.Record;
			const Detail::RopeCableStepResult result = record.Cable.EndStep();
			record.StartImpulse = result.StartImpulse;
			record.EndImpulse = result.EndImpulse;
			readTension(record);
			if (entry.StartBody != nullptr)
				give(record, record.Body, result.StartImpulse, entry.Start);
			if (entry.EndPinned)
				give(record, record.ConnectedBody, result.EndImpulse, entry.End);
			// What it pressed on the Dynamic bodies it touched, at the touching points: slack, what its contacts gave them; taut, the
			// weight of the points they held, since a taut cable's tension acts on a body through its load path's runs (its
			// contacts' impulses also carry that tension's press where it bends round the body; the W70.2 review's finding 7).
			bool touchesMoving = false;
			for (const Detail::RopeBodyContact& contact : record.Contacts)
			{
				if (!contact.Touching)
					continue;
				const JPH::BodyID body = record.ContactBodies[contact.Target];
				const JPH::Body* touched = locks.TryGetBody(body);
				touchesMoving = touchesMoving || (touched != nullptr && touched->IsActive());
				const glm::vec3 impulse = result.Taut ? contact.Held * gravity * deltaTime : contact.Impulse;
				give(record, body, impulse, record.Cable.GetAnchor() + glm::dvec3(contact.Point + contact.SurfaceVelocity * deltaTime));
			}
			// The wraps the cable makes now, for the next step's load path.
			DetectRopeWraps(record);

			// Still: its ends asleep or unable to move, nothing it touches moving, and every point within RopeSleepSpeed times
			// RopeSleepTicks steps of where it was when the window began (the W70.2 review's fixes: a slack cable's catenary keeps a
			// numerical stir of about 1.5 mm/s at each step, its links pulling only in one pass a substep, while it moves under
			// 0.4 mm in 10 s; read by its speed at a step, a power line between two posts never slept). A window that a point
			// leaves starts again from where the cable is.
			const bool endsStill = !isAwake(entry.StartBody) && !isAwake(entry.EndBody) && !touchesMoving;
			const std::vector<glm::vec3>& points = record.Cable.GetPoints();
			const float reach = RopeSleepSpeed * static_cast<float>(RopeSleepTicks) * deltaTime;
			const auto leftWindow = [&record, &points, reach]()
			{
				for (size_t point = 0; point < points.size(); ++point)
				{
					if (glm::length(points[point] - record.StillFrom[point]) > reach)
						return true;
				}
				return false;
			};
			if (!endsStill)
				record.StillTicks = 0;
			else if (record.StillTicks == 0 || record.StillFrom.size() != points.size() || leftWindow())
			{
				record.StillFrom = points;
				record.StillTicks = 1;
			}
			else if (++record.StillTicks > RopeSleepTicks)
			{
				record.Sleeping = true;
				record.Cable.Stop();
			}
		}

		// The rope wraps between every rope's cable now (a sleeping rope's from its last touches), then each load path for the
		// next step.
		const std::vector<Detail::PhysicsRopeRecord*> ordered = OrderRopes();
		for (Detail::PhysicsRopeRecord* record : ordered)
		{
			std::erase_if(record->Runs, [](const Detail::PhysicsRopeRun& run)
			{
				return run.Node >= 0;
			});
		}
		BuildRopeNodes(ordered);
		for (Detail::PhysicsRopeRecord* record : ordered)
			ApplyRopePath(*record, deltaTime);
	}

	void PhysicsWorld::State::PullRopeRuns(Detail::PhysicsRopeRecord& record, const glm::vec3& gravity)
	{
		// A run's place along its body answers to the load path (decision 3D, the lead's rule at W70.4). The path pulls the run
		// with its sides' tensions along their directions; their part across the cable in the body's surface (along an edge, a
		// bar) vanishes only where the path is shortest, and the light cable alone never felt it: a crosswind slid the cable
		// along a ledge's edge and the load path carried its load 22 m after it, lifting it 3.9 m. So the pull acts on the cable
		// as a force: along a = n x c, f(s) = (u_in + u_out) . a with the run moved by s a (unit directions to the nodes either
		// side, at the sides' mean tension T: weighted by each side's own tension the bar case pumped), on the cable between the
		// nodes in the shape of the run moved with its spans straight (RopeRunPull: on the run's points alone it kinked the cable,
		// which rang through the statics on a frictionless post). Its statics are where the pull and the cable's weight along a,
		// G, fall to the run's cone: T f(s*) + G = +-T hold, hold mu theta for a sticking run (Coulomb's cone of its press, which
		// its contacts' friction holds) and 0 for a sliding one. The pull moves the cable no farther than s* in a step, and its
		// size is its mean over the way there, T (W(0) - W(s*)) / s*, W(s) the path's length through the run moved by s a. W is
		// convex (W' = -f, f falling), so over any part of the way the pull's work is at most what the path's shortening
		// releases: it adds no energy, and the run comes to its statics through its own motion. A run whose extent hopped this
		// step (not Steady: the hop moves its load path this step), a rope wrap's node, a run without both sides pulling, one
		// whose contacts' mean normal is shorter than RopeRunPullCone (a deeper wrap, round a post, whose direction along its
		// edge is ill-defined and whose capstan governs the cable) and one without statics within its spans take none.
		record.Pulls.clear();
		if (record.Constraint == nullptr || record.RunPulls.size() != record.Runs.size() || record.Runs.empty())
			return;
		const Detail::RopeCable& cable = record.Cable;
		const std::vector<glm::vec3>& points = cable.GetPoints();
		const size_t count = points.size();
		const auto pointAt = [&cable](float fromEnd)
		{
			return GetRopePointAt(cable, fromEnd);
		};
		std::vector<float> shape;
		for (size_t run = 0; run < record.Runs.size(); ++run)
		{
			const Detail::PhysicsRopeRun& held = record.Runs[run];
			const glm::vec2 pulls = record.RunPulls[run];
			if (held.Node >= 0 || !held.Steady || !(pulls.x > 0.0f) || !(pulls.y > 0.0f) || held.Entry > held.Exit)
				continue;
			// Its points now, from the material it was found at (a winch's new point moves them along the cable).
			const auto [entry, exit] = MapRopeRun(cable, held);
			if (entry < 1 || exit > static_cast<int64_t>(count) - 2)
				continue;
			// The nodes either side: the runs before and after it (a rope wrap's node included), else the cable's ends.
			int64_t first = 0;
			int64_t last = static_cast<int64_t>(count) - 1;
			if (run > 0)
				first = pointAt(record.Runs[run - 1].ExitFromEnd);
			if (run + 1 < record.Runs.size())
				last = pointAt(record.Runs[run + 1].EntryFromEnd);
			if (first < 0 || first >= entry || last <= exit || last >= static_cast<int64_t>(count))
				continue;
			// The direction across the cable in the body's surface: n x c, n the mean of the run's contacts' normals (the bisector
			// of an edge's faces, a bar's top) and c the cable's direction through the run in the plane across n (its exit point
			// less its entry, or at an edge the turn's in less out direction). A wrap whose normals spread wider than the cone has
			// no such direction.
			glm::vec3 normals(0.0f);
			uint32_t contacts = 0;
			for (const Detail::RopeBodyContact& contact : record.Contacts)
			{
				if (IsRopeContactOnRun(record, held.Body, entry, exit, contact))
				{
					normals += contact.Normal;
					++contacts;
				}
			}
			const float normalsLength = glm::length(normals);
			if (contacts == 0 || !(normalsLength > RopeRunPullCone * static_cast<float>(contacts)))
				continue;
			const glm::vec3 n = normals / normalsLength;
			const glm::vec3 p = points[static_cast<size_t>(first)];
			const glm::vec3 q = points[static_cast<size_t>(last)];
			const glm::vec3 xIn = points[static_cast<size_t>(entry)];
			const glm::vec3 xOut = points[static_cast<size_t>(exit)];
			glm::vec3 through = xOut - xIn;
			if (exit == entry)
			{
				const float lengthIn = glm::length(xIn - p);
				const float lengthOut = glm::length(q - xOut);
				if (!(lengthIn > 0.0f) || !(lengthOut > 0.0f))
					continue;
				through = (xIn - p) / lengthIn + (q - xOut) / lengthOut;
			}
			through -= glm::dot(through, n) * n;
			const float throughLength = glm::length(through);
			if (!(throughLength > 1.0e-6f))
				continue;
			const glm::vec3 a = glm::cross(n, through / throughLength);
			const auto pathLength = [&a, &p, &q, &xIn, &xOut](float s)
			{
				return glm::length(p - (xIn + s * a)) + glm::length(q - (xOut + s * a));
			};
			const auto part = [&a, &p, &q, &xIn, &xOut](float s)
			{
				const glm::vec3 toIn = p - (xIn + s * a);
				const glm::vec3 toOut = q - (xOut + s * a);
				const float lengthIn = glm::length(toIn);
				const float lengthOut = glm::length(toOut);
				float sum = 0.0f;
				if (lengthIn > 0.0f)
					sum += glm::dot(toIn, a) / lengthIn;
				if (lengthOut > 0.0f)
					sum += glm::dot(toOut, a) / lengthOut;
				return sum;
			};
			// The cable's weight along a on the shape the pull moves (RopeRunPull): sum m phi g . a over the points between the nodes.
			shape.assign(static_cast<size_t>(last - first + 1), 0.0f);
			Detail::ComputeRopePullShape(points, static_cast<uint32_t>(first), static_cast<uint32_t>(entry), static_cast<uint32_t>(exit),
				static_cast<uint32_t>(last), shape);
			const float lean = glm::dot(gravity, a);
			float weight = 0.0f;
			for (int64_t point = first + 1; point < last; ++point)
			{
				const float before = point == 1 ? cable.GetFirstMaterial() : cable.GetSpacing();
				weight += 0.5f * (before + cable.GetSpacing()) * record.Settings.MassPerMetre * shape[static_cast<size_t>(point - first)] * lean;
			}
			const float tension = 0.5f * (pulls.x + pulls.y);
			const float hold = held.Slips ? 0.0f : held.Mu * held.Theta;
			const float now = part(0.0f) + weight / tension;
			if (!(std::abs(now) > hold))
				continue;
			// The statics, where the load path's part and the weight's fall to the cone along the sign of their sum now: the root
			// of f(s) = sign hold - weight / T, bracketed by doubling within the spans' reach (none there: no statics, no pull), then
			// halved.
			const float sign = now > 0.0f ? 1.0f : -1.0f;
			const float target = sign * hold - weight / tension;
			const float reach = glm::length(p - xIn) + glm::length(q - xOut);
			float low = 0.0f;
			float high = 0.01f;
			while (high < reach && sign * (part(sign * high) - target) > 0.0f)
				high *= 2.0f;
			if (sign * (part(sign * high) - target) > 0.0f)
				continue;
			for (int halving = 0; halving < RopeRunStaticsHalvings; ++halving)
			{
				const float middle = 0.5f * (low + high);
				if (sign * (part(sign * middle) - target) > 0.0f)
					low = middle;
				else
					high = middle;
			}
			const float shortening = pathLength(0.0f) - pathLength(sign * low);
			if (!(low > 0.0f) || !(shortening > 0.0f))
				continue;
			// The mean pull over the way to the statics, on the cable between the nodes, and the way.
			Detail::RopeRunPull pull;
			pull.First = static_cast<uint32_t>(first);
			pull.Entry = static_cast<uint32_t>(entry);
			pull.Exit = static_cast<uint32_t>(exit);
			pull.Last = static_cast<uint32_t>(last);
			pull.Direction = sign * a;
			pull.Force = tension * shortening / low;
			pull.Reach = low;
			record.Pulls.push_back(pull);
		}
	}

	void PhysicsWorld::State::GatherRopeContacts(Detail::PhysicsRopeRecord& record, float deltaTime, const glm::dvec3& start, const glm::dvec3* end)
	{
		record.Contacts.clear();
		record.ContactBodies.clear();
		record.ContactColliders.clear();
		// A free end's point that left the body it was let go from (within a radius of its surface, or out of it) is no longer
		// that body's to hold: its contacts hold the cable out of it from then on.
		if (!record.ReleasedFrom.IsInvalid())
		{
			const JPH::Body* released = Utils::FindRopeBody(*System, record.ReleasedFrom);
			bool holds = released != nullptr && end == nullptr && record.Settings.Collide;
			if (holds)
			{
				const JPH::RVec3 centreOfMass = released->GetCenterOfMassPosition();
				const glm::dvec3 endPoint = record.Cable.GetWorldPoint(record.Cable.GetPoints().size() - 1);
				const glm::dvec3 relative = endPoint - glm::dvec3(centreOfMass.GetX(), centreOfMass.GetY(), centreOfMass.GetZ());
				holds = IsRopePointInside(*released, glm::vec3(relative), record.Settings.Radius);
			}
			if (!holds)
				record.ReleasedFrom = JPH::BodyID();
		}
		if (!record.Settings.Collide)
			return;
		const Detail::RopeCable& cable = record.Cable;
		const std::vector<glm::vec3>& points = cable.GetPoints();
		const std::vector<glm::vec3>& velocities = cable.GetVelocities();
		const glm::dvec3 anchor = cable.GetAnchor();
		const float radius = record.Settings.Radius;
		const size_t links = points.size() - 1;

		// How far anything of the cable can go in the step: its fastest point and its ends' moves, plus a radius and a hair.
		float reach = 0.0f;
		for (const glm::vec3& velocity : velocities)
			reach = std::max(reach, glm::length(velocity));
		reach *= deltaTime;
		reach = std::max(reach, static_cast<float>(glm::length(start - record.StartFrom)));
		if (end != nullptr)
			reach = std::max(reach, static_cast<float>(glm::length(*end - record.EndFrom)));
		const float margin = reach + 2.0f * radius + 0.01f;

		glm::vec3 low(std::numeric_limits<float>::max());
		glm::vec3 high(-std::numeric_limits<float>::max());
		for (const glm::vec3& point : points)
		{
			low = glm::min(low, point);
			high = glm::max(high, point);
		}
		const glm::dvec3 worldLow = anchor + glm::dvec3(low) - glm::dvec3(margin);
		const glm::dvec3 worldHigh = anchor + glm::dvec3(high) + glm::dvec3(margin);
		const JPH::AABox box(JPH::Vec3(static_cast<float>(worldLow.x), static_cast<float>(worldLow.y), static_cast<float>(worldLow.z)),
			JPH::Vec3(static_cast<float>(worldHigh.x), static_cast<float>(worldHigh.y), static_cast<float>(worldHigh.z)));
		JPH::AllHitCollisionCollector<JPH::CollideShapeBodyCollector> found;
		const Utils::RopeBroadPhaseLayerFilter broadPhaseFilter;
		const Utils::RopeObjectLayerFilter objectFilter(Specification.Layers, record.Settings.Layer);
		System->GetBroadPhaseQuery().CollideAABox(box, found, broadPhaseFilter, objectFilter);

		const JPH::BodyLockInterfaceNoLock& locks = System->GetBodyLockInterfaceNoLock();
		std::vector<Utils::RopeCandidate> candidates;
		candidates.reserve(found.mHits.size());
		for (const JPH::BodyID& id : found.mHits)
		{
			const JPH::Body* body = locks.TryGetBody(id);
			if (body == nullptr || body->IsSensor())
				continue;
			candidates.push_back(Utils::RopeCandidate{ .Owner = body->GetUserData(),
				.Origin = Utils::GetRopeVectorBits(body->GetPosition()),
				.Centre = Utils::GetRopeVectorBits(body->GetCenterOfMassPosition()),
				.Low = Utils::GetRopeVectorBits(body->GetWorldSpaceBounds().mMin),
				.Body = id });
		}
		// The session's bodies never share a key (owners are unique, a Foliage's cells have distinct centres); two bodies a caller
		// made alike, with one user data, pose and shape, meet the cable alike in either order.
		std::sort(candidates.begin(), candidates.end());

		// The ends' attachments (relative to the anchor): an end body never touches the cable within 4 radii of them.
		const glm::vec3 startPoint = glm::vec3(start - anchor);
		const glm::vec3 endPoint = end != nullptr ? glm::vec3(*end - anchor) : glm::vec3(0.0f);
		const float ignore = 4.0f * radius;
		// The shapes the cable meets bodies with: a capsule per link (an edge or corner between two points) and a sphere per
		// point (the face, edge or corner nearest it).
		JPH::SphereShape sphere(radius);
		sphere.SetEmbedded();

		for (const Utils::RopeCandidate& candidate : candidates)
		{
			const JPH::Body& body = *locks.TryGetBody(candidate.Body);
			const JPH::AABox bounds = body.GetWorldSpaceBounds();
			const JPH::RVec3 centreOfMass = body.GetCenterOfMassPosition();
			const glm::dvec3 center(centreOfMass.GetX(), centreOfMass.GetY(), centreOfMass.GetZ());
			// A moving body's contacts start the step where it was (the W70.2 review's finding 3): its reach over the step grows
			// the margin it is met within, as the cable's own reach does (an end body's moves are in the cable's reach already).
			const bool endBody = candidate.Body == record.Body || (end != nullptr && candidate.Body == record.ConnectedBody);
			const float bodyReach = body.IsStatic() || endBody
				? 0.0f
				: (body.GetLinearVelocity().Length() + body.GetAngularVelocity().Length() * 0.5f * bounds.GetSize().Length()) * deltaTime;
			const float bodyMargin = margin + bodyReach;
			const glm::vec3 boundsLow = glm::vec3(glm::dvec3(Detail::ToGlm(bounds.mMin)) - anchor) - glm::vec3(bodyMargin);
			const glm::vec3 boundsHigh = glm::vec3(glm::dvec3(Detail::ToGlm(bounds.mMax)) - anchor) + glm::vec3(bodyMargin);
			const JPH::Mat44 bodyFrame = JPH::Mat44::sRotation(body.GetRotation());
			const bool isStart = candidate.Body == record.Body;
			const bool isEnd = end != nullptr && candidate.Body == record.ConnectedBody;
			const uint32_t slot = candidate.Body.GetIndex();
			const Detail::PhysicsBodyRecord* bodyRecord = slot < Bodies.size() && Bodies[slot].ID == candidate.Body ? &Bodies[slot] : nullptr;
			uint32_t target = UINT32_MAX;
			// A body that holds an end of the cable inside it (an attachment at its centre, a load let go of): the links from that
			// end that reach inside the body (a contact deeper than the radius: the crossing one included), and the next if it
			// presses on the surface, never touch it, nor do their points. The others do (a skid's edge, a floor under a dropped
			// end). The end's point itself lies inside such a body (Shape::CollidePoint), deeper than the radius and the body's
			// reach: a body the end only lies beside or on holds nothing, however deep its edge cuts the end's link (read by depth
			// alone, a box's edge 2.5 cm from a pinned end let the cable's last links fall through the box's top). Only the end's
			// own body holds it (the start's; the connected end's while it is attached to a body; a free end's, the body it was let
			// go from), never an end at a world point: another body its attachment is pressed into (a load resting on a floor, its
			// attachment on its face a centimetre into the floor; a ground anchor below the floor's top) holds nothing. Without
			// either rule the floor dropped the links beside the end, which sank deeper, so it dropped the next ones, and the cable
			// fell through it.
			const size_t firstContact = record.Contacts.size();
			std::vector<float> depths(links, -std::numeric_limits<float>::max());
			std::vector<float> pointDepths(links + 1, -std::numeric_limits<float>::max());

			// A point (relative to the anchor) where the shape `shape` touches the body, in the body's centre-of-mass frame: its
			// pose relative to the body computed in double from the anchor and the points, rounded once, so a cable far from the
			// origin touches as precisely as at home.
			const auto collide = [&](const JPH::Shape& shape, const glm::vec3& at, const JPH::Quat& turn, JPH::AllHitCollisionCollector<JPH::CollideShapeCollector>& hits)
			{
				const glm::vec3 relative = glm::vec3(anchor + glm::dvec3(at) - center);
				const JPH::Mat44 frame = JPH::Mat44::sRotationTranslation(turn, Detail::ToJolt(relative));
				JPH::CollideShapeSettings settings;
				settings.mMaxSeparationDistance = bodyMargin;
				JPH::CollisionDispatch::sCollideShapeVsShape(&shape, body.GetShape(), JPH::Vec3::sOne(), JPH::Vec3::sOne(), frame, bodyFrame, JPH::SubShapeIDCreator(),
					JPH::SubShapeIDCreator(), settings, hits);
			};
			// A contact from `hit` holding the link's point `along` (a point's own when `atPoint`), unless an end body's
			// attachment is within 4 radii of `onCable`.
			const auto add = [&](const JPH::CollideShapeResult& hit, uint32_t link, float along, bool atPoint, const glm::vec3& onCable)
			{
				if ((isStart && glm::length(onCable - startPoint) < ignore) || (isEnd && glm::length(onCable - endPoint) < ignore))
					return;
				const uint32_t collider = bodyRecord != nullptr && bodyRecord->Shape != nullptr
					? ResolveColliderUserData(*bodyRecord->Shape, hit.mSubShapeID2.GetValue())
					: 0;
				float friction = body.GetFriction();
				if (bodyRecord != nullptr)
				{
					for (const PhysicsColliderSurface& surfaceEntry : bodyRecord->Surfaces)
					{
						if (surfaceEntry.Collider == collider)
							friction = surfaceEntry.Friction;
					}
				}
				if (target == UINT32_MAX)
				{
					target = static_cast<uint32_t>(record.ContactBodies.size());
					record.ContactBodies.push_back(candidate.Body);
				}
				const glm::vec3 surface = glm::vec3(center + glm::dvec3(Detail::ToGlm(hit.mContactPointOn2)) - anchor);
				// The surface point's arm from the body's centre of mass, formed in double.
				const glm::vec3 arm(anchor + glm::dvec3(surface) - center);
				const glm::vec3 surfaceVelocity = body.IsStatic() ? glm::vec3(0.0f) : Detail::ToGlm(body.GetPointVelocityCOM(Detail::ToJolt(arm)));
				// The cable steps over the interval Jolt just took, its ends from where they were: the plane starts where the
				// surface was at the step's start and reaches where it is now at the step's end.
				record.Contacts.push_back(Detail::RopeBodyContact{ .Link = link,
					.Along = along,
					.AtPoint = atPoint,
					.Point = surface - surfaceVelocity * deltaTime,
					.Normal = Detail::ToGlm(-hit.mPenetrationAxis.Normalized()),
					.SurfaceVelocity = surfaceVelocity,
					.Friction = std::sqrt(record.Settings.Friction * friction),
					.Target = target,
					.HoldsEnd = isStart ? Detail::RopeContactEnd::Start : (isEnd ? Detail::RopeContactEnd::End : Detail::RopeContactEnd::None) });
				record.ContactColliders.push_back(collider);
			};
			const auto nearBody = [&boundsLow, &boundsHigh](const glm::vec3& from, const glm::vec3& to)
			{
				return !(to.x < boundsLow.x || from.x > boundsHigh.x || to.y < boundsLow.y || from.y > boundsHigh.y || to.z < boundsLow.z || from.z > boundsHigh.z);
			};

			for (size_t link = 0; link < links; ++link)
			{
				const glm::vec3& a = points[link];
				const glm::vec3& b = points[link + 1];
				if (!nearBody(glm::min(a, b) - glm::vec3(radius), glm::max(a, b) + glm::vec3(radius)))
					continue;
				const glm::vec3 axis = b - a;
				const float length = glm::length(axis);
				JPH::CapsuleShape capsule(std::max(0.5f * length, 1.0e-4f), radius);
				capsule.SetEmbedded();
				const JPH::Quat turn = length > 1.0e-6f ? JPH::Quat::sFromTo(JPH::Vec3::sAxisY(), Detail::ToJolt(axis / length)) : JPH::Quat::sIdentity();
				JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> hits;
				collide(capsule, a + 0.5f * axis, turn, hits);
				for (const JPH::CollideShapeResult& hit : hits.mHits)
				{
					if (hit.mPenetrationAxis.LengthSq() <= 1.0e-12f)
						continue;
					const glm::vec3 onCapsule = glm::vec3(center + glm::dvec3(Detail::ToGlm(hit.mContactPointOn1)) - anchor);
					const float along = length > 1.0e-6f ? std::clamp(glm::dot(onCapsule - a, axis) / (length * length), 0.0f, 1.0f) : 0.0f;
					depths[link] = std::max(depths[link], hit.mPenetrationDepth);
					add(hit, static_cast<uint32_t>(link), along, false, a + axis * along);
				}
			}
			for (size_t point = 0; point <= links; ++point)
			{
				const glm::vec3& at = points[point];
				if (!nearBody(at - glm::vec3(radius), at + glm::vec3(radius)))
					continue;
				JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> hits;
				collide(sphere, at, JPH::Quat::sIdentity(), hits);
				for (const JPH::CollideShapeResult& hit : hits.mHits)
				{
					if (hit.mPenetrationAxis.LengthSq() <= 1.0e-12f)
						continue;
					const bool last = point == links;
					pointDepths[point] = std::max(pointDepths[point], hit.mPenetrationDepth);
					add(hit, static_cast<uint32_t>(last ? point - 1 : point), last ? 1.0f : 0.0f, true, at);
				}
			}

			// From the end inside the body over the links that reach inside it, and the next one while it presses on the surface;
			// the points of those links but the last's outer one. A moving body's surface came its reach over the step into the
			// cable lying on it, so a link is inside it only deeper than that as well (a cable resting on a platform rising at
			// 1 m/s is 1.7 cm inside its surface after Jolt's step).
			const float inside = radius + bodyReach;
			// The sphere's depth at a point is the radius plus the point's own depth inside the body.
			const auto holdsInside = [&body, &bodyFrame, &anchor, &center, &points, &pointDepths, radius, inside](size_t point)
			{
				if (pointDepths[point] <= radius + inside)
					return false;
				const glm::vec3 relative = glm::vec3(anchor + glm::dvec3(points[point]) - center);
				JPH::AnyHitCollisionCollector<JPH::CollidePointCollector> collector;
				body.GetShape()->CollidePoint(bodyFrame.Multiply3x3Transposed(Detail::ToJolt(relative)), JPH::SubShapeIDCreator(), collector);
				return collector.HadHit();
			};
			// The one body that may hold each end inside it: the start's own; the connected end's own while it is attached to a
			// body; for a free end, the body it was let go from (ReleasedFrom). No body holds an end at a world point, nor a start
			// whose body was destroyed (the W70.4 physics review's finding 7: held by any body, a ground anchor below a floor's top
			// or a let-go end pressed into a floor sank through it as the end-held one did).
			const bool holdsEnd = end != nullptr ? isEnd : (!record.ReleasedFrom.IsInvalid() && candidate.Body == record.ReleasedFrom);
			// How many points from a pinned end lying `depth` inside the body (the end itself the first) its attachment keeps within a
			// radius of the body's surface: the ball of that radius round the end lies inside the body, so a point whose reach from
			// the end along the cable (`reachOf(k)` for the k-th point from the end, its long-range attachment's) is under depth
			// plus the radius never lies clear of the body. Those points, and every link that touches one of them (from the end to the first point beyond them), never
			// touch the body: a contact there would push its point where its links and the attachment never let it be, the two
			// fighting every substep (a cable from a post's centre, its first point on the post's underside 0.1 m below: on a
			// third of the steps Jolt read the link from that point clear of the face, so the post's contact there was kept, pushed
			// the point a radius below the face, where the next step read the link just touching and kept it again, while the
			// first link pulled the point back; the cable jittered 2 cm a tick and never slept).
			const auto heldNear = [links, radius](float depth, const auto& reachOf)
			{
				size_t count = 1;
				while (count <= links && reachOf(count) < depth + radius)
					++count;
				return count;
			};
			const auto startReach = [&cable](size_t fromStart)
			{
				return cable.GetStartReach(fromStart);
			};
			const auto endReach = [&cable, links](size_t fromEnd)
			{
				return cable.GetEndReach(links - fromEnd);
			};
			size_t keepFrom = 0;
			if (links > 0 && isStart && depths[0] > inside && holdsInside(0))
			{
				while (keepFrom < links && depths[keepFrom] > inside)
					++keepFrom;
				if (keepFrom < links && depths[keepFrom] > 0.0f)
					++keepFrom;
				keepFrom = std::max(keepFrom, heldNear(GetRopePointDepth(body, glm::vec3(start - center), radius), startReach));
			}
			size_t keepTo = links;
			if (links > 0 && holdsEnd && depths[links - 1] > inside && holdsInside(links))
			{
				while (keepTo > keepFrom && depths[keepTo - 1] > inside)
					--keepTo;
				if (keepTo > keepFrom && depths[keepTo - 1] > 0.0f)
					--keepTo;
				// Only a pinned end's attachment holds its neighbours: a free end let go of inside a body moves out of it with them.
				if (end != nullptr)
					keepTo = std::min(keepTo, links - std::min(heldNear(GetRopePointDepth(body, glm::vec3(*end - center), radius), endReach), links));
			}
			// Whether a point's own sphere touches the body: its contact's depth, or the body's shape holding the point. A sphere
			// centred on a face reads its depth from either side at Jolt's whim (a world-point end on a floor's top read 1 cm in on
			// most steps and 1.2 cm clear on others, its contact point on the sphere's far side), so a point on or in the body
			// touches it whatever its sphere reads. Read for the cable's ends, the points a contact's pinned share needs.
			const auto touches = [&body, &bodyFrame, &anchor, &center, &points, &pointDepths, links](size_t point)
			{
				if (pointDepths[point] > 0.0f)
					return true;
				if (point != 0 && point != links)
					return false;
				const glm::vec3 relative = glm::vec3(anchor + glm::dvec3(points[point]) - center);
				JPH::AnyHitCollisionCollector<JPH::CollidePointCollector> holds;
				body.GetShape()->CollidePoint(bodyFrame.Multiply3x3Transposed(Detail::ToJolt(relative)), JPH::SubShapeIDCreator(), holds);
				return holds.HadHit();
			};
			std::vector<Detail::RopeBodyContact> kept;
			std::vector<uint32_t> keptColliders;
			for (size_t index = firstContact; index < record.Contacts.size(); ++index)
			{
				Detail::RopeBodyContact& contact = record.Contacts[index];
				contact.TouchesA = touches(contact.Link);
				contact.TouchesB = touches(contact.Link + 1);
				const bool keep = contact.AtPoint ? (contact.Link + (contact.Along > 0.5f ? 1u : 0u) >= keepFrom && contact.Link + (contact.Along > 0.5f ? 1u : 0u) <= keepTo)
												  : (contact.Link >= keepFrom && contact.Link < keepTo);
				if (!keep)
					continue;
				kept.push_back(contact);
				keptColliders.push_back(record.ContactColliders[index]);
			}
			record.Contacts.resize(firstContact);
			record.ContactColliders.resize(firstContact);
			record.Contacts.insert(record.Contacts.end(), kept.begin(), kept.end());
			record.ContactColliders.insert(record.ContactColliders.end(), keptColliders.begin(), keptColliders.end());
			if (kept.empty() && target != UINT32_MAX && target + 1 == record.ContactBodies.size())
				record.ContactBodies.pop_back();
		}

		// A cable squashed between two bodies (the W70.4 pinch fixes, the lead's rule): where two bodies' contacts hold the same
		// point from opposite sides (their normals more than 120 degrees apart), each touching it (its point less than 0.1 mm off
		// the surface, or in it), neither pushes: each allows the depth its point lies at now (RopeBodyContact::Squash), so the
		// point stays where it lies and gives neither body an impulse. Pushed out by each in turn, the points under a box resting
		// across a cable on a floor were pressed 2 cm into the floor and kinked every tick, the kinks made runs on the floor, and
		// the rope never slept. A body resting on a pinched cable so settles through it onto what lies beneath, its underside
		// overlapping the cable by up to its diameter (decision 3D).
		const auto heldPoint = [](const Detail::RopeBodyContact& contact)
		{
			return contact.Link + (contact.Along > 0.5f ? 1u : 0u);
		};
		const auto depthNow = [&points, radius, deltaTime](const Detail::RopeBodyContact& contact)
		{
			const glm::vec3 at = points[contact.Link] * (1.0f - contact.Along) + points[contact.Link + 1] * contact.Along;
			return glm::dot(at - (contact.Point + contact.SurfaceVelocity * deltaTime), contact.Normal) - radius;
		};
		std::vector<uint32_t> byPoint(record.Contacts.size());
		std::iota(byPoint.begin(), byPoint.end(), 0u);
		std::stable_sort(byPoint.begin(), byPoint.end(), [&record, &heldPoint](uint32_t a, uint32_t b)
		{
			return heldPoint(record.Contacts[a]) < heldPoint(record.Contacts[b]);
		});
		for (size_t first = 0; first < byPoint.size();)
		{
			size_t last = first + 1;
			while (last < byPoint.size() && heldPoint(record.Contacts[byPoint[last]]) == heldPoint(record.Contacts[byPoint[first]]))
				++last;
			for (size_t one = first; one < last; ++one)
			{
				for (size_t other = one + 1; other < last; ++other)
				{
					Detail::RopeBodyContact& a = record.Contacts[byPoint[one]];
					Detail::RopeBodyContact& b = record.Contacts[byPoint[other]];
					if (a.Target == b.Target || glm::dot(a.Normal, b.Normal) >= RopePinchNormalDot)
						continue;
					const float depthA = depthNow(a);
					const float depthB = depthNow(b);
					if (depthA >= RopeAttachedInsideDepth || depthB >= RopeAttachedInsideDepth)
						continue;
					a.Squash = std::max(a.Squash, -depthA);
					b.Squash = std::max(b.Squash, -depthB);
				}
			}
			first = last;
		}
	}

	std::vector<Detail::RopeLinkPair> PhysicsWorld::State::GatherRopePairs(std::span<Detail::PhysicsRopeRecord* const> ropes, float deltaTime) const
	{
		struct LinkBox
		{
			glm::dvec3 Low{};
			glm::dvec3 High{};
			uint32_t Rope = 0;
			uint32_t Link = 0;
		};
		std::vector<LinkBox> boxes;
		for (uint32_t rope = 0; rope < ropes.size(); ++rope)
		{
			const Detail::PhysicsRopeRecord& record = *ropes[rope];
			if (!record.Settings.Collide || !record.Settings.CollideRopes)
				continue;
			const Detail::RopeCable& cable = record.Cable;
			const std::vector<glm::vec3>& points = cable.GetPoints();
			const std::vector<glm::vec3>& velocities = cable.GetVelocities();
			const double grow = static_cast<double>(record.Settings.Radius) + 0.01;
			for (uint32_t link = 0; link + 1 < points.size(); ++link)
			{
				glm::vec3 low = glm::min(points[link], points[link + 1]);
				glm::vec3 high = glm::max(points[link], points[link + 1]);
				low = glm::min(low, glm::min(points[link] + velocities[link] * deltaTime, points[link + 1] + velocities[link + 1] * deltaTime));
				high = glm::max(high, glm::max(points[link] + velocities[link] * deltaTime, points[link + 1] + velocities[link + 1] * deltaTime));
				boxes.push_back(LinkBox{ .Low = cable.GetAnchor() + glm::dvec3(low) - glm::dvec3(grow),
					.High = cable.GetAnchor() + glm::dvec3(high) + glm::dvec3(grow),
					.Rope = rope,
					.Link = link });
			}
		}
		// The sweep runs along the axis the boxes' centres spread most on (the lowest axis of equal spreads), so a vertical hoist
		// cable or a line along z sweeps in O(n), not in every pair of its links (the W70.2 review's finding 8).
		glm::dvec3 lowest(std::numeric_limits<double>::max());
		glm::dvec3 highest(-std::numeric_limits<double>::max());
		for (const LinkBox& box : boxes)
		{
			const glm::dvec3 centre = 0.5 * (box.Low + box.High);
			lowest = glm::min(lowest, centre);
			highest = glm::max(highest, centre);
		}
		const glm::dvec3 spread = highest - lowest;
		const int axis = spread.x >= spread.y && spread.x >= spread.z ? 0 : (spread.y >= spread.z ? 1 : 2);
		std::stable_sort(boxes.begin(), boxes.end(), [axis](const LinkBox& a, const LinkBox& b)
		{
			return a.Low[axis] < b.Low[axis];
		});

		std::vector<Detail::RopeLinkPair> pairs;
		for (size_t first = 0; first < boxes.size(); ++first)
		{
			for (size_t second = first + 1; second < boxes.size() && boxes[second].Low[axis] <= boxes[first].High[axis]; ++second)
			{
				const LinkBox* a = &boxes[first];
				const LinkBox* b = &boxes[second];
				if (a->High.x < b->Low.x || b->High.x < a->Low.x || a->High.y < b->Low.y || b->High.y < a->Low.y || a->High.z < b->Low.z
					|| b->High.z < a->Low.z)
					continue;
				if (b->Rope < a->Rope || (b->Rope == a->Rope && b->Link < a->Link))
					std::swap(a, b);
				if (a->Rope == b->Rope)
				{
					if (b->Link - a->Link <= 2)
						continue;
				}
				else
				{
					const PhysicsObjectLayer layerA = MakePhysicsObjectLayer(ropes[a->Rope]->Settings.Layer, PhysicsObjectKind::Moving);
					const PhysicsObjectLayer layerB = MakePhysicsObjectLayer(ropes[b->Rope]->Settings.Layer, PhysicsObjectKind::Moving);
					if (!Specification.Layers.ShouldCollide(layerA, layerB))
						continue;
				}
				// The side each link began the step on (the direction from B's to A's between their closest points).
				const glm::vec3 offset = glm::vec3(ropes[b->Rope]->Cable.GetAnchor() - ropes[a->Rope]->Cable.GetAnchor());
				const glm::vec3 between = Detail::RopeCable::MeasureLinkPair(ropes[a->Rope]->Cable, a->Link, ropes[b->Rope]->Cable, b->Link, offset);
				const float apart = glm::length(between);
				pairs.push_back(Detail::RopeLinkPair{ .A = ropes[a->Rope],
					.LinkA = a->Link,
					.B = ropes[b->Rope],
					.LinkB = b->Link,
					.Offset = offset,
					.Side = apart > 1.0e-6f ? between / apart : glm::vec3(0.0f),
					.RopeA = a->Rope,
					.RopeB = b->Rope,
					.HandleA = ropes[a->Rope]->Handle,
					.HandleB = ropes[b->Rope]->Handle });
			}
		}
		std::sort(pairs.begin(), pairs.end(), [](const Detail::RopeLinkPair& x, const Detail::RopeLinkPair& y)
		{
			if (x.RopeA != y.RopeA)
				return x.RopeA < y.RopeA;
			if (x.RopeB != y.RopeB)
				return x.RopeB < y.RopeB;
			if (x.LinkA != y.LinkA)
				return x.LinkA < y.LinkA;
			return x.LinkB < y.LinkB;
		});
		return pairs;
	}

	void PhysicsWorld::State::UpdateRopeCapstan(Detail::PhysicsRopeRecord& record)
	{
		if (record.Constraint == nullptr || record.Runs.empty())
			return;
		const std::vector<float> tensions = record.Constraint->GetSegmentTensions(CollisionStepDelta);
		std::vector<float> lengths;
		record.Constraint->ComputeSegmentLengths(lengths);
		std::vector<float> rates;
		record.Constraint->ComputeSegmentRates(rates);
		std::vector<float> materials(record.Constraint->GetMaterials().begin(), record.Constraint->GetMaterials().end());
		const size_t segments = materials.size();
		if (tensions.size() != segments || lengths.size() != segments || rates.size() != segments || record.Runs.size() + 1 != segments)
			return;

		// The spans Jolt solved: each segment's span's last segment (segments joined by sliding runs).
		std::vector<size_t> spanLast(segments, 0);
		for (size_t segment = segments; segment-- > 0;)
			spanLast[segment] = segment + 1 < segments && record.Runs[segment].Slips ? spanLast[segment + 1] : segment;

		// Each sliding span (segments joined by sliding runs) shares its material out as the span at rest holds it: at the one
		// tension t whose segments' strains w_k t / EA fit the span's material into the path as it lies, sum L_k / (1 + w_k t / EA)
		// = sum l_k (w_k the capstan factors the step solved with; Newton's steps from t = 0, the sum convex and falling in t),
		// each segment then L_k / (1 + w_k t / EA); a slack span's by its segments' lengths. So a run that sticks again leaves its
		// sides at tensions in the capstan's ratio, and the sliding row's stretch sum (L - l) sees no step. In double, the span's
		// total kept exactly (its last segment takes what the others leave).
		const std::span<const Detail::RopePathRun> pathRuns = record.Constraint->GetRuns();
		const double stiffness = record.Settings.Stiffness;
		size_t first = 0;
		while (first < segments)
		{
			const size_t last = spanLast[first];
			if (last > first)
			{
				std::vector<double> weights(last - first + 1, 1.0);
				for (size_t segment = first + 1; segment <= last; ++segment)
					weights[segment - first] = weights[segment - first - 1] * static_cast<double>(pathRuns[segment - 1].Capstan);
				double total = 0.0;
				for (size_t segment = first; segment <= last; ++segment)
					total += materials[segment];
				const auto fit = [&lengths, &weights, first, last, stiffness](double tension)
				{
					double sum = 0.0;
					for (size_t segment = first; segment <= last; ++segment)
						sum += lengths[segment] / (1.0 + weights[segment - first] * tension / stiffness);
					return sum;
				};
				const double slack = fit(0.0);
				double tension = 0.0;
				if (slack > total)
				{
					for (uint32_t step = 0; step < 16; ++step)
					{
						const double excess = fit(tension) - total;
						double slope = 0.0;
						for (size_t segment = first; segment <= last; ++segment)
						{
							const double strain = 1.0 + weights[segment - first] * tension / stiffness;
							slope -= lengths[segment] * weights[segment - first] / stiffness / (strain * strain);
						}
						if (!(excess > 1.0e-12 * total) || !(slope < 0.0))
							break;
						tension -= excess / slope;
					}
				}
				double assigned = 0.0;
				for (size_t segment = first; segment < last; ++segment)
				{
					const double share = slack > total ? lengths[segment] / (1.0 + weights[segment - first] * tension / stiffness)
													   : (slack > 0.0 ? lengths[segment] * total / slack : total / static_cast<double>(last - first + 1));
					materials[segment] = std::max(static_cast<float>(share), 1.0e-4f);
					assigned += materials[segment];
				}
				materials[last] = static_cast<float>(std::max(total - assigned, 1.0e-4));
			}
			first = last + 1;
		}

		// Stick and slip (decision 3C as amended at the W70.2 review). A sticking run slips from the next step once its sides'
		// tensions part by more than e^(mu theta), toward the heavier side. A sliding run's flow is the rate of its span's segments
		// after it (the material crossing it, from the path bodies' velocities after the step); it sticks again when that flow
		// turns against its direction (the slide stopped), or when it has flowed slower than RopeStickSpeed without speeding up
		// for RopeStickSteps steps in a row (a slide coming to rest). A slide that starts from rest speeds up every step, however
		// slowly, so it never sticks on its way out.
		for (size_t run = 0; run < record.Runs.size(); ++run)
		{
			Detail::PhysicsRopeRun& wrap = record.Runs[run];
			const float hold = DetMath::Exp(std::min(wrap.Mu * wrap.Theta, Detail::MaxRopeCapstanExponent));
			const float lower = std::min(tensions[run], tensions[run + 1]);
			const float higher = std::max(tensions[run], tensions[run + 1]);
			if (!wrap.Slips)
			{
				if (higher > 0.0f && higher > hold * lower * (1.0f + Detail::RopeSlipMargin))
				{
					wrap.Slips = true;
					wrap.Direction = tensions[run + 1] > tensions[run] ? 1 : -1;
					wrap.Flow = 0.0f;
					wrap.SlowSteps = 0;
				}
				continue;
			}
			if (wrap.Mu * wrap.Theta <= 1.0e-6f)
				continue; // a frictionless run always slides
			float flow = 0.0f;
			for (size_t segment = run + 1; segment <= spanLast[run]; ++segment)
				flow += rates[segment];
			const float along = flow * static_cast<float>(wrap.Direction);
			const float before = wrap.Flow * static_cast<float>(wrap.Direction);
			bool sticks = along < 0.0f;
			if (!sticks && along < Detail::RopeStickSpeed && along <= before)
				sticks = ++wrap.SlowSteps >= Detail::RopeStickSteps;
			else
				wrap.SlowSteps = 0;
			if (sticks)
			{
				wrap.Slips = false;
				wrap.Flow = 0.0f;
				wrap.SlowSteps = 0;
			}
			else
				wrap.Flow = flow;
		}
		record.Materials = materials;
	}

	// After the cable's step: the wraps it makes for the next step's load path (decision 3D). A point lies on a body when its
	// nearest contact after the step is within half a radius (two radii for a point of a run of that body the step before); it
	// bends when its incoming and outgoing directions part by more than 1 degree (0.5 to stay bent) and the bend presses into
	// that contact's normal. A run spans the points near one body (each with a contact of it: a cable lifting off a face
	// between two corners stays one run) from a bent point on it to the last; a run on the start's body before any other folds
	// into the start (the path starts at its exit), one on the end's body into the end (the path ends at its entry). Then the
	// unwrap rule: the load path runs straight from each run to the next, so a run's ends are trimmed while that path would not
	// press into the body there by the bend's angle (a cable landing on a face, or lifting off a corner), and a run trimmed
	// away goes. A run's theta is the path's turning over it into the body (each bend weighted by how squarely it presses into
	// the surface, so a cable's kinks along a face cancel), its mu its points' largest friction.
	void PhysicsWorld::State::DetectRopeWraps(Detail::PhysicsRopeRecord& record)
	{
		const Detail::RopeCable& cable = record.Cable;
		const std::vector<glm::vec3>& points = cable.GetPoints();
		const size_t count = points.size();
		const glm::dvec3 anchor = cable.GetAnchor();
		const std::vector<Detail::PhysicsRopeRun> previous = std::move(record.Runs);
		record.Runs.clear();
		record.StartFold = 0;
		record.EndFold = static_cast<uint32_t>(count - 1);
		record.EndFolded = false;
		if (record.Constraint == nullptr || count < 3)
			return;
		const float radius = record.Settings.Radius;
		const float spacing = cable.GetSpacing();

		// Whether point `point` lay in a run of `body` the step before, by its material from the cable's end (which a winch's
		// new point and a new spacing keep).
		const auto wasIn = [&previous, &cable, spacing](size_t point, const JPH::BodyID& body)
		{
			const float at = cable.GetMaterialFromEnd(point);
			return std::any_of(previous.begin(), previous.end(), [at, spacing, &body](const Detail::PhysicsRopeRun& run)
			{
				return run.Node < 0 && run.Body == body && at <= run.EntryFromEnd + spacing && at + spacing >= run.ExitFromEnd;
			});
		};

		// Each point's nearest surface after the step: the smallest gap of its own contacts and its links'.
		std::vector<int32_t> nearest(count, -1);
		for (size_t index = 0; index < record.Contacts.size(); ++index)
		{
			const Detail::RopeBodyContact& contact = record.Contacts[index];
			const auto consider = [&record, &nearest, &contact, index](size_t point)
			{
				if (nearest[point] < 0 || contact.Gap < record.Contacts[static_cast<size_t>(nearest[point])].Gap)
					nearest[point] = static_cast<int32_t>(index);
			};
			if (contact.AtPoint)
				consider(contact.Link + (contact.Along > 0.5f ? 1u : 0u));
			else
			{
				consider(contact.Link);
				consider(contact.Link + 1);
			}
		}
		// Near: the body of a point's nearest contact; on: that contact within its tolerance.
		std::vector<int32_t> near(count, -1);
		std::vector<bool> on(count, false);
		std::vector<bool> stays(count, false);
		std::vector<glm::vec3> normals(count, glm::vec3(0.0f));
		std::vector<float> frictions(count, 0.0f);
		for (size_t point = 0; point < count; ++point)
		{
			if (nearest[point] < 0)
				continue;
			const Detail::RopeBodyContact& contact = record.Contacts[static_cast<size_t>(nearest[point])];
			near[point] = static_cast<int32_t>(contact.Target);
			stays[point] = wasIn(point, record.ContactBodies[contact.Target]);
			on[point] = contact.Gap <= (stays[point] ? RopeWrapStayGap : RopeWrapEnterGap) * radius;
			normals[point] = contact.Normal;
			frictions[point] = contact.Friction;
		}

		const auto angleBetween = [](const glm::vec3& a, const glm::vec3& b)
		{
			return DetMath::ATan2(glm::length(glm::cross(a, b)), glm::dot(a, b));
		};
		// How far a bend from `in` to `out` (unit) turns into the surface of `normal`: its angle in full while its curvature lies
		// within 45 degrees of pointing into the surface (an edge's or corner's normal lies anywhere in its cone, so a contact's
		// normal there may be either face's), less as it turns sideways, negative as it turns away.
		const auto turnInto = [&angleBetween](const glm::vec3& in, const glm::vec3& out, const glm::vec3& normal)
		{
			const glm::vec3 curvature = out - in;
			const float length = glm::length(curvature);
			if (length <= 1.0e-7f)
				return 0.0f;
			return angleBetween(in, out) * std::clamp(-std::numbers::sqrt2_v<float> * glm::dot(curvature / length, normal), -1.0f, 1.0f);
		};
		constexpr float Enter = 1.0f * JointDegreesToRadians;
		constexpr float Stay = 0.5f * JointDegreesToRadians;
		std::vector<float> bends(count, 0.0f);
		std::vector<bool> bent(count, false);
		for (size_t point = 1; point + 1 < count; ++point)
		{
			if (near[point] < 0)
				continue;
			const glm::vec3 in = points[point] - points[point - 1];
			const glm::vec3 out = points[point + 1] - points[point];
			const float inLength = glm::length(in);
			const float outLength = glm::length(out);
			if (inLength <= 1.0e-6f || outLength <= 1.0e-6f)
				continue;
			bends[point] = turnInto(in / inLength, out / outLength, normals[point]);
			bent[point] = on[point] && bends[point] > (stays[point] ? Stay : Enter);
		}

		// Whether an end's attachment lies inside its body: a fold is the cable leaving its attachment along the body's surface,
		// and one that leaves it from inside (an attachment at its centre) is no fold, however the cable whips round the body.
		// Inside is the attachment's own point deeper than 0.1 mm (RopeAttachedInsideDepth): one on the body's face, a hook at a
		// load's top-face centre or the edge of its underside, is on the surface and folds (the W70.4 physics review's finding
		// 8: counted inside by Shape::CollidePoint alone, it never folded, and the path ran from it through the body).
		const auto attachedInside = [this, radius](const JPH::BodyID& id, const glm::vec3& anchor)
		{
			const JPH::Body* body = id.IsInvalid() ? nullptr : Utils::FindRopeBody(*System, id);
			if (body == nullptr)
				return false;
			const glm::vec3 relative = Detail::ToGlm(body->GetRotation() * (Detail::ToJolt(anchor) - body->GetShape()->GetCenterOfMass()));
			return GetRopePointDepth(*body, relative, radius) > RopeAttachedInsideDepth;
		};
		const bool startInside = attachedInside(record.Body, record.Anchor);
		const bool endInside = attachedInside(record.ConnectedBody, record.ConnectedAnchor);

		// The spans: the points near one body from a bent point to the last bent one, the start's and the end's folds marked.
		enum class SpanKind : uint8_t
		{
			Run,
			StartFold,
			EndFold
		};
		struct Span
		{
			int32_t Target = -1;
			size_t Entry = 0;
			size_t Exit = 0;
			SpanKind Kind = SpanKind::Run;
			bool Dropped = false;
		};
		// A fold holds cable lying along its end's body: at least two links from the attachment to its bend. One link round a
		// small body is the cable leaving its attachment, not cable lying along the body, and its toggling moved the path by up to
		// the link (a hook 1 cm off a 4 cm load's face).
		const auto foldLies = [count](const Span& span)
		{
			const size_t from = span.Kind == SpanKind::StartFold ? 0 : span.Entry;
			const size_t to = span.Kind == SpanKind::StartFold ? span.Exit : count - 1;
			return to >= from + 2;
		};
		std::vector<Span> spans;
		size_t point = 1;
		while (point + 1 < count)
		{
			if (!bent[point])
			{
				++point;
				continue;
			}
			const int32_t target = near[point];
			const JPH::BodyID body = record.ContactBodies[static_cast<size_t>(target)];
			// A point near no body that lay in a run of this one the step before keeps the run whole (a cable lifting a hair off
			// a face between two corners as it slides round them).
			const auto keepsRun = [&near, &wasIn, &body, target](size_t index)
			{
				return near[index] == target || (near[index] < 0 && wasIn(index, body));
			};
			size_t exit = point;
			size_t next = point;
			while (next + 1 < count && keepsRun(next))
			{
				if (bent[next] && near[next] == target)
					exit = next;
				++next;
			}
			Span span{ .Target = target, .Entry = point, .Exit = exit };
			// A fold is the cable lying along its end's body before it bends off it (a skid): every point between the attachment
			// and the bend lies near the body, but those within 4 radii of the attachment (which never touch it). One that leaves
			// the body from inside it (an attachment at its centre: the points before it have no contact there) is no fold.
			const auto liesAlong = [&near, &points, target, radius](size_t from, size_t to, size_t attachment)
			{
				for (size_t index = from; index < to; ++index)
				{
					if (near[index] != target && glm::length(points[index] - points[attachment]) >= 4.0f * radius)
						return false;
				}
				return true;
			};
			if (body == record.Body && spans.empty())
			{
				span.Kind = SpanKind::StartFold;
				span.Dropped = startInside || !liesAlong(1, span.Entry, 0) || !foldLies(span);
			}
			else if (body == record.ConnectedBody)
			{
				span.Kind = SpanKind::EndFold;
				span.Dropped = endInside || !liesAlong(span.Exit + 1, count - 1, count - 1) || !foldLies(span);
			}
			spans.push_back(span);
			if (span.Kind == SpanKind::EndFold)
				break;
			point = next;
		}

		// The unwrap rule, repeated until nothing changes: the path from the node before a span (the last live span's exit, or
		// the start) and to the node after it (the next live span's entry, or the end) must turn into the body at its entry and
		// exit. A fold's path runs from the start's attachment to its exit (into the end's from its entry).
		const auto at = [&anchor, &points](size_t index)
		{
			return anchor + glm::dvec3(points[index]);
		};
		const auto toward = [](const glm::dvec3& from, const glm::dvec3& to)
		{
			const glm::dvec3 delta = to - from;
			const double length = std::sqrt(glm::dot(delta, delta));
			return length > 1.0e-9 ? glm::vec3(delta / length) : glm::vec3(0.0f);
		};
		const auto neighbours = [&spans, &at, count](size_t index, glm::dvec3& before, glm::dvec3& after)
		{
			before = at(0);
			for (size_t other = index; other-- > 0;)
			{
				if (!spans[other].Dropped)
				{
					before = at(spans[other].Exit);
					break;
				}
			}
			after = at(count - 1);
			for (size_t other = index + 1; other < spans.size(); ++other)
			{
				if (!spans[other].Dropped)
				{
					after = at(spans[other].Entry);
					break;
				}
			}
		};
		// The directions into and out of the span's entry (from `before`) and exit (to `after`).
		const auto entryTurn = [&](const Span& span, const glm::dvec3& before, const glm::dvec3& after)
		{
			const glm::vec3 in = toward(before, at(span.Entry));
			const glm::vec3 out = span.Entry == span.Exit || span.Kind == SpanKind::EndFold
				? toward(at(span.Entry), span.Kind == SpanKind::EndFold ? at(count - 1) : after)
				: toward(at(span.Entry), at(span.Entry + 1));
			return turnInto(in, out, normals[span.Entry]);
		};
		const auto exitTurn = [&](const Span& span, const glm::dvec3& before, const glm::dvec3& after)
		{
			const glm::vec3 in = span.Entry == span.Exit || span.Kind == SpanKind::StartFold
				? toward(span.Kind == SpanKind::StartFold ? at(0) : before, at(span.Exit))
				: toward(at(span.Exit - 1), at(span.Exit));
			const glm::vec3 out = toward(at(span.Exit), after);
			return turnInto(in, out, normals[span.Exit]);
		};
		for (size_t pass = 0; pass <= spans.size(); ++pass)
		{
			bool changed = false;
			for (size_t index = 0; index < spans.size(); ++index)
			{
				Span& span = spans[index];
				if (span.Dropped)
					continue;
				glm::dvec3 before(0.0);
				glm::dvec3 after(0.0);
				neighbours(index, before, after);
				while (!span.Dropped && span.Kind != SpanKind::StartFold && entryTurn(span, before, after) <= (stays[span.Entry] ? Stay : Enter))
				{
					changed = true;
					if (span.Entry == span.Exit)
						span.Dropped = true;
					else
						++span.Entry;
				}
				while (!span.Dropped && span.Kind != SpanKind::EndFold && exitTurn(span, before, after) <= (stays[span.Exit] ? Stay : Enter))
				{
					changed = true;
					if (span.Entry == span.Exit)
						span.Dropped = true;
					else
						--span.Exit;
				}
				if (!span.Dropped && span.Kind != SpanKind::Run && !foldLies(span))
				{
					changed = true;
					span.Dropped = true;
				}
			}
			if (!changed)
				break;
		}

		const JPH::BodyLockInterfaceNoLock& locks = System->GetBodyLockInterfaceNoLock();
		for (size_t index = 0; index < spans.size(); ++index)
		{
			const Span& span = spans[index];
			if (span.Dropped)
				continue;
			if (span.Kind == SpanKind::StartFold)
			{
				record.StartFold = static_cast<uint32_t>(span.Exit);
				continue;
			}
			if (span.Kind == SpanKind::EndFold)
			{
				record.EndFold = static_cast<uint32_t>(span.Entry);
				record.EndFolded = true;
				continue;
			}
			glm::dvec3 before(0.0);
			glm::dvec3 after(0.0);
			neighbours(index, before, after);
			Detail::PhysicsRopeRun run;
			run.Body = record.ContactBodies[static_cast<size_t>(span.Target)];
			run.Entry = static_cast<uint32_t>(span.Entry);
			run.Exit = static_cast<uint32_t>(span.Exit);
			// The path's turning into the body over the run: into its entry, along the cable, out of its exit.
			if (span.Entry == span.Exit)
				run.Theta = entryTurn(span, before, after);
			else
			{
				run.Theta = entryTurn(span, before, after) + exitTurn(span, before, after);
				for (size_t inner = span.Entry + 1; inner < span.Exit; ++inner)
					run.Theta += bends[inner];
			}
			run.Theta = std::max(run.Theta, 0.0f);
			for (size_t inner = span.Entry; inner <= span.Exit; ++inner)
				run.Mu = std::max(run.Mu, frictions[inner]);
			// Its arc is the cable's material between its entry and exit: the cable's own polyline cuts the corners it bends round
			// and moves with its every small motion, while its material is the length it lays round the body.
			run.EntryFromEnd = cable.GetMaterialFromEnd(span.Entry);
			run.ExitFromEnd = cable.GetMaterialFromEnd(span.Exit);
			run.Arc = run.EntryFromEnd - run.ExitFromEnd;
			const JPH::Body* body = locks.TryGetBody(run.Body);
			if (body != nullptr)
			{
				run.Owner = body->GetUserData();
				run.Centre = Utils::GetRopeVectorBits(body->GetCenterOfMassPosition());
				run.LocalEntry = Utils::ToRopeBodyPoint(*body, at(span.Entry));
				run.LocalExit = Utils::ToRopeBodyPoint(*body, at(span.Exit));
			}
			// The state of the run it continues (the same body, overlapping along the material), else sticking (sliding when
			// frictionless). A sticking run's ends hold within a point of where they were along the material (where its bend lies
			// between two points the first or last bent one may change from step to step), so its sticking span never follows the
			// cable's own small motion, whose length a stiff span would read as tension; a sliding run's ends follow the cable,
			// its span keeping its length through the arcs (ApplyRopePath).
			run.Slips = run.Mu * run.Theta <= 1.0e-6f;
			for (const Detail::PhysicsRopeRun& old : previous)
			{
				if (old.Node < 0 && old.Body == run.Body && run.ExitFromEnd <= old.EntryFromEnd + 2.0f * spacing
					&& old.ExitFromEnd <= run.EntryFromEnd + 2.0f * spacing)
				{
					run.Slips = old.Slips || run.Slips;
					run.Direction = old.Direction;
					run.Flow = old.Flow;
					run.SlowSteps = old.SlowSteps;
					run.Continues = true;
					if (old.Slips)
					{
						// A sliding run's material crosses it, so its ends follow the cable's bends wherever they lie now, and its
						// arc carries on (ApplyRopePath keeps its span's length through it).
						run.Arc = old.Arc;
						run.Steady = run.EntryFromEnd == old.EntryFromEnd && run.ExitFromEnd == old.ExitFromEnd;
						break;
					}
					const float keep = 1.01f * spacing;
					const auto pointAt = [&cable](float fromEnd)
					{
						return static_cast<uint32_t>(GetRopePointAt(cable, fromEnd));
					};
					if (std::abs(old.EntryFromEnd - run.EntryFromEnd) <= keep && old.EntryFromEnd < cable.GetMaterialFromEnd(0))
					{
						run.EntryFromEnd = old.EntryFromEnd;
						run.Entry = pointAt(old.EntryFromEnd);
						run.LocalEntry = old.LocalEntry;
					}
					if (std::abs(old.ExitFromEnd - run.ExitFromEnd) <= keep)
					{
						run.ExitFromEnd = old.ExitFromEnd;
						run.Exit = pointAt(old.ExitFromEnd);
						run.LocalExit = old.LocalExit;
					}
					// Its arc grows and shrinks with the material its ends moved by (a run that has always stuck: the material
					// between them), so one that slid and sticks now keeps its length.
					run.Arc = old.Arc + (run.EntryFromEnd - old.EntryFromEnd) - (run.ExitFromEnd - old.ExitFromEnd);
					run.Steady = run.EntryFromEnd == old.EntryFromEnd && run.ExitFromEnd == old.ExitFromEnd;
					break;
				}
			}
			record.Runs.push_back(run);
		}
	}

	void PhysicsWorld::State::BuildRopeNodes(std::span<Detail::PhysicsRopeRecord* const> ropes)
	{
		const std::vector<Detail::PhysicsRopeNode> previous = std::move(RopeNodes);
		RopeNodes.clear();
		const auto isPair = [](const Detail::PhysicsRopeNode& node, RopeHandle a, RopeHandle b)
		{
			return (node.Hanging == a && node.Supporter == b) || (node.Hanging == b && node.Supporter == a);
		};
		const auto angleBetween = [](const glm::vec3& a, const glm::vec3& b)
		{
			return DetMath::ATan2(glm::length(glm::cross(a, b)), glm::dot(a, b));
		};
		// Where `hanging`'s cable bends over `supporter`'s, pressing toward it by more than `threshold`, at one of its touches:
		// the inner point of the touching link that bends more.
		struct Bend
		{
			uint32_t Point = 0;
			float Angle = 0.0f;
			glm::vec3 Normal = glm::vec3(0.0f);
		};
		const auto findBend = [&angleBetween](const Detail::PhysicsRopeRecord& hanging, RopeHandle supporter, float threshold) -> std::optional<Bend>
		{
			const std::vector<glm::vec3>& points = hanging.Cable.GetPoints();
			const auto bendAt = [&points, &angleBetween](uint32_t index)
			{
				if (index == 0 || index + 1 >= points.size())
					return -1.0f;
				return angleBetween(points[index] - points[index - 1], points[index + 1] - points[index]);
			};
			for (const Detail::PhysicsRopeTouch& touch : hanging.RopeTouches)
			{
				if (touch.Other != supporter)
					continue;
				const uint32_t point = bendAt(touch.Link) >= bendAt(touch.Link + 1) ? touch.Link : touch.Link + 1;
				if (point == 0 || point + 1 >= points.size())
					continue;
				const glm::vec3 in = points[point] - points[point - 1];
				const glm::vec3 out = points[point + 1] - points[point];
				const float inLength = glm::length(in);
				const float outLength = glm::length(out);
				if (inLength <= 1.0e-6f || outLength <= 1.0e-6f)
					continue;
				const float angle = angleBetween(in, out);
				if (angle > threshold && glm::dot(out / outLength - in / inLength, touch.Normal) < 0.0f)
					return Bend{ .Point = point, .Angle = angle, .Normal = touch.Normal };
			}
			return std::nullopt;
		};

		// Whether `supporter` pulls at its cable point `point` (decision 3C: a node goes when a rope goes slack; the W70.2 review's
		// finding 10): its load path pulled in the last step, or, straight between its ends, its path bent through that point is at
		// least its length. A rope's load path pulls through a node only once the node bends it, so a line held at its length
		// takes a load hung over it, and a slack line lets the load sink, its cable lying on the line's, until it does.
		const auto supporterPulls = [this](const Detail::PhysicsRopeRecord& supporter, uint32_t point)
		{
			if (supporter.MaxTension > 0.0f)
				return true;
			if (!supporter.Runs.empty() || supporter.StartFold > 0 || supporter.EndFolded)
				return false;
			glm::dvec3 start(0.0);
			glm::dvec3 end(0.0);
			if (!GetRopeEnds(supporter, start, end))
				return false;
			const glm::dvec3 touch = supporter.Cable.GetAnchor() + glm::dvec3(supporter.Cable.GetPoints()[point]);
			return glm::length(touch - start) + glm::length(end - touch) >= static_cast<double>(supporter.Settings.Length);
		};

		// One node per pair of ropes whose cables touch, each with a load path, taken in the solve order: the rope that hangs
		// keeps its role while it bends 0.5 degrees, else the first of the two in the solve order to bend 1 degree hangs.
		for (Detail::PhysicsRopeRecord* first : ropes)
		{
			if (first->Constraint == nullptr)
				continue;
			for (const Detail::PhysicsRopeTouch& touch : first->RopeTouches)
			{
				const auto other = Ropes.find(touch.Other.GetValue());
				if (other == Ropes.end() || &other->second == first || other->second.Constraint == nullptr)
					continue;
				const RopeHandle a = first->Handle;
				const RopeHandle b = other->second.Handle;
				if (std::any_of(RopeNodes.begin(), RopeNodes.end(), [&isPair, a, b](const Detail::PhysicsRopeNode& node)
				{
					return isPair(node, a, b);
				}))
					continue;
				const auto last = std::find_if(previous.begin(), previous.end(), [&isPair, a, b](const Detail::PhysicsRopeNode& node)
				{
					return isPair(node, a, b);
				});
				Detail::PhysicsRopeRecord& partner = other->second;
				std::array<std::pair<Detail::PhysicsRopeRecord*, Detail::PhysicsRopeRecord*>, 2> roles{ std::pair(first, &partner), std::pair(&partner, first) };
				if (last != previous.end() && last->Hanging == b)
					std::swap(roles[0], roles[1]);
				for (size_t role = 0; role < roles.size(); ++role)
				{
					Detail::PhysicsRopeRecord& hanging = *roles[role].first;
					Detail::PhysicsRopeRecord& supporter = *roles[role].second;
					const bool keeps = last != previous.end() && last->Hanging == hanging.Handle;
					const std::optional<Bend> bend = findBend(hanging, supporter.Handle, (keeps ? 0.5f : 1.0f) * JointDegreesToRadians);
					if (!bend.has_value())
						continue;
					// The supporter's point under it: the nearest of its inner points.
					const Detail::RopeCable& below = supporter.Cable;
					const glm::vec3 here = glm::vec3(hanging.Cable.GetAnchor() + glm::dvec3(hanging.Cable.GetPoints()[bend->Point]) - below.GetAnchor());
					uint32_t nearest = 1;
					float best = std::numeric_limits<float>::max();
					for (uint32_t candidate = 1; candidate + 1 < below.GetPoints().size(); ++candidate)
					{
						const float distance = glm::length(below.GetPoints()[candidate] - here);
						if (distance < best)
						{
							best = distance;
							nearest = candidate;
						}
					}
					if (!supporterPulls(supporter, nearest))
						continue;
					const std::vector<glm::vec3>& support = below.GetPoints();
					Detail::PhysicsRopeNode node;
					node.Hanging = hanging.Handle;
					node.Supporter = supporter.Handle;
					node.HangingPoint = bend->Point;
					node.SupporterPoint = nearest;
					node.HangingTheta = bend->Angle;
					node.SupporterTheta = angleBetween(support[nearest] - support[nearest - 1], support[nearest + 1] - support[nearest]);
					node.Mu = std::sqrt(hanging.Settings.Friction * supporter.Settings.Friction);
					node.Continues = last != previous.end();
					if (last != previous.end())
					{
						// Placed from where it was last step (relative to that step's supporter's anchor), its sides' states kept.
						const Detail::PhysicsRopeRecord& lastSupporter = last->Supporter == first->Handle ? *first : partner;
						node.Position = glm::vec3(lastSupporter.Cable.GetAnchor() + glm::dvec3(last->Position) - below.GetAnchor());
						const bool same = last->Hanging == hanging.Handle;
						node.HangingSlips = same ? last->HangingSlips : last->SupporterSlips;
						node.HangingDirection = same ? last->HangingDirection : last->SupporterDirection;
						node.HangingFlow = same ? last->HangingFlow : last->SupporterFlow;
						node.SupporterFlow = same ? last->SupporterFlow : last->HangingFlow;
						node.HangingSlowSteps = same ? last->HangingSlowSteps : last->SupporterSlowSteps;
						node.SupporterSlowSteps = same ? last->SupporterSlowSteps : last->HangingSlowSteps;
						node.SupporterSlips = same ? last->SupporterSlips : last->HangingSlips;
						node.SupporterDirection = same ? last->SupporterDirection : last->HangingDirection;
					}
					else
					{
						// Placed from between the two cables.
						node.Position = here - bend->Normal * (0.5f * (hanging.Settings.Radius + supporter.Settings.Radius));
						node.HangingSlips = node.Mu * node.HangingTheta <= 1.0e-6f;
						node.SupporterSlips = node.Mu * node.SupporterTheta <= 1.0e-6f;
					}
					RopeNodes.push_back(node);
					break;
				}
			}
		}

		// Each node is a run on both of its ropes, in the order of their cable points.
		for (size_t index = 0; index < RopeNodes.size(); ++index)
		{
			const Detail::PhysicsRopeNode& node = RopeNodes[index];
			for (const bool hangingSide : { true, false })
			{
				const auto found = Ropes.find((hangingSide ? node.Hanging : node.Supporter).GetValue());
				if (found == Ropes.end())
					continue;
				Detail::PhysicsRopeRecord& rope = found->second;
				Detail::PhysicsRopeRun run;
				run.Node = static_cast<int32_t>(index);
				run.Entry = hangingSide ? node.HangingPoint : node.SupporterPoint;
				run.Exit = run.Entry;
				run.Theta = hangingSide ? node.HangingTheta : node.SupporterTheta;
				run.Mu = node.Mu;
				run.Slips = hangingSide ? node.HangingSlips : node.SupporterSlips;
				run.Direction = hangingSide ? node.HangingDirection : node.SupporterDirection;
				run.Flow = hangingSide ? node.HangingFlow : node.SupporterFlow;
				run.SlowSteps = hangingSide ? node.HangingSlowSteps : node.SupporterSlowSteps;
				run.EntryFromEnd = rope.Cable.GetMaterialFromEnd(run.Entry);
				run.ExitFromEnd = run.EntryFromEnd;
				run.Continues = node.Continues;
				// Inside the folds only, after the runs before it along the cable.
				if (run.Entry <= rope.StartFold || (rope.EndFolded && run.Entry >= rope.EndFold))
					continue;
				const auto at = std::find_if(rope.Runs.begin(), rope.Runs.end(), [&run](const Detail::PhysicsRopeRun& other)
				{
					return other.Entry > run.Entry;
				});
				rope.Runs.insert(at, run);
			}
		}
	}

	// After the capstan's update, the node runs' stick and slip state back on their nodes (DetectRopeWraps rebuilds the runs).
	void PhysicsWorld::State::KeepRopeNodeStates(const Detail::PhysicsRopeRecord& record)
	{
		for (const Detail::PhysicsRopeRun& run : record.Runs)
		{
			if (run.Node < 0 || static_cast<size_t>(run.Node) >= RopeNodes.size())
				continue;
			Detail::PhysicsRopeNode& node = RopeNodes[static_cast<size_t>(run.Node)];
			if (node.Hanging == record.Handle)
			{
				node.HangingSlips = run.Slips;
				node.HangingDirection = run.Direction;
				node.HangingFlow = run.Flow;
				node.HangingSlowSteps = run.SlowSteps;
			}
			else if (node.Supporter == record.Handle)
			{
				node.SupporterSlips = run.Slips;
				node.SupporterDirection = run.Direction;
				node.SupporterFlow = run.Flow;
				node.SupporterSlowSteps = run.SlowSteps;
			}
		}
	}

	// Before Jolt's update: each rope wrap's node at the minimum of its two ropes' stretch energy (Detail::PlaceRopeNode), then
	// both load paths' node runs moved to it.
	void PhysicsWorld::State::PlaceRopeNodes()
	{
		for (size_t index = 0; index < RopeNodes.size(); ++index)
		{
			Detail::PhysicsRopeNode& node = RopeNodes[index];
			const auto supporter = Ropes.find(node.Supporter.GetValue());
			const auto hanging = Ropes.find(node.Hanging.GetValue());
			if (supporter == Ropes.end() || hanging == Ropes.end())
				continue;
			const glm::dvec3 anchor = supporter->second.Cable.GetAnchor();
			std::vector<Detail::RopeNodeSide> sides;
			std::vector<std::pair<Detail::PhysicsRopeRecord*, size_t>> placed;
			for (Detail::PhysicsRopeRecord* rope : { &hanging->second, &supporter->second })
			{
				if (rope->Constraint == nullptr)
					continue;
				const std::span<const Detail::RopePathRun> runs = rope->Constraint->GetRuns();
				size_t run = runs.size();
				for (size_t candidate = 0; candidate < rope->Runs.size() && candidate < runs.size(); ++candidate)
				{
					if (rope->Runs[candidate].Node == static_cast<int32_t>(index))
						run = candidate;
				}
				if (run == runs.size())
					continue;
				placed.emplace_back(rope, run);
				std::vector<glm::dvec3> nodes;
				rope->Constraint->GetNodes(nodes);
				const std::span<const float> materials = rope->Constraint->GetMaterials();
				std::vector<float> lengths;
				rope->Constraint->ComputeSegmentLengths(lengths);
				if (lengths.size() != materials.size())
					continue;
				// Segment `run` ends at the node and segment run + 1 starts at it (the arc of the run after it its own).
				const glm::dvec3 before = nodes[2 * run];
				const glm::dvec3 after = nodes[2 * run + 3];
				const double afterArc = run + 1 < runs.size() ? runs[run + 1].Arc : 0.0;
				size_t first = run;
				while (first > 0 && runs[first - 1].Slips)
					--first;
				size_t last = run + 1;
				while (last + 1 < materials.size() && runs[last].Slips)
					++last;
				// The span's stretch sum (L - l) at the load path row's stiffness EA / sum w l (each segment's weight the capstan
				// factors of the sliding runs before it in the span), as the row holds it.
				const auto addSegment = [&materials, &lengths, &runs](Detail::RopeNodeSide& side, size_t segment, double& weight, bool moves)
				{
					side.Material += materials[segment];
					side.Compliance += weight * materials[segment];
					if (!moves)
						side.Fixed += lengths[segment];
					if (segment < runs.size() && runs[segment].Slips)
						weight *= runs[segment].Capstan;
				};
				if (runs[run].Slips)
				{
					Detail::RopeNodeSide side;
					side.Stiffness = rope->Settings.Stiffness;
					side.Before = before;
					side.After = after;
					side.Fixed = afterArc;
					double weight = 1.0;
					for (size_t segment = first; segment <= last; ++segment)
						addSegment(side, segment, weight, segment == run || segment == run + 1);
					sides.push_back(side);
					continue;
				}
				// A sticking node splits the path: each side's span on its own.
				for (const bool front : { true, false })
				{
					Detail::RopeNodeSide side;
					side.Stiffness = rope->Settings.Stiffness;
					side.Before = front ? before : after;
					side.Single = true;
					side.Fixed = front ? 0.0 : afterArc;
					const size_t from = front ? first : run + 1;
					const size_t to = front ? run : last;
					const size_t adjacent = front ? run : run + 1;
					double weight = 1.0;
					for (size_t segment = from; segment <= to; ++segment)
						addSegment(side, segment, weight, segment == adjacent);
					sides.push_back(side);
				}
			}
			const glm::dvec3 position = Detail::PlaceRopeNode(anchor + glm::dvec3(node.Position), sides);
			node.Position = glm::vec3(position - anchor);
			for (const auto& [rope, run] : placed)
				rope->Constraint->SetRunPoint(run, position);
		}
	}

	// The load path for the next step from the wraps: the folded ends, the runs with their capstan factors, and each segment's
	// material. Its breaks (its start, each run's exit, its end) lie on the cable's material; while the layout holds (the same
	// folds, each run continuing one of the step before) each segment keeps its material, moved by how far its breaks moved
	// along the cable (a run's edge passing to the next point, a winch's change at the start); a new layout takes the cable's
	// material between its breaks.
	void PhysicsWorld::State::ApplyRopePath(Detail::PhysicsRopeRecord& record, float deltaTime)
	{
		if (record.Constraint == nullptr)
			return;
		const Detail::RopeCable& cable = record.Cable;
		const std::vector<glm::vec3>& points = cable.GetPoints();
		const glm::dvec3 anchor = cable.GetAnchor();
		const JPH::BodyLockInterfaceNoLock& locks = System->GetBodyLockInterfaceNoLock();

		JPH::Body* startBody = Utils::FindRopeBody(*System, record.Body);
		JPH::Body* endBody = record.ConnectedBody.IsInvalid() ? &JPH::Body::sFixedToWorld : Utils::FindRopeBody(*System, record.ConnectedBody);
		if (startBody == nullptr || endBody == nullptr)
			return;
		const bool startFolded = record.StartFold > 0;
		const bool endFolded = record.EndFolded && endBody != &JPH::Body::sFixedToWorld;
		// The cable's polyline from its start to each point: the cable a fold holds, as its path counts it.
		const std::vector<float> along = Utils::GetRopePolyline(points);
		const auto between = [&along](uint32_t from, uint32_t to)
		{
			const size_t last = along.size() - 1;
			return std::max(along[std::min<size_t>(to, last)] - along[std::min<size_t>(from, last)], 0.0f);
		};
		// A fold's point on its body (centre-of-mass space) and the cable it holds: kept while the fold leaves the cable at the
		// same material, as a run's are.
		const auto foldPoint = [&cable, &anchor, &points](const JPH::Body& body, uint32_t index, float arc, float& fromEnd, glm::vec3& local, float& kept)
		{
			const float at = cable.GetMaterialFromEnd(index);
			if (at != fromEnd)
			{
				fromEnd = at;
				local = Utils::ToRopeBodyPoint(body, anchor + glm::dvec3(points[index]));
				kept = arc;
			}
		};
		if (startFolded)
			foldPoint(*startBody, record.StartFold, between(0, record.StartFold), record.StartFoldFromEnd, record.StartFoldPoint, record.StartFoldArc);
		else
		{
			record.StartFoldFromEnd = -1.0f;
			record.StartFoldArc = 0.0f;
		}
		if (endFolded)
			foldPoint(*endBody, record.EndFold, between(record.EndFold, static_cast<uint32_t>(points.size() - 1)), record.EndFoldFromEnd, record.EndFoldPoint,
				record.EndFoldArc);
		else
		{
			record.EndFoldFromEnd = -1.0f;
			record.EndFoldArc = 0.0f;
		}
		const Detail::RopePathPoint start = startFolded
			? Detail::RopePathPoint{ .Body = startBody, .LocalPoint = Detail::ToJolt(record.StartFoldPoint), .Fold = record.StartFoldArc }
			: Utils::MakePathPoint(*startBody, record.Anchor);
		const Detail::RopePathPoint end = endFolded
			? Detail::RopePathPoint{ .Body = endBody, .LocalPoint = Detail::ToJolt(record.EndFoldPoint), .Fold = record.EndFoldArc }
			: Utils::MakePathPoint(*endBody, record.ConnectedAnchor);

		// A run whose body went (or whose node did) leaves the path.
		std::erase_if(record.Runs, [this, &locks](const Detail::PhysicsRopeRun& run)
		{
			if (run.Node >= 0)
				return static_cast<size_t>(run.Node) >= RopeNodes.size();
			return locks.TryGetBody(run.Body) == nullptr;
		});
		std::vector<Detail::RopePathRun> runs;
		runs.reserve(record.Runs.size());
		for (const Detail::PhysicsRopeRun& run : record.Runs)
		{
			const float capstan = run.Direction == 0 ? 1.0f
													 : DetMath::Exp(static_cast<float>(run.Direction) * std::min(run.Mu * run.Theta, Detail::MaxRopeCapstanExponent));
			if (run.Node >= 0)
			{
				// A rope wrap's node: a point of the fixed body where its supporter's anchor and its place put it.
				const Detail::PhysicsRopeNode& node = RopeNodes[static_cast<size_t>(run.Node)];
				const auto supporter = Ropes.find(node.Supporter.GetValue());
				const glm::dvec3 place = (supporter != Ropes.end() ? supporter->second.Cable.GetAnchor() : glm::dvec3(0.0)) + glm::dvec3(node.Position);
				const Detail::RopePathPoint point = Detail::MakeFixedRopePathPoint(place);
				runs.push_back(Detail::RopePathRun{ .Entry = point, .Exit = point, .Arc = 0.0f, .Slips = run.Slips, .Capstan = capstan });
				continue;
			}
			JPH::Body* body = locks.TryGetBody(run.Body);
			runs.push_back(Detail::RopePathRun{ .Entry = Detail::RopePathPoint{ .Body = body, .LocalPoint = Detail::ToJolt(run.LocalEntry) },
				.Exit = Detail::RopePathPoint{ .Body = body, .LocalPoint = Detail::ToJolt(run.LocalExit) },
				.Arc = run.Arc,
				.Slips = run.Slips,
				.Capstan = capstan });
		}

		// The breaks along the material, from the cable's end: its start, each run's exit, its end (a fold's cable is its
		// segment's, as the path holds it, so folding moves no break).
		std::vector<float> breaks;
		breaks.reserve(record.Runs.size() + 2);
		breaks.push_back(cable.GetMaterialFromEnd(0));
		for (const Detail::PhysicsRopeRun& run : record.Runs)
			breaks.push_back(run.ExitFromEnd);
		breaks.push_back(0.0f);
		const bool sameLayout = record.Materials.size() == runs.size() + 1 && record.BreakFromEnd.size() == breaks.size()
			&& record.PathStartFolded == startFolded && record.PathEndFolded == endFolded
			&& std::all_of(record.Runs.begin(), record.Runs.end(), [](const Detail::PhysicsRopeRun& run)
		{
			return run.Continues;
		});
		const std::span<const Detail::RopePathRun> solved = record.Constraint->GetRuns();
		// The old path's segments where its bodies are now, against which the new one keeps its strains (below).
		std::vector<float> before;
		record.Constraint->ComputeSegmentLengths(before);
		// A sliding span keeps its length while its runs' ends move along the cable (the W70.2 review's finding 2): the bent point
		// at an edge or corner changes as the cable slides past it and the cable's kinks travel along it, so each step's points
		// would move the path by the cable's corner cutting (2.6 cm on the wound post) though no body moved. Each segment's change
		// (the old and new points on the bodies where they are now) goes into the arc of a sliding run beside it, the run after
		// it or else the one before, so the span's row reads only the bodies' motion and a run that sticks again keeps its sides.
		if (sameLayout && solved.size() == runs.size())
		{
			std::vector<float> after;
			Detail::RopeConstraint::ComputeSegmentLengths(record.Constraint->GetStart(), record.Constraint->GetEnd(), runs, after);
			for (size_t segment = 0; segment < after.size() && segment < before.size(); ++segment)
			{
				size_t beside = runs.size();
				if (segment < runs.size() && runs[segment].Slips && record.Runs[segment].Node < 0)
					beside = segment;
				else if (segment > 0 && runs[segment - 1].Slips && record.Runs[segment - 1].Node < 0)
					beside = segment - 1;
				if (beside == runs.size())
					continue;
				const float change = before[segment] - after[segment];
				runs[beside].Arc += change;
				record.Runs[beside].Arc += change;
			}
		}
		else if (!sameLayout)
		{
			// A new layout takes each run's arc as the material between its ends.
			for (size_t index = 0; index < runs.size(); ++index)
			{
				if (record.Runs[index].Node >= 0)
					continue;
				record.Runs[index].Arc = record.Runs[index].EntryFromEnd - record.Runs[index].ExitFromEnd;
				runs[index].Arc = record.Runs[index].Arc;
			}
		}

		// A run's arc is never shorter than the straight line between its entry and exit (a sliding run's arc collects every
		// step's corner cutting; a run that unwinds would otherwise leave the path shorter than its chord, and a dropped run's
		// straight path longer than the path it replaces).
		for (size_t index = 0; index < runs.size(); ++index)
		{
			if (record.Runs[index].Node >= 0)
				continue;
			runs[index].Arc = std::max(runs[index].Arc, Detail::RopeConstraint::ComputeRunChord(runs[index]));
			record.Runs[index].Arc = runs[index].Arc;
		}

		// With the same layout each break's move along the cable moves material between its segments, except at a run that slid
		// through the step: its span's material is the capstan's (UpdateRopeCapstan shared it by the flow the step solved), and the
		// cable's own slide over the body is that same flow, so moving it again would count it twice.
		std::vector<float> shifts(breaks.size(), 0.0f);
		if (sameLayout)
		{
			const bool sameRuns = solved.size() == runs.size();
			for (size_t index = 0; index < breaks.size(); ++index)
			{
				const bool slid = sameRuns && index > 0 && index <= solved.size() && solved[index - 1].Slips;
				shifts[index] = slid ? 0.0f : breaks[index] - record.BreakFromEnd[index];
			}
		}
		std::vector<float> materials(runs.size() + 1, 0.0f);
		for (size_t segment = 0; segment < materials.size(); ++segment)
		{
			const float material = sameLayout ? record.Materials[segment] + shifts[segment] - shifts[segment + 1] : breaks[segment] - breaks[segment + 1];
			materials[segment] = std::max(material, 1.0e-4f);
		}

		// A layout change never steps a span's stretch (a run growing, shrinking, splitting or merging, a fold, a node): each new
		// segment keeps the strain the old path holds over the same cable material, its material its length now over 1 plus
		// that strain. The rules above follow the cable's material, but the path's straight segments and arcs model the cable
		// only to its corner cutting and chords (centimetres where a run's end hops points), which a stiff span reads as a step
		// (1.03 m on a 5.4 m span read 115 kN; 1.85 cm on one, 4 kN): that difference now stays with the path's material. The
		// same layout keeps each segment's own; a new one takes the old segments' strains over its material between its breaks.
		// On the same layout a slack segment keeps its slack, its material moving with its path: a break hopping along the cable
		// never makes it taut (in a loosely wound cable's take-up a sticking run's exit hopped 0.35 m of material in one step, and
		// its slack side read taut by most of it). On a new layout a slack segment keeps the material above unless that would
		// make it taut. Not after a run's body went (its segments merged before the call): the cable lost its support there,
		// and its path its length. Nor from a path no layout made (the rope's creation, an end attached, a rebuild or a cable
		// formed again: ClearRopePath and AddRopeConstraint's straight path of the whole Length, through whatever the cable lies
		// over): the cable as it lies is the only measure of its material then.
		const std::vector<float>& oldMaterials = record.Materials;
		const std::vector<float>& oldBreaks = record.BreakFromEnd;
		if (!oldMaterials.empty() && oldMaterials.size() == before.size() && oldBreaks.size() == before.size() + 1 && (!sameLayout || materials.size() == before.size()))
		{
			std::vector<float> after;
			Detail::RopeConstraint::ComputeSegmentLengths(start, end, runs, after);
			std::vector<double> strains(before.size(), 0.0);
			for (size_t segment = 0; segment < before.size(); ++segment)
				strains[segment] = static_cast<double>(before[segment]) / std::max(static_cast<double>(oldMaterials[segment]), 1.0e-4) - 1.0;
			// The old segments' strain over the cable's material from `high` to `low` (from the cable's end), each weighted by its
			// overlap; one of no overlap takes the old segment nearest its middle.
			const auto strainOver = [&strains, &oldBreaks](double high, double low)
			{
				double weight = 0.0;
				double sum = 0.0;
				size_t nearest = 0;
				double nearestDistance = std::numeric_limits<double>::max();
				const double middle = 0.5 * (high + low);
				for (size_t segment = 0; segment < strains.size(); ++segment)
				{
					const double oldHigh = oldBreaks[segment];
					const double oldLow = oldBreaks[segment + 1];
					const double overlap = std::min(high, oldHigh) - std::max(low, oldLow);
					if (overlap > 0.0)
					{
						weight += overlap;
						sum += overlap * strains[segment];
					}
					const double distance = middle > oldHigh ? middle - oldHigh : (middle < oldLow ? oldLow - middle : 0.0);
					if (distance < nearestDistance)
					{
						nearestDistance = distance;
						nearest = segment;
					}
				}
				return weight > 0.0 ? sum / weight : strains[nearest];
			};
			for (size_t segment = 0; segment < materials.size() && segment < after.size(); ++segment)
			{
				const double strain = sameLayout ? strains[segment] : strainOver(breaks[segment], breaks[segment + 1]);
				if (strain > 0.0)
					materials[segment] = std::max(static_cast<float>(static_cast<double>(after[segment]) / (1.0 + strain)), 1.0e-4f);
				else if (sameLayout)
					materials[segment] = std::max(after[segment] + (oldMaterials[segment] - before[segment]), 1.0e-4f);
				else
					materials[segment] = std::max(materials[segment], after[segment]);
			}
		}

		// What the carry left in the path's material returns to its cable's (decision 3C as amended: a Length the winch, its stops
		// and PhysicsRopeState::MaterialExcess read must not drift by the model's centimetres per change), span by span (the
		// segments joined by sliding runs) through each span's first segment, over RopeSettleTime, capped so the step it adds to
		// that segment's tension stays a hundredth of the larger of it and the cable's weight, and at RopeSettleStep (the cable
		// going back to its true length; in a stiff taut cable that is micrometres a step, so the excess waits for a slack or
		// sliding phase). Only while Jolt solves the load path (its constraint is active) and the cable moves along the span: its
		// runs slide, or it is a lone segment no sticking run bounds, or the winch moves the first. A sticking run holds its
		// sides' material, and a capstan hold never creeps; a span the cable slides through returns its excess whatever another
		// span's run holds (a cable tied off round a post while its free span wraps and unwraps another). The carry never leaves
		// more than RopeExcessCap of Length: the backstop. Material over the cap comes off the slack segments first, in order, each
		// down to its length, which changes no tension; only what no slack takes comes off the first segment, stepping its
		// stretch (a short coarse cable swung over an edge, a frictional or loosely wound one). Taken off the first segment
		// whole, a layout event's excess made a segment taut where the cable was not stretched: a cable landing on a floor beside
		// a Dynamic load, its runs' slack side gaining the material its run's entry hopped, threw the load 0.4 m up at 2 kN (ADR
		// 0094's W70.4 pinch record). Material under the cap goes to the first segment, which lowers no segment's slack.
		const auto spanExcess = [&materials, &breaks](size_t first, size_t last)
		{
			double sum = -(static_cast<double>(breaks[first]) - static_cast<double>(breaks[last + 1]));
			for (size_t segment = first; segment <= last; ++segment)
				sum += materials[segment];
			return sum;
		};
		std::vector<float> lengths;
		Detail::RopeConstraint::ComputeSegmentLengths(start, end, runs, lengths);
		const double cap = static_cast<double>(Detail::RopeExcessCap) * static_cast<double>(record.Settings.Length);
		const double total = materials.empty() ? 0.0 : spanExcess(0, materials.size() - 1);
		if (std::abs(total) > cap && !materials.empty())
		{
			double over = total - std::copysign(cap, total);
			for (size_t segment = 0; over > 0.0 && segment < materials.size() && segment < lengths.size(); ++segment)
			{
				const double slack = std::max(static_cast<double>(materials[segment]) - static_cast<double>(lengths[segment]), 0.0);
				const double taken = std::min(slack, over);
				materials[segment] = std::max(static_cast<float>(static_cast<double>(materials[segment]) - taken), 1.0e-4f);
				over -= taken;
			}
			if (over != 0.0)
				materials.front() = std::max(static_cast<float>(static_cast<double>(materials.front()) - over), 1.0e-4f);
		}
		if (deltaTime > 0.0f && !materials.empty())
		{
			const double stiffness = record.Settings.Stiffness;
			const double weight = static_cast<double>(record.Settings.MassPerMetre) * static_cast<double>(record.Settings.Length)
				* static_cast<double>(glm::length(Detail::ToGlm(System->GetGravity())));
			// Unless a Dynamic body of the load path sleeps (its constraint inactive while one of them is Dynamic): a sleeping load's
			// path would read the returned material as a growing spring pull each step, and meet it as one stretch step when it
			// woke (the W70.3 physics review's finding 2). A path of Kinematic and Static bodies alone (a crane to an anchor, a line
			// between posts), which Jolt never solves, is a moving cable all the same and returns its excess: gated by Jolt's
			// solve, it kept every layout event's excess in its spring readings for good (the W70.4 physics review's finding 4).
			const bool solving = record.Constraint->IsActive() || !record.Constraint->HasDynamicBody();
			size_t first = 0;
			while (first < materials.size())
			{
				size_t last = first;
				while (last < runs.size() && runs[last].Slips)
					++last;
				const bool bounded = first > 0 || last < runs.size();
				const double spanDelta = spanExcess(first, last);
				if (solving && (last > first || !bounded || (first == 0 && record.WinchSpeed != 0.0f)) && spanDelta != 0.0 && first < lengths.size())
				{
					const double material = materials[first];
					const double length = lengths[first];
					const double tension = stiffness * std::max(length - material, 0.0) / material;
					double step = spanDelta * std::min(1.0, static_cast<double>(deltaTime) / static_cast<double>(Detail::RopeSettleTime));
					// Material the segment loses while it stays slack changes no tension.
					const double room = step > 0.0 ? std::max(material - length, 0.0) : 0.0;
					const double limit = std::min(static_cast<double>(Detail::RopeSettleStep),
						room + static_cast<double>(Detail::RopeSettleTension) * std::max(tension, weight) * material / stiffness);
					step = std::clamp(step, -limit, limit);
					materials[first] = std::max(static_cast<float>(material - step), 1.0e-4f);
				}
				first = last + 1;
			}
		}
		const double excess = materials.empty() ? 0.0 : spanExcess(0, materials.size() - 1);
		record.MaterialExcess = static_cast<float>(excess);
		record.Materials = materials;
		record.BreakFromEnd = std::move(breaks);
		record.PathStartFolded = startFolded;
		record.PathEndFolded = endFolded;
		record.Constraint->SetPath(start, end, runs, materials);
	}

	void PhysicsWorld::State::ClearRopePath(Detail::PhysicsRopeRecord& record)
	{
		Utils::ResetRopeLayout(record);
		if (record.Constraint == nullptr)
			return;
		JPH::Body* start = Utils::FindRopeBody(*System, record.Body);
		JPH::Body* end = record.ConnectedBody.IsInvalid() ? &JPH::Body::sFixedToWorld : Utils::FindRopeBody(*System, record.ConnectedBody);
		if (start == nullptr || end == nullptr)
			return;
		const float material = record.Settings.Length;
		record.Constraint->SetPath(Utils::MakePathPoint(*start, record.Anchor), Utils::MakePathPoint(*end, record.ConnectedAnchor), {},
			std::span<const float>(&material, 1));
	}

	// A new Length (the winch's, a setting's): the change is the start's segment's (its fold's, when folded: the cable its path
	// holds there), and the cable's material follows.
	void PhysicsWorld::State::ChangeRopeLength(Detail::PhysicsRopeRecord& record, const PhysicsRopeSettings& settings, float delta)
	{
		if (delta != 0.0f)
		{
			if (record.Constraint != nullptr)
				record.Constraint->AddLength(delta);
			if (!record.Materials.empty())
				record.Materials.front() = std::max(record.Materials.front() + delta, 1.0e-4f);
			if (!record.BreakFromEnd.empty())
				record.BreakFromEnd.front() += delta;
		}
		record.Cable.UpdateMaterial(settings);
	}

	Result<RopeHandle> PhysicsWorld::CreateRope(const PhysicsRopeDescription& description)
	{
		State& state = *m_State;
		ENGINE_CORE_ASSERT(Detail::IsPhysicsMainThread(), "PhysicsWorld::CreateRope called off the main thread");
		JPH::Body* start = Utils::FindRopeBody(*state.System, description.Body);
		if (start == nullptr)
			return MakeError(ErrorCode::InvalidArgument, "the rope's body 0x{:08x} names no live body of this world", description.Body.GetValue());
		ENGINE_TRY(Utils::CheckRopePoint(description.Anchor, "anchor"));
		JPH::Body* connected = nullptr;
		ENGINE_TRY(Utils::CheckRopeEnd(*state.System, description.End, start, connected));
		ENGINE_TRY(Utils::CheckRopeSettings(description.Settings, state.Specification.Layers.GetLayerCount()));
		if (description.Points.size() == 1 || description.Points.size() > MaxRopePoints)
			return MakeError(ErrorCode::InvalidArgument, "a rope's points number 2 to {} (got {})", MaxRopePoints, description.Points.size());
		for (const glm::dvec3& point : description.Points)
		{
			const bool finite = std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z);
			const double limit = static_cast<double>(MaxPhysicsCoordinate);
			if (!finite || std::abs(point.x) > limit || std::abs(point.y) > limit || std::abs(point.z) > limit)
				return MakeError(ErrorCode::InvalidArgument, "a rope's point ({}, {}, {}) is not finite or beyond {} m", point.x, point.y, point.z, MaxPhysicsCoordinate);
		}

		Detail::PhysicsRopeRecord record;
		record.Body = start->GetID();
		record.Anchor = description.Anchor;
		record.Attached = description.End.Attached;
		record.ConnectedBody = connected != nullptr && connected != &JPH::Body::sFixedToWorld ? connected->GetID() : JPH::BodyID();
		record.ConnectedAnchor = description.End.ConnectedAnchor;
		record.Settings = description.Settings;
		record.Priority = description.Priority;

		glm::dvec3 startPoint(0.0);
		glm::dvec3 endPoint(0.0);
		const bool attached = state.GetRopeEnds(record, startPoint, endPoint);
		if (attached)
			State::ApplyRopeAttachRule(startPoint, endPoint, record.Settings);
		record.Cable.Form(startPoint, attached ? &endPoint : nullptr, record.Settings, Detail::ToGlm(state.System->GetGravity()), description.Points);
		state.ClearRopeFormation(record);
		state.AddRopeConstraint(record);
		Utils::WakeRopeBody(*state.System, record.Body);
		// A cable laid over bodies wraps them from its first step: its wraps found where it lies now.
		record.StartFrom = startPoint;
		record.EndFrom = attached ? endPoint : record.Cable.GetWorldPoint(record.Cable.GetPoints().size() - 1);
		if (record.Constraint != nullptr)
		{
			state.GatherRopeContacts(record, 0.0f, startPoint, &endPoint);
			record.Cable.MeasureContacts(record.Contacts, 0.0f);
			state.DetectRopeWraps(record);
			state.ApplyRopePath(record, 0.0f);
		}

		const RopeHandle handle(state.NextRope++);
		record.Handle = handle;
		state.Ropes.emplace(handle.GetValue(), std::move(record));
		return handle;
	}

	void PhysicsWorld::DestroyRope(RopeHandle rope)
	{
		State& state = *m_State;
		const auto found = state.Ropes.find(rope.GetValue());
		if (found == state.Ropes.end())
			return;
		state.RemoveRopeConstraint(found->second);
		state.Ropes.erase(found);
	}

	bool PhysicsWorld::IsRopeValid(RopeHandle rope) const
	{
		return m_State->Ropes.contains(rope.GetValue());
	}

	Status PhysicsWorld::SetRopeSettings(RopeHandle rope, const PhysicsRopeSettings& settings)
	{
		State& state = *m_State;
		const auto found = state.Ropes.find(rope.GetValue());
		if (found == state.Ropes.end())
			return MakeError(ErrorCode::InvalidArgument, "rope {} names no live rope of this world", rope.GetValue());
		ENGINE_TRY(Utils::CheckRopeSettings(settings, state.Specification.Layers.GetLayerCount()));
		Detail::PhysicsRopeRecord& record = found->second;
		const PhysicsRopeSettings previous = record.Settings;
		record.Settings = settings;
		const bool rebuild = previous.CollideConnected != settings.CollideConnected || previous.VelocitySteps != settings.VelocitySteps
			|| previous.PositionSteps != settings.PositionSteps;
		const bool material = previous.Length != settings.Length || previous.SegmentLength != settings.SegmentLength;
		if (rebuild && record.Constraint != nullptr)
		{
			// Made again at the new Length, straight until its next wraps.
			state.RemoveRopeConstraint(record);
			state.AddRopeConstraint(record);
			if (material)
				record.Cable.UpdateMaterial(settings);
		}
		else
		{
			if (record.Constraint != nullptr)
				record.Constraint->SetMaterial(settings.Stiffness, settings.Damping);
			if (material)
				state.ChangeRopeLength(record, settings, settings.Length - previous.Length);
		}
		state.WakeRope(record);
		return {};
	}

	Status PhysicsWorld::SetRopeEnd(RopeHandle rope, const PhysicsRopeEndDescription& end)
	{
		State& state = *m_State;
		const auto found = state.Ropes.find(rope.GetValue());
		if (found == state.Ropes.end())
			return MakeError(ErrorCode::InvalidArgument, "rope {} names no live rope of this world", rope.GetValue());
		Detail::PhysicsRopeRecord& record = found->second;
		const JPH::Body* start = Utils::FindRopeBody(*state.System, record.Body);
		JPH::Body* connected = nullptr;
		ENGINE_TRY(Utils::CheckRopeEnd(*state.System, end, start, connected));

		state.RemoveRopeConstraint(record);
		const glm::dvec3 cableEnd = record.Cable.GetWorldPoint(record.Cable.GetPoints().size() - 1);
		// An end let go of keeps the body it held (until its point leaves it); one attached, or still free, keeps nothing new.
		if (record.Attached && !end.Attached)
			record.ReleasedFrom = record.ConnectedBody;
		else if (end.Attached)
			record.ReleasedFrom = JPH::BodyID();
		record.Attached = end.Attached;
		record.ConnectedBody = connected != nullptr && connected != &JPH::Body::sFixedToWorld ? connected->GetID() : JPH::BodyID();
		record.ConnectedAnchor = end.ConnectedAnchor;
		if (record.Attached)
		{
			glm::dvec3 startPoint(0.0);
			glm::dvec3 endPoint(0.0);
			// A body made again where the end already was keeps the cable, its length and its strain; an end attached elsewhere
			// forms it again under the attach rule.
			if (state.GetRopeEnds(record, startPoint, endPoint) && !State::IsRopePointNear(cableEnd, endPoint, record.Cable.GetSpacing()))
			{
				State::ApplyRopeAttachRule(startPoint, endPoint, record.Settings);
				record.Cable.UpdateMaterial(record.Settings);
				state.FormRopeCable(record);
			}
			state.AddRopeConstraint(record);
		}
		state.WakeRope(record);
		return {};
	}

	Status PhysicsWorld::SetRopeStart(RopeHandle rope, BodyHandle body, const glm::vec3& anchor)
	{
		State& state = *m_State;
		const auto found = state.Ropes.find(rope.GetValue());
		if (found == state.Ropes.end())
			return MakeError(ErrorCode::InvalidArgument, "rope {} names no live rope of this world", rope.GetValue());
		Detail::PhysicsRopeRecord& record = found->second;
		JPH::Body* start = Utils::FindRopeBody(*state.System, body);
		if (start == nullptr)
			return MakeError(ErrorCode::InvalidArgument, "the rope's body 0x{:08x} names no live body of this world", body.GetValue());
		if (record.Attached && start->GetID() == record.ConnectedBody)
			return MakeError(ErrorCode::InvalidArgument, "a rope joins two bodies, and both of its ends are 0x{:08x}", body.GetValue());
		ENGINE_TRY(Utils::CheckRopePoint(anchor, "anchor"));

		state.RemoveRopeConstraint(record);
		const glm::dvec3 cableStart = record.Cable.GetWorldPoint(0);
		record.Body = start->GetID();
		record.Anchor = anchor;
		// A body made again where the start already was keeps the cable; a start elsewhere forms it again under the attach rule.
		if (!State::IsRopePointNear(cableStart, Utils::GetRopeAttachment(*start, anchor), record.Cable.GetSpacing()))
		{
			glm::dvec3 startPoint(0.0);
			glm::dvec3 endPoint(0.0);
			if (state.GetRopeEnds(record, startPoint, endPoint))
			{
				State::ApplyRopeAttachRule(startPoint, endPoint, record.Settings);
				record.Cable.UpdateMaterial(record.Settings);
			}
			state.FormRopeCable(record);
		}
		state.AddRopeConstraint(record);
		state.WakeRope(record);
		return {};
	}

	void PhysicsWorld::SetRopePriority(RopeHandle rope, uint32_t priority)
	{
		const auto found = m_State->Ropes.find(rope.GetValue());
		if (found == m_State->Ropes.end())
			return;
		found->second.Priority = priority;
		if (found->second.Constraint != nullptr)
			found->second.Constraint->SetConstraintPriority(priority);
	}

	Status PhysicsWorld::SetRopeAir(RopeHandle rope, std::span<const glm::vec3> air)
	{
		const auto found = m_State->Ropes.find(rope.GetValue());
		if (found == m_State->Ropes.end())
			return MakeError(ErrorCode::InvalidArgument, "rope {} names no live rope of this world", rope.GetValue());
		Detail::PhysicsRopeRecord& record = found->second;
		if (air.size() != record.Cable.GetPoints().size())
			return MakeError(ErrorCode::InvalidArgument, "a rope of {} points takes {} air velocities (got {})", record.Cable.GetPoints().size(),
				record.Cable.GetPoints().size(), air.size());
		for (const glm::vec3& velocity : air)
		{
			if (!Detail::IsFinite(velocity) || !IsWithinPhysicsRange(velocity))
				return MakeError(ErrorCode::InvalidArgument, "an air velocity ({}, {}, {}) is not finite or beyond {} m/s", velocity.x, velocity.y, velocity.z,
					MaxPhysicsCoordinate);
		}
		if (!std::equal(air.begin(), air.end(), record.Cable.GetAir().begin(), record.Cable.GetAir().end()))
		{
			record.Cable.SetAir(air);
			record.AirChanged = true;
		}
		return {};
	}

	Result<float> PhysicsWorld::StepRopeWinch(RopeHandle rope, float deltaTime)
	{
		State& state = *m_State;
		const auto found = state.Ropes.find(rope.GetValue());
		if (found == state.Ropes.end())
			return MakeError(ErrorCode::InvalidArgument, "rope {} names no live rope of this world", rope.GetValue());
		if (!Detail::IsFinite(deltaTime) || deltaTime <= 0.0f)
			return MakeError(ErrorCode::InvalidArgument, "a winch step needs a finite, positive duration (got {} s)", deltaTime);
		Detail::PhysicsRopeRecord& record = found->second;
		PhysicsRopeSettings& settings = record.Settings;

		// The target: WinchSpeed, or no faster than standing while reeling in against a start's tension above WinchMaxForce
		// (a stall).
		float target = settings.WinchSpeed;
		if (settings.WinchMaxForce > 0.0f && record.Tension > settings.WinchMaxForce)
			target = std::max(target, 0.0f);
		const float ramp = settings.WinchAcceleration * deltaTime;
		record.WinchSpeed = std::clamp(target, record.WinchSpeed - ramp, record.WinchSpeed + ramp);
		if (record.WinchSpeed == 0.0f)
			return settings.Length;

		float length = settings.Length + record.WinchSpeed * deltaTime;
		if (length <= settings.MinLength)
		{
			length = settings.MinLength;
			record.WinchSpeed = std::max(record.WinchSpeed, 0.0f);
		}
		if (length >= settings.MaxLength)
		{
			length = settings.MaxLength;
			record.WinchSpeed = std::min(record.WinchSpeed, 0.0f);
		}
		if (length != settings.Length)
		{
			const float delta = length - settings.Length;
			settings.Length = length;
			state.ChangeRopeLength(record, settings, delta);
			state.WakeRope(record);
		}
		return settings.Length;
	}

	PhysicsRopeState PhysicsWorld::GetRopeState(RopeHandle rope) const
	{
		const State& state = *m_State;
		const auto found = state.Ropes.find(rope.GetValue());
		if (found == state.Ropes.end())
			return {};
		const Detail::PhysicsRopeRecord& record = found->second;
		const Detail::RopeCable& cable = record.Cable;
		PhysicsRopeState reading;
		reading.Tension = record.Tension;
		reading.MaxTension = record.MaxTension;
		reading.PathLength = record.PathLength;
		reading.MaterialExcess = record.Constraint != nullptr ? record.MaterialExcess : 0.0f;
		reading.Length = record.Settings.Length;
		reading.WinchSpeed = record.WinchSpeed;
		reading.Attached = record.Attached;
		reading.Broke = record.Broke;
		reading.BreakTension = record.Broke ? record.BreakTension : 0.0f;
		reading.Sleeping = record.Sleeping;
		reading.Wraps = record.Constraint != nullptr ? static_cast<uint32_t>(record.Runs.size()) + (record.StartFold > 0 ? 1u : 0u) + (record.EndFolded ? 1u : 0u) : 0u;

		const float inverseDelta = record.StepDelta > 0.0f ? 1.0f / record.StepDelta : 0.0f;
		const auto readEnd = [&state, &cable](const JPH::BodyID& id, const glm::vec3& anchor, bool isStart, PhysicsRopeEndState& end)
		{
			const JPH::Body* body = Utils::FindRopeBody(*state.System, id);
			if (body != nullptr)
			{
				end.Position = glm::vec3(Utils::GetRopeAttachment(*body, anchor));
				end.Velocity = body->IsStatic() ? glm::vec3(0.0f) : Detail::ToGlm(body->GetPointVelocityCOM(Utils::GetRopeArm(*body, anchor)));
				return;
			}
			const size_t index = isStart ? 0 : cable.GetPoints().size() - 1;
			end.Position = glm::vec3(cable.GetWorldPoint(index));
			end.Velocity = cable.GetVelocities()[index];
		};
		readEnd(record.Body, record.Anchor, true, reading.Start);
		if (record.Attached && record.ConnectedBody.IsInvalid())
			reading.End.Position = record.ConnectedAnchor;
		else
			readEnd(record.Attached ? record.ConnectedBody : JPH::BodyID(), record.ConnectedAnchor, false, reading.End);
		// The load path's pull on each end: its first segment's tension at the start, its last's at the end (they part across a
		// wrap with friction).
		const float startPull = record.Constraint != nullptr ? record.PathTension : 0.0f;
		const float endPull = record.Constraint != nullptr ? record.EndTension : 0.0f;
		reading.Start.Force = startPull * record.StartDirection + record.StartImpulse * inverseDelta;
		reading.End.Force = endPull * record.EndDirection + record.EndImpulse * inverseDelta;
		// Where the cable touches bodies and ropes, by distance along it from the start, each marked when the load path wraps
		// there (a run, a node or a fold).
		const glm::dvec3 anchor = cable.GetAnchor();
		const std::vector<glm::vec3>& points = cable.GetPoints();
		const auto distanceAt = [&cable, &points](uint32_t link, float along)
		{
			return cable.ComputeLengthTo(link) + along * glm::length(points[link + 1] - points[link]);
		};
		const auto wraps = [&record](uint32_t link)
		{
			if (record.Constraint == nullptr)
				return false;
			if (link < record.StartFold || (record.EndFolded && link + 1 > record.EndFold))
				return true;
			return std::any_of(record.Runs.begin(), record.Runs.end(), [link](const Detail::PhysicsRopeRun& run)
			{
				return link + 1 >= run.Entry && link <= run.Exit;
			});
		};
		// Each point's own contacts and the links' at an edge between two points, pressed in the step or lying within half a
		// radius of the surface after it.
		for (size_t index = 0; index < record.Contacts.size(); ++index)
		{
			const Detail::RopeBodyContact& contact = record.Contacts[index];
			if (contact.Link + 1 >= points.size() || (!contact.AtPoint && (contact.Along <= 0.0f || contact.Along >= 1.0f)))
				continue;
			if (!contact.Touching && contact.Gap > RopeWrapEnterGap * record.Settings.Radius)
				continue;
			reading.Contacts.push_back(PhysicsRopeContact{ .Body = Detail::ToBodyHandle(record.ContactBodies[contact.Target]),
				.Collider = record.ContactColliders[index],
				.Point = glm::vec3(anchor + glm::dvec3(contact.Point + contact.SurfaceVelocity * record.StepDelta)),
				.Normal = contact.Normal,
				.Distance = distanceAt(contact.Link, contact.Along),
				.Wrap = wraps(contact.Link) });
		}
		// Where it touches other ropes: a rope wrap's at its node (where both load paths bend), any other at the cable's point.
		for (const Detail::PhysicsRopeTouch& touch : record.RopeTouches)
		{
			if (touch.Link + 1 >= points.size())
				continue;
			glm::dvec3 point = anchor + glm::dvec3(points[touch.Link] + (points[touch.Link + 1] - points[touch.Link]) * touch.Along);
			for (const Detail::PhysicsRopeRun& run : record.Runs)
			{
				if (run.Node < 0 || static_cast<size_t>(run.Node) >= state.RopeNodes.size() || touch.Link + 1 < run.Entry || touch.Link > run.Exit)
					continue;
				const Detail::PhysicsRopeNode& node = state.RopeNodes[static_cast<size_t>(run.Node)];
				if (node.Hanging != touch.Other && node.Supporter != touch.Other)
					continue;
				const auto supporter = state.Ropes.find(node.Supporter.GetValue());
				if (supporter != state.Ropes.end())
					point = supporter->second.Cable.GetAnchor() + glm::dvec3(node.Position);
			}
			reading.Contacts.push_back(PhysicsRopeContact{ .Rope = touch.Other,
				.Point = glm::vec3(point),
				.Normal = touch.Normal,
				.Distance = distanceAt(touch.Link, touch.Along),
				.Wrap = wraps(touch.Link) });
		}
		std::stable_sort(reading.Contacts.begin(), reading.Contacts.end(), [](const PhysicsRopeContact& a, const PhysicsRopeContact& b)
		{
			return a.Distance < b.Distance;
		});
		return reading;
	}

	std::vector<glm::vec3> PhysicsWorld::GetRopePoints(RopeHandle rope) const
	{
		const auto found = m_State->Ropes.find(rope.GetValue());
		return found == m_State->Ropes.end() ? std::vector<glm::vec3>() : found->second.Cable.GetPoints();
	}

	std::vector<glm::vec3> PhysicsWorld::GetRopePreviousPoints(RopeHandle rope) const
	{
		const auto found = m_State->Ropes.find(rope.GetValue());
		return found == m_State->Ropes.end() ? std::vector<glm::vec3>() : found->second.Cable.GetPreviousPoints();
	}

	glm::dvec3 PhysicsWorld::GetRopeCableAnchor(RopeHandle rope) const
	{
		const auto found = m_State->Ropes.find(rope.GetValue());
		return found == m_State->Ropes.end() ? glm::dvec3(0.0) : found->second.Cable.GetAnchor();
	}

	void PhysicsWorld::AppendRopeState(RopeHandle rope, std::vector<std::byte>& bytes) const
	{
		const auto found = m_State->Ropes.find(rope.GetValue());
		if (found == m_State->Ropes.end())
			return;
		const Detail::PhysicsRopeRecord& record = found->second;
		Detail::AppendRopeHashValue(bytes, std::bit_cast<uint32_t>(record.WinchSpeed));
		Detail::AppendRopeHashValue(bytes, static_cast<uint8_t>(record.Attached ? 1 : 0));
		// The body a free end was let go from while it still holds the end inside it (its owner's UUID, 0 without one).
		const JPH::Body* releasedFrom = record.ReleasedFrom.IsInvalid() ? nullptr : Utils::FindRopeBody(*m_State->System, record.ReleasedFrom);
		Detail::AppendRopeHashValue(bytes, releasedFrom != nullptr ? releasedFrom->GetUserData() : uint64_t{ 0 });
		Detail::AppendRopeHashValue(bytes, static_cast<uint8_t>(record.Sleeping ? 1 : 0));
		Detail::AppendRopeHashValue(bytes, record.StillTicks);
		Detail::AppendRopeHashValue(bytes, static_cast<uint32_t>(record.StillFrom.size()));
		for (const glm::vec3& point : record.StillFrom)
		{
			Detail::AppendRopeHashValue(bytes, std::bit_cast<uint32_t>(point.x));
			Detail::AppendRopeHashValue(bytes, std::bit_cast<uint32_t>(point.y));
			Detail::AppendRopeHashValue(bytes, std::bit_cast<uint32_t>(point.z));
		}
		// The load path's wraps: its folds, each run's body (its owner's UUID) or node, points, local points, arc, bend,
		// friction and capstan state, each segment's material.
		Detail::AppendRopeHashValue(bytes, record.StartFold);
		Detail::AppendRopeHashValue(bytes, record.EndFold);
		Detail::AppendRopeHashValue(bytes, static_cast<uint8_t>(record.EndFolded ? 1 : 0));
		Detail::AppendRopeHashValue(bytes, static_cast<uint32_t>(record.Runs.size()));
		for (const Detail::PhysicsRopeRun& run : record.Runs)
		{
			Detail::AppendRopeHashValue(bytes, run.Owner);
			for (const uint32_t bits : run.Centre)
				Detail::AppendRopeHashValue(bytes, bits);
			Detail::AppendRopeHashValue(bytes, std::bit_cast<uint32_t>(run.Node));
			Detail::AppendRopeHashValue(bytes, run.Entry);
			Detail::AppendRopeHashValue(bytes, run.Exit);
			for (const glm::vec3& point : { run.LocalEntry, run.LocalExit })
			{
				Detail::AppendRopeHashValue(bytes, std::bit_cast<uint32_t>(point.x));
				Detail::AppendRopeHashValue(bytes, std::bit_cast<uint32_t>(point.y));
				Detail::AppendRopeHashValue(bytes, std::bit_cast<uint32_t>(point.z));
			}
			for (const float value : { run.Arc, run.Theta, run.Mu, run.EntryFromEnd, run.ExitFromEnd, run.Flow })
				Detail::AppendRopeHashValue(bytes, std::bit_cast<uint32_t>(value));
			// Its stick state, and whether it continued the last step's run over the same material (the next step's pull reads it;
			// the W70.4 physics review's finding 5).
			Detail::AppendRopeHashValue(bytes, static_cast<uint8_t>((run.Slips ? 1 : 0) | (run.Steady ? 2 : 0)));
			Detail::AppendRopeHashValue(bytes, std::bit_cast<uint8_t>(run.Direction));
			Detail::AppendRopeHashValue(bytes, run.SlowSteps);
		}
		Detail::AppendRopeHashValue(bytes, static_cast<uint32_t>(record.Materials.size()));
		for (const float material : record.Materials)
			Detail::AppendRopeHashValue(bytes, std::bit_cast<uint32_t>(material));
		// What they hold beyond the cable's material, still to return through the first segment.
		Detail::AppendRopeHashValue(bytes, std::bit_cast<uint32_t>(record.MaterialExcess));
		// The layout the materials belong to: its breaks along the material and its folds.
		Detail::AppendRopeHashValue(bytes, static_cast<uint32_t>(record.BreakFromEnd.size()));
		for (const float value : record.BreakFromEnd)
			Detail::AppendRopeHashValue(bytes, std::bit_cast<uint32_t>(value));
		Detail::AppendRopeHashValue(bytes, static_cast<uint8_t>((record.PathStartFolded ? 1 : 0) | (record.PathEndFolded ? 2 : 0)));
		for (const float value : { record.StartFoldFromEnd, record.StartFoldPoint.x, record.StartFoldPoint.y, record.StartFoldPoint.z, record.StartFoldArc,
				 record.EndFoldFromEnd, record.EndFoldPoint.x, record.EndFoldPoint.y, record.EndFoldPoint.z, record.EndFoldArc })
			Detail::AppendRopeHashValue(bytes, std::bit_cast<uint32_t>(value));
		// The other rope's name in the hash: its priority (the session's canonical rank), never its handle.
		const auto priorityOf = [this](RopeHandle other)
		{
			const auto found = m_State->Ropes.find(other.GetValue());
			return found != m_State->Ropes.end() ? found->second.Priority : UINT32_MAX;
		};
		// The rope wraps it hangs on, whether or not a run holds them (the next step's nodes start from them; the W70.2 review's
		// finding 12): each node's supporter, its points and place (relative to its supporter's anchor), its bends and capstan
		// state.
		for (const Detail::PhysicsRopeNode& node : m_State->RopeNodes)
		{
			if (node.Hanging != rope)
				continue;
			Detail::AppendRopeHashValue(bytes, priorityOf(node.Supporter));
			Detail::AppendRopeHashValue(bytes, node.HangingPoint);
			Detail::AppendRopeHashValue(bytes, node.SupporterPoint);
			for (const float value : { node.Position.x, node.Position.y, node.Position.z, node.HangingTheta, node.SupporterTheta, node.Mu, node.HangingFlow,
					 node.SupporterFlow })
				Detail::AppendRopeHashValue(bytes, std::bit_cast<uint32_t>(value));
			Detail::AppendRopeHashValue(bytes, static_cast<uint8_t>((node.HangingSlips ? 1 : 0) | (node.SupporterSlips ? 2 : 0) | (node.Continues ? 4 : 0)));
			Detail::AppendRopeHashValue(bytes, std::bit_cast<uint8_t>(node.HangingDirection));
			Detail::AppendRopeHashValue(bytes, std::bit_cast<uint8_t>(node.SupporterDirection));
			Detail::AppendRopeHashValue(bytes, node.HangingSlowSteps);
			Detail::AppendRopeHashValue(bytes, node.SupporterSlowSteps);
		}
		// The rope touches its cable made in its last step, which a sleeping cable keeps and the next step's nodes read: each
		// link, where along it, the other rope (by priority) and the normal.
		Detail::AppendRopeHashValue(bytes, static_cast<uint32_t>(record.RopeTouches.size()));
		for (const Detail::PhysicsRopeTouch& touch : record.RopeTouches)
		{
			Detail::AppendRopeHashValue(bytes, touch.Link);
			Detail::AppendRopeHashValue(bytes, priorityOf(touch.Other));
			for (const float value : { touch.Along, touch.Normal.x, touch.Normal.y, touch.Normal.z })
				Detail::AppendRopeHashValue(bytes, std::bit_cast<uint32_t>(value));
		}
		// What the cable gives its bodies at the next step's start: each body (its owner's UUID), impulse and arm.
		Detail::AppendRopeHashValue(bytes, static_cast<uint32_t>(record.Pending.size()));
		for (const Detail::PhysicsRopeImpulse& pending : record.Pending)
		{
			const JPH::Body* body = Utils::FindRopeBody(*m_State->System, pending.Body);
			Detail::AppendRopeHashValue(bytes, body != nullptr ? body->GetUserData() : uint64_t{ 0 });
			for (const float value : { pending.Impulse.x, pending.Impulse.y, pending.Impulse.z, pending.Arm.x, pending.Arm.y, pending.Arm.z })
				Detail::AppendRopeHashValue(bytes, std::bit_cast<uint32_t>(value));
		}
		record.Cable.AppendState(bytes);
	}

	uint32_t PhysicsWorld::GetRopeCount() const
	{
		return static_cast<uint32_t>(m_State->Ropes.size());
	}

}
