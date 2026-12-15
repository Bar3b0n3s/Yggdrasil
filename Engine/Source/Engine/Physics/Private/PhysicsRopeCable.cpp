#include "EnginePCH.h"
#include "Engine/Physics/Private/PhysicsRopeCable.h"

#include "Engine/Core/Assert.h"
#include "Engine/Core/DetMath.h"

#include <algorithm>
#include <bit>
#include <cmath>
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

		[[nodiscard]] glm::dvec3 GetDown(const glm::vec3& gravity)
		{
			const double length = std::sqrt(static_cast<double>(gravity.x) * gravity.x + static_cast<double>(gravity.y) * gravity.y
				+ static_cast<double>(gravity.z) * gravity.z);
			if (length <= 0.0 || !std::isfinite(length))
				return glm::dvec3(0.0, -1.0, 0.0);
			return glm::dvec3(gravity) / length;
		}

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
		m_Spacing = std::max(settings.SegmentLength, settings.Length / static_cast<float>(MaxRopePoints - 1));

		std::vector<glm::dvec3> world;
		if (points.size() >= 2)
		{
			world.assign(points.begin(), points.end());
			m_FirstMaterial = m_Length - static_cast<float>(world.size() - 2) * m_Spacing;
		}
		else
		{
			const uint32_t links = std::clamp(static_cast<uint32_t>(std::floor(static_cast<double>(m_Length) / m_Spacing + 0.5)), 1u, MaxRopePoints - 1);
			m_FirstMaterial = m_Length - static_cast<float>(links - 1) * m_Spacing;
			std::vector<double> arcs(links + 1, 0.0);
			for (uint32_t point = 1; point <= links; ++point)
				arcs[point] = static_cast<double>(m_FirstMaterial) + static_cast<double>(point - 1) * m_Spacing;
			arcs.back() = m_Length;
			world.resize(arcs.size());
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
		FitFirstLink();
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
		float length = 0.0f;
		for (size_t point = 0; point + 1 < m_Points.size(); ++point)
			length += glm::length(m_Points[point + 1] - m_Points[point]);
		return length;
	}

	RopeCableStepResult RopeCable::Step(const RopeCableStepInput& input, const PhysicsRopeSettings& settings)
	{
		const size_t count = m_Points.size();
		ENGINE_CORE_ASSERT(count >= 2, "RopeCable::Step: a cable has two points or more");
		RopeCableStepResult result;
		m_Previous = m_Points;
		if (count < 2 || input.DeltaTime <= 0.0f)
			return result;

		const float substep = input.DeltaTime / static_cast<float>(RopeSubsteps);
		const bool startPinned = input.Start.Pinned;
		const bool endPinned = input.End.Pinned;
		const size_t last = count - 1;

		// The cable's length along its pinned ends: the material at the load path's strain, never shorter than the path, so a
		// taut cable lies along it (the attachments' reaches). Its links' rest lengths are that unstretched by the strain: a taut
		// cable carries the load path's tension in its links, which holds it straight and lets it ring as a string does.
		float rest = m_Length;
		float strain = 0.0f;
		if (startPinned && endPinned && input.PathLength > 0.0f)
		{
			strain = std::max(input.Tension, 0.0f) / settings.Stiffness;
			rest = std::max(m_Length * (1.0f + strain), input.PathLength);
		}
		const float scale = rest / m_Length;

		std::vector<float> restLengths(last);
		std::vector<float> linkLengths(last);
		std::vector<float> masses(count, 0.0f);
		std::vector<float> inverseMasses(count, 0.0f);
		for (size_t link = 0; link < last; ++link)
		{
			const float material = link == 0 ? m_FirstMaterial : m_Spacing;
			restLengths[link] = material * scale;
			linkLengths[link] = restLengths[link] / (1.0f + strain);
			const float half = 0.5f * material * settings.MassPerMetre;
			masses[link] += half;
			masses[link + 1] += half;
		}
		for (size_t point = 0; point < count; ++point)
		{
			const bool pinned = (point == 0 && startPinned) || (point == last && endPinned);
			inverseMasses[point] = pinned || masses[point] <= 0.0f ? 0.0f : 1.0f / masses[point];
		}
		// The long-range attachments' reaches: each point's rest distance along the cable from each end.
		std::vector<float> fromStart(count, 0.0f);
		for (size_t point = 1; point < count; ++point)
			fromStart[point] = fromStart[point - 1] + restLengths[point - 1];
		const float total = fromStart[last];

		const float dragFactor = settings.MassPerMetre > 0.0f ? RopeAirDensity * settings.DragCoefficient * settings.Radius / settings.MassPerMetre : 0.0f;
		const float bendFactor = settings.BendStiffness > 0.0f
			? 1.0f - DetMath::Pow(1.0f - std::min(settings.BendStiffness, 1.0f), 1.0f / static_cast<float>(RopeSubsteps))
			: 0.0f;
		const float inverseStep = 1.0f / substep;
		// A taut cable rings as a string between its ends: its points' motion apart from the line between the ends' motions
		// decays at Damping times the string's fundamental, pi sqrt(T / mu) / L (a rope's internal friction; air alone would
		// leave a cable between two still ends ringing for minutes).
		float ringDecay = 0.0f;
		glm::vec3 startVelocity(0.0f);
		glm::vec3 endVelocity(0.0f);
		if (input.Taut && startPinned && endPinned && input.Tension > 0.0f && settings.Damping > 0.0f)
		{
			const float fundamental = std::numbers::pi_v<float> * std::sqrt(input.Tension / settings.MassPerMetre) / rest;
			ringDecay = 1.0f - DetMath::Exp(-settings.Damping * fundamental * substep);
			startVelocity = glm::vec3((input.Start.To - input.Start.From) / static_cast<double>(input.DeltaTime));
			endVelocity = glm::vec3((input.End.To - input.End.From) / static_cast<double>(input.DeltaTime));
		}

		glm::vec3 startImpulse(0.0f);
		glm::vec3 endImpulse(0.0f);
		float dragImpulse = 0.0f;
		glm::vec3 dragMomentum(0.0f);
		std::vector<glm::vec3> before(count);
		// What a correction of `point` by `move` gives a pinned neighbour (its reaction), into `impulse`.
		const auto react = [&masses, inverseStep](glm::vec3& impulse, size_t point, const glm::vec3& move)
		{
			impulse -= masses[point] * move * inverseStep;
		};

		for (uint32_t step = 0; step < RopeSubsteps; ++step)
		{
			const double along = static_cast<double>(step + 1) / static_cast<double>(RopeSubsteps);
			before = m_Points;
			if (startPinned)
				m_Points[0] = ToLocal(input.Start.From + (input.Start.To - input.Start.From) * along);
			if (endPinned)
				m_Points[last] = ToLocal(input.End.From + (input.End.To - input.End.From) * along);

			// Gravity, the air's drag across the cable, and the predicted positions.
			for (size_t point = 0; point < count; ++point)
			{
				if (inverseMasses[point] == 0.0f)
					continue;
				glm::vec3& velocity = m_Velocities[point];
				velocity += input.Gravity * substep;
				if (dragFactor > 0.0f)
				{
					const glm::vec3 along3 = m_Points[std::min(point + 1, last)] - m_Points[point > 0 ? point - 1 : 0];
					const float alongLength = glm::length(along3);
					const glm::vec3 tangent = alongLength > MinDirectionLength ? along3 / alongLength : glm::vec3(0.0f);
					const glm::vec3 relative = velocity - m_Air[point];
					const glm::vec3 across = relative - glm::dot(relative, tangent) * tangent;
					const float speed = glm::length(across);
					const glm::vec3 slowed = across / (1.0f + dragFactor * speed * substep);
					velocity += slowed - across;
					dragImpulse += masses[point] * glm::length(slowed - across);
					dragMomentum += masses[point] * (slowed - across);
				}
				m_Points[point] += velocity * substep;
			}

			// The links, start to end, each softened by its compliance l / EA (XPBD, its multiplier reset each substep). A cable
			// pulls and never pushes: a link shorter than its rest length is left alone, so a slack cable folds.
			for (size_t link = 0; link < last; ++link)
			{
				const size_t a = link;
				const size_t b = link + 1;
				const float weight = inverseMasses[a] + inverseMasses[b];
				if (weight == 0.0f)
					continue;
				const glm::vec3 delta = m_Points[b] - m_Points[a];
				const float length = glm::length(delta);
				if (length <= linkLengths[link] || length <= MinDirectionLength)
					continue;
				const float compliance = linkLengths[link] / settings.Stiffness * inverseStep * inverseStep;
				const float lambda = -(length - linkLengths[link]) / (weight + compliance);
				const glm::vec3 direction = delta / length;
				const glm::vec3 moveA = -inverseMasses[a] * lambda * direction;
				const glm::vec3 moveB = inverseMasses[b] * lambda * direction;
				m_Points[a] += moveA;
				m_Points[b] += moveB;
				if (inverseMasses[a] == 0.0f)
					react(a == 0 ? startImpulse : endImpulse, b, moveB);
				if (inverseMasses[b] == 0.0f)
					react(b == last ? endImpulse : startImpulse, a, moveA);
			}

			// Bending: each point moved toward the midpoint of its neighbours and they toward it (C = x - (x_a + x_b) / 2, its
			// gradients 1 and -1/2, so momentum is kept), by bendFactor of the full projection; a pinned neighbour takes the
			// reaction of what the others moved.
			if (bendFactor > 0.0f)
			{
				for (size_t point = 1; point < last; ++point)
				{
					const size_t a = point - 1;
					const size_t b = point + 1;
					const float weight = inverseMasses[point] + 0.25f * (inverseMasses[a] + inverseMasses[b]);
					if (weight == 0.0f)
						continue;
					const glm::vec3 bend = m_Points[point] - 0.5f * (m_Points[a] + m_Points[b]);
					if (glm::length(bend) <= MinDirectionLength)
						continue;
					const glm::vec3 scaled = bend * (bendFactor / weight);
					const glm::vec3 movePoint = -inverseMasses[point] * scaled;
					const glm::vec3 moveA = 0.5f * inverseMasses[a] * scaled;
					const glm::vec3 moveB = 0.5f * inverseMasses[b] * scaled;
					m_Points[point] += movePoint;
					m_Points[a] += moveA;
					m_Points[b] += moveB;
					const bool pinnedA = inverseMasses[a] == 0.0f;
					const bool pinnedB = inverseMasses[b] == 0.0f;
					if (!pinnedA && !pinnedB)
						continue;
					glm::vec3 reaction(0.0f);
					react(reaction, point, movePoint);
					if (!pinnedA)
						react(reaction, a, moveA);
					if (!pinnedB)
						react(reaction, b, moveB);
					const float share = pinnedA && pinnedB ? 0.5f : 1.0f;
					if (pinnedA)
						(a == 0 ? startImpulse : endImpulse) += share * reaction;
					if (pinnedB)
						(b == last ? endImpulse : startImpulse) += share * reaction;
				}
			}

			// The long-range attachments: no point farther from a pinned end than its rest distance along the cable.
			const auto attach = [this, &inverseMasses, &react](size_t pinned, size_t point, float reach, glm::vec3& impulse)
			{
				if (inverseMasses[point] == 0.0f)
					return;
				const glm::vec3 delta = m_Points[point] - m_Points[pinned];
				const float length = glm::length(delta);
				if (length <= reach || length <= MinDirectionLength)
					return;
				const glm::vec3 move = -(length - reach) * (delta / length);
				m_Points[point] += move;
				react(impulse, point, move);
			};
			if (startPinned)
			{
				for (size_t point = 1; point < count; ++point)
					attach(0, point, fromStart[point], startImpulse);
			}
			if (endPinned)
			{
				for (size_t point = last; point-- > 0;)
					attach(last, point, (total - fromStart[point]) + EndReachSlack * total, endImpulse);
			}

			for (size_t point = 0; point < count; ++point)
			{
				m_Velocities[point] = (m_Points[point] - before[point]) * inverseStep;
				if (ringDecay > 0.0f && inverseMasses[point] != 0.0f)
				{
					const glm::vec3 line = startVelocity + (endVelocity - startVelocity) * (fromStart[point] / total);
					m_Velocities[point] -= (m_Velocities[point] - line) * ringDecay;
				}
			}
		}

		// What the ends take. Taut: half the cable's weight and drag each, the load path carrying the line's mean tension.
		if (input.Taut && startPinned && endPinned)
		{
			startImpulse = 0.5f * (settings.MassPerMetre * m_Length * input.Gravity * input.DeltaTime + dragMomentum);
			endImpulse = startImpulse;
		}
		// Slack or free: the cable's weight, drag and inertia as its corrections gave them, never more than its weight and drag
		// over the step.
		const float gravity = glm::length(input.Gravity);
		const float bound = settings.MassPerMetre * m_Length * gravity * input.DeltaTime + dragImpulse;
		const auto limit = [bound](glm::vec3& impulse)
		{
			const float length = glm::length(impulse);
			if (length > bound && length > 0.0f)
				impulse *= bound / length;
		};
		limit(startImpulse);
		limit(endImpulse);
		result.StartImpulse = startPinned ? startImpulse : glm::vec3(0.0f);
		result.EndImpulse = endPinned ? endImpulse : glm::vec3(0.0f);
		for (size_t point = 0; point < count; ++point)
		{
			if (inverseMasses[point] != 0.0f)
				result.MaxSpeed = std::max(result.MaxSpeed, glm::length(m_Velocities[point]));
		}
		return result;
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
	}

}
