#include "EnginePCH.h"
#include "Engine/Renderer/SceneRenderer.h"

#include "Engine/Core/Assert.h"
#include "Engine/Graphics/GpuOutOfMemory.h"
#include "Engine/Renderer/Private/SceneRendererState.h"
#include "Engine/Renderer/VolumetricFog.h"
#include "Engine/Renderer/VolumetricFogPass.h"
#include "Shared/FogConstants.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>

// The scene renderer's volumetric fog (M64, Docs/Decisions/0086-m64-volumetric-light.md decisions 3C and 3E; Architecture §8.3
// "Volumetric fog"): the view's volume in the Prepare stage and the VolumetricFog row at the Ambient stage's end. The views
// (decision 3E): a Lit main view with a camera outside the wireframe whose fog is on (the scene and game views, and the photos
// a host renders) lights the snapshot's VolumetricFog in a volume of its own; a texture view's render, the mirror views (their
// own fog constants carry none), the probe captures (whose snapshot has none), the data, material and Overdraw views and the
// wireframe have none, and fog analytically where they fog at all. A view without a volume keeps FogConstants' VolumeDistance
// and VolumeSlices 0 and binds the pipeline set's neutral volume, so every pass runs exactly the analytic fog's arithmetic.
//
// M66 (Docs/Decisions/0089-m66-smooth-volumetric-light.md decisions 3C and 3D): the view's volume history. Two packed volumes
// of the grid's size, created with the volume in one attempt; the render reads the one the last render wrote and writes the
// other, and the history continues only while the snapshot continues its own (CameraData::PreviousViewProjection), the last
// render recorded the volume and its history on the same grid and the view keeps its projection kind. The next render
// reprojects it through what the recording render kept (its matrix, kind, far depth and clip planes). Its count n
// (FogVolumeHistoryFrames) sets the jitter's frame and the blend's weight; a render that does not continue it is a reset render
// (n 0, weight 1, no history read).

namespace Engine {

	void SceneRenderer::State::PrepareVolumetricFog(Detail::SceneRendererFrame& frame)
	{
		RecordedFogVolume = nullptr;
		frame.VolumetricFog = false;
		frame.VolumeGrid = {};
		FogVolumeHistoryRead = 0;
		const RenderSnapshot& snapshot = *frame.Snapshot;
		if (!frame.HasCamera || !frame.IsLit || frame.Wireframe || frame.TextureView != nullptr || !snapshot.Fog.Enabled || !snapshot.VolumetricFog.Enabled)
		{
			// A render without the volume ends its history (decision 3D).
			FogVolumeHistoryValid = false;
			return;
		}
		const VolumetricFogGrid grid = MakeVolumetricFogGrid(snapshot.VolumetricFog, Targets.Width, Targets.Height, frame.Camera.FarClip);
		if (grid.IsEmpty())
		{
			FogVolumeHistoryValid = false;
			return;
		}
		// The volume, its two histories and its constants, before any pass records and before the render takes a mirror
		// reference (their creation may trim): at the view's first render with a volume, and again when the grid's size
		// changes. Each attempt creates aside and replaces the view's objects only when every creation succeeded, so a failed
		// attempt leaves the view as it was (Graphics/GpuOutOfMemory.h); a volume that cannot be created leaves the view with the
		// analytic fog this render, its error kept, and ends the history.
		const bool resized = FogVolume == nullptr || FogVolumeHistory[0] == nullptr || FogVolumeHistory[1] == nullptr || FogVolumeGrid.Columns != grid.Columns
			|| FogVolumeGrid.Rows != grid.Rows || FogVolumeGrid.Slices != grid.Slices;
		if (resized || VolumetricFogConstantsBuffer == nullptr)
		{
			const Status created = RetryAfterTrim(*Device, "a view's volumetric fog", [this, &grid, resized]() -> Status
			{
				nvrhi::BufferHandle constants = VolumetricFogConstantsBuffer;
				if (constants == nullptr)
				{
					ENGINE_TRY_ASSIGN(constants, Device->CreateBuffer(VolumetricFogPass::GetConstantsDesc()));
				}
				nvrhi::TextureHandle volume = FogVolume;
				std::array<nvrhi::TextureHandle, 2> history = FogVolumeHistory;
				if (resized)
				{
					ENGINE_TRY_ASSIGN(volume, Device->CreateTexture(VolumetricFogPass::GetVolumeDesc(grid)));
					for (nvrhi::TextureHandle& texture : history)
					{
						ENGINE_TRY_ASSIGN(texture, Device->CreateTexture(VolumetricFogPass::GetHistoryDesc(grid)));
					}
				}
				VolumetricFogConstantsBuffer = std::move(constants);
				if (resized)
				{
					VolumetricFogBindings.Clear();
					FogVolume = std::move(volume);
					FogVolumeHistory = std::move(history);
					FogVolumeGrid = grid;
					FogVolumeHistoryIndex = 0;
					FogVolumeHistoryValid = false;
				}
				return {};
			});
			if (!created.has_value())
			{
				frame.KeepFirstError(created);
				FogVolumeHistoryValid = false;
				return;
			}
		}
		frame.VolumetricFog = true;
		frame.VolumeGrid = grid;
		// The history continues while the snapshot continues its own (a cut ends it), the last render recorded it and the view
		// keeps its projection kind (decision 3D); it is reprojected through the recording render's matrix and depths, never
		// the snapshot's previous camera, which a render that returned before recording may have moved (the W66.2 review's
		// finding 1). The clamp applies only in a live frame in which the scene that lights the volume changed since that
		// render: the view, the light list (this render's, built before) or the VolumetricFog (decision 4.8's keyed clamp).
		const CameraData& camera = frame.Camera;
		const glm::mat4 viewProjection = camera.Projection * camera.View;
		const bool orthographic = camera.ProjectionKind == RenderProjection::Orthographic;
		const bool continues = FogVolumeHistoryValid && camera.PreviousViewProjection.has_value() && orthographic == FogVolumeHistoryOrthographic;
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3G): across an origin move the history is reprojected
		// through its recording view times T(Origin - its Origin), in double, so it sees this render space; the move's frame
		// then clamps once (its relative lights changed), as decision 3G accepts.
		const glm::dvec3 moved = snapshot.Origin - FogVolumeHistoryOrigin;
		const glm::mat4 previousViewProjection = moved == glm::dvec3(0.0)
			? FogVolumeHistoryViewProjection
			: glm::mat4(glm::dmat4(FogVolumeHistoryViewProjection) * glm::translate(glm::dmat4(1.0), moved));
		const bool changed = !continues
			|| IsVolumetricFogLightingChanged(viewProjection, previousViewProjection, Lights, FogVolumeHistoryLights, snapshot.VolumetricFog,
				FogVolumeHistoryMedium);
		const VolumetricFogHistoryInputs history{ .Valid = continues,
			.Frames = continues ? FogVolumeHistoryFrames : 0U,
			.PreviousViewProjection = previousViewProjection,
			.PreviousFarDepth = FogVolumeHistoryFarDepth,
			.PreviousOrthographic = FogVolumeHistoryOrthographic,
			.PreviousNearClip = FogVolumeHistoryNearClip,
			.PreviousFarClip = FogVolumeHistoryFarClip,
			.Changed = changed,
			.DeltaTime = camera.DeltaTime };
		frame.VolumeConstants = MakeVolumetricFogConstants(snapshot.VolumetricFog, grid, Targets.Width, Targets.Height, history);
		// A history the constants do not read (weight 1: none, or one MakeVolumetricFogConstants refuses) is a reset render,
		// whose record holds one render.
		FogVolumeHistoryRead = frame.VolumeConstants.Temporal.w < 1.0f ? history.Frames : 0U;
	}

	void SceneRenderer::State::RecordVolumetricFog(Detail::SceneRendererFrame& frame)
	{
		if (!frame.VolumetricFog)
			return;
		ENGINE_CORE_ASSERT(Pipelines->VolumetricFog != nullptr, "the pipeline set has no VolumetricFog pass");
		nvrhi::ICommandList& commandList = *frame.CommandList;
		const uint32_t written = 1U - FogVolumeHistoryIndex;
		const Status recorded = Pipelines->VolumetricFog == nullptr
			? MakeError(ErrorCode::InvalidState, "the scene renderer's pipelines have no VolumetricFog pass; the view fogs analytically")
			: Pipelines->VolumetricFog->Record(commandList, *frame.Recording, VolumetricFogBindings,
				  { .Grid = frame.VolumeGrid,
					  .Constants = frame.VolumeConstants,
					  .ViewConstants = ViewConstantsBuffer,
					  .ShadowConstants = ShadowConstantsBuffer,
					  .ClusterConstants = LightClusterConstantsBuffer,
					  .FogConstants = FogConstantsBuffer,
					  .VolumeConstants = VolumetricFogConstantsBuffer,
					  .Lights = LightBuffer,
					  .ShadowCascades = frame.Cascades.Count != 0 ? Targets.Cascades.Get() : Pipelines->EmptyCascades.Get(),
					  .ShadowAtlas = !frame.Spots.Tiles.empty() ? Targets.SpotAtlas.Get() : Pipelines->EmptyAtlas.Get(),
					  .ClusterMasks = LightClusterBuffer,
					  .PointShadows = !frame.Points.Lights.empty() ? Targets.PointShadowMaps.Get() : Pipelines->EmptyPointShadows.Get(),
					  .PointShadowsHalf = Detail::HasHalfTierPointShadow(frame.Points) ? Targets.PointShadowMapsHalf.Get() : Pipelines->EmptyPointShadows.Get(),
					  .ShadowCompare = Pipelines->ShadowCompare,
					  .Volume = FogVolume,
					  .HistoryIn = FogVolumeHistory[FogVolumeHistoryIndex],
					  .HistoryOut = FogVolumeHistory[written] });
		if (recorded)
		{
			RecordedFogVolume = FogVolume;
			frame.VolumetricFroxels = static_cast<uint32_t>(std::min<uint64_t>(frame.VolumeGrid.GetFroxelCount(), std::numeric_limits<uint32_t>::max()));
			// M66 (decision 3D): the history this render wrote, one render more, and the view the next reprojects it from.
			FogVolumeHistoryIndex = written;
			FogVolumeHistoryValid = true;
			FogVolumeHistoryFrames = FogVolumeHistoryRead + (FogVolumeHistoryRead < std::numeric_limits<uint32_t>::max() ? 1U : 0U);
			FogVolumeHistoryViewProjection = frame.Camera.Projection * frame.Camera.View;
			FogVolumeHistoryOrigin = frame.Snapshot->Origin; // M68
			FogVolumeHistoryOrthographic = frame.Camera.ProjectionKind == RenderProjection::Orthographic;
			FogVolumeHistoryFarDepth = frame.VolumeGrid.FarDepth;
			FogVolumeHistoryNearClip = frame.Camera.NearClip;
			FogVolumeHistoryFarClip = frame.Camera.FarClip;
			FogVolumeHistoryLights.assign(Lights.begin(), Lights.end());
			FogVolumeHistoryMedium = frame.Snapshot->VolumetricFog;
			return;
		}
		// The view fogs analytically: the two fields the fogged passes read are cleared in the view's constants, written before
		// the Ambient stage, so no pass samples a volume this row did not write. writeBuffer leaves the buffer in CopyDest, and
		// NVRHI places no barrier between two writes in one state: settling it in ConstantBuffer first completes the view's
		// write, so this one's own barrier back to CopyDest orders it after (RecordSkyResultCopies' rule). The history ends.
		frame.KeepFirstError(recorded);
		frame.VolumetricFog = false;
		FogVolumeHistoryValid = false;
		frame.Fog.VolumeDistance = 0.0f;
		frame.Fog.VolumeSlices = 0;
		commandList.setBufferState(FogConstantsBuffer, nvrhi::ResourceStates::ConstantBuffer);
		commandList.commitBarriers();
		const std::array<uint32_t, 2> cleared{};
		commandList.writeBuffer(FogConstantsBuffer, cleared.data(), sizeof(cleared), offsetof(FogConstants, VolumeDistance));
	}

	nvrhi::ITexture* SceneRenderer::State::GetFogVolumeBinding(const Detail::SceneRendererFrame& frame) const
	{
		return frame.VolumetricFog && FogVolume != nullptr ? FogVolume.Get() : Pipelines->NeutralFogVolume.Get();
	}

	nvrhi::ITexture* SceneRenderer::GetVolumetricFogTexture() const
	{
		return m_State->RecordedFogVolume.Get();
	}

}
