#pragma once

#include <nvrhi/nvrhi.h>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <vector>

// The first use of new textures in a recorded command list (Docs/Decisions/0073-phase-10-setup-follow-ups.md item 2): a pass
// holds a texture it writes a level at a time in its kept state as a whole before the first level is used, so no level moves
// out of the undefined layout on its own. The recorder is a command list that forwards every call to a real one and keeps,
// for each texture it watches, the whole-texture state requests recorded before the texture's first use and the states the
// real list's tracker held for each of the texture's subresources just before that use, which shows the whole texture's
// transition before its first level is written.

namespace Engine {

	namespace Test {

		class TextureFirstUseRecorder final : public nvrhi::ICommandList
		{
		public:
			// One setTextureState over every subresource of a watched texture: the state requested, the tracked state of each
			// subresource just before it (index mip + slice * mip count), and whether barriers were committed after it and before
			// the texture's first use.
			struct WholeRequest
			{
				nvrhi::ResourceStates State = nvrhi::ResourceStates::Unknown;
				std::vector<nvrhi::ResourceStates> StatesBefore{};
				bool Committed = false;
			};

			// What the recorder saw of one watched texture.
			struct Log
			{
				// The whole-texture requests before the first use, in order.
				std::vector<WholeRequest> WholeRequests{};
				// Whether a setTextureState over part of the texture came before its first use.
				bool PartialRequest = false;
				// Whether a call used the texture: a binding of a compute, graphics or meshlet state, a framebuffer attachment, a
				// clear, a write, a copy or a resolve.
				bool Used = false;
				// The tracked state of each subresource just before the first use (index mip + slice * mip count).
				std::vector<nvrhi::ResourceStates> StatesAtFirstUse{};
			};

			// Forwards to `inner` (open by the caller through the recorder, executed by the caller as `inner`), a documented
			// back-reference that outlives every call made through the recorder, from open to close; the logs never read it, so
			// they stay readable after `inner` is gone (a bake drops its own list before its test reads the logs). Not reference
			// counted: AddRef and Release leave the recorder's lifetime to its owner.
			explicit TextureFirstUseRecorder(nvrhi::ICommandList& inner);
			~TextureFirstUseRecorder() override;

			TextureFirstUseRecorder(const TextureFirstUseRecorder&) = delete;
			TextureFirstUseRecorder& operator=(const TextureFirstUseRecorder&) = delete;
			TextureFirstUseRecorder(TextureFirstUseRecorder&&) = delete;
			TextureFirstUseRecorder& operator=(TextureFirstUseRecorder&&) = delete;

			// Watches `texture` from now on.
			void Watch(nvrhi::ITexture& texture);
			// Watches, from now on, every texture of the debug name `name` that a call names (a renderer's own targets).
			void WatchName(std::string name);
			// The log of a watched texture; fails the test case for a texture not watched.
			[[nodiscard]] const Log& GetLog(const nvrhi::ITexture& texture) const;
			// The logs of the textures of the debug name `name` that calls named, in the order the calls first named them.
			[[nodiscard]] std::vector<const Log*> GetLogs(std::string_view name) const;

			unsigned long AddRef() override;
			unsigned long Release() override;
			unsigned long GetRefCount() override;
			nvrhi::Object getNativeObject(nvrhi::ObjectType objectType) override;

			void open() override;
			void close() override;
			void clearState() override;
			void clearTextureFloat(nvrhi::ITexture* t, nvrhi::TextureSubresourceSet subresources, const nvrhi::Color& clearColor) override;
			void clearDepthStencilTexture(nvrhi::ITexture* t, nvrhi::TextureSubresourceSet subresources, bool clearDepth, float depth, bool clearStencil,
				uint8_t stencil) override;
			void clearTextureUInt(nvrhi::ITexture* t, nvrhi::TextureSubresourceSet subresources, uint32_t clearColor) override;
			void copyTexture(nvrhi::ITexture* dest, const nvrhi::TextureSlice& destSlice, nvrhi::ITexture* src, const nvrhi::TextureSlice& srcSlice) override;
			void copyTexture(nvrhi::IStagingTexture* dest, const nvrhi::TextureSlice& destSlice, nvrhi::ITexture* src, const nvrhi::TextureSlice& srcSlice) override;
			void copyTexture(nvrhi::ITexture* dest, const nvrhi::TextureSlice& destSlice, nvrhi::IStagingTexture* src, const nvrhi::TextureSlice& srcSlice) override;
			void writeTexture(nvrhi::ITexture* dest, uint32_t arraySlice, uint32_t mipLevel, const void* data, size_t rowPitch, size_t depthPitch) override;
			void resolveTexture(nvrhi::ITexture* dest, const nvrhi::TextureSubresourceSet& dstSubresources, nvrhi::ITexture* src,
				const nvrhi::TextureSubresourceSet& srcSubresources) override;
			void writeBuffer(nvrhi::IBuffer* b, const void* data, size_t dataSize, uint64_t destOffsetBytes) override;
			void clearBufferUInt(nvrhi::IBuffer* b, uint32_t clearValue) override;
			void copyBuffer(nvrhi::IBuffer* dest, uint64_t destOffsetBytes, nvrhi::IBuffer* src, uint64_t srcOffsetBytes, uint64_t dataSizeBytes) override;
			void clearSamplerFeedbackTexture(nvrhi::ISamplerFeedbackTexture* texture) override;
			void decodeSamplerFeedbackTexture(nvrhi::IBuffer* buffer, nvrhi::ISamplerFeedbackTexture* texture, nvrhi::Format format) override;
			void setSamplerFeedbackTextureState(nvrhi::ISamplerFeedbackTexture* texture, nvrhi::ResourceStates stateBits) override;
			void setPushConstants(const void* data, size_t byteSize) override;
			void setGraphicsState(const nvrhi::GraphicsState& state) override;
			void draw(const nvrhi::DrawArguments& args) override;
			void drawIndexed(const nvrhi::DrawArguments& args) override;
			void drawIndirect(uint32_t offsetBytes, uint32_t drawCount) override;
			void drawIndexedIndirect(uint32_t offsetBytes, uint32_t drawCount) override;
			void drawIndexedIndirectCount(uint32_t paramOffsetBytes, uint32_t countOffsetBytes, uint32_t maxDrawCount) override;
			void setComputeState(const nvrhi::ComputeState& state) override;
			void dispatch(uint32_t groupsX, uint32_t groupsY, uint32_t groupsZ) override;
			void dispatchIndirect(uint32_t offsetBytes) override;
			void setMeshletState(const nvrhi::MeshletState& state) override;
			void dispatchMesh(uint32_t groupsX, uint32_t groupsY, uint32_t groupsZ) override;
			void dispatchMeshIndirect(uint32_t offsetBytes, uint32_t maxDrawCount) override;
			void dispatchMeshIndirectCount(uint32_t paramOffsetBytes, uint32_t countOffsetBytes, uint32_t maxDrawCount) override;
			void setRayTracingState(const nvrhi::rt::State& state) override;
			void dispatchRays(const nvrhi::rt::DispatchRaysArguments& args) override;
			void buildOpacityMicromap(nvrhi::rt::IOpacityMicromap* omm, const nvrhi::rt::OpacityMicromapDesc& desc) override;
			void buildBottomLevelAccelStruct(nvrhi::rt::IAccelStruct* as, const nvrhi::rt::GeometryDesc* pGeometries, size_t numGeometries,
				nvrhi::rt::AccelStructBuildFlags buildFlags) override;
			void compactBottomLevelAccelStructs() override;
			void copyRaytracingAccelerationStructure(nvrhi::rt::IAccelStruct* destination, nvrhi::rt::IAccelStruct* source) override;
			void buildTopLevelAccelStruct(nvrhi::rt::IAccelStruct* as, const nvrhi::rt::InstanceDesc* pInstances, size_t numInstances,
				nvrhi::rt::AccelStructBuildFlags buildFlags) override;
			void executeMultiIndirectClusterOperation(const nvrhi::rt::cluster::OperationDesc& desc) override;
			void buildTopLevelAccelStructFromBuffer(nvrhi::rt::IAccelStruct* as, nvrhi::IBuffer* instanceBuffer, uint64_t instanceBufferOffset,
				size_t numInstances, nvrhi::rt::AccelStructBuildFlags buildFlags) override;
			void convertCoopVecMatrices(nvrhi::coopvec::ConvertMatrixLayoutDesc const* convertDescs, size_t numDescs) override;
			void beginTimerQuery(nvrhi::ITimerQuery* query) override;
			void endTimerQuery(nvrhi::ITimerQuery* query) override;
			void beginMarker(const char* name) override;
			void endMarker() override;
			void setEnableAutomaticBarriers(bool enable) override;
			void setResourceStatesForBindingSet(nvrhi::IBindingSet* bindingSet) override;
			void setEnableUavBarriersForTexture(nvrhi::ITexture* texture, bool enableBarriers) override;
			void setEnableUavBarriersForBuffer(nvrhi::IBuffer* buffer, bool enableBarriers) override;
			void beginTrackingTextureState(nvrhi::ITexture* texture, nvrhi::TextureSubresourceSet subresources, nvrhi::ResourceStates stateBits) override;
			void beginTrackingBufferState(nvrhi::IBuffer* buffer, nvrhi::ResourceStates stateBits) override;
			void setTextureState(nvrhi::ITexture* texture, nvrhi::TextureSubresourceSet subresources, nvrhi::ResourceStates stateBits) override;
			void setBufferState(nvrhi::IBuffer* buffer, nvrhi::ResourceStates stateBits) override;
			void setAccelStructState(nvrhi::rt::IAccelStruct* as, nvrhi::ResourceStates stateBits) override;
			void setPermanentTextureState(nvrhi::ITexture* texture, nvrhi::ResourceStates stateBits) override;
			void setPermanentBufferState(nvrhi::IBuffer* buffer, nvrhi::ResourceStates stateBits) override;
			void commitBarriers() override;
			nvrhi::ResourceStates getTextureSubresourceState(nvrhi::ITexture* texture, nvrhi::ArraySlice arraySlice, nvrhi::MipLevel mipLevel) override;
			nvrhi::ResourceStates getBufferState(nvrhi::IBuffer* buffer) override;
			nvrhi::IDevice* getDevice() override;
			const nvrhi::CommandListParameters& getDesc() override;
		private:
			struct Watched
			{
				// Compared, never dereferenced after the call that found it: a texture may be gone when its log is read.
				const nvrhi::ITexture* Texture = nullptr;
				std::string Name{}; // its debug name
				Log Entries{};
			};

			// The watched entry of `texture`, which starts watching a texture of a watched name, or nullptr.
			[[nodiscard]] Watched* Find(nvrhi::ITexture* texture);
			// The tracked state of each subresource of `texture` in the inner list.
			[[nodiscard]] std::vector<nvrhi::ResourceStates> ReadStates(nvrhi::ITexture& texture);
			// Notes a use of `texture` before the call that uses it is forwarded.
			void NoteUse(nvrhi::ITexture* texture);
			// Notes the uses of a binding set's texture items.
			void NoteBindings(const nvrhi::IBindingSet* bindingSet);
		private:
			nvrhi::ICommandList* m_Inner = nullptr; // documented back-reference (constructor)
			std::deque<Watched> m_Watched{};        // a deque, so the logs GetLog and GetLogs return stay where they are
			std::vector<std::string> m_WatchedNames{};
		};

		// Checks the log of a texture that a pass writes a level at a time and keeps in `kept` between command lists: it was used;
		// before its first use, one request held the whole texture in `kept` and barriers were committed after it, so every
		// subresource stood in `kept` at that use; and before the request each subresource stood in the undefined layout's
		// Common for a texture new to the command list (`isNew`: the request recorded the whole texture's transition), or in
		// `kept` for one an earlier command list used (the request recorded no barrier).
		void CheckHeldWholeBeforeFirstUse(const TextureFirstUseRecorder::Log& log, nvrhi::ResourceStates kept, bool isNew);

	}

}
