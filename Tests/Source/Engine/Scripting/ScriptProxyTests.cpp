#include "TestsPCH.h"
#include "Engine/Scripting/ScriptProxy.h"

#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/EnvironmentData.h"
#include "Engine/Asset/IrradianceVolumeData.h"
#include "Engine/Asset/TextureData.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/ComponentAccess.h"
#include "Engine/Scene/ComponentHostOps.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/IrradianceVolumeComponent.h"
#include "Engine/Scene/Components/MeshRendererComponent.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Components/UnknownComponentsComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scripting/LuaHelpers.h"
#include "Engine/Scripting/ScriptApiRegistry.h"
#include "Support/ExpectLog.h"
#include "Support/ScriptTestFixture.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <format>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace Engine {

	static_assert(std::is_trivially_copyable_v<ScriptEntityIdentity>);
	static_assert(std::is_trivially_copyable_v<ScriptProxyIdentity>);
	static_assert(std::is_same_v<decltype(ScriptEntityIdentity::ID), UUID>);
	static_assert(std::is_same_v<decltype(ScriptEntityIdentity::SceneGeneration), uint64_t>);
	static_assert(std::is_same_v<decltype(ScriptProxyIdentity::Entity), ScriptEntityIdentity>);
	static int PushPreviousGeneration(ScriptCall& call)
	{
		auto value = Lua::Check<ScriptEntityIdentity>(call, 1);
		--value.SceneGeneration;
		Lua::Push(call, value);
		return 1;
	}
	// Probe.Find: the identity of `id` in scene generation `generation`, whatever the entity's state, so a test reaches an
	// entity pending destruction or already destroyed, which the scene's searches leave out.
	static int PushIdentityOf(ScriptCall& call)
	{
		const auto id = UUID::FromString(Lua::Check<std::string>(call, 1));
		if (!id)
			return Lua::RaiseError(call, "id must contain exactly 16 hexadecimal digits");
		Lua::Push(call, ScriptEntityIdentity{ *id, Lua::Check<uint32_t>(call, 2) });
		return 1;
	}
	static Status RegisterIdentityProbe(ScriptApiRegistry& api)
	{
		api.Module("Probe", "Identity regression probe.").Function("Find", PushIdentityOf, "(id: string, generation: number) -> Entity", "An identity of the generation, live or not.", { .Mutates = false });
		return {};
	}

	static void CheckProxyScript(Test::ScriptTestFixture& fixture, std::string_view source)
	{
		const auto result = fixture.Evaluate(source);
		if (!result)
			INFO(result.error().ToString());
		REQUIRE(result.has_value());
		CHECK(result->Value.Get() == true);
	}

	static Status AddCoverageComponent(Entity entity, const ComponentInfo& component, const IFieldSchemaSource* schemas)
	{
		if (component.GetHostOps()->Has(entity))
			return {};
		for (const auto* dependency : component.GetRequires())
			ENGINE_TRY(AddCoverageComponent(entity, *dependency, schemas));
		return ComponentAccess::AddComponent(entity, component.GetName(), nullptr, schemas);
	}

	// The entity of `scene` already holding a requirement of `component` that is unique per scene (M64's VolumetricFog requires
	// the Fog), on which the coverage loops add `component`, as the scene may hold only one; an invalid entity otherwise.
	static Entity FindUniqueRequirementHolder(Scene& scene, const ComponentInfo& component)
	{
		for (const ComponentInfo* dependency : component.GetRequires())
		{
			if (!dependency->HasFlag(ComponentFlags::UniquePerScene))
				continue;
			for (const UUID id : scene.GetCanonicalOrder())
			{
				const Entity other = scene.FindEntityByID(id);
				if (other.IsValid() && dependency->GetHostOps()->Has(other))
					return other;
			}
		}
		return {};
	}

	namespace Test {

		// Walk reflection, not script-API metadata. Each operation crosses the real VM/proxy boundary and is checked
		// against ComponentAccess; a missing binding, mismatched field, conversion error or read-only leak fails here.
		void RunReflectedFieldCoverage(RunModes mode, std::vector<ScriptApiCoverage>& snapshots)
		{
			ScriptTestFixture fixture({ .Mode = mode, .TestMode = true });
			REQUIRE(fixture.Start());
			for (const auto* component : fixture.GetTypes().GetComponents())
			{
				if (!component->HasFlag(ComponentFlags::ScriptVisible) || component->HasFlag(ComponentFlags::Hidden) || component->HasFlag(ComponentFlags::EntityLevel))
					continue;
				CAPTURE(component->GetName());
				const Entity holder = FindUniqueRequirementHolder(fixture.GetScene(), *component);
				const Entity entity = holder.IsValid() ? holder : fixture.GetScene().CreateEntity(component->GetName());
				const auto added = AddCoverageComponent(entity, *component, fixture.GetFieldSchemas());
				if (!added)
					INFO(added.error().ToString());
				REQUIRE(added);
				const std::string prelude = std::format("local e = Scene.FindByID(\"{}\"); local c = e:GetComponent(\"{}\"); assert(c ~= nil); ", entity.GetUUID().ToString(), component->GetName());
				if (!component->HasFlag(ComponentFlags::NoShortcut))
					CheckProxyScript(fixture, prelude + std::format("assert(e[\"{}\"] ~= nil); return true", component->GetName()));
				for (const auto& descriptor : component->GetFields())
				{
					const auto& field = *descriptor;
					if (!field.GetMeta().Scriptable || field.GetMeta().Hidden || !HasFlag(field.GetMeta().Modes, mode))
						continue;
					CAPTURE(field.GetName());
					const auto before = ComponentAccess::GetFieldValue(entity, component->GetName(), field.GetName());
					REQUIRE(before);
					const std::string read = std::format("local value = c[\"{}\"]; ", field.GetName());
					const std::string write = std::format("c[\"{}\"] = value", field.GetName());
					CheckProxyScript(fixture, prelude + read + (field.IsReadOnly() ? "assert(not pcall(function() " + write + " end)); " : write + "; ") + "return true");
					const auto after = ComponentAccess::GetFieldValue(entity, component->GetName(), field.GetName());
					REQUIRE(after);
					CHECK(*after == *before);
				}
			}
			const auto coverage = fixture.GetApi().GetCoverage(mode);
			REQUIRE(coverage);
			snapshots.push_back(*coverage);
		}

	}

	TEST_SUITE("Scripting")
	{
		TEST_CASE("ScriptProxy: every reflected script field round-trips through its actual component")
		{
			std::vector<ScriptApiCoverage> snapshots;
			for (auto mode : { RunModes::Editor, RunModes::Release, RunModes::Dist })
				Test::RunReflectedFieldCoverage(mode, snapshots);
		}
		TEST_CASE("ScriptProxy: stale generations never resolve in a replacement scene")
		{
			Test::ScriptTestFixture fixture;
			const auto entity = fixture.GetScene().CreateEntity("Saved");
			const ScriptEntityIdentity old{ entity.GetUUID(), fixture.Generation };
			REQUIRE(ScriptProxy::IsValid(fixture, old));
			const auto proxy = ScriptProxy::GetComponent(fixture, old, "Transform");
			REQUIRE(proxy);
			REQUIRE(proxy->has_value());
			++fixture.Generation;
			CHECK_FALSE(ScriptProxy::IsValid(fixture, old));
			const auto expired = ScriptProxy::ValidateEntity(fixture, old);
			REQUIRE_FALSE(expired);
			CHECK(expired.error().GetMessageText() == std::format("entity {} belongs to an expired scene", entity.GetUUID()));
			CHECK_FALSE(ScriptProxy::ValidateComponent(fixture, **proxy));
			CHECK(entity.GetComponent<TransformComponent>().Translation == glm::vec3(0.0f));
			CHECK(ScriptProxy::IsValid(fixture, { entity.GetUUID(), fixture.Generation }));
		}
		TEST_CASE("ScriptProxy: dead and marked entities fail without assertions")
		{
			Test::ScriptTestFixture fixture({ .ConfigureApi = RegisterIdentityProbe });
			const auto entity = fixture.GetScene().CreateEntity("Doomed");
			const UUID entityID = entity.GetUUID();
			CHECK_FALSE(ScriptProxy::IsValid(fixture, {}));
			const auto invalid = ScriptProxy::ValidateEntity(fixture, { entity.GetUUID(), 0 });
			REQUIRE_FALSE(invalid);
			CHECK(invalid.error().GetMessageText() == std::format("entity {} is not a valid entity identity", entity.GetUUID()));
			CHECK_FALSE(ScriptProxy::ValidateEntityForRead(fixture, { entity.GetUUID(), 0 }));
			// §5.7: access to a destroyed entity names it as destroyed (not as possibly belonging to an expired scene). A marked
			// entity is still readable until the flush (M20, W-P02), never writable.
			const auto gone = fixture.GetScene().CreateEntity("Gone");
			const ScriptEntityIdentity goneIdentity{ gone.GetUUID(), fixture.Generation };
			fixture.GetScene().DestroyEntity(gone);
			const auto destroyed = ScriptProxy::ValidateEntity(fixture, goneIdentity);
			REQUIRE_FALSE(destroyed);
			CHECK(destroyed.error().GetMessageText() == std::format("entity {} was destroyed", goneIdentity.ID));
			CHECK(ScriptProxy::ValidateEntityForRead(fixture, goneIdentity));
			CHECK_FALSE(ScriptProxy::IsValid(fixture, goneIdentity));
			fixture.GetScene().FlushPendingDestroys();
			const auto flushed = ScriptProxy::ValidateEntityForRead(fixture, goneIdentity);
			REQUIRE_FALSE(flushed);
			CHECK(flushed.error().GetMessageText() == std::format("entity {} was destroyed", goneIdentity.ID));
			CHECK_FALSE(ScriptProxy::ValidateComponent(fixture, { { entity.GetUUID(), fixture.Generation }, 999999 }));
			CHECK_FALSE(ScriptProxy::ValidateComponentForRead(fixture, { { entity.GetUUID(), fixture.Generation }, 999999 }));
			REQUIRE(fixture.Start());
			CheckProxyScript(fixture, R"(
local e = Scene.FindByName("Doomed")
local proxy = e.Transform
local method = proxy.Forward
assert(not pcall(method, Color.New(1, 0, 0)))
e:Destroy()
assert(not e:IsValid())
assert(e.Name == "Doomed" and proxy.Translation == vector.zero)
assert(not pcall(function() e.Name = "Renamed" end))
assert(not pcall(function() proxy.Translation = vector.one end))
return true
)");
			fixture.GetScene().FlushPendingDestroys();
			CheckProxyScript(fixture, std::format(R"(
local e = Probe.Find("{}", 1)
assert(not e:IsValid())
assert(not pcall(function() return e.Name end))
assert(not pcall(function() return e.Transform end))
assert(not pcall(function() return e:GetChildren() end))
return true
)",
										  entityID.ToString()));
		}
		// Docs/Decisions/0031-m20-contract.md decision 4 and its risk 3 (the audit of every member registered as not mutating
		// against the mutation check): each such member of Entity and of the component proxies, every shortcut and every
		// proxy field read accepts an entity pending destruction, nested ones included, without a host mutation; the reads
		// of a system's state (a body, a character, a voice) keep refusing it; every mutating member and every proxy field
		// write refuses it before any mutation; and once flushed, every read but the identity's own refuses it. A member
		// added later fails here until it is classified.
		TEST_CASE("ScriptProxy: every read member reads an entity pending destruction and every write refuses it")
		{
			struct MemberCheck
			{
				std::string_view Member;
				std::string_view Lua;
			};
			// Reads of the pending entity Doomed (at world (1, 2, 0) under the live Parent, with a Camera, a cube MeshRenderer,
			// a Script instance and a tag) and of its pending Child (world (1, 2, 3)). The identity reads work on any
			// identity, so they keep working after the flush.
			const std::vector<MemberCheck> reads = {
				{ "Entity.ID", "assert(#d.ID == 16)" },
				{ "Entity.IsValid", "assert(not d:IsValid())" },
				{ "Entity.__eq", "assert(d == Probe.Find(d.ID, 1))" },
				{ "Entity.Name", "assert(d.Name == \"Doomed\")" },
				{ "Entity.IsActive", "assert(d:IsActive())" },
				{ "Entity.IsActiveSelf", "assert(d:IsActiveSelf())" },
				{ "Entity.HasTag", "assert(d:HasTag(\"Tagged\"))" },
				{ "Entity.GetTags", "assert(d:GetTags()[1] == \"Tagged\")" },
				{ "Entity.HasComponent", "assert(d:HasComponent(\"Camera\"))" },
				{ "Entity.GetComponent", "assert(d:GetComponent(\"Camera\") ~= nil)" },
				{ "Entity.GetScript", "assert(d:GetScript() ~= nil and d:GetScript(\"Kept\") == d:GetScript())" },
				{ "Entity.GetScripts", "assert(#d:GetScripts() == 1)" },
				{ "Entity.GetParent", "assert(d:GetParent() == Scene.FindByName(\"Parent\") and child:GetParent() == d)" },
				{ "Entity.GetChildren", "assert(d:GetChildren()[1] == child)" },
				{ "Entity.FindChild", "assert(d:FindChild(\"Child\") == child)" },
				{ "Entity.GetWorldBounds", "local low, high = d:GetWorldBounds(); assert(vector.magnitude(low - vector.create(0.5, 1.5, -0.5)) < 0.0001 and vector.magnitude(high - vector.create(1.5, 2.5, 0.5)) < 0.0001)" },
				// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md, the W71.2 record): with its pending subtree.
				{ "Entity.GetFingerprint", "assert(#d:GetFingerprint() == 16 and d:GetFingerprint({ Subtree = true }) ~= d:GetFingerprint())" },
				{ "Transform.Forward", "assert(d.Transform:Forward() == vector.create(0, 0, -1))" },
				{ "Transform.Right", "assert(d.Transform:Right() == vector.create(1, 0, 0))" },
				{ "Transform.Up", "assert(d.Transform:Up() == vector.create(0, 1, 0))" },
				{ "Transform.TransformPoint", "assert(child.Transform:TransformPoint(vector.zero) == vector.create(1, 2, 3))" },
				{ "Transform.InverseTransformPoint", "assert(child.Transform:InverseTransformPoint(vector.create(1, 2, 3)) == vector.zero)" },
				{ "Transform.TransformDirection", "assert(child.Transform:TransformDirection(vector.create(0, 0, 1)) == vector.create(0, 0, 1))" },
				{ "Camera.ScreenToWorldRay", "local origin = d.Camera:ScreenToWorldRay(49.5, 49.5); assert(origin == vector.create(1, 2, 0))" },
				{ "Camera.WorldToScreen", "assert(d.Camera:WorldToScreen(vector.create(1, 2, -5)).z > 0)" },
				// M34 (Docs/Decisions/0049-m34-characters-input.md decision 8): from a given pose, a read of the pending camera.
				{ "Camera.ScreenToWorldRayFrom", "local origin = d.Camera:ScreenToWorldRayFrom(49.5, 49.5, vector.create(4, 5, 6), Quat.Identity()); assert(origin == vector.create(4, 5, 6))" },
				{ "MeshRenderer.GetMaterial", "assert(d.MeshRenderer:GetMaterial(1) ~= nil)" },
				// M23 (Docs/Decisions/0034-m23-contract.md decision 31): the pose of the last AnimationSystem phase (none here).
				{ "Animator.GetJointTransform", "assert(holders.Animator.Animator:GetJointTransform(\"Hips\") == nil)" },
				{ "Animator.GetRootMotion", "assert(holders.Animator.Animator:GetRootMotion() == vector.zero)" },
				// M57 (Docs/Decisions/0077-m57-ik-and-additive-layers.md decision 3I): the holder's Animator has no Skeleton.
				{ "Animator.GetJointNames", "assert(#holders.Animator.Animator:GetJointNames() == 0)" },
				// M26 (Docs/Decisions/0037-m26-contract.md decision 26): the particles of the last Particles phase (none here).
				{ "ParticleEmitter.GetParticleCount", "assert(holders.ParticleEmitter.ParticleEmitter:GetParticleCount() == 0)" },
				// M26 (Docs/Decisions/0037-m26-contract.md decision 26): the surface of a terrain without a loaded heightfield.
				{ "Terrain.SampleHeight", "assert(holders.Terrain.Terrain:SampleHeight(vector.zero) == nil)" },
				{ "Terrain.SampleNormal", "assert(holders.Terrain.Terrain:SampleNormal(vector.zero) == nil)" },
				// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3I): no layer without a loaded heightfield.
				{ "Terrain.SampleLayer", "assert(holders.Terrain.Terrain:SampleLayer(vector.zero) == nil)" },
				// M28 (Docs/Decisions/0043-m28-game-services.md decision 5): the fixture has no game UI, so no presentation text.
				{ "UiText.GetPresentationText", "assert(holders.UiText.UiText:GetPresentationText() == nil)" },
				// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3A; the W60.1 review's unfiltered run): no presentation image.
				{ "UiRawImage.GetPresentationImage", "assert(holders.UiRawImage.UiRawImage:GetPresentationImage() == nil)" },
				// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3I): no ring and no recorded point.
				{ "DecalSet.GetCount", "assert(holders.DecalSet.DecalSet:GetCount() == 0)" },
				{ "Trail.GetPointCount", "assert(holders.Trail.Trail:GetPointCount() == 0)" },
				// M46 (Docs/Decisions/0064-m46-mesh-lods-draw-distance-and-wind.md decision 3J): the default Wind's velocity at the
				// origin at time 0, its steady Strength along +X.
				{ "Wind.Sample", "assert(holders.Wind.Wind:Sample(vector.zero, 0) == vector.create(5, 0, 0))" },
				// M47 (Docs/Decisions/0065-m47-water.md decision 3): the calm default Ocean's own surface at time 0.
				{ "Water.SampleHeight", "assert(holders.Water.Water:SampleHeight(vector.zero) ~= nil)" },
				{ "Water.SampleNormal", "assert(holders.Water.Water:SampleNormal(vector.zero) == vector.create(0, 1, 0))" },
				{ "Water.SampleVelocity", "assert(holders.Water.Water:SampleVelocity(vector.zero) == vector.zero)" },
				{ "Water.IsUnderwater", "assert(holders.Water.Water:IsUnderwater(vector.create(0, -1000000, 0)))" },
			};
			const std::set<std::string_view> identityReads = { "Entity.ID", "Entity.IsValid", "Entity.__eq" };
			// Reads of a system's state of the entity, which is leaving with it (decision 4, "Unchanged").
			const std::vector<MemberCheck> systemReads = {
				{ "RigidBody.GetLinearVelocity", "holders.RigidBody.RigidBody:GetLinearVelocity()" },
				{ "RigidBody.GetAngularVelocity", "holders.RigidBody.RigidBody:GetAngularVelocity()" },
				{ "RigidBody.IsSleeping", "holders.RigidBody.RigidBody:IsSleeping()" },
				{ "RigidBody2D.GetLinearVelocity", "holders.RigidBody2D.RigidBody2D:GetLinearVelocity()" },
				{ "RigidBody2D.GetAngularVelocity", "holders.RigidBody2D.RigidBody2D:GetAngularVelocity()" },
				{ "RigidBody2D.IsSleeping", "holders.RigidBody2D.RigidBody2D:IsSleeping()" },
				{ "CharacterController.IsGrounded", "holders.CharacterController.CharacterController:IsGrounded()" },
				{ "CharacterController.GetGroundNormal", "holders.CharacterController.CharacterController:GetGroundNormal()" },
				{ "CharacterController.GetVelocity", "holders.CharacterController.CharacterController:GetVelocity()" },
				// M36 (Docs/Decisions/0053-m36-contact-surfaces.md decision 5).
				{ "CharacterController.GetGroundCollider", "holders.CharacterController.CharacterController:GetGroundCollider()" },
				{ "CharacterController.IsSqueezed", "holders.CharacterController.CharacterController:IsSqueezed()" },
				{ "CharacterController.GetSqueezingBody", "holders.CharacterController.CharacterController:GetSqueezingBody()" },
				// M55 (Docs/Decisions/0075-m55-riding-and-seating.md decision 3D).
				{ "CharacterController.GetRideBody", "holders.CharacterController.CharacterController:GetRideBody()" },
				// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3I).
				{ "CharacterController.GetGroundSurface", "holders.CharacterController.CharacterController:GetGroundSurface()" },
				{ "AudioSource.IsPlaying", "holders.AudioSource.AudioSource:IsPlaying()" },
				// M37 (Docs/Decisions/0054-m37-joints.md decision 8): the joints' readings of the physics.
				{ "HingeJoint.GetAngle", "holders.HingeJoint.HingeJoint:GetAngle()" },
				{ "HingeJoint.GetForce", "holders.HingeJoint.HingeJoint:GetForce()" },
				{ "HingeJoint.GetTorque", "holders.HingeJoint.HingeJoint:GetTorque()" },
				{ "SliderJoint.GetPosition", "holders.SliderJoint.SliderJoint:GetPosition()" },
				{ "SliderJoint.GetForce", "holders.SliderJoint.SliderJoint:GetForce()" },
				{ "SliderJoint.GetTorque", "holders.SliderJoint.SliderJoint:GetTorque()" },
				{ "DistanceJoint.GetDistance", "holders.DistanceJoint.DistanceJoint:GetDistance()" },
				{ "DistanceJoint.GetForce", "holders.DistanceJoint.DistanceJoint:GetForce()" },
				{ "FixedJoint.GetForce", "holders.FixedJoint.FixedJoint:GetForce()" },
				{ "FixedJoint.GetTorque", "holders.FixedJoint.FixedJoint:GetTorque()" },
				// M69 (Docs/Decisions/0093-m69-joints-ii.md decision 3F): the eight new joints' readings of the physics.
				{ "PointJoint.GetForce", "holders.PointJoint.PointJoint:GetForce()" },
				{ "SwingTwistJoint.GetTwistAngle", "holders.SwingTwistJoint.SwingTwistJoint:GetTwistAngle()" },
				{ "SwingTwistJoint.GetSwingAngles", "holders.SwingTwistJoint.SwingTwistJoint:GetSwingAngles()" },
				{ "SwingTwistJoint.GetForce", "holders.SwingTwistJoint.SwingTwistJoint:GetForce()" },
				{ "SwingTwistJoint.GetTorque", "holders.SwingTwistJoint.SwingTwistJoint:GetTorque()" },
				{ "ConeJoint.GetAngle", "holders.ConeJoint.ConeJoint:GetAngle()" },
				{ "ConeJoint.GetForce", "holders.ConeJoint.ConeJoint:GetForce()" },
				{ "ConeJoint.GetTorque", "holders.ConeJoint.ConeJoint:GetTorque()" },
				{ "SixDofJoint.GetTranslation", "holders.SixDofJoint.SixDofJoint:GetTranslation()" },
				{ "SixDofJoint.GetRotation", "holders.SixDofJoint.SixDofJoint:GetRotation()" },
				{ "SixDofJoint.GetForce", "holders.SixDofJoint.SixDofJoint:GetForce()" },
				{ "SixDofJoint.GetTorque", "holders.SixDofJoint.SixDofJoint:GetTorque()" },
				{ "PathJoint.GetPathPosition", "holders.PathJoint.PathJoint:GetPathPosition()" },
				{ "PathJoint.GetPathLength", "holders.PathJoint.PathJoint:GetPathLength()" },
				{ "PathJoint.GetForce", "holders.PathJoint.PathJoint:GetForce()" },
				{ "PathJoint.GetTorque", "holders.PathJoint.PathJoint:GetTorque()" },
				{ "PulleyJoint.GetLength", "holders.PulleyJoint.PulleyJoint:GetLength()" },
				{ "PulleyJoint.GetForce", "holders.PulleyJoint.PulleyJoint:GetForce()" },
				{ "GearJoint.GetError", "holders.GearJoint.GearJoint:GetError()" },
				{ "GearJoint.GetTorque", "holders.GearJoint.GearJoint:GetTorque()" },
				{ "RackAndPinionJoint.GetError", "holders.RackAndPinionJoint.RackAndPinionJoint:GetError()" },
				{ "RackAndPinionJoint.GetForce", "holders.RackAndPinionJoint.RackAndPinionJoint:GetForce()" },
				// M44 (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3): the vehicles' readings of the physics.
				{ "WheeledVehicle.GetSpeed", "holders.WheeledVehicle.WheeledVehicle:GetSpeed()" },
				{ "WheeledVehicle.GetEngineRpm", "holders.WheeledVehicle.WheeledVehicle:GetEngineRpm()" },
				{ "WheeledVehicle.GetGear", "holders.WheeledVehicle.WheeledVehicle:GetGear()" },
				{ "WheeledVehicle.IsShifting", "holders.WheeledVehicle.WheeledVehicle:IsShifting()" },
				{ "VehicleWheel.IsTouching", "holders.VehicleWheel.VehicleWheel:IsTouching()" },
				{ "VehicleWheel.GetContact", "holders.VehicleWheel.VehicleWheel:GetContact()" },
				{ "VehicleWheel.GetSuspensionLength", "holders.VehicleWheel.VehicleWheel:GetSuspensionLength()" },
				{ "VehicleWheel.GetSuspensionForce", "holders.VehicleWheel.VehicleWheel:GetSuspensionForce()" },
				{ "VehicleWheel.GetRotation", "holders.VehicleWheel.VehicleWheel:GetRotation()" },
				{ "VehicleWheel.GetSteerAngle", "holders.VehicleWheel.VehicleWheel:GetSteerAngle()" },
				{ "VehicleWheel.GetAngularVelocity", "holders.VehicleWheel.VehicleWheel:GetAngularVelocity()" },
				{ "VehicleWheel.GetSlip", "holders.VehicleWheel.VehicleWheel:GetSlip()" },
				// M54 (decision 3I).
				{ "VehicleWheel.GetContactSurface", "holders.VehicleWheel.VehicleWheel:GetContactSurface()" },
				// M70 (Docs/Decisions/0094-m70-ropes.md decision 3I): the rope's readings of the physics.
				{ "Rope.GetTension", "holders.Rope.Rope:GetTension()" },
				{ "Rope.GetPathLength", "holders.Rope.Rope:GetPathLength()" },
				{ "Rope.GetWinchSpeed", "holders.Rope.Rope:GetWinchSpeed()" },
				{ "Rope.GetStartPosition", "holders.Rope.Rope:GetStartPosition()" },
				{ "Rope.GetEndPosition", "holders.Rope.Rope:GetEndPosition()" },
				{ "Rope.GetStartVelocity", "holders.Rope.Rope:GetStartVelocity()" },
				{ "Rope.GetEndVelocity", "holders.Rope.Rope:GetEndVelocity()" },
				{ "Rope.GetStartForce", "holders.Rope.Rope:GetStartForce()" },
				{ "Rope.GetEndForce", "holders.Rope.Rope:GetEndForce()" },
				{ "Rope.IsTouching", "holders.Rope.Rope:IsTouching()" },
				{ "Rope.GetContacts", "holders.Rope.Rope:GetContacts()" },
				{ "Rope.GetPoints", "holders.Rope.Rope:GetPoints()" },
			};
			// Mutating members, and the setters of the properties that have one.
			const std::vector<MemberCheck> writes = {
				{ "Entity.Name", "d.Name = \"Renamed\"" },
				{ "Entity.SetActive", "d:SetActive(false)" },
				{ "Entity.AddTag", "d:AddTag(\"More\")" },
				{ "Entity.RemoveTag", "d:RemoveTag(\"Tagged\")" },
				{ "Entity.AddComponent", "d:AddComponent(\"RigidBody\")" },
				{ "Entity.RemoveComponent", "d:RemoveComponent(\"Camera\")" },
				{ "Entity.SetParent", "child:SetParent(nil)" },
				{ "Entity.Destroy", "child:Destroy()" },
				{ "Transform.Teleport", "d.Transform:Teleport(vector.zero)" },
				{ "Transform.LookAt", "d.Transform:LookAt(vector.create(0, 0, -10))" },
				{ "Transform.Translate", "d.Transform:Translate(vector.one)" },
				{ "Transform.Rotate", "d.Transform:Rotate(vector.one)" },
				{ "RigidBody.AddForce", "holders.RigidBody.RigidBody:AddForce(vector.one)" },
				{ "RigidBody.AddForceAtPosition", "holders.RigidBody.RigidBody:AddForceAtPosition(vector.one, vector.zero)" },
				{ "RigidBody.AddTorque", "holders.RigidBody.RigidBody:AddTorque(vector.one)" },
				{ "RigidBody.AddImpulse", "holders.RigidBody.RigidBody:AddImpulse(vector.one)" },
				{ "RigidBody.AddAngularImpulse", "holders.RigidBody.RigidBody:AddAngularImpulse(vector.one)" },
				{ "RigidBody.SetLinearVelocity", "holders.RigidBody.RigidBody:SetLinearVelocity(vector.one)" },
				{ "RigidBody.SetAngularVelocity", "holders.RigidBody.RigidBody:SetAngularVelocity(vector.one)" },
				{ "RigidBody.MoveKinematic", "holders.RigidBody.RigidBody:MoveKinematic(vector.zero, Quat.Identity())" },
				{ "RigidBody.Teleport", "holders.RigidBody.RigidBody:Teleport(vector.zero)" },
				{ "RigidBody.WakeUp", "holders.RigidBody.RigidBody:WakeUp()" },
				{ "RigidBody2D.AddForce", "holders.RigidBody2D.RigidBody2D:AddForce(vector.one)" },
				{ "RigidBody2D.AddForceAtPosition", "holders.RigidBody2D.RigidBody2D:AddForceAtPosition(vector.one, vector.zero)" },
				{ "RigidBody2D.AddTorque", "holders.RigidBody2D.RigidBody2D:AddTorque(1)" },
				{ "RigidBody2D.AddImpulse", "holders.RigidBody2D.RigidBody2D:AddImpulse(vector.one)" },
				{ "RigidBody2D.AddAngularImpulse", "holders.RigidBody2D.RigidBody2D:AddAngularImpulse(1)" },
				{ "RigidBody2D.SetLinearVelocity", "holders.RigidBody2D.RigidBody2D:SetLinearVelocity(vector.one)" },
				{ "RigidBody2D.SetAngularVelocity", "holders.RigidBody2D.RigidBody2D:SetAngularVelocity(1)" },
				{ "RigidBody2D.MoveKinematic", "holders.RigidBody2D.RigidBody2D:MoveKinematic(vector.zero, 0)" },
				{ "RigidBody2D.Teleport", "holders.RigidBody2D.RigidBody2D:Teleport(vector.zero)" },
				{ "RigidBody2D.WakeUp", "holders.RigidBody2D.RigidBody2D:WakeUp()" },
				{ "CharacterController.Move", "holders.CharacterController.CharacterController:Move(vector.one)" },
				// M48 (Docs/Decisions/0066-m48-characters-off-the-ground-and-on-light-bodies.md decision 3).
				{ "CharacterController.MoveFree", "holders.CharacterController.CharacterController:MoveFree(vector.one)" },
				{ "AudioSource.Play", "holders.AudioSource.AudioSource:Play()" },
				{ "AudioSource.Stop", "holders.AudioSource.AudioSource:Stop()" },
				{ "AudioSource.Pause", "holders.AudioSource.AudioSource:Pause()" },
				{ "AudioSource.Resume", "holders.AudioSource.AudioSource:Resume()" },
				{ "MeshRenderer.SetMaterial", "d.MeshRenderer:SetMaterial(1, nil)" },
				// M21 (Docs/Decisions/0032-m21-contract.md decision 13).
				{ "SpriteRenderer.SetFrameByName", "holders.SpriteRenderer.SpriteRenderer:SetFrameByName(\"Idle\")" },
				{ "SpriteAnimator.Play", "holders.SpriteAnimator.SpriteAnimator:Play(\"Walk\")" },
				{ "SpriteAnimator.Stop", "holders.SpriteAnimator.SpriteAnimator:Stop()" },
				// M23 (Docs/Decisions/0034-m23-contract.md decision 31).
				{ "Animator.Play", "holders.Animator.Animator:Play(1, nil)" },
				{ "Animator.SetWeight", "holders.Animator.Animator:SetWeight(1, 0.5)" },
				{ "SkinnedMesh.SetMorphWeight", "holders.SkinnedMesh.SkinnedMesh:SetMorphWeight(\"Smile\", 0.5)" },
				// M57 (Docs/Decisions/0077-m57-ik-and-additive-layers.md decision 3I).
				{ "AnimatorIk.SetLimbTarget", "holders.AnimatorIk.AnimatorIk:SetLimbTarget(1, vector.zero)" },
				{ "AnimatorIk.SetLimbWeight", "holders.AnimatorIk.AnimatorIk:SetLimbWeight(1, 0.5)" },
				{ "AnimatorIk.SetLookAt", "holders.AnimatorIk.AnimatorIk:SetLookAt(vector.zero)" },
				// M26 (Docs/Decisions/0037-m26-contract.md decision 26).
				{ "ParticleEmitter.Emit", "holders.ParticleEmitter.ParticleEmitter:Emit(1)" },
				{ "ParticleEmitter.Clear", "holders.ParticleEmitter.ParticleEmitter:Clear()" },
				// M28 (Docs/Decisions/0043-m28-game-services.md decision 5).
				{ "UiText.SetPresentationText", "holders.UiText.UiText:SetPresentationText(\"16.7 ms\")" },
				// M60 (decision 3A).
				{ "UiRawImage.SetPresentationImage", "holders.UiRawImage.UiRawImage:SetPresentationImage(\"Goat\")" },
				// M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 3E).
				{ "SubScene.Load", "holders.SubScene.SubScene:Load()" },
				{ "SubScene.Unload", "holders.SubScene.SubScene:Unload()" },
				// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3I).
				{ "DecalSet.Place", "holders.DecalSet.DecalSet:Place(vector.zero)" },
				{ "DecalSet.Clear", "holders.DecalSet.DecalSet:Clear()" },
				{ "Trail.Clear", "holders.Trail.Trail:Clear()" },
			};

			Test::ScriptTestFixture fixture({ .ConfigureApi = RegisterIdentityProbe });
			fixture.Environment.WindowSize = { 100, 100 };
			REQUIRE(fixture.AddScript(AssetHandle(94), "Assets/Kept.luau", "return Script.Define(\"Kept\", {})"));
			Scene& scene = fixture.GetScene();
			const TypeRegistry& types = fixture.GetTypes();

			const Entity parent = scene.CreateEntity("Parent");
			parent.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(1.0f, 0.0f, 0.0f);
			});
			const Entity doomed = scene.CreateEntity("Doomed", parent);
			doomed.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f, 2.0f, 0.0f);
			});
			doomed.AddTag("Tagged");
			doomed.AddComponent<CameraComponent>();
			MeshRendererComponent renderer;
			renderer.Mesh.SetHandle(BuiltinAssetHandles::CubeMesh);
			doomed.AddComponent<MeshRendererComponent>(renderer);
			ScriptSlot script;
			script.Script.SetHandle(AssetHandle(94));
			doomed.AddComponent<ScriptComponent>(ScriptComponent{ { script } });
			const Entity child = scene.CreateEntity("Child", doomed);
			child.Patch<TransformComponent>([](TransformComponent& transform)
			{
				transform.Translation = glm::vec3(0.0f, 0.0f, 3.0f);
			});
			// One pending holder of each component exposed to scripts, for its proxy fields, its shortcut and its methods.
			std::string prelude = std::format("local d = Probe.Find(\"{}\", 1)\nlocal child = Probe.Find(\"{}\", 1)\nlocal holders = {{}}\n", doomed.GetUUID().ToString(), child.GetUUID().ToString());
			std::vector<const ComponentInfo*> components;
			for (const auto* component : types.GetComponents())
			{
				if (!component->HasFlag(ComponentFlags::ScriptVisible) || component->HasFlag(ComponentFlags::Hidden) || component->HasFlag(ComponentFlags::EntityLevel))
					continue;
				CAPTURE(component->GetName());
				const Entity shared = FindUniqueRequirementHolder(scene, *component);
				const Entity holder = shared.IsValid() ? shared : scene.CreateEntity(component->GetName(), doomed);
				const auto added = AddCoverageComponent(holder, *component, fixture.GetFieldSchemas());
				REQUIRE_MESSAGE(added, (added ? "" : added.error().ToString()));
				prelude += std::format("holders[\"{}\"] = Probe.Find(\"{}\", 1)\n", component->GetName(), holder.GetUUID().ToString());
				components.push_back(component);
			}
			prelude += R"(
local function reads(name, fn)
	local ok, message = pcall(fn)
	if not ok then error(name .. " refused a pending entity: " .. tostring(message)) end
end
local function refuses(name, fn)
	local ok, message = pcall(fn)
	if ok or not string.find(tostring(message), "was destroyed", 1, true) then error(name .. " was not refused: " .. tostring(message)) end
end
)";
			REQUIRE(fixture.Start());

			// The completeness check: every member of Entity and of the component proxies is classified, the classification
			// agrees with its mutation flag, and no check names a member that does not exist.
			std::map<std::string, const ScriptApiMember*, std::less<>> members;
			for (const auto& group : fixture.GetApi().GetTypes())
			{
				if (group.Name != "Entity" && types.FindComponent(group.Name) == nullptr)
					continue;
				for (const auto& member : group.Members)
					members.emplace(group.Name + "." + member.Name, &member);
			}
			const auto findCheck = [](const std::vector<MemberCheck>& checks, std::string_view name)
			{
				return std::ranges::any_of(checks, [name](const MemberCheck& check)
				{
					return check.Member == name;
				});
			};
			for (const auto& [name, member] : members)
			{
				CAPTURE(name);
				if (member->Kind == ScriptApiMemberKind::ProxyField || (member->Kind == ScriptApiMemberKind::Property && member->ComponentTypeIndex.has_value()))
					continue; // every proxy field and shortcut is checked below, from the type registry
				const bool read = findCheck(reads, name) || findCheck(systemReads, name);
				const bool write = findCheck(writes, name);
				if (member->Kind == ScriptApiMemberKind::Property)
				{
					CHECK(read);
					CHECK(write == member->Writable);
				}
				else
				{
					CHECK(read != write);
					CHECK(write == member->Options.Mutates);
				}
			}
			for (const auto* checks : { &reads, &systemReads, &writes })
				for (const auto& check : *checks)
				{
					CAPTURE(check.Member);
					CHECK(members.contains(check.Member));
				}

			scene.DestroyEntity(doomed);
			REQUIRE_FALSE(doomed.IsValid());
			fixture.ExternalMutations.clear();
			const uint64_t revision = scene.GetRevision();

			std::string readSource = prelude;
			for (const auto& check : reads)
				readSource += std::format("reads(\"{}\", function() {} end)\n", check.Member, check.Lua);
			for (const auto* component : components)
			{
				const std::string& name = component->GetName();
				if (!component->HasFlag(ComponentFlags::NoShortcut))
					readSource += std::format("reads(\"Entity.{0}\", function() assert(holders[\"{0}\"][\"{0}\"] ~= nil) end)\n", name);
				for (const auto& field : component->GetFields())
					if (field->GetMeta().Scriptable && !field->GetMeta().Hidden && HasFlag(field->GetMeta().Modes, RunModes::Editor))
						readSource += std::format("reads(\"{0}.{1}\", function() return holders[\"{0}\"]:GetComponent(\"{0}\")[\"{1}\"] end)\n", name, field->GetName());
			}
			for (const auto& check : systemReads)
				readSource += std::format("refuses(\"{}\", function() return {} end)\n", check.Member, check.Lua);
			readSource += "return true\n";
			CheckProxyScript(fixture, readSource);
			CHECK(fixture.ExternalMutations.empty());
			CHECK(scene.GetRevision() == revision);

			std::string writeSource = prelude;
			for (const auto& check : writes)
				writeSource += std::format("refuses(\"{}\", function() {} end)\n", check.Member, check.Lua);
			for (const auto* component : components)
				for (const auto& field : component->GetFields())
					if (field->GetMeta().Scriptable && !field->GetMeta().Hidden && !field->IsReadOnly() && HasFlag(field->GetMeta().Modes, RunModes::Editor))
						writeSource += std::format("refuses(\"{0}.{1}\", function() local c = holders[\"{0}\"]:GetComponent(\"{0}\"); c[\"{1}\"] = c[\"{1}\"] end)\n", component->GetName(), field->GetName());
			writeSource += "return true\n";
			CheckProxyScript(fixture, writeSource);
			CHECK(fixture.ExternalMutations.empty());
			CHECK(scene.GetRevision() == revision);

			// Once flushed, nothing but the identity itself can be read.
			scene.FlushPendingDestroys();
			std::string flushedSource = prelude;
			for (const auto& check : reads)
			{
				if (identityReads.contains(check.Member))
					flushedSource += std::format("reads(\"{}\", function() {} end)\n", check.Member, check.Lua);
				else
					flushedSource += std::format("refuses(\"{}\", function() {} end)\n", check.Member, check.Lua);
			}
			flushedSource += "return true\n";
			CheckProxyScript(fixture, flushedSource);
		}

		TEST_CASE("ScriptProxy: each access re-resolves the component after structural changes")
		{
			Test::ScriptTestFixture fixture;
			REQUIRE(fixture.Start());
			CheckProxyScript(fixture, R"(
local e = Scene.CreateEntity("Owner")
e:AddComponent("MeshRenderer")
local old = e.MeshRenderer
old.Visible = false
for i = 1, 128 do Scene.CreateEntity():AddComponent("MeshRenderer") end
assert(old.Visible == false)
e:RemoveComponent("MeshRenderer")
assert(not pcall(function() return old.Visible end))
e:AddComponent("MeshRenderer")
assert(old.Visible == true)
old.Visible = false
assert(e.MeshRenderer.Visible == false)
return true
)");
		}
		// The native test game's friction NT-05: a game's native components ("Native.<Name>") have no script proxy
		// (Docs/Decisions/0030-m19-contract.md decision 26), so a script's lookup of one fails with NotFound whose hint names
		// native.getComponents instead of suggesting built-in names, even for an entity that holds it; a misspelt built-in
		// name keeps its suggestions.
		TEST_CASE("ScriptProxy: a native component's lookup fails with a hint naming native.getComponents")
		{
			Test::ScriptTestFixture fixture;
			Entity wheel = fixture.GetScene().CreateEntity("Wheel");
			UnknownComponentsComponent preserved;
			preserved.Components.push_back({ .Name = "Native.Spinner", .Version = 1, .Data = VariantValue(Json{ { "Speed", 90 } }) });
			wheel.AddComponent<UnknownComponentsComponent>(std::move(preserved));
			const ScriptEntityIdentity identity{ wheel.GetUUID(), fixture.Generation };

			const auto native = ScriptProxy::GetComponent(fixture, identity, "Native.Spinner");
			REQUIRE_FALSE(native.has_value());
			CHECK(native.error().GetCode() == ErrorCode::NotFound);
			CHECK(native.error().GetHint().contains("native.getComponents"));
			const auto misspelt = ScriptProxy::GetComponent(fixture, identity, "Transfrm");
			REQUIRE_FALSE(misspelt.has_value());
			CHECK(misspelt.error().GetCode() == ErrorCode::NotFound);
			CHECK(misspelt.error().GetHint().contains("Transform"));
			CHECK_FALSE(misspelt.error().GetHint().contains("native.getComponents"));

			REQUIRE(fixture.Start());
			CheckProxyScript(fixture, R"(
local e = Scene.FindByName("Wheel")
for _, lookup in {function() return e:HasComponent("Native.Spinner") end, function() return e:GetComponent("Native.Spinner") end} do
	local ok, message = pcall(lookup)
	assert(not ok and string.find(tostring(message), "native.getComponents", 1, true) ~= nil, tostring(message))
end
return true
)");
		}
		TEST_CASE("ScriptProxy: shortcut eligibility follows reflected flags and entity precedence")
		{
			Test::ScriptTestFixture fixture;
			REQUIRE(fixture.Start());
			CheckProxyScript(fixture, R"(
local e = Scene.CreateEntity("Named")
assert(e.Name == "Named" and type(e.ID) == "string")
assert(e.Transform ~= nil and e.RigidBody == nil)
assert(e:GetComponent("Script") == nil and e:GetScript() == nil)
assert(not pcall(function() return e.Script end))
assert(not pcall(function() return e.Relationship end))
assert(not pcall(function() return e:GetComponent("PrefabLink") end))
assert(not pcall(function() return e:GetComponent("Transfrm") end))
return true
)");
		}
		TEST_CASE("ScriptProxy: reflected writes validate atomically and notify systems")
		{
			Test::ScriptTestFixture fixture;
			const auto entity = fixture.GetScene().CreateEntity("Root");
			REQUIRE(fixture.Start());
			const auto revision = fixture.GetScene().GetRevision();
			CheckProxyScript(fixture, R"(
local e = Scene.FindByName("Root")
assert(not pcall(function() e.Transform.Scale = vector.create(1, 0, 1) end))
assert(e.Transform.Scale == vector.create(1, 1, 1))
return true
)");
			CHECK(fixture.GetScene().GetRevision() == revision);
			CHECK(fixture.ExternalMutations.empty());
			CheckProxyScript(fixture, R"(
local e = Scene.FindByName("Root")
e.Transform.Translation = vector.create(2, 3, 4)
e:AddComponent("Camera")
local c = e.Camera
local old = c.NearClip
assert(not pcall(function() c.NearClip = c.FarClip + 1 end))
assert(c.NearClip == old)
return true
)");
			CHECK(entity.GetComponent<TransformComponent>().Translation == glm::vec3(2, 3, 4));
			CHECK(fixture.GetScene().GetRevision() > revision);
			CHECK(fixture.ExternalMutations.size() == 1);
		}
		TEST_CASE("ScriptProxy: field visibility and run modes govern reads writes and coverage")
		{
			for (const auto mode : { RunModes::Editor, RunModes::Release, RunModes::Dist })
			{
				Test::ScriptTestFixture fixture({ .Mode = mode, .TestMode = true });
				REQUIRE(fixture.Start());
				CheckProxyScript(fixture, R"(
local e = Scene.CreateEntity()
local t = e.Transform
local old = t.Translation
t.Translation = old + vector.create(1, 0, 0)
assert(not pcall(function() t.WorldScale = vector.create(2, 2, 2) end))
return true
)");
				const auto coverage = fixture.GetApi().GetCoverage(mode);
				REQUIRE(coverage);
				bool found = false;
				for (const auto& counter : coverage->Members)
					if (counter.Owner == "Transform" && counter.Member == "Translation")
					{
						found = true;
						CHECK(counter.Reads == 1);
						CHECK(counter.Writes == 1);
						CHECK(counter.RequiresRead);
						CHECK(counter.RequiresWrite);
					}
				CHECK(found);
				for (const auto& group : fixture.GetApi().GetTypes())
					for (const auto& member : group.Members)
						if (member.Kind == ScriptApiMemberKind::ProxyField)
						{
							const auto* info = fixture.GetTypes().GetComponents()[*member.ComponentTypeIndex];
							const auto* field = info->FindField(member.Name);
							REQUIRE(field);
							CHECK(field->GetMeta().Scriptable);
							CHECK_FALSE(field->GetMeta().Hidden);
							CHECK(member.Writable == !field->IsReadOnly());
						}
			}
		}
		TEST_CASE("ScriptProxy: read-only evaluation rejects proxy writes before mutation")
		{
			Test::ScriptTestFixture fixture({ .TestMode = true, .ReadOnly = true });
			const auto entity = fixture.GetScene().CreateEntity("Root");
			REQUIRE(fixture.Start());
			const auto revision = fixture.GetScene().GetRevision();
			CheckProxyScript(fixture, R"(
local t = Scene.FindByName("Root").Transform
assert(t.Translation == vector.zero)
local alias = t
assert(not pcall(function() alias.Translation = vector.one end))
assert(not pcall(function() alias:Translate(vector.one) end))
return true
)");
			CHECK(entity.GetComponent<TransformComponent>().Translation == glm::vec3(0));
			CHECK(fixture.GetScene().GetRevision() == revision);
			CHECK(fixture.ExternalMutations.empty());
			const auto coverage = fixture.GetApi().GetCoverage(RunModes::Editor);
			REQUIRE(coverage);
			for (const auto& counter : coverage->Members)
				if (counter.Owner == "Transform")
					CHECK(counter.Writes == 0);
		}
		TEST_CASE("ScriptProxy: entity equality compares UUID without granting access")
		{
			Test::ScriptTestFixture fixture({ .ConfigureApi = [](ScriptApiRegistry& api) -> Status
			{
				api.Module("Probe", "Identity regression probe.").Function("PreviousGeneration", PushPreviousGeneration, "(entity: Entity) -> Entity", "Copy the identity with the previous generation.", { .Mutates = false });
				return {};
			} });
			fixture.Generation = 2;
			REQUIRE(fixture.AddScript(AssetHandle(86), "Assets/Target.luau", "return Script.Define(\"Target\", {Fields = {Target = Field.Entity()}})"));
			const auto entity = fixture.GetScene().CreateEntity("Same");
			ScriptSlot script;
			script.Script.SetHandle(AssetHandle(86));
			entity.AddComponent<ScriptComponent>(ScriptComponent{ { script } });
			REQUIRE(fixture.Start());
			CheckProxyScript(fixture, R"(
local current = Scene.FindByName("Same")
local old = Probe.PreviousGeneration(current)
assert(old == current and not old:IsValid() and current:IsValid())
assert(not pcall(function() old.Name = "changed" end))
assert(not pcall(function() current:GetComponent("Script").Scripts = {{Script = current:GetComponent("Script").Scripts[1].Script, Fields = {Target = old}, ExecutionOrder = 0}} end))
assert(current:GetComponent("Script").Scripts[1].Fields.Target == nil)
-- The same slot naming the current identity is written: only the stale identity was refused.
current:GetComponent("Script").Scripts = {{Script = current:GetComponent("Script").Scripts[1].Script, Fields = {Target = current}, ExecutionOrder = 0}}
assert(current:GetComponent("Script").Scripts[1].Fields.Target == current)
assert(current.Name == "Same")
return true
)");
		}
		TEST_CASE("ScriptProxy: unrepresentable world poses fail before mutation or invalidation")
		{
			Test::ScriptTestFixture fixture;
			REQUIRE(fixture.Start());
			CheckProxyScript(fixture, R"(
local parent = Scene.CreateEntity("Parent")
parent.Transform.Scale = vector.create(0.0001,0.0001,0.0001)
Scene.CreateEntity("Child", parent)
return true
)");
			fixture.ExternalMutations.clear();
			const auto revision = fixture.GetScene().GetRevision();
			CheckProxyScript(fixture, R"(
local transform = Scene.FindByName("Child").Transform
local huge = vector.create(3e38,0,0)
assert(not pcall(function() transform.WorldPosition = huge end))
assert(not pcall(function() transform:Teleport(huge, Quat.Identity()) end))
assert(transform.Translation == vector.zero)
return true
)");
			CHECK(fixture.ExternalMutations.empty());
			CHECK(fixture.Teleported.empty());
			CHECK(fixture.GetScene().GetRevision() == revision);
		}
		TEST_CASE("ScriptProxy: Script assignments reject Module and TestSuite before structural changes")
		{
			Test::ScriptTestFixture fixture;
			REQUIRE(fixture.AddScript(AssetHandle(91), "Assets/Module.luau", "return {}"));
			REQUIRE(fixture.AddScript(AssetHandle(92), "Assets/Suite.luau", "return Test.Suite(\"Suite\", function() end)"));
			REQUIRE(fixture.AddScript(AssetHandle(93), "Assets/Behaviour.luau", "return Script.Define(\"Behaviour\", {})"));
			const Entity root = fixture.GetScene().CreateEntity("Root");
			REQUIRE(fixture.Start());
			const auto revision = fixture.GetScene().GetRevision();
			CheckProxyScript(fixture, R"(
local entity = Scene.FindByName("Root")
for _, path in {"Assets/Module.luau", "Assets/Suite.luau"} do
	assert(not pcall(function() entity:AddComponent("Script", {Scripts = {{Script = Assets.Load(path), Fields = {}, ExecutionOrder = 0}}}) end))
	assert(not entity:HasComponent("Script"))
end
return true
)");
			CHECK(fixture.GetScene().GetRevision() == revision);
			CHECK(fixture.ExternalMutations.empty());
			for (const char* path : { "Assets/Module.luau", "Assets/Suite.luau" })
			{
				Test::ExpectLog expected(LogLevel::Error, "a Script component requires a Behaviour asset");
				const auto rejected = fixture.Evaluate(std::format("local entity = Scene.FindByName(\"Root\")\nentity:AddComponent(\"Script\", {{Scripts = {{{{Script = Assets.Load(\"{}\"), Fields = {{}}, ExecutionOrder = 0}}}}}})", path));
				CHECK_FALSE(rejected);
				CHECK(expected.GetMatchCount() == 1);
				REQUIRE(fixture.EvaluationFailure.has_value());
				CHECK(fixture.EvaluationFailure->Line == 2);
				CHECK_FALSE(fixture.EvaluationFailure->Script.empty());
				CHECK(fixture.EvaluationFailure->Message.find("Behaviour") != std::string::npos);
				CHECK(fixture.GetScene().GetRevision() == revision);
				CHECK(fixture.ExternalMutations.empty());
			}
			CheckProxyScript(fixture, R"(
local entity = Scene.FindByName("Root")
local behaviour = Assets.Load("Assets/Behaviour.luau")
local script = entity:AddComponent("Script", {Scripts = {{Script = behaviour, Fields = {}, ExecutionOrder = 0}}})
assert(entity:GetScript() ~= nil)
assert(Assets.GetPath(script.Scripts[1].Script) == Assets.GetPath(behaviour))
return true
)");
			fixture.ExternalMutations.clear();
			const auto attachedRevision = fixture.GetScene().GetRevision();
			for (const char* path : { "Assets/Module.luau", "Assets/Suite.luau" })
			{
				Test::ExpectLog expected(LogLevel::Error, "a Script component requires a Behaviour asset");
				const auto rejected = fixture.Evaluate(std::format("local script = Scene.FindByName(\"Root\"):GetComponent(\"Script\")\nscript.Scripts = {{{{Script = Assets.Load(\"{}\"), Fields = {{}}, ExecutionOrder = 0}}}}", path));
				CHECK_FALSE(rejected);
				CHECK(expected.GetMatchCount() == 1);
				REQUIRE(fixture.EvaluationFailure.has_value());
				CHECK(fixture.EvaluationFailure->Line == 2);
				CHECK_FALSE(fixture.EvaluationFailure->Script.empty());
				CHECK(fixture.EvaluationFailure->Message.find("Behaviour") != std::string::npos);
				CHECK(fixture.GetScene().GetRevision() == attachedRevision);
				CHECK(fixture.ExternalMutations.empty());
				CHECK(root.GetComponent<ScriptComponent>().Scripts.front().Script.GetHandle() == AssetHandle(93));
			}
		}

		// M26 (Docs/Decisions/0037-m26-contract.md decision 32): a typed asset field (TypedAssetHandle) takes only assets of
		// its type through a proxy write, as the inspector's picker and the readers do; an Environment assigned to a probe's
		// Data was accepted, and the renderer then reported AssetTypeMismatch and project.validate PROBE_NOT_BAKED.
		TEST_CASE("ScriptProxy: a typed asset field refuses an asset of another type, naming the field and both types")
		{
			Test::ScriptTestFixture fixture;
			fixture.GetAssetManager().Publish(AssetHandle(201), CreateRef<EnvironmentData>(), "Assets/Lighting/Room.hdr");
			fixture.GetAssetManager().Publish(AssetHandle(202), CreateRef<IrradianceVolumeData>(), "Assets/Lighting/Room.irradiance");
			const Entity volume = fixture.GetScene().CreateEntity("Volume");
			volume.AddComponent<IrradianceVolumeComponent>();
			REQUIRE(fixture.Start());
			const auto revision = fixture.GetScene().GetRevision();
			CheckProxyScript(fixture, R"(
local volume = Scene.FindByName("Volume"):GetComponent("IrradianceVolume")
local ok, message = pcall(function() volume.Data = Assets.Load("Assets/Lighting/Room.hdr") end)
assert(not ok)
message = tostring(message)
assert(string.find(message, "IrradianceVolume.Data", 1, true) ~= nil, message)
assert(string.find(message, "Environment", 1, true) ~= nil, message)
assert(volume.Data == nil)
return true
)");
			CHECK(fixture.GetScene().GetRevision() == revision);
			CHECK(fixture.ExternalMutations.empty());
			CHECK_FALSE(volume.GetComponent<IrradianceVolumeComponent>().Data.GetHandle().IsValid());

			// An asset of the field's type, and null, are written as before.
			CheckProxyScript(fixture, R"(
local volume = Scene.FindByName("Volume"):GetComponent("IrradianceVolume")
volume.Data = Assets.Load("Assets/Lighting/Room.irradiance")
assert(Assets.GetPath(volume.Data) == "Assets/Lighting/Room.irradiance")
return true
)");
			CHECK(volume.GetComponent<IrradianceVolumeComponent>().Data.GetHandle() == AssetHandle(202));
			CheckProxyScript(fixture, R"(
local volume = Scene.FindByName("Volume"):GetComponent("IrradianceVolume")
volume.Data = nil
return volume.Data == nil
)");
		}

		// ScriptProxy.h (W26.2's review): a handle the asset service does not know is left to the readers and project.validate,
		// as before the check, so a script may still copy one between typed fields.
		TEST_CASE("ScriptProxy: a typed asset field still takes a handle the asset service does not know")
		{
			Test::ScriptTestFixture fixture;
			const Entity source = fixture.GetScene().CreateEntity("Source");
			source.AddComponent<IrradianceVolumeComponent>().Data = TypedAssetHandle<AssetType::IrradianceVolume>(AssetHandle(0x5ca1ab1e00000001ull));
			const Entity target = fixture.GetScene().CreateEntity("Target");
			target.AddComponent<IrradianceVolumeComponent>();
			REQUIRE(fixture.Start());
			CHECK(fixture.GetAssetManager().GetAssetType(AssetHandle(0x5ca1ab1e00000001ull)) == AssetType::None);
			CheckProxyScript(fixture, R"(
local unknown = Scene.FindByName("Source"):GetComponent("IrradianceVolume").Data
assert(unknown ~= nil)
local volume = Scene.FindByName("Target"):GetComponent("IrradianceVolume")
volume.Data = unknown
return volume.Data == unknown
)");
			CHECK(target.GetComponent<IrradianceVolumeComponent>().Data.GetHandle() == AssetHandle(0x5ca1ab1e00000001ull));
		}

		TEST_CASE("ScriptProxy: an asset reference inside an array of structs is checked against its member's type")
		{
			Test::ScriptTestFixture fixture;
			fixture.GetAssetManager().Publish(AssetHandle(201), CreateRef<EnvironmentData>(), "Assets/Lighting/Room.hdr");
			fixture.GetAssetManager().Publish(AssetHandle(203), CreateRef<TextureData>(), "Assets/Textures/Grass.png");
			const Entity ground = fixture.GetScene().CreateEntity("Ground");
			ground.AddComponent<TerrainComponent>().Layers.resize(2);
			REQUIRE(fixture.Start());
			const auto revision = fixture.GetScene().GetRevision();
			CheckProxyScript(fixture, R"(
local terrain = Scene.FindByName("Ground"):GetComponent("Terrain")
local layers = terrain.Layers
layers[2].BaseColorMap = Assets.Load("Assets/Lighting/Room.hdr")
local ok, message = pcall(function() terrain.Layers = layers end)
assert(not ok)
message = tostring(message)
assert(string.find(message, "Terrain.Layers[2].BaseColorMap", 1, true) ~= nil, message)
assert(string.find(message, "Texture", 1, true) ~= nil, message)
assert(string.find(message, "Environment", 1, true) ~= nil, message)
assert(terrain.Layers[2].BaseColorMap == nil)
return true
)");
			CHECK(fixture.GetScene().GetRevision() == revision);
			CHECK(fixture.ExternalMutations.empty());
			CheckProxyScript(fixture, R"(
local terrain = Scene.FindByName("Ground"):GetComponent("Terrain")
local layers = terrain.Layers
layers[2].BaseColorMap = Assets.Load("Assets/Textures/Grass.png")
terrain.Layers = layers
return Assets.GetPath(terrain.Layers[2].BaseColorMap) == "Assets/Textures/Grass.png"
)");
			CHECK(ground.GetComponent<TerrainComponent>().Layers[1].BaseColorMap.GetHandle() == AssetHandle(203));
		}

		TEST_CASE("ScriptProxy: AddComponent's initial values refuse an asset of another type before the component is added")
		{
			Test::ScriptTestFixture fixture;
			fixture.GetAssetManager().Publish(AssetHandle(201), CreateRef<EnvironmentData>(), "Assets/Lighting/Room.hdr");
			const Entity probe = fixture.GetScene().CreateEntity("Probe");
			REQUIRE(fixture.Start());
			const auto revision = fixture.GetScene().GetRevision();
			CheckProxyScript(fixture, R"(
local probe = Scene.FindByName("Probe")
local ok, message = pcall(function() probe:AddComponent("IrradianceVolume", {Data = Assets.Load("Assets/Lighting/Room.hdr")}) end)
assert(not ok)
message = tostring(message)
assert(string.find(message, "IrradianceVolume.Data", 1, true) ~= nil, message)
assert(string.find(message, "Environment", 1, true) ~= nil, message)
assert(not probe:HasComponent("IrradianceVolume"))
-- A reflection probe's Data is an Environment.
local reflection = probe:AddComponent("ReflectionProbe", {Data = Assets.Load("Assets/Lighting/Room.hdr")})
return Assets.GetPath(reflection.Data) == "Assets/Lighting/Room.hdr"
)");
			CHECK_FALSE(probe.HasComponent<IrradianceVolumeComponent>());
			CHECK(fixture.GetScene().GetRevision() != revision);
		}
	}

}
