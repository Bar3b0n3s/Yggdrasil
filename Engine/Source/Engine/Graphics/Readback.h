#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Core/Result.h"
#include "Engine/Graphics/Image.h"

#include <nvrhi/nvrhi.h>

#include <cstdint>

// GPU-to-CPU copies of textures (Architecture §8.1 "Headless", §8.13): a staging texture with CpuAccessMode::Read,
// copyTexture, a bounded wait for the copy, mapStagingTexture. The same path serves editor screenshots,
// viewport.screenshot, editor.screenshot, golden tests, thumbnails and Runtime --screenshot-at.

namespace Engine {

	class GraphicsDevice;

	// Not copyable or movable; main thread only (§4.11).
	class Readback
	{
	public:
		// `device` is a documented back-reference and must outlive the readback.
		explicit Readback(GraphicsDevice& device);
		~Readback();

		Readback(const Readback&) = delete;
		Readback& operator=(const Readback&) = delete;

		// Copies mip `mipLevel` of array slice `arraySlice` of `texture` into an Image of the texture's format, rows top
		// first and tightly packed (the staging texture's row pitch is removed). The texture's prior writes are submitted
		// first: the copy goes into its own command list, executed with GraphicsDevice::ExecuteCommandList, and the call
		// waits for it with WaitForSubmission (bounded; a hang is fatal, FramePacer.h). Blocks the caller
		// until the pixels are on the CPU, so it is for screenshots and tests, never for per-frame work. Errors:
		// InvalidArgument for a depth or block-compressed format, a multisampled or 3D texture, or a mip or slice out of range;
		// Gpu when the staging texture or command list cannot be created, or mapping fails. M18 (C18.3,
		// Docs/Decisions/0029-m18-contract.md decision 28): Gpu when the device is lost before or during the copy
		// (GraphicsDevice::IsLost after the wait), since a lost device copies nothing; the command list it keeps is a GPU
		// object, so its owner destroys the Readback in the recovery's release (decision 33).
		[[nodiscard]] Result<Image> ReadTexture(nvrhi::ITexture& texture, uint32_t mipLevel = 0, uint32_t arraySlice = 0);

		// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3C): depth slice `depthSlice` of mip 0 of the 3D texture
		// `texture` (the volumetric fog's integrated volume), copied and read as ReadTexture reads a 2D one. Errors: ReadTexture's
		// for the format, the copy and the device; InvalidArgument for a texture that is not 3D or a slice at or beyond its depth.
		[[nodiscard]] Result<Image> ReadVolumeSlice(nvrhi::ITexture& texture, uint32_t depthSlice);
	private:
		// The copy of `region` (a 2D region of `width` x `height`) of `texture` into an Image, ReadTexture's steps after its checks.
		[[nodiscard]] Result<Image> CopyToImage(nvrhi::ITexture& texture, const nvrhi::TextureSlice& region, uint32_t width, uint32_t height);

		GraphicsDevice* m_Device = nullptr;     // documented back-reference
		nvrhi::CommandListHandle m_CommandList; // created by the first read (CopyToImage), reused by the next ones
	};

}
