#include "TestsPCH.h"
#include "Support/GoldenScene.h"

#include "EditorCore/EngineAssetGenerators.h"
#include "Engine/Asset/AssetDiagnostic.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/Core/Error.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Json/Json.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Mounts/NativeDirectoryMount.h"
#include "Engine/Core/VfsPath.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Project/ProjectSerializer.h"
#include "Engine/Renderer/EnvironmentBaker.h"
#include "Engine/Renderer/GpuResourceCache.h"
#include "Engine/Renderer/SceneRenderer.h"
#include "Engine/Renderer/ViewportCapture.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/LoadReport.h"
#include "Engine/Scene/RenderAnnotations.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSerializer.h"
#include "Engine/Scene/TransformSystem.h"
#include "Support/AssetTestFixture.h"
#include "Support/HeadlessGpuFixture.h"
#include "Support/TempDirectory.h"
#include "Support/TestData.h"

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// RenderGoldenScene (GoldenScene.h) renders a golden scene the way viewport.screenshot renders an edit scene's game view,
// over a disposable copy of the FeatureTest project, so opening it (which may write .meta files and cooks into cache://)
// never touches the repository. A golden scene must load and render cleanly: any load diagnostic, scan diagnostic or asset
// diagnostic of Error severity fails the render instead of producing an image with placeholders in it. The scene list
// (ListGoldenScenes) reads the golden scaffolds from the manifest Scripts/Scaffold.py runs, so a golden scene a later
// milestone adds through a golden scaffold is found without a change here.

namespace Engine {

	namespace Test {

		namespace {

			// The folder of Golden.jsonl's kept golden scenes and the scaffold that wrote them, project-relative.
			constexpr std::string_view KeptGoldenSceneFolder = "Assets/Scenes/Golden";
			constexpr std::string_view KeptGoldenScaffold = "Golden.jsonl";
			// The scaffold manifest (Scripts/Scaffold.py) and its golden scaffolds' member.
			constexpr std::string_view ScaffoldManifest = "Scaffold/Scaffolds.json";
			constexpr std::string_view ScaffoldManifestFormat = "FeatureTestScaffolds";
			constexpr uint32_t ScaffoldManifestVersion = 1;
			constexpr std::string_view GoldenDirectoriesMember = "GoldenDirectories";
			constexpr std::string_view SceneExtension = ".scene";

			// A golden scene name is a plain file stem: letters, digits, '-' and '_'.
			bool IsGoldenSceneName(std::string_view name)
			{
				return !name.empty() && std::ranges::all_of(name, [](char character)
				{
					return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') || (character >= '0' && character <= '9')
						|| character == '-' || character == '_';
				});
			}

			// Whether `name` is a plain directory name: letters, digits, '_', '-' and '.', not starting with '.'.
			bool IsPlainDirectoryName(std::string_view name)
			{
				return !name.empty() && name.front() != '.' && std::ranges::all_of(name, [](char character)
				{
					return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') || (character >= '0' && character <= '9')
						|| character == '_' || character == '-' || character == '.';
				});
			}

			// Whether `directory` is "Assets/" followed by '/'-separated plain names, the golden directories Scripts/Scaffold.py
			// accepts.
			bool IsGoldenDirectory(std::string_view directory)
			{
				constexpr std::string_view Prefix = "Assets/";
				if (!directory.starts_with(Prefix))
					return false;
				std::string_view rest = directory.substr(Prefix.size());
				while (true)
				{
					const size_t slash = rest.find('/');
					if (!IsPlainDirectoryName(rest.substr(0, slash)))
						return false;
					if (slash == std::string_view::npos)
						return true;
					rest = rest.substr(slash + 1);
				}
			}

			// Appends a GoldenSceneEntry of `scaffold` for every .scene file in the project-relative `directory` of the project
			// at `projectRoot` (and below it when `recursive`); a directory that does not exist holds none.
			Status AppendGoldenScenes(const std::filesystem::path& projectRoot, std::string_view directory, bool recursive, std::string_view scaffold,
				std::vector<GoldenSceneEntry>& scenes)
			{
				const std::filesystem::path folder = projectRoot / FileSystem::PathFromUtf8(directory);
				if (!FileSystem::Exists(folder))
					return {};
				ENGINE_TRY_ASSIGN(const std::vector<std::filesystem::path> files, FileSystem::ListDirectory(folder, recursive));
				for (const std::filesystem::path& file : files)
				{
					if (FileSystem::PathToUtf8(file.extension()) != SceneExtension)
						continue;
					ENGINE_TRY_ASSIGN(const FileInfo info, FileSystem::GetInfo(file));
					if (info.IsDirectory)
						continue;
					scenes.push_back(GoldenSceneEntry{
						.Name = FileSystem::PathToUtf8(file.stem()),
						.Path = FileSystem::PathToUtf8(file.lexically_relative(projectRoot)),
						.Scaffold = std::string(scaffold),
					});
				}
				return {};
			}

			std::filesystem::path GetFeatureTestRoot()
			{
				return GetRepositoryRoot() / "Projects" / "FeatureTest";
			}

			// Copies the project at `source` into the existing directory `destination`, without its Library/ (the editor's
			// cache, autosave and lock).
			Status CopyProject(const std::filesystem::path& source, const std::filesystem::path& destination)
			{
				ENGINE_TRY_ASSIGN(const std::vector<std::filesystem::path> entries, FileSystem::ListDirectory(source, true));
				for (const std::filesystem::path& entry : entries)
				{
					const std::filesystem::path relative = entry.lexically_relative(source);
					if (relative.empty() || *relative.begin() == "Library")
						continue;
					ENGINE_TRY_ASSIGN(const FileInfo info, FileSystem::GetInfo(entry));
					const std::filesystem::path target = destination / relative;
					if (info.IsDirectory)
					{
						ENGINE_TRY(FileSystem::CreateDirectories(target));
						continue;
					}
					ENGINE_TRY(FileSystem::CreateDirectories(target.parent_path()));
					ENGINE_TRY_ASSIGN(const Buffer bytes, FileSystem::ReadFile(entry));
					ENGINE_TRY(FileSystem::WriteFileAtomic(target, bytes, { .KeepBackup = false }));
				}
				return {};
			}

			// The diagnostics of a load report, joined with '; '.
			std::string DescribeLoadDiagnostics(const LoadReport& report)
			{
				std::string text;
				for (const LoadDiagnostic& diagnostic : report.Diagnostics)
					text += std::format("{}{} at '{}': {}", text.empty() ? "" : "; ", diagnostic.Code, diagnostic.JsonPointer, diagnostic.Message);
				return text;
			}

			// The asset diagnostics of Error severity, joined with '; '; empty when there is none.
			std::string DescribeAssetErrors(std::span<const AssetDiagnostic> diagnostics)
			{
				std::string text;
				for (const AssetDiagnostic& diagnostic : diagnostics)
				{
					if (diagnostic.Severity == DiagnosticSeverity::Error)
						text += std::format("{}{} '{}': {}", text.empty() ? "" : "; ", diagnostic.Code, diagnostic.Path, diagnostic.Message);
				}
				return text;
			}

			// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3M): moves every root of `scene` by `offset` (each
			// float translation t to the float nearest t + offset) or, for the reference, to float(t + offset) - offset, then
			// updates the world transforms. Errors: InvalidArgument for an offset that is not a finite multiple of
			// RenderOriginGrid on every axis with y 0.
			Status PlaceFarTwin(Scene& scene, const glm::dvec3& offset, bool reference)
			{
				for (glm::length_t axis = 0; axis < 3; ++axis)
				{
					const double cells = offset[axis] / RenderOriginGrid;
					if (!std::isfinite(offset[axis]) || cells != std::floor(cells) || (axis == 1 && offset[axis] != 0.0))
						return MakeError(ErrorCode::InvalidArgument, "a far twin's offset ({}, {}, {}) is not a multiple of {} m with y 0", offset.x, offset.y, offset.z, RenderOriginGrid);
				}
				const std::vector<UUID> roots(scene.GetRootEntities().begin(), scene.GetRootEntities().end());
				for (const UUID id : roots)
				{
					Entity root = scene.FindEntityByID(id);
					if (!root.IsValid())
						continue;
					root.Patch<TransformComponent>([&offset, reference](TransformComponent& transform)
					{
						const glm::vec3 moved(glm::dvec3(transform.Translation) + offset);
						transform.Translation = reference ? glm::vec3(glm::dvec3(moved) - offset) : moved;
					});
				}
				TransformSystem::Update(scene);
				return {};
			}

			// The render itself of the golden scene `scene` over the project copy at `projectRoot`; every GPU object it creates
			// is gone when it returns.
			Result<Image> RenderProjectCopy(HeadlessGpuFixture& gpu, const std::filesystem::path& projectRoot, const GoldenSceneEntry& scene,
				const GoldenSceneOptions& options)
			{
				const std::string_view name = scene.Name;
				GraphicsDevice& device = gpu.GetDevice();
				ENGINE_TRY_ASSIGN(const Scope<EnvironmentBaker> baker, EnvironmentBaker::Create(device, gpu.GetPipelines()));

				// The editor's asset environment over the copy: the engine resources with an in-memory engine cache, the
				// baker for the built-in environments and the generators of the Generated built-ins.
				AssetTestFixture assets({ .EngineResources = true, .EnvironmentBaker = baker.get(), .EngineAssetGenerators = GetEngineAssetGenerators() });
				VirtualFileSystem& vfs = assets.GetVfs();
				ENGINE_TRY(vfs.Unmount("project"));
				ENGINE_TRY(vfs.Mount("project", CreateScope<NativeDirectoryMount>(projectRoot)));
				ENGINE_TRY_ASSIGN(const VfsPath assetsRoot, VfsPath::Create("project", "Assets"));
				ENGINE_TRY_ASSIGN(const VfsPath cacheRoot, VfsPath::Parse("cache://"));
				ENGINE_TRY_ASSIGN(const AssetRefreshReport refresh,
					assets.GetManager().OpenProject({ .AssetsRoot = assetsRoot, .CacheRoot = cacheRoot, .ReadOnly = false, .HotReload = false }));
				const std::string scanErrors = DescribeAssetErrors(refresh.Diagnostics);
				if (!scanErrors.empty())
					return MakeError(ErrorCode::Validation, "the golden project scan failed: {}", scanErrors);
				if (!refresh.CreatedMetas.empty())
				{
					const std::string message = std::format("Projects/FeatureTest has {} source(s) without a .meta, the first '{}'", refresh.CreatedMetas.size(),
						refresh.CreatedMetas.front().ToString());
					return std::unexpected(Error(ErrorCode::Validation, message).WithHint("write the project's assets through its scaffolds, which create every .meta"));
				}

				// The scene, strictly: unknown keys, fields and components are errors, and so is any other diagnostic.
				ENGINE_TRY_ASSIGN(const VfsPath scenePath, VfsPath::Create("project", scene.Path));
				SceneSpecification specification;
				specification.Name = std::string(name);
				specification.Registry = &assets.GetRegistry();
				specification.IdGenerator = &assets.GetGenerator();
				const Scope<Scene> loaded = Scene::Create(specification);
				LoadReport report;
				ENGINE_TRY(WithContext(SceneSerializer::LoadFromFile(*loaded, vfs, scenePath, { .StrictUnknowns = true, .SourcePath = scene.Path }, report),
					std::format("loading the golden scene '{}'", name)));
				if (!report.Diagnostics.empty())
					return MakeError(ErrorCode::Validation, "the golden scene '{}' loads with diagnostics: {}", name, DescribeLoadDiagnostics(report));
				TransformSystem::Update(*loaded);
				const bool twin = options.Offset != glm::dvec3(0.0);
				if (twin)
					ENGINE_TRY(WithContext(PlaceFarTwin(*loaded, options.Offset, options.OffsetReference), std::format("placing the far twin of '{}'", name)));
				ENGINE_TRY_ASSIGN(const std::string sceneBefore, SceneSerializer::SaveToString(*loaded));
				if (options.PrepareScene)
					ENGINE_TRY(WithContext(options.PrepareScene(*loaded, assets.GetManager()), std::format("preparing the golden scene '{}'", name)));

				GpuResourceCache cache(device, assets.GetManager());
				ENGINE_TRY_ASSIGN(const Scope<SceneRendererPipelines> pipelines, SceneRendererPipelines::Create(device, gpu.GetPipelines()));
				ENGINE_TRY_ASSIGN(const Scope<ViewportCapture> capture, ViewportCapture::CreateForScenes(device, *pipelines, cache, assets.GetManager()));

				// The project's settings, strictly: their rendering quality reaches the snapshot as every host's does.
				ENGINE_TRY_ASSIGN(const VfsPath projectPath, VfsPath::Create("project", "FeatureTest.eproj"));
				ProjectLoadReport projectReport;
				ENGINE_TRY_ASSIGN(const ProjectSettings settings, ProjectSerializer::LoadFromFile(vfs, projectPath, assets.GetRegistry(), { .StrictUnknowns = true, .SourcePath = {} }, projectReport));
				if (!projectReport.Diagnostics.empty())
					return MakeError(ErrorCode::Validation, "the golden project settings load with diagnostics");

				// The game view at the requested size, as viewport.screenshot {view: "game"} extracts it, sprites in the project's
				// sorting layers (M21, Docs/Decisions/0032-m21-contract.md decision 4) and items in its render layers (M52,
				// Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3B).
				RenderExtractionRequest request{
					.Width = options.Width,
					.Height = options.Height,
					.Quality = { .ShadowMapSize = settings.Rendering.ShadowMapSize, .SsaoHalfResolution = settings.Rendering.SsaoHalfResolution, .SsrHalfResolution = settings.Rendering.SsrHalfResolution },
					.SortingLayers = settings.SortingLayers.Layers,
					.RenderLayers = settings.RenderLayers.Layers,
				};
				if (!options.Camera.empty())
				{
					// Another camera of the scene, as viewport.screenshot {camera} renders it.
					ENGINE_TRY_ASSIGN(const ConstEntity camera, WithContext(std::as_const(*loaded).ResolveEntityPath(options.Camera), std::format("finding the camera of the golden scene '{}'", name)));
					request.Camera = RenderCameraSource::Entity;
					request.CameraEntity = camera.GetUUID();
				}
				ENGINE_TRY_ASSIGN(RenderSnapshot snapshot, ExtractRenderSnapshot(*loaded, request));
				if (!snapshot.HasCamera)
					return MakeError(ErrorCode::Validation, "the golden scene '{}' has no primary camera", name);
				if (twin && !options.OffsetReference)
					snapshot.AnchorOrigin = snapshot.Origin - options.Offset; // M68: the patterns anchored as at home
				if (options.EditSnapshot)
					options.EditSnapshot(snapshot);
				// Use the actual loaded scene and assets, as the screenshot host does. No borrowed scene state escapes.
				ENGINE_TRY_ASSIGN(const PhysicsLayerTable layers, PhysicsLayerTable::Create(settings.Physics.Layers, settings.Physics.Collisions));
				ENGINE_TRY(AppendRenderAnnotations(*loaded, assets.GetManager(), layers, nullptr, snapshot));
				if (options.InspectSnapshot)
					options.InspectSnapshot(snapshot);
				assets.GetManager().WaitIdle();
				ENGINE_TRY_ASSIGN(Image image, capture->Capture({ .Width = options.Width, .Height = options.Height }, snapshot));
				ENGINE_TRY_ASSIGN(const std::string sceneAfter, SceneSerializer::SaveToString(*loaded));
				if (sceneBefore != sceneAfter)
					return MakeError(ErrorCode::Validation, "the golden scene '{}' was mutated during rendering", name);

				const std::string errors = DescribeAssetErrors(assets.GetManager().GetDiagnostics());
				if (!errors.empty())
					return MakeError(ErrorCode::Validation, "the golden scene '{}' rendered with asset errors: {}", name, errors);
				return image;
			}

		}

		Result<std::vector<GoldenSceneEntry>> ListGoldenScenes(const std::filesystem::path& projectRoot)
		{
			std::vector<GoldenSceneEntry> scenes;
			ENGINE_TRY(AppendGoldenScenes(projectRoot, KeptGoldenSceneFolder, false, KeptGoldenScaffold, scenes));

			const std::filesystem::path manifestPath = projectRoot / FileSystem::PathFromUtf8(ScaffoldManifest);
			ENGINE_TRY_ASSIGN(const std::string text, FileSystem::ReadText(manifestPath));
			ENGINE_TRY_ASSIGN(const Json document, WithContext(JsonReader::Parse(text), std::format("reading '{}'", ScaffoldManifest)));
			const JsonReader manifest(document);
			ENGINE_TRY(WithContext(manifest.ReadFormatHeader(ScaffoldManifestFormat, ScaffoldManifestVersion, ScaffoldManifestVersion),
				std::format("reading '{}'", ScaffoldManifest)));
			ENGINE_TRY_ASSIGN(const JsonReader entries, manifest.GetMember("Scaffolds"));
			ENGINE_TRY_ASSIGN(const size_t count, entries.GetArraySize());
			for (size_t index = 0; index < count; ++index)
			{
				ENGINE_TRY_ASSIGN(const JsonReader entry, entries.GetElement(index));
				ENGINE_TRY_ASSIGN(const std::string scaffold, entry.ReadMember<std::string>("File"));
				const std::optional<JsonReader> directories = entry.FindMember(GoldenDirectoriesMember);
				if (!directories)
					continue;
				ENGINE_TRY_ASSIGN(const size_t directoryCount, directories->GetArraySize());
				for (size_t directoryIndex = 0; directoryIndex < directoryCount; ++directoryIndex)
				{
					ENGINE_TRY_ASSIGN(const JsonReader element, directories->GetElement(directoryIndex));
					ENGINE_TRY_ASSIGN(const std::string directory, element.ReadString());
					if (!IsGoldenDirectory(directory))
					{
						return std::unexpected(element.MakeLocatedError(ErrorCode::Validation,
							std::format("'{}' is not a golden directory: 'Assets/' followed by plain names", directory)));
					}
					ENGINE_TRY(AppendGoldenScenes(projectRoot, directory, true, scaffold, scenes));
				}
			}

			std::ranges::sort(scenes, {}, &GoldenSceneEntry::Name);
			const auto duplicate = std::ranges::adjacent_find(scenes, {}, &GoldenSceneEntry::Name);
			if (duplicate != scenes.end())
			{
				return MakeError(ErrorCode::Validation, "two golden scenes are named '{}': '{}' ({}) and '{}' ({})", duplicate->Name, duplicate->Path,
					duplicate->Scaffold, std::next(duplicate)->Path, std::next(duplicate)->Scaffold);
			}
			return scenes;
		}

		Result<Image> RenderGoldenScene(HeadlessGpuFixture& gpu, std::string_view name, const GoldenSceneOptions& options)
		{
			const std::filesystem::path source = GetFeatureTestRoot();
			ENGINE_TRY_ASSIGN(const std::vector<GoldenSceneEntry> scenes, WithContext(ListGoldenScenes(source), "listing the golden scenes of Projects/FeatureTest"));
			const auto scene = std::ranges::find(scenes, name, &GoldenSceneEntry::Name);
			if (!IsGoldenSceneName(name) || scene == scenes.end())
			{
				return std::unexpected(Error(ErrorCode::NotFound, std::format("'{}' is not a golden scene of Projects/FeatureTest", name))
						.WithHint("golden scenes are Golden.jsonl's kept scenes in Assets/Scenes/Golden and the scenes of the golden scaffolds that "
								  "Scaffold/Scaffolds.json lists with their GoldenDirectories"));
			}

			const TempDirectory copy("GoldenScene");
			ENGINE_TRY(WithContext(CopyProject(source, copy.GetPath()), "copying Projects/FeatureTest"));
			Result<Image> image = RenderProjectCopy(gpu, copy.GetPath(), *scene, options);
			// The render's objects are released; let the device destroy them now rather than at its next collection.
			gpu.GetDevice().RunGarbageCollection();
			return image;
		}

		Result<FarTwinImages> RenderFarTwin(HeadlessGpuFixture& gpu, std::string_view name, const glm::dvec3& offset, GoldenSceneOptions options)
		{
			if (offset == glm::dvec3(0.0))
				return MakeError(ErrorCode::InvalidArgument, "a far twin of '{}' needs an offset other than 0", name);
			FarTwinImages images;
			options.Offset = offset;
			options.OffsetReference = false;
			ENGINE_TRY_ASSIGN(images.Twin, WithContext(RenderGoldenScene(gpu, name, options), "rendering the far twin"));
			options.OffsetReference = true;
			ENGINE_TRY_ASSIGN(images.Reference, WithContext(RenderGoldenScene(gpu, name, options), "rendering the far twin's reference"));
			return images;
		}

		Result<Image> ComposeImageGrid(std::span<const Image> images, uint32_t columns)
		{
			if (images.empty() || columns == 0)
				return MakeError(ErrorCode::InvalidArgument, "an image grid needs images ({}) and columns ({})", images.size(), columns);
			const Image& first = images.front();
			for (size_t index = 0; index < images.size(); ++index)
			{
				const Image& image = images[index];
				if (!image.IsValid() || image.Width != first.Width || image.Height != first.Height || image.Format != first.Format)
				{
					return MakeError(ErrorCode::InvalidArgument, "image {} of the grid ({}x{}) does not match the first ({}x{}) or is invalid", index, image.Width,
						image.Height, first.Width, first.Height);
				}
			}

			// Cells past the last image (a last row that is not full) stay zero.
			const uint32_t count = static_cast<uint32_t>(images.size());
			const uint32_t rows = (count + columns - 1) / columns;
			ENGINE_TRY_ASSIGN(Image grid, CreateImage(first.Width * columns, first.Height * rows, first.Format));
			const size_t cellPitch = first.GetRowPitch();
			const size_t gridPitch = grid.GetRowPitch();
			for (uint32_t index = 0; index < count; ++index)
			{
				const size_t cellX = index % columns;
				const size_t cellY = index / columns;
				for (uint32_t row = 0; row < first.Height; ++row)
				{
					const std::span<const std::byte> source = images[index].GetRow(row);
					const size_t offset = (cellY * first.Height + row) * gridPitch + cellX * cellPitch;
					std::ranges::copy(source, grid.Pixels.begin() + static_cast<std::ptrdiff_t>(offset));
				}
			}
			return grid;
		}

	}

}
