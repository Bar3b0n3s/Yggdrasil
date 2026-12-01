#include "EnginePCH.h"
#include "Engine/Scene/UiLayout.h"

#include "Engine/Core/DetMath.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Components/UiCanvasComponent.h"
#include "Engine/Scene/Components/UiLayoutComponent.h"
#include "Engine/Scene/Components/UiLayoutElementComponent.h"
#include "Engine/Scene/Components/UiMaskComponent.h"
#include "Engine/Scene/Components/UiRectComponent.h"
#include "Engine/Scene/Components/UiRotationComponent.h"
#include "Engine/Scene/Components/UiScrollViewComponent.h"
#include "Engine/Scene/Components/UiSliderComponent.h"
#include "Engine/Scene/Components/UiTextInputComponent.h"
#include "Engine/Scene/Components/UiToggleComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Private/UiWorldCanvas.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/TransformSystem.h"
#include "Engine/Scene/UiContainerLayout.h"
#include "Engine/Scene/UiWidgets.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <utility>
#include <vector>

// UI layout (UiLayout.h; Docs/Decisions/0033-m22-contract.md decision 4). Two passes: a scan finds the effectively enabled
// canvases in canonical order and each one's elements in canonical order (a parent before its children, siblings in order),
// then each canvas, in draw order, places its elements in that order, so a parent's rectangle and a container's placement of
// its children are known before the children are placed. Since M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3)
// the scan visits only the canvases' trees, never the rest of the scene.
//
// The arithmetic is the file comment's rule in scene pixels: the rectangle rule of UiRectComponent.h is linear in its lengths,
// so placing an element in canvas units and multiplying by the canvas's scale is placing it in its parent's rectangle in
// scene pixels with Size and Position times the scale. A parent's rectangle is therefore the one its children are placed in
// (snapped when the canvas snaps) without a round trip through canvas units; only a container's size is divided by the scale,
// since its children's placement is in canvas units (UiContainerLayout.h).
//
// M58 (Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3B): each element's turn, transform, bounds and nearest mask
// follow its rectangle's placement, from what its parent element hands it (UiInheritedTurn, the mask it hands down), so a
// chain without a UiRotation never computes a transform.

namespace Engine {

	namespace {

		constexpr uint32_t NoUiElement = std::numeric_limits<uint32_t>::max();

		// An element the scan found, in its canvas's list (canonical order).
		struct UiScannedElement
		{
			ConstEntity Entity{};
			uint32_t Parent = NoUiElement; // its parent element's index in the list; NoUiElement: the canvas
			uint32_t Depth = 1;
			// Its child elements, linked in canonical order (a container places them).
			uint32_t FirstChild = NoUiElement;
			uint32_t LastChild = NoUiElement;
			uint32_t NextSibling = NoUiElement;
		};

		// A canvas the scan found, with its elements.
		struct UiScannedCanvas
		{
			ConstEntity Entity{};
			int32_t SortOrder = 0;
			std::vector<UiScannedElement> Elements{};
		};

		// An entity of a canvas's tree that the scan has still to visit, with what its parent hands it: its parent element.
		struct UiScanStep
		{
			UUID Entity{};
			uint32_t ParentElement = NoUiElement; // NoUiElement: the canvas
			uint32_t ParentDepth = 0;             // the parent element's depth, 0 for the canvas
		};

		// What the scan found, and how many entities it iterated (the canvases and the entities of their trees it reached),
		// which the play session's UI phases count in the scene's EntitiesVisited (M43).
		struct UiScan
		{
			std::vector<UiScannedCanvas> Canvases{};
			size_t VisitedEntities = 0;
		};

		// The clip an element hands its descendants.
		struct UiInheritedClip
		{
			bool Clipped = false;
			UiClipRect Clip{};
		};

		// M58: the turn an element hands its descendants: whether a UiRotation is on it or an ancestor in its canvas, and the
		// sum of their angles reduced to [0, 360) degrees.
		struct UiInheritedTurn
		{
			bool Turned = false;
			float Degrees = 0.0f;
		};

		// What the slider and toggle rules (C22.2, Docs/Decisions/0033-m22-contract.md decision 26) and the text input's
		// (C22.3, decision 48) do to one element of a canvas: a slider's Fill or Handle takes the anchors along its slider's
		// direction in place of its own, and an off toggle's Graphic, or the Placeholder of a text input whose Text is not
		// empty, is Hidden with its subtree.
		struct UiWidgetPartRule
		{
			bool Anchored = false;
			glm::length_t Axis = 0; // 0: x (a Horizontal slider), 1: y (a Vertical one)
			float AnchorMin = 0.0f;
			float AnchorMax = 0.0f;
			bool Hides = false;
		};

	}

	namespace Utils {

		static UiClipRect IntersectUiClipRects(const UiClipRect& a, const UiClipRect& b)
		{
			return UiClipRect{ .MinX = std::max(a.MinX, b.MinX), .MinY = std::max(a.MinY, b.MinY), .MaxX = std::min(a.MaxX, b.MaxX), .MaxY = std::min(a.MaxY, b.MaxY) };
		}

		// ceil(v - 0.5), clamped to plus or minus UiClipCoordinateLimit (a NaN fails the first comparison and takes the lower
		// limit), then converted: always in int32's range.
		static int32_t ToUiClipCoordinate(float v)
		{
			float coordinate = std::ceil(v - 0.5f);
			if (!(coordinate >= -UiClipCoordinateLimit))
				coordinate = -UiClipCoordinateLimit;
			else if (coordinate > UiClipCoordinateLimit)
				coordinate = UiClipCoordinateLimit;
			return static_cast<int32_t>(coordinate);
		}

		// PixelSnap: each component to floor(v + 0.5).
		static glm::vec2 SnapToScenePixels(glm::vec2 v)
		{
			return glm::vec2(std::floor(v.x + 0.5f), std::floor(v.y + 0.5f));
		}

		// M58: `degrees` reduced to [0, 360): std::fmod is exact; a negative remainder takes 360 more, and one that rounds up to
		// 360 (a remainder just below 0) is 0, as are a zero of either sign and a NaN (which no valid Angle is).
		static float ReduceUiTurn(float degrees)
		{
			float reduced = std::fmod(degrees, 360.0f);
			if (reduced < 0.0f)
				reduced += 360.0f;
			return reduced > 0.0f && reduced < 360.0f ? reduced : 0.0f;
		}

		// pi / 180 in double, for a turn's radians.
		constexpr double UiTurnDegreesToRadians = 0.017453292519943295769236907684886;

		// M58: the rotation of a turn of `degrees` (reduced, [0, 360)) as a transform's columns, clockwise on screen with y down:
		// X = (cos, sin) and Y = (-sin, cos). A whole number of quarter turns takes exact zeros and ones (no negative zero);
		// any other turn DetMath::SinCos of its radians in double, rounded to float.
		static void SetUiTurnRotation(float degrees, UiTransform& transform)
		{
			if (degrees == 0.0f)
			{
				transform.X = glm::vec2(1.0f, 0.0f);
				transform.Y = glm::vec2(0.0f, 1.0f);
				return;
			}
			if (degrees == 90.0f)
			{
				transform.X = glm::vec2(0.0f, 1.0f);
				transform.Y = glm::vec2(-1.0f, 0.0f);
				return;
			}
			if (degrees == 180.0f)
			{
				transform.X = glm::vec2(-1.0f, 0.0f);
				transform.Y = glm::vec2(0.0f, -1.0f);
				return;
			}
			if (degrees == 270.0f)
			{
				transform.X = glm::vec2(0.0f, -1.0f);
				transform.Y = glm::vec2(1.0f, 0.0f);
				return;
			}
			const SinCosResult<double> turn = DetMath::SinCos(static_cast<double>(degrees) * UiTurnDegreesToRadians);
			const auto sine = static_cast<float>(turn.Sin);
			const auto cosine = static_cast<float>(turn.Cos);
			transform.X = glm::vec2(cosine, sine);
			transform.Y = glm::vec2(-sine, cosine);
		}

		// M58: whether a turn of `degrees` (reduced) leaves a rectangle axis-aligned: a whole number of quarter turns.
		static bool IsUiTurnAxisAligned(float degrees)
		{
			return degrees == 0.0f || degrees == 90.0f || degrees == 180.0f || degrees == 270.0f;
		}

		// M58: the transform of an element turned to `degrees` (its chain's reduced sum) about its pivot point `pivot` (in its
		// frame), under its parent's transform `parent`: the turn's rotation, with the offset that maps the pivot point where
		// the parent's transform maps it.
		static UiTransform MakeUiTurnTransform(const UiTransform& parent, float degrees, glm::vec2 pivot)
		{
			UiTransform transform;
			SetUiTurnRotation(degrees, transform);
			transform.Offset = parent.Apply(pivot) - (transform.X * pivot.x + transform.Y * pivot.y);
			return transform;
		}

		// M58: the box of `node`'s four turned corners.
		static void ComputeUiTurnedBounds(UiLayoutNode& node)
		{
			const std::array<glm::vec2, 4> corners = GetUiNodeCorners(node);
			glm::vec2& boundsMin = node.BoundsMin;
			glm::vec2& boundsMax = node.BoundsMax;
			boundsMin = corners[0];
			boundsMax = corners[0];
			for (size_t index = 1; index < corners.size(); ++index)
			{
				boundsMin = glm::min(boundsMin, corners[index]);
				boundsMax = glm::max(boundsMax, corners[index]);
			}
		}

		// The scan: every effectively enabled canvas in canonical order (the UiCanvas view, Scene::CollectCanonical), each with
		// its elements in canonical order: its tree depth first, children in sibling order, without the effectively disabled
		// entities (whose subtrees are disabled too) and down to the nested canvases, each of which starts a tree of its own
		// (and is in the view). That is the canonical order restricted to the canvas's tree, so the canvases, their element
		// lists and the lists' links are those a walk of the whole scene in canonical order makes.
		static UiScan ScanUiCanvases(const Scene& scene)
		{
			UiScan scan;
			std::vector<entt::entity> canvases;
			scene.CollectCanonical<UiCanvasComponent>(canvases);
			scan.VisitedEntities = canvases.size();
			std::vector<UiScanStep> pending;
			const auto pushChildren = [&pending](ConstEntity entity, uint32_t parentElement, uint32_t parentDepth)
			{
				const std::span<const UUID> children = entity.GetChildren();
				for (auto child = children.rbegin(); child != children.rend(); ++child)
					pending.push_back(UiScanStep{ .Entity = *child, .ParentElement = parentElement, .ParentDepth = parentDepth });
			};
			for (const entt::entity handle : canvases)
			{
				const ConstEntity canvas(handle, &scene);
				if (canvas.HasComponent<HierarchyDisabledTag>())
					continue;
				scan.Canvases.push_back(UiScannedCanvas{ .Entity = canvas, .SortOrder = canvas.GetComponent<UiCanvasComponent>().SortOrder });
				// The canvas list does not grow while its tree is walked (nested canvases are passed by), so this stays valid.
				std::vector<UiScannedElement>& elements = scan.Canvases.back().Elements;
				pushChildren(canvas, NoUiElement, 0);
				while (!pending.empty())
				{
					const UiScanStep step = pending.back();
					pending.pop_back();
					const ConstEntity entity = scene.FindEntityByID(step.Entity);
					// A nested canvas, enabled or not, starts a UI tree of its own.
					if (!entity.IsValid() || entity.HasComponent<UiCanvasComponent>())
						continue;
					++scan.VisitedEntities;
					// Effectively disabled: neither it nor its subtree, which is disabled too, is laid out.
					if (entity.HasComponent<HierarchyDisabledTag>())
						continue;
					uint32_t parentElement = step.ParentElement;
					uint32_t parentDepth = step.ParentDepth;
					if (entity.HasComponent<UiRectComponent>())
					{
						const auto index = static_cast<uint32_t>(elements.size());
						elements.push_back(UiScannedElement{ .Entity = entity, .Parent = step.ParentElement, .Depth = step.ParentDepth + 1 });
						if (step.ParentElement != NoUiElement)
						{
							UiScannedElement& parent = elements[step.ParentElement];
							if (parent.LastChild == NoUiElement)
								parent.FirstChild = index;
							else
								elements[parent.LastChild].NextSibling = index;
							parent.LastChild = index;
						}
						parentElement = index;
						parentDepth = step.ParentDepth + 1;
					}
					// Without a UiRect the entity is transparent: its descendants keep its parent element.
					pushChildren(entity, parentElement, parentDepth);
				}
			}
			return scan;
		}

		// UiRectComponent.h's rule in scene pixels: the parent's rectangle [parentMin, parentMax] is in scene pixels, and the
		// rectangle's lengths in canvas units are times `scale`.
		static void PlaceUiRect(const UiRectComponent& rect, glm::vec2 parentMin, glm::vec2 parentMax, float scale, glm::vec2& min, glm::vec2& max)
		{
			const glm::vec2 parentSize = parentMax - parentMin;
			const glm::vec2 anchorMin = parentMin + rect.AnchorMin * parentSize;
			const glm::vec2 anchorMax = parentMin + rect.AnchorMax * parentSize;
			const glm::vec2 anchorSize = anchorMax - anchorMin;
			const glm::vec2 size = glm::max(anchorSize + rect.Size * scale, glm::vec2(0.0f));
			const glm::vec2 pivot = anchorMin + rect.Pivot * anchorSize + rect.Position * scale;
			min = pivot - rect.Pivot * size;
			max = min + size;
		}

		// The slider, toggle and text-input rules of `canvas`'s elements (UiLayout.h), by element index; empty when none
		// applies, as in every canvas without a slider, an off toggle or a text input with text that names a part. A rule applies only to a part that is an element
		// below its widget in this canvas: found among the canvas's elements, with the widget on its chain of parent
		// elements (so neither the widget itself nor an element outside its subtree). When several rules reach one element
		// (a Fill that is also its slider's Handle, or a part of two nested sliders), the later in canonical order wins.
		static std::vector<UiWidgetPartRule> FindUiWidgetPartRules(const UiScannedCanvas& canvas)
		{
			std::vector<UiWidgetPartRule> rules;
			std::vector<std::pair<UUID, uint32_t>> indices; // the elements' ids, sorted, made at the first part
			const auto findPart = [&canvas, &rules, &indices](uint32_t widget, UUID part) -> UiWidgetPartRule*
			{
				if (!part.IsValid())
					return nullptr;
				if (indices.empty())
				{
					indices.reserve(canvas.Elements.size());
					for (uint32_t index = 0; index < canvas.Elements.size(); ++index)
						indices.emplace_back(canvas.Elements[index].Entity.GetUUID(), index);
					std::ranges::sort(indices);
					rules.resize(canvas.Elements.size());
				}
				const auto found = std::ranges::lower_bound(indices, part, {}, &std::pair<UUID, uint32_t>::first);
				if (found == indices.end() || found->first != part)
					return nullptr;
				for (uint32_t parent = canvas.Elements[found->second].Parent; parent != NoUiElement; parent = canvas.Elements[parent].Parent)
				{
					if (parent == widget)
						return &rules[found->second];
				}
				return nullptr;
			};
			for (uint32_t index = 0; index < canvas.Elements.size(); ++index)
			{
				const ConstEntity entity = canvas.Elements[index].Entity;
				if (const UiSliderComponent* slider = entity.TryGetComponent<UiSliderComponent>())
				{
					// Horizontal: Min at the left edge, the axis's low edge, so the anchors count up from 0; Vertical: Min at the
					// bottom edge and M38's HorizontalReverse (decision 12): Min at the right edge, each its axis's high edge, so
					// the anchors count down from 1.
					const float t = GetUiSliderPosition(*slider);
					const bool minAtLowEdge = slider->Direction == UiLayoutDirection::Horizontal;
					const glm::length_t axis = slider->Direction == UiLayoutDirection::Vertical ? 1 : 0;
					if (UiWidgetPartRule* fill = findPart(index, slider->Fill))
						*fill = UiWidgetPartRule{ .Anchored = true,
							.Axis = axis,
							.AnchorMin = minAtLowEdge ? 0.0f : 1.0f - t,
							.AnchorMax = minAtLowEdge ? t : 1.0f,
							.Hides = fill->Hides };
					if (UiWidgetPartRule* handle = findPart(index, slider->Handle))
						*handle = UiWidgetPartRule{ .Anchored = true,
							.Axis = axis,
							.AnchorMin = minAtLowEdge ? t : 1.0f - t,
							.AnchorMax = minAtLowEdge ? t : 1.0f - t,
							.Hides = handle->Hides };
				}
				else if (const UiToggleComponent* toggle = entity.TryGetComponent<UiToggleComponent>(); toggle != nullptr && !toggle->IsOn)
				{
					if (UiWidgetPartRule* graphic = findPart(index, toggle->Graphic))
						graphic->Hides = true;
				}
				else if (const UiTextInputComponent* textInput = entity.TryGetComponent<UiTextInputComponent>();
					textInput != nullptr && !textInput->Text.empty())
				{
					if (UiWidgetPartRule* placeholder = findPart(index, textInput->Placeholder))
						placeholder->Hides = true;
				}
			}
			return rules;
		}

		// The scroll view rule (C22.2, decision 26): how far, in scene pixels, the element at `index` of `canvas` moves as the
		// Content of the scroll views above it in the canvas, each by its ScrollPosition clamped to the overflow of the
		// element's laid-out size `size` over the scroll view's (canvas units). Zero for an element that no scroll view above
		// it names; a Content that is not below its scroll view is never reached from it.
		static glm::vec2 GetUiScrollOffset(const UiScannedCanvas& canvas, uint32_t index, const UiLayoutTable& table, uint32_t firstNode, glm::vec2 size,
			float scale)
		{
			const UUID entity = canvas.Elements[index].Entity.GetUUID();
			glm::vec2 offset(0.0f);
			for (uint32_t ancestor = canvas.Elements[index].Parent; ancestor != NoUiElement; ancestor = canvas.Elements[ancestor].Parent)
			{
				const UiScrollViewComponent* scrollView = canvas.Elements[ancestor].Entity.TryGetComponent<UiScrollViewComponent>();
				if (scrollView == nullptr || scrollView->Content != entity)
					continue;
				const UiLayoutNode& view = table.Nodes[firstNode + ancestor];
				offset += ClampUiScrollPosition(*scrollView, (view.Max - view.Min) / scale, size, scrollView->ScrollPosition) * scale;
			}
			return offset;
		}

		// The canvas layout of `canvas` laid out over `tableSize` scene pixels (C22.3, decision 49): a Screen canvas covers the
		// scene image; a World canvas covers its own WorldWidth x WorldHeight canvas pixels, whatever the scene resolution, and
		// carries the matrix that places them in the world at its entity's simulated pose (the TransformSystem's world matrix).
		static UiCanvasLayout MakeUiCanvasLayout(const UiScannedCanvas& canvas, const UiCanvasComponent& component, glm::uvec2 tableSize)
		{
			UiCanvasLayout layout{ .Canvas = canvas.Entity.GetUUID(), .SortOrder = canvas.SortOrder, .RenderMode = component.RenderMode };
			glm::uvec2 size = tableSize;
			if (component.RenderMode == UiCanvasRenderMode::World)
			{
				size = GetUiWorldCanvasSize(component.WorldWidth, component.WorldHeight);
				layout.SceneSize = size;
				// The world matrix the last TransformSystem::Update gave the entity, or the chain walk before the first one.
				const WorldTransformComponent* world = canvas.Entity.TryGetComponent<WorldTransformComponent>();
				const glm::mat4 entityWorld = world != nullptr ? world->Matrix : TransformSystem::ComputeWorldMatrix(canvas.Entity);
				layout.World = entityWorld * MakeUiWorldCanvasLocalMatrix(size, component.PixelsPerUnit);
			}
			const glm::vec2 pixels(static_cast<float>(size.x), static_cast<float>(size.y));
			layout.Scale = component.ScaleMode == UiScaleMode::MatchHeight ? pixels.y / component.ReferenceHeight : component.ScaleFactor;
			layout.Size = pixels / layout.Scale;
			return layout;
		}

		// Lays out the elements of `canvas` into `table`, in their order (a parent before its children). A World canvas's
		// elements are placed in its own canvas pixels, over its size instead of the scene image's (C22.3, decision 49).
		static void LayoutUiCanvas(const UiScannedCanvas& canvas, glm::uvec2 tableSize, UiLayoutTable& table)
		{
			const UiCanvasComponent& component = canvas.Entity.GetComponent<UiCanvasComponent>();
			UiCanvasLayout canvasLayout = MakeUiCanvasLayout(canvas, component, tableSize);
			const glm::uvec2 sceneSize = component.RenderMode == UiCanvasRenderMode::World ? canvasLayout.SceneSize : tableSize;
			const glm::vec2 scenePixels(static_cast<float>(sceneSize.x), static_cast<float>(sceneSize.y));
			const float scale = canvasLayout.Scale;
			const auto firstNode = static_cast<uint32_t>(table.Nodes.size());
			const auto count = static_cast<uint32_t>(canvas.Elements.size());
			canvasLayout.FirstNode = firstNode;
			canvasLayout.NodeCount = count;
			table.Canvases.push_back(canvasLayout);

			// The scene image's pixels, which bound every element's visibility.
			const UiClipRect sceneImage{ .MinX = 0,
				.MinY = 0,
				.MaxX = static_cast<int32_t>(std::min(sceneSize.x, static_cast<uint32_t>(UiClipCoordinateLimit))),
				.MaxY = static_cast<int32_t>(std::min(sceneSize.y, static_cast<uint32_t>(UiClipCoordinateLimit))) };
			// A container's placement of each child that takes part in it, set when the container is laid out (before its
			// children), and the clip each element hands its descendants.
			std::vector<std::optional<UiContainerPlacement>> placements(count);
			std::vector<UiInheritedClip> childClips(count);
			// M58: the turn and the nearest mask each element hands its descendants.
			std::vector<UiInheritedTurn> childTurns(count);
			std::vector<UUID> childMasks(count);
			std::vector<UiContainerChild> participants;
			std::vector<uint32_t> participantIndices;
			// The slider, toggle and text-input rules (decisions 26 and 48), by element index; empty when no widget names a part
			// here.
			const std::vector<UiWidgetPartRule> partRules = FindUiWidgetPartRules(canvas);

			for (uint32_t index = 0; index < count; ++index)
			{
				const UiScannedElement& element = canvas.Elements[index];
				const UiRectComponent& rect = element.Entity.GetComponent<UiRectComponent>();
				UiLayoutNode node{ .Entity = element.Entity.GetUUID(),
					.Canvas = canvas.Entity.GetUUID(),
					.Parent = element.Parent == NoUiElement ? canvas.Entity.GetUUID() : canvas.Elements[element.Parent].Entity.GetUUID(),
					.Depth = element.Depth };

				glm::vec2 parentMin(0.0f);
				glm::vec2 parentMax = scenePixels;
				UiInheritedClip clip{};
				UiInheritedTurn turn{};
				if (element.Parent != NoUiElement)
				{
					const UiLayoutNode& parentNode = table.Nodes[firstNode + element.Parent];
					parentMin = parentNode.Min;
					parentMax = parentNode.Max;
					clip = childClips[element.Parent];
					turn = childTurns[element.Parent];
					node.Mask = childMasks[element.Parent];
				}
				if (const std::optional<UiContainerPlacement>& placement = placements[index]; placement.has_value())
				{
					node.Min = parentMin + placement->Position * scale;
					node.Max = node.Min + placement->Size * scale;
				}
				else if (!partRules.empty() && partRules[index].Anchored)
				{
					// A slider's Fill or Handle: its anchors along the slider's direction follow the value, the rest are its own.
					const UiWidgetPartRule& rule = partRules[index];
					UiRectComponent anchored = rect;
					anchored.AnchorMin[rule.Axis] = rule.AnchorMin;
					anchored.AnchorMax[rule.Axis] = rule.AnchorMax;
					PlaceUiRect(anchored, parentMin, parentMax, scale, node.Min, node.Max);
				}
				else
					PlaceUiRect(rect, parentMin, parentMax, scale, node.Min, node.Max);
				if (component.PixelSnap)
				{
					node.Min = SnapToScenePixels(node.Min);
					node.Max = SnapToScenePixels(node.Max);
				}
				// A scroll view's Content moves by its scroll offset, before its children are placed in it (so its subtree moves
				// with it), and snaps again.
				if (const glm::vec2 offset = GetUiScrollOffset(canvas, index, table, firstNode, (node.Max - node.Min) / scale, scale);
					offset != glm::vec2(0.0f))
				{
					node.Min -= offset;
					node.Max -= offset;
					if (component.PixelSnap)
					{
						node.Min = SnapToScenePixels(node.Min);
						node.Max = SnapToScenePixels(node.Max);
					}
				}

				// M58: the turn (the parent's transform as is without a UiRotation here, a new one about the pivot point with one)
				// and the bounds; a chain without a UiRotation keeps the identity, and its bounds are its rectangle.
				if (const UiRotationComponent* rotation = element.Entity.TryGetComponent<UiRotationComponent>())
				{
					turn = UiInheritedTurn{ .Turned = true, .Degrees = ReduceUiTurn(turn.Degrees + ReduceUiTurn(rotation->Angle)) };
					const UiTransform parentTransform = element.Parent != NoUiElement ? table.Nodes[firstNode + element.Parent].Transform : UiTransform{};
					node.Transform = MakeUiTurnTransform(parentTransform, turn.Degrees, node.Min + rect.Pivot * (node.Max - node.Min));
				}
				else if (turn.Turned)
					node.Transform = table.Nodes[firstNode + element.Parent].Transform;
				if (turn.Turned)
					ComputeUiTurnedBounds(node);
				else
				{
					node.BoundsMin = node.Min;
					node.BoundsMax = node.Max;
				}
				childTurns[index] = turn;

				node.Clipped = clip.Clipped;
				node.Clip = clip.Clip;
				const UiClipRect covered = ComputeUiClipRect(node.BoundsMin, node.BoundsMax);
				UiClipRect visible = IntersectUiClipRects(covered, sceneImage);
				if (clip.Clipped)
					visible = IntersectUiClipRects(visible, clip.Clip);
				// An off toggle's Graphic, a text input's Placeholder while it has text, and their subtrees are laid out but Hidden,
				// so never Visible.
				node.Hidden = !partRules.empty()
					&& (partRules[index].Hides || (element.Parent != NoUiElement && table.Nodes[firstNode + element.Parent].Hidden));
				node.Visible = !visible.IsEmpty() && !node.Hidden;

				// The element's own flag clips its descendants only; a scroll view, a text input and (M58) a UiMask clip their
				// descendants whatever the flag says, each by its bounds' pixels.
				const UiMaskComponent* mask = element.Entity.TryGetComponent<UiMaskComponent>();
				const bool clips = rect.ClipChildren || mask != nullptr || element.Entity.HasComponent<UiScrollViewComponent>()
					|| element.Entity.HasComponent<UiTextInputComponent>();
				if (clips)
					childClips[index] = UiInheritedClip{ .Clipped = true, .Clip = clip.Clipped ? IntersectUiClipRects(clip.Clip, covered) : covered };
				else
					childClips[index] = clip;
				// M58: an element whose clip a box cannot express (an Ellipse or Image mask, or a clip turned obliquely) is its
				// descendants' nearest mask; any other hands on its own.
				const bool shapes = (mask != nullptr && mask->Shape != UiMaskShape::Rectangle) || (clips && turn.Turned && !IsUiTurnAxisAligned(turn.Degrees));
				childMasks[index] = shapes ? node.Entity : node.Mask;

				// A container places the child elements that take part in it (UiContainerLayout.h), in canvas units from its
				// rectangle's top-left corner.
				if (const UiLayoutComponent* layout = element.Entity.TryGetComponent<UiLayoutComponent>())
				{
					participants.clear();
					participantIndices.clear();
					for (uint32_t child = element.FirstChild; child != NoUiElement; child = canvas.Elements[child].NextSibling)
					{
						const ConstEntity childEntity = canvas.Elements[child].Entity;
						const UiLayoutElementComponent* participation = childEntity.TryGetComponent<UiLayoutElementComponent>();
						if (participation != nullptr && participation->IgnoreLayout)
							continue;
						UiContainerChild entry{ .Size = glm::max(childEntity.GetComponent<UiRectComponent>().Size, glm::vec2(0.0f)) };
						if (participation != nullptr)
						{
							entry.MinSize = participation->MinSize;
							entry.Grow = participation->Grow;
							entry.Shrink = participation->Shrink;
						}
						participants.push_back(entry);
						participantIndices.push_back(child);
					}
					if (!participants.empty())
					{
						const std::vector<UiContainerPlacement> placed = LayoutUiContainer(*layout, (node.Max - node.Min) / scale, participants);
						ENGINE_CORE_ASSERT(placed.size() == participants.size(), "LayoutUiContainer placed {} of {} children", placed.size(),
							participants.size());
						const size_t placedCount = std::min(placed.size(), participants.size());
						for (size_t i = 0; i < placedCount; ++i)
							placements[participantIndices[i]] = placed[i];
					}
				}

				table.Nodes.push_back(node);
			}
		}

	}

	UiLayoutPass ComputeUiLayoutPass(const Scene& scene, glm::uvec2 sceneSize)
	{
		ENGINE_CORE_ASSERT(sceneSize.x >= 1 && sceneSize.y >= 1, "ComputeUiLayout needs a scene resolution of at least 1 x 1, got {} x {}", sceneSize.x,
			sceneSize.y);
		UiLayoutPass pass{ .Table = UiLayoutTable{ .SceneSize = sceneSize } };
		// A scene without a canvas (every scene without UI) is not scanned.
		const auto* canvasStorage = scene.GetRegistry().storage<UiCanvasComponent>();
		if (canvasStorage == nullptr || canvasStorage->empty())
			return pass;

		const UiScan scan = Utils::ScanUiCanvases(scene);
		pass.VisitedEntities = scan.VisitedEntities;
		const std::vector<UiScannedCanvas>& canvases = scan.Canvases;
		// Draw order: ascending SortOrder, ties in canonical order (the scan's).
		std::vector<uint32_t> order(canvases.size());
		for (uint32_t index = 0; index < order.size(); ++index)
			order[index] = index;
		std::ranges::stable_sort(order, [&canvases](uint32_t a, uint32_t b)
		{
			return canvases[a].SortOrder < canvases[b].SortOrder;
		});
		pass.Table.Canvases.reserve(canvases.size());
		for (const uint32_t index : order)
			Utils::LayoutUiCanvas(canvases[index], sceneSize, pass.Table);
		return pass;
	}

	UiLayoutTable ComputeUiLayout(const Scene& scene, glm::uvec2 sceneSize)
	{
		return ComputeUiLayoutPass(scene, sceneSize).Table;
	}

	UiClipRect ComputeUiClipRect(glm::vec2 min, glm::vec2 max)
	{
		return UiClipRect{ .MinX = Utils::ToUiClipCoordinate(min.x),
			.MinY = Utils::ToUiClipCoordinate(min.y),
			.MaxX = Utils::ToUiClipCoordinate(max.x),
			.MaxY = Utils::ToUiClipCoordinate(max.y) };
	}

	const UiLayoutNode* FindUiLayoutNode(const UiLayoutTable& table, UUID entity)
	{
		const auto found = std::ranges::find(table.Nodes, entity, &UiLayoutNode::Entity);
		return found == table.Nodes.end() ? nullptr : &*found;
	}

	std::array<glm::vec2, 4> GetUiNodeCorners(const UiLayoutNode& node)
	{
		std::array<glm::vec2, 4> corners = { node.Min, glm::vec2(node.Max.x, node.Min.y), node.Max, glm::vec2(node.Min.x, node.Max.y) };
		if (!node.Transform.IsIdentity())
		{
			for (glm::vec2& corner : corners)
				corner = node.Transform.Apply(corner);
		}
		return corners;
	}

	glm::dvec2 TurnUiVectorToFrame(const UiTransform& transform, glm::dvec2 vector)
	{
		return glm::dvec2(static_cast<double>(transform.X.x) * vector.x + static_cast<double>(transform.X.y) * vector.y,
			static_cast<double>(transform.Y.x) * vector.x + static_cast<double>(transform.Y.y) * vector.y);
	}

	glm::dvec2 MapUiPointToFrame(const UiTransform& transform, glm::vec2 point)
	{
		return TurnUiVectorToFrame(transform, glm::dvec2(static_cast<double>(point.x) - static_cast<double>(transform.Offset.x), static_cast<double>(point.y) - static_cast<double>(transform.Offset.y)));
	}

	const UiCanvasLayout* FindUiCanvasLayout(const UiLayoutTable& table, UUID canvas)
	{
		const auto found = std::ranges::find(table.Canvases, canvas, &UiCanvasLayout::Canvas);
		return found == table.Canvases.end() ? nullptr : &*found;
	}

}
