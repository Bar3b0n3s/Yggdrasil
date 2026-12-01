#include "TestsPCH.h"

#include "Engine/Physics/CharacterController.h"

#include "Engine/Physics/PhysicsJoint.h"
#include "Engine/Physics/PhysicsVehicle.h"
#include "Engine/Physics/PhysicsWorld.h"
#include "Support/PhysicsTestScene.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

// M55's ride (Docs/Decisions/0075-m55-riding-and-seating.md decision 3B; Architecture §9.6 "Riding the ground"; Skerries'
// brief S13): CharacterControllerDescription::RideGround, CharacterController::Ride and GetRide over a PhysicsWorld, with the
// session's order (bodies pushed and moved, the character's update, the world step, the ride). The first case is W55.1's
// reproduction of S13's 0.9.0 climb on the base, without RideGround.

namespace Engine {

	namespace {

		constexpr float FixedDelta = 1.0f / 60.0f;
		const glm::vec3 Gravity(0.0f, -9.81f, 0.0f);
		constexpr float DegreesToRadians = std::numbers::pi_v<float> / 180.0f;

		Scope<PhysicsWorld> CreateRidingWorld()
		{
			Result<Scope<PhysicsWorld>> world = PhysicsWorld::Create({});
			REQUIRE_MESSAGE(world.has_value(), world.error().ToString());
			return std::move(*world);
		}

		Ref<const PhysicsShape> CreateBoxShape(const glm::vec3& halfExtents, const glm::vec3& position = glm::vec3(0.0f))
		{
			Result<Ref<const PhysicsShape>> shape =
				PhysicsShape::Create({ .Colliders = { ColliderShapeDescription{ .Geometry = BoxShapeGeometry{ .HalfExtents = halfExtents }, .Position = position } } });
			REQUIRE_MESSAGE(shape.has_value(), shape.error().ToString());
			return std::move(*shape);
		}

		// A static box with its top face centred at `top`.
		BodyHandle CreateBlock(PhysicsWorld& world, const glm::vec3& top, const glm::vec3& halfExtents, const glm::quat& rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f))
		{
			Result<BodyHandle> body = world.CreateBody({ .Shape = CreateBoxShape(halfExtents),
				.MotionType = PhysicsMotionType::Static,
				.Pose = { .Position = top - rotation * glm::vec3(0.0f, halfExtents.y, 0.0f), .Rotation = rotation },
				.Friction = 1.0f });
			REQUIRE(body.has_value());
			return *body;
		}

		// A character of the default size (1.8 m, 0.3 m, 70 kg) at `base`.
		Scope<CharacterController> CreateRider(PhysicsWorld& world, const glm::vec3& base, bool ride, bool inherit = false)
		{
			Result<Scope<CharacterController>> character =
				CharacterController::Create(world, { .Pose = { .Position = base }, .InheritGroundVelocity = inherit, .RideGround = ride });
			REQUIRE_MESSAGE(character.has_value(), character.error().ToString());
			return std::move(*character);
		}

		// One step as the session runs it: the character's update, the world step, then the ride (PhysicsSystem's item 5,
		// step 6 and PostStep's write-back).
		void StepRider(PhysicsWorld& world, CharacterController& character, const glm::vec3& desired = glm::vec3(0.0f),
			CharacterMoveMode mode = CharacterMoveMode::Walk)
		{
			character.Update(FixedDelta, desired, Gravity, mode);
			REQUIRE(world.Step(FixedDelta, 1).has_value());
			character.Ride();
		}

		// `point` in the frame of `pose`.
		glm::vec3 ToLocal(const PhysicsPose& pose, const glm::vec3& point)
		{
			return glm::inverse(pose.Rotation) * (point - pose.Position);
		}

		// The angle in radians between two rotations.
		float GetAngle(const glm::quat& a, const glm::quat& b)
		{
			const float cosine = std::min(1.0f, std::abs(glm::dot(glm::normalize(a), glm::normalize(b))));
			return 2.0f * std::acos(cosine);
		}

		// The character's rotation in the frame of the body whose rotation is `body`.
		glm::quat GetFacing(const glm::quat& body, const glm::quat& character)
		{
			return glm::inverse(body) * character;
		}

		// A 400 kg hull: a box 3 m wide, 0.5 m thick and 6 m long, its deck (top face) at y 0, with no damping. With the
		// default freedoms it moves in the horizontal plane only (its height, pitch and roll locked, so the rider's weight
		// cannot sink it) and is turned by forces alone (Circle).
		class Hull
		{
		public:
			static constexpr float Mass = 400.0f;
			// Half its width, thickness and length.
			static constexpr float HalfWidth = 1.5f;
			static constexpr float HalfThickness = 0.25f;
			static constexpr float HalfLength = 3.0f;

			explicit Hull(PhysicsWorld& world, PhysicsDofs dofs = PhysicsDofs::TranslationX | PhysicsDofs::TranslationZ | PhysicsDofs::RotationY,
				float gravityFactor = 1.0f)
				: m_World(&world)
			{
				Result<BodyHandle> body = world.CreateBody({ .Shape = CreateBoxShape(glm::vec3(HalfWidth, HalfThickness, HalfLength)),
					.Pose = { .Position = glm::vec3(0.0f, -HalfThickness, 0.0f) },
					.AllowedDofs = dofs,
					.Mass = Mass,
					.LinearDamping = 0.0f,
					.AngularDamping = 0.0f,
					.GravityFactor = gravityFactor,
					.AllowSleeping = false });
				REQUIRE_MESSAGE(body.has_value(), body.error().ToString());
				m_Body = *body;
			}

			// Starts a circle of `radius` at `speed` about the point `radius` along -X: heading -Z, turning about +Y at
			// speed / radius, so the hull's heading follows its velocity and the circle's centre is on its deck's -X side.
			void StartCircle(float speed, float radius)
			{
				m_Center = m_World->GetPose(m_Body).Position - glm::vec3(radius, 0.0f, 0.0f);
				m_AngularSpeed = speed / radius;
				m_World->SetLinearVelocity(m_Body, glm::vec3(0.0f, 0.0f, -speed));
				m_World->SetAngularVelocity(m_Body, glm::vec3(0.0f, m_AngularSpeed, 0.0f));
			}

			// The force that turns it for the next step: towards the circle's centre, m w^2 times its distance (m v^2 / r on the
			// circle), applied through the step, so its velocity changes within the step as a boat's under its rudder does.
			void Push() const
			{
				if (m_AngularSpeed == 0.0f)
					return;
				glm::vec3 offset = m_World->GetCenterOfMassPosition(m_Body) - m_Center;
				offset.y = 0.0f;
				m_World->AddForce(m_Body, -Mass * m_AngularSpeed * m_AngularSpeed * offset);
			}

			[[nodiscard]] BodyHandle GetBody() const { return m_Body; }
			[[nodiscard]] PhysicsPose GetPose() const { return m_World->GetPose(m_Body); }
			[[nodiscard]] glm::vec3 GetCenter() const { return m_Center; }
		private:
			// A documented back-reference: the world outlives the hull (both live in one test case).
			PhysicsWorld* m_World = nullptr;
			BodyHandle m_Body{};
			glm::vec3 m_Center = glm::vec3(0.0f);
			float m_AngularSpeed = 0.0f;
		};

		// Settles `character` on whatever is under it: 30 steps at rest.
		void Settle(PhysicsWorld& world, CharacterController& character, const Hull* hull = nullptr)
		{
			for (int step = 0; step < 30; ++step)
			{
				if (hull != nullptr)
					hull->Push();
				StepRider(world, character);
			}
			REQUIRE(character.GetGroundState().IsGrounded);
		}

		// What a rider on a hull circling 10 m across at 5 m/s measured over 600 steps (RideTheCircle).
		struct CircleRide
		{
			// The farthest the rider's base got from where it stood on the deck, in the deck's frame, and the largest turn of its
			// facing relative to the deck (radians).
			float Farthest = 0.0f;
			float LargestTurn = 0.0f;
			// The rider's displacement on the deck at the end, in the deck's frame (deck-local +X faces the outside of the turn).
			glm::vec3 Drift = glm::vec3(0.0f);
			// Whether every step ended with the rider standing on the hull.
			bool AlwaysOnHull = true;
			// The hull's farthest distance from the circle of 5 m radius, its turn and the rider's final pose.
			float HullOffCircle = 0.0f;
			float HullTurn = 0.0f;
			PhysicsPose End{};
		};

		CircleRide RideTheCircle(bool ride, bool inherit)
		{
			Scope<PhysicsWorld> world = CreateRidingWorld();
			Hull hull(*world);
			Scope<CharacterController> rider = CreateRider(*world, glm::vec3(0.6f, 0.05f, 1.2f), ride, inherit);
			Settle(*world, *rider);
			hull.StartCircle(5.0f, 5.0f);
			const PhysicsPose deckStart = hull.GetPose();
			const glm::vec3 placeStart = ToLocal(deckStart, rider->GetPose().Position);
			const glm::quat facingStart = GetFacing(deckStart.Rotation, rider->GetPose().Rotation);
			CircleRide result;
			for (int step = 0; step < 600; ++step)
			{
				hull.Push();
				StepRider(*world, *rider);
				const PhysicsPose deck = hull.GetPose();
				const PhysicsPose pose = rider->GetPose();
				result.Farthest = std::max(result.Farthest, glm::length(ToLocal(deck, pose.Position) - placeStart));
				result.LargestTurn = std::max(result.LargestTurn, GetAngle(GetFacing(deck.Rotation, pose.Rotation), facingStart));
				const CharacterGroundState ground = rider->GetGroundState();
				result.AlwaysOnHull = result.AlwaysOnHull && ground.IsGrounded && ground.GroundBody == hull.GetBody();
				glm::vec3 fromCenter = deck.Position - hull.GetCenter();
				fromCenter.y = 0.0f;
				result.HullOffCircle = std::max(result.HullOffCircle, std::abs(glm::length(fromCenter) - 5.0f));
			}
			const PhysicsPose deck = hull.GetPose();
			result.Drift = ToLocal(deck, rider->GetPose().Position) - placeStart;
			result.HullTurn = GetAngle(deck.Rotation, deckStart.Rotation);
			result.End = rider->GetPose();
			return result;
		}

		// A 650 kg buggy (S13's on Ridgeback): a box chassis 1.8 m wide, 0.5 m thick and 4 m long on four wheels (the front at
		// -Z), driven at the rear by an engine strong enough for a cruise control to hold 14 m/s up an 18 degree slope.
		struct Buggy
		{
			static constexpr float TargetSpeed = 14.0f;
			BodyHandle Body{};
			VehicleHandle Vehicle{};
		};

		Buggy CreateBuggy(PhysicsWorld& world, const glm::vec3& position)
		{
			Result<BodyHandle> body =
				world.CreateBody({ .Shape = CreateBoxShape(glm::vec3(0.9f, 0.25f, 2.0f)), .Pose = { .Position = position }, .Mass = 650.0f, .LinearDamping = 0.05f });
			REQUIRE_MESSAGE(body.has_value(), body.error().ToString());
			PhysicsVehicleDescription description;
			description.Body = *body;
			for (const float z : { -1.4f, 1.4f })
			{
				for (const float x : { -0.9f, 0.9f })
				{
					PhysicsVehicleWheelDescription wheel;
					wheel.Position = glm::vec3(x, 0.0f, z);
					wheel.Radius = 0.4f;
					wheel.Width = 0.3f;
					wheel.MaxSteerAngle = z < 0.0f ? 35.0f * DegreesToRadians : 0.0f;
					description.Wheels.push_back(wheel);
				}
			}
			description.Settings.Engine = { .MaxTorque = 2000.0f, .MinRpm = 500.0f, .MaxRpm = 3000.0f };
			description.Settings.Transmission.GearRatios = { 2.0f, 1.0f };
			description.Settings.Transmission.ShiftUpRpm = 2500.0f;
			description.Settings.Transmission.ShiftDownRpm = 1000.0f;
			description.Settings.Differentials = { PhysicsVehicleDifferential{ .LeftWheel = 2, .RightWheel = 3, .Ratio = 4.0f } };
			description.Settings.AntiRollBars = { PhysicsVehicleAntiRollBar{ .LeftWheel = 0, .RightWheel = 1 },
				PhysicsVehicleAntiRollBar{ .LeftWheel = 2, .RightWheel = 3 } };
			Result<VehicleHandle> vehicle = world.CreateVehicle(description);
			REQUIRE_MESSAGE(vehicle.has_value(), vehicle.error().ToString());
			return Buggy{ .Body = *body, .Vehicle = *vehicle };
		}

		// The buggy's cruise control: throttle below TargetSpeed along its heading, brake above it.
		void Cruise(PhysicsWorld& world, const Buggy& buggy)
		{
			const glm::vec3 forward = world.GetPose(buggy.Body).Rotation * glm::vec3(0.0f, 0.0f, -1.0f);
			const float speed = glm::dot(world.GetLinearVelocity(buggy.Body), forward);
			world.SetVehicleInput(buggy.Vehicle, { .Forward = std::clamp((Buggy::TargetSpeed - speed) * 2.0f, 0.0f, 1.0f), .Brake = std::clamp((speed - Buggy::TargetSpeed) * 2.0f, 0.0f, 1.0f) });
		}

		// The road of S13's climb: flat ground for z in [0, 200], then an 18 degree ramp rising towards -Z, 100 m long, ending
		// at z about -95.
		void CreateRoad(PhysicsWorld& world)
		{
			static_cast<void>(CreateBlock(world, glm::vec3(0.0f, 0.0f, 100.0f), glm::vec3(20.0f, 0.5f, 100.0f)));
			const glm::quat tilt = glm::angleAxis(18.0f * DegreesToRadians, glm::vec3(1.0f, 0.0f, 0.0f));
			static_cast<void>(CreateBlock(world, tilt * glm::vec3(0.0f, 0.0f, -50.0f), glm::vec3(20.0f, 0.5f, 50.0f), tilt));
		}

		// The seat on the buggy's deck: its rear, 0.8 m behind the centre, on the chassis's top face.
		const glm::vec3 SeatOnDeck(0.0f, 0.25f, 0.8f);

		// What a character standing at the buggy's seat measured while the buggy drove up the ramp at 14 m/s (ClimbTheRamp).
		struct Climb
		{
			// On the ramp (the buggy's centre past z 0 and the buggy climbing): the farthest the character got from the seat, in
			// the deck's frame; the steps it was not on the buggy after; the steps that began on the buggy but were updates in
			// the air (the base: they carry nothing); and among those, the ones in which the deck's upward velocity at the
			// character had fallen by more than 0.1 m/s since the step before (the base's cause).
			float Farthest = 0.0f;
			uint32_t OffBuggy = 0;
			uint32_t AirUpdatesOnBuggy = 0;
			uint32_t AirUpdatesAfterDeckSlowedUp = 0;
			uint32_t StepsOnRamp = 0;
			float SlowestOnRamp = 1.0e9f;
		};

		// The buggy drives from rest on the flat up the ramp under the cruise control, a character standing at its seat; with
		// `helm` the character walks back towards the seat at up to 2 m/s, as Skerries' Cartographer.Helm on 0.9.0.
		Climb ClimbTheRamp(bool ride, bool inherit, bool helm)
		{
			Scope<PhysicsWorld> world = CreateRidingWorld();
			CreateRoad(*world);
			const Buggy buggy = CreateBuggy(*world, glm::vec3(0.0f, 1.0f, 90.0f));
			for (int step = 0; step < 60; ++step)
				REQUIRE(world->Step(FixedDelta, 1).has_value());
			const PhysicsPose rest = world->GetPose(buggy.Body);
			Scope<CharacterController> character = CreateRider(*world, rest.Position + rest.Rotation * SeatOnDeck + glm::vec3(0.0f, 0.02f, 0.0f), ride, inherit);
			Settle(*world, *character);

			Climb climb;
			float previousDeckRise = 0.0f;
			for (int step = 0; step < 900; ++step)
			{
				Cruise(*world, buggy);
				const PhysicsPose deck = world->GetPose(buggy.Body);
				const glm::vec3 base = character->GetPose().Position;
				const glm::vec3 seat = deck.Position + deck.Rotation * SeatOnDeck;
				glm::vec3 desired(0.0f);
				if (helm)
				{
					glm::vec3 toSeat = seat - base;
					toSeat.y = 0.0f;
					const float distance = glm::length(toSeat);
					if (distance > 1.0e-4f)
						desired = toSeat / distance * std::min(2.0f, distance * 10.0f);
				}
				const CharacterGroundState before = character->GetGroundState();
				const float deckRise = (world->GetLinearVelocity(buggy.Body)
					+ glm::cross(world->GetAngularVelocity(buggy.Body), base - world->GetCenterOfMassPosition(buggy.Body)))
										   .y;
				const float verticalBefore = character->GetVelocity().y;
				StepRider(*world, *character, desired);
				// From the front wheels' meeting with the ramp's foot (the chassis's centre 1.8 m short of it) to near its top.
				const bool onRamp = deck.Position.z < 3.0f && deck.Position.z > -85.0f;
				if (onRamp)
				{
					++climb.StepsOnRamp;
					const glm::vec3 forward = deck.Rotation * glm::vec3(0.0f, 0.0f, -1.0f);
					climb.SlowestOnRamp = std::min(climb.SlowestOnRamp, glm::dot(world->GetLinearVelocity(buggy.Body), forward));
					const PhysicsPose now = world->GetPose(buggy.Body);
					climb.Farthest = std::max(climb.Farthest, glm::length(ToLocal(now, character->GetPose().Position) - SeatOnDeck));
					const CharacterGroundState after = character->GetGroundState();
					if (!after.IsGrounded || after.GroundBody != buggy.Body)
						++climb.OffBuggy;
					// An update in the air: its vertical velocity is the last one plus gravity's step, not the deck's.
					const bool airUpdate = std::abs(character->GetVelocity().y - (verticalBefore + Gravity.y * FixedDelta)) < 1.0e-4f;
					if (before.IsGrounded && before.GroundBody == buggy.Body && airUpdate)
					{
						++climb.AirUpdatesOnBuggy;
						if (deckRise < previousDeckRise - 0.1f)
							++climb.AirUpdatesAfterDeckSlowedUp;
					}
				}
				previousDeckRise = deckRise;
			}
			return climb;
		}

		// A Dynamic deck 3 m wide, 0.5 m thick and 6 m long (the Hull's box), its top at y 0, free only to heave and pitch, with
		// no gravity of its own: a force and a torque each step drive it along a swell's heave of 0.5 m at 0.4 Hz and a pitch
		// of 10 degrees at 0.5 Hz (their accelerations ahead, a spring towards the course), so its velocity changes within each
		// step, the rider's weight included.
		class PitchingDeck
		{
		public:
			explicit PitchingDeck(PhysicsWorld& world)
				: m_World(&world), m_Hull(world, PhysicsDofs::TranslationY | PhysicsDofs::RotationX, 0.0f)
			{
			}

			// The force and torque of step `step` (time step * FixedDelta).
			void Push(int step) const
			{
				const float time = static_cast<float>(step) * FixedDelta;
				const float heave = 2.0f * std::numbers::pi_v<float> * 0.4f;
				const float pitch = 2.0f * std::numbers::pi_v<float> * 0.5f;
				const float amplitude = 10.0f * DegreesToRadians;
				const PhysicsPose pose = m_World->GetPose(m_Hull.GetBody());
				const float height = pose.Position.y + Hull::HalfThickness;
				const float vertical = m_World->GetLinearVelocity(m_Hull.GetBody()).y;
				const float angle = 2.0f * std::atan2(pose.Rotation.x, pose.Rotation.w);
				const float spin = m_World->GetAngularVelocity(m_Hull.GetBody()).x;
				const float lift = -0.5f * heave * heave * std::sin(heave * time) + 40.0f * (0.5f * std::sin(heave * time) - height)
					+ 12.0f * (0.5f * heave * std::cos(heave * time) - vertical);
				const float turn = -amplitude * pitch * pitch * std::sin(pitch * time) + 40.0f * (amplitude * std::sin(pitch * time) - angle)
					+ 12.0f * (amplitude * pitch * std::cos(pitch * time) - spin);
				// The box's moment about X: m (h^2 + d^2) / 12 for its 0.5 m thickness and 6 m length.
				const float inertia = Hull::Mass * (0.25f + 36.0f) / 12.0f;
				m_World->AddForce(m_Hull.GetBody(), glm::vec3(0.0f, Hull::Mass * lift, 0.0f));
				m_World->AddTorque(m_Hull.GetBody(), glm::vec3(inertia * turn, 0.0f, 0.0f));
			}

			// The height of the deck's top face, extended as a plane, above (at.x, at.z) now.
			[[nodiscard]] float GetTopHeight(const glm::vec3& at) const
			{
				const PhysicsPose pose = m_World->GetPose(m_Hull.GetBody());
				const glm::vec3 normal = pose.Rotation * glm::vec3(0.0f, 1.0f, 0.0f);
				const glm::vec3 top = pose.Position + pose.Rotation * glm::vec3(0.0f, Hull::HalfThickness, 0.0f);
				return top.y - (normal.x * (at.x - top.x) + normal.z * (at.z - top.z)) / normal.y;
			}

			[[nodiscard]] BodyHandle GetBody() const { return m_Hull.GetBody(); }
		private:
			// A documented back-reference: the world outlives the deck (both live in one test case).
			PhysicsWorld* m_World = nullptr;
			Hull m_Hull;
		};

		// What a jump from a hull measured (JumpFromHull): where the rider landed on the deck, in the deck's frame, after how
		// many steps, and its air momentum in the step after the take-off.
		struct DeckJump
		{
			glm::vec3 Landing = glm::vec3(0.0f);
			int Steps = 0;
			glm::vec3 AirMomentum = glm::vec3(0.0f);
			bool Landed = false;
		};

		// A rider jumps (5 m/s up, one step) from a hull with no turn that sails at `speed` m/s towards -Z, after a second
		// aboard, and the steps run until it stands on the deck again.
		DeckJump JumpFromHull(float speed)
		{
			Scope<PhysicsWorld> world = CreateRidingWorld();
			const Hull hull(*world, PhysicsDofs::TranslationX | PhysicsDofs::TranslationZ);
			Scope<CharacterController> rider = CreateRider(*world, glm::vec3(0.4f, 0.05f, 0.5f), true);
			Settle(*world, *rider);
			world->SetLinearVelocity(hull.GetBody(), glm::vec3(0.0f, 0.0f, -speed));
			for (int step = 0; step < 60; ++step)
				StepRider(*world, *rider);
			REQUIRE(rider->GetRide().Body == hull.GetBody());
			StepRider(*world, *rider, glm::vec3(0.0f, 5.0f, 0.0f));
			DeckJump jump;
			jump.AirMomentum = rider->GetRide().AirMomentum;
			for (jump.Steps = 1; jump.Steps < 200 && !jump.Landed; ++jump.Steps)
			{
				StepRider(*world, *rider);
				const CharacterGroundState ground = rider->GetGroundState();
				jump.Landed = jump.Steps > 5 && ground.IsGrounded && ground.GroundBody == hull.GetBody();
			}
			jump.Landing = ToLocal(hull.GetPose(), rider->GetPose().Position);
			return jump;
		}

		// A Kinematic deck 6 m square, its top at y 0, with a wall 0.3 m thick and 1.5 m high along its -X edge, moved each
		// step by MoveKinematic, as the session moves a Kinematic body before the characters update: from rest it speeds up
		// along +X at 6 m/s^2 for a second, then holds 6 m/s, turning about up at 0.3 rad/s throughout, so its wall shoves a
		// character standing against it.
		class WalledDeck
		{
		public:
			explicit WalledDeck(PhysicsWorld& world)
				: m_World(&world)
			{
				const ColliderShapeDescription floor{ .Geometry = BoxShapeGeometry{ .HalfExtents = glm::vec3(3.0f, 0.25f, 3.0f) },
					.Position = glm::vec3(0.0f, -0.25f, 0.0f) };
				const ColliderShapeDescription wall{ .Geometry = BoxShapeGeometry{ .HalfExtents = glm::vec3(0.15f, 0.75f, 3.0f) },
					.Position = glm::vec3(-2.85f, 0.75f, 0.0f) };
				Result<Ref<const PhysicsShape>> shape = PhysicsShape::Create({ .Colliders = { floor, wall } });
				REQUIRE_MESSAGE(shape.has_value(), shape.error().ToString());
				Result<BodyHandle> body = world.CreateBody({ .Shape = *shape, .MotionType = PhysicsMotionType::Kinematic });
				REQUIRE(body.has_value());
				m_Body = *body;
			}

			// The deck's pose at `time` seconds into its run.
			[[nodiscard]] static PhysicsPose GetCourse(float time)
			{
				const float x = time < 1.0f ? 3.0f * time * time : 3.0f + 6.0f * (time - 1.0f);
				return PhysicsPose{ .Position = glm::vec3(x, 0.0f, 0.0f), .Rotation = glm::angleAxis(0.3f * time, glm::vec3(0.0f, 1.0f, 0.0f)) };
			}

			// Step `step` of the run: the deck starts its move, then the rider steps.
			void Step(CharacterController& rider, int step) const
			{
				m_World->MoveKinematic(m_Body, GetCourse(static_cast<float>(step + 1) * FixedDelta), FixedDelta);
				StepRider(*m_World, rider);
			}

			[[nodiscard]] BodyHandle GetBody() const { return m_Body; }
			[[nodiscard]] PhysicsPose GetPose() const { return m_World->GetPose(m_Body); }
		private:
			// A documented back-reference: the world outlives the deck (both live in one test case).
			PhysicsWorld* m_World = nullptr;
			BodyHandle m_Body{};
		};

	}

	TEST_SUITE("Physics")
	{
		// W55.1's reproduction of S13's 0.9.0 climb (Docs/Decisions/0075-m55-riding-and-seating.md, the W55.1 record): the
		// update's grounded test (Jolt's OnGround and the character not leaving the ground faster than 0.1 m/s) compares the
		// character's vertical velocity, the deck's of the step before, with the deck's now. Where the buggy meets the ramp
		// its upward velocity at the seat falls by over 0.1 m/s within a step, so the update counts the character as leaving
		// the ground: an update in the air, which carries nothing (S13's reading: the helm's 2 m/s alone, its vertical
		// velocity the last one less a step of gravity), and the buggy runs ahead of it, off the deck. RideGround's ride
		// leaves the deck's velocity out of the test (CharacterController.h's "Riding").
		TEST_CASE("CharacterController: a character with InheritGroundVelocity on a 650 kg buggy climbing an 18 degree ramp at 14 m/s is left behind when the deck's upward velocity falls by over 0.1 m/s in a step")
		{
			const Climb climb = ClimbTheRamp(false, true, true);
			REQUIRE(climb.StepsOnRamp > 300);
			CHECK(climb.SlowestOnRamp > 12.0f);
			CHECK(climb.AirUpdatesOnBuggy >= 1);
			CHECK(climb.AirUpdatesAfterDeckSlowedUp == climb.AirUpdatesOnBuggy);
			CHECK(climb.OffBuggy > 0);
			CHECK(climb.Farthest > 2.0f);
		}

		TEST_CASE("CharacterController: a riding character on a 650 kg body climbing an 18 degree ramp at 14 m/s stays grounded where it stands")
		{
			const Climb climb = ClimbTheRamp(true, false, false);
			REQUIRE(climb.StepsOnRamp > 300);
			CHECK(climb.SlowestOnRamp > 12.0f);
			CHECK(climb.OffBuggy == 0);
			CHECK(climb.AirUpdatesOnBuggy == 0);
			CHECK(climb.Farthest < 0.03f);
		}

		TEST_CASE("CharacterController: a riding character on a Dynamic body turned by forces in a 10 m circle at 5 m/s keeps its place on the deck within 1 mm and its facing to the deck over 600 ticks")
		{
			const CircleRide ride = RideTheCircle(true, false);
			// The hull went round the circle more than once and stayed on it.
			CHECK(ride.HullTurn > 1.0f);
			CHECK(ride.HullOffCircle < 0.25f);
			CHECK(ride.AlwaysOnHull);
			CHECK(ride.Farthest < 1.0e-3f);
			CHECK(ride.LargestTurn < 1.0e-3f);
		}

		TEST_CASE("CharacterController: with InheritGroundVelocity and no RideGround the same character drifts toward the outside of the turn")
		{
			const CircleRide ride = RideTheCircle(false, true);
			CHECK(ride.HullOffCircle < 0.25f);
			// Deck-local +X faces the outside of the turn: the carry, read before the step, falls short of the hull's turn.
			CHECK(ride.Drift.x > 0.2f);
			CHECK(ride.Farthest > 0.2f);
		}

		TEST_CASE("CharacterController: a riding character on a pitching and heaving deck stays grounded on it and never sinks into it")
		{
			Scope<PhysicsWorld> world = CreateRidingWorld();
			const PitchingDeck deck(*world);
			Scope<CharacterController> rider = CreateRider(*world, glm::vec3(0.0f, 0.05f, -1.1f), true);
			Settle(*world, *rider);
			float deepest = -1.0f;
			float highest = -1.0f;
			bool alwaysOnDeck = true;
			bool alwaysRiding = true;
			for (int step = 0; step < 600; ++step)
			{
				deck.Push(step);
				// The walker crosses the deck and back, 2.25 m each way at 1.5 m/s.
				const float along = (step / 90) % 2 == 0 ? 1.5f : -1.5f;
				StepRider(*world, *rider, glm::vec3(0.0f, 0.0f, along));
				const glm::vec3 base = rider->GetPose().Position;
				const CharacterGroundState ground = rider->GetGroundState();
				alwaysOnDeck = alwaysOnDeck && ground.IsGrounded && ground.GroundBody == deck.GetBody();
				alwaysRiding = alwaysRiding && rider->GetRide().Body == deck.GetBody();
				deepest = std::max(deepest, deck.GetTopHeight(base) - base.y);
				highest = std::max(highest, base.y - deck.GetTopHeight(base));
			}
			CHECK(alwaysOnDeck);
			CHECK(alwaysRiding);
			CHECK(deepest < 1.0e-3f);
			// No bounce: the base stays within 2 cm of the deck (an upright capsule on a slope stands its base a little above it).
			CHECK(highest < 0.02f);
		}

		TEST_CASE("CharacterController: a jump from a deck sailing at 5 m/s lands where a jump from the deck at rest would, in the deck's frame")
		{
			const DeckJump sailing = JumpFromHull(5.0f);
			const DeckJump resting = JumpFromHull(0.0f);
			REQUIRE(sailing.Landed);
			REQUIRE(resting.Landed);
			CHECK(sailing.Steps == resting.Steps);
			CHECK(glm::length(sailing.Landing - resting.Landing) < 1.0e-3f);
			// The take-off kept the deck's velocity as the air momentum, horizontally.
			CHECK(glm::length(sailing.AirMomentum - glm::vec3(0.0f, 0.0f, -5.0f)) < 1.0e-3f);
			CHECK(glm::length(resting.AirMomentum) < 1.0e-6f);
		}

		TEST_CASE("CharacterController: air momentum ends when the character lands, is teleported or makes a free move")
		{
			enum class Ending : uint8_t
			{
				Landing,
				Teleport,
				FreeMove
			};
			for (const Ending ending : { Ending::Landing, Ending::Teleport, Ending::FreeMove })
			{
				CAPTURE(static_cast<int>(ending));
				Scope<PhysicsWorld> world = CreateRidingWorld();
				const Hull hull(*world, PhysicsDofs::TranslationX | PhysicsDofs::TranslationZ);
				Scope<CharacterController> rider = CreateRider(*world, glm::vec3(0.4f, 0.05f, 0.5f), true);
				Settle(*world, *rider);
				world->SetLinearVelocity(hull.GetBody(), glm::vec3(0.0f, 0.0f, -5.0f));
				for (int step = 0; step < 30; ++step)
					StepRider(*world, *rider);
				StepRider(*world, *rider, glm::vec3(0.0f, 5.0f, 0.0f));
				StepRider(*world, *rider);
				REQUIRE(!rider->GetGroundState().IsGrounded);
				REQUIRE(glm::length(rider->GetRide().AirMomentum - glm::vec3(0.0f, 0.0f, -5.0f)) < 1.0e-3f);
				switch (ending)
				{
					case Ending::Landing:
					{
						for (int step = 0; step < 200 && !rider->GetGroundState().IsGrounded; ++step)
						{
							// Until it lands, every update in the air adds the momentum: the rider keeps up with the deck.
							CHECK(rider->GetRide().AirMomentum.z < -4.99f);
							StepRider(*world, *rider);
						}
						REQUIRE(rider->GetGroundState().IsGrounded);
						CHECK(rider->GetRide().AirMomentum == glm::vec3(0.0f));
						break;
					}
					case Ending::Teleport:
					{
						rider->SetPose(rider->GetPose());
						CHECK(rider->GetRide().AirMomentum == glm::vec3(0.0f));
						// The next update in the air adds none: the character no longer moves along the deck's course.
						const float z = rider->GetPose().Position.z;
						StepRider(*world, *rider);
						CHECK(std::abs(rider->GetPose().Position.z - z) < 1.0e-4f);
						break;
					}
					case Ending::FreeMove:
					{
						const glm::vec3 asked(0.0f, 0.5f, 0.0f);
						StepRider(*world, *rider, asked, CharacterMoveMode::Free);
						CHECK(rider->GetLastMove() == CharacterMoveMode::Free);
						CHECK(rider->GetRide().AirMomentum == glm::vec3(0.0f));
						CHECK(rider->GetVelocity() == asked);
						break;
					}
				}
			}
		}

		TEST_CASE("CharacterController: RideGround never rides a Static body, another character or a loose light Dynamic body")
		{
			Scope<PhysicsWorld> world = CreateRidingWorld();
			static_cast<void>(CreateBlock(*world, glm::vec3(0.0f), glm::vec3(20.0f, 0.5f, 20.0f)));
			// A 10 kg crate, loose (no joint holds it), and a character on the ground with another on its head.
			Result<BodyHandle> crate =
				world->CreateBody({ .Shape = CreateBoxShape(glm::vec3(0.6f, 0.15f, 0.6f)), .Pose = { .Position = glm::vec3(5.0f, 0.15f, 0.0f) }, .Mass = 10.0f });
			REQUIRE(crate.has_value());
			Scope<CharacterController> onGround = CreateRider(*world, glm::vec3(0.0f, 0.05f, 0.0f), true);
			Scope<CharacterController> onCharacter = CreateRider(*world, glm::vec3(0.0f, 1.9f, 0.0f), true);
			Scope<CharacterController> onCrate = CreateRider(*world, glm::vec3(5.0f, 0.35f, 0.0f), true);
			const std::vector<CharacterController*> characters{ onGround.get(), onCharacter.get(), onCrate.get() };
			for (int step = 0; step < 60; ++step)
			{
				for (CharacterController* character : characters)
					character->Update(FixedDelta, glm::vec3(0.0f), Gravity);
				REQUIRE(world->Step(FixedDelta, 1).has_value());
				for (CharacterController* character : characters)
				{
					character->Ride();
					CHECK(!character->GetRide().Body.IsValid());
				}
			}
			REQUIRE(onGround->GetGroundState().IsGrounded);
			REQUIRE(onCharacter->GetGroundState().IsGrounded);
			CHECK(onCharacter->GetGroundState().GroundBody == onGround->GetInnerBody());
			REQUIRE(onCrate->GetGroundState().IsGrounded);
			CHECK(onCrate->GetGroundState().GroundBody == *crate);
		}

		TEST_CASE("CharacterController: a riding character rides a light plank that joints hold and keeps every light-body rule")
		{
			for (const bool ride : { true, false })
			{
				CAPTURE(ride);
				Scope<PhysicsWorld> world = CreateRidingWorld();
				static_cast<void>(CreateBlock(*world, glm::vec3(0.0f), glm::vec3(20.0f, 0.5f, 20.0f)));
				// A 25 kg plank 1.2 m wide and 3 m long, its top 1 m up, on a slider along X to the world, which a motor drives
				// at 1 m/s once the rider stands on it.
				Result<BodyHandle> plank = world->CreateBody(
					{ .Shape = CreateBoxShape(glm::vec3(0.6f, 0.05f, 1.5f)), .Pose = { .Position = glm::vec3(0.0f, 0.95f, 0.0f) }, .Mass = 25.0f, .AllowSleeping = false });
				REQUIRE(plank.has_value());
				PhysicsJointDescription slider{ .Type = PhysicsJointType::Slider,
					.Body = *plank,
					.Frame = { .Point = glm::vec3(0.0f) },
					.ConnectedFrame = { .Point = glm::vec3(0.0f, 0.95f, 0.0f) },
					.Settings = { .MotorMaxForce = 5000.0f } };
				Result<JointHandle> joint = world->CreateJoint(slider);
				REQUIRE_MESSAGE(joint.has_value(), joint.error().ToString());
				Scope<CharacterController> rider = CreateRider(*world, glm::vec3(0.0f, 1.05f, 0.4f), ride);
				Settle(*world, *rider);
				REQUIRE(rider->GetGroundState().GroundBody == *plank);
				slider.Settings.Motor = PhysicsJointMotor::Velocity;
				slider.Settings.MotorTargetVelocity = 1.0f;
				REQUIRE(world->SetJointSettings(*joint, slider.Settings).has_value());

				const glm::vec3 start = rider->GetPose().Position;
				const glm::vec3 placeStart = ToLocal(world->GetPose(*plank), start);
				bool squeezed = false;
				float heaviest = 0.0f;
				for (int step = 0; step < 90; ++step)
				{
					StepRider(*world, *rider);
					squeezed = squeezed || rider->GetSqueeze().IsSqueezed;
					heaviest = std::max(heaviest, world->GetJointState(*joint).Force);
				}
				// The plank moved 1.5 m.
				REQUIRE(world->GetPose(*plank).Position.x > 1.4f);
				CHECK(!squeezed);
				// It carries at most its own weight from the rider: the slider holds the plank and its weight again, less than
				// the plank and the rider's 70 kg.
				CHECK(heaviest < 2.0f * 25.0f * 9.81f * 1.1f);
				if (ride)
				{
					CHECK(rider->GetGroundState().GroundBody == *plank);
					CHECK(rider->GetRide().Body == *plank);
					CHECK(glm::length(ToLocal(world->GetPose(*plank), rider->GetPose().Position) - placeStart) < 0.01f);
				}
				else
				{
					// Without RideGround a light body gives the character none of its velocity: it stays where it stood.
					CHECK(!rider->GetRide().Body.IsValid());
					CHECK(std::abs(rider->GetPose().Position.x - start.x) < 0.05f);
				}
			}
		}

		TEST_CASE("CharacterController: a ridden body never pushes or squeezes its rider")
		{
			Scope<PhysicsWorld> world = CreateRidingWorld();
			const WalledDeck deck(*world);
			// Against the wall's inner face (x -2.7), its padding away.
			Scope<CharacterController> rider = CreateRider(*world, glm::vec3(-2.38f, 0.05f, 0.0f), true);
			Settle(*world, *rider);
			const glm::vec3 placeStart = ToLocal(deck.GetPose(), rider->GetPose().Position);
			const glm::quat facingStart = GetFacing(deck.GetPose().Rotation, rider->GetPose().Rotation);
			float farthest = 0.0f;
			float largestTurn = 0.0f;
			bool squeezed = false;
			bool resting = true;
			for (int step = 0; step < 180; ++step)
			{
				deck.Step(*rider, step);
				squeezed = squeezed || rider->GetSqueeze().IsSqueezed;
				// The deck's velocity reaches no contact of the rider's update, so the update asks for none.
				resting = resting && glm::length(rider->GetVelocity()) < 1.0e-4f;
				const PhysicsPose pose = deck.GetPose();
				farthest = std::max(farthest, glm::length(ToLocal(pose, rider->GetPose().Position) - placeStart));
				largestTurn = std::max(largestTurn, GetAngle(GetFacing(pose.Rotation, rider->GetPose().Rotation), facingStart));
			}
			REQUIRE(deck.GetPose().Position.x > 14.0f);
			CHECK(!squeezed);
			CHECK(resting);
			CHECK(farthest < 1.0e-3f);
			CHECK(largestTurn < 1.0e-3f);
			CHECK(rider->GetRide().Body == deck.GetBody());
		}

		TEST_CASE("CharacterController: riding characters end at one pose at Jolt thread counts 0, 1 and 8")
		{
			const auto run = [](uint32_t threads)
			{
				const Test::ScopedWorkerThreadCount scoped(threads);
				const CircleRide circle = RideTheCircle(true, false);
				const DeckJump jump = JumpFromHull(5.0f);
				const glm::quat turn = circle.End.Rotation;
				return std::vector<glm::vec4>{ glm::vec4(circle.End.Position, 0.0f), glm::vec4(turn.x, turn.y, turn.z, turn.w), glm::vec4(jump.Landing, 0.0f) };
			};
			const std::vector<glm::vec4> none = run(0);
			const std::vector<glm::vec4> one = run(1);
			const std::vector<glm::vec4> eight = run(8);
			for (size_t index = 0; index < none.size(); ++index)
			{
				CAPTURE(index);
				CHECK(one[index] == none[index]);
				CHECK(eight[index] == none[index]);
			}
		}
	}

}
