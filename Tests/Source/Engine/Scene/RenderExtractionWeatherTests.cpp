#include "TestsPCH.h"

#include "Engine/Scene/RenderExtraction.h"

#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/ParticleEmitterComponent.h"
#include "Engine/Scene/Components/ParticleLookComponent.h"
#include "Engine/Scene/Components/ParticleStateComponent.h"
#include "Engine/Scene/Components/WeatherComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Support/SceneTestFixture.h"

#include <glm/glm.hpp>

#include <string_view>

// M61's extraction (Docs/Decisions/0082-m61-weather.md decisions 3C and 3G): the scene's Weather in the snapshot and a Lit look's
// emitter item. Its own file, since RenderExtractionTests.cpp is at MSVC's section limit.

namespace Engine {

	TEST_SUITE("Scene")
	{
		TEST_CASE("RenderExtraction: a scene's Weather reaches the snapshot at the request's time, and a Lit look's emitter carries its lighting")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			scene.CreateEntity("Camera").AddComponent<CameraComponent>(CameraComponent{ .Primary = true });

			// Without a Weather the snapshot's is disabled, at its defaults.
			{
				const Result<RenderSnapshot> bare = ExtractRenderSnapshot(scene, { .Width = 8, .Height = 8, .SimulationTime = 3.0 });
				REQUIRE_MESSAGE(bare.has_value(), bare.error().ToString());
				CHECK(bare->Weather == RenderWeather{});
			}

			// The Weather's fields as they are, at the request's time, with its entity. A disabled one, and a second one of a
			// higher UUID, are not taken.
			const WeatherComponent storm{ .Precipitation = WeatherPrecipitation::Snow,
				.Rate = 0.75f,
				.Area = 40.0f,
				.FallSpeed = 1.5f,
				.DropLength = 0.2f,
				.DropWidth = 0.03f,
				.Color = glm::vec4(0.9f, 0.95f, 1.0f, 0.5f),
				.Splashes = false,
				.SplashSize = 0.4f,
				.Wetness = 0.6f,
				.Seed = 77 };
			Entity weather = scene.CreateEntityWithID(UUID(0x100), "Weather");
			weather.AddComponent<WeatherComponent>(storm);
			Entity later = scene.CreateEntityWithID(UUID(0x200), "Later");
			later.AddComponent<WeatherComponent>(WeatherComponent{ .Wetness = 1.0f });
			Entity off = scene.CreateEntityWithID(UUID(0x50), "Off");
			off.AddComponent<WeatherComponent>(WeatherComponent{ .Wetness = 0.1f });
			off.SetActive(false);

			// Two emitters: a default look (Unlit) and a Lit one with an anisotropy.
			const auto addEmitter = [&scene](std::string_view name, const ParticleLookComponent& look)
			{
				Entity entity = scene.CreateEntity(name);
				entity.AddComponent<ParticleEmitterComponent>();
				entity.AddComponent<ParticleLookComponent>(look);
				static_cast<void>(entity.AddComponent<ParticleStateComponent>());
				return entity;
			};
			const Entity unlit = addEmitter("Unlit", ParticleLookComponent{});
			const Entity lit = addEmitter("Lit", ParticleLookComponent{ .Lighting = ParticleLighting::Lit, .Anisotropy = -0.4f });
			TransformSystem::Update(scene);

			const Result<RenderSnapshot> snapshot = ExtractRenderSnapshot(scene, { .Width = 8, .Height = 8, .SimulationTime = 1234.5 });
			REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
			const RenderWeather& extracted = snapshot->Weather;
			CHECK(extracted.Enabled);
			CHECK(extracted.Entity == weather.GetUUID());
			CHECK(extracted.Precipitation == RenderPrecipitation::Snow);
			CHECK(extracted.Rate == storm.Rate);
			CHECK(extracted.Area == storm.Area);
			CHECK(extracted.FallSpeed == storm.FallSpeed);
			CHECK(extracted.DropLength == storm.DropLength);
			CHECK(extracted.DropWidth == storm.DropWidth);
			CHECK(extracted.Color == storm.Color);
			CHECK(extracted.Splashes == storm.Splashes);
			CHECK(extracted.SplashSize == storm.SplashSize);
			CHECK(extracted.Wetness == storm.Wetness);
			CHECK(extracted.Seed == storm.Seed);
			CHECK(extracted.Time == 1234.5);

			REQUIRE(snapshot->ParticleEmitters.size() == 2);
			for (const ParticleEmitterItem& item : snapshot->ParticleEmitters)
			{
				if (item.Entity == unlit.GetUUID())
				{
					CHECK_FALSE(item.Lit);
					CHECK(item.Anisotropy == 0.0f);
				}
				else
				{
					CHECK(item.Entity == lit.GetUUID());
					CHECK(item.Lit);
					CHECK(item.Anisotropy == -0.4f);
				}
			}

			// An edit-time extraction takes time 0 by default, and every precipitation value maps.
			weather.Patch<WeatherComponent>([](WeatherComponent& component)
			{
				component.Precipitation = WeatherPrecipitation::None;
			});
			const Result<RenderSnapshot> edit = ExtractRenderSnapshot(scene, { .Width = 8, .Height = 8 });
			REQUIRE(edit.has_value());
			CHECK(edit->Weather.Time == 0.0);
			CHECK(edit->Weather.Precipitation == RenderPrecipitation::None);
			weather.Patch<WeatherComponent>([](WeatherComponent& component)
			{
				component.Precipitation = WeatherPrecipitation::Rain;
			});
			const Result<RenderSnapshot> rain = ExtractRenderSnapshot(scene, { .Width = 8, .Height = 8 });
			REQUIRE(rain.has_value());
			CHECK(rain->Weather.Precipitation == RenderPrecipitation::Rain);
		}
	}

}
