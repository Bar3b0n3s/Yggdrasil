#include "EditorPCH.h"
#include "Editor/Icons.h"

#include "Engine/AssetPipeline/Importers/GraphImporter.h"

#include <array>
#include <cmath>
#include <numbers>
#include <vector>

namespace Engine {

	namespace {

		struct EditorIconSegment
		{
			glm::vec2 From = glm::vec2(0.0f);
			glm::vec2 To = glm::vec2(0.0f);
		};

	}

	namespace Utils {

		static std::vector<EditorIconSegment> EditorIconSegments(EditorIcon icon)
		{
			std::vector<EditorIconSegment> segments;
			const auto path = [&segments](std::initializer_list<glm::vec2> points)
			{
				if (points.size() < 2)
					return;
				for (auto current = points.begin() + 1; current != points.end(); ++current)
					segments.push_back({ *(current - 1), *current });
			};
			const auto circle = [&segments](const glm::vec2& center, float radius)
			{
				constexpr int Steps = 24;
				for (int step = 0; step < Steps; ++step)
				{
					const float a = static_cast<float>(step) * 2.0f * std::numbers::pi_v<float> / Steps;
					const float b = static_cast<float>(step + 1) * 2.0f * std::numbers::pi_v<float> / Steps;
					segments.push_back({ center + radius * glm::vec2(std::cos(a), std::sin(a)), center + radius * glm::vec2(std::cos(b), std::sin(b)) });
				}
			};
			switch (icon)
			{
				case EditorIcon::Folder:
					path({ { 0.1f, 0.8f }, { 0.1f, 0.2f }, { 0.4f, 0.2f }, { 0.5f, 0.32f }, { 0.9f, 0.32f }, { 0.9f, 0.8f }, { 0.1f, 0.8f }, { 0.2f, 0.45f }, { 0.9f, 0.45f } });
					break;
				case EditorIcon::Scene:
					path({ { 0.1f, 0.8f }, { 0.1f, 0.2f }, { 0.9f, 0.2f }, { 0.9f, 0.8f }, { 0.1f, 0.8f }, { 0.35f, 0.45f }, { 0.55f, 0.68f }, { 0.72f, 0.48f }, { 0.9f, 0.8f } });
					circle({ 0.7f, 0.35f }, 0.06f);
					break;
				case EditorIcon::Prefab:
				case EditorIcon::Mesh:
					path({ { 0.5f, 0.1f }, { 0.85f, 0.3f }, { 0.85f, 0.7f }, { 0.5f, 0.9f }, { 0.15f, 0.7f }, { 0.15f, 0.3f }, { 0.5f, 0.1f } });
					path({ { 0.15f, 0.3f }, { 0.5f, 0.5f }, { 0.85f, 0.3f } });
					path({ { 0.5f, 0.5f }, { 0.5f, 0.9f } });
					if (icon == EditorIcon::Prefab)
						circle({ 0.5f, 0.3f }, 0.08f);
					break;
				case EditorIcon::Material:
					circle({ 0.5f, 0.5f }, 0.36f);
					path({ { 0.3f, 0.72f }, { 0.7f, 0.28f } });
					path({ { 0.43f, 0.81f }, { 0.79f, 0.4f } });
					break;
				case EditorIcon::Texture:
					path({ { 0.15f, 0.15f }, { 0.85f, 0.15f }, { 0.85f, 0.85f }, { 0.15f, 0.85f }, { 0.15f, 0.15f } });
					path({ { 0.15f, 0.5f }, { 0.85f, 0.5f } });
					path({ { 0.5f, 0.15f }, { 0.5f, 0.85f } });
					path({ { 0.15f, 0.15f }, { 0.5f, 0.5f }, { 0.85f, 0.85f } });
					break;
				case EditorIcon::Environment:
					circle({ 0.5f, 0.5f }, 0.37f);
					path({ { 0.13f, 0.5f }, { 0.87f, 0.5f } });
					path({ { 0.5f, 0.13f }, { 0.32f, 0.5f }, { 0.5f, 0.87f }, { 0.68f, 0.5f }, { 0.5f, 0.13f } });
					break;
				case EditorIcon::Audio:
					path({ { 0.13f, 0.38f }, { 0.33f, 0.38f }, { 0.56f, 0.18f }, { 0.56f, 0.82f }, { 0.33f, 0.62f }, { 0.13f, 0.62f }, { 0.13f, 0.38f } });
					path({ { 0.68f, 0.32f }, { 0.77f, 0.5f }, { 0.68f, 0.68f } });
					path({ { 0.8f, 0.2f }, { 0.92f, 0.5f }, { 0.8f, 0.8f } });
					break;
				case EditorIcon::Script:
					path({ { 0.33f, 0.28f }, { 0.12f, 0.5f }, { 0.33f, 0.72f } });
					path({ { 0.67f, 0.28f }, { 0.88f, 0.5f }, { 0.67f, 0.72f } });
					path({ { 0.59f, 0.15f }, { 0.41f, 0.85f } });
					break;
				case EditorIcon::Font:
					path({ { 0.17f, 0.83f }, { 0.5f, 0.17f }, { 0.83f, 0.83f } });
					path({ { 0.3f, 0.59f }, { 0.7f, 0.59f } });
					break;
				case EditorIcon::Replay:
					circle({ 0.5f, 0.5f }, 0.35f);
					path({ { 0.41f, 0.31f }, { 0.7f, 0.5f }, { 0.41f, 0.69f }, { 0.41f, 0.31f } });
					break;
				case EditorIcon::SpriteSheet:
					// A texture cut into a three by three grid of frames, one frame marked.
					path({ { 0.15f, 0.15f }, { 0.85f, 0.15f }, { 0.85f, 0.85f }, { 0.15f, 0.85f }, { 0.15f, 0.15f } });
					path({ { 0.38f, 0.15f }, { 0.38f, 0.85f } });
					path({ { 0.62f, 0.15f }, { 0.62f, 0.85f } });
					path({ { 0.15f, 0.38f }, { 0.85f, 0.38f } });
					path({ { 0.15f, 0.62f }, { 0.85f, 0.62f } });
					path({ { 0.15f, 0.15f }, { 0.38f, 0.38f } });
					break;
				case EditorIcon::Tilemap:
					// The ground of a tile map: a staircase of cells rising to the right, each step's cell outlined.
					path({ { 0.1f, 0.85f }, { 0.9f, 0.85f }, { 0.9f, 0.15f }, { 0.63f, 0.15f }, { 0.63f, 0.38f }, { 0.37f, 0.38f }, { 0.37f, 0.62f },
						{ 0.1f, 0.62f }, { 0.1f, 0.85f } });
					path({ { 0.37f, 0.62f }, { 0.37f, 0.85f } });
					path({ { 0.63f, 0.38f }, { 0.63f, 0.85f } });
					path({ { 0.37f, 0.62f }, { 0.9f, 0.62f } });
					path({ { 0.63f, 0.38f }, { 0.9f, 0.38f } });
					break;
				case EditorIcon::StringTable:
					// A page of three text lines, and a speech bubble at its lower right: localized strings.
					path({ { 0.15f, 0.12f }, { 0.62f, 0.12f }, { 0.62f, 0.5f } });
					path({ { 0.15f, 0.12f }, { 0.15f, 0.88f }, { 0.45f, 0.88f } });
					path({ { 0.25f, 0.27f }, { 0.52f, 0.27f } });
					path({ { 0.25f, 0.42f }, { 0.52f, 0.42f } });
					path({ { 0.25f, 0.57f }, { 0.4f, 0.57f } });
					path({ { 0.5f, 0.55f }, { 0.88f, 0.55f }, { 0.88f, 0.78f }, { 0.68f, 0.78f }, { 0.58f, 0.9f }, { 0.6f, 0.78f }, { 0.5f, 0.78f }, { 0.5f, 0.55f } });
					break;
				case EditorIcon::Skeleton:
					// A chain of three bones from a root joint, branching at the second joint.
					circle({ 0.25f, 0.8f }, 0.07f);
					path({ { 0.3f, 0.75f }, { 0.5f, 0.5f } });
					circle({ 0.5f, 0.5f }, 0.06f);
					path({ { 0.54f, 0.45f }, { 0.75f, 0.2f } });
					path({ { 0.55f, 0.52f }, { 0.85f, 0.6f } });
					circle({ 0.78f, 0.17f }, 0.05f);
					break;
				case EditorIcon::AnimationClip:
					// A keyed curve over a timeline: the axis, the curve and its three keys.
					path({ { 0.12f, 0.85f }, { 0.88f, 0.85f } });
					path({ { 0.15f, 0.65f }, { 0.32f, 0.3f }, { 0.5f, 0.5f }, { 0.68f, 0.7f }, { 0.85f, 0.25f } });
					circle({ 0.15f, 0.65f }, 0.04f);
					circle({ 0.5f, 0.5f }, 0.04f);
					circle({ 0.85f, 0.25f }, 0.04f);
					break;
				case EditorIcon::Graph:
					// Two nodes, the upper left one's output linked to the lower right one's input.
					path({ { 0.1f, 0.15f }, { 0.42f, 0.15f }, { 0.42f, 0.45f }, { 0.1f, 0.45f }, { 0.1f, 0.15f } });
					path({ { 0.58f, 0.55f }, { 0.9f, 0.55f }, { 0.9f, 0.85f }, { 0.58f, 0.85f }, { 0.58f, 0.55f } });
					path({ { 0.42f, 0.3f }, { 0.5f, 0.3f }, { 0.5f, 0.7f }, { 0.58f, 0.7f } });
					circle({ 0.42f, 0.3f }, 0.035f);
					circle({ 0.58f, 0.7f }, 0.035f);
					break;
				case EditorIcon::IrradianceVolume:
					// A box with a probe sphere at four of its grid points: a baked irradiance volume.
					path({ { 0.15f, 0.15f }, { 0.85f, 0.15f }, { 0.85f, 0.85f }, { 0.15f, 0.85f }, { 0.15f, 0.15f } });
					circle({ 0.35f, 0.35f }, 0.08f);
					circle({ 0.65f, 0.35f }, 0.08f);
					circle({ 0.35f, 0.65f }, 0.08f);
					circle({ 0.65f, 0.65f }, 0.08f);
					break;
				case EditorIcon::Lut:
					// A cube seen at a corner, its front face cut into a two by two grid of cells: a 3D lookup table.
					path({ { 0.15f, 0.35f }, { 0.65f, 0.35f }, { 0.65f, 0.85f }, { 0.15f, 0.85f }, { 0.15f, 0.35f } });
					path({ { 0.15f, 0.35f }, { 0.35f, 0.15f }, { 0.85f, 0.15f }, { 0.65f, 0.35f } });
					path({ { 0.85f, 0.15f }, { 0.85f, 0.65f }, { 0.65f, 0.85f } });
					path({ { 0.4f, 0.35f }, { 0.4f, 0.85f } });
					path({ { 0.15f, 0.6f }, { 0.65f, 0.6f } });
					break;
				case EditorIcon::Heightfield:
					// A ridge of two hills over a ground line, with the grid's posts below it: a terrain's heightfield.
					path({ { 0.1f, 0.85f }, { 0.9f, 0.85f } });
					path({ { 0.1f, 0.7f }, { 0.3f, 0.35f }, { 0.48f, 0.55f }, { 0.68f, 0.2f }, { 0.9f, 0.6f } });
					path({ { 0.3f, 0.35f }, { 0.3f, 0.85f } });
					path({ { 0.48f, 0.55f }, { 0.48f, 0.85f } });
					path({ { 0.68f, 0.2f }, { 0.68f, 0.85f } });
					break;
				case EditorIcon::NavMesh:
					// Two polygons sharing an edge, crossed by a path of corners: a navigation mesh.
					path({ { 0.1f, 0.8f }, { 0.2f, 0.25f }, { 0.55f, 0.15f }, { 0.45f, 0.85f }, { 0.1f, 0.8f } });
					path({ { 0.55f, 0.15f }, { 0.9f, 0.4f }, { 0.8f, 0.9f }, { 0.45f, 0.85f } });
					path({ { 0.22f, 0.65f }, { 0.48f, 0.5f }, { 0.75f, 0.7f } });
					break;
				case EditorIcon::Foliage:
					// A small tree (a triangle of crown on a trunk) beside a tuft of three grass blades on a ground line: a scatter.
					path({ { 0.1f, 0.85f }, { 0.9f, 0.85f } });
					path({ { 0.3f, 0.15f }, { 0.5f, 0.55f }, { 0.1f, 0.55f }, { 0.3f, 0.15f } });
					path({ { 0.3f, 0.55f }, { 0.3f, 0.85f } });
					path({ { 0.62f, 0.85f }, { 0.58f, 0.55f } });
					path({ { 0.72f, 0.85f }, { 0.74f, 0.45f } });
					path({ { 0.82f, 0.85f }, { 0.88f, 0.58f } });
					break;
			}
			return segments;
		}

	}

	void DrawEditorIcon(ImDrawList& drawList, EditorIcon icon, const glm::vec2& minimum, float size, uint32_t color)
	{
		if (!std::isfinite(size) || size <= 0.0f || !std::isfinite(minimum.x) || !std::isfinite(minimum.y))
			return;
		for (const EditorIconSegment& segment : Utils::EditorIconSegments(icon))
		{
			const glm::vec2 from = minimum + segment.From * size;
			const glm::vec2 to = minimum + segment.To * size;
			drawList.AddLine(ImVec2(from.x, from.y), ImVec2(to.x, to.y), color, 1.5f);
		}
	}

	EditorIcon AssetTypeToEditorIcon(AssetType type)
	{
		switch (type)
		{
			case AssetType::None:             return EditorIcon::Folder;
			case AssetType::Scene:            return EditorIcon::Scene;
			case AssetType::Prefab:           return EditorIcon::Prefab;
			case AssetType::Mesh:             return EditorIcon::Mesh;
			case AssetType::Material:         return EditorIcon::Material;
			case AssetType::Texture:          return EditorIcon::Texture;
			case AssetType::Environment:      return EditorIcon::Environment;
			case AssetType::AudioClip:        return EditorIcon::Audio;
			case AssetType::Script:           return EditorIcon::Script;
			case AssetType::Font:             return EditorIcon::Font;
			case AssetType::Replay:           return EditorIcon::Replay;
			case AssetType::SpriteSheet:      return EditorIcon::SpriteSheet;
			case AssetType::Tilemap:          return EditorIcon::Tilemap;
			case AssetType::StringTable:      return EditorIcon::StringTable;
			case AssetType::Skeleton:         return EditorIcon::Skeleton;
			case AssetType::AnimationClip:    return EditorIcon::AnimationClip;
			case AssetType::IrradianceVolume: return EditorIcon::IrradianceVolume;
			case AssetType::Lut:              return EditorIcon::Lut;
			case AssetType::Heightfield:      return EditorIcon::Heightfield;
			case AssetType::NavMesh:          return EditorIcon::NavMesh;
			case AssetType::Foliage:          return EditorIcon::Foliage;
		}
		return EditorIcon::Folder;
	}

	EditorIcon AssetToEditorIcon(AssetType type, std::string_view importer)
	{
		if (type == AssetType::Script && importer == GraphImporter::Id)
			return EditorIcon::Graph;
		return AssetTypeToEditorIcon(type);
	}

}
