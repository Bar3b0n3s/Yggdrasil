#include "TestsPCH.h"

#include "Engine/Core/Random.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Reflection/ValidationContext.h"
#include "Engine/Scene/Components/BuiltinComponents.h"
#include "Support/SceneTestFixture.h"

#include <cstddef>
#include <string_view>

// The Particles category (M26, C26.1, C-PART; Docs/Decisions/0037-m26-contract.md decision 4): the ParticleEmitter, and
// M33's ParticleLook after it (Docs/Decisions/0048-m33-particle-look.md decision 1).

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
			// (Docs/Decisions/0080-m59-decals-and-trails.md decision 3A): the Trail follows the look, last in the category, so the
			// Probes' IrradianceVolume follows the Trail.
			const ComponentInfo& trail = RequireParticlesComponent(*registry, "Trail");
			CHECK(look.GetIndex() == emitter.GetIndex() + 1);
			CHECK(trail.GetIndex() == look.GetIndex() + 1);
			CHECK(trail.GetCategory() == "Particles");
			CHECK(volume.GetIndex() == trail.GetIndex() + 1);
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
	}

}
