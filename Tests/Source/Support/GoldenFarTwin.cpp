#include "TestsPCH.h"
#include "Support/GoldenFarTwin.h"

#include "Engine/Graphics/Image.h"
#include "Engine/Renderer/RenderSnapshot.h"
#include "Support/HeadlessGpuFixture.h"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <format>
#include <string>
#include <vector>

namespace Engine {

	namespace Test {

		namespace {

			// Checks that `twin` and `reference` are byte-identical, naming how many bytes differ and by how much otherwise.
			void CheckTwinBytes(std::string_view name, const Image& twin, const Image& reference)
			{
				REQUIRE(twin.Pixels.size() == reference.Pixels.size());
				size_t differing = 0;
				int largest = 0;
				for (size_t index = 0; index < twin.Pixels.size(); ++index)
				{
					const int difference = std::abs(std::to_integer<int>(twin.Pixels[index]) - std::to_integer<int>(reference.Pixels[index]));
					differing += difference != 0 ? 1U : 0U;
					largest = std::max(largest, difference);
				}
				const std::string described = differing == 0 ? std::string("equal") : std::format("{} bytes differ, by at most {}", differing, largest);
				INFO("the far twin of '" << name << "' at the map's corner against its same-run reference");
				CHECK_MESSAGE(differing == 0, described);
			}

			// The origins of a render's snapshot (a golden render extracts one).
			struct RenderedOrigins
			{
				glm::dvec3 Origin{ 0.0 };
				glm::dvec3 AnchorOrigin{ 0.0 };
			};

			// Renders the golden scene `name` with `options`, its InspectSnapshot replaced by one that records the snapshot's
			// origins in `origins`.
			[[nodiscard]] Image RenderRecordingOrigins(HeadlessGpuFixture& gpu, std::string_view name, GoldenSceneOptions options, std::vector<RenderedOrigins>& origins)
			{
				options.InspectSnapshot = [&origins](const RenderSnapshot& snapshot)
				{
					origins.push_back({ .Origin = snapshot.Origin, .AnchorOrigin = snapshot.AnchorOrigin });
				};
				const Result<Image> image = RenderGoldenScene(gpu, name, options);
				REQUIRE_MESSAGE(image.has_value(), image.error().ToString());
				return *image;
			}

			// Checks that the twin rendered at the corner (the W68.3 review's finding 7): its snapshot's Origin is the
			// reference's plus CornerTwinOffset and its AnchorOrigin the reference's Origin, the patterns anchored as at home.
			void CheckTwinOrigins(std::string_view name, const std::vector<RenderedOrigins>& twin, const std::vector<RenderedOrigins>& reference)
			{
				INFO("the origins of the far twin of '" << name << "' against its same-run reference's");
				REQUIRE(twin.size() == 1);
				REQUIRE(reference.size() == 1);
				CHECK(twin.front().Origin == reference.front().Origin + CornerTwinOffset);
				CHECK(twin.front().AnchorOrigin == reference.front().Origin);
				CHECK(reference.front().AnchorOrigin == reference.front().Origin);
			}

		}

		glm::mat4 FarTwinFrame::ToReference(const glm::mat4& world) const
		{
			if (Reference || Offset == glm::dvec3(0.0))
				return world;
			glm::mat4 reference = world;
			reference[3] = glm::vec4(glm::vec3(glm::dvec3(glm::vec3(world[3])) - Offset), world[3].w);
			return reference;
		}

		glm::vec3 FarTwinFrame::Place(const glm::vec3& position) const
		{
			if (Offset == glm::dvec3(0.0))
				return position;
			const glm::vec3 twin(glm::dvec3(position) + Offset);
			return Reference ? glm::vec3(glm::dvec3(twin) - Offset) : twin;
		}

		void CheckCornerTwin(HeadlessGpuFixture& gpu, std::string_view name, const GoldenSceneOptions& options)
		{
			CheckCornerTwinInFrames(gpu, name, [&options](const FarTwinFrame&)
			{
				return options;
			});
		}

		void CheckCornerTwinInFrames(HeadlessGpuFixture& gpu, std::string_view name, const std::function<GoldenSceneOptions(const FarTwinFrame&)>& makeOptions)
		{
			const auto render = [&gpu, name, &makeOptions](bool reference, std::vector<RenderedOrigins>& origins)
			{
				GoldenSceneOptions options = makeOptions(FarTwinFrame{ .Offset = CornerTwinOffset, .Reference = reference });
				options.Offset = CornerTwinOffset;
				options.OffsetReference = reference;
				return RenderRecordingOrigins(gpu, name, std::move(options), origins);
			};
			std::vector<RenderedOrigins> twinOrigins;
			std::vector<RenderedOrigins> referenceOrigins;
			const Image twin = render(false, twinOrigins);
			const Image reference = render(true, referenceOrigins);
			CheckTwinOrigins(name, twinOrigins, referenceOrigins);
			CheckTwinBytes(name, twin, reference);
		}

	}

}
