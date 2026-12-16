#include "EnginePCH.h"
#include "Engine/Renderer/RenderSnapshot.h"

#include "Engine/Core/Assert.h"
#include "Engine/Core/DetMath.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <memory_resource>
#include <utility>

// The reverse-Z projection of §8.3 through Core/DetMath (RenderSnapshot.h): Scene's render extraction calls it on the
// simulation path's lint scope, and the matrix must be bit-identical in every configuration. Only IEEE-exact operations
// besides DetMath::Tan, in double precision, rounded to float once per entry.

namespace Engine {

	namespace Utils {

		constexpr double ProjectionDegreesToRadians = 0.017453292519943295769236907684886; // pi / 180

		// The debug views and their names, in enumerator order.
		constexpr std::array<std::pair<RenderDebugView, std::string_view>, RenderDebugViewCount> DebugViewNames = { {
			{ RenderDebugView::Lit, "Lit" },
			{ RenderDebugView::Albedo, "Albedo" },
			{ RenderDebugView::Normals, "Normals" },
			{ RenderDebugView::Roughness, "Roughness" },
			{ RenderDebugView::Metallic, "Metallic" },
			{ RenderDebugView::Emissive, "Emissive" },
			{ RenderDebugView::AO, "AO" },
			{ RenderDebugView::ShadowCascades, "ShadowCascades" },
			{ RenderDebugView::Overdraw, "Overdraw" },
			{ RenderDebugView::LightCount, "LightCount" },
		} };

		// Every view has its entry at its enumerator's index with a name; an entry the array value-initialized because a view
		// was appended without one fails here.
		[[nodiscard]] static consteval bool AreDebugViewNamesComplete()
		{
			for (size_t index = 0; index < DebugViewNames.size(); ++index)
			{
				if (static_cast<size_t>(DebugViewNames[index].first) != index || DebugViewNames[index].second.empty())
					return false;
			}
			return true;
		}

		static_assert(AreDebugViewNamesComplete(), "every RenderDebugView needs its name, in enumerator order");

		// `resource`, which must not be null (asserted; the default resource stands in for a null one).
		[[nodiscard]] static std::pmr::memory_resource* CheckMemoryResource(std::pmr::memory_resource* resource)
		{
			ENGINE_CORE_ASSERT(resource != nullptr, "RenderSnapshot needs a memory resource");
			return resource != nullptr ? resource : std::pmr::get_default_resource();
		}

		[[nodiscard]] static constexpr char ToLowerAscii(char character)
		{
			return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character;
		}

		[[nodiscard]] static bool EqualsIgnoringAsciiCase(std::string_view left, std::string_view right)
		{
			if (left.size() != right.size())
				return false;
			for (size_t index = 0; index < left.size(); ++index)
			{
				if (ToLowerAscii(left[index]) != ToLowerAscii(right[index]))
					return false;
			}
			return true;
		}

	}

	std::string_view RenderDebugViewToString(RenderDebugView view)
	{
		for (const auto& [value, name] : Utils::DebugViewNames)
		{
			if (value == view)
				return name;
		}
		return "Unknown";
	}

	std::optional<RenderDebugView> ParseRenderDebugView(std::string_view name)
	{
		for (const auto& [value, spelling] : Utils::DebugViewNames)
		{
			if (Utils::EqualsIgnoringAsciiCase(name, spelling))
				return value;
		}
		return std::nullopt;
	}

	RenderSnapshot::RenderSnapshot(std::pmr::memory_resource* resource)
		: Meshes(Utils::CheckMemoryResource(resource)), Lights(Meshes.get_allocator().resource()), Texts(Meshes.get_allocator().resource()), DebugDraw(Meshes.get_allocator().resource()), AnnotationDraw(Meshes.get_allocator().resource()), PickTable(Meshes.get_allocator().resource()), Icons(Meshes.get_allocator().resource()), Sprites(Meshes.get_allocator().resource()), Tilemaps(Meshes.get_allocator().resource()), Lights2D(Meshes.get_allocator().resource()), Ui(Meshes.get_allocator().resource()), ParticleEmitters(Meshes.get_allocator().resource()), Particles(Meshes.get_allocator().resource()), IrradianceVolumes(Meshes.get_allocator().resource()), ReflectionProbes(Meshes.get_allocator().resource()), Terrains(Meshes.get_allocator().resource()), PlanarReflections(Meshes.get_allocator().resource()), Waters(Meshes.get_allocator().resource()), Foliage(Meshes.get_allocator().resource()), TextureViews(Meshes.get_allocator().resource()), Decals(Meshes.get_allocator().resource()), Trails(Meshes.get_allocator().resource()), TrailPoints(Meshes.get_allocator().resource())
	{
		// Meshes is declared first, so every later container takes its checked resource.
	}

	glm::dvec3 SnapWithinReach(const glm::dvec3& position, const std::optional<glm::dvec3>& current, double grid, double reach)
	{
		ENGINE_CORE_ASSERT(grid > 0.0, "a snap grid is positive, got {}", grid);
		if (current.has_value())
		{
			const glm::dvec3 offset = position - *current;
			if (std::abs(offset.x) <= reach && std::abs(offset.y) <= reach && std::abs(offset.z) <= reach)
				return *current;
		}
		// Halves away from zero: std::round, exact for any double (the grid is a power of two, so the division and product are too).
		return glm::dvec3(grid * std::round(position.x / grid), grid * std::round(position.y / grid), grid * std::round(position.z / grid));
	}

	glm::dvec3 SelectRenderOrigin(const glm::dvec3& camera, const std::optional<glm::dvec3>& previous)
	{
		return SnapWithinReach(camera, previous, RenderOriginGrid, RenderOriginReach);
	}

	float WrapWaterDetailDrift(float speed, float detailScale, double time)
	{
		const double period = WaterDetailCommonPeriod * static_cast<double>(detailScale);
		const double value = static_cast<double>(speed) * time;
		if (!(period > 0.0) || !std::isfinite(period) || !std::isfinite(value))
			return 0.0f;
		const auto wrapped = static_cast<float>(value - period * std::floor(value / period));
		return wrapped < static_cast<float>(period) ? wrapped : 0.0f;
	}

	glm::vec3 ToRenderSpace(const glm::vec3& position, const glm::dvec3& origin)
	{
		return glm::vec3(glm::dvec3(position) - origin);
	}

	glm::vec3 ToRenderSpacePoint(const glm::mat4& world, const glm::dvec3& translation, const glm::vec3& local, const glm::dvec3& origin)
	{
		if (origin == glm::dvec3(0.0))
			return glm::vec3(world * glm::vec4(local, 1.0f));
		return glm::vec3(translation + glm::dmat3(glm::mat3(world)) * glm::dvec3(local) - origin);
	}

	void AppendRebasedDebugDraw(DebugDrawList& target, const DebugDrawList& source, const glm::dvec3& origin)
	{
		if (origin == glm::dvec3(0.0))
		{
			target.Append(source);
			return;
		}
		DebugDrawList rebased = source;
		rebased.Rebase(origin);
		target.Append(rebased);
	}

	glm::mat4 ComputeReverseZProjection(RenderProjection projection, float verticalFovDegrees, float orthographicSize, float nearClip, float farClip,
		uint32_t width, uint32_t height)
	{
		const double aspect = static_cast<double>(width) / static_cast<double>(height);
		// glm matrices are column-major: m[column][row].
		glm::mat4 matrix(0.0f);
		if (projection == RenderProjection::Perspective)
		{
			// m[0][0] = f / aspect, m[1][1] = f, m[2][3] = -1, m[3][2] = near: clip w = -zView and clip z = near, so the
			// depth near / -zView is 1 at the near plane and tends to 0 at infinity (an infinite far plane).
			const double f = 1.0 / DetMath::Tan(static_cast<double>(verticalFovDegrees) * Utils::ProjectionDegreesToRadians * 0.5);
			matrix[0][0] = static_cast<float>(f / aspect);
			matrix[1][1] = static_cast<float>(f);
			matrix[2][3] = -1.0f;
			matrix[3][2] = nearClip;
			return matrix;
		}

		// d = (far + zView) / (far - near): 1 at zView = -near, 0 at zView = -far, linear in view depth; w stays 1.
		const double halfHeight = static_cast<double>(orthographicSize);
		const double range = static_cast<double>(farClip) - static_cast<double>(nearClip);
		matrix[0][0] = static_cast<float>(1.0 / (halfHeight * aspect));
		matrix[1][1] = static_cast<float>(1.0 / halfHeight);
		matrix[2][2] = static_cast<float>(1.0 / range);
		matrix[3][2] = static_cast<float>(static_cast<double>(farClip) / range);
		matrix[3][3] = 1.0f;
		return matrix;
	}

}
