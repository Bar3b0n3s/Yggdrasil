#include "TestsPCH.h"

#include "Engine/Renderer/RenderPassDeclaration.h"

#include "Engine/Core/Profiler.h"
#include "Engine/Graphics/GpuResourceTracker.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/Image.h"
#include "Engine/Renderer/BloomPass.h"
#include "Engine/Renderer/BrdfLut.h"
#include "Engine/Renderer/DecalPass.h"
#include "Engine/Renderer/DebugRenderer.h"
#include "Engine/Renderer/DepthOfFieldPass.h"
#include "Engine/Renderer/DepthPyramidPass.h"
#include "Engine/Renderer/FxaaPass.h"
#include "Engine/Renderer/GtaoPass.h"
#include "Engine/Renderer/LightClusterPass.h"
#include "Engine/Renderer/Lights2DPass.h"
#include "Engine/Renderer/ParticlePass.h"
#include "Engine/Renderer/PrecipitationPass.h"
#include "Engine/Renderer/Private/SceneRendererIntegrationFixture.h"
#include "Engine/Renderer/QuadBatcher.h"
#include "Engine/Renderer/RenderStage.h"
#include "Engine/Renderer/SceneRenderer.h"
#include "Engine/Renderer/SelectionPass.h"
#include "Engine/Renderer/ShadowPass.h"
#include "Engine/Renderer/SkinningPass.h"
#include "Engine/Renderer/SkyLighting.h"
#include "Engine/Renderer/SkyPass.h"
#include "Engine/Renderer/SkyboxPass.h"
#include "Engine/Renderer/TerrainPass.h"
#include "Engine/Renderer/TextRenderer.h"
#include "Engine/Renderer/TonemapPass.h"
#include "Engine/Renderer/UpscalePass.h"
#include "Engine/Renderer/VolumetricFogPass.h"
#include "Engine/Renderer/WaterPass.h"
#include "Shared/UiMaskConstants.h"
#include "Support/HeadlessGpuFixture.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The pass declarations and the stages of the scene renderer (M18, C18.1, R-PASS; Docs/Decisions/0029-m18-contract.md
// decisions 1 and 2): the table's invariants and the frozen stats order, the one creation entry, CreatePipelines, the
// declared startup count and the stage boundaries every Render passes.

namespace Engine {

	namespace {

		// The PipelineCount of the declaration named `name`; fails the test case when there is none.
		uint32_t GetDeclaredPipelineCountOf(std::string_view name)
		{
			const auto found = std::find_if(ScenePassDeclarations.begin(), ScenePassDeclarations.end(), [name](const RenderPassDeclaration& declaration)
			{
				return declaration.Name == name;
			});
			REQUIRE_MESSAGE(found != ScenePassDeclarations.end(), name);
			return found->PipelineCount;
		}

		// The CPU profiler zones of `zones` named "Stage:...", in timeline order.
		std::vector<std::string> GetCpuStageZoneNames(const std::vector<ProfileZone>& zones)
		{
			std::vector<std::string> names;
			for (const ProfileZone& zone : zones)
			{
				if (zone.ThreadIndex != Profiler::GpuThreadIndex && zone.Name.starts_with("Stage:"))
					names.emplace_back(zone.Name);
			}
			return names;
		}

	}

	TEST_SUITE("Renderer")
	{
		TEST_CASE("RenderStage: every stage has its name, in order")
		{
			constexpr std::array<std::string_view, RenderStageCount> Names = { "Prepare", "Deform", "Shadows", "DepthNormal", "Ambient", "Forward",
				"Sprites", "HdrPost", "Tonemap", "LdrPost", "SceneOverlay", "Output", "EditorOverlay" };
			for (uint32_t index = 0; index < RenderStageCount; ++index)
				CHECK(RenderStageToString(static_cast<RenderStage>(index)) == Names[index]);
		}

		TEST_CASE("RenderPassDeclarations: the declarations are in stage order and name every stats row once")
		{
			std::set<std::string_view> names;
			std::set<std::string_view> rows;
			for (size_t index = 0; index < ScenePassDeclarations.size(); ++index)
			{
				const RenderPassDeclaration& declaration = ScenePassDeclarations[index];
				CAPTURE(declaration.Name);
				CHECK_FALSE(declaration.Name.empty());
				CHECK(names.insert(declaration.Name).second);
				if (index > 0)
					CHECK(static_cast<uint32_t>(ScenePassDeclarations[index - 1].Stage) <= static_cast<uint32_t>(declaration.Stage));
				// A pass with pipelines names their programs; one without records with another pass's pipelines.
				CHECK((declaration.PipelineCount == 0) == declaration.Programs.empty());
				for (const std::string_view row : declaration.StatsRows)
				{
					CHECK_FALSE(row.empty());
					// A stage's profiler zone ("Stage:<name>") is never a stats row.
					CHECK_FALSE(row.starts_with("Stage:"));
					CHECK(rows.insert(row).second);
				}
			}
			CHECK(RenderStatsOrder.size() == rows.size());
		}

		TEST_CASE("RenderPassDeclarations: the stats order puts game Text before the upscale and the editor overlays after it")
		{
			// M17's order (§8.3) with Text moved to the SceneOverlay stage, the output stage's Upscale after it, the labels
			// after the other editor overlays and the letterbox repaint last; M23's Skinning after Prepare (C23.3), PointShadows
			// after SpotShadows and LightClusters after the GTAO denoise; M21's Sprites, then Lights2D (C21.2), in the Sprites
			// stage, between the forward passes and Bloom, and M22's Ui after Text in M18's reserved slot
			// (Docs/Decisions/0033-m22-contract.md decision 7): ADR 0028's phase-2 ledger's 31 rows. M26's six (C26.1,
			// Docs/Decisions/0037-m26-contract.md decision 13) at the places phase 3's ledger fixes: TerrainDepthNormal after
			// DepthNormal, TerrainForward after ForwardOpaque, SSR after Skybox, Particles after Lights2D, TAA before Bloom and
			// Exposure after it: the ledger's 37 rows, a frozen contract of stats.get. M42's four
			// (Docs/Decisions/0059-m42-planar-reflections.md decision 3; its ledger) first in the Forward stage, before
			// ForwardOpaque: 41. M45's four (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3; ADR 0060's phase-8 ledger):
			// SkyLuts, SkyIbl and ProbeRelight after LightClusters, and Sky after Skybox: 45. M47's three
			// (Docs/Decisions/0065-m47-water.md decision 3; phase 8's ledger): WaterRefraction and Water after M45's Sky, and
			// Underwater after Particles, first in HdrPost: 48. Phase 9's: M52's four
			// (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3F; ADR 0060's phase-9 ledger), TextureView0 to
			// TextureView3 after Prepare: 52. Phase 10's: M54's TerrainShadows after PointShadows
			// (Docs/Decisions/0074-m54-terrain-for-islands.md decision 3E): 53. Phase 11's: M60's DepthOfField after TAA
			// (Docs/Decisions/0081-m60-photo-mode.md decision 3F; ADR 0060's phase 11 ledger): 54, then M59's Decals first in the
			// DepthNormal stage (Docs/Decisions/0080-m59-decals-and-trails.md decision 3F): 55, then M61's PrecipitationOcclusion
			// after TerrainShadows and Precipitation after Particles (Docs/Decisions/0082-m61-weather.md decision 3F): 57, then M64's
			// VolumetricFog after ProbeRelight (Docs/Decisions/0086-m64-volumetric-light.md decision 3F): 58.
			constexpr std::array<std::string_view, 58> Expected = { "Prepare", "TextureView0", "TextureView1", "TextureView2", "TextureView3", "Skinning", "DirectionalShadows", "SpotShadows", "PointShadows", "TerrainShadows", "PrecipitationOcclusion",
				"Decals", "DepthNormal", "TerrainDepthNormal", "DepthPyramid", "GTAO", "GTAODenoiseHorizontal", "GTAODenoiseVertical", "LightClusters", "SkyLuts",
				"SkyIbl", "ProbeRelight", "VolumetricFog", "PlanarReflection0", "PlanarReflection1", "PlanarReflection2", "PlanarReflection3", "ForwardOpaque",
				"TerrainForward", "Skybox", "Sky", "WaterRefraction", "Water", "SSR", "ForwardTransparent", "Overdraw", "Sprites", "Lights2D",
				"Particles", "Precipitation", "Underwater", "TAA", "DepthOfField", "Bloom",
				"Exposure", "Tonemap", "FXAA", "Text",
				"Ui", "Upscale", "SelectionMask", "SelectionDilateHorizontal", "SelectionDilateVertical", "SelectionComposite", "Wireframe",
				"Overlays", "Labels", "Letterbox" };
			REQUIRE(RenderStatsOrder.size() == Expected.size());
			for (size_t index = 0; index < Expected.size(); ++index)
				CHECK(RenderStatsOrder[index] == Expected[index]);
		}

		TEST_CASE("RenderPassDeclarations: each pass declares the pipelines its class creates")
		{
			CHECK(GetDeclaredPipelineCountOf("Shadows") == ShadowPass::PipelineCount);
			CHECK(GetDeclaredPipelineCountOf("DepthNormal") + GetDeclaredPipelineCountOf("ForwardOpaque")
					+ GetDeclaredPipelineCountOf("ForwardTransparent") + GetDeclaredPipelineCountOf("Overdraw")
				== SceneRendererPipelines::MeshPipelineCount);
			CHECK(GetDeclaredPipelineCountOf("ForwardOpaque") + GetDeclaredPipelineCountOf("ForwardTransparent")
				== SceneRendererPipelines::DebugViewPipelineCount);
			CHECK(GetDeclaredPipelineCountOf("DepthPyramid") == DepthPyramidPass::PipelineCount);
			CHECK(GetDeclaredPipelineCountOf("Gtao") == GtaoPass::PipelineCount);
			// M23: the cluster masks' compute pipeline.
			CHECK(GetDeclaredPipelineCountOf("LightClusters") == LightClusterPass::PipelineCount);
			CHECK(GetDeclaredPipelineCountOf("BrdfLut") == BrdfLut::PipelineCount);
			CHECK(GetDeclaredPipelineCountOf("Skybox") == SkyboxPass::PipelineCount);
			// M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3).
			CHECK(GetDeclaredPipelineCountOf("SkyLighting") == SkyLightingPass::PipelineCount);
			// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3F).
			CHECK(GetDeclaredPipelineCountOf("VolumetricFog") == VolumetricFogPass::PipelineCount);
			CHECK(GetDeclaredPipelineCountOf("Sky") == SkyPass::PipelineCount);
			CHECK(GetDeclaredPipelineCountOf("QuadBatcher") == QuadBatcher::PipelineCount);
			CHECK(GetDeclaredPipelineCountOf("Bloom") == BloomPass::PipelineCount);
			// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3F).
			CHECK(GetDeclaredPipelineCountOf("DepthOfField") == DepthOfFieldPass::PipelineCount);
			// The tonemap pass and the data views' composite.
			CHECK(GetDeclaredPipelineCountOf("Tonemap") == TonemapPass::PipelineCount + 1);
			CHECK(GetDeclaredPipelineCountOf("Fxaa") == FxaaPass::PipelineCount);
			CHECK(GetDeclaredPipelineCountOf("Text") == TextRenderer::PipelineCount);
			CHECK(GetDeclaredPipelineCountOf("Upscale") == UpscalePass::PipelineCount);
			CHECK(GetDeclaredPipelineCountOf("Selection") == SelectionPass::PipelineCount);
			CHECK(GetDeclaredPipelineCountOf("Overlays") == DebugRenderer::PipelineCount);
			CHECK(GetDeclaredPipelineCountOf("Wireframe") == 0);
			CHECK(GetDeclaredPipelineCountOf("Labels") == 0);
			CHECK(GetDeclaredPipelineCountOf("Letterbox") == 0);
			// M22: the Ui pass records with the QuadBatcher's Ldr and (C22.3) LdrDepth pipelines and the Text pipelines.
			CHECK(GetDeclaredPipelineCountOf("Ui") == 0);
			// M23: the point shadows draw with the Shadows declaration's caster pipelines.
			CHECK(GetDeclaredPipelineCountOf("PointShadows") == 0);
			// M33 (Docs/Decisions/0048-m33-particle-look.md decision 4): the particles record with their own program's pipelines
			// (M26's drew with the QuadBatcher's Hdr and HdrAdditive, which M33's merge removed: decision 10).
			CHECK(GetDeclaredPipelineCountOf("Particles") == ParticlePass::PipelineCount);
			CHECK(ParticlePass::GetLayoutDescriptions().size() == ParticlePass::PipelineCount);
			// M26 (decision 22, stream T-C): the terrain pass's prepass and picking prepass, and its forward pass.
			CHECK(GetDeclaredPipelineCountOf("TerrainDepthNormal") == TerrainPass::DepthNormalPipelineCount);
			CHECK(GetDeclaredPipelineCountOf("TerrainForward") == TerrainPass::ForwardPipelineCount);
			// M54 (decision 3E): and its shadow casters' pipeline.
			CHECK(GetDeclaredPipelineCountOf("TerrainShadows") == TerrainPass::ShadowPipelineCount);
			CHECK(TerrainPass::GetLayoutDescriptions().size() == TerrainPass::PipelineCount);
			// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3F): the Decals pass's two.
			CHECK(GetDeclaredPipelineCountOf("Decals") == DecalPass::PipelineCount);
		}

		// M26 (C26.1, Docs/Decisions/0037-m26-contract.md decisions 13 and 14): the six passes at phase 3's ledger's places, in
		// existing stages, with their targets; the prepass gains its velocity and roughness targets after EntityId. Their
		// pipelines join with their streams, so the contract adds none to the startup count.
		TEST_CASE("RenderPassDeclarations: M26's passes take the ledger's places and targets")
		{
			const auto find = [](std::string_view name)
			{
				const auto found = std::find_if(ScenePassDeclarations.begin(), ScenePassDeclarations.end(), [name](const RenderPassDeclaration& declaration)
				{
					return declaration.Name == name;
				});
				REQUIRE_MESSAGE(found != ScenePassDeclarations.end(), name);
				return found;
			};
			CHECK(find("TerrainDepthNormal")->Stage == RenderStage::DepthNormal);
			CHECK((find("TerrainDepthNormal") - 1)->Name == "DepthNormal");
			CHECK(find("TerrainForward")->Stage == RenderStage::Forward);
			CHECK((find("TerrainForward") - 1)->Name == "ForwardOpaque");
			CHECK((find("TerrainForward") + 1)->Name == "Skybox");
			CHECK(find("Ssr")->Stage == RenderStage::Forward);
			// M45's Sky sits between the Skybox and SSR (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3), then M47's
			// Water (Docs/Decisions/0065-m47-water.md decision 3; phase 8's ledger).
			CHECK((find("Ssr") - 1)->Name == "Water");
			CHECK((find("Ssr") - 2)->Name == "Sky");
			CHECK((find("Ssr") - 3)->Name == "Skybox");
			CHECK((find("Ssr") + 1)->Name == "ForwardTransparent");
			CHECK(find("Particles")->Stage == RenderStage::Sprites);
			CHECK((find("Particles") - 1)->Name == "Lights2D");
			CHECK(find("Taa")->Stage == RenderStage::HdrPost);
			// M60's DepthOfField sits between TAA and Bloom (Docs/Decisions/0081-m60-photo-mode.md decision 3F; ADR 0060's phase 11
			// ledger, amended in place).
			CHECK((find("Taa") + 1)->Name == "DepthOfField");
			CHECK((find("DepthOfField") + 1)->Name == "Bloom");
			CHECK(find("Exposure")->Stage == RenderStage::HdrPost);
			CHECK((find("Exposure") - 1)->Name == "Bloom");
			CHECK((find("Exposure") + 1)->Stage == RenderStage::Tonemap);
			const auto depthNormal = find("DepthNormal");
			REQUIRE(depthNormal->Targets.size() == 5);
			CHECK(depthNormal->Targets[2] == "EntityId");
			CHECK(depthNormal->Targets[3] == "SceneVelocity");
			CHECK(depthNormal->Targets[4] == "SceneRoughness");
			REQUIRE(find("Ssr")->Targets.size() == 1);
			CHECK(find("Ssr")->Targets[0] == "SsrColor");
			REQUIRE(find("Taa")->Targets.size() == 1);
			CHECK(find("Taa")->Targets[0] == "TaaHistory");
		}

		// M47's contract (C47, Docs/Decisions/0065-m47-water.md decisions 2 and 3; phase 8's ledger): the Water pass after the
		// skybox and before SSR in Forward, with its two rows and its WaterRefraction target, and the Underwater pass first in
		// HdrPost, before TAA; declared without pipelines until W47.2's render stream and W47.3 set them, as M26's contract
		// declared its passes. W47.2's render stream gives Water its two pipelines of the program Water (the surface, and the
		// surface with EntityId), and W47.3 Underwater its one of the same program.
		TEST_CASE("RenderPassDeclarations: the water comes after the skybox and before SSR, and the underwater view first in HdrPost")
		{
			const auto find = [](std::string_view name)
			{
				const auto found = std::find_if(ScenePassDeclarations.begin(), ScenePassDeclarations.end(), [name](const RenderPassDeclaration& declaration)
				{
					return declaration.Name == name;
				});
				REQUIRE_MESSAGE(found != ScenePassDeclarations.end(), name);
				return found;
			};
			const auto water = find("Water");
			CHECK(water->Stage == RenderStage::Forward);
			// After M45's Sky, which follows the Skybox (phase 8's train order).
			CHECK((water - 1)->Name == "Sky");
			CHECK((water - 2)->Name == "Skybox");
			CHECK((water + 1)->Name == "Ssr");
			REQUIRE(water->StatsRows.size() == 2);
			CHECK(water->StatsRows[0] == "WaterRefraction");
			CHECK(water->StatsRows[1] == "Water");
			REQUIRE(water->Targets.size() == 1);
			CHECK(water->Targets[0] == "WaterRefraction");
			const auto underwater = find("Underwater");
			CHECK(underwater->Stage == RenderStage::HdrPost);
			CHECK((underwater - 1)->Stage == RenderStage::Sprites);
			CHECK((underwater + 1)->Name == "Taa");
			REQUIRE(underwater->StatsRows.size() == 1);
			CHECK(underwater->StatsRows[0] == "Underwater");
			CHECK(underwater->Targets.empty());
			CHECK(water->PipelineCount == 2);
			CHECK(water->PipelineCount == WaterPass::SurfacePipelineCount);
			REQUIRE(water->Programs.size() == 1);
			CHECK(water->Programs[0] == "Water");
			CHECK(underwater->PipelineCount == 1);
			CHECK(underwater->PipelineCount == WaterPass::UnderwaterPipelineCount);
			REQUIRE(underwater->Programs.size() == 1);
			CHECK(underwater->Programs[0] == "Water");
			CHECK(WaterPass::GetLayoutDescriptions().size() == WaterPass::PipelineCount);
		}

		// M61 (Docs/Decisions/0082-m61-weather.md decisions 3D and 3F; ADR 0060's phase 11 ledger): the precipitation occlusion
		// face's row after TerrainShadows in Shadows, with its target and no pipeline of its own (the caster pipelines draw it),
		// and the Precipitation pass after Particles in Sprites, with its two pipelines of the program Precipitation.
		TEST_CASE("RenderPassDeclarations: the occlusion row follows TerrainShadows and the Precipitation pass follows Particles")
		{
			const auto find = [](std::string_view name)
			{
				const auto found = std::find_if(ScenePassDeclarations.begin(), ScenePassDeclarations.end(), [name](const RenderPassDeclaration& declaration)
				{
					return declaration.Name == name;
				});
				REQUIRE_MESSAGE(found != ScenePassDeclarations.end(), name);
				return found;
			};
			const auto occlusion = find("PrecipitationOcclusion");
			CHECK(occlusion->Stage == RenderStage::Shadows);
			CHECK((occlusion - 1)->Name == "TerrainShadows");
			CHECK((occlusion + 1)->Stage == RenderStage::DepthNormal);
			CHECK(occlusion->PipelineCount == 0);
			CHECK(occlusion->Programs.empty());
			REQUIRE(occlusion->StatsRows.size() == 1);
			CHECK(occlusion->StatsRows[0] == "PrecipitationOcclusion");
			REQUIRE(occlusion->Targets.size() == 1);
			CHECK(occlusion->Targets[0] == "PrecipitationOcclusion");
			const auto precipitation = find("Precipitation");
			CHECK(precipitation->Stage == RenderStage::Sprites);
			CHECK((precipitation - 1)->Name == "Particles");
			CHECK((precipitation + 1)->Name == "Underwater");
			CHECK(precipitation->PipelineCount == PrecipitationPass::PipelineCount);
			CHECK(precipitation->PipelineCount == 2);
			REQUIRE(precipitation->Programs.size() == 1);
			CHECK(precipitation->Programs[0] == "Precipitation");
			REQUIRE(precipitation->StatsRows.size() == 1);
			CHECK(precipitation->StatsRows[0] == "Precipitation");
			CHECK(precipitation->Targets.empty());
			CHECK(PrecipitationPass::GetLayoutDescriptions().size() == PrecipitationPass::PipelineCount);
			const auto rows = std::span<const std::string_view>(RenderStatsOrder);
			const auto row = [&rows](std::string_view name)
			{
				return std::ranges::find(rows, name) - rows.begin();
			};
			CHECK(row("PrecipitationOcclusion") == row("TerrainShadows") + 1);
			CHECK(row("Precipitation") == row("Particles") + 1);
		}

		// M64 (Docs/Decisions/0086-m64-volumetric-light.md decisions 3C and 3F; ADR 0060's phase 12 ledger): the VolumetricFog pass
		// ends the Ambient stage after SkyLighting, before the planar reflections, with its one pipeline of the program
		// VolumetricFog, its row after ProbeRelight and its target.
		TEST_CASE("RenderPassDeclarations: the VolumetricFog pass follows SkyLighting in the Ambient stage")
		{
			const auto found = std::find_if(ScenePassDeclarations.begin(), ScenePassDeclarations.end(), [](const RenderPassDeclaration& declaration)
			{
				return declaration.Name == "VolumetricFog";
			});
			REQUIRE(found != ScenePassDeclarations.end());
			CHECK(found->Stage == RenderStage::Ambient);
			CHECK((found - 1)->Name == "SkyLighting");
			CHECK((found + 1)->Name == "PlanarReflections");
			CHECK((found + 1)->Stage == RenderStage::Forward);
			CHECK(found->PipelineCount == VolumetricFogPass::PipelineCount);
			CHECK(found->PipelineCount == 1);
			REQUIRE(found->Programs.size() == 1);
			CHECK(found->Programs[0] == "VolumetricFog");
			REQUIRE(found->StatsRows.size() == 1);
			CHECK(found->StatsRows[0] == "VolumetricFog");
			// M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3F): and its history.
			REQUIRE(found->Targets.size() == 2);
			CHECK(found->Targets[0] == "VolumetricFog");
			CHECK(found->Targets[1] == "VolumetricFogHistory");
			CHECK(VolumetricFogPass::GetLayoutDescriptions().size() == VolumetricFogPass::PipelineCount);
			const auto rows = std::span<const std::string_view>(RenderStatsOrder);
			const auto row = std::ranges::find(rows, std::string_view("VolumetricFog"));
			REQUIRE(row != rows.end());
			CHECK(*(row - 1) == "ProbeRelight");
			CHECK(*(row + 1) == "PlanarReflection0");
		}

		// M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3; its ledger): the planar reflections first in the Forward
		// stage, before ForwardOpaque, with a row per slot and the slots' and the mirror views' targets.
		TEST_CASE("RenderPassDeclarations: the planar reflections come first in the Forward stage with a row per slot")
		{
			const auto found = std::find_if(ScenePassDeclarations.begin(), ScenePassDeclarations.end(), [](const RenderPassDeclaration& declaration)
			{
				return declaration.Name == "PlanarReflections";
			});
			REQUIRE(found != ScenePassDeclarations.end());
			CHECK(found->Stage == RenderStage::Forward);
			CHECK((found - 1)->Stage == RenderStage::Ambient);
			// M45's SkyLighting follows LightClusters in the Ambient stage (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3),
			// and M64's VolumetricFog ends it (Docs/Decisions/0086-m64-volumetric-light.md decision 3F).
			CHECK((found - 1)->Name == "VolumetricFog");
			CHECK((found - 2)->Name == "SkyLighting");
			CHECK((found - 3)->Name == "LightClusters");
			CHECK((found + 1)->Name == "BrdfLut");
			CHECK((found + 2)->Name == "ForwardOpaque");
			REQUIRE(found->StatsRows.size() == 4);
			for (size_t slot = 0; slot < found->StatsRows.size(); ++slot)
				CHECK(found->StatsRows[slot] == std::format("PlanarReflection{}", slot));
			REQUIRE(found->Targets.size() == 5);
			CHECK(found->Targets[0] == "PlanarReflectionColor");
			CHECK(found->Targets[1] == "PlanarReflectionDepth");
			CHECK(found->Targets[2] == "PlanarReflectionNormals");
			CHECK(found->Targets[3] == "PlanarReflectionVelocity");
			CHECK(found->Targets[4] == "PlanarReflectionRoughness");
		}

		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3F): TextureViews opens the Deform stage, before
		// Skinning, with a row a slot and no pipeline, program or target of its own.
		TEST_CASE("RenderPassDeclarations: the texture views come first in the Deform stage with a row per slot")
		{
			const auto found = std::find_if(ScenePassDeclarations.begin(), ScenePassDeclarations.end(), [](const RenderPassDeclaration& declaration)
			{
				return declaration.Name == "TextureViews";
			});
			REQUIRE(found != ScenePassDeclarations.end());
			CHECK(found->Stage == RenderStage::Deform);
			CHECK((found - 1)->Name == "Prepare");
			CHECK((found - 1)->Stage == RenderStage::Prepare);
			CHECK((found + 1)->Name == "Skinning");
			CHECK((found + 1)->Stage == RenderStage::Deform);
			CHECK(found->PipelineCount == 0);
			CHECK(found->Programs.empty());
			CHECK(found->Targets.empty());
			REQUIRE(found->StatsRows.size() == 4);
			for (size_t slot = 0; slot < found->StatsRows.size(); ++slot)
				CHECK(found->StatsRows[slot] == std::format("TextureView{}", slot));
		}

		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3F; ADR 0060's phase-11 ledger): the decal cluster masks
		// come before the prepass, whose surface functions read them, in the DepthNormal stage, with no target.
		TEST_CASE("RenderPassDeclarations: the Decals pass declares two pipelines of the program Decals, first in the DepthNormal stage")
		{
			const auto found = std::find_if(ScenePassDeclarations.begin(), ScenePassDeclarations.end(), [](const RenderPassDeclaration& declaration)
			{
				return declaration.Name == "Decals";
			});
			REQUIRE(found != ScenePassDeclarations.end());
			CHECK(found->Stage == RenderStage::DepthNormal);
			CHECK(found->PipelineCount == 2);
			CHECK(DecalPass::PipelineCount == 2);
			REQUIRE(found->Programs.size() == 1);
			CHECK(found->Programs[0] == "Decals");
			REQUIRE(found->StatsRows.size() == 1);
			CHECK(found->StatsRows[0] == "Decals");
			CHECK(found->Targets.empty());
			REQUIRE(found != ScenePassDeclarations.begin());
			CHECK((found - 1)->Stage != RenderStage::DepthNormal);
			CHECK((found + 1)->Name == "DepthNormal");
			const std::vector<PipelineLayoutDescription> descriptions = DecalPass::GetLayoutDescriptions();
			REQUIRE(descriptions.size() == DecalPass::PipelineCount);
			for (const PipelineLayoutDescription& description : descriptions)
				CHECK(description.Program == "Decals");
		}

		TEST_CASE("RenderPassDeclarations: the sky's lighting follows the light clusters in the Ambient stage and the Sky follows the Skybox")
		{
			// M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3; ADR 0060's phase-8 ledger).
			const auto find = [](std::string_view name)
			{
				return std::find_if(ScenePassDeclarations.begin(), ScenePassDeclarations.end(), [name](const RenderPassDeclaration& declaration)
				{
					return declaration.Name == name;
				});
			};
			const auto lighting = find("SkyLighting");
			REQUIRE(lighting != ScenePassDeclarations.end());
			CHECK(lighting->Stage == RenderStage::Ambient);
			CHECK((lighting - 1)->Name == "LightClusters");
			// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3F): the volumetric fog follows it and ends the stage.
			CHECK((lighting + 1)->Name == "VolumetricFog");
			CHECK((lighting + 2)->Stage == RenderStage::Forward);
			REQUIRE(lighting->StatsRows.size() == 3);
			CHECK(lighting->StatsRows[0] == "SkyLuts");
			CHECK(lighting->StatsRows[1] == "SkyIbl");
			CHECK(lighting->StatsRows[2] == "ProbeRelight");
			CHECK(lighting->Targets.empty());
			const auto sky = find("Sky");
			REQUIRE(sky != ScenePassDeclarations.end());
			CHECK(sky->Stage == RenderStage::Forward);
			CHECK((sky - 1)->Name == "Skybox");
			// M47's Water follows it, before SSR (phase 8's train order).
			CHECK((sky + 1)->Name == "Water");
			CHECK((sky + 2)->Name == "Ssr");
			REQUIRE(sky->StatsRows.size() == 1);
			CHECK(sky->StatsRows[0] == "Sky");
			REQUIRE(sky->Targets.size() == 1);
			CHECK(sky->Targets[0] == "SceneColor");
		}

		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3F; ADR 0060's phase 11 ledger): the camera lens's depth of field
		// in HdrPost after TAA's resolve and before Bloom, three pipelines of its program (prefilter, gather, composite), its own
		// stats row after TAA and its two targets.
		TEST_CASE("RenderPassDeclarations: the DepthOfField pass follows TAA in HdrPost with three pipelines of its program")
		{
			const auto found = std::find_if(ScenePassDeclarations.begin(), ScenePassDeclarations.end(), [](const RenderPassDeclaration& declaration)
			{
				return declaration.Name == "DepthOfField";
			});
			REQUIRE(found != ScenePassDeclarations.end());
			CHECK(found->Stage == RenderStage::HdrPost);
			CHECK(found->PipelineCount == 3);
			CHECK(DepthOfFieldPass::PipelineCount == 3);
			CHECK(DepthOfFieldPass::GetLayoutDescriptions().size() == DepthOfFieldPass::PipelineCount);
			for (const PipelineLayoutDescription& description : DepthOfFieldPass::GetLayoutDescriptions())
				CHECK(description.Program == "DepthOfField");
			REQUIRE(found->Programs.size() == 1);
			CHECK(found->Programs[0] == "DepthOfField");
			REQUIRE(found->StatsRows.size() == 1);
			CHECK(found->StatsRows[0] == "DepthOfField");
			REQUIRE(found->Targets.size() == 2);
			CHECK(found->Targets[0] == "DepthOfFieldHalf");
			CHECK(found->Targets[1] == "DepthOfFieldColor");
			REQUIRE(found != ScenePassDeclarations.begin());
			CHECK((found - 1)->Name == "Taa");
			CHECK((found + 1)->Name == "Bloom");
			const auto row = std::find(RenderStatsOrder.begin(), RenderStatsOrder.end(), "DepthOfField");
			REQUIRE(row != RenderStatsOrder.end());
			REQUIRE(row != RenderStatsOrder.begin());
			CHECK(*(row - 1) == "TAA");
			CHECK(*(row + 1) == "Bloom");
		}

		// M23 (C23.3, Docs/Decisions/0034-m23-contract.md decision 27; stream C): the Skinning pass's one compute pipeline joins
		// its declaration with the pass, and the deformed draws keep the 24 mesh pipelines (Roadmap M23: "there are still 24
		// mesh pipelines").
		TEST_CASE("RenderPassDeclarations: the Skinning pass declares its compute pipeline, and the mesh pipelines stay 24")
		{
			CHECK(GetDeclaredPipelineCountOf("Skinning") == SkinningPass::PipelineCount);
			CHECK(SkinningPass::PipelineCount == 1);
			CHECK(SceneRendererPipelines::MeshPipelineCount == 24);
			// 64 on phase 2's merged tree with M21's Lights2D and QuadBatcher pipelines and M22's LdrDepth (60 on M23's branch);
			// 65 with M26's QuadBatcher HdrAdditive (Docs/Decisions/0037-m26-contract.md decision 7), 67 with its Exposure pass
			// and 73 with its Taa, Ssr and terrain passes (decisions 13 and 22); 74 with M32's Ssr classification
			// (Docs/Decisions/0047-m32-fog-ssr.md decisions 10 and 14), 77 with M33's Particles pass
			// (Docs/Decisions/0048-m33-particle-look.md decision 4) and 76 without M26's HdrAdditive, which M33's merge removed
			// (decision 10); 77 with M42's planar reflections' mip chain (Docs/Decisions/0059-m42-planar-reflections.md decision 3); 88
			// with M45's sky (its lighting 10, its pass 1; Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3); 91 with M47's
			// Water pass (2) and Underwater pass (1) (Docs/Decisions/0065-m47-water.md decision 3); 95 with M58's masked twins of the
			// QuadBatcher's Ldr and LdrDepth and the Text pass's two (Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3F);
			// 99 with M54's terrain hole variants and shadow casters (Docs/Decisions/0074-m54-terrain-for-islands.md decisions 3D
			// and 3E); 102 with M60's DepthOfField pass (Docs/Decisions/0081-m60-photo-mode.md decision 3F); 104 with M59's Decals
			// pass (Docs/Decisions/0080-m59-decals-and-trails.md decision 3F); 108 with M61's Precipitation pass and lit particles
			// (Docs/Decisions/0082-m61-weather.md decisions 3C and 3F); 109 with M64's VolumetricFog pass
			// (Docs/Decisions/0086-m64-volumetric-light.md decision 3F).
			CHECK(GetDeclaredPipelineCount() == 109);
		}

		// M21 (C21.2, Docs/Decisions/0032-m21-contract.md decision 22): the Lights2D declaration has its pipeline of the Lights2D
		// program and the QuadBatcher its HdrLit and Normals pipelines: 61 startup pipelines on M21's tree, 62 since M22 landed
		// with the QuadBatcher's LdrDepth (Docs/Decisions/0033-m22-contract.md decision 57, "Landing"), 64 with M23's
		// LightClusters and Skinning on phase 2's merged tree, 65 with M26's HdrAdditive for the additive particles
		// (Docs/Decisions/0037-m26-contract.md decision 7), the QuadBatcher's sixth, 67 with M26's Exposure pass, 68 with its Taa
		// pass, 70 with its Ssr pass (decision 13) and 73 with its terrain pass (decision 22). M33's merge removed HdrAdditive
		// (Docs/Decisions/0048-m33-particle-look.md decision 10), so the QuadBatcher declares five again; M58's LdrMasked and
		// LdrDepthMasked (Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3F) make seven.
		TEST_CASE("RenderPassDeclarations: the Lights2D pass declares one pipeline of its program and the QuadBatcher seven")
		{
			const auto lights = std::find_if(ScenePassDeclarations.begin(), ScenePassDeclarations.end(), [](const RenderPassDeclaration& declaration)
			{
				return declaration.Name == "Lights2D";
			});
			REQUIRE(lights != ScenePassDeclarations.end());
			CHECK(lights->Stage == RenderStage::Sprites);
			CHECK(lights->PipelineCount == 1);
			REQUIRE(lights->Programs.size() == 1);
			CHECK(lights->Programs[0] == "Lights2D");
			REQUIRE(lights->Targets.size() == 2);
			CHECK(lights->Targets[0] == "Lights2DNormals");
			CHECK(lights->Targets[1] == "Lights2DLight");
			// It follows Sprites, which follows the QuadBatcher.
			REQUIRE(lights != ScenePassDeclarations.begin());
			CHECK((lights - 1)->Name == "Sprites");
			CHECK(GetDeclaredPipelineCountOf("QuadBatcher") == 7);
			CHECK(QuadBatcher::PipelineCount == 7);
			// 76 since M33's merge (Docs/Decisions/0048-m33-particle-look.md decisions 4 and 10), 77 with M42's mip chain, 88 with
			// M45's sky, 91 with M47's Water and Underwater passes, 95 with M58's masked twins, 99 with M54's terrain hole variants
			// and shadow casters, 102 with M60's DepthOfField pass, 104 with M59's Decals pass, 108 with M61's Precipitation pass and
			// lit particles, 109 with M64's VolumetricFog pass.
			CHECK(GetDeclaredPipelineCount() == 109);
			CHECK(GetDeclaredPipelineCountOf("Lights2D") == Lights2DPass::PipelineCount);
			CHECK(Lights2DPass::GetLayoutDescriptions().size() == Lights2DPass::PipelineCount);
			CHECK(QuadBatcher::GetLayoutDescriptions().size() == QuadBatcher::PipelineCount);
		}

		// M58 (Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3F): each pipeline the Ui pass records with has its
		// masked twin, of the same program, after the batcher's five and the text's two: the QuadBatcher's LdrMasked and
		// LdrDepthMasked into Ldr's framebuffer, the TextRenderer's TextTestedMasked and TextOnTopMasked, each with the masked
		// entries and the mask constants' buffer.
		TEST_CASE("RenderPassDeclarations: the QuadBatcher and the Text pipelines each have their masked twins")
		{
			const std::vector<PipelineLayoutDescription> quads = QuadBatcher::GetLayoutDescriptions();
			REQUIRE(quads.size() == 7);
			for (const size_t index : { static_cast<size_t>(QuadBatchTarget::LdrMasked), static_cast<size_t>(QuadBatchTarget::LdrDepthMasked) })
			{
				CAPTURE(index);
				CHECK(quads[index].Program == quads[static_cast<size_t>(QuadBatchTarget::Ldr)].Program);
				REQUIRE(quads[index].Entries.size() == 2);
				CHECK(quads[index].Entries[0] == "VSMasked");
				CHECK(quads[index].Entries[1] == "PSLdrMasked");
				REQUIRE(quads[index].ConstantBuffers.size() == 1);
				CHECK(quads[index].ConstantBuffers[0].ByteSize == sizeof(UiMaskConstants));
			}
			CHECK(quads[static_cast<size_t>(QuadBatchTarget::LdrMasked)].Name == "QuadLdrMasked");
			CHECK(quads[static_cast<size_t>(QuadBatchTarget::LdrDepthMasked)].Name == "QuadLdrDepthMasked");
			CHECK(QuadBatcher::GetFramebufferInfo(QuadBatchTarget::LdrMasked) == QuadBatcher::GetFramebufferInfo(QuadBatchTarget::Ldr));
			CHECK(QuadBatcher::GetFramebufferInfo(QuadBatchTarget::LdrDepthMasked) == QuadBatcher::GetFramebufferInfo(QuadBatchTarget::LdrDepth));

			const std::vector<PipelineLayoutDescription> texts = TextRenderer::GetLayoutDescriptions();
			REQUIRE(texts.size() == 4);
			CHECK(texts[2].Name == "TextTestedMasked");
			CHECK(texts[3].Name == "TextOnTopMasked");
			for (const size_t index : { size_t{ 2 }, size_t{ 3 } })
			{
				CAPTURE(index);
				CHECK(texts[index].Program == texts[0].Program);
				REQUIRE(texts[index].Entries.size() == 2);
				CHECK(texts[index].Entries[0] == "VSMasked");
				CHECK(texts[index].Entries[1] == "PSMasked");
				REQUIRE(texts[index].ConstantBuffers.size() == 2);
				CHECK(texts[index].ConstantBuffers[1].ByteSize == sizeof(UiMaskConstants));
			}
			CHECK(GetDeclaredPipelineCountOf("Text") == 4);
			CHECK(GetDeclaredPipelineCountOf("Ui") == 0);
		}
	}

	TEST_SUITE(Test::GpuSuite)
	{
		TEST_CASE("SceneRenderer: every Render passes each stage boundary in order")
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			REQUIRE(Profiler::IsInitialized());
			Test::SceneRendererIntegrationFixture setup(gpu);
			const uint64_t since = Profiler::GetTimeNs();
			setup.Submit(setup.Snapshot());
			std::vector<std::string> expected;
			for (uint32_t stage = 0; stage < RenderStageCount; ++stage)
				expected.push_back(std::format("Stage:{}", RenderStageToString(static_cast<RenderStage>(stage))));
			CHECK(GetCpuStageZoneNames(Profiler::CollectZones(since)) == expected);
		}

		TEST_CASE("Pipelines: Create makes exactly the declared startup pipelines")
		{
			// M18 acceptance (C18.1): the startup count is the declarations' sum, and Create goes through CreatePipelines.
			// M17's 54, M18's 4, M21's 3 (Lights2D, the QuadBatcher's HdrLit and Normals), M22's 1 (the QuadBatcher's LdrDepth),
			// M23's 2 (the LightClusters and Skinning passes, Docs/Decisions/0034-m23-contract.md decisions 5 and 27) and M26's 9
			// (the QuadBatcher's HdrAdditive, Docs/Decisions/0037-m26-contract.md decision 7, the Exposure pass's 2, the Taa pass's
			// 1 and the Ssr pass's 2, decision 13, and the terrain pass's 3, decision 22), M32's 1 (the Ssr classification,
			// Docs/Decisions/0047-m32-fog-ssr.md decisions 10 and 14) and M33's 3 (the Particles pass,
			// Docs/Decisions/0048-m33-particle-look.md decision 4), less the QuadBatcher's HdrAdditive, which M33's merge removed
			// (decision 10), and M42's 1 (the planar reflections' mip chain, Docs/Decisions/0059-m42-planar-reflections.md decision 3),
			// M45's 11 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3), M47's 3 (the Water pass's surfaces and the
			// Underwater pass, Docs/Decisions/0065-m47-water.md decision 3), M58's 4 (the QuadBatcher's LdrMasked and
			// LdrDepthMasked and the Text pass's two masked twins, Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3F),
			// M54's 4 (the three TERRAIN_HOLES variants and the TerrainShadow pipeline, Docs/Decisions/0074-m54-terrain-for-islands.md
			// decisions 3D and 3E), M60's 3 (the DepthOfField pass, Docs/Decisions/0081-m60-photo-mode.md decision 3F), M59's 2
			// (the Decals pass, Docs/Decisions/0080-m59-decals-and-trails.md decision 3F) and M61's 4 (the Precipitation pass's 2 and
			// the lit particles' 2, Docs/Decisions/0082-m61-weather.md decisions 3C and 3F) and M64's 1 (the VolumetricFog pass,
			// Docs/Decisions/0086-m64-volumetric-light.md decision 3F).
			static_assert(GetDeclaredPipelineCount() == 109);
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Result<Scope<SceneRendererPipelines>> pipelines = SceneRendererPipelines::Create(gpu.GetDevice(), gpu.GetPipelines());
			REQUIRE_MESSAGE(pipelines.has_value(), pipelines.error().ToString());
			CHECK(SceneRendererPipelines::StartupPipelineCount == GetDeclaredPipelineCount());
			CHECK((*pipelines)->GetPipelineCount() == GetDeclaredPipelineCount());
			CHECK(SceneRendererPipelines::GetLayoutDescriptions().size() == GetDeclaredPipelineCount());
			CHECK((*pipelines)->GetGeneration() == 1);
		}

		TEST_CASE("Pipelines: CreatePipelines replaces every pipeline and the image stays the same")
		{
			// M18 acceptance (C18.1): startup, shader reload and recovery share one creation entry; a replaced set draws the
			// same image, and a debug view's lazily created pipelines are created again after it.
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			Test::SceneRendererIntegrationFixture setup(gpu);
			const Image before = setup.Render(setup.Snapshot());
			REQUIRE(setup.Pipelines().EnsureDebugView(RenderDebugView::Albedo).has_value());
			CHECK(setup.Pipelines().GetPipelineCount() == GetDeclaredPipelineCount() + SceneRendererPipelines::DebugViewPipelineCount);
			const uint64_t generation = setup.Pipelines().GetGeneration();
			CHECK(generation == 1);

			const Status created = setup.Pipelines().CreatePipelines();
			REQUIRE_MESSAGE(created.has_value(), created.error().ToString());
			CHECK(setup.Pipelines().GetGeneration() == generation + 1);
			CHECK(setup.Pipelines().GetPipelineCount() == GetDeclaredPipelineCount());

			RenderSnapshot snapshot = setup.Snapshot();
			snapshot.FrameIndex = 18;
			const Image after = setup.Render(snapshot);
			CHECK(after.Pixels == before.Pixels);
			snapshot.FrameIndex = 19;
			snapshot.DebugView = RenderDebugView::Albedo;
			static_cast<void>(setup.Render(snapshot));
			CHECK(setup.Pipelines().GetPipelineCount() == GetDeclaredPipelineCount() + SceneRendererPipelines::DebugViewPipelineCount);
		}

		TEST_CASE("SceneRenderer: the first Render after CreatePipelines makes every binding set for the new layouts")
		{
			// M18 (C18.1, decision 2): a renderer whose binding sets were made for an earlier generation of its pipeline set
			// clears them, its material sets included, before its next Render. Once that Render retired, no set holds a
			// replaced binding layout, so as many layouts and sets are alive as before the replacement. A material set kept
			// across the generation would keep the replaced material layout alive (one layout more).
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			const GpuResourceTracker& tracker = device.GetResourceTracker();
			const auto retire = [&device]()
			{
				device.WaitForIdle();
				device.RunGarbageCollection();
			};
			{
				Test::SceneRendererIntegrationFixture setup(gpu);
				RenderSnapshot snapshot = setup.Snapshot();
				setup.Submit(snapshot);
				retire();
				const uint64_t layouts = tracker.GetCounts(GpuResourceType::BindingLayout).GetLive();
				const uint64_t sets = tracker.GetCounts(GpuResourceType::BindingSet).GetLive();

				const Status created = setup.Pipelines().CreatePipelines();
				REQUIRE_MESSAGE(created.has_value(), created.error().ToString());
				++snapshot.FrameIndex;
				setup.Submit(snapshot);
				retire();
				if (GpuResourceTracker::IsEnabled())
				{
					CHECK(tracker.GetCounts(GpuResourceType::BindingLayout).GetLive() == layouts);
					CHECK(tracker.GetCounts(GpuResourceType::BindingSet).GetLive() == sets);
				}
			}
			retire();
		}
	}

}
