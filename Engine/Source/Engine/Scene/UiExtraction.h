#pragma once

#include "Engine/Core/Base.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Engine/Scene/UiInteraction.h"
#include "Engine/Scene/UiLayout.h"

#include <map>

// The UI's render extraction (M22, C22.1, R-UI-RENDER and R-UI-AUTO; Docs/Decisions/0033-m22-contract.md decisions 7 and
// 9): from a laid-out scene to the snapshot's UI draw list (RenderSnapshot::Ui, Renderer/UiDrawList.h). ExtractRenderSnapshot
// (Scene/RenderExtraction.h) lays the scene out at the snapshot's scene resolution (ComputeUiLayout of the scene resolution
// of the snapshot's Output settings, the view's size by default) and appends the draw items with AppendUiDrawItems; the
// capture annotations append theirs with AppendUiRenderAnnotations from AppendRenderAnnotations (Scene/RenderAnnotations.h).
// Pure functions of the scene's components (no asset access: sheets and fonts are named by handle, the Ui pass resolves
// them), in the table's order, so a deterministic scene gives an identical draw list in every configuration. Main thread.

namespace Engine {

	class Scene;
	struct TextureData;

	// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3D): a play session's loaded presentation images by element id, the
	// photos its album resolved for UiSystem's presentation images (Session/PhotoAlbum.h), which AppendUiDrawItems draws in
	// place of their raw images' sources. Presentation only: never serialized, hashed or recorded.
	using UiPresentationImages = std::map<UUID, Ref<const TextureData>>;

	// Appends to `list.Items` the draw items of `table`'s visible elements (UiLayoutNode::Visible), in the table's order (its
	// canvases in draw order, each canvas's elements in canonical order): for each element its UiImage, then its UiText when
	// its Text is not empty, each with the element's rectangle, clip and entity, the canvas's scale applied to the lengths
	// (UiText::Size to FontSize, UiImage::BorderScale to scene pixels per border texel) and the enums mapped to the draw
	// list's (TextAlignment Left, Center and Right to Start, Center and End; UiTextVerticalAlignment Top, Middle and Bottom
	// likewise). `table` is a layout of `scene` (ComputeUiLayout); an element the scene no longer holds is skipped. Pure.
	// C22.2's theme (Docs/Decisions/0033-m22-contract.md decision 25; stream C):
	//   - the image of a widget's element (UiButton, UiToggle, UiSlider, UiScrollView, UiTextInput) has its Color
	//     multiplied, component by component, by its canvas's UiTheme tint of the widget's state: Disabled when not
	//     Interactable, else, from `interaction` (the session's state; null outside a play session, every widget then
	//     Normal), Pressed when it is the state's Pressed, Focused when Focused, Hovered when Hovered, else Normal;
	//   - a text whose Font is null takes its canvas's Font (the canvas the element belongs to; still null when the canvas
	//     names none, which the Ui pass draws with the default font).
	// C22.3 (Docs/Decisions/0033-m22-contract.md decisions 48 and 51):
	//   - the text input (stream T): the UiText of a UiTextInput's TextElement draws the input's Text in place of its own,
	//     and while the input is the state's Focused its item carries the caret (HasCaret, CaretByte:
	//     GetUiTextInputCaretByte), an empty Text included (an item that draws only the caret); an empty Text of an
	//     unfocused input draws no item (its Placeholder shows instead);
	//   - World canvases (stream W): a World canvas's items are in its canvas pixels and name it in list.WorldCanvases
	//     (appended in the table's order, with its World matrix at the canvas entity's render pose at `alpha`, the
	//     extraction's interpolation alpha in [0, 1]: ComputeRenderedWorldMatrix(entity, alpha) times the canvas's
	//     placement, the pose the camera, meshes, sprites and texts of the same extraction draw at; the milestone review,
	//     which passes RenderExtractionRequest::Alpha here, since the scene's own alpha is the frame's only inside the play
	//     session's RenderExtraction phase). `worldOnly` appends only World canvases' items: the editor's scene view (the
	//     Explicit camera source) draws them, as it draws the world, while it draws no Screen canvas (decision 7).
	// M28 (Docs/Decisions/0043-m28-game-services.md decision 5): `presentation` (the play session's UiSystem presentation
	// texts; null elsewhere) gives an element's UiText a presentation text, drawn in place of its Text while it is set (an
	// empty presentation text draws nothing); a text input's TextElement keeps drawing the input's Text. Only the drawn string
	// changes: the element's rectangle and the layout never read it.
	// M58 (Docs/Decisions/0078-m58-ui-rotation-and-masks.md decision 3D): every item takes its node's Transform, and an item
	// whose node has a nearest mask (UiLayoutNode::Mask) names it (UiDrawItem::Mask), one UiDrawMask per mask element the
	// canvas's items name, appended to list.Masks in the table's order after the canvas's items: its rectangle, transform and
	// shape (UiDrawMask's rule). An element whose UiMask's ShowGraphic is false draws no UiImage or UiRawImage item.
	// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3D): `images` (the play session's loaded presentation images, by
	// element id; null elsewhere) gives an element's UiRawImage item its photo (UiDrawItem::PresentationImage), drawn in place
	// of its Texture and its camera's texture view; an element without a loaded image draws as authored. `worldOnly` also
	// serves a request without Screen UI (RenderExtractionRequest::ScreenUi false). M68
	// (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3C): a World canvas's matrix is in the render space of
	// `origin` (the snapshot's Origin), from its entity's precise rendered translation (ComputeRenderedRelativeMatrix).
	void AppendUiDrawItems(const Scene& scene, const UiLayoutTable& table, UiDrawList& list, const UiInteractionState* interaction = nullptr,
		bool worldOnly = false, float alpha = 1.0f, const UiPresentationTexts* presentation = nullptr, const UiPresentationImages* images = nullptr,
		const glm::dvec3& origin = glm::dvec3(0.0));

	// The UI's capture annotations (viewport.screenshot's annotations, §8.13): with snapshot.Annotations.Bounds, an Outline in
	// yellow (1, 1, 0, 1) around every element that has a draw item in snapshot.Ui; with a label mode other than None, a
	// Label in white of the elements it selects among them (All: every one; Selected: those in snapshot.SelectedEntities;
	// Explicit: those in Annotations.LabelEntities), the entity's name and the first six hex digits of its id, as the entity
	// labels read. Appended to snapshot.Ui.Annotations in the items' order, one annotation per element and kind. Pure.
	// C22.3 (the review of C22.3; stream W): an element of a World canvas (its item's WorldCanvas) has its rectangle in that
	// canvas's pixels, so its outline and its label take the scene-pixel rectangle that bounds its rectangle's four corners
	// carried to clip space by its canvas's World matrix and the snapshot camera's Projection times View, each corner at
	// x = (clip.x / clip.w + 1) / 2 * Camera.ViewportWidth and y = (1 - clip.y / clip.w) / 2 * Camera.ViewportHeight
	// (clip-space +Y up, RenderSnapshot.h); it has none in a snapshot without a camera, or when a corner lies outside the
	// camera's clip range, where the camera draws nothing: by its view-space depth d (-z of Camera.View times the corner),
	// d below Camera.NearClip, or above Camera.FarClip for an Orthographic camera (a perspective camera's far plane is at
	// infinity, Architecture §8.3), decision 50's range for the pointer (the milestone review: clip.w, which an orthographic
	// projection keeps at 1, could not tell); nor when a corner's clip.w is not positive. A Screen canvas's element keeps its
	// rectangle as before. M58 (decision 3D): a turned element's corners are where its item's Transform puts them, so a Screen
	// canvas's turned element takes the box of its four turned corners.
	void AppendUiRenderAnnotations(const Scene& scene, RenderSnapshot& snapshot);

}
