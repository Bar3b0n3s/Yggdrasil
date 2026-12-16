#include "EditorPCH.h"
#include "EditorCore/Lighting/LightingBake.h"

#include "EditorCore/Commands/SceneEdit.h"
#include "EditorCore/EditorContext.h"
#include "EditorCore/Play/EditorPlayController.h"
#include "EditorCore/Project/ProjectManager.h"
#include "Engine/Asset/AssetMetadata.h"
#include "Engine/Asset/AssetRegistry.h"
#include "Engine/Asset/IrradianceVolumeData.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Core/Buffer.h"
#include "Engine/Core/Log.h"
#include "Engine/Core/VfsPath.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Renderer/ProbeCapture.h"
#include "Engine/Renderer/ProbeRelight.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Scene/Components/IrradianceVolumeComponent.h"
#include "Engine/Scene/Components/ReflectionProbeComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/RenderLayers.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"

#include <glm/glm.hpp>

#include <array>
#include <cmath>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// lighting.bake's work (LightingBake.h; Docs/Decisions/0037-m26-contract.md decision 8): every probe checked first, so a
// probe out of its ranges renders nothing; then every capture, so a failed capture writes nothing; then the files, written
// only where their bytes changed, their .meta files for new sources, and the imports of what changed; then the probes' Data
// in one undoable edit, recorded only when a probe's Data changes. M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md
// decision 3J): each probe's captures render a snapshot extracted at the probe's snapped centre (GetBakeOrigin), so a probe far
// from the world's origin is captured as precisely as one at home; at home every probe's is 0, the one snapshot of before.

namespace Engine {

	namespace Utils {

		// The face size of an irradiance probe's capture (LightingBake.h: 16 texels a face, ample for an SH9 projection).
		constexpr uint32_t IrradianceProbeFaceSize = 16;
		// The captures' clip planes: geometry nearer than 5 cm to a probe is clipped (a probe is never inside a wall), and the
		// culling distance holds a volume of MaxIrradianceVolumeSize.
		constexpr float ProbeNearClip = 0.05f;
		constexpr float ProbeFarClip = 10000.0f;

		// M68 (decision 3J): the render origin of a probe whose entity's world matrix is `world`: its translation snapped
		// (SelectRenderOrigin without a previous origin); 0 for a translation that is not finite (whose capture refuses it).
		[[nodiscard]] static glm::dvec3 GetBakeOrigin(const glm::mat4& world)
		{
			const glm::vec3 centre(world[3]);
			if (!std::isfinite(centre.x) || !std::isfinite(centre.y) || !std::isfinite(centre.z))
				return glm::dvec3(0.0);
			return SelectRenderOrigin(glm::dvec3(centre), std::nullopt);
		}

		// One probe to bake, read from the scene before any capture.
		struct PendingProbe
		{
			UUID Entity{};
			bool IsVolume = false;
			glm::mat4 World = glm::mat4(1.0f);
			// M68 (the W68.2 review's finding 6): the entity's precise translation (ComputeRenderedTranslation), from which a
			// capture far from the world's origin takes its position (ToRenderSpacePoint).
			glm::dvec3 Translation = glm::dvec3(0.0);
			IrradianceVolumeComponent Volume{};
			ReflectionProbeComponent Reflection{};
			// The baked file: its path and bytes, and whether it is a relightable volume's (M45).
			VfsPath Path{};
			Buffer Bytes{};
			bool Relightable = false;
		};

		// The probes of `scene` the options select, in canonical entity order, effectively enabled ones only.
		[[nodiscard]] static std::vector<PendingProbe> CollectProbes(const Scene& scene, const LightingBakeOptions& options)
		{
			std::vector<PendingProbe> probes;
			scene.ForEachCanonical([&probes, &options](ConstEntity entity)
			{
				if (!entity.IsActive())
					return;
				if (options.IrradianceVolumes)
				{
					if (const IrradianceVolumeComponent* volume = entity.TryGetComponent<IrradianceVolumeComponent>())
						probes.push_back({ .Entity = entity.GetUUID(),
							.IsVolume = true,
							.World = ComputeRenderedWorldMatrix(entity, 1.0f),
							.Translation = ComputeRenderedTranslation(entity, 1.0f),
							.Volume = *volume });
				}
				if (options.ReflectionProbes)
				{
					if (const ReflectionProbeComponent* reflection = entity.TryGetComponent<ReflectionProbeComponent>())
					{
						probes.push_back({ .Entity = entity.GetUUID(),
							.IsVolume = false,
							.World = ComputeRenderedWorldMatrix(entity, 1.0f),
							.Translation = ComputeRenderedTranslation(entity, 1.0f),
							.Reflection = *reflection });
					}
				}
			});
			return probes;
		}

		// The empty grid of `probe`'s IrradianceVolume (its counts and Size, every probe's coefficients zero), checked against
		// IrradianceVolumeData's rules: the counts first, so a component out of its ranges (COMPONENT_FIELD_OUT_OF_RANGE) never
		// sizes an allocation. Errors: Validation naming the entity.
		[[nodiscard]] static Result<IrradianceVolumeData> MakeVolumeGrid(const PendingProbe& probe)
		{
			IrradianceVolumeData volume;
			volume.CountX = probe.Volume.ProbeCountX;
			volume.CountY = probe.Volume.ProbeCountY;
			volume.CountZ = probe.Volume.ProbeCountZ;
			volume.Size = probe.Volume.Size;
			for (const uint32_t count : { volume.CountX, volume.CountY, volume.CountZ })
			{
				if (count < MinIrradianceProbesPerAxis || count > MaxIrradianceProbesPerAxis)
				{
					return MakeError(ErrorCode::Validation, "the IrradianceVolume of {} has {} x {} x {} probes; a volume bakes {} to {} along each axis",
						probe.Entity.ToString(), volume.CountX, volume.CountY, volume.CountZ, MinIrradianceProbesPerAxis, MaxIrradianceProbesPerAxis);
				}
			}
			volume.Probes.resize(static_cast<size_t>(volume.CountX) * volume.CountY * volume.CountZ);
			ENGINE_TRY(WithContext(ValidateIrradianceVolumeData(volume), std::format("baking the IrradianceVolume of {}", probe.Entity.ToString())));
			return volume;
		}

		// The bake's check of `probe` before anything renders (decision 8: a probe out of its ranges, which project.validate
		// reports as COMPONENT_FIELD_OUT_OF_RANGE, refuses the whole bake): an IrradianceVolume's grid (MakeVolumeGrid), a
		// ReflectionProbe's Resolution a power of two in [MinReflectionProbeResolution, MaxReflectionProbeResolution]. Errors:
		// Validation naming the entity.
		[[nodiscard]] static Status ValidatePendingProbe(const PendingProbe& probe)
		{
			if (probe.IsVolume)
			{
				ENGINE_TRY(MakeVolumeGrid(probe));
				return {};
			}
			const uint32_t resolution = probe.Reflection.Resolution;
			if (resolution < MinReflectionProbeResolution || resolution > MaxReflectionProbeResolution || (resolution & (resolution - 1)) != 0)
			{
				return MakeError(ErrorCode::Validation, "the ReflectionProbe of {} has the Resolution {}; a probe bakes at a power of two from {} to {}",
					probe.Entity.ToString(), resolution, MinReflectionProbeResolution, MaxReflectionProbeResolution);
			}
			return {};
		}

		// The folder of the bake of the scene saved at `scenePath`: Assets/Lighting/ followed by the scene's project path below
		// Assets/ without its extension (Assets/Scenes/Room.scene bakes into Assets/Lighting/Scenes/Room/), so two scenes of one
		// name in different folders never share a file, even when a copy kept the entities' ids (decision 31's amendment of
		// decision 8; a path, as terrain.edit names its splat maps). Errors: those of the path rules (Validation).
		[[nodiscard]] static Result<VfsPath> GetBakeFolder(const VfsPath& scenePath)
		{
			constexpr std::string_view AssetsPrefix = "Assets/";
			std::string_view relative = scenePath.GetPath();
			if (relative.starts_with(AssetsPrefix))
				relative.remove_prefix(AssetsPrefix.size());
			relative.remove_suffix(scenePath.GetExtension().size());
			return VfsPath::Create("project", std::format("Assets/Lighting/{}", relative));
		}

		// The irradiance volume of `probe` (IrradianceVolumeData.h's grid: the probes span the box of the component's Size
		// centred on the entity, in its axes, its scale included, x fastest), one capture per probe. M45: with `relight` (the
		// scene's enabled Sky, MakeRelightCaptureSnapshot of `snapshot`), each a relight capture, and the volume relightable
		// (LightingBake.h).
		[[nodiscard]] static Result<IrradianceVolumeData> BakeVolume(ProbeCapture& capture, const RenderSnapshot& snapshot, const RenderSnapshot* relight,
			const PendingProbe& probe)
		{
			ENGINE_TRY_ASSIGN(IrradianceVolumeData volume, MakeVolumeGrid(probe));
			if (relight != nullptr)
				volume.Relight.resize(volume.Probes.size());
			const glm::vec3 counts(static_cast<float>(volume.CountX - 1), static_cast<float>(volume.CountY - 1), static_cast<float>(volume.CountZ - 1));
			for (uint32_t z = 0; z < volume.CountZ; ++z)
			{
				for (uint32_t y = 0; y < volume.CountY; ++y)
				{
					for (uint32_t x = 0; x < volume.CountX; ++x)
					{
						const glm::vec3 fraction = glm::vec3(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)) / counts;
						const glm::vec3 local = -0.5f * volume.Size + volume.Size * fraction;
						// M68: the probe's world position in the snapshot's render space, composed in double from the entity's
						// precise translation far from the world's origin, the float product at home (ToRenderSpacePoint).
						const glm::vec3 position = ToRenderSpacePoint(probe.World, probe.Translation, local, snapshot.Origin);
						const size_t index = GetIrradianceProbeIndex(volume, x, y, z);
						const std::string context = std::format("capturing probe ({}, {}, {}) of the IrradianceVolume of {}", x, y, z, probe.Entity.ToString());
						if (relight == nullptr)
						{
							ENGINE_TRY_ASSIGN(const ProbeCubeCapture cube, WithContext(capture.Capture(snapshot, position, IrradianceProbeFaceSize), context));
							volume.Probes[index].SH9 = ProjectCubeToIrradianceSH9(cube);
							continue;
						}
						// M45: the probe's local light and sky transfer, and its coefficients under the bake's sky.
						ENGINE_TRY_ASSIGN(const ProbeCubeCapture cube,
							WithContext(capture.Capture(*relight, position, IrradianceProbeFaceSize, ProbeCaptureMode::Relight), context));
						ENGINE_CORE_VERIFY(cube.SkyRadianceTotals.has_value(), "a relight capture returned without its sky's totals");
						IrradianceProbeRelight& block = volume.Relight[index];
						block.Local = ProjectCubeToIrradianceSH9(cube);
						block.Transfer = ProjectCubeToSkyTransfer(cube);
						const std::array<glm::vec3, 9> sky = MakeSkyRadianceSH9(*cube.SkyRadianceTotals, snapshot.Sky.Intensity);
						volume.Probes[index].SH9 = RelightIrradianceSH9(block.Local, block.Transfer, sky);
					}
				}
			}
			ENGINE_TRY(WithContext(ValidateIrradianceVolumeData(volume), std::format("baking the IrradianceVolume of {}", probe.Entity.ToString())));
			return volume;
		}

		// The reflection probe of `probe`: one capture of its Resolution (ValidatePendingProbe checked it) at the entity's
		// position, as an equirectangular Radiance HDR image.
		[[nodiscard]] static Result<Buffer> BakeReflection(ProbeCapture& capture, const RenderSnapshot& snapshot, const PendingProbe& probe)
		{
			// M68: in render space, the entity's precise translation less the origin in double far from the world's origin; its
			// world translation at home.
			const glm::vec3 position = snapshot.Origin == glm::dvec3(0.0) ? glm::vec3(probe.World[3]) : glm::vec3(probe.Translation - snapshot.Origin);
			const uint32_t resolution = probe.Reflection.Resolution;
			ENGINE_TRY_ASSIGN(const ProbeCubeCapture cube,
				WithContext(capture.Capture(snapshot, position, resolution), std::format("capturing the ReflectionProbe of {}", probe.Entity.ToString())));
			return WriteRadianceHdr(ResampleCubeToEquirect(cube));
		}

		// Writes `probe`'s file where its bytes changed and a .meta for a source the registry does not know (its importer's
		// defaults), then imports it when either was written. Returns the entry.
		[[nodiscard]] static Result<LightingBakeEntry> CommitProbeFile(EditorContext& editor, const PendingProbe& probe)
		{
			EditorAssetManager& assets = editor.GetAssets();
			LightingBakeEntry entry;
			entry.Entity = probe.Entity;
			entry.Path = std::string(probe.Path.GetPath());
			const Result<Buffer> existing = editor.GetVfs().ReadFile(probe.Path);
			entry.Changed = !existing.has_value() || *existing != probe.Bytes;
			entry.Relightable = probe.Relightable;
			if (entry.Changed)
				ENGINE_TRY(WithContext(editor.WriteProjectFile(probe.Path, probe.Bytes), std::format("writing '{}'", entry.Path)));

			bool newMeta = false;
			if (const AssetRecord* record = assets.GetRegistry().FindBySourcePath(probe.Path))
			{
				entry.Asset = record->Metadata.Handle;
			}
			else
			{
				ENGINE_TRY_ASSIGN(const AssetMetadata metadata, assets.CreateMetadata(probe.Path));
				ENGINE_TRY_ASSIGN(const VfsPath metaPath, GetMetaPath(probe.Path));
				ENGINE_TRY(WithContext(editor.WriteProjectFile(metaPath, AsBytes(SerializeAssetMetadata(metadata))), std::format("writing the .meta of '{}'", entry.Path)));
				entry.Asset = metadata.Handle;
				newMeta = true;
			}
			if (entry.Changed || newMeta)
			{
				const Result<AssetImportOutcome> imported = assets.Reimport(entry.Asset);
				if (!imported.has_value())
					return std::unexpected(Error(imported.error()).WithContext(std::format("importing the baked '{}'", entry.Path)));
			}
			return entry;
		}

	}

	namespace Utils {

		// ExtractLightingBakeSnapshot's snapshot, at the render origin `origin` when it is set (M68, decision 3J).
		[[nodiscard]] static Result<RenderSnapshot> ExtractBakeSnapshot(EditorContext& editor, const Scene& scene, const std::optional<glm::dvec3>& origin)
		{
			const ProjectSettings& settings = editor.GetProject().GetSettings();
			RenderExtractionRequest request;
			request.Camera = RenderCameraSource::Explicit;
			request.ExplicitCamera.NearClip = Utils::ProbeNearClip;
			request.ExplicitCamera.FarClip = Utils::ProbeFarClip;
			request.ExplicitCamera.ClearColor = glm::vec3(0.0f);
			request.Width = Utils::IrradianceProbeFaceSize;
			request.Height = Utils::IrradianceProbeFaceSize;
			request.Quality = { .ShadowMapSize = settings.Rendering.ShadowMapSize,
				.SsaoHalfResolution = settings.Rendering.SsaoHalfResolution,
				.MaxShadedLights = settings.Rendering.MaxShadedLights,
				.SsrHalfResolution = settings.Rendering.SsrHalfResolution };
			request.SortingLayers = settings.SortingLayers.Layers;
			request.RenderLayers = settings.RenderLayers.Layers;
			if (const ConstEntity primary = FindPrimaryCamera(scene); primary.IsValid())
				request.ExplicitCamera.LayerMask = ComputeCameraLayerMask(primary, request.RenderLayers);
			request.Origin = origin;
			ENGINE_TRY_ASSIGN(RenderSnapshot snapshot, ExtractRenderSnapshot(scene, request));
			snapshot.Camera.ClearColor = glm::vec3(0.0f);
			snapshot.Camera.ClearToSkybox = true;
			snapshot.SceneRevision = scene.GetRevision();
			return snapshot;
		}

	}

	Result<RenderSnapshot> ExtractLightingBakeSnapshot(EditorContext& editor, const Scene& scene)
	{
		return Utils::ExtractBakeSnapshot(editor, scene, std::nullopt);
	}

	Result<LightingBakeResult> BakeLighting(EditorContext& editor, OpenSceneId scene, const LightingBakeOptions& options)
	{
		if (!editor.HasProject())
			return MakeError(ErrorCode::InvalidState, "lighting.bake needs an open project");
		if (editor.FindScene(scene) == nullptr)
			return MakeError(ErrorCode::NotFound, "no open scene has the id {}", scene);
		// The bake addresses its scene for its whole stretch: the snapshot, the probes and the undo step are that scene's.
		Scope<EditorSceneTargetScope> target;
		if (editor.GetAddressedSceneId() != scene)
		{
			ENGINE_TRY_ASSIGN(target, EditorSceneTargetScope::Begin(editor, scene));
		}
		// The probes are baked from the edit scene and stored in it; a play session renders and runs the scene it copied.
		if (editor.GetPlay().IsPlaying())
		{
			return std::unexpected(Error(ErrorCode::InvalidState, "lighting is baked from the edit scene, not the play scene, and the editor is playing")
					.WithHint("stop playing (play.stop), then bake"));
		}
		const std::optional<VfsPath>& scenePath = editor.GetScenePath();
		if (!scenePath.has_value())
		{
			return std::unexpected(Error(ErrorCode::InvalidState, "the scene was never saved, and a bake is written beside its file")
					.WithHint("save the scene first with scene.save {path}"));
		}
		Scene& bakedScene = editor.GetScene();
		// The edit scene's world matrices recomputed (runtime-only components, so its revision does not change), as
		// viewport.screenshot extracts it.
		TransformSystem::Update(bakedScene);
		std::vector<Utils::PendingProbe> probes = Utils::CollectProbes(bakedScene, options);
		// Every probe checked before anything renders: one out of its ranges refuses the bake, nothing rendered or written.
		for (const Utils::PendingProbe& probe : probes)
			ENGINE_TRY(Utils::ValidatePendingProbe(probe));
		ProbeCapture* capture = editor.GetProbeCapture();
		if (capture == nullptr)
		{
			return std::unexpected(Error(ErrorCode::InvalidState, "baking lighting renders the scene, and this editor has no GPU device (--renderer none)")
					.WithHint("bake in a rendering editor: start it without --renderer none"));
		}

		ENGINE_TRY_ASSIGN(const VfsPath folder, Utils::GetBakeFolder(*scenePath));
		// M68 (decision 3J): the snapshot of the probe's origin, kept while the next probes share it. M45: under an enabled
		// Sky, the volumes' probes are relight captures of that snapshot.
		std::optional<RenderSnapshot> snapshot;
		std::optional<RenderSnapshot> relight;

		// Every capture first: a failed one writes nothing.
		for (Utils::PendingProbe& probe : probes)
		{
			const glm::dvec3 origin = Utils::GetBakeOrigin(probe.World);
			if (!snapshot.has_value() || snapshot->Origin != origin)
			{
				snapshot.reset();
				relight.reset();
				ENGINE_TRY_ASSIGN(snapshot, Utils::ExtractBakeSnapshot(editor, bakedScene, origin));
				if (snapshot->Sky.Enabled)
					relight = MakeRelightCaptureSnapshot(*snapshot);
			}
			const std::string id = probe.Entity.ToString();
			if (probe.IsVolume)
			{
				ENGINE_TRY_ASSIGN(const IrradianceVolumeData volume, Utils::BakeVolume(*capture, *snapshot, relight.has_value() ? &*relight : nullptr, probe));
				probe.Bytes = WriteIrradianceVolumeSource(volume);
				probe.Relightable = !volume.Relight.empty();
				ENGINE_TRY_ASSIGN(probe.Path, folder.Join(id + ".irradiance"));
			}
			else
			{
				ENGINE_TRY_ASSIGN(probe.Bytes, Utils::BakeReflection(*capture, *snapshot, probe));
				ENGINE_TRY_ASSIGN(probe.Path, folder.Join(id + ".hdr"));
			}
		}

		// The files, their .meta files and their imports, in canonical order; the probes' Data last.
		if (!probes.empty())
			ENGINE_TRY(WithContext(editor.CreateProjectDirectory(folder), std::format("creating '{}'", folder.GetPath())));
		LightingBakeResult result;
		for (const Utils::PendingProbe& probe : probes)
		{
			ENGINE_TRY_ASSIGN(LightingBakeEntry entry, Utils::CommitProbeFile(editor, probe));
			(probe.IsVolume ? result.IrradianceVolumes : result.ReflectionProbes).push_back(std::move(entry));
		}
		editor.GetAssets().WaitIdle();

		SceneEdit edit(editor, "Bake Lighting");
		bool assigned = false;
		size_t volumeIndex = 0;
		size_t reflectionIndex = 0;
		for (const Utils::PendingProbe& probe : probes)
		{
			const Entity entity = bakedScene.FindEntityByID(probe.Entity);
			if (probe.IsVolume)
			{
				const AssetHandle data = result.IrradianceVolumes[volumeIndex++].Asset;
				if (entity.GetComponent<IrradianceVolumeComponent>().Data.GetHandle() != data)
				{
					entity.Patch<IrradianceVolumeComponent>([data](IrradianceVolumeComponent& volume)
					{
						volume.Data = TypedAssetHandle<AssetType::IrradianceVolume>(data);
					});
					assigned = true;
				}
			}
			else
			{
				const AssetHandle data = result.ReflectionProbes[reflectionIndex++].Asset;
				if (entity.GetComponent<ReflectionProbeComponent>().Data.GetHandle() != data)
				{
					entity.Patch<ReflectionProbeComponent>([data](ReflectionProbeComponent& reflection)
					{
						reflection.Data = TypedAssetHandle<AssetType::Environment>(data);
					});
					assigned = true;
				}
			}
		}
		// A bake that changes no component records no undo step.
		if (assigned)
		{
			ENGINE_TRY(edit.Commit());
		}
		else
		{
			edit.Cancel();
		}
		ENGINE_INFO("Baked the lighting of '{}': {} irradiance volume(s), {} reflection probe(s)", scenePath->GetPath(), result.IrradianceVolumes.size(),
			result.ReflectionProbes.size());
		return result;
	}

}
