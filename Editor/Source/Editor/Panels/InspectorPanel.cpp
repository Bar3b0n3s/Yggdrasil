#include "EditorPCH.h"
#include "Editor/Panels/InspectorPanel.h"

#include "Editor/Drawers/ReflectedDrawers.h"
#include "Editor/Drawers/UiRectDrawer.h"
#include "Editor/EditorPanelContext.h"
#include "Editor/Tools/FoliageBrush.h"
#include "Editor/Tools/TerrainHeightmapImport.h"
#include "Editor/Ui/EditorStyle.h"
#include "EditorCore/EditorActions.h"
#include "EditorCore/EditorContext.h"
#include "EditorCore/Graph/GraphEditorActions.h"
#include "EditorCore/Inspector/ScriptSlotList.h"
#include "EditorCore/Play/EditorPlayController.h"
#include "EditorCore/Scripting/EditorScriptService.h"
#include "EditorCore/Thumbnails/ThumbnailCache.h"
#include "Engine/Asset/MaterialData.h"
#include "Engine/Asset/SpriteSheetData.h"
#include "Engine/Asset/TilemapData.h"
#include "Engine/AssetPipeline/EditorAssetManager.h"
#include "Engine/AssetPipeline/Graph/GraphDocument.h"
#include "Engine/AssetPipeline/ImporterRegistry.h"
#include "Engine/AssetPipeline/Importers/GraphImporter.h"
#include "Engine/AssetPipeline/Importers/SoundEffectImporter.h"
#include "Engine/AssetPipeline/Importers/SpriteSheetImporter.h"
#include "Engine/AssetPipeline/Importers/TilemapImporter.h"
#include "Engine/Core/FileSystem.h"
#include "Engine/Core/Hash.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Log.h"
#include "Engine/Core/VirtualFileSystem.h"
#include "Engine/Reflection/StructInfo.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/ComponentAccess.h"
#include "Engine/Scene/ComponentHostOps.h"
#include "Engine/Scene/Components/PrefabInstanceComponent.h"
#include "Engine/Scene/Components/PrefabLinkComponent.h"
#include "Engine/Scene/Components/ScriptComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PrefabInstantiator.h"
#include "Engine/Session/PlaySession.h"

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>

#include <algorithm>
#include <format>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace Engine {

	namespace Utils {

		static std::string InspectorOwnerIdentity(const EditorPanelContext& context, bool asset, SceneTarget target)
		{
			const EditorContext& editor = context.Editor;
			std::string identity = editor.HasProject() ? FileSystem::PathToUtf8(editor.GetProject().GetProjectFile()) : std::string{};
			// The host's project binding also distinguishes closing and reopening the same project path.
			identity += ":" + std::to_string(context.Thumbnails.GetProjectGeneration());
			if (asset)
				return identity + ":Asset";
			if (target == SceneTarget::Play)
			{
				const PlaySession* session = editor.GetPlay().GetSession();
				return identity + ":Play:" + std::to_string(session == nullptr ? 0 : session->GetSerial())
					+ ":" + std::to_string(session == nullptr ? 0 : session->GetSceneGeneration());
			}
			// Replacing or closing the scene document advances its epoch; edits, undo/redo and project-settings installations,
			// which all advance GetRevision, keep it, so they never discard a pending gesture or name edit.
			return identity + ":Edit:" + std::to_string(editor.GetSceneDocumentEpoch());
		}

		static bool InspectorReferenceMatches(std::string_view text, std::string_view query)
		{
			return query.empty() || std::search(text.begin(), text.end(), query.begin(), query.end(), [](char left, char right)
			{
				const auto fold = [](char character)
				{
					return character >= 'A' && character <= 'Z' ? static_cast<char>(character + ('a' - 'A')) : character;
				};
				return fold(left) == fold(right);
			}) != text.end();
		}

		static Result<std::vector<ReflectedReferenceCandidate>> FindInspectorReferenceCandidates(const EditorContext& editor,
			SceneTarget target, const FieldInfo& field, std::string_view query)
		{
			std::vector<ReflectedReferenceCandidate> candidates;
			auto append = [&candidates, query](UUID id, std::string label, std::string path)
			{
				if (InspectorReferenceMatches(label, query) || InspectorReferenceMatches(path, query) || InspectorReferenceMatches(id.ToString(), query))
					candidates.push_back({ .Id = id, .Label = std::move(label), .Path = std::move(path) });
			};
			if (field.GetKind() == FieldType::EntityRef)
			{
				const Scene* scene = nullptr;
				if (target == SceneTarget::Edit && editor.HasScene())
					scene = &editor.GetScene();
				else if (target == SceneTarget::Play && editor.GetPlay().GetSession() != nullptr)
					scene = &editor.GetPlay().GetSession()->GetScene();
				if (scene == nullptr)
					return MakeError(ErrorCode::InvalidState, "the addressed inspector scene is no longer available");
				scene->ForEachCanonical([scene, &append](ConstEntity entity)
				{
					append(entity.GetUUID(), entity.GetName(), scene->GetEntityPath(entity));
				});
			}
			else if (field.GetKind() == FieldType::AssetRef)
			{
				if (!editor.HasProject())
					return MakeError(ErrorCode::InvalidState, "no project is open for asset reference search");
				const auto filter = field.GetMeta().AssetFilter.empty() ? std::optional(AssetType::None) : AssetTypeFromString(field.GetMeta().AssetFilter);
				if (!filter)
					return MakeError(ErrorCode::Validation, "unknown asset filter '{}'", field.GetMeta().AssetFilter);
				const auto& assets = editor.GetAssets();
				const auto& registry = assets.GetRegistry();
				for (const AssetHandle handle : registry.GetHandles())
				{
					const auto location = registry.Locate(handle);
					if (!location || (*filter != AssetType::None && location->Type != *filter))
						continue;
					std::string label(location->Record->SourcePath.GetFileName());
					if (!location->SubAssetKey.empty())
						label += " / " + location->SubAssetKey;
					append(handle, std::move(label), registry.GetReferencePath(handle));
				}
				for (const auto& entry : assets.GetBuiltins().GetEntries())
				{
					if (*filter == AssetType::None || entry.Type == *filter)
					{
						const size_t slash = entry.Path.find_last_of('/');
						append(entry.Handle, entry.Path.substr(slash == std::string::npos ? 0 : slash + 1), entry.Path);
					}
				}
			}
			else
				return MakeError(ErrorCode::InvalidArgument, "reference search requires an entity or asset field");
			std::sort(candidates.begin(), candidates.end(), [](const auto& left, const auto& right)
			{
				return std::tie(left.Label, left.Path, left.Id) < std::tie(right.Label, right.Path, right.Id);
			});
			return candidates;
		}

		static std::optional<ReflectedReferenceCandidate> DescribeInspectorReference(const EditorContext& editor,
			SceneTarget target, const FieldInfo& field, UUID id)
		{
			if (field.GetKind() == FieldType::EntityRef)
			{
				const Scene* scene = target == SceneTarget::Edit ? (editor.HasScene() ? &editor.GetScene() : nullptr)
					: editor.GetPlay().GetSession() != nullptr   ? &editor.GetPlay().GetSession()->GetScene()
																 : nullptr;
				if (scene != nullptr)
				{
					const ConstEntity entity = scene->FindEntityByID(id);
					if (entity.IsValid())
						return ReflectedReferenceCandidate{ id, entity.GetName(), scene->GetEntityPath(entity) };
				}
			}
			else if (editor.HasProject())
			{
				const auto& assets = editor.GetAssets();
				const auto& registry = assets.GetRegistry();
				if (const auto location = registry.Locate(id))
				{
					std::string label(location->Record->SourcePath.GetFileName());
					if (!location->SubAssetKey.empty())
						label += " / " + location->SubAssetKey;
					return ReflectedReferenceCandidate{ id, std::move(label), registry.GetReferencePath(id) };
				}
				if (const auto* entry = assets.GetBuiltins().Find(id))
				{
					const size_t slash = entry->Path.find_last_of('/');
					return ReflectedReferenceCandidate{ id, entry->Path.substr(slash == std::string::npos ? 0 : slash + 1), entry->Path };
				}
			}
			return std::nullopt;
		}

		static std::string InspectorFieldLabel(std::string_view component, std::string_view field)
		{
			if (component == "Transform")
			{
				if (field == "Translation")
					return "Position";
				if (field == "EulerAngles")
					return "Rotation";
				if (field == "Rotation")
					return "Quaternion";
			}
			return EditorLabel(field);
		}

		static bool IsSameInspectorField(const InspectorEditTarget& left, const InspectorEditTarget& right)
		{
			return left.Kind == right.Kind && left.Component == right.Component && left.FieldPath == right.FieldPath;
		}

		// Every component of a value: a scalar, struct, container or rotation differs as a whole.
		constexpr uint32_t AllInspectorComponents = ~0u;

		// The components in which two values of one vector kind differ (bit i is component i); script vectors arrive as
		// Variant JSON arrays. AllInspectorComponents for differing values of every other kind.
		static uint32_t InspectorComponentDifferences(const Value& first, const Value& other)
		{
			if (first.IsNull() || other.IsNull() || first.GetKind() != other.GetKind())
				return AllInspectorComponents;
			const auto differences = [](const auto& left, const auto& right)
			{
				uint32_t mask = 0;
				for (glm::length_t index = 0; index < left.length(); ++index)
				{
					if (left[index] != right[index])
						mask |= 1u << static_cast<uint32_t>(index);
				}
				return mask;
			};
			switch (first.GetKind())
			{
				case FieldType::Vec2:  return differences(first.AsVec2(), other.AsVec2());
				case FieldType::Vec3:  return differences(first.AsVec3(), other.AsVec3());
				case FieldType::Vec4:  return differences(first.AsVec4(), other.AsVec4());
				case FieldType::Bool3: return differences(first.AsBool3(), other.AsBool3());
				case FieldType::Variant:
				{
					const Json& left = first.AsVariant().Get();
					const Json& right = other.AsVariant().Get();
					if (!left.is_array() || !right.is_array() || left.size() != right.size() || left.size() > 4)
						return left == right ? 0u : AllInspectorComponents;
					uint32_t mask = 0;
					for (size_t index = 0; index < left.size(); ++index)
					{
						if (left[index] != right[index])
							mask |= 1u << static_cast<uint32_t>(index);
					}
					return mask;
				}
				default: return first == other ? 0u : AllInspectorComponents;
			}
		}

		// Asset files are re-read at least this often while selected, so an external edit shows without a re-selection.
		constexpr double AssetPropertiesRefreshSeconds = 0.5;

		// M24: the name New graph... offers for a graph of the entity named `entity`: its letters, digits and underscores, after
		// any leading digits ("2 Doors" gives "Doors"), or "Behaviour" when that leaves no identifier.
		static std::string MakeInspectorGraphName(std::string_view entity)
		{
			std::string name;
			for (const char character : entity)
			{
				const bool letter = (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z') || character == '_';
				const bool digit = character >= '0' && character <= '9';
				if (letter || (digit && !name.empty()))
					name += character;
			}
			return IsGraphIdentifier(name) ? name : std::string("Behaviour");
		}

		// The graph the New graph... batch created: its first op's (graph.create's) result.
		static std::optional<AssetHandle> ReadCreatedGraph(const Json& batch)
		{
			const Result<JsonReader> results = JsonReader(batch).GetMember("results");
			const Result<JsonReader> created = results ? results->GetElement(0) : Result<JsonReader>(std::unexpected(results.error()));
			const Result<JsonReader> graph = created ? created->GetMember("graph") : Result<JsonReader>(std::unexpected(created.error()));
			const Result<std::string> id = graph ? graph->ReadMember<std::string>("id") : Result<std::string>(std::unexpected(graph.error()));
			return id ? UUID::FromString(*id) : std::nullopt;
		}

	}

	void InspectorPanel::ReportFailure(const Error& error)
	{
		const std::string message = error.GetMessageText();
		if (m_Error != message)
			ENGINE_ERROR("InspectorPanel: {}", error.ToString());
		m_Error = message;
	}

	void InspectorPanel::QueueAction(EditorPanelContext& context, std::string_view method, const Json& params)
	{
		auto submitted = context.Actions.Submit(method, params);
		if (submitted)
			m_Tickets.push_back(*submitted);
		else
			ReportFailure(submitted.error());
	}

	const InspectorPanel::PrefabViewCache& InspectorPanel::ReadPrefabView(EditorPanelContext& context, Entity entity)
	{
		EditorContext& editor = context.Editor;
		const uint64_t revision = editor.GetRevision();
		if (m_PrefabView && m_PrefabView->Entity == entity.GetUUID() && m_PrefabView->Owner == m_OwnerIdentity && m_PrefabView->Revision == revision
			&& (!m_PrefabView->View || editor.GetAssets().GetVersion(m_PrefabView->View->OutermostPrefab) == m_PrefabView->PrefabVersion))
			return *m_PrefabView;
		PrefabViewCache cache{ .Entity = entity.GetUUID(), .Owner = m_OwnerIdentity, .Revision = revision };
		auto view = DescribePrefabInstance(editor, entity);
		if (view)
		{
			cache.PrefabVersion = editor.GetAssets().GetVersion(view->OutermostPrefab);
			cache.View = std::move(*view);
		}
		else
			cache.Error = view.error().GetMessageText();
		m_PrefabView = std::move(cache);
		return *m_PrefabView;
	}

	void InspectorPanel::DrawPrefabInstance(EditorPanelContext& context, const PrefabInstanceView& view)
	{
		EditorContext& editor = context.Editor;
		ImGui::PushID("PrefabInstance");
		const auto picked = [this](const PrefabLevelView& level)
		{
			return level.Root == m_ApplyLevel;
		};
		// The outermost level is the default, and picks reset whenever another instance is inspected (decision 9).
		if (m_ApplyInstance != view.Instance || std::none_of(view.Levels.begin(), view.Levels.end(), picked))
		{
			m_ApplyInstance = view.Instance;
			m_ApplyLevel = view.Levels.front().Root;
		}
		const auto level = std::find_if(view.Levels.begin(), view.Levels.end(), picked);
		// Apply writes the overrides and the entities added below the instance (M27 friction F04), so either enables it.
		ImGui::BeginDisabled(editor.IsReadOnly() || (view.Overrides.empty() && view.AddedEntities.empty()));
		if (ImGui::Button("Apply"))
		{
			CancelEdit(context);
			QueueAction(context, "prefab.apply", Json{ { "instance", view.Instance.ToString() }, { "level", m_ApplyLevel.ToString() } });
		}
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("Write this instance's overrides and the entities added below it into the picked prefab and update every instance of it");
		ImGui::EndDisabled();
		ImGui::SameLine();
		if (view.Levels.size() > 1)
		{
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::BeginCombo("##ApplyLevel", level->Label.c_str()))
			{
				for (size_t index = 0; index < view.Levels.size(); ++index)
				{
					ImGui::PushID(static_cast<int>(index));
					if (ImGui::Selectable(view.Levels[index].Label.c_str(), view.Levels[index].Root == m_ApplyLevel))
						m_ApplyLevel = view.Levels[index].Root;
					ImGui::PopID();
				}
				ImGui::EndCombo();
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("The prefab Apply writes to: the outermost instance's, or a prefab nested in it");
		}
		else
			ImGui::TextUnformatted(level->Label.c_str());
		if (view.Overrides.empty() && view.AddedEntities.empty())
			ImGui::TextDisabled("No overrides");
		if (!view.AddedEntities.empty() && ImGui::TreeNodeEx("Added", ImGuiTreeNodeFlags_DefaultOpen, "Added entities (%zu)", view.AddedEntities.size()))
		{
			for (const std::string& path : view.AddedEntities)
				ImGui::TextWrapped("%s", path.c_str());
			ImGui::TreePop();
		}
		if (!view.Overrides.empty() && ImGui::TreeNodeEx("Overrides", ImGuiTreeNodeFlags_DefaultOpen, "Overrides (%zu)", view.Overrides.size()))
		{
			for (size_t index = 0; index < view.Overrides.size(); ++index)
			{
				const PrefabOverrideRow& row = view.Overrides[index];
				ImGui::PushID(static_cast<int>(index));
				ImGui::BeginDisabled(editor.IsReadOnly());
				if (ImGui::SmallButton("Revert"))
				{
					CancelEdit(context);
					QueueAction(context, "prefab.revert", Json{ { "instance", view.Outermost.ToString() }, { "overrides", Json::array({ row.RevertKey }) } });
				}
				ImGui::EndDisabled();
				ImGui::SameLine();
				ImGui::TextWrapped("%s: %s", row.Target.c_str(), row.Description.c_str());
				ImGui::PopID();
			}
			ImGui::TreePop();
		}
		ImGui::PopID();
	}

	Status InspectorPanel::CommitActiveEdit(EditorPanelContext& context)
	{
		m_CommitQueued = false;
		auto committed = context.InspectorEdits.Commit();
		if (!committed)
		{
			ReportFailure(committed.error());
			CancelEdit(context);
			return std::unexpected(std::move(committed).error());
		}
		m_ActiveTarget.reset();
		m_ActiveComponents = 0;
		m_ActiveMixed = false;
		m_Error.clear();
		return {};
	}

	Status InspectorPanel::ApplyQueuedEdit(EditorPanelContext& context)
	{
		const auto replaced = [this, &context](const InspectorEditTarget& target)
		{
			return m_OwnerIdentity != Utils::InspectorOwnerIdentity(context, target.Kind != InspectorTargetKind::Component, target.Target);
		};
		if ((m_ActiveTarget && replaced(*m_ActiveTarget)) || (m_Pending && replaced(m_Pending->Target)))
		{
			CancelEdit(context);
			return {};
		}
		if (m_CommitQueued)
			ENGINE_TRY(CommitActiveEdit(context));
		// A gesture that started while the previous one was releasing begins now, against the committed state.
		if (!m_ActiveTarget && m_Pending)
		{
			BeginPendingEdit(context, *std::exchange(m_Pending, std::nullopt));
			if (m_CommitQueued)
				ENGINE_TRY(CommitActiveEdit(context));
		}
		return {};
	}

	void InspectorPanel::EndActiveEdit(EditorPanelContext& context)
	{
		context.InspectorEdits.Cancel();
		m_CommitQueued = false;
		m_ActiveTarget.reset();
		m_ActiveComponents = 0;
		m_ActiveMixed = false;
	}

	void InspectorPanel::CancelEdit(EditorPanelContext& context)
	{
		EndActiveEdit(context);
		m_Pending.reset();
		m_AssetFieldEdit.reset();
	}

	void InspectorPanel::BeginPendingEdit(EditorPanelContext& context, PendingEdit pending)
	{
		auto began = context.InspectorEdits.Begin(pending.Target);
		if (!began)
		{
			ReportFailure(began.error());
			return;
		}
		m_ActiveTarget = std::move(pending.Target);
		m_ActiveComponents = pending.Components;
		m_ActiveMixed = pending.Mixed;
		if (pending.Changed)
		{
			auto previewed = context.InspectorEdits.Preview(pending.Candidate, pending.Mixed ? pending.Components : 0);
			if (!previewed)
			{
				ReportFailure(previewed.error());
				if (pending.Committed)
					EndActiveEdit(context);
				return;
			}
		}
		m_CommitQueued = pending.Committed;
	}

	const InspectorPanel::AssetProperties& InspectorPanel::ReadAssetProperties(EditorPanelContext& context, AssetHandle asset)
	{
		EditorContext& editor = context.Editor;
		const double now = ImGui::GetTime();
		AssetProperties properties;
		properties.Asset = asset;
		properties.ProjectGeneration = context.Thumbnails.GetProjectGeneration();
		properties.Version = editor.GetAssets().GetVersion(asset);
		properties.HistorySequence = editor.GetHistory().GetCurrentSequence();
		properties.HistoryUndoCount = editor.GetHistory().GetUndoCount();
		properties.Revision = editor.GetRevision();
		if (m_AssetProperties && m_AssetProperties->Asset == properties.Asset && m_AssetProperties->ProjectGeneration == properties.ProjectGeneration
			&& m_AssetProperties->Version == properties.Version && m_AssetProperties->HistorySequence == properties.HistorySequence
			&& m_AssetProperties->HistoryUndoCount == properties.HistoryUndoCount && m_AssetProperties->Revision == properties.Revision
			&& now < m_AssetProperties->RefreshAt)
			return *m_AssetProperties;
		properties.RefreshAt = now + Utils::AssetPropertiesRefreshSeconds;
		const AssetRecord* record = editor.GetAssets().GetRegistry().Find(asset);
		if (record != nullptr)
		{
			const TypeRegistry& types = editor.GetTypeRegistry();
			ImporterRegistry importers;
			RegisterBuiltinImporters(importers);
			if (const IAssetImporter* importer = importers.FindById(record->Metadata.Importer))
				properties.Settings = types.FindStruct(importer->GetSettingsTypeName());
			const bool material = record->Metadata.Type == AssetType::Material;
			const bool sheet = record->Metadata.Importer == SpriteSheetImporter::Id;
			const bool tilemap = record->Metadata.Importer == TilemapImporter::Id;
			if (material || sheet || tilemap || record->Metadata.Importer == SoundEffectImporter::Id)
			{
				const Status read = [&]() -> Status
				{
					ENGINE_TRY_ASSIGN(const std::string text, editor.GetVfs().ReadText(record->SourcePath));
					if (material)
					{
						MaterialLoadReport report;
						ENGINE_TRY_ASSIGN(const MaterialData data, MaterialFromText(text, types, report));
						properties.Type = types.FindStruct<MaterialData>();
						ENGINE_TRY_ASSIGN(properties.Values, properties.Type->ToJson(&data));
					}
					else if (sheet)
					{
						// M21: the sheet's texture, frames and clips (the sheet inspector, decision 14).
						SpriteSheetLoadReport report;
						ENGINE_TRY_ASSIGN(const SpriteSheetData data, SpriteSheetFromText(text, types, report));
						properties.Type = types.FindStruct<SpriteSheetData>();
						ENGINE_TRY_ASSIGN(properties.Values, properties.Type->ToJson(&data));
					}
					else if (tilemap)
					{
						// M21: the tilemap's palette, cell size and chunk size (decision 26). Its cells are painted (the scene
						// view's tile brush, tilemap.paint), never edited here, so its chunks are counted and left out.
						TilemapLoadReport report;
						ENGINE_TRY_ASSIGN(const TilemapData data, TilemapFromText(text, types, report));
						properties.Type = types.FindStruct<TilemapData>();
						ENGINE_TRY_ASSIGN(properties.Values, properties.Type->ToJson(&data));
						properties.Values.erase("Chunks");
						size_t painted = 0;
						for (const TilemapChunk& chunk : data.Chunks)
						{
							painted += static_cast<size_t>(std::ranges::count_if(chunk.Tiles, [](uint32_t value)
							{
								return value != 0;
							}));
						}
						properties.Summary = std::format("Palette entries: {}   Chunks: {}   Painted cells: {}", data.Palette.size(), data.Chunks.size(), painted);
					}
					else
					{
						SoundEffectLoadReport report;
						ENGINE_TRY_ASSIGN(const SoundEffectDescription data, SoundEffectFromText(text, types, report));
						properties.Type = types.FindStruct<SoundEffectDescription>();
						ENGINE_TRY_ASSIGN(properties.Values, properties.Type->ToJson(&data));
					}
					return {};
				}();
				if (!read)
				{
					properties.Type = nullptr;
					properties.Error = read.error().GetMessageText();
					// Logged once per failure, not once per re-read; the inspector shows it inline meanwhile.
					if (!m_AssetProperties || m_AssetProperties->Asset != asset || m_AssetProperties->Error != properties.Error)
						ENGINE_WARN("InspectorPanel: cannot read the properties of '{}': {}", record->SourcePath.ToString(), read.error().ToString());
				}
			}
		}
		m_AssetProperties = std::move(properties);
		return *m_AssetProperties;
	}

	void InspectorPanel::DrawAssetFields(EditorPanelContext& context, AssetHandle asset, const AssetProperties& properties, bool escape,
		std::string_view idPrefix, std::string_view typeName)
	{
		EditorContext& editor = context.Editor;
		const JsonReader values(properties.Values);
		const TypeRegistry& types = editor.GetTypeRegistry();
		if (m_ListedAsset != asset)
		{
			m_ListedAsset = asset;
			m_ListedElements.clear();
		}
		for (const auto& field : properties.Type->GetFields())
		{
			if (field->GetMeta().Hidden)
				continue;
			const auto found = properties.Values.find(field->GetName());
			if (found == properties.Values.end())
				continue;
			std::string path = std::string(idPrefix) + ":" + asset.ToString() + ":" + field->GetName() + ":" + m_OwnerIdentity;
			// M21's milestone review: a long array is listed, its elements never converted or drawn all at once.
			if (field->GetKind() == FieldType::Array && found->is_array() && found->size() > InlineAssetElements)
			{
				DrawListedAssetArray(context, asset, properties, *field, *found, escape, path, typeName);
				continue;
			}
			Result<Value> read = ValueFromJson(JsonReader(*found), field->GetType());
			if (!read)
				continue;
			const bool editing = m_AssetFieldEdit && m_AssetFieldEdit->Field == field->GetName() && !m_AssetFieldEdit->Element.has_value();
			Value value = editing ? m_AssetFieldEdit->Candidate : std::move(*read);
			auto result = DrawReflectedValue(*field, value, { .Types = types, .Resolve = { .Registry = &types, .OwnerType = properties.Type, .OwnerJson = &values, .Key = {} }, .Path = std::move(path), .ReadOnly = editor.IsReadOnly(), .Mixed = false, .MixedComponents = 0u, .FindReferences = [&editor](const FieldInfo& referenceField, std::string_view query)
			{
				return Utils::FindInspectorReferenceCandidates(editor, SceneTarget::Edit, referenceField, query);
			},
																.ScriptSchema = nullptr,
																.DisplayLabel = Utils::InspectorFieldLabel(typeName, field->GetName()),
																.DescribeReference = [&editor](const FieldInfo& referenceField, UUID id)
			{
				return Utils::DescribeInspectorReference(editor, SceneTarget::Edit, referenceField, id);
			} });
			if (!result)
			{
				ReportFailure(result.error());
				if (editing)
					m_AssetFieldEdit.reset();
				continue;
			}
			if (escape || result->Cancelled)
			{
				m_AssetFieldEdit.reset();
				continue;
			}
			if (result->Changed)
				m_AssetFieldEdit = AssetFieldEdit{ .Asset = asset, .Field = field->GetName(), .Candidate = value };
			const bool released = result->Committed || (result->Changed && !result->Active);
			if (released && m_AssetFieldEdit && m_AssetFieldEdit->Field == field->GetName())
			{
				// The method's own action: its checks, its undo step and its error, shown like any failed action.
				Result<Json> json = ValueToJson(m_AssetFieldEdit->Candidate, field->GetType());
				m_AssetFieldEdit.reset();
				if (!json)
				{
					ReportFailure(json.error());
					continue;
				}
				QueueAction(context, "asset.setProperties", Json{ { "asset", asset.ToString() }, { "values", Json{ { field->GetName(), std::move(*json) } } } });
			}
			else if (editing && !result->Active && !result->Activated && !result->Changed)
			{
				// The gesture ended without a change to submit.
				m_AssetFieldEdit.reset();
			}
		}
	}

	void InspectorPanel::DrawListedAssetArray(EditorPanelContext& context, AssetHandle asset, const AssetProperties& properties, const FieldInfo& field,
		const Json& elements, bool escape, const std::string& path, std::string_view typeName)
	{
		EditorContext& editor = context.Editor;
		const TypeRegistry& types = editor.GetTypeRegistry();
		const TypeInfo* elementType = field.GetType().GetElement();
		if (elementType == nullptr || elements.empty())
			return;
		const size_t count = elements.size();
		// The selection is kept as picked (Add element selects the element it appends before the properties are read again)
		// and shown within the array.
		size_t& selected = m_ListedElements[field.GetName()];
		size_t shown = std::min(selected, count - 1);
		const auto submit = [this, &context, asset, &field](Json array)
		{
			QueueAction(context, "asset.setProperties", Json{ { "asset", asset.ToString() }, { "values", Json{ { field.GetName(), std::move(array) } } } });
		};

		ImGui::PushID(static_cast<int>(FNV1a32(path)));
		ImGui::TextUnformatted(std::format("{} ({} elements)", Utils::InspectorFieldLabel(typeName, field.GetName()), count).c_str());
		// The element shown below: typed by its index, which scrolls the list to it, or picked in the list.
		int typed = static_cast<int>(shown);
		bool scrollToShown = false;
		ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
		if (ImGui::InputInt("Element", &typed, 0, 0))
		{
			selected = shown = static_cast<size_t>(std::clamp(typed, 0, static_cast<int>(count - 1)));
			scrollToShown = true;
		}
		const float rows = std::min(static_cast<float>(count), 8.0f);
		if (ImGui::BeginListBox("##Elements", ImVec2(-1.0f, ImGui::GetTextLineHeightWithSpacing() * rows + ImGui::GetStyle().FramePadding.y * 2.0f)))
		{
			// Only the rows in view are submitted and described (an element's own name when it has one, else its JSON), and
			// the shown one, so a typed index can scroll to it.
			ImGuiListClipper clipper;
			clipper.Begin(static_cast<int>(count));
			clipper.IncludeItemByIndex(static_cast<int>(shown));
			while (clipper.Step())
			{
				for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
				{
					const Json& entry = elements[static_cast<size_t>(row)];
					std::string description;
					if (const auto name = entry.is_object() ? entry.find("Name") : entry.end(); name != entry.end())
						description = JsonReader(*name).ReadString().value_or(std::string());
					if (description.empty())
						description = entry.dump();
					if (description.size() > 80)
						description = description.substr(0, 77) + "...";
					const std::string label = std::format("{}: {}###Element{}", row, description, row);
					if (ImGui::Selectable(label.c_str(), static_cast<size_t>(row) == shown))
						selected = static_cast<size_t>(row);
					if (scrollToShown && static_cast<size_t>(row) == shown)
						ImGui::SetScrollHereY(0.5f);
				}
			}
			ImGui::EndListBox();
		}

		// Add appends the element type's default, as the inline list's Add element does, and selects it; Remove takes the
		// shown element out.
		ImGui::BeginDisabled(editor.IsReadOnly());
		if (ImGui::SmallButton("Add element") && elementType->GetKind() == FieldType::Struct && elementType->GetStruct() != nullptr)
		{
			Json array = elements;
			array.push_back(elementType->GetStruct()->MakeDefaultJson());
			submit(std::move(array));
			selected = count;
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("Remove element"))
		{
			Json array = elements;
			array.erase(array.begin() + static_cast<std::ptrdiff_t>(shown));
			submit(std::move(array));
		}
		ImGui::EndDisabled();
		shown = std::min(selected, count - 1);

		// The shown element's fields, as the container drawer draws an element (a field of the element's type).
		const FieldInfo* elementSchema = field.GetType().GetElementSchema();
		const FieldInfo& descriptor = elementSchema != nullptr ? *elementSchema : field;
		FieldMeta meta = descriptor.GetMeta();
		if (elementType->GetKind() == FieldType::AssetRef)
			meta.AssetFilter = elementType->GetAssetTypeName();
		const FieldInfo element(FieldInfo::Specification{ .Name = std::to_string(shown),
			.Description = descriptor.GetDescription(),
			.Type = elementType,
			.Meta = std::move(meta),
			.Accessor = {},
			.Resolver = descriptor.GetResolver() });
		const bool editing = m_AssetFieldEdit && m_AssetFieldEdit->Field == field.GetName() && m_AssetFieldEdit->Element == shown;
		Result<Value> read = editing ? Result<Value>(m_AssetFieldEdit->Candidate) : ValueFromJson(JsonReader(elements[shown]), *elementType);
		if (!read)
		{
			ReportFailure(read.error());
			ImGui::PopID();
			return;
		}
		Value value = std::move(*read);
		const JsonReader values(properties.Values);
		auto result = DrawReflectedValue(element, value, { .Types = types, .Resolve = { .Registry = &types, .OwnerType = properties.Type, .OwnerJson = &values, .Key = {} }, .Path = path + "[" + std::to_string(shown) + "]", .ReadOnly = editor.IsReadOnly(), .Mixed = false, .MixedComponents = 0u, .FindReferences = [&editor](const FieldInfo& referenceField, std::string_view query)
		{
			return Utils::FindInspectorReferenceCandidates(editor, SceneTarget::Edit, referenceField, query);
		},
															 .ScriptSchema = nullptr,
															 .DisplayLabel = std::format("Element {}", shown),
															 .DescribeReference = [&editor](const FieldInfo& referenceField, UUID id)
		{
			return Utils::DescribeInspectorReference(editor, SceneTarget::Edit, referenceField, id);
		} });
		if (!result)
		{
			ReportFailure(result.error());
			if (editing)
				m_AssetFieldEdit.reset();
		}
		else if (escape || result->Cancelled)
		{
			m_AssetFieldEdit.reset();
		}
		else
		{
			if (result->Changed)
				m_AssetFieldEdit = AssetFieldEdit{ .Asset = asset, .Field = field.GetName(), .Candidate = value, .Element = shown };
			const bool released = result->Committed || (result->Changed && !result->Active);
			if (released && m_AssetFieldEdit && m_AssetFieldEdit->Field == field.GetName() && m_AssetFieldEdit->Element == shown)
			{
				// The element replaced in the whole array, the method's own action as for a whole field.
				Result<Json> json = ValueToJson(m_AssetFieldEdit->Candidate, *elementType);
				m_AssetFieldEdit.reset();
				if (!json)
				{
					ReportFailure(json.error());
				}
				else
				{
					Json array = elements;
					array[shown] = std::move(*json);
					submit(std::move(array));
				}
			}
			else if (editing && !result->Active && !result->Activated && !result->Changed)
			{
				m_AssetFieldEdit.reset();
			}
		}
		ImGui::PopID();
	}

	void InspectorPanel::DrawSpriteSheet(EditorPanelContext& context, AssetHandle asset, const AssetProperties& properties, bool escape)
	{
		if (m_AssetFieldEdit && (m_AssetFieldEdit->Asset != asset || escape || context.Editor.IsReadOnly()))
			m_AssetFieldEdit.reset();
		Utils::EditorSectionHeading("Sprite sheet");
		if (!properties.Error.empty())
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.48f, 0.48f, 1.0f));
			ImGui::TextWrapped("This sprite sheet cannot be read: %s", properties.Error.c_str());
			ImGui::PopStyleColor();
			ImGui::TextDisabled("Fix the file, or reimport it from Assets.");
			return;
		}
		if (properties.Type == nullptr)
			return;
		const auto count = [&properties](const char* member)
		{
			const auto found = properties.Values.find(member);
			return found != properties.Values.end() && found->is_array() ? found->size() : size_t{ 0 };
		};
		ImGui::TextDisabled("Frames: %zu   Clips: %zu", count("Frames"), count("Clips"));
		ImGui::TextWrapped("Frames are texel rectangles of the texture, with a pivot and 9-slice borders; each named clip plays frames by index, each for whole ticks.");
		DrawAssetFields(context, asset, properties, escape, "Sheet", "SpriteSheet");
	}

	void InspectorPanel::DrawTilemap(EditorPanelContext& context, AssetHandle asset, const AssetProperties& properties, bool escape)
	{
		if (m_AssetFieldEdit && (m_AssetFieldEdit->Asset != asset || escape || context.Editor.IsReadOnly()))
			m_AssetFieldEdit.reset();
		Utils::EditorSectionHeading("Tilemap");
		if (!properties.Error.empty())
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.48f, 0.48f, 1.0f));
			ImGui::TextWrapped("This tilemap cannot be read: %s", properties.Error.c_str());
			ImGui::PopStyleColor();
			ImGui::TextDisabled("Fix the file, or reimport it from Assets.");
			return;
		}
		if (properties.Type == nullptr)
			return;
		ImGui::TextDisabled("%s", properties.Summary.c_str());
		ImGui::TextWrapped("A cell holds 0 (empty) or k, the palette's entry k - 1: a sprite sheet frame, and whether the TilemapCollider collides "
						   "with it. Paint cells with the scene view's tile brush (select an entity whose TilemapRenderer draws this tilemap) or tilemap.paint.");
		DrawAssetFields(context, asset, properties, escape, "Tilemap", "Tilemap");
	}

	void InspectorPanel::DrawGraphSlotLiveValues(EditorPanelContext& context, UUID entity, size_t slot, AssetHandle script)
	{
		EditorContext& editor = context.Editor;
		const AssetRecord* record = script.IsValid() ? editor.GetAssets().GetRegistry().Find(script) : nullptr;
		EditorScriptService* service = editor.GetScriptService();
		if (record == nullptr || record->Metadata.Importer != GraphImporter::Id || service == nullptr || !service->GetFields(script))
			return;
		// graph.liveValues names a slot by its behaviour's name, as script.eval does: the graph's current name, as the method
		// matches it, not its last import's, which a rename during a lockstep, recording, replay or test session leaves behind
		// until the session ends (M24's review).
		const Result<std::string> behaviour = ReadGraphBehaviourName(editor, script);
		GraphSlotLiveView& live = m_GraphLiveViews[slot];
		live.Drawn = true;
		live.View.Update(editor, context.Actions,
			behaviour ? std::optional<GraphLiveTarget>(GraphLiveTarget{ .Entity = entity, .Script = *behaviour }) : std::nullopt);
		ImGui::TextDisabled("Live values");
		if (!behaviour)
		{
			ImGui::TextWrapped("%s", behaviour.error().GetMessageText().c_str());
			return;
		}
		if (!live.View.GetTarget().has_value())
		{
			// A simulation runs no behaviours (decision 14), so it has no live values to read.
			ImGui::TextDisabled("None in a simulation, which runs no behaviours.");
			return;
		}
		const std::optional<GraphLiveValuesResult>& values = live.View.GetValues();
		if (!values.has_value())
		{
			if (live.View.GetError().empty())
				ImGui::TextDisabled("Reading...");
			else
				ImGui::TextWrapped("%s", live.View.GetError().c_str());
			return;
		}
		if (values->Slot != slot)
		{
			// Another slot of the entity holds a graph of the same behaviour name, and graph.liveValues reads the first.
			ImGui::TextDisabled("Shown in slot %u, the first slot of this behaviour", values->Slot);
			return;
		}
		for (const GraphLiveMember& member : values->Members)
			ImGui::TextUnformatted(GraphLiveView::FormatMemberLine(member).c_str());
		if (!values->Errors.empty())
			ImGui::TextWrapped("%zu script error(s): the Graph Editor shows each at its node.", values->Errors.size());
	}

	Status InspectorPanel::Draw(EditorPanelContext& context)
	{
		EditorContext& editor = context.Editor;
		const AssetHandle asset = editor.GetUiState().GetSelectedAsset();
		const SceneTarget sceneTarget = editor.GetSelectionTarget();
		Scene* scene = sceneTarget == SceneTarget::Play ? (editor.GetPlay().GetSession() == nullptr ? nullptr : &editor.GetPlay().GetSession()->GetScene())
			: editor.HasScene()                         ? &editor.GetScene()
														: nullptr;
		// Ids missing from the target scene (destroyed since the last safe point) are skipped; the others stay inspectable.
		std::vector<UUID> selection;
		if (scene != nullptr)
		{
			for (const UUID id : editor.GetSelection())
			{
				if (scene->FindEntityByID(id).IsValid())
					selection.push_back(id);
			}
		}
		// M24: the graph slots' live-value views that the last frame did not draw stop polling.
		for (auto view = m_GraphLiveViews.begin(); view != m_GraphLiveViews.end();)
		{
			if (std::exchange(view->second.Drawn, false))
				++view;
			else
			{
				view->second.View.Reset(context.Actions);
				view = m_GraphLiveViews.erase(view);
			}
		}
		const std::string ownerIdentity = Utils::InspectorOwnerIdentity(context, asset.IsValid(), sceneTarget);
		if (m_OwnerIdentity != ownerIdentity)
		{
			CancelEdit(context);
			m_OwnerIdentity = ownerIdentity;
			m_Error.clear();
		}
		if (selection != m_ErrorSelection || asset != m_ErrorAsset)
		{
			// An error describes the inspected objects; it does not follow the user to another selection.
			m_Error.clear();
			m_ErrorSelection = selection;
			m_ErrorAsset = asset;
		}
		// Results arrive after the selection check, so a failure stays visible even when the selection changed meanwhile.
		for (auto ticket = m_Tickets.begin(); ticket != m_Tickets.end();)
		{
			auto result = context.Actions.TakeResult(*ticket);
			if (!result || result->has_value())
			{
				if (!result)
					ReportFailure(result.error());
				else if (!**result)
					ReportFailure((**result).error());
				else
					m_Error.clear();
				ticket = m_Tickets.erase(ticket);
			}
			else
				++ticket;
		}
		if (m_NewGraphTicket != 0)
		{
			// A finished New graph...: the graph it created and assigned opens in the Graph Editor.
			auto result = context.Actions.TakeResult(m_NewGraphTicket);
			if (!result || result->has_value())
			{
				m_NewGraphTicket = 0;
				if (!result)
					ReportFailure(result.error());
				else if (!**result)
					ReportFailure((**result).error());
				else if (const std::optional<AssetHandle> created = Utils::ReadCreatedGraph(***result); created.has_value())
					m_GraphRequest = GraphEditorTarget{ .Graph = *created, .Node = 0, .Line = 0, .JsonPointer = {}, .Finding = {} };
			}
		}
		const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape);
		const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
		const auto retargeted = [&selection, asset, sceneTarget](const InspectorEditTarget& target)
		{
			return target.Asset != asset || (target.Kind == InspectorTargetKind::Component && (target.Entities != selection || target.Target != sceneTarget));
		};
		if ((m_ActiveTarget || m_Pending)
			&& (editor.IsReadOnly() || escape || (!focused && !m_CommitQueued) || (m_ActiveTarget && retargeted(*m_ActiveTarget)) || (m_Pending && retargeted(m_Pending->Target))))
			CancelEdit(context);
		if (!m_Error.empty() && Utils::EditorErrorNotice(m_Error))
			m_Error.clear();
		const bool runtime = sceneTarget == SceneTarget::Play && !selection.empty();
		if (runtime)
			Utils::EditorPlayNotice("Runtime values - Changes end when you stop play.");
		if (editor.IsReadOnly())
			ImGui::TextDisabled("Read only");
		bool activeFieldDrawn = false;
		bool pendingFieldDrawn = false;
		auto queue = [this, &context](std::string_view method, const Json& params)
		{
			QueueAction(context, method, params);
		};
		auto drawField = [this, &context, &editor, &activeFieldDrawn, &pendingFieldDrawn, escape](const FieldInfo& field, Value value,
							 InspectorEditTarget target, const ResolveContext& resolve, bool mixed, uint32_t mixedComponents,
							 const ScriptFieldSchema* scriptSchema = nullptr)
		{
			if (field.GetMeta().Hidden)
				return;
			const bool active = m_ActiveTarget && Utils::IsSameInspectorField(*m_ActiveTarget, target);
			const bool pending = !active && m_Pending && Utils::IsSameInspectorField(m_Pending->Target, target);
			activeFieldDrawn |= active;
			pendingFieldDrawn |= pending;
			if (active && context.InspectorEdits.IsEditing())
			{
				auto preview = context.InspectorEdits.GetPreview();
				if (preview)
					value = std::move(*preview);
			}
			else if (pending && m_Pending->Changed)
				value = m_Pending->Candidate;
			// Selection and lifecycle identity prevent ImGui buffers from carrying over to replacement owners with the same UUID.
			std::string path = std::to_string(static_cast<int>(target.Kind)) + ":" + target.Asset.ToString() + ":" + target.Component + "." + target.FieldPath;
			for (const UUID id : target.Entities)
				path += ":" + id.ToString();
			path += target.Target == SceneTarget::Play ? ":Play" : ":Edit";
			path += ":" + m_OwnerIdentity;
			auto result = DrawReflectedValue(field, value, { .Types = editor.GetTypeRegistry(), .Resolve = resolve, .Path = std::move(path), .ReadOnly = editor.IsReadOnly(), .Mixed = mixed, .MixedComponents = mixedComponents == Utils::AllInspectorComponents ? 0u : mixedComponents, .FindReferences = [&editor, addressedTarget = target.Target](const FieldInfo& referenceField, std::string_view query)
			{
				return Utils::FindInspectorReferenceCandidates(editor, addressedTarget, referenceField, query);
			},
															   .ScriptSchema = scriptSchema,
															   .DisplayLabel = Utils::InspectorFieldLabel(target.Component, field.GetName()),
															   .DescribeReference = [&editor, addressedTarget = target.Target](const FieldInfo& referenceField, UUID id)
			{
				return Utils::DescribeInspectorReference(editor, addressedTarget, referenceField, id);
			} });
			if (!result)
			{
				ReportFailure(result.error());
				if (active)
					EndActiveEdit(context);
				if (pending)
					m_Pending.reset();
				return;
			}
			if (escape || result->Cancelled)
			{
				CancelEdit(context);
				return;
			}
			// A text entry that another item's activation released earlier in the frame applies its text after it stopped
			// being active, without ImGui's deactivated-after-edit flag. That is a release all the same.
			const bool released = result->Committed || (result->Changed && !result->Active);
			if (active)
			{
				if (!m_CommitQueued && !result->Active && !result->Activated && !result->Changed && !result->Committed)
				{
					EndActiveEdit(context);
					return;
				}
				if (result->Changed && context.InspectorEdits.IsEditing())
				{
					m_ActiveComponents |= result->ChangedComponents;
					auto previewed = context.InspectorEdits.Preview(value, m_ActiveMixed ? m_ActiveComponents : 0);
					if (!previewed)
					{
						ReportFailure(previewed.error());
						return;
					}
				}
				// Only the active field's release commits its gesture.
				if (released && context.InspectorEdits.IsEditing())
					m_CommitQueued = true;
				return;
			}
			if (pending)
			{
				if (result->Changed)
				{
					m_Pending->Candidate = value;
					m_Pending->Changed = true;
					m_Pending->Components |= result->ChangedComponents;
				}
				m_Pending->Committed |= released;
				if (!result->Active && !result->Activated && !result->Changed && !result->Committed && !m_Pending->Changed)
					m_Pending.reset();
				return;
			}
			if (!result->Activated && !result->Changed)
				return;
			PendingEdit edit{ .Target = std::move(target), .Candidate = value, .Components = result->ChangedComponents, .Mixed = mixed, .Changed = result->Changed, .Committed = released };
			if (m_ActiveTarget)
			{
				// The previous gesture still owns the controller: it was released this frame, or its field releases later in
				// this frame. This one begins once that edit is committed or ended, so neither is lost.
				m_Pending = std::move(edit);
				pendingFieldDrawn = true;
				return;
			}
			BeginPendingEdit(context, std::move(edit));
			activeFieldDrawn |= m_ActiveTarget.has_value();
		};
		const auto finishFrame = [this, &context, &activeFieldDrawn, &pendingFieldDrawn]()
		{
			// A released edit waits for the safe point even when its field is not drawn (a collapsed header).
			if (m_ActiveTarget && !activeFieldDrawn && !m_CommitQueued)
				EndActiveEdit(context);
			if (m_Pending && !pendingFieldDrawn)
				m_Pending.reset();
			if (!m_ActiveTarget && m_Pending)
				BeginPendingEdit(context, *std::exchange(m_Pending, std::nullopt));
		};
		if (asset.IsValid())
		{
			const AssetRecord* record = editor.GetAssets().GetRegistry().Find(asset);
			if (record == nullptr)
			{
				CancelEdit(context);
				Utils::EditorEmptyState("No editable source", "This resource is built in, imported as part of another asset, or no longer available. Select its source asset to inspect import settings.");
				return {};
			}
			Utils::EditorSectionHeading(record->SourcePath.GetFileName());
			ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
			ImGui::TextWrapped("%s", record->SourcePath.ToString().c_str());
			ImGui::PopStyleColor();
			ImGui::Spacing();
			const TypeRegistry& types = editor.GetTypeRegistry();
			const AssetProperties& properties = ReadAssetProperties(context, asset);
			auto drawObject = [&drawField, &types, asset](const StructInfo& type, const Json& json, InspectorTargetKind kind)
			{
				const JsonReader reader(json);
				for (const auto& field : type.GetFields())
				{
					auto found = json.find(field->GetName());
					if (found == json.end())
						continue;
					auto value = ValueFromJson(JsonReader(*found), field->GetType());
					if (value)
						drawField(*field, std::move(*value), { .Kind = kind, .Asset = asset, .FieldPath = field->GetName() },
							{ .Registry = &types, .OwnerType = &type, .OwnerJson = &reader, .Key = {} }, false, 0u);
				}
			};
			if (record->Metadata.Importer == SpriteSheetImporter::Id)
			{
				DrawSpriteSheet(context, asset, properties, escape);
			}
			else if (record->Metadata.Importer == TilemapImporter::Id)
			{
				DrawTilemap(context, asset, properties, escape);
			}
			else if (record->Metadata.Type == AssetType::Material || record->Metadata.Importer == SoundEffectImporter::Id)
			{
				Utils::EditorSectionHeading("Properties");
				if (!properties.Error.empty())
				{
					ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.48f, 0.48f, 1.0f));
					ImGui::TextWrapped("These properties cannot be read: %s", properties.Error.c_str());
					ImGui::PopStyleColor();
					ImGui::TextDisabled("Fix the file, or reimport it from Assets.");
				}
				else if (properties.Type != nullptr)
					drawObject(*properties.Type, properties.Values, InspectorTargetKind::AssetProperties);
			}
			if (properties.Settings != nullptr && ImGui::CollapsingHeader("Import settings"))
			{
				ImGui::PushID("ImportSettings");
				drawObject(*properties.Settings, record->Metadata.Settings.Get(), InspectorTargetKind::AssetImportSettings);
				ImGui::PopID();
			}
			finishFrame();
			return {};
		}
		if (scene == nullptr || selection.empty())
		{
			CancelEdit(context);
			Utils::EditorEmptyState("Nothing selected", "Select an object in the Hierarchy or a resource in Assets to view and edit its properties.");
			return {};
		}
		Entity first = scene->FindEntityByID(selection.front());
		const char* targetName = sceneTarget == SceneTarget::Play ? "Play" : "Edit";
		// Runtime content carries the play accent, so transient edits never look like edit-scene ones (§5.6).
		if (runtime)
			Utils::BeginEditorPlayTint();
		// One entity of a prefab instance in the edit scene: its instance, its levels and the overrides recorded for it.
		const PrefabInstanceView* prefabView = nullptr;
		const PrefabViewCache* prefabCache = nullptr;
		if (selection.size() == 1 && sceneTarget == SceneTarget::Edit && first.HasComponent<PrefabLinkComponent>())
		{
			prefabCache = &ReadPrefabView(context, first);
			if (prefabCache->View)
				prefabView = &*prefabCache->View;
		}
		ImGui::BeginDisabled(editor.IsReadOnly());
		if (selection.size() == 1)
		{
			ImGui::PushID(static_cast<int>(FNV1a32(first.GetUUID().ToString() + ":" + m_OwnerIdentity)));
			bool enabled = first.IsActiveSelf();
			if (ImGui::Checkbox("##EntityActive", &enabled))
				queue("entity.update", Json{ { "entity", first.GetUUID().ToString() }, { "active", enabled }, { "target", targetName } });
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("Active in the scene");
			ImGui::SameLine();
			std::string name = first.GetName();
			ImGui::SetNextItemWidth(-1.0f);
			const bool entered = ImGui::InputText("##EntityName", &name, ImGuiInputTextFlags_EnterReturnsTrue);
			if (entered && name != first.GetName())
				queue("entity.update", Json{ { "entity", first.GetUUID().ToString() }, { "name", name }, { "target", targetName } });
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("Object name - Enter to rename");
			ImGui::PopID();
			ImGui::TextDisabled("%s", first.HasComponent<PrefabLinkComponent>() ? "Prefab instance" : "Scene object");
			if (prefabView != nullptr)
				DrawPrefabInstance(context, *prefabView);
			else if (prefabCache != nullptr)
				ImGui::TextWrapped("Prefab instance: %s", prefabCache->Error.c_str());
		}
		else
		{
			ImGui::Text("%zu objects selected", selection.size());
			ImGui::TextWrapped("Edit shared components together. Mixed properties show Multiple values.");
		}
		ImGui::EndDisabled();
		ImGui::Spacing();
		// The Field override of `prefabField` that the outermost instance records for the inspected entity (matched by its
		// override path), marked with its Revert under the ImGui id `id`; nothing outside an instance or without one.
		const auto drawPrefabOverride = [this, &context, &editor, &queue, prefabView, scene](std::string_view componentName, std::string_view prefabField,
											std::string_view id)
		{
			const ConstEntity root = prefabView == nullptr ? ConstEntity() : std::as_const(*scene).FindEntityByID(prefabView->Outermost);
			if (!root.IsValid() || !root.HasComponent<PrefabInstanceComponent>())
				return;
			const auto& overrides = root.GetComponent<PrefabInstanceComponent>().Overrides;
			const auto overridden = std::find_if(overrides.begin(), overrides.end(), [prefabView, componentName, prefabField](const PrefabOverride& item)
			{
				return item.Kind == PrefabOverrideKind::Field && item.Path == prefabView->EntityPath && item.Component == componentName && item.Field == prefabField;
			});
			if (overridden == overrides.end())
				return;
			ImGui::PushID(id.data(), id.data() + id.size());
			ImGui::TextColored(ImVec4(0.4f, 0.7f, 1.0f, 1.0f), "Prefab override");
			ImGui::SameLine();
			ImGui::BeginDisabled(editor.IsReadOnly());
			if (ImGui::SmallButton("Revert"))
			{
				CancelEdit(context);
				queue("prefab.revert", Json{ { "instance", prefabView->Outermost.ToString() }, { "overrides", Json::array({ MakePrefabOverrideKey(editor, *overridden) }) } });
			}
			ImGui::EndDisabled();
			ImGui::PopID();
		};
		// A change of the Script slot lists of the selection, one edit.batch whatever the selection's size (ScriptSlotList).
		const auto changeScriptSlots = [this, &context, &queue, scene, &selection, sceneTarget](ScriptSlotChange change, size_t slot)
		{
			CancelEdit(context);
			const Result<Json> batch = MakeScriptSlotChange(*scene, selection, change, slot, sceneTarget);
			if (batch)
				queue("edit.batch", *batch);
			else
				ReportFailure(batch.error());
		};
		for (const ComponentInfo* component : editor.GetTypeRegistry().GetComponents())
		{
			const ComponentHostOps* ops = component->GetHostOps();
			if (!component->HasFlag(ComponentFlags::EditorVisible) || component->HasFlag(ComponentFlags::Hidden)
				|| component->HasFlag(ComponentFlags::EntityLevel) || ops == nullptr)
				continue;
			const bool shared = std::all_of(selection.begin(), selection.end(), [scene, ops](UUID id)
			{
				return ops->Has(scene->FindEntityByID(id));
			});
			if (!shared)
				continue;
			ImGui::PushID(static_cast<int>(FNV1a32(component->GetName())));
			bool expanded = false;
			bool openOptions = false;
			if (ImGui::BeginTable("ComponentHeader", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings | ImGuiTableFlags_NoPadOuterX))
			{
				ImGui::TableSetupColumn("Title", ImGuiTableColumnFlags_WidthStretch);
				ImGui::TableSetupColumn("Options", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				expanded = ImGui::TreeNodeEx("##Component", ImGuiTreeNodeFlags_CollapsingHeader | ImGuiTreeNodeFlags_DefaultOpen,
					"%s", Utils::EditorLabel(component->GetName()).c_str());
				if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
					openOptions = true;
				ImGui::TableNextColumn();
				if (ImGui::Button("...##Options", ImVec2(ImGui::GetFrameHeight(), ImGui::GetFrameHeight())))
					openOptions = true;
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Component options");
				ImGui::EndTable();
			}
			if (openOptions)
				ImGui::OpenPopup("ComponentOptions");
			if (ImGui::BeginPopup("ComponentOptions"))
			{
				ImGui::TextUnformatted(Utils::EditorLabel(component->GetName()).c_str());
				ImGui::Separator();
				if (ImGui::MenuItem("Remove component", nullptr, false, !editor.IsReadOnly() && component->HasFlag(ComponentFlags::Removable)))
				{
					CancelEdit(context);
					Json commands = Json::array();
					for (const UUID id : selection)
						commands.push_back(Json{ { "method", "entity.update" }, { "params", Json{ { "entity", id.ToString() }, { "removeComponents", Json::array({ component->GetName() }) }, { "target", targetName } } } });
					queue("edit.batch", Json{ { "label", "Remove component" }, { "ops", std::move(commands) } });
				}
				ImGui::EndPopup();
			}
			if (expanded)
			{
				// M22 (decision 34, §5.4's drawer exception): UiRect's anchor presets above its reflected fields.
				if (component->GetName() == "UiRect")
				{
					if (std::optional<UiRectPresetAction> preset = DrawUiRectAnchorPresets(editor, *scene, selection, sceneTarget))
					{
						CancelEdit(context);
						queue(preset->Method, preset->Params);
					}
				}
				// M26 (Docs/Decisions/0037-m26-contract.md decision 20): the Terrain's Import Heightmap action, for one entity of the
				// edit scene (Editor/Tools/TerrainHeightmapImport.h).
				if (component->GetName() == "Terrain" && selection.size() == 1 && sceneTarget == SceneTarget::Edit)
				{
					if (const Status imported = m_TerrainHeightmapImport.Draw(context, selection.front()); !imported)
						ReportFailure(imported.error());
				}
				// M49 (Docs/Decisions/0068-m49-scatter.md decision 3J): the Foliage's per-layer instance counts with a Fill and a Clear
				// action each, for one entity of the edit scene (Editor/Tools/FoliageBrush.h); each is one foliage.edit.
				if (component->GetName() == "Foliage" && selection.size() == 1 && sceneTarget == SceneTarget::Edit)
				{
					if (std::optional<Json> action = DrawFoliageLayerActions(context, selection.front()))
					{
						CancelEdit(context);
						queue("foliage.edit", *action);
					}
				}
				const void* object = ops->GetConst(first);
				ResolveContext resolve{ .Registry = &editor.GetTypeRegistry(), .Owner = object, .OwnerType = component, .Key = {} };
				std::vector<const FieldInfo*> fields;
				const bool transform = component->GetName() == "Transform";
				if (transform)
				{
					for (const char* name : { "Translation", "EulerAngles", "Scale" })
					{
						if (const FieldInfo* field = component->FindField(name))
							fields.push_back(field);
					}
				}
				const size_t primaryFields = fields.size();
				for (const auto& field : component->GetFields())
				{
					if (std::find(fields.begin(), fields.end(), field.get()) == fields.end())
						fields.push_back(field.get());
				}
				for (size_t fieldIndex = 0; fieldIndex < fields.size(); ++fieldIndex)
				{
					if (transform && fieldIndex == primaryFields && !ImGui::CollapsingHeader("Advanced transform"))
						break;
					const FieldInfo* field = fields[fieldIndex];
					if (field->GetMeta().Hidden)
						continue;
					if (component->GetName() == "Script" && field->GetName() == "Scripts")
					{
						// Each slot of the list (Docs/Decisions/0031-m20-contract.md decision 17): a header with its order and
						// remove actions, its script and order as fields, then its script's declared fields, each at
						// "Scripts[<slot>]...", and the per-slot prefab overrides (decision 19) beside what they override.
						const StructInfo* slotType = editor.GetTypeRegistry().FindStruct<ScriptSlot>();
						const FieldInfo* fieldsField = slotType != nullptr ? slotType->FindField("Fields") : nullptr;
						const std::vector<ScriptSlot>& attachedSlots = first.GetComponent<ScriptComponent>().Scripts;
						// A slot change applies by index to every selected entity, so a slot moves or goes only when every
						// selected entity has it and the slot it swaps with.
						size_t sharedSlots = attachedSlots.size();
						for (const UUID id : selection)
							sharedSlots = std::min(sharedSlots, scene->FindEntityByID(id).GetComponent<ScriptComponent>().Scripts.size());
						for (size_t slotIndex = 0; fieldsField != nullptr && slotIndex < attachedSlots.size(); ++slotIndex)
						{
							const ScriptSlot& attached = attachedSlots[slotIndex];
							const std::string slotPath = std::format("Scripts[{}]", slotIndex);
							ImGui::PushID("ScriptSlot");
							ImGui::PushID(static_cast<int>(slotIndex));
							ImGui::Separator();
							ImGui::AlignTextToFramePadding();
							ImGui::TextDisabled("Slot %zu", slotIndex);
							ImGui::BeginDisabled(editor.IsReadOnly());
							ImGui::SameLine();
							ImGui::BeginDisabled(slotIndex == 0 || slotIndex >= sharedSlots);
							if (ImGui::ArrowButton("Up", ImGuiDir_Up))
								changeScriptSlots(ScriptSlotChange::MoveUp, slotIndex);
							if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
								ImGui::SetTooltip("Move this script before the one above (callbacks of equal ExecutionOrder run in slot order)");
							ImGui::EndDisabled();
							ImGui::SameLine();
							ImGui::BeginDisabled(slotIndex + 1 >= sharedSlots);
							if (ImGui::ArrowButton("Down", ImGuiDir_Down))
								changeScriptSlots(ScriptSlotChange::MoveDown, slotIndex);
							if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
								ImGui::SetTooltip("Move this script after the one below");
							ImGui::EndDisabled();
							ImGui::SameLine();
							ImGui::BeginDisabled(slotIndex >= sharedSlots);
							if (ImGui::SmallButton("Remove"))
								changeScriptSlots(ScriptSlotChange::Remove, slotIndex);
							if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
								ImGui::SetTooltip("Remove this script from the object");
							ImGui::EndDisabled();
							ImGui::EndDisabled();
							ImGui::PopID();
							ImGui::PopID();
							// The selected entity's slot at this index, or null when its list is shorter.
							const auto selectedSlot = [&scene, slotIndex](UUID id) -> const ScriptSlot*
							{
								const auto& slots = scene->FindEntityByID(id).GetComponent<ScriptComponent>().Scripts;
								return slotIndex < slots.size() ? &slots[slotIndex] : nullptr;
							};
							for (const std::string_view memberName : { std::string_view("Script"), std::string_view("ExecutionOrder") })
							{
								const FieldInfo* member = slotType->FindField(memberName);
								if (member == nullptr)
									continue;
								const auto memberValue = [&memberName](const ScriptSlot& slot)
								{
									return memberName == "Script" ? Value::FromAssetRef(slot.Script.GetHandle()) : Value::FromInt32(slot.ExecutionOrder);
								};
								const Value value = memberValue(attached);
								bool mixed = false;
								uint32_t mixedComponents = 0;
								for (const UUID id : selection)
								{
									const ScriptSlot* other = selectedSlot(id);
									if (other == nullptr || memberValue(*other) != value)
									{
										mixed = true;
										mixedComponents |= other != nullptr ? Utils::InspectorComponentDifferences(value, memberValue(*other)) : Utils::AllInspectorComponents;
									}
								}
								drawField(*member, value, { .Entities = selection, .Component = "Script", .FieldPath = slotPath + "." + std::string(memberName), .Target = sceneTarget },
									resolve, mixed, mixedComponents);
								const std::string slotField = PrefabInstantiator::MakeScriptSlotField(static_cast<uint32_t>(slotIndex), memberName);
								drawPrefabOverride("Script", slotField, slotField);
							}

							// M24 (decision 15): Open graph for a slot holding a graph; New graph... creates a graph and assigns it to
							// this slot of every selected entity in one undo step (the graph editor's CreateGraphInSlot).
							ImGui::PushID("ScriptSlotGraph");
							ImGui::PushID(static_cast<int>(slotIndex));
							if (IsGraphAsset(editor.GetAssets().GetRegistry(), attached.Script.GetHandle()))
							{
								if (ImGui::SmallButton("Open graph"))
									m_GraphRequest = GraphEditorTarget{ .Graph = attached.Script.GetHandle(), .Node = 0, .Line = 0, .JsonPointer = {}, .Finding = {} };
								ImGui::SetItemTooltip("Edit this graph in the Graph Editor");
								ImGui::SameLine();
							}
							ImGui::BeginDisabled(editor.IsReadOnly() || slotIndex >= sharedSlots || sceneTarget == SceneTarget::Play || m_NewGraphTicket != 0);
							if (ImGui::SmallButton("New graph..."))
							{
								m_NewGraphSlot = slotIndex;
								m_NewGraphName = Utils::MakeInspectorGraphName(first.GetName());
								ImGui::OpenPopup("New graph");
							}
							if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
								ImGui::SetTooltip("Create a visual script in Assets/Scripts and put it in this slot");
							ImGui::EndDisabled();
							if (ImGui::BeginPopup("New graph"))
							{
								Utils::EditorSectionHeading("New graph");
								ImGui::SetNextItemWidth(260.0f * Utils::EditorUiScale());
								if (ImGui::IsWindowAppearing())
									ImGui::SetKeyboardFocusHere();
								ImGui::InputText("##GraphName", &m_NewGraphName);
								const std::string graphPath = std::format("Assets/Scripts/{}.graph", m_NewGraphName);
								ImGui::TextDisabled("%s", graphPath.c_str());
								ImGui::BeginDisabled(!IsGraphIdentifier(m_NewGraphName));
								if (ImGui::Button("Create graph"))
								{
									CancelEdit(context);
									const Result<Json> batch = MakeScriptSlotGraph(*scene, selection, m_NewGraphSlot, graphPath, sceneTarget);
									const Result<uint64_t> submitted = batch ? context.Actions.Submit(GetGraphEditorActionMethod(GraphEditorAction::CreateGraphInSlot), *batch)
																			 : Result<uint64_t>(std::unexpected(batch.error()));
									if (submitted)
										m_NewGraphTicket = *submitted;
									else
										ReportFailure(submitted.error());
									ImGui::CloseCurrentPopup();
								}
								ImGui::EndDisabled();
								ImGui::SameLine();
								if (ImGui::Button("Cancel"))
									ImGui::CloseCurrentPopup();
								ImGui::EndPopup();
							}
							ImGui::PopID();
							ImGui::PopID();

							// The script's declared fields; a script that cannot show them says why.
							const auto drawSlotFields = [&]()
							{
								EditorScriptService* service = editor.GetScriptService();
								const auto script = service == nullptr ? Result<AssetRef<ScriptData>>(MakeError(ErrorCode::InvalidState, "script schemas are unavailable"))
																	   : service->GetFields(attached.Script.GetHandle());
								if (!script)
								{
									ImGui::TextWrapped("Script fields: %s", script.error().GetMessageText().c_str());
									return;
								}
								if ((*script)->Kind != ScriptKind::Behaviour)
								{
									ImGui::TextWrapped("Assign a Behaviour script to edit its exposed properties.");
									return;
								}
								auto schemas = ScriptFieldSchemaSource::Create({ { attached.Script.GetHandle(), *script } });
								if (!schemas)
								{
									ImGui::TextWrapped("Script fields: %s", schemas.error().GetMessageText().c_str());
									return;
								}
								bool sameScript = true;
								for (const UUID id : selection)
								{
									const ScriptSlot* other = selectedSlot(id);
									sameScript &= other != nullptr && other->Script == attached.Script;
								}
								if (!sameScript)
								{
									ImGui::TextWrapped("Select objects with the same Behaviour to edit script fields together.");
									return;
								}
								ResolveContext scriptResolve = resolve;
								scriptResolve.Owner = &attached;
								scriptResolve.OwnerType = slotType;
								scriptResolve.Schemas = schemas->get();
								for (const auto& declaration : (*script)->Fields)
								{
									if (declaration.Meta.Hidden)
										continue;
									const auto descriptor = (*schemas)->FindField(attached.Script.GetHandle(), declaration.Name);
									if (!descriptor)
										continue;
									bool invalid = false;
									const auto effective = [&declaration, &descriptor](const ScriptSlot& instance, bool& mismatch)
									{
										const auto found = instance.Fields.find(declaration.Name);
										if (found == instance.Fields.end())
											return declaration.DefaultValue;
										ValidationContext validation;
										(*descriptor)->ValidateJson(JsonReader(found->second.Get()), {}, validation);
										mismatch |= validation.HasErrors();
										return validation.HasErrors() ? declaration.DefaultValue : found->second;
									};
									const VariantValue initial = effective(attached, invalid);
									bool mixed = false;
									uint32_t mixedComponents = 0;
									for (const UUID id : selection)
									{
										const VariantValue other = effective(*selectedSlot(id), invalid);
										if (other.Get() != initial.Get())
										{
											mixed = true;
											mixedComponents |= Utils::InspectorComponentDifferences(Value::FromVariant(initial), Value::FromVariant(other));
										}
									}
									if (invalid)
										ImGui::TextWrapped("%s uses its default until its saved value is corrected.", Utils::EditorLabel(declaration.Name).c_str());
									FieldInfo variant({ .Name = declaration.Name, .Description = (*descriptor)->GetDescription(), .Type = fieldsField->GetType().GetElement(), .Meta = declaration.Meta, .Accessor = {}, .Resolver = fieldsField->GetResolver() });
									scriptResolve.Key = declaration.Name;
									drawField(variant, Value::FromVariant(initial), { .Entities = selection, .Component = "Script", .FieldPath = slotPath + ".Fields[" + declaration.Name + "]", .Target = sceneTarget },
										scriptResolve, mixed, mixedComponents, &declaration);
								}
								for (const auto& [name, value] : attached.Fields)
								{
									if (!(*schemas)->FindField(attached.Script.GetHandle(), name))
										ImGui::TextWrapped("Saved field not in this script: %s = %s (preserved)", name.c_str(), value.Get().dump().c_str());
								}
							};
							drawSlotFields();
							if (runtime && selection.size() == 1)
								DrawGraphSlotLiveValues(context, selection.front(), slotIndex, attached.Script.GetHandle());
							const std::string fieldsOverride = PrefabInstantiator::MakeScriptSlotField(static_cast<uint32_t>(slotIndex), "Fields");
							drawPrefabOverride("Script", fieldsOverride, fieldsOverride);
						}
						ImGui::PushID("ScriptSlot");
						ImGui::Separator();
						ImGui::BeginDisabled(editor.IsReadOnly());
						if (ImGui::Button("Add script", ImVec2(-1.0f, 0.0f)))
							changeScriptSlots(ScriptSlotChange::Append, 0);
						if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
							ImGui::SetTooltip("Add an empty slot after the last one, then pick its script");
						ImGui::EndDisabled();
						ImGui::PopID();
					}
					else
					{
						auto value = ComponentAccess::GetFieldValue(first, component->GetName(), field->GetName());
						if (!value)
							continue;
						bool mixed = false;
						uint32_t mixedComponents = 0;
						for (const UUID id : selection)
						{
							auto other = ComponentAccess::GetFieldValue(scene->FindEntityByID(id), component->GetName(), field->GetName());
							if (!other || *other != *value)
							{
								mixed = true;
								mixedComponents |= other ? Utils::InspectorComponentDifferences(*value, *other) : Utils::AllInspectorComponents;
							}
						}
						drawField(*field, std::move(*value), { .Entities = selection, .Component = component->GetName(), .FieldPath = field->GetName(), .Target = sceneTarget }, resolve, mixed, mixedComponents);
					}
					// The outermost instance records the overrides of every entity in it, nested instances' included, by path
					// (a Script list that changed length is one override of Scripts).
					drawPrefabOverride(component->GetName(), transform && field->GetName() == "EulerAngles" ? "Rotation" : field->GetName(), field->GetName());
				}
			}
			ImGui::PopID();
		}
		ImGui::Spacing();
		ImGui::BeginDisabled(editor.IsReadOnly());
		if (ImGui::Button("Add component", ImVec2(-1.0f, 0.0f)))
		{
			m_ComponentSearch.clear();
			ImGui::OpenPopup("AddComponent");
		}
		ImGui::SetNextWindowSize(ImVec2(std::min(ImGui::GetFontSize() * 24.0f, ImGui::GetIO().DisplaySize.x - 32.0f), 0.0f), ImGuiCond_Appearing);
		if (ImGui::BeginPopup("AddComponent"))
		{
			if (ImGui::IsWindowAppearing())
				ImGui::SetKeyboardFocusHere();
			ImGui::SetNextItemWidth(-1.0f);
			ImGui::InputTextWithHint("##ComponentSearch", "Search components", &m_ComponentSearch);
			std::vector<const ComponentInfo*> available;
			for (const ComponentInfo* component : editor.GetTypeRegistry().GetComponents())
			{
				const ComponentHostOps* ops = component->GetHostOps();
				if (!component->HasFlag(ComponentFlags::EditorVisible) || component->HasFlag(ComponentFlags::Hidden)
					|| component->HasFlag(ComponentFlags::EntityLevel) || ops == nullptr)
					continue;
				if (!Utils::InspectorReferenceMatches(Utils::EditorLabel(component->GetName()), m_ComponentSearch)
					&& !Utils::InspectorReferenceMatches(component->GetName(), m_ComponentSearch)
					&& !Utils::InspectorReferenceMatches(component->GetCategory(), m_ComponentSearch))
					continue;
				if (std::all_of(selection.begin(), selection.end(), [scene, ops](UUID id)
				{
					return ops->Has(scene->FindEntityByID(id));
				}))
					continue;
				available.push_back(component);
			}
			std::sort(available.begin(), available.end(), [](const auto* left, const auto* right)
			{
				return std::tie(left->GetCategory(), left->GetName()) < std::tie(right->GetCategory(), right->GetName());
			});
			if (available.empty())
				ImGui::TextWrapped("No matching components to add.");
			if (ImGui::BeginChild("Components", ImVec2(0.0f, ImGui::GetTextLineHeightWithSpacing() * 14.0f)))
			{
				std::string category;
				for (const ComponentInfo* component : available)
				{
					if (category != component->GetCategory())
					{
						category = component->GetCategory();
						Utils::EditorSectionHeading(Utils::EditorLabel(category));
					}
					ImGui::PushID(static_cast<int>(FNV1a32(component->GetName())));
					if (ImGui::Selectable(Utils::EditorLabel(component->GetName()).c_str()))
					{
						CancelEdit(context);
						Json commands = Json::array();
						for (const UUID id : selection)
						{
							if (!component->GetHostOps()->Has(scene->FindEntityByID(id)))
								commands.push_back(Json{ { "method", "entity.update" }, { "params", Json{ { "entity", id.ToString() }, { "components", Json{ { component->GetName(), Json::object() } } }, { "target", targetName } } } });
						}
						queue("edit.batch", Json{ { "label", "Add component" }, { "ops", std::move(commands) } });
						ImGui::CloseCurrentPopup();
					}
					ImGui::PopID();
				}
			}
			ImGui::EndChild();
			ImGui::EndPopup();
		}
		ImGui::EndDisabled();
		if (runtime)
			Utils::EndEditorPlayTint();
		finishFrame();
		return {};
	}

}
