#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Graphics/PipelineFactory.h"
#include "Engine/Renderer/PassBindingCache.h"
#include "Engine/Renderer/RenderStats.h"
#include "Engine/Renderer/VolumetricFog.h"

#include <nvrhi/nvrhi.h>

#include <cstdint>
#include <vector>

// The VolumetricFog pass (M64, Docs/Decisions/0086-m64-volumetric-light.md decision 3C; Architecture §8.3 "Volumetric fog"):
// one compute pipeline of the program VolumetricFog (Passes/VolumetricFog.slang) that lights and integrates a Lit main view's
// froxel volume (Renderer/VolumetricFog.h's grid) into its integrated volume, an RGBA16_SFLOAT 3D image of the grid's columns,
// rows and slices, at the Ambient stage's end after SkyLighting: the light clusters, the shadow maps and the fog's horizon are
// written, and no forward pass has run. It dispatches one thread a froxel column, each the only writer of its column's
// texels, so no atomic decides a value and two renders of one snapshot write the same bytes. M66
// (Docs/Decisions/0089-m66-smooth-volumetric-light.md decision 3C): groups of VolumetricFogGroupSize squared threads, each
// marching a VolumetricFogTileSize-square tile of columns that it writes and a one-column apron that completes the tile's 3 x 3
// neighbourhoods (ceil(columns / 8) x ceil(rows / 8) groups); each column's lights' in-scatter is blended with the view's
// history, read from HistoryIn (R32_UINT, RGB9E5, Shared/Rgb9e5.h) and written to HistoryOut, before it is integrated.
//
// The pass is created by SceneRendererPipelines::CreatePipelines (the placement rule's place 1), with the neutral 1 x 1 x 1
// volume (in-scatter 0, transmittance 1) the views without a volume bind; the view's integrated volume, its two histories and
// its constants are each SceneRenderer's (place 2), created by PrepareVolumetricFog through RetryAfterTrim and dropped with
// its state by a device loss's release. Main thread; no borrowed pointer survives Record.

namespace Engine {

	class GraphicsDevice;

	// What one Record reads and writes, borrowed for the call.
	struct VolumetricFogPassInputs
	{
		VolumetricFogGrid Grid{};                    // the view's grid, not empty
		VolumetricFogConstants Constants{};          // MakeVolumetricFogConstants of the view's RenderVolumetricFog on Grid
		nvrhi::IBuffer* ViewConstants = nullptr;     // b0: the view's ViewConstants
		nvrhi::IBuffer* ShadowConstants = nullptr;   // b1: the view's ShadowConstants
		nvrhi::IBuffer* ClusterConstants = nullptr;  // b3: the view's LightClusterConstants
		nvrhi::IBuffer* FogConstants = nullptr;      // b5: the view's FogConstants (its Horizon written by the sky's copy)
		nvrhi::IBuffer* VolumeConstants = nullptr;   // b11: GetConstantsDesc; Record writes Constants into it
		nvrhi::IBuffer* Lights = nullptr;            // t0: the view's light list
		nvrhi::ITexture* ShadowCascades = nullptr;   // t1
		nvrhi::ITexture* ShadowAtlas = nullptr;      // t2
		nvrhi::IBuffer* ClusterMasks = nullptr;      // t11
		nvrhi::ITexture* PointShadows = nullptr;     // t12
		nvrhi::ITexture* PointShadowsHalf = nullptr; // t15
		nvrhi::ISampler* ShadowCompare = nullptr;    // s1: the pipeline set's comparison sampler
		nvrhi::ITexture* Volume = nullptr;           // u0: GetVolumeDesc(Grid)
		// M66 (decision 3F): t3, the history the previous render wrote (GetHistoryDesc(Grid)), read only when Constants'
		// Temporal.w is below 1 (bound, never read, on a reset); u1, the history this render writes (GetHistoryDesc(Grid)).
		nvrhi::ITexture* HistoryIn = nullptr;
		nvrhi::ITexture* HistoryOut = nullptr;
	};

	class VolumetricFogPass
	{
	public:
		static constexpr uint32_t PipelineCount = 1;
		// The integrated volume's format: in-scatter in rgb, transmittance in a.
		static constexpr nvrhi::Format VolumeFormat = nvrhi::Format::RGBA16_FLOAT;
		// M66 (decision 3C): the history's format: the lights' in-scatter of each froxel in RGB9E5 (Shared/Rgb9e5.h).
		static constexpr nvrhi::Format HistoryFormat = nvrhi::Format::R32_UINT;

		// Restricts construction to Create; CreateScope still reaches the constructor.
		class ConstructionKey
		{
			ConstructionKey() = default;
			friend class VolumetricFogPass;
		};

		explicit VolumetricFogPass(ConstructionKey key);
		~VolumetricFogPass();
		VolumetricFogPass(const VolumetricFogPass&) = delete;
		VolumetricFogPass& operator=(const VolumetricFogPass&) = delete;

		// Creates the pass's pipeline through `pipelines`, its layout checked against the reflection. `device` is a documented
		// back-reference that outlives the pass. Errors: those of PipelineFactory (a Gpu error is an out-of-memory creation).
		[[nodiscard]] static Result<Scope<VolumetricFogPass>> Create(GraphicsDevice& device, PipelineFactory& pipelines);

		// The layout of the pass's one pipeline (set 0, compute): b0 ViewConstants, b1 ShadowConstants, b3
		// LightClusterConstants, b5 FogConstants, b11 VolumetricFogConstants, t0 the light list, t1 the shadow cascades, t2 the
		// spot atlas, t3 the previous history (M66, loaded, never sampled), t11 the cluster masks, t12 and t15 the point shadow
		// maps, s1 ShadowCompare, u0 the integrated volume and u1 the history this render writes (M66, R32_UINT).
		[[nodiscard]] static std::vector<PipelineLayoutDescription> GetLayoutDescriptions();

		// The constants: a constant buffer of VolumetricFogConstants kept in ConstantBuffer between command lists.
		[[nodiscard]] static nvrhi::BufferDesc GetConstantsDesc();

		// The integrated volume of `grid` (at least 1 x 1 x 1): RGBA16_SFLOAT 3D, Columns x Rows x Slices, with UAVs, kept in
		// ShaderResource between command lists.
		[[nodiscard]] static nvrhi::TextureDesc GetVolumeDesc(const VolumetricFogGrid& grid);

		// M66 (decision 3C): a history of `grid` (at least 1 x 1 x 1): R32_UINT 3D, Columns x Rows x Slices, with UAVs, kept in
		// ShaderResource between command lists.
		[[nodiscard]] static nvrhi::TextureDesc GetHistoryDesc(const VolumetricFogGrid& grid);

		// Records the VolumetricFog row: writes inputs.Constants into inputs.VolumeConstants, then dispatches every froxel
		// column of inputs.Grid into inputs.Volume and inputs.HistoryOut. Errors, with nothing recorded: InvalidArgument for a
		// missing input, an empty grid, a volume or a history smaller than the grid's, or the same history in and out; those of
		// the binding sets' creation (Gpu). M66: `bindings` keeps this render's set and the next render's (the histories
		// exchanged), so a view's ping-pong never creates a set after its first two. Main thread; the command list is open.
		[[nodiscard]] Status Record(nvrhi::ICommandList& commandList, RenderRecordingContext& recording, PassBindingCache& bindings,
			const VolumetricFogPassInputs& inputs);
	private:
		struct State;
		Scope<State> m_State;
	};

}
