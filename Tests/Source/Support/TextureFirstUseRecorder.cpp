#include "TestsPCH.h"
#include "Support/TextureFirstUseRecorder.h"

#include <algorithm>
#include <utility>

// The forwarding command list of TextureFirstUseRecorder.h: every call goes to the inner list; the calls that use a texture
// note its first use first, so the states it reads are those the inner list's tracker held before that use.

namespace Engine {

	namespace Test {

		TextureFirstUseRecorder::TextureFirstUseRecorder(nvrhi::ICommandList& inner)
			: m_Inner(&inner)
		{
		}

		TextureFirstUseRecorder::~TextureFirstUseRecorder() = default;

		void TextureFirstUseRecorder::Watch(nvrhi::ITexture& texture)
		{
			if (Find(&texture) == nullptr)
				m_Watched.push_back({ .Texture = &texture, .Name = texture.getDesc().debugName, .Entries = {} });
		}

		void TextureFirstUseRecorder::WatchName(std::string name)
		{
			m_WatchedNames.push_back(std::move(name));
		}

		const TextureFirstUseRecorder::Log& TextureFirstUseRecorder::GetLog(const nvrhi::ITexture& texture) const
		{
			const auto found = std::ranges::find_if(m_Watched, [&texture](const Watched& watched)
			{
				return watched.Texture == &texture;
			});
			REQUIRE_MESSAGE(found != m_Watched.end(), "TextureFirstUseRecorder::GetLog of a texture it does not watch");
			return found->Entries;
		}

		std::vector<const TextureFirstUseRecorder::Log*> TextureFirstUseRecorder::GetLogs(std::string_view name) const
		{
			std::vector<const Log*> logs;
			for (const Watched& watched : m_Watched)
			{
				if (watched.Name == name)
					logs.push_back(&watched.Entries);
			}
			return logs;
		}

		TextureFirstUseRecorder::Watched* TextureFirstUseRecorder::Find(nvrhi::ITexture* texture)
		{
			if (texture == nullptr)
				return nullptr;
			const auto found = std::ranges::find_if(m_Watched, [texture](const Watched& watched)
			{
				return watched.Texture == texture;
			});
			if (found != m_Watched.end())
				return &*found;
			if (std::ranges::find(m_WatchedNames, texture->getDesc().debugName) == m_WatchedNames.end())
				return nullptr;
			m_Watched.push_back({ .Texture = texture, .Name = texture->getDesc().debugName, .Entries = {} });
			return &m_Watched.back();
		}

		std::vector<nvrhi::ResourceStates> TextureFirstUseRecorder::ReadStates(nvrhi::ITexture& texture)
		{
			const nvrhi::TextureDesc& desc = texture.getDesc();
			std::vector<nvrhi::ResourceStates> states;
			for (uint32_t slice = 0; slice < desc.arraySize; ++slice)
			{
				for (uint32_t mip = 0; mip < desc.mipLevels; ++mip)
					states.push_back(m_Inner->getTextureSubresourceState(&texture, slice, mip));
			}
			return states;
		}

		void TextureFirstUseRecorder::NoteUse(nvrhi::ITexture* texture)
		{
			Watched* watched = Find(texture);
			if (watched == nullptr || watched->Entries.Used)
				return;
			watched->Entries.Used = true;
			watched->Entries.StatesAtFirstUse = ReadStates(*texture);
		}

		void TextureFirstUseRecorder::NoteBindings(const nvrhi::IBindingSet* bindingSet)
		{
			const nvrhi::BindingSetDesc* desc = bindingSet != nullptr ? bindingSet->getDesc() : nullptr;
			if (desc == nullptr)
				return;
			for (const nvrhi::BindingSetItem& item : desc->bindings)
			{
				if (item.type == nvrhi::ResourceType::Texture_SRV || item.type == nvrhi::ResourceType::Texture_UAV)
					NoteUse(static_cast<nvrhi::ITexture*>(item.resourceHandle));
			}
		}

		unsigned long TextureFirstUseRecorder::AddRef()
		{
			return 1;
		}

		unsigned long TextureFirstUseRecorder::Release()
		{
			return 1;
		}

		unsigned long TextureFirstUseRecorder::GetRefCount()
		{
			return 1;
		}

		nvrhi::Object TextureFirstUseRecorder::getNativeObject(nvrhi::ObjectType objectType)
		{
			return m_Inner->getNativeObject(objectType);
		}

		void TextureFirstUseRecorder::open()
		{
			m_Inner->open();
		}

		void TextureFirstUseRecorder::close()
		{
			m_Inner->close();
		}

		void TextureFirstUseRecorder::clearState()
		{
			m_Inner->clearState();
		}

		void TextureFirstUseRecorder::clearTextureFloat(nvrhi::ITexture* t, nvrhi::TextureSubresourceSet subresources, const nvrhi::Color& clearColor)
		{
			NoteUse(t);
			m_Inner->clearTextureFloat(t, subresources, clearColor);
		}

		void TextureFirstUseRecorder::clearDepthStencilTexture(nvrhi::ITexture* t, nvrhi::TextureSubresourceSet subresources, bool clearDepth, float depth,
			bool clearStencil, uint8_t stencil)
		{
			NoteUse(t);
			m_Inner->clearDepthStencilTexture(t, subresources, clearDepth, depth, clearStencil, stencil);
		}

		void TextureFirstUseRecorder::clearTextureUInt(nvrhi::ITexture* t, nvrhi::TextureSubresourceSet subresources, uint32_t clearColor)
		{
			NoteUse(t);
			m_Inner->clearTextureUInt(t, subresources, clearColor);
		}

		void TextureFirstUseRecorder::copyTexture(nvrhi::ITexture* dest, const nvrhi::TextureSlice& destSlice, nvrhi::ITexture* src,
			const nvrhi::TextureSlice& srcSlice)
		{
			NoteUse(dest);
			NoteUse(src);
			m_Inner->copyTexture(dest, destSlice, src, srcSlice);
		}

		void TextureFirstUseRecorder::copyTexture(nvrhi::IStagingTexture* dest, const nvrhi::TextureSlice& destSlice, nvrhi::ITexture* src,
			const nvrhi::TextureSlice& srcSlice)
		{
			NoteUse(src);
			m_Inner->copyTexture(dest, destSlice, src, srcSlice);
		}

		void TextureFirstUseRecorder::copyTexture(nvrhi::ITexture* dest, const nvrhi::TextureSlice& destSlice, nvrhi::IStagingTexture* src,
			const nvrhi::TextureSlice& srcSlice)
		{
			NoteUse(dest);
			m_Inner->copyTexture(dest, destSlice, src, srcSlice);
		}

		void TextureFirstUseRecorder::writeTexture(nvrhi::ITexture* dest, uint32_t arraySlice, uint32_t mipLevel, const void* data, size_t rowPitch,
			size_t depthPitch)
		{
			NoteUse(dest);
			m_Inner->writeTexture(dest, arraySlice, mipLevel, data, rowPitch, depthPitch);
		}

		void TextureFirstUseRecorder::resolveTexture(nvrhi::ITexture* dest, const nvrhi::TextureSubresourceSet& dstSubresources, nvrhi::ITexture* src,
			const nvrhi::TextureSubresourceSet& srcSubresources)
		{
			NoteUse(dest);
			NoteUse(src);
			m_Inner->resolveTexture(dest, dstSubresources, src, srcSubresources);
		}

		void TextureFirstUseRecorder::writeBuffer(nvrhi::IBuffer* b, const void* data, size_t dataSize, uint64_t destOffsetBytes)
		{
			m_Inner->writeBuffer(b, data, dataSize, destOffsetBytes);
		}

		void TextureFirstUseRecorder::clearBufferUInt(nvrhi::IBuffer* b, uint32_t clearValue)
		{
			m_Inner->clearBufferUInt(b, clearValue);
		}

		void TextureFirstUseRecorder::copyBuffer(nvrhi::IBuffer* dest, uint64_t destOffsetBytes, nvrhi::IBuffer* src, uint64_t srcOffsetBytes,
			uint64_t dataSizeBytes)
		{
			m_Inner->copyBuffer(dest, destOffsetBytes, src, srcOffsetBytes, dataSizeBytes);
		}

		void TextureFirstUseRecorder::clearSamplerFeedbackTexture(nvrhi::ISamplerFeedbackTexture* texture)
		{
			m_Inner->clearSamplerFeedbackTexture(texture);
		}

		void TextureFirstUseRecorder::decodeSamplerFeedbackTexture(nvrhi::IBuffer* buffer, nvrhi::ISamplerFeedbackTexture* texture, nvrhi::Format format)
		{
			m_Inner->decodeSamplerFeedbackTexture(buffer, texture, format);
		}

		void TextureFirstUseRecorder::setSamplerFeedbackTextureState(nvrhi::ISamplerFeedbackTexture* texture, nvrhi::ResourceStates stateBits)
		{
			m_Inner->setSamplerFeedbackTextureState(texture, stateBits);
		}

		void TextureFirstUseRecorder::setPushConstants(const void* data, size_t byteSize)
		{
			m_Inner->setPushConstants(data, byteSize);
		}

		void TextureFirstUseRecorder::setGraphicsState(const nvrhi::GraphicsState& state)
		{
			for (const nvrhi::IBindingSet* bindingSet : state.bindings)
				NoteBindings(bindingSet);
			if (state.framebuffer != nullptr)
			{
				const nvrhi::FramebufferDesc& framebuffer = state.framebuffer->getDesc();
				for (const nvrhi::FramebufferAttachment& attachment : framebuffer.colorAttachments)
					NoteUse(attachment.texture);
				NoteUse(framebuffer.depthAttachment.texture);
			}
			m_Inner->setGraphicsState(state);
		}

		void TextureFirstUseRecorder::draw(const nvrhi::DrawArguments& args)
		{
			m_Inner->draw(args);
		}

		void TextureFirstUseRecorder::drawIndexed(const nvrhi::DrawArguments& args)
		{
			m_Inner->drawIndexed(args);
		}

		void TextureFirstUseRecorder::drawIndirect(uint32_t offsetBytes, uint32_t drawCount)
		{
			m_Inner->drawIndirect(offsetBytes, drawCount);
		}

		void TextureFirstUseRecorder::drawIndexedIndirect(uint32_t offsetBytes, uint32_t drawCount)
		{
			m_Inner->drawIndexedIndirect(offsetBytes, drawCount);
		}

		void TextureFirstUseRecorder::drawIndexedIndirectCount(uint32_t paramOffsetBytes, uint32_t countOffsetBytes, uint32_t maxDrawCount)
		{
			m_Inner->drawIndexedIndirectCount(paramOffsetBytes, countOffsetBytes, maxDrawCount);
		}

		void TextureFirstUseRecorder::setComputeState(const nvrhi::ComputeState& state)
		{
			for (const nvrhi::IBindingSet* bindingSet : state.bindings)
				NoteBindings(bindingSet);
			m_Inner->setComputeState(state);
		}

		void TextureFirstUseRecorder::dispatch(uint32_t groupsX, uint32_t groupsY, uint32_t groupsZ)
		{
			m_Inner->dispatch(groupsX, groupsY, groupsZ);
		}

		void TextureFirstUseRecorder::dispatchIndirect(uint32_t offsetBytes)
		{
			m_Inner->dispatchIndirect(offsetBytes);
		}

		void TextureFirstUseRecorder::setMeshletState(const nvrhi::MeshletState& state)
		{
			for (const nvrhi::IBindingSet* bindingSet : state.bindings)
				NoteBindings(bindingSet);
			m_Inner->setMeshletState(state);
		}

		void TextureFirstUseRecorder::dispatchMesh(uint32_t groupsX, uint32_t groupsY, uint32_t groupsZ)
		{
			m_Inner->dispatchMesh(groupsX, groupsY, groupsZ);
		}

		void TextureFirstUseRecorder::dispatchMeshIndirect(uint32_t offsetBytes, uint32_t maxDrawCount)
		{
			m_Inner->dispatchMeshIndirect(offsetBytes, maxDrawCount);
		}

		void TextureFirstUseRecorder::dispatchMeshIndirectCount(uint32_t paramOffsetBytes, uint32_t countOffsetBytes, uint32_t maxDrawCount)
		{
			m_Inner->dispatchMeshIndirectCount(paramOffsetBytes, countOffsetBytes, maxDrawCount);
		}

		void TextureFirstUseRecorder::setRayTracingState(const nvrhi::rt::State& state)
		{
			m_Inner->setRayTracingState(state);
		}

		void TextureFirstUseRecorder::dispatchRays(const nvrhi::rt::DispatchRaysArguments& args)
		{
			m_Inner->dispatchRays(args);
		}

		void TextureFirstUseRecorder::buildOpacityMicromap(nvrhi::rt::IOpacityMicromap* omm, const nvrhi::rt::OpacityMicromapDesc& desc)
		{
			m_Inner->buildOpacityMicromap(omm, desc);
		}

		void TextureFirstUseRecorder::buildBottomLevelAccelStruct(nvrhi::rt::IAccelStruct* as, const nvrhi::rt::GeometryDesc* pGeometries, size_t numGeometries,
			nvrhi::rt::AccelStructBuildFlags buildFlags)
		{
			m_Inner->buildBottomLevelAccelStruct(as, pGeometries, numGeometries, buildFlags);
		}

		void TextureFirstUseRecorder::compactBottomLevelAccelStructs()
		{
			m_Inner->compactBottomLevelAccelStructs();
		}

		void TextureFirstUseRecorder::copyRaytracingAccelerationStructure(nvrhi::rt::IAccelStruct* destination, nvrhi::rt::IAccelStruct* source)
		{
			m_Inner->copyRaytracingAccelerationStructure(destination, source);
		}

		void TextureFirstUseRecorder::buildTopLevelAccelStruct(nvrhi::rt::IAccelStruct* as, const nvrhi::rt::InstanceDesc* pInstances, size_t numInstances,
			nvrhi::rt::AccelStructBuildFlags buildFlags)
		{
			m_Inner->buildTopLevelAccelStruct(as, pInstances, numInstances, buildFlags);
		}

		void TextureFirstUseRecorder::executeMultiIndirectClusterOperation(const nvrhi::rt::cluster::OperationDesc& desc)
		{
			m_Inner->executeMultiIndirectClusterOperation(desc);
		}

		void TextureFirstUseRecorder::buildTopLevelAccelStructFromBuffer(nvrhi::rt::IAccelStruct* as, nvrhi::IBuffer* instanceBuffer,
			uint64_t instanceBufferOffset, size_t numInstances, nvrhi::rt::AccelStructBuildFlags buildFlags)
		{
			m_Inner->buildTopLevelAccelStructFromBuffer(as, instanceBuffer, instanceBufferOffset, numInstances, buildFlags);
		}

		void TextureFirstUseRecorder::convertCoopVecMatrices(nvrhi::coopvec::ConvertMatrixLayoutDesc const* convertDescs, size_t numDescs)
		{
			m_Inner->convertCoopVecMatrices(convertDescs, numDescs);
		}

		void TextureFirstUseRecorder::beginTimerQuery(nvrhi::ITimerQuery* query)
		{
			m_Inner->beginTimerQuery(query);
		}

		void TextureFirstUseRecorder::endTimerQuery(nvrhi::ITimerQuery* query)
		{
			m_Inner->endTimerQuery(query);
		}

		void TextureFirstUseRecorder::beginMarker(const char* name)
		{
			m_Inner->beginMarker(name);
		}

		void TextureFirstUseRecorder::endMarker()
		{
			m_Inner->endMarker();
		}

		void TextureFirstUseRecorder::setEnableAutomaticBarriers(bool enable)
		{
			m_Inner->setEnableAutomaticBarriers(enable);
		}

		void TextureFirstUseRecorder::setResourceStatesForBindingSet(nvrhi::IBindingSet* bindingSet)
		{
			NoteBindings(bindingSet);
			m_Inner->setResourceStatesForBindingSet(bindingSet);
		}

		void TextureFirstUseRecorder::setEnableUavBarriersForTexture(nvrhi::ITexture* texture, bool enableBarriers)
		{
			m_Inner->setEnableUavBarriersForTexture(texture, enableBarriers);
		}

		void TextureFirstUseRecorder::setEnableUavBarriersForBuffer(nvrhi::IBuffer* buffer, bool enableBarriers)
		{
			m_Inner->setEnableUavBarriersForBuffer(buffer, enableBarriers);
		}

		void TextureFirstUseRecorder::beginTrackingTextureState(nvrhi::ITexture* texture, nvrhi::TextureSubresourceSet subresources,
			nvrhi::ResourceStates stateBits)
		{
			m_Inner->beginTrackingTextureState(texture, subresources, stateBits);
		}

		void TextureFirstUseRecorder::beginTrackingBufferState(nvrhi::IBuffer* buffer, nvrhi::ResourceStates stateBits)
		{
			m_Inner->beginTrackingBufferState(buffer, stateBits);
		}

		void TextureFirstUseRecorder::setTextureState(nvrhi::ITexture* texture, nvrhi::TextureSubresourceSet subresources, nvrhi::ResourceStates stateBits)
		{
			Watched* watched = Find(texture);
			if (watched != nullptr && !watched->Entries.Used)
			{
				const nvrhi::TextureDesc& desc = texture->getDesc();
				if (subresources.resolve(desc, false).isEntireTexture(desc))
					watched->Entries.WholeRequests.push_back({ .State = stateBits, .StatesBefore = ReadStates(*texture), .Committed = false });
				else
					watched->Entries.PartialRequest = true;
			}
			m_Inner->setTextureState(texture, subresources, stateBits);
		}

		void TextureFirstUseRecorder::setBufferState(nvrhi::IBuffer* buffer, nvrhi::ResourceStates stateBits)
		{
			m_Inner->setBufferState(buffer, stateBits);
		}

		void TextureFirstUseRecorder::setAccelStructState(nvrhi::rt::IAccelStruct* as, nvrhi::ResourceStates stateBits)
		{
			m_Inner->setAccelStructState(as, stateBits);
		}

		void TextureFirstUseRecorder::setPermanentTextureState(nvrhi::ITexture* texture, nvrhi::ResourceStates stateBits)
		{
			NoteUse(texture);
			m_Inner->setPermanentTextureState(texture, stateBits);
		}

		void TextureFirstUseRecorder::setPermanentBufferState(nvrhi::IBuffer* buffer, nvrhi::ResourceStates stateBits)
		{
			m_Inner->setPermanentBufferState(buffer, stateBits);
		}

		void TextureFirstUseRecorder::commitBarriers()
		{
			for (Watched& watched : m_Watched)
			{
				if (!watched.Entries.Used && !watched.Entries.WholeRequests.empty())
					watched.Entries.WholeRequests.back().Committed = true;
			}
			m_Inner->commitBarriers();
		}

		nvrhi::ResourceStates TextureFirstUseRecorder::getTextureSubresourceState(nvrhi::ITexture* texture, nvrhi::ArraySlice arraySlice, nvrhi::MipLevel mipLevel)
		{
			return m_Inner->getTextureSubresourceState(texture, arraySlice, mipLevel);
		}

		nvrhi::ResourceStates TextureFirstUseRecorder::getBufferState(nvrhi::IBuffer* buffer)
		{
			return m_Inner->getBufferState(buffer);
		}

		nvrhi::IDevice* TextureFirstUseRecorder::getDevice()
		{
			return m_Inner->getDevice();
		}

		const nvrhi::CommandListParameters& TextureFirstUseRecorder::getDesc()
		{
			return m_Inner->getDesc();
		}

		void CheckHeldWholeBeforeFirstUse(const TextureFirstUseRecorder::Log& log, nvrhi::ResourceStates kept, bool isNew)
		{
			REQUIRE(log.Used);
			CHECK_FALSE(log.PartialRequest);
			REQUIRE(log.WholeRequests.size() == 1);
			const TextureFirstUseRecorder::WholeRequest& request = log.WholeRequests.front();
			CHECK(request.State == kept);
			CHECK(request.Committed);
			const nvrhi::ResourceStates before = isNew ? nvrhi::ResourceStates::Common : kept;
			CHECK(std::ranges::all_of(request.StatesBefore, [before](nvrhi::ResourceStates state)
			{
				return state == before;
			}));
			CHECK(std::ranges::all_of(log.StatesAtFirstUse, [kept](nvrhi::ResourceStates state)
			{
				return state == kept;
			}));
		}

	}

}
