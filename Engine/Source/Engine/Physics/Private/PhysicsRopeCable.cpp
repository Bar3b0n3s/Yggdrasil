#include "EnginePCH.h"
#include "Engine/Physics/Private/PhysicsRopeCable.h"

#include "Engine/Core/Assert.h"
#include "Engine/Core/DetMath.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <numbers>

namespace Engine::Detail {

	namespace {

		// Below this a length has no direction (a zero-length link keeps still), so no division by zero is ever made.
		constexpr float MinDirectionLength = 1.0e-7f;
		// The catenary's bisection: its bounds and iteration counts, enough for double's precision.
		constexpr int CatenaryWidenings = 200;
		constexpr int CatenaryBisections = 200;
		// The largest h / 2a the catenary takes before it folds as a V (cosh and sinh stay far from overflow).
		constexpr double MaxCatenaryArgument = 300.0;
		// How much further than its rest distance a point may be from the pinned end: a taut cable's points would otherwise each
		// have one place both ends' attachments allow, which alternating projections onto the two touching spheres reach only
		// slowly, so a cable between two still ends would never come to rest.
		constexpr float EndReachSlack = 1.0e-3f;

		void AppendVector(std::vector<std::byte>& bytes, const glm::vec3& value)
		{
			AppendRopeHashValue(bytes, std::bit_cast<uint32_t>(value.x));
			AppendRopeHashValue(bytes, std::bit_cast<uint32_t>(value.y));
			AppendRopeHashValue(bytes, std::bit_cast<uint32_t>(value.z));
		}

		// asinh(x) = log(x + sqrt(x^2 + 1)), odd, from DetMath's Log.
		[[nodiscard]] double ASinh(double x)
		{
			const double magnitude = std::abs(x);
			const double value = DetMath::Log(magnitude + std::sqrt(magnitude * magnitude + 1.0));
			return x < 0.0 ? -value : value;
		}

		// The catenary's chord function 2a sinh(h / 2a), decreasing in a.
		[[nodiscard]] double CatenaryChord(double a, double horizontal)
		{
			return 2.0 * a * DetMath::Sinh(horizontal / (2.0 * a));
		}

		// The point of the link from `a` to `b` nearest `point`, 0 to 1 along it (0 for a link of no length).
		[[nodiscard]] float FindNearestAlong(const glm::vec3& a, const glm::vec3& b, const glm::vec3& point)
		{
			const glm::vec3 axis = b - a;
			const float lengthSquared = glm::dot(axis, axis);
			if (lengthSquared <= MinDirectionLength * MinDirectionLength)
				return 0.0f;
			return std::clamp(glm::dot(point - a, axis) / lengthSquared, 0.0f, 1.0f);
		}

		// The closest points of the segments p0-p1 and q0-q1, as fractions along each (0 to 1).
		void FindClosestOnLinks(const glm::vec3& p0, const glm::vec3& p1, const glm::vec3& q0, const glm::vec3& q1, float& s, float& u)
		{
			const glm::vec3 d1 = p1 - p0;
			const glm::vec3 d2 = q1 - q0;
			const glm::vec3 r = p0 - q0;
			const float a11 = glm::dot(d1, d1);
			const float a22 = glm::dot(d2, d2);
			const float a12 = glm::dot(d1, d2);
			const float c1 = glm::dot(d1, r);
			const float c2 = glm::dot(d2, r);
			const float denominator = a11 * a22 - a12 * a12;
			s = 0.0f;
			u = 0.0f;
			if (a11 > MinDirectionLength && a22 > MinDirectionLength)
			{
				s = denominator > 1.0e-12f * a11 * a22 ? std::clamp((a12 * c2 - a22 * c1) / denominator, 0.0f, 1.0f) : 0.0f;
				u = std::clamp((a12 * s + c2) / a22, 0.0f, 1.0f);
				s = std::clamp((a12 * u - c1) / a11, 0.0f, 1.0f);
			}
			else if (a11 > MinDirectionLength)
				s = std::clamp(-c1 / a11, 0.0f, 1.0f);
			else if (a22 > MinDirectionLength)
				u = std::clamp(c2 / a22, 0.0f, 1.0f);
		}

		[[nodiscard]] glm::dvec3 GetDown(const glm::vec3& gravity)
		{
			const double length = std::sqrt(static_cast<double>(gravity.x) * gravity.x + static_cast<double>(gravity.y) * gravity.y
				+ static_cast<double>(gravity.z) * gravity.z);
			if (length <= 0.0 || !std::isfinite(length))
				return glm::dvec3(0.0, -1.0, 0.0);
			return glm::dvec3(gravity) / length;
		}

	}

	glm::dvec3 PlaceRopeNode(const glm::dvec3& from, std::span<const RopeNodeSide> sides)
	{
		glm::dvec3 node = from;
		for (uint32_t step = 0; step < MaxRopeNodeSteps; ++step)
		{
			glm::dvec3 gradient(0.0);
			glm::dmat3 hessian(0.0);
			for (const RopeNodeSide& side : sides)
			{
				const glm::dvec3 toBefore = node - side.Before;
				const glm::dvec3 toAfter = node - side.After;
				const double before = std::sqrt(glm::dot(toBefore, toBefore));
				const double after = side.Single ? 0.0 : std::sqrt(glm::dot(toAfter, toAfter));
				if (before < 1.0e-6 || (!side.Single && after < 1.0e-6) || side.Material <= 0.0)
					continue;
				const double stretch = before + after + side.Fixed - side.Material;
				if (stretch <= 0.0)
					continue;
				const double stiffness = side.Stiffness / (side.Compliance > 0.0 ? side.Compliance : side.Material);
				const glm::dvec3 unitBefore = toBefore / before;
				const glm::dvec3 unitAfter = side.Single ? glm::dvec3(0.0) : toAfter / after;
				const glm::dvec3 slope = unitBefore + unitAfter;
				gradient += stiffness * stretch * slope;
				hessian += stiffness * glm::outerProduct(slope, slope);
				hessian += stiffness * stretch * ((glm::dmat3(1.0) - glm::outerProduct(unitBefore, unitBefore)) / before);
				if (!side.Single)
					hessian += stiffness * stretch * ((glm::dmat3(1.0) - glm::outerProduct(unitAfter, unitAfter)) / after);
			}
			const double determinant = glm::determinant(hessian);
			if (!(std::abs(determinant) > 1.0e-30))
				break;
			const glm::dvec3 move = -(glm::inverse(hessian) * gradient);
			node += move;
			if (glm::dot(move, move) < 1.0e-12)
				break;
		}
		return node;
	}

	void ComputeRopePullShape(std::span<const glm::vec3> points, uint32_t first, uint32_t entry, uint32_t exit, uint32_t last, std::span<float> shape)
	{
		const bool ordered = first < entry && entry <= exit && exit < last && last < points.size() && shape.size() > last - first;
		ENGINE_CORE_ASSERT(ordered, "ComputeRopePullShape: points {} {} {} {} of {}, {} values", first, entry, exit, last, points.size(), shape.size());
		if (!ordered)
			return;
		const auto taper = [&points, &shape, first](int64_t node, int64_t run)
		{
			const int64_t step = node < run ? 1 : -1;
			float total = 0.0f;
			for (int64_t point = node; point != run; point += step)
				total += glm::length(points[static_cast<size_t>(point + step)] - points[static_cast<size_t>(point)]);
			shape[static_cast<size_t>(node - static_cast<int64_t>(first))] = 0.0f;
			float arc = 0.0f;
			for (int64_t point = node + step; point != run; point += step)
			{
				arc += glm::length(points[static_cast<size_t>(point)] - points[static_cast<size_t>(point - step)]);
				shape[static_cast<size_t>(point - static_cast<int64_t>(first))] = total > 0.0f ? arc / total : 0.0f;
			}
		};
		taper(first, entry);
		taper(last, exit);
		for (uint32_t point = entry; point <= exit; ++point)
			shape[point - first] = 1.0f;
	}

	glm::dvec3 GetRopeCableAnchorFor(const glm::dvec3& position)
	{
		return glm::dvec3(std::floor(position.x / RopeCableAnchorGrid + 0.5) * RopeCableAnchorGrid,
			std::floor(position.y / RopeCableAnchorGrid + 0.5) * RopeCableAnchorGrid, std::floor(position.z / RopeCableAnchorGrid + 0.5) * RopeCableAnchorGrid);
	}

	void FormRopeCatenary(const glm::dvec3& start, const glm::dvec3& end, double length, const glm::dvec3& down, std::span<const double> arcs,
		std::span<glm::dvec3> points)
	{
		ENGINE_CORE_ASSERT(arcs.size() == points.size() && points.size() >= 2, "FormRopeCatenary: one arc per point, at least two");
		const glm::dvec3 delta = end - start;
		const double distance = std::sqrt(glm::dot(delta, delta));
		const glm::dvec3 up = -down;
		const double rise = glm::dot(delta, up);
		const glm::dvec3 across = delta - rise * up;
		const double horizontal = std::sqrt(glm::dot(across, across));

		// Taut: a straight line, the points spread over the distance.
		if (length <= distance || length <= 0.0)
		{
			for (size_t index = 0; index < points.size(); ++index)
				points[index] = length > 0.0 ? start + delta * (arcs[index] / length) : start;
			return;
		}

		const double chord = std::sqrt(length * length - rise * rise);
		double low = horizontal / (2.0 * MaxCatenaryArgument);
		const bool hangs = horizontal > 1.0e-9 * std::max(length, 1.0) && CatenaryChord(low, horizontal) > chord;
		if (!hangs)
		{
			// One end above the other (or a slack line folded tighter than a catenary holds): down from the start to the lowest
			// point, then up to the end.
			const double drop = 0.5 * (length - rise);
			const glm::dvec3 lowest = start + down * drop;
			const glm::dvec3 toEnd = end - lowest;
			const double climb = std::sqrt(glm::dot(toEnd, toEnd));
			for (size_t index = 0; index < points.size(); ++index)
			{
				const double arc = arcs[index];
				if (arc <= drop)
					points[index] = start + down * arc;
				else
					points[index] = climb > 0.0 ? lowest + toEnd * std::min((arc - drop) / climb, 1.0) : lowest;
			}
			return;
		}

		// 2a sinh(h / 2a) = sqrt(L^2 - v^2), by bisection on a.
		double high = std::max(horizontal, chord);
		for (int widening = 0; widening < CatenaryWidenings && CatenaryChord(high, horizontal) >= chord; ++widening)
			high *= 2.0;
		for (int bisection = 0; bisection < CatenaryBisections; ++bisection)
		{
			const double middle = 0.5 * (low + high);
			if (middle <= low || middle >= high)
				break;
			if (CatenaryChord(middle, horizontal) > chord)
				low = middle;
			else
				high = middle;
		}
		const double a = 0.5 * (low + high);
		const glm::dvec3 sideways = across / horizontal;
		// The lowest point's offset x0 along the span: the middle of the span is a asinh(v / chord) past it.
		const double lowestX = 0.5 * horizontal - a * ASinh(rise / chord);
		const double startSinh = DetMath::Sinh(-lowestX / a);
		const double startCosh = DetMath::Cosh(-lowestX / a);
		for (size_t index = 0; index < points.size(); ++index)
		{
			const double u = ASinh(arcs[index] / a + startSinh);
			const double x = lowestX + a * u;
			const double y = a * DetMath::Cosh(u) - a * startCosh;
			points[index] = start + sideways * x + up * y;
		}
	}

	glm::vec3 RopeCable::ToLocal(const glm::dvec3& world) const
	{
		return glm::vec3(world - m_Anchor);
	}

	glm::dvec3 RopeCable::GetWorldPoint(size_t index) const
	{
		return m_Anchor + glm::dvec3(m_Points[index]);
	}

	void RopeCable::Form(const glm::dvec3& start, const glm::dvec3* end, const PhysicsRopeSettings& settings, const glm::vec3& gravity,
		std::span<const glm::dvec3> points)
	{
		m_Anchor = GetRopeCableAnchorFor(start);
		m_Length = settings.Length;
		m_SegmentLength = settings.SegmentLength;
		m_Radius = settings.Radius;
		m_Friction = settings.Friction;
		m_Spacing = std::max(settings.SegmentLength, settings.Length / static_cast<float>(MaxRopePoints - 1));

		std::vector<glm::dvec3> world;
		// The material's arcs: the first link's share at the start, then a spacing each.
		const uint32_t links = std::clamp(static_cast<uint32_t>(std::floor(static_cast<double>(m_Length) / m_Spacing + 0.5)), 1u, MaxRopePoints - 1);
		m_FirstMaterial = m_Length - static_cast<float>(links - 1) * m_Spacing;
		std::vector<double> arcs(links + 1, 0.0);
		for (uint32_t point = 1; point <= links; ++point)
			arcs[point] = static_cast<double>(m_FirstMaterial) + static_cast<double>(point - 1) * m_Spacing;
		arcs.back() = m_Length;
		world.resize(arcs.size());
		if (points.size() >= 2)
		{
			// The given shape, sampled at the material's arcs scaled to its own length.
			std::vector<double> along(points.size(), 0.0);
			for (size_t point = 1; point < points.size(); ++point)
				along[point] = along[point - 1] + glm::length(points[point] - points[point - 1]);
			const double scale = m_Length > 0.0f ? along.back() / m_Length : 0.0;
			size_t segment = 0;
			for (size_t point = 0; point < arcs.size(); ++point)
			{
				const double at = arcs[point] * scale;
				while (segment + 2 < points.size() && along[segment + 1] < at)
					++segment;
				const double span = along[segment + 1] - along[segment];
				const double fraction = span > 0.0 ? std::clamp((at - along[segment]) / span, 0.0, 1.0) : 0.0;
				world[point] = points[segment] + (points[segment + 1] - points[segment]) * fraction;
			}
		}
		else
		{
			const glm::dvec3 down = GetDown(gravity);
			if (end != nullptr)
				FormRopeCatenary(start, *end, m_Length, down, arcs, world);
			else
			{
				for (size_t point = 0; point < world.size(); ++point)
					world[point] = start + down * arcs[point];
			}
		}

		m_Points.resize(world.size());
		for (size_t point = 0; point < world.size(); ++point)
			m_Points[point] = ToLocal(world[point]);
		m_Previous = m_Points;
		m_Velocities.assign(m_Points.size(), glm::vec3(0.0f));
		m_Air.assign(m_Points.size(), glm::vec3(0.0f));
		m_Growth = 0.0f;
		FitFirstLink();
	}

	void RopeCable::PlacePoint(size_t index, const glm::vec3& point)
	{
		ENGINE_CORE_ASSERT(index < m_Points.size(), "RopeCable::PlacePoint: point {} of {}", index, m_Points.size());
		if (index >= m_Points.size())
			return;
		m_Points[index] = point;
		m_Previous[index] = point;
		m_Velocities[index] = glm::vec3(0.0f);
	}

	void RopeCable::Reanchor(const glm::dvec3& start)
	{
		const glm::dvec3 offset = start - m_Anchor;
		if (std::abs(offset.x) <= RopeCableAnchorGrid && std::abs(offset.y) <= RopeCableAnchorGrid && std::abs(offset.z) <= RopeCableAnchorGrid)
			return;
		const glm::dvec3 anchor = GetRopeCableAnchorFor(start);
		for (glm::vec3& point : m_Points)
			point = glm::vec3(m_Anchor + glm::dvec3(point) - anchor);
		for (glm::vec3& point : m_Previous)
			point = glm::vec3(m_Anchor + glm::dvec3(point) - anchor);
		m_Anchor = anchor;
	}

	void RopeCable::UpdateMaterial(const PhysicsRopeSettings& settings)
	{
		if (settings.SegmentLength != m_SegmentLength)
			Respace(settings.SegmentLength);
		const size_t links = m_Points.size() - 1;
		m_Growth += settings.Length - m_Length;
		m_Length = settings.Length;
		m_Spacing = std::max(settings.SegmentLength, settings.Length / static_cast<float>(MaxRopePoints - 1));
		m_FirstMaterial = m_Length - static_cast<float>(links - 1) * m_Spacing;
		FitFirstLink();
	}

	void RopeCable::Respace(float segmentLength)
	{
		// Each point's material arc from the start now: 0, the first link's material, then a spacing each, the end at Length.
		const size_t count = m_Points.size();
		std::vector<double> arcs(count, 0.0);
		for (size_t point = 1; point < count; ++point)
			arcs[point] = static_cast<double>(m_FirstMaterial) + static_cast<double>(point - 1) * m_Spacing;
		arcs.back() = m_Length;

		// The new spacing's points at their own arcs, each placed by linear interpolation along the old arcs.
		const float spacing = std::max(segmentLength, m_Length / static_cast<float>(MaxRopePoints - 1));
		const uint32_t links = std::clamp(static_cast<uint32_t>(std::floor(static_cast<double>(m_Length) / spacing + 0.5)), 1u, MaxRopePoints - 1);
		const float firstMaterial = m_Length - static_cast<float>(links - 1) * spacing;
		std::vector<glm::vec3> points(links + 1);
		std::vector<glm::vec3> previous(links + 1);
		std::vector<glm::vec3> velocities(links + 1);
		std::vector<glm::vec3> air(links + 1);
		size_t segment = 0;
		for (uint32_t point = 0; point <= links; ++point)
		{
			const double arc = point == 0 ? 0.0 : (point == links ? static_cast<double>(m_Length) : static_cast<double>(firstMaterial) + (point - 1) * static_cast<double>(spacing));
			while (segment + 2 < count && arcs[segment + 1] < arc)
				++segment;
			const double span = arcs[segment + 1] - arcs[segment];
			const float fraction = span > 0.0 ? static_cast<float>(std::clamp((arc - arcs[segment]) / span, 0.0, 1.0)) : 0.0f;
			const auto blend = [segment, fraction](const std::vector<glm::vec3>& values)
			{
				return values[segment] + (values[segment + 1] - values[segment]) * fraction;
			};
			points[point] = blend(m_Points);
			previous[point] = blend(m_Previous);
			velocities[point] = blend(m_Velocities);
			air[point] = blend(m_Air);
		}
		m_Points = std::move(points);
		m_Previous = std::move(previous);
		m_Velocities = std::move(velocities);
		m_Air = std::move(air);
		m_Spacing = spacing;
		m_FirstMaterial = firstMaterial;
		m_SegmentLength = segmentLength;
	}

	void RopeCable::FitFirstLink()
	{
		// A long first link splits at one spacing from the second point, the new point's state interpolated along it.
		while (m_FirstMaterial > 1.5f * m_Spacing && m_Points.size() < MaxRopePoints)
		{
			const float fraction = m_Spacing / m_FirstMaterial;
			const auto split = [fraction](std::vector<glm::vec3>& values)
			{
				const glm::vec3 value = values[1] + (values[0] - values[1]) * fraction;
				values.insert(values.begin() + 1, value);
			};
			split(m_Points);
			split(m_Previous);
			split(m_Velocities);
			m_Air.insert(m_Air.begin() + 1, m_Air[0]);
			m_FirstMaterial -= m_Spacing;
		}
		// A short one merges with the next.
		while (m_FirstMaterial < 0.5f * m_Spacing && m_Points.size() > 2)
		{
			m_Points.erase(m_Points.begin() + 1);
			m_Previous.erase(m_Previous.begin() + 1);
			m_Velocities.erase(m_Velocities.begin() + 1);
			m_Air.erase(m_Air.begin() + 1);
			m_FirstMaterial += m_Spacing;
		}
	}

	void RopeCable::SetAir(std::span<const glm::vec3> air)
	{
		ENGINE_CORE_ASSERT(air.size() == m_Points.size(), "RopeCable::SetAir: one air velocity per point");
		if (air.size() == m_Points.size())
			m_Air.assign(air.begin(), air.end());
	}

	void RopeCable::Stop()
	{
		std::fill(m_Velocities.begin(), m_Velocities.end(), glm::vec3(0.0f));
	}

	void RopeCable::Hold()
	{
		m_Previous = m_Points;
	}

	float RopeCable::ComputeLength() const
	{
		return ComputeLengthTo(m_Points.size() - 1);
	}

	float RopeCable::ComputeLengthTo(size_t index) const
	{
		float length = 0.0f;
		for (size_t point = 0; point < index && point + 1 < m_Points.size(); ++point)
			length += glm::length(m_Points[point + 1] - m_Points[point]);
		return length;
	}

	float RopeCable::GetMaterialFromEnd(size_t index) const
	{
		const size_t last = m_Points.size() - 1;
		if (index == 0)
			return m_Length;
		return static_cast<float>(last - std::min(index, last)) * m_Spacing;
	}

	float RopeCable::GetStartReach(size_t index) const
	{
		return m_Length - GetMaterialFromEnd(index);
	}

	float RopeCable::GetEndReach(size_t index) const
	{
		return GetMaterialFromEnd(index) + EndReachSlack * m_Length;
	}

	void RopeCable::React(size_t pinned, size_t point, const glm::vec3& move)
	{
		glm::vec3& impulse = pinned == 0 ? m_StartImpulse : m_EndImpulse;
		impulse -= m_Masses[point] * move / m_Substep;
	}

	void RopeCable::BeginStep(const RopeCableStepInput& input, const PhysicsRopeSettings& settings, std::span<RopeBodyContact> contacts)
	{
		const size_t count = m_Points.size();
		ENGINE_CORE_ASSERT(count >= 2, "RopeCable::BeginStep: a cable has two points or more");
		m_Previous = m_Points;
		m_Input = input;
		m_Settings = settings;
		m_Contacts = contacts;
		m_Radius = settings.Radius;
		m_Friction = settings.Friction;
		m_StartImpulse = glm::vec3(0.0f);
		m_EndImpulse = glm::vec3(0.0f);
		m_StartDecay = glm::vec3(0.0f);
		m_EndDecay = glm::vec3(0.0f);
		m_DragImpulse = 0.0f;
		m_DragMomentum = glm::vec3(0.0f);
		m_Substep = input.DeltaTime / static_cast<float>(RopeSubsteps);
		for (RopeBodyContact& contact : contacts)
		{
			contact.Impulse = glm::vec3(0.0f);
			contact.Touching = false;
			contact.Gap = 0.0f;
			contact.Held = 0.0f;
		}
		m_HeldBy.assign(count, -1);

		const size_t last = count - 1;
		// The cable's length along its pinned ends: the material at the load path's strain, never shorter than the path, so a
		// taut cable lies along it (the attachments' reaches). Its links' rest lengths are that unstretched by the strain: a taut
		// cable carries the load path's tension in its links, which holds it straight and lets it ring as a string does.
		float rest = m_Length;
		float strain = 0.0f;
		if (input.Start.Pinned && input.End.Pinned && input.PathLength > 0.0f)
		{
			strain = std::max(input.Tension, 0.0f) / settings.Stiffness;
			rest = std::max(m_Length * (1.0f + strain), input.PathLength);
			// Never shorter than the ends' distance over the step either: two pinned ends farther apart than the cable's reaches
			// leave no point a place both allow, and the attachments' projections would throw the points between them.
			rest = std::max({ rest, static_cast<float>(glm::length(input.End.From - input.Start.From)),
				static_cast<float>(glm::length(input.End.To - input.Start.To)) });
		}
		const float scale = rest / m_Length;
		m_Strain = strain;
		m_FirstLag = m_Growth * scale;
		m_Growth = 0.0f;

		m_RestLengths.assign(last, 0.0f);
		m_LinkLengths.assign(last, 0.0f);
		m_Masses.assign(count, 0.0f);
		m_InverseMasses.assign(count, 0.0f);
		for (size_t link = 0; link < last; ++link)
		{
			const float material = link == 0 ? m_FirstMaterial : m_Spacing;
			m_RestLengths[link] = material * scale;
			m_LinkLengths[link] = m_RestLengths[link] / (1.0f + strain);
			const float half = 0.5f * material * settings.MassPerMetre;
			m_Masses[link] += half;
			m_Masses[link + 1] += half;
		}
		for (size_t point = 0; point < count; ++point)
		{
			const bool pinned = (point == 0 && input.Start.Pinned) || (point == last && input.End.Pinned);
			m_InverseMasses[point] = pinned || m_Masses[point] <= 0.0f ? 0.0f : 1.0f / m_Masses[point];
		}
		// The load path's pulls' shapes over their spans at the step's start: 1 along the run, each span's points their share of
		// the arc from the node at its far end (0 there), so the run moved by s keeps its spans straight.
		m_RunPulls.clear();
		m_PullShapes.clear();
		for (const RopeRunPull& pull : input.Pulls)
		{
			const bool ordered = pull.First < pull.Entry && pull.Entry <= pull.Exit && pull.Exit < pull.Last && pull.Last < count;
			ENGINE_CORE_ASSERT(ordered, "RopeCable::BeginStep: a pull's points {} {} {} {} of {}", pull.First, pull.Entry, pull.Exit, pull.Last, count);
			if (!ordered || !(pull.Force > 0.0f) || !(pull.Reach > 0.0f))
				continue;
			ShapedPull shaped;
			shaped.Pull = pull;
			shaped.Offset = m_PullShapes.size();
			m_PullShapes.resize(shaped.Offset + (pull.Last - pull.First + 1), 0.0f);
			ComputeRopePullShape(m_Points, pull.First, pull.Entry, pull.Exit, pull.Last, std::span<float>(m_PullShapes).subspan(shaped.Offset));
			for (uint32_t point = pull.First; point <= pull.Last; ++point)
			{
				const float shape = m_PullShapes[shaped.Offset + (point - pull.First)];
				if (m_InverseMasses[point] > 0.0f)
					shaped.Mass += m_Masses[point] * shape * shape;
			}
			if (shaped.Mass > 0.0f)
				m_RunPulls.push_back(shaped);
		}

		// The long-range attachments' reaches: each point's rest distance along the cable from the start.
		m_FromStart.assign(count, 0.0f);
		for (size_t point = 1; point < count; ++point)
			m_FromStart[point] = m_FromStart[point - 1] + m_RestLengths[point - 1];

		// A cable between two pinned ends rings as a string between them: its points' motion apart from the line between the
		// ends' motions decays at Damping times the string's fundamental, pi sqrt(T / mu) / L (a rope's internal friction; air
		// alone would leave a cable between two still ends ringing or swinging for minutes). T is the load path's tension while
		// it pulls; a slack cable's is its own sag's, the hanging line's horizontal tension mu g L^2 / (8 s) for s its points'
		// largest distance from the chord between its ends (at least its radius), so a slack power line between two posts
		// comes to rest too (the W70.2 review's fixes: it swung for minutes in still air and never slept).
		m_RingDecay = 0.0f;
		if (input.Start.Pinned && input.End.Pinned && settings.Damping > 0.0f)
		{
			float tension = input.Taut ? std::max(input.Tension, 0.0f) : 0.0f;
			const float gravity = glm::length(input.Gravity);
			if (!input.Taut && gravity > 0.0f)
			{
				const glm::vec3 chord = m_Points[last] - m_Points[0];
				const float chordLength = glm::length(chord);
				float sag = settings.Radius;
				for (size_t point = 1; point < last; ++point)
				{
					const glm::vec3 offset = m_Points[point] - m_Points[0];
					const glm::vec3 across = chordLength > MinDirectionLength ? offset - glm::dot(offset, chord / chordLength) * (chord / chordLength) : offset;
					sag = std::max(sag, glm::length(across));
				}
				tension = settings.MassPerMetre * gravity * rest * rest / (8.0f * sag);
			}
			if (tension > 0.0f)
			{
				const float fundamental = std::numbers::pi_v<float> * std::sqrt(tension / settings.MassPerMetre) / rest;
				m_RingDecay = 1.0f - DetMath::Exp(-settings.Damping * fundamental * m_Substep);
				m_StartVelocity = glm::vec3((input.Start.To - input.Start.From) / static_cast<double>(input.DeltaTime));
				m_EndVelocity = glm::vec3((input.End.To - input.End.From) / static_cast<double>(input.DeltaTime));
			}
		}
		m_DragFactor = settings.MassPerMetre > 0.0f ? RopeAirDensity * settings.DragCoefficient * settings.Radius / settings.MassPerMetre : 0.0f;
		m_BendFactor = settings.BendStiffness > 0.0f
			? 1.0f - DetMath::Pow(1.0f - std::min(settings.BendStiffness, 1.0f), 1.0f / static_cast<float>(RopeSubsteps))
			: 0.0f;
	}

	void RopeCable::Substep(uint32_t substep)
	{
		const size_t count = m_Points.size();
		const size_t last = count - 1;
		const float step = m_Substep;
		const float inverseStep = 1.0f / step;
		const double along = static_cast<double>(substep + 1) / static_cast<double>(RopeSubsteps);
		m_Before = m_Points;
		// The first link's rest length this substep: the winch's growth ramped in (never under a tenth of a millimetre).
		const float lag = std::min(m_FirstLag * static_cast<float>(1.0 - along), m_RestLengths.empty() ? 0.0f : m_RestLengths[0] - 1.0e-4f);
		if (m_Input.Start.Pinned)
			m_Points[0] = ToLocal(m_Input.Start.From + (m_Input.Start.To - m_Input.Start.From) * along);
		if (m_Input.End.Pinned)
			m_Points[last] = ToLocal(m_Input.End.From + (m_Input.End.To - m_Input.End.From) * along);

		// The load path's pulls (decision 3D), each a force on its shape: the shape's motion along the pull, u = sum m phi v . d / M
		// (M = sum m phi^2), takes the pull's impulse over the substep, Force h / M, while its place along the pull since the step
		// began, sum m phi (x - x0) . d / M, is short of the run's statics (Reach), and never more than reaches them this substep;
		// the shape's motion toward the statics that would pass them this substep stops there, and past them it takes no pull
		// (the lead's rule at W70.4: the run never passes its statics in the step, so a light run comes to them through its own
		// motion instead of ringing through them). The change goes to each free point by its shape.
		for (const ShapedPull& shaped : m_RunPulls)
		{
			const RopeRunPull& pull = shaped.Pull;
			float moving = 0.0f;
			float moved = 0.0f;
			for (uint32_t point = pull.First; point <= pull.Last; ++point)
			{
				if (m_InverseMasses[point] == 0.0f)
					continue;
				const float weight = m_Masses[point] * m_PullShapes[shaped.Offset + (point - pull.First)];
				moving += weight * glm::dot(m_Velocities[point], pull.Direction);
				moved += weight * glm::dot(m_Points[point] - m_Previous[point], pull.Direction);
			}
			moving /= shaped.Mass;
			moved /= shaped.Mass;
			const float left = pull.Reach - moved;
			const float room = std::max(left, 0.0f) * inverseStep;
			float change = left > 0.0f ? std::clamp(room - moving, 0.0f, pull.Force * step / shaped.Mass) : 0.0f;
			change -= std::max(moving + change - room, 0.0f);
			if (change == 0.0f)
				continue;
			for (uint32_t point = pull.First; point <= pull.Last; ++point)
			{
				if (m_InverseMasses[point] > 0.0f)
					m_Velocities[point] += (change * m_PullShapes[shaped.Offset + (point - pull.First)]) * pull.Direction;
			}
		}

		// Gravity, the air's drag across the cable, and the predicted positions.
		for (size_t point = 0; point < count; ++point)
		{
			if (m_InverseMasses[point] == 0.0f)
				continue;
			glm::vec3& velocity = m_Velocities[point];
			velocity += m_Input.Gravity * step;
			if (m_DragFactor > 0.0f)
			{
				const glm::vec3 span = m_Points[std::min(point + 1, last)] - m_Points[point > 0 ? point - 1 : 0];
				const float spanLength = glm::length(span);
				const glm::vec3 tangent = spanLength > MinDirectionLength ? span / spanLength : glm::vec3(0.0f);
				const glm::vec3 relative = velocity - m_Air[point];
				const glm::vec3 across = relative - glm::dot(relative, tangent) * tangent;
				const float speed = glm::length(across);
				const glm::vec3 slowed = across / (1.0f + m_DragFactor * speed * step);
				velocity += slowed - across;
				m_DragImpulse += m_Masses[point] * glm::length(slowed - across);
				m_DragMomentum += m_Masses[point] * (slowed - across);
			}
			m_Points[point] += velocity * step;
		}

		// The links, start to end, each softened by its compliance l / EA (XPBD, its multiplier reset each substep). A cable
		// pulls and never pushes: a link shorter than its rest length is left alone, so a slack cable folds.
		for (size_t link = 0; link < last; ++link)
		{
			const size_t a = link;
			const size_t b = link + 1;
			const float weight = m_InverseMasses[a] + m_InverseMasses[b];
			if (weight == 0.0f)
				continue;
			const glm::vec3 delta = m_Points[b] - m_Points[a];
			const float length = glm::length(delta);
			const float linkLength = link == 0 ? m_LinkLengths[0] - lag / (1.0f + m_Strain) : m_LinkLengths[link];
			if (length <= linkLength || length <= MinDirectionLength)
				continue;
			const float compliance = linkLength / m_Settings.Stiffness * inverseStep * inverseStep;
			const float lambda = -(length - linkLength) / (weight + compliance);
			const glm::vec3 direction = delta / length;
			const glm::vec3 moveA = -m_InverseMasses[a] * lambda * direction;
			const glm::vec3 moveB = m_InverseMasses[b] * lambda * direction;
			m_Points[a] += moveA;
			m_Points[b] += moveB;
			if (m_InverseMasses[a] == 0.0f)
				React(a, b, moveB);
			if (m_InverseMasses[b] == 0.0f)
				React(b, a, moveA);
		}

		// Bending: each point moved toward where the straight line through its neighbours puts it by its links' rest lengths and
		// they toward it (C = x - ((1 - alpha) x_a + alpha x_b), alpha = l_a / (l_a + l_b), its gradients 1, -(1 - alpha) and
		// -alpha, so momentum is kept; the W70.2 review's finding 15: the midpoint pulled a winch's first link, 0.5 to 1.5
		// spacings, to one spacing), by the bend factor of the full projection; a pinned neighbour takes the reaction of what the
		// others moved.
		if (m_BendFactor > 0.0f)
		{
			for (size_t point = 1; point < last; ++point)
			{
				const size_t a = point - 1;
				const size_t b = point + 1;
				const float restA = a == 0 ? m_RestLengths[0] - lag : m_RestLengths[a];
				const float restB = m_RestLengths[point];
				const float alpha = restA + restB > 0.0f ? restA / (restA + restB) : 0.5f;
				const float weight = m_InverseMasses[point] + (1.0f - alpha) * (1.0f - alpha) * m_InverseMasses[a] + alpha * alpha * m_InverseMasses[b];
				if (weight == 0.0f)
					continue;
				const glm::vec3 bend = m_Points[point] - ((1.0f - alpha) * m_Points[a] + alpha * m_Points[b]);
				if (glm::length(bend) <= MinDirectionLength)
					continue;
				const glm::vec3 scaled = bend * (m_BendFactor / weight);
				const glm::vec3 movePoint = -m_InverseMasses[point] * scaled;
				const glm::vec3 moveA = (1.0f - alpha) * m_InverseMasses[a] * scaled;
				const glm::vec3 moveB = alpha * m_InverseMasses[b] * scaled;
				m_Points[point] += movePoint;
				m_Points[a] += moveA;
				m_Points[b] += moveB;
				const bool pinnedA = m_InverseMasses[a] == 0.0f;
				const bool pinnedB = m_InverseMasses[b] == 0.0f;
				if (!pinnedA && !pinnedB)
					continue;
				// The reaction of the free points' moves, shared by the pinned neighbours.
				const size_t pinned = pinnedA ? a : b;
				const float share = pinnedA && pinnedB ? 0.5f : 1.0f;
				React(pinned, point, share * movePoint);
				if (!pinnedA)
					React(pinned, a, share * moveA);
				if (!pinnedB)
					React(pinned, b, share * moveB);
				if (pinnedA && pinnedB)
					React(b, point, share * movePoint);
			}
		}

		// The long-range attachments: no point farther from a pinned end than its rest distance along the cable.
		const float total = m_FromStart[last];
		const auto attach = [this](size_t pinned, size_t point, float reach)
		{
			if (m_InverseMasses[point] == 0.0f)
				return;
			const glm::vec3 delta = m_Points[point] - m_Points[pinned];
			const float length = glm::length(delta);
			if (length <= reach || length <= MinDirectionLength)
				return;
			const glm::vec3 move = -(length - reach) * (delta / length);
			m_Points[point] += move;
			// The part of the correction that only undoes how far beyond its reach the point already was when the substep began
			// moves its start too, so it becomes no velocity: a projection restores the cable's length, it never throws it.
			const float before = glm::length(m_Before[point] - m_Before[pinned]) - reach;
			const glm::vec3 restore = before > 0.0f ? move * (std::min(before, length - reach) / (length - reach)) : glm::vec3(0.0f);
			m_Before[point] += restore;
			React(pinned, point, move - restore);
		};
		if (m_Input.Start.Pinned)
		{
			for (size_t point = 1; point < count; ++point)
				attach(0, point, m_FromStart[point] - lag);
		}
		if (m_Input.End.Pinned)
		{
			for (size_t point = last; point-- > 0;)
				attach(last, point, (total - m_FromStart[point]) + EndReachSlack * total);
		}

		// The body contacts: the held point (a point's own, or a link's nearest the moving contact point) kept Radius above the
		// moving plane, with Coulomb friction against the surface's motion; the surface takes the particles' impulse.
		const float elapsed = static_cast<float>(substep + 1) * step;
		for (size_t index = 0; index < m_Contacts.size(); ++index)
		{
			RopeBodyContact& contact = m_Contacts[index];
			const size_t a = contact.Link;
			const size_t b = contact.Link + 1;
			const glm::vec3 surface = contact.Point + contact.SurfaceVelocity * elapsed;
			if (!contact.AtPoint)
				contact.Along = FindNearestAlong(m_Points[a], m_Points[b], surface);
			const float t = contact.Along;
			// The point the contact holds: the link's end nearer it, or its free end when that one is pinned. The body holding a
			// pinned end touches nothing on the half of the link nearer it: the end holds the cable there, and the body's surface
			// moves with the attachment (carried through the link's lever, a load's contact a hair from its attachment flung the
			// free point metres). Any other body's contact there turns the link about the end, moving the free point by at most
			// twice the push (the lever of the link's middle), so a contact a hair from the pinned point never flings it either.
			// Skipped, as every such contact once was, an edge on a link's pinned half held nothing: a cable over an edge 2.5 cm
			// beside its pinned end lay 7 mm from it, its radius 2 cm.
			const bool pinnedA = m_InverseMasses[a] == 0.0f;
			const bool pinnedB = m_InverseMasses[b] == 0.0f;
			const size_t nearer = t < 0.5f ? a : b;
			if ((pinnedA && pinnedB) || (m_InverseMasses[nearer] == 0.0f && contact.HoldsEnd == (nearer == 0 ? RopeContactEnd::Start : RopeContactEnd::End)))
				continue;
			const size_t held = pinnedB || (!pinnedA && t < 0.5f) ? a : b;
			const float lever = pinnedB ? std::min(t, 0.5f) : (pinnedA ? std::max(t, 0.5f) : t);
			const float weight = (1.0f - lever) * (1.0f - lever) * m_InverseMasses[a] + lever * lever * m_InverseMasses[b];
			const glm::vec3 point = m_Points[a] * (1.0f - t) + m_Points[b] * t;
			// The free point never undoes a pinned end's own depth (the W70.4 physics review's finding 2): moving it changes nothing
			// of that depth, so a contact at the pinned point (a ground anchor's floor, an aircraft's belly beside its hook) pushed
			// the free neighbour every substep. The link's depth at `t` less the pinned point's share of its own (that point's depth
			// at the substep's start and now, for the restore and the push alike), so a contact at the pinned point holds nothing.
			// Only a body whose surface touches the pinned point's own sphere holds that depth: a plane through an edge beside a
			// pinned end says nothing of where the end lies.
			const auto pinnedShare = [this, &contact, pinnedA, pinnedB, a, b, t](const std::vector<glm::vec3>& points, const glm::vec3& at)
			{
				if (pinnedA == pinnedB || !(pinnedA ? contact.TouchesA : contact.TouchesB))
					return 0.0f;
				const size_t pinned = pinnedA ? a : b;
				const float pinnedDepth = glm::dot(points[pinned] - at, contact.Normal) - m_Radius;
				return (pinnedA ? 1.0f - t : t) * std::min(pinnedDepth, 0.0f);
			};
			// A squashed contact allows the depth its point lay at (Squash), so a cable pinched between two bodies stays where it lies.
			const float depth = glm::dot(point - surface, contact.Normal) - m_Radius - pinnedShare(m_Points, surface) + contact.Squash;
			// A contact a sticking run presses holds across the cable while its point lies within a radius of the surface: the load
			// path presses the body there even where the cable's own shape lifts a hair off it.
			const bool pressed = contact.Press > 0.0f && depth < m_Radius;
			if (depth >= 0.0f && !pressed)
				continue;
			if (depth < 0.0f)
			{
				contact.Touching = true;
				if (m_HeldBy[held] < 0)
					m_HeldBy[held] = static_cast<int32_t>(index);
			}
			// The push out, then the slide: the tangential motion over the substep against the surface's, held while it is under
			// friction times the push, else slowed by it.
			glm::vec3 correction = depth < 0.0f ? -depth * contact.Normal : glm::vec3(0.0f);
			// The depth the held point already had when the substep began (its surface then) is pushed out without velocity, so a
			// contact only stops the point's motion into the surface and never throws it off. Only while the point is in the surface
			// now: a pressed contact whose point lies out of it (lifted, or its body dropping away) pushes nothing, so it restores
			// nothing (the W70.4 physics review's finding 1: restored by its lift, into the surface, it threw the point off).
			const glm::vec3 surfaceBefore = surface - contact.SurfaceVelocity * step;
			const float depthBefore = glm::dot(m_Before[a] * (1.0f - t) + m_Before[b] * t - surfaceBefore, contact.Normal) - m_Radius
				- pinnedShare(m_Before, surfaceBefore) + contact.Squash;
			const glm::vec3 restore = depth < 0.0f && depthBefore < 0.0f ? std::min(-depthBefore, -depth) * contact.Normal : glm::vec3(0.0f);
			const glm::vec3 moved = (m_Points[a] - m_Before[a]) * (1.0f - t) + (m_Points[b] - m_Before[b]) * t + correction;
			const glm::vec3 relative = moved - contact.SurfaceVelocity * step;
			const glm::vec3 slide = relative - glm::dot(relative, contact.Normal) * contact.Normal;
			const float slideLength = glm::length(slide);
			const float hold = contact.Friction * std::max(-depth, 0.0f);
			const glm::vec3 link = m_Points[b] - m_Points[a];
			const glm::vec3 tangent = link - glm::dot(link, contact.Normal) * contact.Normal;
			const float tangentLength = glm::length(tangent);
			if (slideLength > 0.0f && contact.Press > 0.0f && tangentLength > MinDirectionLength)
			{
				// On a sticking run, Coulomb's cone of the load path's press: the contact's share of it, Press, holds the slide across
				// the cable by at most the impulse Friction Press over the substep, which moves the held point by that impulse times
				// its inverse mass (weight) and the substep. Along the cable the run's capstan decides, and the contact holds by the
				// cable's own push alone.
				const glm::vec3 lengthwise = tangent / tangentLength;
				const glm::vec3 slideAlong = glm::dot(slide, lengthwise) * lengthwise;
				const glm::vec3 slideAcross = slide - slideAlong;
				const float alongLength = glm::length(slideAlong);
				const float acrossLength = glm::length(slideAcross);
				const float acrossHold = hold + contact.Friction * contact.Press * weight * step * step;
				if (alongLength > 0.0f)
					correction -= alongLength <= hold ? slideAlong : slideAlong * (hold / alongLength);
				if (acrossLength > 0.0f)
					correction -= acrossLength <= acrossHold ? slideAcross : slideAcross * (acrossHold / acrossLength);
			}
			else if (slideLength > 0.0f)
				correction -= slideLength <= hold ? slide : slide * (hold / slideLength);
			const glm::vec3 moveA = (1.0f - lever) * m_InverseMasses[a] / weight * correction;
			const glm::vec3 moveB = lever * m_InverseMasses[b] / weight * correction;
			m_Points[a] += moveA;
			m_Points[b] += moveB;
			const glm::vec3 restoreA = (1.0f - lever) * m_InverseMasses[a] / weight * restore;
			const glm::vec3 restoreB = lever * m_InverseMasses[b] / weight * restore;
			m_Before[a] += restoreA;
			m_Before[b] += restoreB;
			// The surface holds the point, so a pinned neighbour takes none of it (the W70.2 review's finding 7).
			contact.Impulse -= (m_Masses[a] * (moveA - restoreA) + m_Masses[b] * (moveB - restoreB)) * inverseStep;
		}
	}

	glm::vec3 RopeCable::MeasureLinkPair(const RopeCable& a, uint32_t linkA, const RopeCable& b, uint32_t linkB, const glm::vec3& offset)
	{
		const glm::vec3 p0 = a.m_Points[linkA];
		const glm::vec3 p1 = a.m_Points[linkA + 1];
		const glm::vec3 q0 = b.m_Points[linkB] + offset;
		const glm::vec3 q1 = b.m_Points[linkB + 1] + offset;
		float s = 0.0f;
		float u = 0.0f;
		FindClosestOnLinks(p0, p1, q0, q1, s, u);
		return (p0 + (p1 - p0) * s) - (q0 + (q1 - q0) * u);
	}

	std::optional<RopeLinkTouch> RopeCable::SolveLinkPair(RopeCable& a, uint32_t linkA, RopeCable& b, uint32_t linkB, const glm::vec3& offset,
		const glm::vec3& side)
	{
		// The closest points of the two links (b's points in a's frame: offset added).
		const glm::vec3 p0 = a.m_Points[linkA];
		const glm::vec3 p1 = a.m_Points[linkA + 1];
		const glm::vec3 q0 = b.m_Points[linkB] + offset;
		const glm::vec3 q1 = b.m_Points[linkB + 1] + offset;
		float s = 0.0f;
		float u = 0.0f;
		FindClosestOnLinks(p0, p1, q0, q1, s, u);
		const glm::vec3 delta = (p0 + (p1 - p0) * s) - (q0 + (q1 - q0) * u);
		const float distance = glm::length(delta);
		const float reach = a.m_Radius + b.m_Radius;
		// The normal from b toward a and how far apart along it: the links' own while they keep the side they began the step
		// on; that side once their centrelines crossed (or met), pushed back from wherever they went.
		glm::vec3 normal(0.0f);
		float separation = distance;
		const float onSide = glm::dot(delta, side);
		if (onSide >= 0.0f && distance > MinDirectionLength)
			normal = delta / distance;
		else if (glm::dot(side, side) > 0.0f)
		{
			normal = side;
			separation = onSide;
		}
		else
			return std::nullopt;
		if (separation >= reach)
			return std::nullopt;

		const size_t a0 = linkA;
		const size_t a1 = linkA + 1;
		const size_t b0 = linkB;
		const size_t b1 = linkB + 1;
		const float wa0 = (1.0f - s) * (1.0f - s) * a.m_InverseMasses[a0];
		const float wa1 = s * s * a.m_InverseMasses[a1];
		const float wb0 = (1.0f - u) * (1.0f - u) * b.m_InverseMasses[b0];
		const float wb1 = u * u * b.m_InverseMasses[b1];
		const float weight = wa0 + wa1 + wb0 + wb1;
		if (weight == 0.0f)
			return std::nullopt;
		glm::vec3 push = (reach - separation) * normal;
		// Friction between the two cables over the substep.
		const glm::vec3 movedA = (a.m_Points[a0] - a.m_Before[a0]) * (1.0f - s) + (a.m_Points[a1] - a.m_Before[a1]) * s;
		const glm::vec3 movedB = (b.m_Points[b0] - b.m_Before[b0]) * (1.0f - u) + (b.m_Points[b1] - b.m_Before[b1]) * u;
		const glm::vec3 relative = movedA - movedB;
		const glm::vec3 slide = relative - glm::dot(relative, normal) * normal;
		const float slideLength = glm::length(slide);
		const float hold = std::sqrt(a.m_Friction * b.m_Friction) * (reach - separation);
		if (slideLength > 0.0f)
			push -= slideLength <= hold ? slide : slide * (hold / slideLength);
		const glm::vec3 lambda = push / weight;
		a.m_Points[a0] += (1.0f - s) * a.m_InverseMasses[a0] * lambda;
		a.m_Points[a1] += s * a.m_InverseMasses[a1] * lambda;
		b.m_Points[b0] -= (1.0f - u) * b.m_InverseMasses[b0] * lambda;
		b.m_Points[b1] -= u * b.m_InverseMasses[b1] * lambda;
		// Between two cables, the overlap the pair already had when the substep began (the same points of the two links, along
		// the same normal) is pushed out without velocity, as a body contact's is (the W70.4 physics review's finding 9): two
		// cables formed through each other part, never thrown. A cable's contacts with itself keep the push whole (the lead's
		// decision): restored there, a cable wound round a post or piled on a floor gained energy and sank (ADR 0094's record of
		// the review's physics fixes, part 2), while a coiled pile at rest keeps its settled energy under the push.
		const glm::vec3 pBefore = a.m_Before[a0] * (1.0f - s) + a.m_Before[a1] * s;
		const glm::vec3 qBefore = b.m_Before[b0] * (1.0f - u) + b.m_Before[b1] * u + offset;
		const float overlapBefore = reach - glm::dot(pBefore - qBefore, normal);
		if (&a != &b && overlapBefore > 0.0f)
		{
			const glm::vec3 restore = std::min(overlapBefore, reach - separation) * normal / weight;
			a.m_Before[a0] += (1.0f - s) * a.m_InverseMasses[a0] * restore;
			a.m_Before[a1] += s * a.m_InverseMasses[a1] * restore;
			b.m_Before[b0] -= (1.0f - u) * b.m_InverseMasses[b0] * restore;
			b.m_Before[b1] -= u * b.m_InverseMasses[b1] * restore;
		}
		return RopeLinkTouch{ .AlongA = s, .AlongB = u, .Normal = normal };
	}

	void RopeCable::FinishSubstep()
	{
		// After the rope contacts moved the points: each point's velocity over the substep.
		const float inverseStep = 1.0f / m_Substep;
		const float total = m_FromStart.back();
		for (size_t point = 0; point < m_Points.size(); ++point)
		{
			m_Velocities[point] = (m_Points[point] - m_Before[point]) * inverseStep;
			if (m_RingDecay > 0.0f && m_InverseMasses[point] != 0.0f)
			{
				// A damper between the point and the line between the ends' motions: what it takes from the point a slack cable's ends
				// take, each by its share of the line at the point, so it neither makes momentum nor adds energy (a taut cable gives its
				// ends its weight and drag only, decision 3D, so its ends take none of it).
				const float along = m_FromStart[point] / total;
				const glm::vec3 line = m_StartVelocity + (m_EndVelocity - m_StartVelocity) * along;
				const glm::vec3 change = (m_Velocities[point] - line) * m_RingDecay;
				m_Velocities[point] -= change;
				m_StartDecay += (1.0f - along) * m_Masses[point] * change;
				m_EndDecay += along * m_Masses[point] * change;
			}
		}
	}

	RopeCableStepResult RopeCable::EndStep()
	{
		const size_t count = m_Points.size();
		RopeCableStepResult result;

		// The mass each contact held (each held point once, for the first contact that pressed it).
		float heldMass = 0.0f;
		for (size_t point = 0; point < count; ++point)
		{
			const int32_t by = m_HeldBy[point];
			if (by < 0 || static_cast<size_t>(by) >= m_Contacts.size())
				continue;
			m_Contacts[static_cast<size_t>(by)].Held += m_Masses[point];
			heldMass += m_Masses[point];
		}
		// What the ends take. Taut: half the cable's weight and drag each, the load path carrying the line's mean tension, less
		// the weight of the points its contacts held (a cable lying across a beam or a skid: the surface takes that part, never
		// the ends as well; the W70.2 review's finding 7). The contacts' impulses are no measure of it: where the cable bends
		// round a body they also carry its tension's press, which the load path's run gives that body.
		result.Taut = m_Input.Taut && m_Input.Start.Pinned && m_Input.End.Pinned;
		if (result.Taut)
		{
			const glm::vec3 weight = m_Settings.MassPerMetre * m_Length * m_Input.Gravity * m_Input.DeltaTime;
			const glm::vec3 supported = heldMass * m_Input.Gravity * m_Input.DeltaTime;
			m_StartImpulse = 0.5f * (weight + m_DragMomentum - supported);
			m_EndImpulse = m_StartImpulse;
		}
		// Slack or free: the cable's weight, drag and inertia as its corrections gave them, never more than its weight and drag
		// over the step.
		const float gravity = glm::length(m_Input.Gravity);
		const float bound = m_Settings.MassPerMetre * m_Length * gravity * m_Input.DeltaTime + m_DragImpulse;
		const auto limit = [bound](glm::vec3 impulse)
		{
			const float length = glm::length(impulse);
			if (length > bound && length > 0.0f)
				impulse *= bound / length;
			return impulse;
		};
		// A slack cable's ends also take what its ring's decay took from its points (a taut cable's inertia is never its ends').
		const glm::vec3 startDecay = result.Taut ? glm::vec3(0.0f) : m_StartDecay;
		const glm::vec3 endDecay = result.Taut ? glm::vec3(0.0f) : m_EndDecay;
		result.StartImpulse = m_Input.Start.Pinned ? limit(m_StartImpulse) + startDecay : glm::vec3(0.0f);
		result.EndImpulse = m_Input.End.Pinned ? limit(m_EndImpulse) + endDecay : glm::vec3(0.0f);
		// Where each contact's held point ended, from its plane at the step's end.
		for (RopeBodyContact& contact : m_Contacts)
			MeasureContact(contact, m_Input.DeltaTime);
		m_Contacts = {};
		return result;
	}

	void RopeCable::MeasureContact(RopeBodyContact& contact, float elapsed) const
	{
		const size_t a = contact.Link;
		const size_t b = contact.Link + 1;
		if (b >= m_Points.size())
			return;
		const glm::vec3 surface = contact.Point + contact.SurfaceVelocity * elapsed;
		if (!contact.AtPoint)
			contact.Along = FindNearestAlong(m_Points[a], m_Points[b], surface);
		const glm::vec3 point = m_Points[a] * (1.0f - contact.Along) + m_Points[b] * contact.Along;
		contact.Gap = glm::dot(point - surface, contact.Normal) - m_Radius;
	}

	void RopeCable::MeasureContacts(std::span<RopeBodyContact> contacts, float elapsed) const
	{
		for (RopeBodyContact& contact : contacts)
		{
			MeasureContact(contact, elapsed);
			contact.Touching = contact.Gap < 0.0f;
		}
	}

	RopeCableStepResult RopeCable::Step(const RopeCableStepInput& input, const PhysicsRopeSettings& settings, std::span<RopeBodyContact> contacts)
	{
		if (m_Points.size() < 2 || input.DeltaTime <= 0.0f)
		{
			Hold();
			return {};
		}
		BeginStep(input, settings, contacts);
		for (uint32_t substep = 0; substep < RopeSubsteps; ++substep)
		{
			Substep(substep);
			FinishSubstep();
		}
		return EndStep();
	}

	void RopeCable::AppendState(std::vector<std::byte>& bytes) const
	{
		AppendRopeHashValue(bytes, std::bit_cast<uint64_t>(m_Anchor.x));
		AppendRopeHashValue(bytes, std::bit_cast<uint64_t>(m_Anchor.y));
		AppendRopeHashValue(bytes, std::bit_cast<uint64_t>(m_Anchor.z));
		AppendRopeHashValue(bytes, static_cast<uint32_t>(m_Points.size()));
		for (size_t point = 0; point < m_Points.size(); ++point)
		{
			AppendVector(bytes, m_Points[point]);
			AppendVector(bytes, m_Previous[point]);
			AppendVector(bytes, m_Velocities[point]);
			AppendVector(bytes, m_Air[point]);
		}
		AppendRopeHashValue(bytes, std::bit_cast<uint32_t>(m_Length));
		AppendRopeHashValue(bytes, std::bit_cast<uint32_t>(m_Spacing));
		AppendRopeHashValue(bytes, std::bit_cast<uint32_t>(m_FirstMaterial));
		AppendRopeHashValue(bytes, std::bit_cast<uint32_t>(m_Growth));
	}

}
