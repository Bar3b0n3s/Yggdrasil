#include "TestsPCH.h"

#include "Engine/Scene/RenderExtraction.h"

#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/FogComponent.h"
#include "Engine/Scene/Components/VolumetricFogComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Support/SceneTestFixture.h"

#include <array>
#include <utility>

// M64's extraction (Docs/Decisions/0086-m64-volumetric-light.md decision 3B): the VolumetricFog of the entity whose Fog the
// view takes, in the snapshot. Its own file, since RenderExtractionTests.cpp is at MSVC's section limit.

namespace Engine {

	namespace {

		Result<RenderSnapshot> ExtractVolumetricFogSnapshot(Scene& scene)
		{
			static_cast<void>(TransformSystem::Update(scene));
			return ExtractRenderSnapshot(scene, { .Width = 8, .Height = 8 });
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("RenderExtraction: a scene's VolumetricFog reaches the snapshot with the Fog that holds it")
		{
			Test::SceneTestFixture fixture;
			Scene& scene = fixture.GetScene();
			scene.CreateEntity("Camera").AddComponent<CameraComponent>(CameraComponent{ .Primary = true });

			// Without a Fog, and with a Fog alone, the snapshot's volume is disabled, at its defaults.
			{
				const Result<RenderSnapshot> bare = ExtractVolumetricFogSnapshot(scene);
				REQUIRE_MESSAGE(bare.has_value(), bare.error().ToString());
				CHECK(bare->VolumetricFog == RenderVolumetricFog{});
			}
			Entity mist = scene.CreateEntity("Mist");
			mist.AddComponent<FogComponent>(FogComponent{ .Density = 0.05f });
			{
				const Result<RenderSnapshot> fogOnly = ExtractVolumetricFogSnapshot(scene);
				REQUIRE_MESSAGE(fogOnly.has_value(), fogOnly.error().ToString());
				CHECK(fogOnly->Fog.Enabled);
				CHECK(fogOnly->VolumetricFog == RenderVolumetricFog{});
			}

			// The Fog's entity's VolumetricFog, its fields as they are.
			const VolumetricFogComponent beam{ .Quality = VolumetricFogQuality::Low,
				.MaxDistance = 320.0f,
				.Scattering = 0.6f,
				.Anisotropy = -0.25f,
				.SunIntensity = 3.0f,
				.LightIntensity = 7.5f };
			mist.AddComponent<VolumetricFogComponent>(beam);
			{
				const Result<RenderSnapshot> snapshot = ExtractVolumetricFogSnapshot(scene);
				REQUIRE_MESSAGE(snapshot.has_value(), snapshot.error().ToString());
				const RenderVolumetricFog expected{ .Enabled = true,
					.Quality = RenderVolumetricFogQuality::Low,
					.MaxDistance = 320.0f,
					.Scattering = 0.6f,
					.Anisotropy = -0.25f,
					.SunIntensity = 3.0f,
					.LightIntensity = 7.5f };
				CHECK(snapshot->VolumetricFog == expected);
				const std::array<std::pair<VolumetricFogQuality, RenderVolumetricFogQuality>, 3> others = {
					std::pair{ VolumetricFogQuality::Medium, RenderVolumetricFogQuality::Medium },
					std::pair{ VolumetricFogQuality::High, RenderVolumetricFogQuality::High },
					std::pair{ VolumetricFogQuality::Ultra, RenderVolumetricFogQuality::Ultra } // M66
				};
				for (const auto& [quality, expectedQuality] : others)
				{
					mist.GetComponent<VolumetricFogComponent>().Quality = quality;
					const Result<RenderSnapshot> other = ExtractVolumetricFogSnapshot(scene);
					REQUIRE(other.has_value());
					CHECK(other->VolumetricFog.Quality == expectedQuality);
				}
			}

			// A disabled entity's Fog and volume are not taken.
			mist.SetActive(false);
			{
				const Result<RenderSnapshot> disabled = ExtractVolumetricFogSnapshot(scene);
				REQUIRE(disabled.has_value());
				CHECK_FALSE(disabled->Fog.Enabled);
				CHECK_FALSE(disabled->VolumetricFog.Enabled);
			}

			// One entity drives both: with an earlier Fog without a volume (a hand-edited file's duplicate), the view takes that
			// Fog and no volume.
			mist.SetActive(true);
			Test::SceneTestFixture other;
			Scene& two = other.GetScene();
			two.CreateEntity("Camera").AddComponent<CameraComponent>(CameraComponent{ .Primary = true });
			two.CreateEntity("Plain").AddComponent<FogComponent>(FogComponent{ .Density = 0.01f });
			Entity lit = two.CreateEntity("Lit");
			lit.AddComponent<FogComponent>(FogComponent{ .Density = 0.2f });
			lit.AddComponent<VolumetricFogComponent>(beam);
			const Result<RenderSnapshot> first = ExtractVolumetricFogSnapshot(two);
			REQUIRE(first.has_value());
			CHECK(first->Fog.Density == 0.01f);
			CHECK_FALSE(first->VolumetricFog.Enabled);
		}
	}

}
