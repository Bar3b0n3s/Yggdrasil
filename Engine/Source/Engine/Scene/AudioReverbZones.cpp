#include "EnginePCH.h"
#include "Engine/Scene/AudioReverbZones.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <vector>

// Scene is a simulation-path module (§4.12): arithmetic and sqrt only, no CRT transcendental function.

namespace Engine {

	namespace {

		float ClampUnit(float value)
		{
			if (!std::isfinite(value))
				return 0.0f;
			return std::clamp(value, 0.0f, 1.0f);
		}

		bool IsFinite(const glm::vec3& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		}

		// The weight of a point `depth` metres inside a surface (negative outside) with a fade of `blend` metres.
		float WeightAtDepth(double depth, float blend)
		{
			if (depth < 0.0)
				return 0.0f;
			if (!(blend > 0.0f))
				return 1.0f;
			return static_cast<float>(std::min(1.0, depth / static_cast<double>(blend)));
		}

	}

	AudioReverbSettings GetAudioReverbPreset(AudioReverbPreset preset)
	{
		// Decision 3F's starting values (RoomSize, Damping, Width, Wet).
		switch (preset)
		{
			case AudioReverbPreset::Custom:     return AudioReverbSettings{};
			case AudioReverbPreset::OpenAir:    return AudioReverbSettings{ .RoomSize = 0.2f, .Damping = 0.8f, .Width = 1.0f, .Wet = 0.05f };
			case AudioReverbPreset::Cave:       return AudioReverbSettings{ .RoomSize = 0.9f, .Damping = 0.2f, .Width = 1.0f, .Wet = 0.45f };
			case AudioReverbPreset::Hall:       return AudioReverbSettings{ .RoomSize = 0.8f, .Damping = 0.3f, .Width = 1.0f, .Wet = 0.3f };
			case AudioReverbPreset::Room:       return AudioReverbSettings{ .RoomSize = 0.4f, .Damping = 0.5f, .Width = 1.0f, .Wet = 0.2f };
			case AudioReverbPreset::Underwater: return AudioReverbSettings{ .RoomSize = 0.5f, .Damping = 0.9f, .Width = 0.5f, .Wet = 0.35f };
		}
		return AudioReverbSettings{};
	}

	AudioReverbSettings GetAudioReverbZoneSettings(const AudioReverbZoneComponent& zone)
	{
		if (zone.Preset != AudioReverbPreset::Custom)
			return GetAudioReverbPreset(zone.Preset);
		return AudioReverbSettings{ .RoomSize = ClampUnit(zone.RoomSize),
			.Damping = ClampUnit(zone.Damping),
			.Width = ClampUnit(zone.Width),
			.Wet = ClampUnit(zone.Wet) };
	}

	float ComputeAudioReverbZoneWeight(const AudioReverbZoneComponent& zone, const glm::mat4& world, const glm::vec3& position)
	{
		if (!IsFinite(position) || !IsFinite(glm::vec3(world[3])) || !std::isfinite(zone.BlendDistance))
			return 0.0f;
		const glm::dvec3 offset = glm::dvec3(position) - glm::dvec3(world[3]);
		const float blend = std::max(zone.BlendDistance, 0.0f);
		// The zone's axes and their scales (the lengths of the world matrix's columns).
		const std::array<glm::dvec3, 3> axes{ glm::dvec3(world[0]), glm::dvec3(world[1]), glm::dvec3(world[2]) };
		std::array<double, 3> scales{};
		for (size_t axis = 0; axis < axes.size(); ++axis)
		{
			scales[axis] = std::sqrt(glm::dot(axes[axis], axes[axis]));
			if (!std::isfinite(scales[axis]) || scales[axis] <= 0.0)
				return 0.0f;
		}

		if (zone.Shape == AudioZoneShape::Sphere)
		{
			if (!std::isfinite(zone.Radius))
				return 0.0f;
			const double radius = static_cast<double>(std::max(zone.Radius, 0.0f)) * std::max({ scales[0], scales[1], scales[2] });
			const double distance = std::sqrt(glm::dot(offset, offset));
			return WeightAtDepth(radius - distance, blend);
		}

		// A box: the depth inside is the smallest distance to a face, negative outside any slab.
		double depth = std::numeric_limits<double>::infinity();
		for (size_t axis = 0; axis < 3; ++axis)
		{
			const float halfExtent = zone.HalfExtents[static_cast<glm::length_t>(axis)];
			if (!std::isfinite(halfExtent))
				return 0.0f;
			const double along = glm::dot(offset, axes[axis]) / scales[axis];
			const double extent = static_cast<double>(std::max(halfExtent, 0.0f)) * scales[axis];
			depth = std::min(depth, extent - std::abs(along));
		}
		return WeightAtDepth(depth, blend);
	}

	AudioReverbBlend BlendAudioReverbZones(std::span<const AudioReverbZoneSample> zones, const AudioReverbSettings& previous)
	{
		// The highest priority first; std::stable_sort keeps the canonical order among equal priorities.
		std::vector<size_t> order(zones.size());
		std::iota(order.begin(), order.end(), size_t{ 0 });
		std::ranges::stable_sort(order, [&zones](size_t left, size_t right)
		{
			return zones[left].Priority > zones[right].Priority;
		});

		AudioReverbBlend blend;
		double remaining = 1.0;
		double claimed = 0.0;
		double wet = 0.0;
		double roomSize = 0.0;
		double damping = 0.0;
		double width = 0.0;
		for (const size_t index : order)
		{
			const AudioReverbZoneSample& zone = zones[index];
			if (!(zone.Weight > 0.0f))
				continue;
			blend.Zones.push_back(AudioZoneWeight{ .Entity = zone.Entity, .Weight = zone.Weight });
			const double share = static_cast<double>(std::min(zone.Weight, 1.0f)) * remaining;
			remaining -= share;
			claimed += share;
			wet += share * static_cast<double>(zone.Settings.Wet);
			roomSize += share * static_cast<double>(zone.Settings.RoomSize);
			damping += share * static_cast<double>(zone.Settings.Damping);
			width += share * static_cast<double>(zone.Settings.Width);
		}
		if (!(claimed > 0.0))
		{
			blend.Settings = previous;
			blend.Settings.Wet = 0.0f;
			return blend;
		}
		blend.Settings = AudioReverbSettings{ .RoomSize = std::clamp(static_cast<float>(roomSize / claimed), 0.0f, 1.0f),
			.Damping = std::clamp(static_cast<float>(damping / claimed), 0.0f, 1.0f),
			.Width = std::clamp(static_cast<float>(width / claimed), 0.0f, 1.0f),
			.Wet = std::clamp(static_cast<float>(wet), 0.0f, 1.0f) };
		return blend;
	}

}
