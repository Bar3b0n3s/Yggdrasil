#include "EnginePCH.h"
#include "Engine/Scene/RenderAnnotations.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/EnvironmentData.h"
#include "Engine/Asset/MaterialData.h"
#include "Engine/Asset/MeshData.h"
#include "Engine/Renderer/RenderStaticSet.h"
#include "Engine/Scene/ColliderDebugDraw.h"
#include "Engine/Scene/Components/AudioListenerComponent.h"
#include "Engine/Scene/Components/AudioPortalComponent.h"
#include "Engine/Scene/Components/AudioReverbZoneComponent.h"
#include "Engine/Scene/Components/AudioRoomComponent.h"
#include "Engine/Scene/Components/AudioSourceComponent.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/DecalComponent.h"
#include "Engine/Scene/Components/DirectionalLightComponent.h"
#include "Engine/Scene/Components/Light2DComponent.h"
#include "Engine/Scene/Components/MeshRendererComponent.h"
#include "Engine/Scene/Components/PointLightComponent.h"
#include "Engine/Scene/Components/SpotLightComponent.h"
#include "Engine/Scene/Components/WaterComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/JointDebugDraw.h"
#include "Engine/Scene/NavigationDebugDraw.h"
#include "Engine/Scene/RenderExtraction.h"
#include "Engine/Scene/RopeDebugDraw.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/UiExtraction.h"
#include "Engine/Scene/VehicleDebugDraw.h"
#include "Engine/Scene/WaterQueries.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>
#include <utility>
#include <vector>

namespace Engine {

	namespace Utils {

		static bool IsFiniteAnnotationVector(const glm::vec3& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		}

		static bool HasPositiveComponent(const glm::vec3& value)
		{
			return std::max({ value.x, value.y, value.z }) > 0;
		}

		// M47 (Docs/Decisions/0065-m47-water.md decision 3): the outline's colour, a water blue no collider category uses.
		constexpr glm::vec4 WaterVolumeColor = glm::vec4(0.2f, 0.65f, 1.0f, 1.0f);
		// M56: an AudioReverbZone's outline, in the audio icons' green.
		constexpr glm::vec4 ReverbZoneColor = glm::vec4(0.4f, 1.0f, 0.6f, 1.0f);
		// M59: a Decal's box, in an orange no other outline uses.
		constexpr glm::vec4 DecalBoxColor = glm::vec4(1.0f, 0.55f, 0.15f, 1.0f);
		// M72: an AudioRoom's box and an AudioPortal's opening in the audio green, an Outdoor room's box in a lighter green; the
		// portal's arrow reaches this far beyond its depth along its +Z, with a head this long.
		constexpr glm::vec4 AudioRoomColor = ReverbZoneColor;
		constexpr glm::vec4 OutdoorAudioRoomColor = glm::vec4(0.75f, 1.0f, 0.82f, 1.0f);
		constexpr glm::vec4 AudioPortalColor = ReverbZoneColor;
		constexpr float AudioPortalArrowLength = 0.5f;
		constexpr float AudioPortalArrowHead = 0.15f;

		// A Rectangle water's volume as a box: its footprint (the frame's axes, the half extents in world metres) from Depth
		// below its base to Headroom above it. The frame's X and Z axes and +Y are a rotation (MakeWaterFrame), turned into a
		// quaternion without a CRT transcendental (Scene is on the simulation path's lint rule).
		static void AddWaterVolumeOutline(DebugDrawList& debug, const ResolvedWater& water)
		{
			const WaterFrame& frame = water.Surface.Frame;
			const glm::vec3 center(glm::dvec3(frame.Origin.x, frame.Origin.y + (water.Headroom - water.Depth) * 0.5, frame.Origin.z));
			const glm::vec3 halfExtents(glm::dvec3(water.HalfExtents.x, (water.Depth + water.Headroom) * 0.5, water.HalfExtents.y));
			const glm::mat3 axes(glm::vec3(static_cast<float>(frame.AxisX.x), 0.0f, static_cast<float>(frame.AxisX.y)), glm::vec3(0.0f, 1.0f, 0.0f),
				glm::vec3(static_cast<float>(frame.AxisZ.x), 0.0f, static_cast<float>(frame.AxisZ.y)));
			if (IsFiniteAnnotationVector(center) && IsFiniteAnnotationVector(halfExtents))
				debug.AddBox(center, halfExtents, glm::normalize(glm::quat_cast(axes)), WaterVolumeColor);
		}

		// M56 (Docs/Decisions/0076-m56-audio-effects-and-ambience.md decision 3J): an AudioReverbZone's volume at the entity's
		// rendered pose, as the listener's blend measures it (Scene/AudioReverbZones.h): a box of HalfExtents along the
		// entity's axes, each scaled by its axis, or a sphere of Radius scaled by the longest axis.
		static void AddReverbZoneOutline(DebugDrawList& debug, const AudioReverbZoneComponent& zone, const glm::mat4& world)
		{
			const glm::vec3 center(world[3]);
			const glm::vec3 scale(glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])), glm::length(glm::vec3(world[2])));
			if (!IsFiniteAnnotationVector(center) || !IsFiniteAnnotationVector(scale) || scale.x <= 0.0f || scale.y <= 0.0f || scale.z <= 0.0f)
				return;
			if (zone.Shape == AudioZoneShape::Sphere)
			{
				const float radius = zone.Radius * std::max({ scale.x, scale.y, scale.z });
				if (std::isfinite(radius))
					debug.AddSphere(center, radius, ReverbZoneColor);
				return;
			}
			const glm::mat3 axes(glm::vec3(world[0]) / scale.x, glm::vec3(world[1]) / scale.y, glm::vec3(world[2]) / scale.z);
			const glm::vec3 halfExtents = zone.HalfExtents * scale;
			if (IsFiniteAnnotationVector(halfExtents))
				debug.AddBox(center, halfExtents, glm::normalize(glm::quat_cast(axes)), ReverbZoneColor);
		}

		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3J): a Decal's projection box at the entity's rendered
		// pose, as extraction places it (Scene/RenderExtraction.h's DecalItem::World): Size along the entity's axes, each scaled
		// by its axis, centred on the entity; it projects along the entity's -Y.
		static void AddDecalBox(DebugDrawList& debug, const DecalComponent& decal, const glm::mat4& world)
		{
			const glm::vec3 center(world[3]);
			const glm::vec3 scale(glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])), glm::length(glm::vec3(world[2])));
			if (!IsFiniteAnnotationVector(center) || !IsFiniteAnnotationVector(scale) || scale.x <= 0.0f || scale.y <= 0.0f || scale.z <= 0.0f)
				return;
			const glm::mat3 axes(glm::vec3(world[0]) / scale.x, glm::vec3(world[1]) / scale.y, glm::vec3(world[2]) / scale.z);
			const glm::vec3 halfExtents = decal.Size * scale * 0.5f;
			if (IsFiniteAnnotationVector(halfExtents))
				debug.AddBox(center, halfExtents, glm::normalize(glm::quat_cast(axes)), DecalBoxColor);
		}

		// M72: a box of `halfExtents` along the entity's axes at its rendered pose, each scaled by its axis, as the occlusion model
		// measures an AudioRoom and an AudioPortal (Scene/AudioPropagation.h); nullopt for a degenerate pose.
		struct AnnotationBox
		{
			glm::vec3 Center{ 0.0f };
			glm::vec3 HalfExtents{ 0.0f };
			glm::quat Rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
		};

		static std::optional<AnnotationBox> MakeAnnotationBox(const glm::vec3& halfExtents, const glm::mat4& world)
		{
			const glm::vec3 center(world[3]);
			const glm::vec3 scale(glm::length(glm::vec3(world[0])), glm::length(glm::vec3(world[1])), glm::length(glm::vec3(world[2])));
			if (!IsFiniteAnnotationVector(center) || !IsFiniteAnnotationVector(scale) || scale.x <= 0.0f || scale.y <= 0.0f || scale.z <= 0.0f)
				return std::nullopt;
			const glm::mat3 axes(glm::vec3(world[0]) / scale.x, glm::vec3(world[1]) / scale.y, glm::vec3(world[2]) / scale.z);
			const glm::vec3 scaled = halfExtents * scale;
			if (!IsFiniteAnnotationVector(scaled))
				return std::nullopt;
			return AnnotationBox{ .Center = center, .HalfExtents = scaled, .Rotation = glm::normalize(glm::quat_cast(axes)) };
		}

		// M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3J): an AudioRoom's box, where the
		// occlusion model finds a point in it.
		static void AddAudioRoomOutline(DebugDrawList& debug, const AudioRoomComponent& room, const glm::mat4& world)
		{
			if (const std::optional<AnnotationBox> box = MakeAnnotationBox(room.HalfExtents, world))
				debug.AddBox(box->Center, box->HalfExtents, box->Rotation, room.Outdoor ? OutdoorAudioRoomColor : AudioRoomColor);
		}

		// M72: an AudioPortal's opening (its box: half width, half height and half depth) and a short arrow along its +Z, the side
		// the model looks for its second room on.
		static void AddAudioPortalOutline(DebugDrawList& debug, const AudioPortalComponent& portal, const glm::mat4& world)
		{
			const std::optional<AnnotationBox> box = MakeAnnotationBox(portal.HalfExtents, world);
			if (!box.has_value())
				return;
			debug.AddBox(box->Center, box->HalfExtents, box->Rotation, AudioPortalColor);
			const glm::vec3 tip = box->Center + box->Rotation * glm::vec3(0.0f, 0.0f, box->HalfExtents.z + AudioPortalArrowLength);
			if (IsFiniteAnnotationVector(tip))
				debug.AddArrow(box->Center, tip, AudioPortalArrowHead, AudioPortalColor);
		}

		static bool IsContributingRenderLight(const LightData& light)
		{
			const glm::vec3 radiance = light.Color * light.Intensity;
			if (!IsFiniteAnnotationVector(light.Color) || !std::isfinite(light.Intensity)
				|| !IsFiniteAnnotationVector(radiance) || !HasPositiveComponent(radiance))
				return false;
			if (light.Type != RenderLightType::Point && (!IsFiniteAnnotationVector(light.Direction) || !(glm::length(light.Direction) > 0)))
				return false;
			if (light.Type == RenderLightType::Directional)
				return true;
			return IsFiniteAnnotationVector(light.Position) && std::isfinite(light.Range) && light.Range > 0 && std::isfinite(light.SourceRadius)
				&& (light.Type != RenderLightType::Spot || (std::isfinite(light.InnerConeAngle) && std::isfinite(light.OuterConeAngle)));
		}

	}

	Status AppendRenderAnnotations(const Scene& scene, AssetManager& assets, const PhysicsLayerTable& layers,
		const PhysicsSystem* physics, RenderSnapshot& snapshot, const Physics2DSystem* physics2D, NavigationDebugDrawLog* navigationLog)
	{
		const RenderAnnotations& options = snapshot.Annotations;
		if (!std::isfinite(snapshot.Alpha) || snapshot.Alpha < 0 || snapshot.Alpha > 1
			|| std::to_underlying(options.Labels) > std::to_underlying(RenderAnnotationLabels::Explicit)
			|| (options.Labels != RenderAnnotationLabels::Explicit && !options.LabelEntities.empty()))
			return MakeError(ErrorCode::InvalidArgument, "invalid render annotation options or alpha");
		// M22 (Docs/Decisions/0033-m22-contract.md decision 9): the UI elements' outlines and labels, in scene pixels, whether or
		// not the view has a camera (a view without a primary camera draws its UI), so the call precedes the camera early return
		// that the mesh and light paths follow (the ADR's W22.1 review). It cannot fail, so the append stays atomic.
		AppendUiRenderAnnotations(scene, snapshot);
		if (!snapshot.HasCamera)
			return {};
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3C, the one rebase point): every drawing below is
		// built absolute, as its producers emit it, and is rebased into the snapshot's render space at the end.
		DebugDrawList debug = snapshot.AnnotationDraw;
		const size_t existing = debug.GetSize();
		// A copy from the snapshot's memory resource (RenderSnapshot.h), so the assignment below moves it back without copying.
		std::pmr::vector<RenderIcon> icons(snapshot.Icons, snapshot.Icons.get_allocator());
		const bool addIcons = HasFlag(snapshot.Flags, RenderViewFlags::EditorOverlays) && HasFlag(snapshot.Flags, RenderViewFlags::Icons);
		for (const UUID id : scene.GetCanonicalOrder())
		{
			const ConstEntity entity = scene.FindEntityByID(id);
			if (!entity.IsValid() || !entity.IsActive())
				continue;
			const glm::mat4 world = ComputeRenderedWorldMatrix(entity, snapshot.Alpha);
			const glm::vec3 position(world[3]);
			if (!Utils::IsFiniteAnnotationVector(position))
				continue;
			// M68: the icons and the in-front test in the snapshot's render space.
			const glm::vec3 relative = ToRenderSpace(position, snapshot.Origin);
			const bool inFront = (snapshot.Camera.View * glm::vec4(relative, 1)).z < 0;
			const bool label = options.Labels == RenderAnnotationLabels::All
				|| (options.Labels == RenderAnnotationLabels::Selected && std::ranges::find(snapshot.SelectedEntities, id) != snapshot.SelectedEntities.end())
				|| (options.Labels == RenderAnnotationLabels::Explicit && std::ranges::find(options.LabelEntities, id) != options.LabelEntities.end());
			if (label && inFront)
				debug.AddText(position, std::format("{} {}", entity.GetName(), id.ToString().substr(0, 6)), 16, glm::vec4(1), 0, DebugDepthMode::OnTop);
			if (options.Axes)
			{
				debug.AddLine(position, position + glm::vec3(1, 0, 0), glm::vec4(1, 0, 0, 1));
				debug.AddLine(position, position + glm::vec3(0, 1, 0), glm::vec4(0, 1, 0, 1));
				debug.AddLine(position, position + glm::vec3(0, 0, 1), glm::vec4(0, 0, 1, 1));
			}
			if (options.Bounds)
				if (const auto* mesh = entity.TryGetComponent<MeshRendererComponent>(); mesh != nullptr && mesh->Visible && mesh->Mesh.IsValid())
				{
					const Aabb bounds = assets.GetOrPlaceholder<MeshData>(mesh->Mesh.GetHandle())->Bounds.Transformed(world);
					if (!bounds.IsEmpty() && Utils::IsFiniteAnnotationVector(bounds.Min) && Utils::IsFiniteAnnotationVector(bounds.Max))
						debug.AddBox(bounds.GetCenter(), bounds.GetSize() * 0.5f, glm::quat(1, 0, 0, 0), glm::vec4(1, 1, 0, 1));
				}
			if (addIcons && inFront)
			{
				const auto add = [&icons, relative, id](RenderIconKind kind, const glm::vec4& color)
				{
					icons.push_back({ .Kind = kind, .Position = relative, .Color = color, .Entity = id });
				};
				if (entity.HasComponent<CameraComponent>())
					add(RenderIconKind::Camera, glm::vec4(0.5f, 0.8f, 1, 1));
				if (entity.HasComponent<DirectionalLightComponent>())
					add(RenderIconKind::DirectionalLight, glm::vec4(1, 0.9f, 0.3f, 1));
				if (entity.HasComponent<PointLightComponent>())
					add(RenderIconKind::PointLight, glm::vec4(1, 0.9f, 0.3f, 1));
				if (entity.HasComponent<SpotLightComponent>())
					add(RenderIconKind::SpotLight, glm::vec4(1, 0.9f, 0.3f, 1));
				if (entity.HasComponent<AudioSourceComponent>())
					add(RenderIconKind::AudioSource, glm::vec4(0.4f, 1, 0.6f, 1));
				if (entity.HasComponent<AudioListenerComponent>())
					add(RenderIconKind::AudioListener, glm::vec4(0.4f, 1, 0.6f, 1));
				// M21 (C21.2, Docs/Decisions/0032-m21-contract.md decision 20): a 2D light shows where it is in its own colour.
				if (const auto* light2D = entity.TryGetComponent<Light2DComponent>())
					add(RenderIconKind::PointLight, glm::vec4(light2D->Color, 1.0f));
			}
			// M47 (Docs/Decisions/0065-m47-water.md decision 3; phase 8's ledger: after M45's region): with the editor's overlays, a
			// Rectangle Water's volume is outlined at its rendered pose, where it masks the Ocean and holds its own water; an
			// Ocean is unbounded and draws no outline.
			if (HasFlag(snapshot.Flags, RenderViewFlags::EditorOverlays))
			{
				if (const auto* water = entity.TryGetComponent<WaterComponent>(); water != nullptr && water->Shape == WaterShape::Rectangle)
					Utils::AddWaterVolumeOutline(debug, ResolveWater(*water, world, id));
				// M56 (Docs/Decisions/0076-m56-audio-effects-and-ambience.md decision 3J; phase 10's ledger: after M47's Water
				// outline): an AudioReverbZone's box or sphere, where the listener hears its reverb.
				if (const auto* zone = entity.TryGetComponent<AudioReverbZoneComponent>())
					Utils::AddReverbZoneOutline(debug, *zone, world);
				// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3J; phase 11's ledger: after M56's zone outline): a
				// Decal's projection box. A decal takes no pick id: it is selected in the hierarchy.
				if (const auto* decal = entity.TryGetComponent<DecalComponent>())
					Utils::AddDecalBox(debug, *decal, world);
				// M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3J; phase 14's ledger: after M59's
				// decal box): an AudioRoom's box and an AudioPortal's opening, as sound through walls measures them.
				if (const auto* room = entity.TryGetComponent<AudioRoomComponent>())
					Utils::AddAudioRoomOutline(debug, *room, world);
				if (const auto* portal = entity.TryGetComponent<AudioPortalComponent>())
					Utils::AddAudioPortalOutline(debug, *portal, world);
			}
		}
		if (HasFlag(snapshot.Flags, RenderViewFlags::Colliders))
		{
			AppendColliderDebugDraw(BuildColliderDebugDraw(scene, layers, physics, &assets, { .Alpha = snapshot.Alpha }), debug);
			// M21 (decision 28): the 2D colliders after the 3D ones, told asleep from awake by the session's 2D system.
			AppendColliderDebugDraw(BuildCollider2DDebugDraw(scene, layers, physics2D, &assets, { .Alpha = snapshot.Alpha }), debug);
			// M37 (Docs/Decisions/0054-m37-joints.md decision 11): the joints after the colliders, at the snapshot's alpha.
			AppendJointDebugDraw(BuildJointDebugDraw(scene, layers, physics, snapshot.Alpha), debug);
			// M44 (Docs/Decisions/0062-m44-wheeled-vehicles.md decision 3): the vehicles' wheels after the joints, at the snapshot's
			// alpha.
			AppendVehicleDebugDraw(BuildVehicleDebugDraw(scene, layers, physics, snapshot.Alpha), debug);
			// M70 (Docs/Decisions/0094-m70-ropes.md decision 3I): the ropes after the vehicles, at the snapshot's alpha.
			AppendRopeDebugDraw(BuildRopeDebugDraw(scene, layers, physics, snapshot.Alpha), debug);
		}
		// M30 (Docs/Decisions/0045-m30-navigation.md decision 12): the baked navigation mesh's polygon edges, after the colliders,
		// at their own colour: the mesh has no pose, so the snapshot's interpolation alpha does not apply to it.
		if (HasFlag(snapshot.Flags, RenderViewFlags::Navigation))
			static_cast<void>(AppendNavigationDebugDraw(scene, assets, debug, navigationLog));
		debug.Rebase(snapshot.Origin, existing); // M68
		snapshot.AnnotationDraw = std::move(debug);
		snapshot.Icons = std::move(icons);
		return {};
	}

	Result<RenderSceneValidation> EvaluateRenderSceneValidation(const Scene& scene, AssetManager& assets, std::span<const std::string> renderLayers)
	{
		RenderExtractionRequest request;
		request.RenderLayers.assign(renderLayers.begin(), renderLayers.end());
		ENGINE_TRY_ASSIGN(const RenderSnapshot snapshot, ExtractRenderSnapshot(scene, request));
		RenderSceneValidation result;
		bool illumination = false;
		for (const LightData& light : snapshot.Lights)
			if (Utils::IsContributingRenderLight(light))
			{
				illumination = true;
				if (light.Type == RenderLightType::Spot && light.CastShadows)
					++result.ShadowedSpotLights;
				if (light.Type == RenderLightType::Point && light.CastShadows)
					++result.ShadowedPointLights;
			}
		const RenderEnvironment& environment = snapshot.Environment;
		if (!std::isfinite(environment.Intensity) || !Utils::IsFiniteAnnotationVector(environment.FallbackColor))
			return MakeError(ErrorCode::InvalidArgument, "environment illumination must be finite");
		glm::vec3 ambient = environment.FallbackColor;
		if (environment.Environment.IsValid())
		{
			const auto loaded = assets.Load(environment.Environment);
			if (loaded)
				if (const auto map = AssetCast<EnvironmentData>(*loaded))
					ambient = map->IrradianceSH9[0];
		}
		if (!Utils::IsFiniteAnnotationVector(ambient) || !Utils::IsFiniteAnnotationVector(ambient * environment.Intensity))
			return MakeError(ErrorCode::InvalidArgument, "environment irradiance must be finite");
		// M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3): an enabled Sky lights the scene in the Environment's
		// place, so beside one only the Sky's Intensity counts (the W45.2 review's finding 3: the Environment, its fallback colour
		// included, is unused).
		if (snapshot.Sky.Enabled)
			illumination = illumination || snapshot.Sky.Intensity > 0.0f;
		else
			illumination = illumination || (environment.Intensity > 0 && Utils::HasPositiveComponent(ambient));
		bool needsLighting = false;
		// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3): the dynamic items and the static set's.
		std::vector<const MeshDrawItem*> items;
		items.reserve(snapshot.Meshes.size());
		for (const MeshDrawItem& item : snapshot.Meshes)
			items.push_back(&item);
		if (snapshot.StaticSet != nullptr)
		{
			for (const Ref<const RenderStaticCell>& cell : snapshot.StaticSet->Cells)
			{
				for (const MeshDrawItem& item : cell->Items)
					items.push_back(&item);
			}
		}
		for (const MeshDrawItem* drawn : items)
		{
			const MeshDrawItem& item = *drawn;
			const auto mesh = assets.GetOrPlaceholder<MeshData>(item.Mesh);
			for (const MeshSubmesh& submesh : mesh->Submeshes)
			{
				if (submesh.IndexCount == 0)
					continue;
				AssetHandle material = BuiltinAssetHandles::DefaultMaterial;
				if (submesh.MaterialSlot < mesh->Slots.size() && mesh->Slots[submesh.MaterialSlot].DefaultMaterial.IsValid())
					material = mesh->Slots[submesh.MaterialSlot].DefaultMaterial;
				if (submesh.MaterialSlot < item.Materials.size() && item.Materials[submesh.MaterialSlot].IsValid())
					material = item.Materials[submesh.MaterialSlot];
				const auto data = assets.GetOrPlaceholder<MaterialData>(material);
				const glm::vec3 emission = data->Emissive * data->EmissiveStrength;
				if (!Utils::IsFiniteAnnotationVector(data->Emissive) || !std::isfinite(data->EmissiveStrength) || !Utils::IsFiniteAnnotationVector(emission))
					return MakeError(ErrorCode::InvalidArgument, "material emission must be finite");
				needsLighting = needsLighting || !Utils::HasPositiveComponent(emission);
			}
		}
		result.NoLighting = needsLighting && !illumination;
		return result;
	}

}
