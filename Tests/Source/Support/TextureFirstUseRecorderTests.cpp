#include "TestsPCH.h"
#include "Support/TextureFirstUseRecorder.h"

#include "Engine/Graphics/FramePacer.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Support/HeadlessGpuFixture.h"

#include <algorithm>
#include <utility>
#include <vector>

// The first-use recorder of the passes' cases (Support/TextureFirstUseRecorder.h; Docs/Decisions/0073-phase-10-setup-follow-ups.md
// item 2) against hand-recorded lists.

namespace Engine {

	namespace {

		nvrhi::TextureHandle CreateLevelledTarget(GraphicsDevice& device, const char* name)
		{
			nvrhi::TextureDesc desc;
			desc.width = 8;
			desc.height = 8;
			desc.mipLevels = 3;
			desc.format = nvrhi::Format::RGBA16_FLOAT;
			desc.isShaderResource = true;
			desc.isRenderTarget = true;
			desc.initialState = nvrhi::ResourceStates::ShaderResource;
			desc.keepInitialState = true;
			desc.debugName = name;
			Result<nvrhi::TextureHandle> texture = device.CreateTexture(desc);
			REQUIRE_MESSAGE(texture.has_value(), texture.error().ToString());
			return std::move(*texture);
		}

		bool AllAre(const std::vector<nvrhi::ResourceStates>& states, nvrhi::ResourceStates state)
		{
			return !states.empty() && std::ranges::all_of(states, [state](nvrhi::ResourceStates each)
			{
				return each == state;
			});
		}

	}

	TEST_SUITE("Support")
	{
		TEST_CASE("TextureFirstUseRecorder: it keeps the whole-texture requests and the tracked states before a texture's first use"
			* doctest::test_suite(Test::GpuSuite))
		{
			Test::HeadlessGpuFixture gpu;
			ENGINE_REQUIRE_GPU(gpu);
			GraphicsDevice& device = gpu.GetDevice();
			{
				const nvrhi::TextureHandle held = CreateLevelledTarget(device, "TextureFirstUseRecorderTests.Held");
				const nvrhi::TextureHandle levelled = CreateLevelledTarget(device, "TextureFirstUseRecorderTests.Levelled");
				const nvrhi::TextureHandle unwatched = CreateLevelledTarget(device, "TextureFirstUseRecorderTests.Unwatched");
				const nvrhi::TextureHandle uncommitted = CreateLevelledTarget(device, "TextureFirstUseRecorderTests.Uncommitted");
				Result<nvrhi::CommandListHandle> commandList = device.CreateCommandList();
				REQUIRE(commandList.has_value());
				Test::TextureFirstUseRecorder recorder(**commandList);
				recorder.Watch(*held);
				recorder.Watch(*uncommitted);
				recorder.WatchName("TextureFirstUseRecorderTests.Levelled");
				recorder.open();
				// `held`: a whole request, committed, then a level written; `levelled`: a level's own request, then a level
				// written; `unwatched` is used without being logged; `uncommitted`: a whole request after `held`'s commit and
				// none of its own before a level is written. Its request is for the clear's own state, CopyDest, so the clear's
				// batch, which carries it, holds one transition of the level.
				recorder.setTextureState(held, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
				recorder.commitBarriers();
				recorder.clearTextureFloat(held, nvrhi::TextureSubresourceSet(0, 1, 0, 1), nvrhi::Color(1.0f));
				recorder.setTextureState(levelled, nvrhi::TextureSubresourceSet(1, 1, 0, 1), nvrhi::ResourceStates::ShaderResource);
				recorder.clearTextureFloat(levelled, nvrhi::TextureSubresourceSet(0, 1, 0, 1), nvrhi::Color(1.0f));
				recorder.clearTextureFloat(unwatched, nvrhi::TextureSubresourceSet(0, 1, 0, 1), nvrhi::Color(1.0f));
				recorder.setTextureState(uncommitted, nvrhi::AllSubresources, nvrhi::ResourceStates::CopyDest);
				recorder.clearTextureFloat(uncommitted, nvrhi::TextureSubresourceSet(0, 1, 0, 1), nvrhi::Color(1.0f));
				// A request after the first use is not logged.
				recorder.setTextureState(held, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
				recorder.close();
				WaitForSubmission(device, device.ExecuteCommandList(**commandList), "the recorder test");

				const Test::TextureFirstUseRecorder::Log& heldLog = recorder.GetLog(*held);
				CHECK(heldLog.Used);
				CHECK_FALSE(heldLog.PartialRequest);
				REQUIRE(heldLog.WholeRequests.size() == 1);
				CHECK(heldLog.WholeRequests.front().State == nvrhi::ResourceStates::ShaderResource);
				CHECK(heldLog.WholeRequests.front().Committed);
				CHECK(AllAre(heldLog.WholeRequests.front().StatesBefore, nvrhi::ResourceStates::Common));
				CHECK(heldLog.StatesAtFirstUse.size() == 3);
				CHECK(AllAre(heldLog.StatesAtFirstUse, nvrhi::ResourceStates::ShaderResource));
				Test::CheckHeldWholeBeforeFirstUse(heldLog, nvrhi::ResourceStates::ShaderResource, true);

				const std::vector<const Test::TextureFirstUseRecorder::Log*> levelledLogs = recorder.GetLogs("TextureFirstUseRecorderTests.Levelled");
				REQUIRE(levelledLogs.size() == 1);
				const Test::TextureFirstUseRecorder::Log& levelledLog = *levelledLogs.front();
				CHECK(levelledLog.Used);
				CHECK(levelledLog.PartialRequest);
				CHECK(levelledLog.WholeRequests.empty());
				REQUIRE(levelledLog.StatesAtFirstUse.size() == 3);
				CHECK(levelledLog.StatesAtFirstUse[0] == nvrhi::ResourceStates::Common);
				CHECK(levelledLog.StatesAtFirstUse[1] == nvrhi::ResourceStates::ShaderResource);
				CHECK(levelledLog.StatesAtFirstUse[2] == nvrhi::ResourceStates::Common);
				CHECK(recorder.GetLogs("TextureFirstUseRecorderTests.Unwatched").empty());

				const Test::TextureFirstUseRecorder::Log& uncommittedLog = recorder.GetLog(*uncommitted);
				CHECK(uncommittedLog.Used);
				CHECK_FALSE(uncommittedLog.PartialRequest);
				REQUIRE(uncommittedLog.WholeRequests.size() == 1);
				CHECK(uncommittedLog.WholeRequests.front().State == nvrhi::ResourceStates::CopyDest);
				CHECK_FALSE(uncommittedLog.WholeRequests.front().Committed);
				CHECK(AllAre(uncommittedLog.StatesAtFirstUse, nvrhi::ResourceStates::CopyDest));
			}
			device.RunGarbageCollection();
		}
	}

}
