#pragma once

#include "Support/GoldenScene.h"

#include <glm/glm.hpp>

#include <functional>
#include <string_view>

// The far twins of the golden scenes (M68, Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3M): a golden
// scene rendered with its roots moved to the map's corner and its anchor kept at home's, which must draw its same-run
// reference (the home scene with its roots rounded as at the corner) byte for byte.

namespace Engine {

	namespace Test {

		// The corner the far twins of W68.3 are rendered at: (24,576, 0, 24,576), the multiple of RenderOriginGrid nearest
		// Updraft's map corner, 34.75 km from the world origin.
		inline constexpr glm::dvec3 CornerTwinOffset{ 24576.0, 0.0, 24576.0 };

		// Where a golden test's PrepareScene finds and places things in the scene it is handed: the home scene (an offset of
		// 0), a far twin's (its roots moved by Offset) or the twin's reference (its roots at float(t + Offset) - Offset).
		// A test that places runtime data at world positions (a DecalSet's decals, a trail's poses) computes them in the
		// reference's frame, from the roots' translations ToReference gives, and places each result with Place, so the twin
		// and its reference place the same render-space values. At an offset of 0 both are the identity.
		struct FarTwinFrame
		{
			glm::dvec3 Offset{ 0.0 };
			bool Reference = false;

			// A root's world matrix in the reference's frame: the twin's translation less Offset (exact for a root's, a float
			// near a multiple of the float step there); the reference's and home's unchanged.
			[[nodiscard]] glm::mat4 ToReference(const glm::mat4& world) const;
			// The world position of the reference-frame position `position` in this frame: the twin's float nearest
			// `position` + Offset, the reference's that less Offset (exact), home's `position` itself.
			[[nodiscard]] glm::vec3 Place(const glm::vec3& position) const;
		};

		// Renders the far twin of the golden scene `name` at CornerTwinOffset and its same-run reference with `options` (the
		// home render's, its InspectSnapshot replaced: its checks are the home render's) and checks that the twin rendered at
		// the corner (its snapshot's Origin the reference's plus CornerTwinOffset, its AnchorOrigin the reference's Origin, so
		// a twin left at home fails even where its scene has no world-anchored pattern) and that the two images are
		// byte-identical, naming the bytes that differ otherwise.
		void CheckCornerTwin(HeadlessGpuFixture& gpu, std::string_view name, const GoldenSceneOptions& options = {});

		// The same for a golden whose options depend on the frame (a PrepareScene that places runtime data): the twin
		// renders makeOptions' options for its frame, the reference those for the reference's.
		void CheckCornerTwinInFrames(HeadlessGpuFixture& gpu, std::string_view name, const std::function<GoldenSceneOptions(const FarTwinFrame&)>& makeOptions);

	}

}
