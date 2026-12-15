#include "EnginePCH.h"
#include "Engine/Renderer/SceneRenderer.h"

#include "Engine/Core/Assert.h"
#include "Engine/Core/Log.h"
#include "Engine/Core/Profiler.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/RenderTargetPool.h"
#include "Engine/Renderer/Private/SceneRendererState.h"
#include "Engine/Renderer/RenderPassDeclaration.h"
#include "Engine/Renderer/TemporalHistory.h"
#include "Engine/Renderer/TextureViews.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <span>
#include <utility>

// The texture views of a view (M52, Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decisions 3F to 3H and 3L;
// Renderer/TextureViews.h; Architecture §8.3 "Texture views"): each a child SceneRenderer of the view's state, at its target's
// size, which renders the view's snapshot (never copied) through its TextureViewOverride under the view's TextureView<k> row,
// first in the Deform stage, before the view's own passes record anything that samples the image. The child's final image (an
// RGBA8_UNORM display-encoded image) is copied into the slot's TextureViewImageFormat image of the same size, the sRGB view of
// those bytes, so the Ui pass's Ldr quads decode it and encode it again unchanged: no shader, vertex layout or pipeline of its
// own. M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3J): a far view (TextureViewItem::Snapshot set)
// renders a copy of its own snapshot instead, its items' previous frame filled by the slot's own RenderViewHistory (restarted
// with the slot's camera history and whenever the slot's last render was its parent's snapshot). A child is never registered
// with the recreation registry (a registration cannot be dropped while the registry runs, GpuRecreation.cpp): it is a per-view
// object of its parent's state (the placement rule's place 2), which the parent's Release drops, its next Render creates again
// and its TrimUnused hook trims. It records no profiler zone of its own (no stage zones, no GPU profiler frame): its parent's
// row times its whole render, so profiler.capture and Perf.py count a frame's stages once.

namespace Engine {

	namespace Utils {

		// The Simple path's post-processing (decision 3G): `post` without GTAO, SSR, bloom, TAA or FXAA, and exposed manually: its
		// tonemap takes its view's adapted exposure (TextureViewOverride::AdaptedExposure) in place of an Exposure pass of its own.
		static PostProcessSettings MakeSimpleTextureViewPost(const PostProcessSettings& post)
		{
			PostProcessSettings simple = post;
			simple.SsaoEnabled = false;
			simple.SsrEnabled = false;
			simple.BloomEnabled = false;
			simple.AntiAliasing = RenderAntiAliasing::None;
			simple.ExposureMode = RenderExposureMode::Manual;
			return simple;
		}

		// A delta time a history may sum: finite and positive, else 0 (RenderViewHistory's rule).
		static float SanitizeDeltaTime(float deltaTime)
		{
			return std::isfinite(deltaTime) && deltaTime > 0.0f ? deltaTime : 0.0f;
		}

		// The counters a child's render recorded (the sums of its rows), its parent's TextureView<k> row's.
		static RenderPassCounters SumTextureViewCounters(const RenderStats& stats)
		{
			RenderPassCounters counters;
			const auto add = [](uint32_t total, uint32_t value)
			{
				return static_cast<uint32_t>(std::min<uint64_t>(static_cast<uint64_t>(total) + value, std::numeric_limits<uint32_t>::max()));
			};
			for (const RenderPassStats& pass : stats.Passes)
			{
				counters.DrawCalls = add(counters.DrawCalls, pass.DrawCalls);
				counters.Dispatches = add(counters.Dispatches, pass.Dispatches);
				counters.Triangles = add(counters.Triangles, pass.Triangles);
			}
			return counters;
		}

	}

	Result<Scope<SceneRenderer>> SceneRenderer::State::CreateTextureViewRenderer(uint32_t width, uint32_t height) const
	{
		// SceneRenderer::Create's renderer, through the setup it shares, without its registration (decision 3F).
		return CreateUnregistered(*Device, *PipelineSet, *Cache, *Assets, width, height);
	}

	Status SceneRenderer::State::EnsureTextureViewSlot(uint32_t slot, const TextureViewItem& view)
	{
		Detail::SceneRendererTextureViewSlot& entry = TextureViewSlots[slot];
		const uint32_t width = std::clamp(view.Width, MinTextureViewSize, MaxTextureViewSize);
		const uint32_t height = std::clamp(view.Height, MinTextureViewSize, MaxTextureViewSize);
		// A target of another size takes a new child (its history starts afresh at a new size anyway) and a new image; the old
		// ones go first, so they are not held while their replacements are created.
		if (entry.Renderer != nullptr && (entry.Renderer->GetWidth() != width || entry.Renderer->GetHeight() != height))
			entry.Renderer = nullptr;
		if (entry.Image != nullptr && (entry.Image->getDesc().width != width || entry.Image->getDesc().height != height))
		{
			entry.Image = nullptr;
			entry.HasImage = false;
		}
		if (entry.Renderer == nullptr)
		{
			ENGINE_TRY_ASSIGN(entry.Renderer, CreateTextureViewRenderer(width, height));
		}
		if (entry.Image == nullptr)
		{
			nvrhi::TextureDesc desc;
			desc.width = width;
			desc.height = height;
			desc.format = Detail::TextureViewImageFormat;
			desc.initialState = nvrhi::ResourceStates::ShaderResource;
			desc.keepInitialState = true;
			desc.debugName = std::format("SceneRenderer.TextureView{}", slot);
			ENGINE_TRY_ASSIGN(entry.Image, Device->CreateTexture(desc));
			entry.HasImage = false;
		}
		return {};
	}

	Status SceneRenderer::State::RenderTextureView(Detail::SceneRendererFrame& frame, uint32_t slot, const TextureViewItem& view, bool reset, bool& recorded)
	{
		Detail::SceneRendererTextureViewSlot& entry = TextureViewSlots[slot];
		// M68 (decision 3J): the snapshot the child renders, the parent's or a far view's own, whose history is the slot's.
		std::optional<RenderSnapshot> own;
		if (view.Snapshot != nullptr)
		{
			if (reset || !entry.OwnSnapshot)
				entry.OwnHistory.Reset();
			own.emplace(*view.Snapshot);
			// The parent's frame: its host's index and revision, which the child's submission identifies its image by.
			own->FrameIndex = frame.Snapshot->FrameIndex;
			own->SceneRevision = frame.Snapshot->SceneRevision;
			entry.OwnHistory.Apply(*own, 0.0f);
		}
		entry.OwnSnapshot = own.has_value();
		const RenderSnapshot& snapshot = own.has_value() ? *own : *frame.Snapshot;
		const bool full = view.Path == RenderTextureViewPath::Full;
		Detail::TextureViewOverride textureView{ .Camera = view.Camera,
			.Path = view.Path,
			.Post = full ? snapshot.Post : Utils::MakeSimpleTextureViewPost(snapshot.Post) };
		CameraData& camera = textureView.Camera;
		camera.ViewportWidth = entry.Renderer->GetWidth();
		camera.ViewportHeight = entry.Renderer->GetHeight();
		// The slot's camera history (decision 3G): its previous unjittered view-projection, its jitter's frame and the delta time
		// summed since its last render (this render's included), or afresh.
		const float deltaTime = entry.DeltaTime + Utils::SanitizeDeltaTime(frame.HasCamera ? frame.Camera.DeltaTime : 0.0f);
		if (reset)
		{
			entry.JitterFrame = 0;
			camera.PreviousViewProjection.reset();
			camera.DeltaTime = 0.0f;
		}
		else
		{
			++entry.JitterFrame;
			camera.PreviousViewProjection = entry.PreviousViewProjection;
			// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3G): across an origin move, the previous camera sees
			// this render space through T(Origin - its Origin), in double.
			const glm::dvec3 moved = snapshot.Origin - entry.Origin;
			if (camera.PreviousViewProjection.has_value() && moved != glm::dvec3(0.0))
				camera.PreviousViewProjection = glm::mat4(glm::dmat4(*camera.PreviousViewProjection) * glm::translate(glm::dmat4(1.0), moved));
			camera.DeltaTime = Utils::SanitizeDeltaTime(deltaTime);
		}
		camera.Jitter = full && textureView.Post.AntiAliasing == RenderAntiAliasing::Taa ? GetTaaJitter(entry.JitterFrame) : glm::vec2(0.0f);
		// A Simple view is exposed as its view is (decision 3G): by the view's adapted exposure of its last render (this render's
		// Exposure pass records after the texture views), while the view exposes by Auto and continues its history.
		if (!full && frame.Snapshot->Post.ExposureMode == RenderExposureMode::Auto && frame.IsLit && !frame.Wireframe && !frame.PixelArt && frame.HasCamera
			&& frame.Camera.PreviousViewProjection.has_value() && ExposureValid && ExposureStateBuffer != nullptr)
			textureView.AdaptedExposure = ExposureStateBuffer.Get();

		// The child renders the snapshot through the override, which an exception unwinding its Render clears too.
		SceneRenderer& child = *entry.Renderer;
		struct OverrideScope
		{
			State* Child = nullptr;

			~OverrideScope()
			{
				Child->TextureViewOverride = nullptr;
			}
		};
		child.m_State->TextureViewOverride = &textureView;
		Status rendered;
		{
			// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3B): the child's render, whose own zones nest
			// in it under the parent's Stage:Deform (a child records no stage zones).
			ENGINE_PROFILE_SCOPE("SceneRenderer::TextureView");
			const OverrideScope scope{ .Child = child.m_State.get() };
			rendered = child.Render(*frame.CommandList, snapshot);
		}
		recorded = child.m_State->PendingSubmission;
		entry.DeltaTime = 0.0f;
		entry.ProjectionKind = camera.ProjectionKind;
		entry.Width = camera.ViewportWidth;
		entry.Height = camera.ViewportHeight;
		if (!recorded)
		{
			// Nothing recorded (an error before recording): the next render starts afresh.
			entry.PreviousViewProjection.reset();
			return rendered;
		}
		entry.PreviousViewProjection = camera.Projection * camera.View;
		entry.Origin = snapshot.Origin; // M68
		// Its image: the child's display-encoded bytes, reinterpreted as sRGB (decision 3F).
		nvrhi::ITexture* image = child.GetFinalTexture();
		ENGINE_CORE_ASSERT(image != nullptr, "a texture view's child that recorded has a final image");
		if (image != nullptr)
		{
			frame.CommandList->copyTexture(entry.Image, nvrhi::TextureSlice(), image, nvrhi::TextureSlice());
			entry.HasImage = true;
		}
		return rendered;
	}

	void SceneRenderer::State::RecordTextureViews(Detail::SceneRendererFrame& frame)
	{
		// A child renders none (no recursion, decision 3J): its parent holds the slots.
		if (frame.TextureView != nullptr)
			return;
		const RenderSnapshot& snapshot = *frame.Snapshot;
		const std::span<const TextureViewItem> views(snapshot.TextureViews);
		// A view that draws no UI (a data view) renders no texture view, and holds none.
		const size_t used = frame.IsDataView ? 0 : std::min<size_t>(views.size(), MaxTextureViewsPerView);
		const uint64_t renderIndex = TextureViewRenders++;

		// The slots are the first MaxTextureViewsPerView texture views in list order, each keeping its camera's renderer and
		// history when the list's order moved it; the slots the snapshot no longer lists go.
		for (size_t index = 0; index < used; ++index)
		{
			const UUID camera = views[index].Camera.Entity;
			if (TextureViewSlots[index].Camera == camera)
				continue;
			for (size_t other = index + 1; other < TextureViewSlots.size(); ++other)
			{
				if (TextureViewSlots[other].Camera == camera && TextureViewSlots[other].Renderer != nullptr)
				{
					std::swap(TextureViewSlots[index], TextureViewSlots[other]);
					break;
				}
			}
		}
		for (size_t index = used; index < TextureViewSlots.size(); ++index)
			TextureViewSlots[index] = {};
		if (used == 0)
			return;
		if (views.size() > MaxTextureViewsPerView)
		{
			frame.DroppedTextureViews = static_cast<uint32_t>(views.size() - MaxTextureViewsPerView);
			if (!TextureViewLimitLogged)
			{
				TextureViewLimitLogged = true;
				ENGINE_CORE_WARN("{} texture view(s) beyond the view's {} are not rendered, and the raw images that show them draw their Color "
								 "(logged once per view)",
					frame.DroppedTextureViews, MaxTextureViewsPerView);
			}
		}

		// The view's history (decision 3G): restarted (a capture's first warm-up render, a cut, a scene change, a view without a
		// camera), every slot's restarts with it.
		const bool viewReset = !frame.HasCamera || !frame.Camera.PreviousViewProjection.has_value();
		const float viewDeltaTime = Utils::SanitizeDeltaTime(frame.HasCamera ? frame.Camera.DeltaTime : 0.0f);
		for (uint32_t index = 0; index < used; ++index)
		{
			const TextureViewItem& view = views[index];
			Detail::SceneRendererTextureViewSlot& slot = TextureViewSlots[index];
			frame.TextureViewCameras.push_back(view.Camera.Entity);
			// Another camera in the slot: its image shows the old one, and its history is the old one's.
			if (slot.Camera != view.Camera.Entity)
			{
				slot.Camera = view.Camera.Entity;
				slot.HasImage = false;
				slot.PreviousViewProjection.reset();
			}
			const uint32_t width = std::clamp(view.Width, MinTextureViewSize, MaxTextureViewSize);
			const uint32_t height = std::clamp(view.Height, MinTextureViewSize, MaxTextureViewSize);
			const bool reset = viewReset || !slot.PreviousViewProjection.has_value() || slot.ProjectionKind != view.Camera.ProjectionKind || slot.Width != width
				|| slot.Height != height;
			const bool due = TextureViewsEveryRender || !slot.HasImage || reset || IsTextureViewDue(renderIndex, index, view.UpdateInterval);
			if (!due)
			{
				// Between its renders a raw image samples its last image (decision 3H).
				++frame.SkippedTextureViews;
				slot.DeltaTime += viewDeltaTime;
				frame.TextureViewImages[index] = slot.Image.Get();
				continue;
			}
			// A child or image that cannot be created falls back for this render: its raw images draw their Color, and the error
			// is the render's, which its host trims for (decision 3L; ADR 0029 decision 44).
			if (const Status ensured = EnsureTextureViewSlot(index, view); !ensured)
			{
				frame.KeepFirstError(std::unexpected(Error(ensured.error()).WithContext(std::format("the texture view of camera {} is not drawn this render", slot.Camera))));
				++frame.DroppedTextureViews;
				slot.PreviousViewProjection.reset();
				continue;
			}
			frame.Recording->BeginPass(Detail::TextureViewsRows[index], frame.CommandList);
			bool recorded = false;
			const Status rendered = RenderTextureView(frame, index, view, reset, recorded);
			frame.Recording->EndPass(recorded ? Utils::SumTextureViewCounters(slot.Renderer->GetRenderStats()) : RenderPassCounters{});
			if (recorded)
			{
				// M67 (Docs/Decisions/0090-m67-island-frames-and-release.md decision 3B, the W67.2 record): the child's static
				// preparation and deformations count in this render, inside whose Deform stage they ran (a minimap's share of an
				// island's frame).
				const RenderStats& child = slot.Renderer->GetRenderStats();
				frame.StaticCellsPrepared += child.StaticCellsPrepared;
				frame.StaticItemsPrepared += child.StaticItemsPrepared;
				frame.StaticCellsPending += child.StaticCellsPending;
				frame.StaticRecordsWritten += child.StaticRecordsWritten;
				frame.DeformEntriesCreated += child.DeformEntriesCreated;
			}
			if (!rendered)
				frame.KeepFirstError(std::unexpected(Error(rendered.error()).WithContext(std::format("while rendering the texture view of camera {}", slot.Camera))));
			if (!recorded || !slot.HasImage)
			{
				++frame.DroppedTextureViews;
				continue;
			}
			++frame.TextureViewsRendered;
			frame.TextureViewImages[index] = slot.Image.Get();
		}
	}

	void SceneRenderer::State::SubmitTextureViews(uint64_t frameIndex, uint64_t submissionId)
	{
		for (Detail::SceneRendererTextureViewSlot& slot : TextureViewSlots)
		{
			if (slot.Renderer != nullptr)
				slot.Renderer->OnSubmitted(frameIndex, submissionId);
		}
	}

	void SceneRenderer::State::AbandonTextureViews()
	{
		for (Detail::SceneRendererTextureViewSlot& slot : TextureViewSlots)
		{
			if (slot.Renderer == nullptr)
				continue;
			slot.Renderer->m_State->PendingSubmission = false;
			slot.Renderer->m_State->PendingTimingSlot.reset();
		}
	}

	void SceneRenderer::State::TrimTextureViews()
	{
		for (Detail::SceneRendererTextureViewSlot& slot : TextureViewSlots)
		{
			if (slot.Renderer != nullptr)
			{
				slot.Renderer->m_State->TargetPool->TrimUnused();
				slot.Renderer->m_State->DeformPool.clear(); // M67 (decision 3F)
			}
		}
	}

}
