#include "EnginePCH.h"
#include "Engine/Renderer/TextRenderer.h"

#include "Engine/Asset/AssetDiagnostic.h"
#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/BuiltinAssets.h"
#include "Engine/Asset/FontData.h"
#include "Engine/Core/Assert.h"
#include "Engine/Core/Log.h"
#include "Engine/Graphics/GraphicsDevice.h"
#include "Engine/Graphics/HostImageUpload.h"
#include "Engine/Renderer/DrawMask.h"
#include "Engine/Renderer/RenderStats.h"
#include "Engine/Renderer/SceneTargetFormats.h"
#include "Engine/Renderer/TextLayout.h"
#include "Shared/TextVertex.h"
#include "Shared/UiMaskConstants.h"
#include "Shared/ViewConstants.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <compare>
#include <cstddef>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

// Record lays every drawable item out on the CPU into one vertex list (six vertices per glyph quad, Shared/TextVertex.h
// says how the vertex shader places each mode), cutting it into batches wherever the atlas or the pipeline changes, so the
// items keep their order; then it uploads the list once and draws the batches. RecordGlyphRuns (M22) does the same with its
// caller's glyphs, already in the framebuffer's pixels, cutting batches also where the scissor changes, each run's glyphs as
// screen vertices on top (C22.3: a World canvas's run as world vertices placed by its matrix, depth-tested, without a
// scissor); both share the vertex buffer, the binding sets and the drawing (State::Submit). Font atlases are
// mirrored per (font handle, version); a missing font and a null font share the Default font's mirror, because both resolve
// to the font placeholder.
// An atlas is uploaded through HostImageUpload, whose command lists are not immediate ones and are executed at once, so it
// can be created while the caller's frame command list is open (NVRHI allows one open immediate list at a time) and a
// mirror is never left empty by a frame list its caller did not execute.

namespace Engine {

	namespace {

		// One glyph vertex of the Text program (Passes/Text.slang VertexInput, in this order).
		struct TextVertex
		{
			glm::vec3 Position = glm::vec3(0.0f);
			glm::vec2 Corner = glm::vec2(0.0f);
			glm::vec2 TexCoord = glm::vec2(0.0f);
			glm::vec4 Color = glm::vec4(1.0f);
			uint32_t Mode = TextVertexScreen;
		};

		static_assert(sizeof(TextVertex) == 48, "a text vertex is 12 floats and a uint, tightly packed");

		struct AtlasKey
		{
			AssetHandle Handle{};
			uint64_t Version = 0;

			std::strong_ordering operator<=>(const AtlasKey&) const = default;
			bool operator==(const AtlasKey&) const = default;
		};

		// The mirror of one font version's atlas.
		struct AtlasEntry
		{
			nvrhi::TextureHandle Texture{}; // null when the font has no atlas or its upload failed (its texts are skipped)
			bool IsUsed = false;            // used by a Record since the last CollectStale
		};

		// A font resolved for one Record: the data to lay out with and its atlas mirror.
		struct ResolvedFont
		{
			AssetHandle Requested{};
			AssetRef<FontData> Font{};
			nvrhi::ITexture* Atlas = nullptr; // null: the font's texts are skipped
		};

		// A run of consecutive vertices drawn with one atlas, one pipeline and one scissor.
		struct TextBatch
		{
			nvrhi::ITexture* Atlas = nullptr;
			size_t Pipeline = 0;
			uint32_t FirstVertex = 0;
			uint32_t VertexCount = 0;
			// The atlas's font's FontData::Spread, the Text program's push constants (TextConstants).
			float Spread = 8.0f;
			// The draw's scissor in the framebuffer's pixels, inside its extent; nullopt: the whole extent (Record's batches).
			std::optional<nvrhi::Rect> Scissor{};
			// M58 (Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3F): a masked glyph run's mask (its pipeline a masked
			// one), borrowed for the record; null unmasked.
			const DrawMask* Mask = nullptr;
		};

		// Where a glyph corner goes: the vertex's Position and Corner (Shared/TextVertex.h).
		struct PlacedCorner
		{
			glm::vec3 Position = glm::vec3(0.0f);
			glm::vec2 Corner = glm::vec2(0.0f);
		};

	}

	namespace Utils {

		constexpr std::string_view TextProgram = "Text";
		// The push constants' slot (TextConstants): NVRHI counts push constants among the constant buffers' slots, which b0
		// (ViewConstants) takes.
		constexpr uint32_t TextPushConstantsSlot = 1;
		// Indices of the four pipelines (GetLayoutDescriptions' order): M58's masked twins after the two (decision 3F).
		constexpr size_t TextTestedPipeline = 0;
		constexpr size_t TextOnTopPipeline = 1;
		constexpr size_t TextTestedMaskedPipeline = 2;
		constexpr size_t TextOnTopMaskedPipeline = 3;
		static_assert(TextOnTopMaskedPipeline + 1 == TextRenderer::PipelineCount);
		// M58: the masked layout's registers: the mask image (t1), its sampler (s1) and the mask constants (b2, slot 1 being the
		// push constants').
		constexpr uint32_t TextMaskImageSlot = 1;
		constexpr uint32_t TextMaskSamplerSlot = 1;
		constexpr uint32_t TextMaskConstantsSlot = 2;
		// The first capacity of the vertex buffer, in vertices; it doubles until a record fits, up to MaxTextVertices.
		constexpr size_t InitialTextVertexCapacity = 6 * 1024;
		// The most vertices one record lays out and draws (TextRenderer.h): 2^20 vertices of 48 bytes, 48 MiB, the vertex
		// buffer's largest size, so text that external input controls (scene files, entity.update, scripts) cannot exhaust
		// CPU or GPU memory, as MaxDebugLineVertices bounds the debug lines.
		constexpr size_t MaxTextVertices = size_t{ 1 } << 20;
		constexpr size_t VerticesPerQuad = 6;
		// A glyph quad's two triangles (top left, top right, bottom right; top left, bottom right, bottom left), as indices of
		// its corners in that order.
		constexpr std::array<size_t, 6> QuadCornerOrder = { 0, 1, 2, 0, 2, 3 };

		// A text pipeline's layout; M58's masked ones add the mask image, its sampler and the mask constants and draw with the
		// masked entries.
		static PipelineLayoutDescription MakeTextDescription(std::string name, bool masked)
		{
			nvrhi::BindingLayoutDesc layout;
			layout.visibility = nvrhi::ShaderType::All;
			layout.registerSpace = 0;
			layout.registerSpaceIsDescriptorSet = true;
			layout.bindings = {
				nvrhi::BindingLayoutItem::ConstantBuffer(0),
				nvrhi::BindingLayoutItem::PushConstants(Utils::TextPushConstantsSlot, sizeof(TextConstants)),
				nvrhi::BindingLayoutItem::Texture_SRV(0),
				nvrhi::BindingLayoutItem::Sampler(0),
			};
			PipelineLayoutDescription description{
				.Name = std::move(name),
				.Program = std::string(TextProgram),
				.Entries = { masked ? "VSMasked" : "VSMain", masked ? "PSMasked" : "PSMain" },
				.BindingLayouts = {},
				.ConstantBuffers = { { .Set = 0, .Register = 0, .ByteSize = sizeof(ViewConstants) } },
			};
			if (masked)
			{
				layout.bindings.push_back(nvrhi::BindingLayoutItem::Texture_SRV(TextMaskImageSlot));
				layout.bindings.push_back(nvrhi::BindingLayoutItem::Sampler(TextMaskSamplerSlot));
				layout.bindings.push_back(nvrhi::BindingLayoutItem::ConstantBuffer(TextMaskConstantsSlot));
				description.ConstantBuffers.push_back({ .Set = 0, .Register = TextMaskConstantsSlot, .ByteSize = sizeof(UiMaskConstants) });
			}
			description.BindingLayouts = { layout };
			return description;
		}

		static std::vector<PipelineLayoutDescription> MakeTextDescriptions()
		{
			return { MakeTextDescription("TextTested", false), MakeTextDescription("TextOnTop", false), MakeTextDescription("TextTestedMasked", true),
				MakeTextDescription("TextOnTopMasked", true) };
		}

		static std::vector<nvrhi::VertexAttributeDesc> MakeTextVertexAttributes()
		{
			constexpr uint32_t Stride = sizeof(TextVertex);
			const auto attribute = [](const char* name, nvrhi::Format format, size_t offset)
			{
				return nvrhi::VertexAttributeDesc().setName(name).setFormat(format).setOffset(static_cast<uint32_t>(offset)).setElementStride(Stride);
			};
			return {
				attribute("POSITION", nvrhi::Format::RGB32_FLOAT, offsetof(TextVertex, Position)),
				attribute("CORNER", nvrhi::Format::RG32_FLOAT, offsetof(TextVertex, Corner)),
				attribute("TEXCOORD", nvrhi::Format::RG32_FLOAT, offsetof(TextVertex, TexCoord)),
				attribute("COLOR", nvrhi::Format::RGBA32_FLOAT, offsetof(TextVertex, Color)),
				attribute("MODE", nvrhi::Format::R32_UINT, offsetof(TextVertex, Mode)),
			};
		}

		// A text pipeline: double-sided glyph quads with straight alpha into the overlay framebuffer, depth-tested against
		// SceneDepth (reverse-Z, GreaterOrEqual, no writes) or on top.
		static GraphicsPipelineSpecification MakeTextSpecification(PipelineLayoutDescription layout, bool depthTested,
			const std::vector<nvrhi::BindingLayoutHandle>& sharedLayouts)
		{
			GraphicsPipelineSpecification specification;
			specification.Layout = std::move(layout);
			specification.SharedBindingLayouts = sharedLayouts;
			specification.VertexAttributes = MakeTextVertexAttributes();
			specification.Primitive = nvrhi::PrimitiveType::TriangleList;
			nvrhi::BlendState::RenderTarget& blend = specification.RenderState.blendState.targets[0];
			blend.enableBlend()
				.setSrcBlend(nvrhi::BlendFactor::SrcAlpha)
				.setDestBlend(nvrhi::BlendFactor::InvSrcAlpha)
				.setBlendOp(nvrhi::BlendOp::Add)
				.setSrcBlendAlpha(nvrhi::BlendFactor::One)
				.setDestBlendAlpha(nvrhi::BlendFactor::InvSrcAlpha)
				.setBlendOpAlpha(nvrhi::BlendOp::Add);
			specification.RenderState.rasterState.setCullNone().enableDepthClip();
			specification.RenderState.depthStencilState.setDepthTestEnable(depthTested)
				.setDepthWriteEnable(false)
				.setDepthFunc(nvrhi::ComparisonFunc::GreaterOrEqual)
				.setStencilEnable(false);
			specification.Framebuffer = GetOverlayFramebufferInfo();
			return specification;
		}

		static bool IsFinite(const glm::vec2& vector)
		{
			return std::isfinite(vector.x) && std::isfinite(vector.y);
		}

		static bool IsFinite(const glm::vec3& vector)
		{
			return std::isfinite(vector.x) && std::isfinite(vector.y) && std::isfinite(vector.z);
		}

		static bool IsFinite(const glm::vec4& vector)
		{
			return std::isfinite(vector.x) && std::isfinite(vector.y) && std::isfinite(vector.z) && std::isfinite(vector.w);
		}

		static bool IsFinite(const glm::mat4& matrix)
		{
			return IsFinite(matrix[0]) && IsFinite(matrix[1]) && IsFinite(matrix[2]) && IsFinite(matrix[3]);
		}

		static bool IsValidSize(float size)
		{
			return std::isfinite(size) && size > 0.0f;
		}

		// Whether every vertex's Position and Corner is finite: finite inputs can still place a glyph beyond float's range (a
		// huge Size, a long line), and such a vertex never reaches the GPU.
		static bool HasFinitePlacement(std::span<const TextVertex> vertices)
		{
			return std::ranges::all_of(vertices, [](const TextVertex& vertex)
			{
				return IsFinite(vertex.Position) && IsFinite(vertex.Corner);
			});
		}

		// Whether a text item has the values its space reads, all finite, and something to draw.
		static bool IsDrawable(const TextItem& item)
		{
			if (item.Text.empty() || !IsValidSize(item.Size) || !IsFinite(item.Color) || !IsFinite(item.Pivot))
				return false;
			if (item.Space == RenderTextSpace::World)
				return IsFinite(item.World);
			return IsFinite(item.Anchor) && IsFinite(item.Offset);
		}

		// The readable name of `handle` for debug names and diagnostics: its reference path, or its 16 hex digits.
		static std::string GetFontName(const AssetManager& assets, AssetHandle handle)
		{
			std::string path = assets.GetReferencePath(handle);
			return path.empty() ? handle.ToString() : path;
		}

		// An immutable R8_UNORM texture holding `font`'s atlas, through HostImageUpload (see the file comment).
		static Result<nvrhi::TextureHandle> UploadAtlas(GraphicsDevice& device, const FontData& font, const std::string& name)
		{
			nvrhi::TextureDesc desc;
			desc.width = font.AtlasWidth;
			desc.height = font.AtlasHeight;
			desc.format = nvrhi::Format::R8_UNORM;
			desc.dimension = nvrhi::TextureDimension::Texture2D;
			desc.debugName = std::format("{} (atlas)", name);
			const std::array<TextureSubresourceData, 1> subresources = { TextureSubresourceData{
				.MipLevel = 0,
				.ArraySlice = 0,
				.Data = std::span<const std::byte>(font.AtlasPixels),
				.RowPitch = 0,
				.DepthPitch = 0,
			} };
			// HostImageUpload's command lists are not immediate ones, so the upload works while the caller's frame list is open.
			ENGINE_TRY_ASSIGN(TextureUpload upload, device.GetHostImageUpload().CreateTexture(desc, subresources));
			return std::move(upload.Texture);
		}

		// The intersection of a glyph run's `scissor` (or the whole extent) with a `width` x `height` framebuffer's extent;
		// empty when they do not overlap (QuadBatcher's rule for its scissor).
		static nvrhi::Rect ClipGlyphScissor(const std::optional<nvrhi::Rect>& scissor, uint32_t width, uint32_t height)
		{
			constexpr uint32_t Largest = static_cast<uint32_t>(std::numeric_limits<int>::max());
			const int extentX = static_cast<int>(std::min(width, Largest));
			const int extentY = static_cast<int>(std::min(height, Largest));
			if (!scissor)
				return nvrhi::Rect(0, extentX, 0, extentY);
			return nvrhi::Rect(std::clamp(scissor->minX, 0, extentX), std::clamp(scissor->maxX, 0, extentX), std::clamp(scissor->minY, 0, extentY),
				std::clamp(scissor->maxY, 0, extentY));
		}

		// Appends the six vertices of each quad of `layout`, each corner placed by `place` (block em units -> PlacedCorner).
		template<typename Place>
		static void AppendQuads(std::vector<TextVertex>& vertices, const TextLayoutResult& layout, const glm::vec4& color, uint32_t mode,
			const Place& place)
		{
			for (const TextGlyphQuad& quad : layout.Quads)
			{
				const std::array<glm::vec2, 4> corners = {
					quad.PositionMin,
					glm::vec2(quad.PositionMax.x, quad.PositionMin.y),
					quad.PositionMax,
					glm::vec2(quad.PositionMin.x, quad.PositionMax.y),
				};
				const std::array<glm::vec2, 4> texCoords = {
					quad.AtlasMin,
					glm::vec2(quad.AtlasMax.x, quad.AtlasMin.y),
					quad.AtlasMax,
					glm::vec2(quad.AtlasMin.x, quad.AtlasMax.y),
				};
				for (const size_t corner : QuadCornerOrder)
				{
					const PlacedCorner placed = place(corners[corner]);
					vertices.push_back({ .Position = placed.Position, .Corner = placed.Corner, .TexCoord = texCoords[corner], .Color = color, .Mode = mode });
				}
			}
		}

	}

	struct TextRenderer::State
	{
		GraphicsDevice* Device = nullptr; // documented back-reference
		std::vector<GraphicsPipeline> Pipelines{};
		nvrhi::SamplerHandle Sampler{};
		nvrhi::BufferHandle Vertices{};
		size_t VertexCapacity = 0;
		std::map<AtlasKey, AtlasEntry> Atlases{};
		bool HasWarnedBudget = false; // the vertex-budget warning is logged once per renderer
		// Reused by every Record.
		std::vector<TextVertex> Staging{};
		std::vector<TextBatch> Batches{};
		std::vector<ResolvedFont> Fonts{};

		// The font `handle` resolves to (null: the Default font) with its atlas mirror, uploading the atlas when this version
		// has none yet; each handle is resolved once per Record.
		[[nodiscard]] const ResolvedFont& ResolveFont(AssetManager& assets, AssetHandle handle);
		// Batches the vertices added to Staging since `firstVertex`, drawn from the atlas of a font whose FontData::Spread is
		// `spread`: they extend the last batch when it has the same atlas, spread, pipeline, scissor and (M58) mask, and start a
		// new one otherwise.
		void AddBatch(nvrhi::ITexture* atlas, float spread, size_t pipeline, size_t firstVertex, const std::optional<nvrhi::Rect>& scissor = std::nullopt,
			const DrawMask* mask = nullptr);
		// Uploads Staging (not empty) and draws Batches into `framebuffer`, its whole extent the viewport and each batch clipped
		// to its scissor, with ViewConstants `viewConstants` and binding sets from `bindings`, inside the debug marker `marker`,
		// adding the draw calls and triangles to `counters`. Everything that can fail comes before the first command. Errors:
		// Gpu when the vertex buffer or a binding set cannot be created (nothing is recorded), with `context` added.
		[[nodiscard]] Status Submit(nvrhi::ICommandList& commandList, PassBindingCache& bindings, nvrhi::IFramebuffer& framebuffer, nvrhi::IBuffer& viewConstants,
			const char* marker, std::string_view context, RenderPassCounters& counters);
	};

	const ResolvedFont& TextRenderer::State::ResolveFont(AssetManager& assets, AssetHandle handle)
	{
		if (const auto found = std::ranges::find(Fonts, handle, &ResolvedFont::Requested); found != Fonts.end())
			return *found;

		// The font placeholder is the Default font when it loads (AssetManager::GetPlaceholder); a null handle is the
		// placeholder without a diagnostic, a missing or failed font the placeholder with one (GetOrPlaceholder). The
		// placeholder is asked for only when it is used, so a font that loads never needs the Default font (whose absence
		// GetPlaceholder reports as an error).
		ResolvedFont& resolved = Fonts.emplace_back();
		resolved.Requested = handle;
		if (handle.IsValid())
		{
			if (const Result<AssetRef<Asset>> loaded = assets.Load(handle); loaded.has_value())
				resolved.Font = AssetCast<FontData>(*loaded);
		}
		const bool isPlaceholder = resolved.Font == nullptr;
		if (isPlaceholder)
		{
			// The manager remembers the failed load, so GetOrPlaceholder only reports it (once) and serves the placeholder.
			resolved.Font = handle.IsValid() ? assets.GetOrPlaceholder<FontData>(handle) : AssetCast<FontData>(assets.GetPlaceholder(AssetType::Font));
		}
		if (resolved.Font == nullptr)
			return resolved;
		const AssetHandle mirrored = isPlaceholder ? GetPlaceholderHandle(AssetType::Font) : handle;
		const AtlasKey key = { .Handle = mirrored, .Version = assets.GetVersion(mirrored) };
		auto entry = Atlases.find(key);
		if (entry == Atlases.end())
		{
			AtlasEntry created;
			const FontData& font = *resolved.Font;
			if (font.AtlasWidth > 0 && font.AtlasHeight > 0 && !font.Glyphs.empty())
			{
				const std::string name = Utils::GetFontName(assets, mirrored);
				Result<nvrhi::TextureHandle> uploaded = Utils::UploadAtlas(*Device, font, name);
				if (uploaded.has_value())
				{
					created.Texture = std::move(*uploaded);
				}
				else
				{
					// Reported once per font version: the failed entry stays until the font changes or goes unused (§8.14 item 7).
					AssetDiagnostic diagnostic;
					diagnostic.Severity = DiagnosticSeverity::Error;
					diagnostic.Code = std::string(AssetUploadFailedCode);
					diagnostic.Asset = mirrored;
					diagnostic.Path = name.substr(0, name.find('#'));
					diagnostic.Message = std::format("cannot upload the atlas of font '{}' to the GPU: {}; its texts are not drawn", name, uploaded.error().ToString());
					diagnostic.Hint = "the upload is tried again when the font changes; when the device is out of memory, use fewer or smaller "
									  "fonts and textures";
					assets.ReportDiagnostic(std::move(diagnostic));
				}
			}
			entry = Atlases.insert_or_assign(key, std::move(created)).first;
		}
		entry->second.IsUsed = true;
		resolved.Atlas = entry->second.Texture.Get();
		return resolved;
	}

	void TextRenderer::State::AddBatch(nvrhi::ITexture* atlas, float spread, size_t pipeline, size_t firstVertex, const std::optional<nvrhi::Rect>& scissor,
		const DrawMask* mask)
	{
		const uint32_t count = static_cast<uint32_t>(Staging.size() - firstVertex);
		if (count == 0)
			return;
		if (!Batches.empty() && Batches.back().Atlas == atlas && Batches.back().Spread == spread && Batches.back().Pipeline == pipeline
			&& Batches.back().Scissor == scissor && Batches.back().Mask == mask)
		{
			Batches.back().VertexCount += count;
			return;
		}
		Batches.push_back({ .Atlas = atlas,
			.Pipeline = pipeline,
			.FirstVertex = static_cast<uint32_t>(firstVertex),
			.VertexCount = count,
			.Spread = spread,
			.Scissor = scissor,
			.Mask = mask });
	}

	Status TextRenderer::State::Submit(nvrhi::ICommandList& commandList, PassBindingCache& bindings, nvrhi::IFramebuffer& framebuffer, nvrhi::IBuffer& viewConstants,
		const char* marker, std::string_view context, RenderPassCounters& counters)
	{
		ENGINE_CORE_ASSERT(!Staging.empty(), "TextRenderer::State::Submit needs vertices");
		// The list never exceeds MaxTextVertices, so neither does the buffer.
		const size_t vertexCount = Staging.size();
		if (Vertices == nullptr || VertexCapacity < vertexCount)
		{
			size_t capacity = std::max(VertexCapacity, Utils::InitialTextVertexCapacity);
			while (capacity < vertexCount)
				capacity *= 2;
			capacity = std::min(capacity, Utils::MaxTextVertices);
			nvrhi::BufferDesc desc;
			desc.byteSize = static_cast<uint64_t>(capacity) * sizeof(TextVertex);
			desc.isVertexBuffer = true;
			desc.initialState = nvrhi::ResourceStates::VertexBuffer;
			desc.keepInitialState = true;
			desc.debugName = "TextRenderer.Vertices";
			ENGINE_TRY_ASSIGN(nvrhi::BufferHandle buffer, WithContext(Device->CreateBuffer(desc), std::string(context)));
			Vertices = std::move(buffer);
			VertexCapacity = capacity;
		}
		nvrhi::IBindingLayout& layout = *Pipelines[Utils::TextTestedPipeline].BindingLayouts[0];
		// M58: a masked batch's set adds its mask's image (the atlas in its place for a shape without one, its value unread),
		// the atlas sampler for it and its constants' range.
		nvrhi::IBindingLayout& maskedLayout = *Pipelines[Utils::TextTestedMaskedPipeline].BindingLayouts[0];
		std::vector<nvrhi::IBindingSet*> sets;
		sets.reserve(Batches.size());
		for (const TextBatch& batch : Batches)
		{
			nvrhi::BindingSetDesc desc;
			desc.bindings = {
				nvrhi::BindingSetItem::ConstantBuffer(0, &viewConstants),
				nvrhi::BindingSetItem::PushConstants(Utils::TextPushConstantsSlot, sizeof(TextConstants)),
				nvrhi::BindingSetItem::Texture_SRV(0, batch.Atlas),
				nvrhi::BindingSetItem::Sampler(0, Sampler),
			};
			if (batch.Mask != nullptr)
			{
				desc.bindings.push_back(nvrhi::BindingSetItem::Texture_SRV(Utils::TextMaskImageSlot, batch.Mask->Image != nullptr ? batch.Mask->Image : batch.Atlas));
				desc.bindings.push_back(nvrhi::BindingSetItem::Sampler(Utils::TextMaskSamplerSlot, Sampler));
				desc.bindings.push_back(nvrhi::BindingSetItem::ConstantBuffer(Utils::TextMaskConstantsSlot, batch.Mask->Constants,
					nvrhi::BufferRange(batch.Mask->Offset, UiMaskConstantsStride)));
			}
			ENGINE_TRY_ASSIGN(nvrhi::IBindingSet * set,
				WithContext(bindings.GetOrCreate(*Device, desc, batch.Mask != nullptr ? maskedLayout : layout), std::string(context)));
			sets.push_back(set);
		}

		const nvrhi::FramebufferInfoEx& target = framebuffer.getFramebufferInfo();
		const nvrhi::Viewport viewport(static_cast<float>(std::max(target.width, 1U)), static_cast<float>(std::max(target.height, 1U)));
		const nvrhi::Rect extent(viewport);
		commandList.beginMarker(marker);
		commandList.writeBuffer(Vertices, Staging.data(), vertexCount * sizeof(TextVertex), 0);
		nvrhi::GraphicsState graphics;
		graphics.framebuffer = &framebuffer;
		graphics.viewport.addViewportAndScissorRect(viewport);
		graphics.bindings.push_back(nullptr);
		graphics.addVertexBuffer(nvrhi::VertexBufferBinding().setBuffer(Vertices).setSlot(0).setOffset(0));
		for (size_t index = 0; index < Batches.size(); ++index)
		{
			const TextBatch& batch = Batches[index];
			nvrhi::IGraphicsPipeline* pipeline = Pipelines[batch.Pipeline].Pipeline;
			const nvrhi::Rect scissor = batch.Scissor.value_or(extent);
			const bool spreadChanged = index > 0 && Batches[index - 1].Spread != batch.Spread;
			if (index == 0 || spreadChanged || graphics.pipeline != pipeline || graphics.bindings[0] != sets[index] || graphics.viewport.scissorRects[0] != scissor)
			{
				graphics.pipeline = pipeline;
				graphics.bindings[0] = sets[index];
				graphics.viewport.scissorRects[0] = scissor;
				commandList.setGraphicsState(graphics);
				// Push constants follow the graphics state they are set after (NVRHI).
				const TextConstants constants{ .Spread = batch.Spread };
				commandList.setPushConstants(&constants, sizeof(constants));
			}
			nvrhi::DrawArguments arguments;
			arguments.vertexCount = batch.VertexCount;
			arguments.startVertexLocation = batch.FirstVertex;
			commandList.draw(arguments);
			++counters.DrawCalls;
			counters.Triangles += batch.VertexCount / 3;
		}
		commandList.endMarker();
		return {};
	}

	TextRenderer::TextRenderer(ConstructionKey /*key*/)
		: m_State(CreateScope<State>())
	{
	}

	TextRenderer::~TextRenderer() = default;

	Result<Scope<TextRenderer>> TextRenderer::Create(GraphicsDevice& device, PipelineFactory& pipelines)
	{
		Scope<TextRenderer> renderer = CreateScope<TextRenderer>(ConstructionKey());
		State& state = *renderer->m_State;
		state.Device = &device;
		std::vector<PipelineLayoutDescription> descriptions = Utils::MakeTextDescriptions();
		// Both pipelines share one binding layout, so one binding set per atlas and view serves both; M58's masked twins share
		// theirs.
		ENGINE_TRY_ASSIGN(const std::vector<nvrhi::BindingLayoutHandle> sharedLayouts,
			WithContext(pipelines.CreateBindingLayouts(descriptions[Utils::TextTestedPipeline]), "while creating the text pipelines"));
		ENGINE_TRY_ASSIGN(const std::vector<nvrhi::BindingLayoutHandle> maskedLayouts,
			WithContext(pipelines.CreateBindingLayouts(descriptions[Utils::TextTestedMaskedPipeline]), "while creating the text pipelines"));
		for (size_t index = 0; index < descriptions.size(); ++index)
		{
			const bool depthTested = index == Utils::TextTestedPipeline || index == Utils::TextTestedMaskedPipeline;
			const bool masked = index == Utils::TextTestedMaskedPipeline || index == Utils::TextOnTopMaskedPipeline;
			ENGINE_TRY_ASSIGN(GraphicsPipeline pipeline,
				WithContext(pipelines.CreateGraphicsPipeline(
								Utils::MakeTextSpecification(std::move(descriptions[index]), depthTested, masked ? maskedLayouts : sharedLayouts)),
					"while creating the text pipelines"));
			state.Pipelines.push_back(std::move(pipeline));
		}
		nvrhi::SamplerDesc samplerDesc;
		samplerDesc.setAllFilters(true).setAllAddressModes(nvrhi::SamplerAddressMode::Clamp);
		ENGINE_TRY_ASSIGN(state.Sampler, WithContext(device.CreateSampler(samplerDesc), "while creating the text renderer"));
		return renderer;
	}

	std::vector<PipelineLayoutDescription> TextRenderer::GetLayoutDescriptions()
	{
		return Utils::MakeTextDescriptions();
	}

	uint32_t TextRenderer::GetPipelineCount() const
	{
		return static_cast<uint32_t>(m_State->Pipelines.size());
	}

	Result<uint32_t> TextRenderer::Record(nvrhi::ICommandList& commandList, PassBindingCache& bindings, const TextRenderInputs& inputs)
	{
		RenderPassCounters counters{};
		return RecordCounted(commandList, bindings, inputs, counters);
	}

	Result<uint32_t> TextRenderer::RecordGlyphRuns(nvrhi::ICommandList& commandList, PassBindingCache& bindings, const TextGlyphRenderInputs& inputs,
		RenderPassCounters& counters)
	{
		ENGINE_CORE_ASSERT(inputs.Assets != nullptr && inputs.Framebuffer != nullptr && inputs.ViewConstants != nullptr,
			"TextRenderer::RecordGlyphRuns needs an asset manager, a framebuffer and ViewConstants");
		if (inputs.Assets == nullptr || inputs.Framebuffer == nullptr || inputs.ViewConstants == nullptr)
			return MakeError(ErrorCode::InvalidArgument, "the glyph runs need an asset manager, a framebuffer and ViewConstants");
		State& state = *m_State;
		state.Staging.clear();
		state.Batches.clear();
		state.Fonts.clear();

		const nvrhi::FramebufferInfoEx& target = inputs.Framebuffer->getFramebufferInfo();
		const uint32_t width = std::max(target.width, 1U);
		const uint32_t height = std::max(target.height, 1U);
		// Framebuffer pixels (+y down) to normalized device coordinates (+y up), as Record places its screen texts.
		const glm::vec2 pixelToNdc = glm::vec2(2.0f, -2.0f) / glm::vec2(static_cast<float>(width), static_cast<float>(height));
		AssetManager& assets = *inputs.Assets;
		uint32_t drawn = 0;
		uint32_t budgetSkipped = 0; // runs left out because their glyphs exceed the vertex budget

		for (const TextGlyphRun& run : inputs.Runs)
		{
			const bool inside = static_cast<size_t>(run.FirstGlyph) + run.GlyphCount <= inputs.Glyphs.size();
			ENGINE_CORE_ASSERT(inside, "a glyph run's glyphs [{}, +{}) lie outside the {} glyphs given", run.FirstGlyph, run.GlyphCount, inputs.Glyphs.size());
			if (!inside || run.GlyphCount == 0 || !Utils::IsFinite(run.Color))
				continue;
			// C22.3 (decision 51): a World canvas's run is placed in the world by its matrix and drawn depth-tested; its glyphs
			// are already clipped on the CPU, so it takes no scissor.
			ENGINE_CORE_ASSERT(!run.World.has_value() || !run.Scissor.has_value(), "a World canvas's glyph run takes no scissor");
			const bool world = run.World.has_value();
			if (world && !Utils::IsFinite(*run.World))
				continue;
			// M58 (Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3E): a masked run needs its constants; a turned
			// run's glyph corners are placed by its transform first.
			ENGINE_CORE_ASSERT(run.Mask == nullptr || run.Mask->Constants != nullptr, "a masked glyph run needs its mask's constants");
			if (run.Mask != nullptr && run.Mask->Constants == nullptr)
				continue;
			const bool turned = !run.Transform.IsIdentity();
			const nvrhi::Rect scissor = Utils::ClipGlyphScissor(world ? std::nullopt : run.Scissor, width, height);
			if (scissor.maxX <= scissor.minX || scissor.maxY <= scissor.minY)
				continue;
			const ResolvedFont& font = state.ResolveFont(assets, run.Font);
			if (font.Atlas == nullptr)
				continue;
			if (run.GlyphCount > (Utils::MaxTextVertices - state.Staging.size()) / Utils::VerticesPerQuad)
			{
				++budgetSkipped;
				continue;
			}
			const size_t firstVertex = state.Staging.size();
			for (const TextPixelGlyph& glyph : inputs.Glyphs.subspan(run.FirstGlyph, run.GlyphCount))
			{
				std::array<glm::vec2, 4> corners = {
					glyph.Min,
					glm::vec2(glyph.Max.x, glyph.Min.y),
					glyph.Max,
					glm::vec2(glyph.Min.x, glyph.Max.y),
				};
				if (turned)
				{
					for (glm::vec2& corner : corners)
						corner = run.Transform.Apply(corner);
				}
				const std::array<glm::vec2, 4> texCoords = {
					glyph.AtlasMin,
					glm::vec2(glyph.AtlasMax.x, glyph.AtlasMin.y),
					glyph.AtlasMax,
					glm::vec2(glyph.AtlasMin.x, glyph.AtlasMax.y),
				};
				for (const size_t corner : Utils::QuadCornerOrder)
				{
					if (world)
					{
						const glm::vec3 position(*run.World * glm::vec4(corners[corner], 0.0f, 1.0f));
						state.Staging.push_back(
							{ .Position = position, .Corner = glm::vec2(0.0f), .TexCoord = texCoords[corner], .Color = run.Color, .Mode = TextVertexWorld });
						continue;
					}
					const glm::vec2 ndc = corners[corner] * pixelToNdc + glm::vec2(-1.0f, 1.0f);
					state.Staging.push_back(
						{ .Position = glm::vec3(ndc, 0.0f), .Corner = glm::vec2(0.0f), .TexCoord = texCoords[corner], .Color = run.Color, .Mode = TextVertexScreen });
				}
			}
			// A glyph placed beyond float's range (finite pixels can overflow on the way to device coordinates) never reaches
			// the GPU: its run is left out.
			if (!Utils::HasFinitePlacement(std::span<const TextVertex>(state.Staging).subspan(firstVertex)))
			{
				state.Staging.resize(firstVertex);
				continue;
			}
			// The colour is per vertex, so consecutive runs of one atlas, one pipeline and one scissor draw together.
			const size_t pipeline = run.Mask != nullptr ? (world ? Utils::TextTestedMaskedPipeline : Utils::TextOnTopMaskedPipeline)
				: world                                 ? Utils::TextTestedPipeline
														: Utils::TextOnTopPipeline;
			state.AddBatch(font.Atlas, font.Font->Spread, pipeline, firstVertex, scissor, run.Mask);
			++drawn;
		}

		if (budgetSkipped > 0 && !state.HasWarnedBudget)
		{
			state.HasWarnedBudget = true;
			ENGINE_CORE_WARN("The text renderer left out {} glyph run(s) whose glyphs exceed the budget of {} vertices per record; further runs and texts "
							 "beyond the budget are left out without a warning",
				budgetSkipped, Utils::MaxTextVertices);
		}
		if (state.Staging.empty())
			return drawn;
		ENGINE_TRY(state.Submit(commandList, bindings, *inputs.Framebuffer, *inputs.ViewConstants, "GlyphRuns", "while recording the glyph runs", counters));
		return drawn;
	}

	Result<uint32_t> TextRenderer::RecordCounted(nvrhi::ICommandList& commandList, PassBindingCache& bindings, const TextRenderInputs& inputs, RenderPassCounters& counters)
	{
		ENGINE_CORE_ASSERT(inputs.Assets != nullptr && inputs.Framebuffer != nullptr && inputs.ViewConstants != nullptr,
			"TextRenderer::Record needs an asset manager, a framebuffer and ViewConstants");
		State& state = *m_State;
		state.Staging.clear();
		state.Batches.clear();
		state.Fonts.clear();

		const nvrhi::FramebufferInfoEx& target = inputs.Framebuffer->getFramebufferInfo();
		const uint32_t width = std::max(target.width, 1U);
		const uint32_t height = std::max(target.height, 1U);
		const glm::vec2 viewport(static_cast<float>(width), static_cast<float>(height));
		// Pixels per em per unit of Size (§8.10: sizes are given at the 1080p reference height), and pixels to normalized
		// device coordinates (+y up).
		const float pixelScale = viewport.y / TextReferenceHeight;
		const glm::vec2 pixelToNdc = glm::vec2(2.0f, -2.0f) / viewport;
		AssetManager& assets = *inputs.Assets;
		uint32_t drawn = 0;
		uint32_t budgetSkipped = 0; // items left out because their quads exceed the vertex budget

		// Lays out `text`, appends its quads through `place` and batches them; returns whether any quad was added. An item
		// whose quads do not fit in what remains of MaxTextVertices is left out whole and counted in `budgetSkipped` (a later,
		// smaller one may still fit); one with a vertex placed beyond float's range is left out.
		const auto addText = [&state, &assets, &budgetSkipped](AssetHandle fontHandle, std::string_view text, RenderTextAlignment alignment,
								 const glm::vec4& color, uint32_t mode, size_t pipeline, const auto& place) -> bool
		{
			const ResolvedFont& font = state.ResolveFont(assets, fontHandle);
			if (font.Atlas == nullptr)
				return false;
			const TextLayoutResult layout = LayoutText(*font.Font, text, alignment);
			if (layout.Quads.empty())
				return false;
			if (layout.Quads.size() > (Utils::MaxTextVertices - state.Staging.size()) / Utils::VerticesPerQuad)
			{
				++budgetSkipped;
				return false;
			}
			const size_t firstVertex = state.Staging.size();
			// The block's size is the second argument of `place`.
			Utils::AppendQuads(state.Staging, layout, color, mode, [&place, &layout](const glm::vec2& corner)
			{
				return place(corner, layout.Size);
			});
			if (!Utils::HasFinitePlacement(std::span<const TextVertex>(state.Staging).subspan(firstVertex)))
			{
				state.Staging.resize(firstVertex);
				return false;
			}
			state.AddBatch(font.Atlas, font.Font->Spread, pipeline, firstVertex);
			return true;
		};

		// 1. World texts, depth-tested: an em of Size / WorldTextPixelsPerMetre metres in the entity's local XY plane, the
		// block's Pivot at its origin.
		if (inputs.HasCamera)
		{
			for (const TextItem& item : inputs.Texts)
			{
				if (item.Space != RenderTextSpace::World || !Utils::IsDrawable(item))
					continue;
				const float metresPerEm = item.Size / WorldTextPixelsPerMetre;
				const glm::vec2 pivot = item.Pivot;
				const auto local = [metresPerEm, pivot](const glm::vec2& corner, const glm::vec2& block)
				{
					return glm::vec2(corner.x - pivot.x * block.x, pivot.y * block.y - corner.y) * metresPerEm;
				};
				bool added = false;
				if (item.Billboard)
				{
					// The entity's position and scale; the camera's orientation (the vertex shader adds the offset in view space).
					const glm::vec3 origin(item.World[3]);
					const glm::vec2 scale(glm::length(glm::vec3(item.World[0])), glm::length(glm::vec3(item.World[1])));
					added = addText(item.Font, item.Text, item.Alignment, item.Color, TextVertexBillboard, Utils::TextTestedPipeline,
						[&local, origin, scale](const glm::vec2& corner, const glm::vec2& block)
					{
						return PlacedCorner{ .Position = origin, .Corner = local(corner, block) * scale };
					});
				}
				else
				{
					const glm::mat4& world = item.World;
					added = addText(item.Font, item.Text, item.Alignment, item.Color, TextVertexWorld, Utils::TextTestedPipeline,
						[&local, &world](const glm::vec2& corner, const glm::vec2& block)
					{
						return PlacedCorner{ .Position = glm::vec3(world * glm::vec4(local(corner, block), 0.0f, 1.0f)), .Corner = glm::vec2(0.0f) };
					});
				}
				drawn += added ? 1U : 0U;
			}
		}

		// 2. Screen texts, on top: Size and Offset scaled by the viewport height / TextReferenceHeight, placed by
		// PlaceScreenText.
		for (const TextItem& item : inputs.Texts)
		{
			if (item.Space != RenderTextSpace::Screen || !Utils::IsDrawable(item))
				continue;
			const float pixelsPerEm = item.Size * pixelScale;
			const bool added = addText(item.Font, item.Text, item.Alignment, item.Color, TextVertexScreen, Utils::TextOnTopPipeline,
				[&item, pixelsPerEm, width, height, pixelToNdc](const glm::vec2& corner, const glm::vec2& block)
			{
				const glm::vec2 topLeft = PlaceScreenText(item, block * pixelsPerEm, width, height);
				const glm::vec2 ndc = (topLeft + corner * pixelsPerEm) * pixelToNdc + glm::vec2(-1.0f, 1.0f);
				return PlacedCorner{ .Position = glm::vec3(ndc, 0.0f), .Corner = glm::vec2(0.0f) };
			});
			drawn += added ? 1U : 0U;
		}

		// 3. The debug list's labels, in the Default font: centred on the projected Position, Size pixels per em at the 1080p
		// reference, depth-tested or on top by their mode.
		if (inputs.HasCamera && inputs.DebugDraw != nullptr)
		{
			for (const DebugDrawCommand& command : inputs.DebugDraw->GetCommands())
			{
				const DebugText* label = std::get_if<DebugText>(&command.Shape);
				if (label == nullptr || label->Text.empty() || !Utils::IsValidSize(label->Size) || !Utils::IsFinite(label->Position)
					|| !Utils::IsFinite(command.Color))
				{
					continue;
				}
				// On or behind the camera plane: never visible (the vertex shader applies the same test without CameraView).
				if (inputs.CameraView.has_value() && ((*inputs.CameraView) * glm::vec4(label->Position, 1.0f)).z >= 0.0f)
					continue;
				const float pixelsPerEm = label->Size * pixelScale;
				const glm::vec3 position = label->Position;
				const size_t pipeline = command.Depth == DebugDepthMode::OnTop ? Utils::TextOnTopPipeline : Utils::TextTestedPipeline;
				const bool added = addText(AssetHandle(), label->Text, RenderTextAlignment::Center, command.Color, TextVertexLabel, pipeline,
					[position, pixelsPerEm, pixelToNdc](const glm::vec2& corner, const glm::vec2& block)
				{
					return PlacedCorner{ .Position = position, .Corner = (corner - block * 0.5f) * pixelsPerEm * pixelToNdc };
				});
				drawn += added ? 1U : 0U;
			}
		}

		if (budgetSkipped > 0 && !state.HasWarnedBudget)
		{
			state.HasWarnedBudget = true;
			ENGINE_CORE_WARN("The text renderer left out {} text(s) whose glyphs exceed the budget of {} vertices per view; further texts "
							 "beyond the budget are left out without a warning",
				budgetSkipped, Utils::MaxTextVertices);
		}
		if (state.Staging.empty())
			return drawn;
		ENGINE_TRY(state.Submit(commandList, bindings, *inputs.Framebuffer, *inputs.ViewConstants, "Text", "while recording the text", counters));
		return drawn;
	}

	void TextRenderer::CollectStale(const AssetManager& assets, bool releaseUnused)
	{
		std::erase_if(m_State->Atlases, [&assets, releaseUnused](const auto& item)
		{
			return assets.GetVersion(item.first.Handle) != item.first.Version || (releaseUnused && !item.second.IsUsed);
		});
		for (auto& [key, entry] : m_State->Atlases)
			entry.IsUsed = false;
	}

	size_t TextRenderer::GetFontAtlasCount() const
	{
		return static_cast<size_t>(std::ranges::count_if(m_State->Atlases, [](const auto& item)
		{
			return item.second.Texture != nullptr;
		}));
	}

}
