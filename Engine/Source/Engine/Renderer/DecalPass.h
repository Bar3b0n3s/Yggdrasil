#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Graphics/PipelineFactory.h"
#include "Engine/Renderer/GpuResourceCache.h"
#include "Engine/Renderer/LightClusters.h"
#include "Engine/Renderer/PassBindingCache.h"
#include "Engine/Renderer/RenderStats.h"
#include "Shared/DecalConstants.h"

#include <nvrhi/nvrhi.h>

#include <array>
#include <cstdint>
#include <vector>

// The Decals pass of the clustered decals (M59, Docs/Decisions/0080-m59-decals-and-trails.md decision 3F; Architecture §8.3,
// §8.14): the program Decals (Passes/Decals.slang), two pipelines.
//   - CSClusters, recorded first in the DepthNormal stage under the row Decals when the view keeps a decal: the view's decal
//     cluster masks on the light grid (ComputeLightClusterGrid with MaxDecalsPerView; DecalConstants::Grid.w mask words a
//     cluster), one thread per cluster and word, each the only writer of its word, testing its word's kept decals' bounds
//     (DecalBounds) against its cluster conservatively (Passes/Decals.slang's file comment). The prepass, forward and picking
//     surface functions read the masks (Common/Decals.slang), so the pass reads no depth and runs before the prepass.
//   - The layer fill (VSLayer and PSLayer), which GpuResourceCache::GetDecalLayer runs through PrepareLayerFill (its
//     objects, created before the cache's command list opens) and RecordLayerFill when a material takes a layer of the
//     decal texture arrays: each mip of the layer drawn from the material's set 1 (the Scene program's material layout,
//     shared with the mesh pipelines' MeshBindingLayouts::Material) into the three arrays at once.
// The pass also owns the layers' sampler and the forward set's neutral decal items (GetNeutralItems): DecalConstants with
// Grid.w 0, one DecalRecord, one mask word and a 1 x 1 x 1 array of each layer format, which a view without decals, a
// mirror view and the water bind, so their surface functions run no decal code.
//
// Created by SceneRendererPipelines::CreatePipelines (the placement rule's place 1: the pipelines, their set-0 layouts, the
// fill's sampler and set, and the neutral items); the view's buffers are each SceneRenderer's (place 2), the arrays the
// cache's (place 3). Main thread; no borrowed pointer survives a call.

namespace Engine {

	class GraphicsDevice;

	// What one Record reads and writes, borrowed for the call.
	struct DecalPassInputs
	{
		LightClusterGrid Grid{};                  // the view's decal grid (at least one cluster)
		uint32_t WordCount = 0;                   // DecalConstants::Grid.w: the mask words a cluster, 1 to MaxDecalsPerView / 32
		nvrhi::IBuffer* ViewConstants = nullptr;  // the view's ViewConstants (InverseProjection, the viewport, ProjectionKind)
		nvrhi::IBuffer* DecalConstants = nullptr; // GetConstantsDesc, written by the scene renderer with the view's constants
		nvrhi::IBuffer* Bounds = nullptr;         // the kept decals' DecalBounds, in their blend order
		nvrhi::IBuffer* Masks = nullptr;          // GetMaskBufferDesc of at least the grid's clusters times WordCount
	};

	// A layer fill's objects (DecalPass::PrepareLayerFill): the material's set 1 and, for each mip, a framebuffer of the three
	// arrays' (layer, mip).
	struct DecalLayerFillObjects
	{
		nvrhi::BindingSetHandle MaterialSet{};
		std::array<nvrhi::FramebufferHandle, DecalLayerMipCount> Framebuffers{};
	};

	// The neutral decal items (see the file comment), alive with the pass; Sampler is the decal texture arrays' (s3 of the mesh
	// and terrain sets: anisotropic, clamped to the layer's edge), which every set binds.
	struct DecalNeutralItems
	{
		nvrhi::IBuffer* Constants = nullptr;
		nvrhi::IBuffer* Records = nullptr;
		nvrhi::IBuffer* Masks = nullptr;
		nvrhi::ITexture* BaseColor = nullptr;
		nvrhi::ITexture* Surface = nullptr;
		nvrhi::ITexture* Emissive = nullptr;
		nvrhi::ISampler* Sampler = nullptr;
	};

	class DecalPass
	{
	public:
		// CSClusters and the layer fill.
		static constexpr uint32_t PipelineCount = 2;
		// The threads of one group of CSClusters' dispatch, along x.
		static constexpr uint32_t ThreadGroupSize = 64;

		// Restricts construction to Create; CreateScope still reaches the constructor.
		class ConstructionKey
		{
			ConstructionKey() = default;
			friend class DecalPass;
		};

		explicit DecalPass(ConstructionKey key);
		~DecalPass();

		DecalPass(const DecalPass&) = delete;
		DecalPass& operator=(const DecalPass&) = delete;

		// Creates the pass's pipelines through `pipelines`, their layouts checked against the reflection, the layer fill's set
		// 1 being `materialLayout` (MeshBindingLayouts::Material), and the neutral items. `device` is a documented
		// back-reference that outlives the pass. Errors: those of PipelineFactory and of the creations (Gpu).
		[[nodiscard]] static Result<Scope<DecalPass>> Create(GraphicsDevice& device, PipelineFactory& pipelines, nvrhi::IBindingLayout& materialLayout);
		// The layouts of the pass's two pipelines: DecalClusters (set 0: b0 ViewConstants, b1 DecalConstants, t0 the bounds
		// and u0 the masks) and DecalLayer (set 0: s0 the materials' sampler; set 1: the Scene program's material layout).
		[[nodiscard]] static std::vector<PipelineLayoutDescription> GetLayoutDescriptions();
		// The view's DecalConstants (b9 of the mesh and terrain sets, b1 of CSClusters): a constant buffer kept in
		// ConstantBuffer between command lists.
		[[nodiscard]] static nvrhi::BufferDesc GetConstantsDesc();
		// A structured buffer of `count` (at least one) DecalRecords or DecalBounds, kept in ShaderResource.
		[[nodiscard]] static nvrhi::BufferDesc GetRecordBufferDesc(uint32_t count);
		[[nodiscard]] static nvrhi::BufferDesc GetBoundsBufferDesc(uint32_t count);
		// The masks of `clusterCount` clusters of `wordCount` words (each at least one): a structured buffer of uint with UAVs,
		// kept in ShaderResource.
		[[nodiscard]] static nvrhi::BufferDesc GetMaskBufferDesc(uint32_t clusterCount, uint32_t wordCount);

		// Records the Decals row: CSClusters over every cluster of inputs.Grid into inputs.Masks, after the view's ViewConstants
		// and its DecalConstants and bounds are written. Errors, with nothing recorded: InvalidArgument for a missing buffer,
		// an empty grid, a WordCount of 0 or above MaxDecalsPerView / 32 or a mask buffer smaller than the grid's; those of the
		// binding set's creation (Gpu). Main thread; the command list is open.
		[[nodiscard]] Status Record(nvrhi::ICommandList& commandList, RenderRecordingContext& recording, PassBindingCache& bindings,
			const DecalPassInputs& inputs) const;
		// Creates the objects of the fill of layer `layer` of `arrays` from `material` (GpuResourceCache's DecalLayerFill, before
		// the cache's command list opens): the material's set and each mip's framebuffer of the three arrays. Errors, with none
		// of them kept: InvalidArgument for a layer past the arrays' capacity, a missing array or a material without constants;
		// those of the creations (Gpu).
		[[nodiscard]] Result<DecalLayerFillObjects> PrepareLayerFill(const GpuMaterial& material, const DecalLayerArrays& arrays,
			uint32_t layer) const;
		// Records the fill whose objects PrepareLayerFill made: every mip, the three arrays at once. It creates nothing and
		// cannot fail; the command list is open.
		void RecordLayerFill(nvrhi::ICommandList& commandList, const DecalLayerFillObjects& fill) const;
		// The neutral items and the layers' sampler.
		[[nodiscard]] DecalNeutralItems GetNeutralItems() const;
	private:
		struct State;
		Scope<State> m_State;
	};

}
