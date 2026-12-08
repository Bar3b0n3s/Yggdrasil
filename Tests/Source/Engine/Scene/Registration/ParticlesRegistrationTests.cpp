#include "TestsPCH.h"

#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Random.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Reflection/ValidationContext.h"
#include "Engine/Scene/ComponentAccess.h"
#include "Engine/Scene/Components/BuiltinComponents.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Support/SceneTestFixture.h"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

// The Particles category (M26, C26.1, C-PART; Docs/Decisions/0037-m26-contract.md decision 4): the ParticleEmitter, and
// M33's ParticleLook after it (Docs/Decisions/0048-m33-particle-look.md decision 1), with M61's Lighting and Anisotropy; then
// M61's ParticleWorld (Docs/Decisions/0082-m61-weather.md decision 3A).

namespace Engine {

	namespace {

		const ComponentInfo& RequireParticlesComponent(const TypeRegistry& registry, std::string_view name)
		{
			const ComponentInfo* info = registry.FindComponent(name);
			REQUIRE_MESSAGE(info != nullptr, name);
			return *info;
		}

		size_t CountParticlesErrors(const TypeRegistry& registry, const ComponentInfo& info, const void* component)
		{
			ResolveContext resolve;
			resolve.Registry = &registry;
			ValidationContext context;
			info.Validate(component, resolve, context);
			return context.GetErrorCount();
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("ParticlesRegistration: the ParticleEmitter is registered after Animation, requiring Transform")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const ComponentInfo& skinned = RequireParticlesComponent(*registry, "SkinnedMesh");
			const ComponentInfo& emitter = RequireParticlesComponent(*registry, "ParticleEmitter");
			// ADR 0028's phase-3 ledger: M26's categories after Animation, Particles first; M24 adds none, so the relative order
			// only.
			CHECK(emitter.GetIndex() > skinned.GetIndex());
			CHECK(emitter.GetCategory() == "Particles");
			CHECK(emitter.GetVersion() == 1);
			REQUIRE(emitter.GetRequires().size() == 1);
			CHECK(emitter.GetRequires()[0] == registry->FindComponent("Transform"));
			CHECK(emitter.GetExcludes().empty());
			CHECK(emitter.FindField("Texture")->GetMeta().AssetFilter == "Texture");
			REQUIRE(emitter.FindField("ColorOverLife") != nullptr);
			CHECK(emitter.FindField("ColorOverLife")->GetKind() == FieldType::Array);
			CHECK(emitter.FindField("Shape")->GetKind() == FieldType::Enum);
			CHECK(emitter.FindField("Lifetime")->GetKind() == FieldType::Vec2);
			REQUIRE(registry->FindStruct("ParticleColorKey") != nullptr);
			REQUIRE(registry->FindStruct("ParticleSizeKey") != nullptr);
		}

		TEST_CASE("ParticlesRegistration: an emitter's ranges are ordered, its burst within its cap and its curves short and ascending")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const ComponentInfo& info = RequireParticlesComponent(*registry, "ParticleEmitter");
			ParticleEmitterComponent emitter;
			CHECK(CountParticlesErrors(*registry, info, &emitter) == 0);
			emitter.Lifetime = glm::vec2(3.0f, 2.0f);
			CHECK(CountParticlesErrors(*registry, info, &emitter) == 1);
			emitter.Lifetime = glm::vec2(1.0f, 2.0f);
			emitter.Burst = emitter.MaxParticles + 1;
			CHECK(CountParticlesErrors(*registry, info, &emitter) == 1);
			emitter.Burst = 0;
			emitter.ColorOverLife = { { .Time = 0.5f }, { .Time = 0.25f } };
			CHECK(CountParticlesErrors(*registry, info, &emitter) == 1);
			emitter.ColorOverLife.assign(MaxParticleCurveKeys + 1, ParticleColorKey{});
			CHECK(CountParticlesErrors(*registry, info, &emitter) == 1);
			emitter.ColorOverLife.clear();
			emitter.SizeOverLife = { { .Time = 0.0f, .Size = 1.0f }, { .Time = 1.0f, .Size = 0.0f } };
			CHECK(CountParticlesErrors(*registry, info, &emitter) == 0);
		}

		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3A; the W59.1 review's finding 8): a trail's two key lists
		// follow the emitter's curve rule and its SurfaceNormal is not zero; Generate sorts and trims the keys and turns a zero
		// normal up.
		TEST_CASE("ParticlesRegistration: a trail's keys are short and ascending and its surface normal is not zero")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const ComponentInfo& info = RequireParticlesComponent(*registry, "Trail");
			TrailComponent trail;
			CHECK(CountParticlesErrors(*registry, info, &trail) == 0);
			trail.WidthKeys = { { .Time = 0.5f }, { .Time = 0.25f } };
			CHECK(CountParticlesErrors(*registry, info, &trail) == 1);
			trail.WidthKeys.assign(MaxParticleCurveKeys + 1, ParticleSizeKey{});
			CHECK(CountParticlesErrors(*registry, info, &trail) == 1);
			trail.WidthKeys.clear();
			trail.ColorKeys = { { .Time = 1.0f }, { .Time = 0.0f } };
			CHECK(CountParticlesErrors(*registry, info, &trail) == 1);
			trail.ColorKeys.clear();
			trail.SurfaceNormal = glm::vec3(0.0f);
			CHECK(CountParticlesErrors(*registry, info, &trail) == 1);

			trail.WidthKeys = { { .Time = 0.75f, .Size = 2.0f }, { .Time = 0.25f, .Size = 1.0f } };
			trail.ColorKeys.assign(MaxParticleCurveKeys + 2, ParticleColorKey{});
			CHECK(CountParticlesErrors(*registry, info, &trail) == 3);
			Random random(7);
			info.Generate(&trail, random);
			REQUIRE(trail.WidthKeys.size() == 2);
			CHECK(trail.WidthKeys[0].Time == 0.25f);
			CHECK(trail.WidthKeys[0].Size == 1.0f);
			CHECK(trail.WidthKeys[1].Time == 0.75f);
			CHECK(trail.ColorKeys.size() == MaxParticleCurveKeys);
			CHECK(trail.SurfaceNormal == glm::vec3(0.0f, 1.0f, 0.0f));
			CHECK(CountParticlesErrors(*registry, info, &trail) == 0);
		}

		TEST_CASE("ParticlesRegistration: the ParticleLook follows the ParticleEmitter in Particles, requiring it")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const ComponentInfo& emitter = RequireParticlesComponent(*registry, "ParticleEmitter");
			const ComponentInfo& look = RequireParticlesComponent(*registry, "ParticleLook");
			const ComponentInfo& volume = RequireParticlesComponent(*registry, "IrradianceVolume");
			// ADR 0042's phase-5 ledger: appended to the Particles category, right after the emitter, before M26's Probes. M59
			// (Docs/Decisions/0080-m59-decals-and-trails.md decision 3A): the Trail follows the look; M61's ParticleWorld
			// (Docs/Decisions/0082-m61-weather.md decision 3A) follows the Trail, last in the category, so the Probes'
			// IrradianceVolume follows it (ADR 0060's phase 11 ledger, amended in place at the landing).
			const ComponentInfo& trail = RequireParticlesComponent(*registry, "Trail");
			const ComponentInfo& world = RequireParticlesComponent(*registry, "ParticleWorld");
			CHECK(look.GetIndex() == emitter.GetIndex() + 1);
			CHECK(trail.GetIndex() == look.GetIndex() + 1);
			CHECK(world.GetIndex() == trail.GetIndex() + 1);
			CHECK(trail.GetCategory() == "Particles");
			CHECK(world.GetCategory() == "Particles");
			CHECK(volume.GetIndex() == world.GetIndex() + 1);
			CHECK(look.GetCategory() == "Particles");
			CHECK(look.GetVersion() == 1);
			REQUIRE(look.GetRequires().size() == 1);
			CHECK(look.GetRequires()[0] == &emitter);
			CHECK(look.GetExcludes().empty());
			CHECK(look.FindField("SpriteSheet")->GetMeta().AssetFilter == "SpriteSheet");
			CHECK(look.FindField("FrameMode")->GetKind() == FieldType::Enum);
			CHECK(look.FindField("Alignment")->GetKind() == FieldType::Enum);
			CHECK(look.FindField("StartRotation")->GetKind() == FieldType::Vec2);
			CHECK(look.FindField("Spin")->GetKind() == FieldType::Vec2);
			REQUIRE(registry->FindEnum("ParticleFrameMode") != nullptr);
			REQUIRE(registry->FindEnum("ParticleAlignment") != nullptr);
		}

		TEST_CASE("ParticlesRegistration: a look's angle and spin are ranges whose minimum does not exceed their maximum")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const ComponentInfo& info = RequireParticlesComponent(*registry, "ParticleLook");
			ParticleLookComponent look;
			CHECK(CountParticlesErrors(*registry, info, &look) == 0);
			look.StartRotation = glm::vec2(-45.0f, 45.0f);
			look.Spin = glm::vec2(-90.0f, 180.0f);
			CHECK(CountParticlesErrors(*registry, info, &look) == 0);
			look.StartRotation = glm::vec2(45.0f, -45.0f);
			CHECK(CountParticlesErrors(*registry, info, &look) == 1);
			look.Spin = glm::vec2(10.0f, 5.0f);
			CHECK(CountParticlesErrors(*registry, info, &look) == 2);
		}

		// M61 (decision 3A; ADR 0060's phase 11 ledger: after the ParticleLook and M59's Trail, the category's last).
		TEST_CASE("ParticlesRegistration: the ParticleWorld follows the ParticleLook in Particles, requiring the ParticleEmitter")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const ComponentInfo& emitter = RequireParticlesComponent(*registry, "ParticleEmitter");
			const ComponentInfo& look = RequireParticlesComponent(*registry, "ParticleLook");
			const ComponentInfo& world = RequireParticlesComponent(*registry, "ParticleWorld");
			CHECK(world.GetIndex() > look.GetIndex());
			CHECK(world.GetCategory() == "Particles");
			CHECK(world.GetVersion() == 1);
			CHECK(world.GetFlags() == ComponentFlags::Default);
			REQUIRE(world.GetRequires().size() == 1);
			CHECK(world.GetRequires()[0] == &emitter);
			CHECK(world.GetExcludes().empty());
			const auto kind = [&world](std::string_view field, FieldType expected)
			{
				INFO(std::string(field));
				const FieldInfo* info = world.FindField(field);
				REQUIRE(info != nullptr);
				CHECK(info->GetKind() == expected);
			};
			kind("CollideTerrain", FieldType::Bool);
			kind("CollideWater", FieldType::Bool);
			kind("CollidePlane", FieldType::Bool);
			kind("Response", FieldType::Enum);
			kind("SubEmitter", FieldType::EntityRef);
			const auto range = [&world](std::string_view field, double min, double max)
			{
				INFO(std::string(field));
				const FieldInfo* info = world.FindField(field);
				REQUIRE(info != nullptr);
				CHECK(info->GetMeta().Min == min);
				CHECK(info->GetMeta().Max == max);
			};
			range("PlaneHeight", -100000.0, 100000.0);
			range("Bounce", 0.0, 1.0);
			range("Friction", 0.0, 1.0);
			range("SubEmitCount", 1.0, 64.0);
			range("WindInfluence", 0.0, 10.0);
			const EnumInfo* response = registry->FindEnum("ParticleCollisionResponse");
			REQUIRE(response != nullptr);
			CHECK(response->GetEntries().size() == 2);
			const ParticleWorldComponent defaults;
			CHECK(defaults.CollideTerrain);
			CHECK(defaults.CollideWater);
			CHECK_FALSE(defaults.CollidePlane);
			CHECK(defaults.Response == ParticleCollisionResponse::Kill);
			CHECK_FALSE(defaults.SubEmitter.IsValid());
			CHECK(defaults.WindInfluence == 0.0f);
		}

		// M61 (decision 3A, the lead's decision): Lighting and Anisotropy are appended at version 1 with no migration, Unlit and 0
		// by default, so a default look draws as none (M33's rule) and a look written before 0.12.0 reads as Unlit.
		TEST_CASE("ParticlesRegistration: a ParticleLook is Unlit by default, so a default look draws as none and a scene from before loads unchanged")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			const ComponentInfo& look = RequireParticlesComponent(*registry, "ParticleLook");
			CHECK(look.GetVersion() == 1);
			REQUIRE(look.FindField("Lighting") != nullptr);
			CHECK(look.FindField("Lighting")->GetKind() == FieldType::Enum);
			REQUIRE(look.FindField("Anisotropy") != nullptr);
			CHECK(look.FindField("Anisotropy")->GetMeta().Min == -static_cast<double>(0.9f));
			CHECK(look.FindField("Anisotropy")->GetMeta().Max == static_cast<double>(0.9f));
			// Appended after M33's Intensity, the last two fields.
			const auto fields = look.GetFields();
			REQUIRE(fields.size() >= 3);
			CHECK(fields[fields.size() - 3]->GetName() == "Intensity");
			CHECK(fields[fields.size() - 2]->GetName() == "Lighting");
			CHECK(fields.back()->GetName() == "Anisotropy");
			const EnumInfo* lighting = registry->FindEnum("ParticleLighting");
			REQUIRE(lighting != nullptr);
			CHECK(lighting->GetEntries().size() == 2);
			const ParticleLookComponent defaults;
			CHECK(defaults.Lighting == ParticleLighting::Unlit);
			CHECK(defaults.Anisotropy == 0.0f);

			// A look written before M61, without the two fields, loads through their defaults: Unlit, 0.
			Test::SceneTestFixture fixture;
			Entity entity = fixture.GetScene().CreateEntity("Spray");
			entity.AddComponent<ParticleEmitterComponent>();
			const Result<Json> old = JsonReader::Parse(R"({"Intensity": 2.5, "SoftDistance": 0.5})");
			REQUIRE(old.has_value());
			REQUIRE(ComponentAccess::AddComponent(entity, "ParticleLook", &*old).has_value());
			const ParticleLookComponent& loaded = entity.GetComponent<ParticleLookComponent>();
			CHECK(loaded.Lighting == ParticleLighting::Unlit);
			CHECK(loaded.Anisotropy == 0.0f);
			CHECK(loaded.Intensity == 2.5f);
		}
	}

}
