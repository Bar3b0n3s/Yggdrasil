#include "EnginePCH.h"
#include "Engine/Asset/ReplayData.h"

#include "Engine/Asset/CookedFormat.h"
#include "Engine/Asset/StringTableData.h"
#include "Engine/Core/BinaryReader.h"
#include "Engine/Core/BinaryWriter.h"
#include "Engine/Core/FixedStepScheduler.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Json/JsonWriter.h"
#include "Engine/Core/Utf8.h"
#include "Engine/Core/VersionText.h"
#include "Engine/Platform/Input/InputState.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <format>
#include <limits>
#include <set>
#include <string_view>

namespace Engine {

	namespace {

		// M28 (decision 7): "Signal" from version 4, appended, so the cooked tags of the others keep their values.
		constexpr std::array<std::string_view, 10> EventTypes = { "Action", "Key", "MouseButton", "MouseMove", "MouseDelta", "Scroll", "GamepadButton", "GamepadAxis", "Text",
			"Signal" };
		constexpr std::array<std::string_view, 3> States = { "Down", "Up", "Tap" };

		Error Invalid(std::string pointer, std::string message)
		{
			return Error(ErrorCode::Validation, std::move(message)).WithLocation({ .File = {}, .JsonPointer = std::move(pointer), .Entity = {} });
		}

		Status Text(std::string_view value, std::string pointer, bool required = false)
		{
			if ((required && value.empty()) || value.size() > std::numeric_limits<uint32_t>::max() || !IsValidUtf8(value))
				return std::unexpected(Invalid(std::move(pointer), "expected valid UTF-8 text within the format length limit"));
			return {};
		}

		// A state hash as replays store it: exactly 16 lowercase hexadecimal digits.
		Status Hash(std::string_view value, std::string pointer)
		{
			const auto hash = UUID::FromString(value);
			if (!hash || hash->ToString() != value)
				return std::unexpected(Invalid(std::move(pointer), "expected 16 lowercase hexadecimal digits"));
			return {};
		}

		// A header tree's strings, nesting and numbers: fractional numbers within the float range that `numbers` Float (the
		// authored form, §6) writes, or any finite double for JsonNumbers::Double (the header's SaveData, M28 decision 7).
		Status CheckTree(const JsonReader& root, JsonNumbers numbers = JsonNumbers::Float)
		{
			std::vector<std::pair<JsonReader, size_t>> pending{ { root, 0 } };
			while (!pending.empty())
			{
				auto [reader, depth] = std::move(pending.back());
				pending.pop_back();
				if (reader.IsArray() || reader.IsObject())
				{
					if (depth >= MaxJsonDepth)
						return std::unexpected(reader.MakeLocatedError(ErrorCode::Validation, "JSON nesting limit exceeded"));
					if (reader.IsObject())
					{
						ENGINE_TRY_ASSIGN(auto names, reader.GetMemberNames());
						for (const auto& name : names)
						{
							ENGINE_TRY(Text(name, reader.GetPointer()));
							ENGINE_TRY_ASSIGN(auto child, reader.GetMember(name));
							pending.emplace_back(std::move(child), depth + 1);
						}
					}
					else
					{
						ENGINE_TRY_ASSIGN(size_t count, reader.GetArraySize());
						for (size_t i = 0; i < count; ++i)
						{
							ENGINE_TRY_ASSIGN(auto child, reader.GetElement(i));
							pending.emplace_back(std::move(child), depth + 1);
						}
					}
				}
				else if (reader.GetType() == JsonType::Float)
				{
					if (numbers == JsonNumbers::Double)
						ENGINE_TRY(reader.ReadDouble());
					else
						ENGINE_TRY(reader.ReadFloat());
				}
				else if (reader.GetType() == JsonType::String)
				{
					ENGINE_TRY_ASSIGN(auto value, reader.ReadString());
					ENGINE_TRY(Text(value, reader.GetPointer()));
				}
			}
			return {};
		}

		Status Unknown(const JsonReader& reader, std::span<const std::string_view> keys, ReplayLoadReport& report, bool strict)
		{
			ENGINE_TRY_ASSIGN(auto unknown, reader.FindUnknownMembers(keys));
			for (const auto& key : unknown)
			{
				const auto pointer = JsonReader::AppendPointer(reader.GetPointer(), key);
				const auto message = std::format("unknown replay member '{}'", key);
				report.Diagnostics.push_back({ strict ? DiagnosticSeverity::Error : DiagnosticSeverity::Warning, {}, pointer, message, {}, {} });
				if (strict)
					return std::unexpected(Invalid(pointer, message));
			}
			return {};
		}

		Json EventJson(const ReplayEvent& e)
		{
			Json j = { { "Tick", e.Tick }, { "Type", e.Type } };
			if (e.Type == "Action" || e.Type == "Signal" || !e.Name.empty())
				j["Name"] = e.Name;
			if (e.State)
				j["State"] = *e.State;
			if (e.Value)
				j["Value"] = *e.Value;
			if (e.Type == "Key" || !e.KeyName.empty())
				j["Key"] = e.KeyName;
			if (e.Type == "MouseButton" || e.Type == "GamepadButton" || !e.ButtonName.empty())
				j["Button"] = e.ButtonName;
			if (e.Type == "GamepadButton" || e.Type == "GamepadAxis" || e.Gamepad != 0)
				j["Gamepad"] = e.Gamepad;
			if (e.Type == "GamepadAxis" || !e.AxisName.empty())
				j["Axis"] = e.AxisName;
			if (e.Position)
				j["Position"] = { e.Position->x, e.Position->y };
			if (e.Delta)
				j["Delta"] = { e.Delta->x, e.Delta->y };
			if (e.Type == "Text" || !e.Text.empty())
				j["Text"] = e.Text;
			return j;
		}

		Result<ReplayEvent> ReadEvent(const JsonReader& r)
		{
			ReplayEvent e;
			ENGINE_TRY_ASSIGN(e.Tick, r.ReadMember<uint64_t>("Tick"));
			ENGINE_TRY_ASSIGN(e.Type, r.ReadMember<std::string>("Type"));
			if (std::find(EventTypes.begin(), EventTypes.end(), e.Type) == EventTypes.end())
				return std::unexpected(Invalid(r.GetPointer() + "/Type", "unknown or noncanonical replay event type"));
			std::vector<std::string_view> allowed{ "Tick", "Type" };
			const auto string = [&r, &allowed](std::string_view key, std::string& out) -> Status
			{
				allowed.push_back(key);
				ENGINE_TRY_ASSIGN(out, r.ReadMember<std::string>(key));
				return Text(out, JsonReader::AppendPointer(r.GetPointer(), key), true);
			};
			const auto vector = [&r, &allowed](std::string_view key, std::optional<glm::vec2>& out) -> Status
			{
				allowed.push_back(key);
				ENGINE_TRY_ASSIGN(auto v, r.GetMember(key));
				ENGINE_TRY_ASSIGN(size_t count, v.GetArraySize());
				if (count != 2)
					return std::unexpected(v.MakeLocatedError(ErrorCode::Validation, "expected two finite coordinates"));
				ENGINE_TRY_ASSIGN(auto x, v.GetElement(0));
				ENGINE_TRY_ASSIGN(auto y, v.GetElement(1));
				ENGINE_TRY_ASSIGN(float xv, x.ReadFloat());
				ENGINE_TRY_ASSIGN(float yv, y.ReadFloat());
				out = glm::vec2(xv, yv);
				return {};
			};
			if (e.Type == "Action" || e.Type == "Signal")
				ENGINE_TRY(string("Name", e.Name));
			if (e.Type == "Signal" && (e.Name.empty() || e.Name.size() > MaxReplaySignalNameBytes))
				return std::unexpected(Invalid(r.GetPointer() + "/Name", std::format("a signal's name holds 1 to {} bytes", MaxReplaySignalNameBytes)));
			if (e.Type == "Key")
			{
				ENGINE_TRY(string("Key", e.KeyName));
				const auto code = KeyFromString(e.KeyName);
				if (!code || *code == Key::None || KeyToString(*code) != e.KeyName)
					return std::unexpected(Invalid(r.GetPointer() + "/Key", "unknown or noncanonical key"));
			}
			if (e.Type == "MouseButton" || e.Type == "GamepadButton")
			{
				ENGINE_TRY(string("Button", e.ButtonName));
				const auto mouse = MouseButtonFromString(e.ButtonName);
				const auto pad = GamepadButtonFromString(e.ButtonName);
				if ((e.Type == "MouseButton" && (!mouse || MouseButtonToString(*mouse) != e.ButtonName)) || (e.Type == "GamepadButton" && (!pad || GamepadButtonToString(*pad) != e.ButtonName)))
					return std::unexpected(Invalid(r.GetPointer() + "/Button", "unknown or noncanonical button"));
			}
			if (e.Type == "GamepadAxis")
			{
				ENGINE_TRY(string("Axis", e.AxisName));
				const auto axis = GamepadAxisFromString(e.AxisName);
				if (!axis || GamepadAxisToString(*axis) != e.AxisName)
					return std::unexpected(Invalid(r.GetPointer() + "/Axis", "unknown or noncanonical axis"));
			}
			if (e.Type == "GamepadAxis" || e.Type == "GamepadButton")
			{
				allowed.push_back("Gamepad");
				ENGINE_TRY_ASSIGN(e.Gamepad, r.ReadMember<uint32_t>("Gamepad"));
				if (e.Gamepad >= MaxGamepads)
					return std::unexpected(Invalid(r.GetPointer() + "/Gamepad", "gamepad index out of range"));
			}
			if (e.Type == "GamepadAxis" || (e.Type == "Action" && r.HasMember("Value")))
			{
				allowed.push_back("Value");
				ENGINE_TRY_ASSIGN(float value, r.ReadMember<float>("Value"));
				const float minimum = e.Type == "GamepadAxis" && (e.AxisName == "LeftTrigger" || e.AxisName == "RightTrigger") ? 0.0f : -1.0f;
				if (value < minimum || value > 1.0f)
					return std::unexpected(Invalid(r.GetPointer() + "/Value", "input value out of range"));
				e.Value = value;
			}
			else if (e.Type == "Action" || e.Type == "Key" || e.Type == "MouseButton" || e.Type == "GamepadButton")
			{
				allowed.push_back("State");
				ENGINE_TRY_ASSIGN(auto state, r.ReadMember<std::string>("State"));
				if (std::find(States.begin(), States.end(), state) == States.end())
					return std::unexpected(Invalid(r.GetPointer() + "/State", "expected Down, Up or Tap"));
				e.State = std::move(state);
			}
			if (e.Type == "MouseMove" || (e.Type == "MouseButton" && r.HasMember("Position")))
				ENGINE_TRY(vector("Position", e.Position));
			if (e.Type == "MouseDelta" || e.Type == "Scroll")
				ENGINE_TRY(vector("Delta", e.Delta));
			if (e.Type == "Text")
				ENGINE_TRY(string("Text", e.Text));
			ENGINE_TRY_ASSIGN(auto extra, r.FindUnknownMembers(allowed));
			if (!extra.empty())
				return std::unexpected(Invalid(JsonReader::AppendPointer(r.GetPointer(), extra.front()), "member is not valid for this event type"));
			return e;
		}

		void WriteEvent(BinaryWriter& w, const ReplayEvent& e)
		{
			w.WriteU64(e.Tick);
			w.WriteU8(static_cast<uint8_t>(std::find(EventTypes.begin(), EventTypes.end(), e.Type) - EventTypes.begin()));
			const auto state = [&w, &e]()
			{
				w.WriteU8(static_cast<uint8_t>(std::find(States.begin(), States.end(), *e.State) - States.begin()));
			};
			const auto vector = [&w](glm::vec2 v)
			{
				w.WriteF32(v.x);
				w.WriteF32(v.y);
			};
			if (e.Type == "Action")
			{
				w.WriteString(e.Name);
				w.WriteBool(e.Value.has_value());
				if (e.Value)
					w.WriteF32(*e.Value);
				else
					state();
			}
			else if (e.Type == "Key")
			{
				w.WriteString(e.KeyName);
				state();
			}
			else if (e.Type == "MouseButton")
			{
				w.WriteString(e.ButtonName);
				state();
				w.WriteBool(e.Position.has_value());
				if (e.Position)
					vector(*e.Position);
			}
			else if (e.Type == "MouseMove")
				vector(*e.Position);
			else if (e.Type == "MouseDelta" || e.Type == "Scroll")
				vector(*e.Delta);
			else if (e.Type == "GamepadButton")
			{
				w.WriteU32(e.Gamepad);
				w.WriteString(e.ButtonName);
				state();
			}
			else if (e.Type == "Signal")
				w.WriteString(e.Name);
			else if (e.Type == "GamepadAxis")
			{
				w.WriteU32(e.Gamepad);
				w.WriteString(e.AxisName);
				w.WriteF32(*e.Value);
			}
			else
				w.WriteString(e.Text);
		}

		Result<ReplayEvent> ReadEvent(BinaryReader& r)
		{
			ReplayEvent e;
			ENGINE_TRY_ASSIGN(e.Tick, r.ReadU64());
			ENGINE_TRY_ASSIGN(uint8_t kind, r.ReadU8());
			if (kind >= EventTypes.size())
				return std::unexpected(Invalid("/Events", "invalid event tag"));
			e.Type = EventTypes[kind];
			const auto state = [&r, &e]() -> Status
			{
				ENGINE_TRY_ASSIGN(uint8_t tag, r.ReadU8());
				if (tag >= States.size())
					return std::unexpected(Invalid("/Events", "invalid state tag"));
				e.State = States[tag];
				return {};
			};
			const auto vector = [&r]() -> Result<glm::vec2>
			{
				ENGINE_TRY_ASSIGN(float x, r.ReadF32());
				ENGINE_TRY_ASSIGN(float y, r.ReadF32());
				return glm::vec2(x, y);
			};
			if (kind == 0)
			{
				ENGINE_TRY_ASSIGN(e.Name, r.ReadString());
				ENGINE_TRY_ASSIGN(bool hasValue, r.ReadBool());
				if (hasValue)
				{
					ENGINE_TRY_ASSIGN(float value, r.ReadF32());
					e.Value = value;
				}
				else
					ENGINE_TRY(state());
			}
			else if (kind == 1)
			{
				ENGINE_TRY_ASSIGN(e.KeyName, r.ReadString());
				ENGINE_TRY(state());
			}
			else if (kind == 2)
			{
				ENGINE_TRY_ASSIGN(e.ButtonName, r.ReadString());
				ENGINE_TRY(state());
				ENGINE_TRY_ASSIGN(bool hasPosition, r.ReadBool());
				if (hasPosition)
				{
					ENGINE_TRY_ASSIGN(auto value, vector());
					e.Position = value;
				}
			}
			else if (kind == 3)
			{
				ENGINE_TRY_ASSIGN(auto value, vector());
				e.Position = value;
			}
			else if (kind == 4 || kind == 5)
			{
				ENGINE_TRY_ASSIGN(auto value, vector());
				e.Delta = value;
			}
			else if (kind == 6)
			{
				ENGINE_TRY_ASSIGN(e.Gamepad, r.ReadU32());
				ENGINE_TRY_ASSIGN(e.ButtonName, r.ReadString());
				ENGINE_TRY(state());
			}
			else if (kind == 7)
			{
				ENGINE_TRY_ASSIGN(e.Gamepad, r.ReadU32());
				ENGINE_TRY_ASSIGN(e.AxisName, r.ReadString());
				ENGINE_TRY_ASSIGN(float value, r.ReadF32());
				e.Value = value;
			}
			else if (kind == 9)
			{
				ENGINE_TRY_ASSIGN(e.Name, r.ReadString());
			}
			else
			{
				ENGINE_TRY_ASSIGN(e.Text, r.ReadString());
			}
			return e;
		}

		// --- The start fingerprint (version 3; Docs/Decisions/0030-m19-contract.md decision 2) --------------------------

		Status ValidateFingerprint(const ReplayFingerprint& fingerprint)
		{
			if (fingerprint.Entities.size() > std::numeric_limits<uint32_t>::max() || fingerprint.Assets.size() > std::numeric_limits<uint32_t>::max())
				return std::unexpected(Invalid("/Fingerprint", "fingerprint item count exceeds format limit"));
			UUID previous{};
			for (size_t i = 0; i < fingerprint.Entities.size(); ++i)
			{
				const ReplayEntityFingerprint& entity = fingerprint.Entities[i];
				const std::string pointer = std::format("/Fingerprint/Entities/{}", i);
				if (!entity.Entity.IsValid() || (i > 0 && entity.Entity.GetValue() <= previous.GetValue()))
					return std::unexpected(Invalid(pointer + "/Id", "fingerprint entities need valid ids in strictly increasing order"));
				previous = entity.Entity;
				ENGINE_TRY(Text(entity.Path, pointer + "/Path"));
				ENGINE_TRY(Hash(entity.Hash, pointer + "/Hash"));
				if (entity.Components.size() > std::numeric_limits<uint32_t>::max())
					return std::unexpected(Invalid(pointer + "/Components", "fingerprint component count exceeds format limit"));
				std::set<std::string_view> names;
				for (const ReplayComponentFingerprint& component : entity.Components)
				{
					const std::string componentPointer = JsonReader::AppendPointer(pointer + "/Components", component.Component);
					ENGINE_TRY(Text(component.Component, pointer + "/Components", true));
					if (!names.insert(component.Component).second)
						return std::unexpected(Invalid(componentPointer, std::format("component '{}' is listed twice", component.Component)));
					ENGINE_TRY(Hash(component.Hash, componentPointer));
				}
			}
			AssetHandle previousHandle{};
			for (size_t i = 0; i < fingerprint.Assets.size(); ++i)
			{
				const ReplayAssetFingerprint& asset = fingerprint.Assets[i];
				const std::string pointer = std::format("/Fingerprint/Assets/{}", i);
				if (!asset.Handle.IsValid() || (i > 0 && asset.Handle.GetValue() <= previousHandle.GetValue()))
					return std::unexpected(Invalid(pointer + "/Handle", "fingerprint assets need valid handles in strictly increasing order"));
				previousHandle = asset.Handle;
				ENGINE_TRY(Text(asset.Path, pointer + "/Path"));
				ENGINE_TRY(Text(asset.Type, pointer + "/Type", true));
				ENGINE_TRY(Hash(asset.Hash, pointer + "/Hash"));
			}
			return {};
		}

		Json FingerprintJson(const ReplayFingerprint& fingerprint)
		{
			Json entities = Json::array();
			for (const ReplayEntityFingerprint& entity : fingerprint.Entities)
			{
				Json components = Json::object();
				for (const ReplayComponentFingerprint& component : entity.Components)
					components[component.Component] = component.Hash;
				entities.push_back({ { "Id", entity.Entity.ToString() }, { "Path", entity.Path }, { "Hash", entity.Hash }, { "Components", std::move(components) } });
			}
			Json assets = Json::array();
			for (const ReplayAssetFingerprint& asset : fingerprint.Assets)
				assets.push_back({ { "Handle", asset.Handle.ToString() }, { "Path", asset.Path }, { "Type", asset.Type }, { "Hash", asset.Hash } });
			return { { "Entities", std::move(entities) }, { "Assets", std::move(assets) } };
		}

		Result<std::optional<ReplayFingerprint>> ReadFingerprint(const JsonReader& reader, ReplayLoadReport& report, bool strict)
		{
			if (reader.IsNull())
				return std::optional<ReplayFingerprint>();
			ENGINE_TRY(reader.ExpectType(JsonType::Object));
			constexpr std::array<std::string_view, 2> Keys = { "Entities", "Assets" };
			ENGINE_TRY(Unknown(reader, Keys, report, strict));
			ReplayFingerprint fingerprint;
			ENGINE_TRY_ASSIGN(const JsonReader entities, reader.GetMember("Entities"));
			ENGINE_TRY_ASSIGN(const size_t entityCount, entities.GetArraySize());
			constexpr std::array<std::string_view, 4> EntityKeys = { "Id", "Path", "Hash", "Components" };
			for (size_t i = 0; i < entityCount; ++i)
			{
				ENGINE_TRY_ASSIGN(const JsonReader item, entities.GetElement(i));
				ENGINE_TRY(Unknown(item, EntityKeys, report, strict));
				ReplayEntityFingerprint entity;
				ENGINE_TRY_ASSIGN(entity.Entity, item.ReadMember<UUID>("Id"));
				ENGINE_TRY_ASSIGN(entity.Path, item.ReadMember<std::string>("Path"));
				ENGINE_TRY_ASSIGN(entity.Hash, item.ReadMember<std::string>("Hash"));
				ENGINE_TRY_ASSIGN(const JsonReader components, item.GetMember("Components"));
				ENGINE_TRY(components.ExpectType(JsonType::Object));
				// In the file's order, one pass: a member lookup by name would make a long list quadratic.
				const Json& members = components.GetValue();
				for (auto member = members.begin(); member != members.end(); ++member)
				{
					ReplayComponentFingerprint component;
					component.Component = member.key();
					ENGINE_TRY_ASSIGN(component.Hash, JsonReader(member.value(), JsonReader::AppendPointer(components.GetPointer(), member.key())).ReadString());
					entity.Components.push_back(std::move(component));
				}
				fingerprint.Entities.push_back(std::move(entity));
			}
			ENGINE_TRY_ASSIGN(const JsonReader assets, reader.GetMember("Assets"));
			ENGINE_TRY_ASSIGN(const size_t assetCount, assets.GetArraySize());
			constexpr std::array<std::string_view, 4> AssetKeys = { "Handle", "Path", "Type", "Hash" };
			for (size_t i = 0; i < assetCount; ++i)
			{
				ENGINE_TRY_ASSIGN(const JsonReader item, assets.GetElement(i));
				ENGINE_TRY(Unknown(item, AssetKeys, report, strict));
				ReplayAssetFingerprint asset;
				ENGINE_TRY_ASSIGN(asset.Handle, item.ReadMember<UUID>("Handle"));
				ENGINE_TRY_ASSIGN(asset.Path, item.ReadMember<std::string>("Path"));
				ENGINE_TRY_ASSIGN(asset.Type, item.ReadMember<std::string>("Type"));
				ENGINE_TRY_ASSIGN(asset.Hash, item.ReadMember<std::string>("Hash"));
				fingerprint.Assets.push_back(std::move(asset));
			}
			return std::optional<ReplayFingerprint>(std::move(fingerprint));
		}

		// The state and fingerprint hashes are validated before cooking, so each parses.
		uint64_t HashValue(std::string_view hash)
		{
			return UUID::FromString(hash).value_or(UUID()).GetValue();
		}

		void WriteFingerprint(BinaryWriter& w, const std::optional<ReplayFingerprint>& fingerprint)
		{
			w.WriteU8(fingerprint.has_value() ? 1 : 0);
			if (!fingerprint)
				return;
			w.WriteU32(static_cast<uint32_t>(fingerprint->Entities.size()));
			for (const ReplayEntityFingerprint& entity : fingerprint->Entities)
			{
				w.WriteU64(entity.Entity.GetValue());
				w.WriteString(entity.Path);
				w.WriteU64(HashValue(entity.Hash));
				w.WriteU32(static_cast<uint32_t>(entity.Components.size()));
				for (const ReplayComponentFingerprint& component : entity.Components)
				{
					w.WriteString(component.Component);
					w.WriteU64(HashValue(component.Hash));
				}
			}
			w.WriteU32(static_cast<uint32_t>(fingerprint->Assets.size()));
			for (const ReplayAssetFingerprint& asset : fingerprint->Assets)
			{
				w.WriteU64(asset.Handle.GetValue());
				w.WriteString(asset.Path);
				w.WriteString(asset.Type);
				w.WriteU64(HashValue(asset.Hash));
			}
		}

		Result<std::optional<ReplayFingerprint>> ReadFingerprint(BinaryReader& r)
		{
			ENGINE_TRY_ASSIGN(const uint8_t present, r.ReadU8());
			if (present > 1)
				return std::unexpected(Invalid("/Fingerprint", "invalid fingerprint tag"));
			if (present == 0)
				return std::optional<ReplayFingerprint>();
			ReplayFingerprint fingerprint;
			// The smallest entity record is 24 bytes (id, empty path, hash, no component), a component 12 and an asset 24.
			ENGINE_TRY_ASSIGN(const uint32_t entityCount, r.ReadU32());
			if (entityCount > r.GetRemaining() / 24)
				return std::unexpected(Invalid("/Fingerprint/Entities", "fingerprint entity count exceeds remaining payload"));
			for (uint32_t i = 0; i < entityCount; ++i)
			{
				ReplayEntityFingerprint entity;
				ENGINE_TRY_ASSIGN(const uint64_t id, r.ReadU64());
				entity.Entity = UUID(id);
				ENGINE_TRY_ASSIGN(entity.Path, r.ReadString());
				ENGINE_TRY_ASSIGN(const uint64_t hash, r.ReadU64());
				entity.Hash = UUID(hash).ToString();
				ENGINE_TRY_ASSIGN(const uint32_t componentCount, r.ReadU32());
				if (componentCount > r.GetRemaining() / 12)
					return std::unexpected(Invalid("/Fingerprint/Entities", "fingerprint component count exceeds remaining payload"));
				for (uint32_t c = 0; c < componentCount; ++c)
				{
					ReplayComponentFingerprint component;
					ENGINE_TRY_ASSIGN(component.Component, r.ReadString());
					ENGINE_TRY_ASSIGN(const uint64_t componentHash, r.ReadU64());
					component.Hash = UUID(componentHash).ToString();
					entity.Components.push_back(std::move(component));
				}
				fingerprint.Entities.push_back(std::move(entity));
			}
			ENGINE_TRY_ASSIGN(const uint32_t assetCount, r.ReadU32());
			if (assetCount > r.GetRemaining() / 24)
				return std::unexpected(Invalid("/Fingerprint/Assets", "fingerprint asset count exceeds remaining payload"));
			for (uint32_t i = 0; i < assetCount; ++i)
			{
				ReplayAssetFingerprint asset;
				ENGINE_TRY_ASSIGN(const uint64_t handle, r.ReadU64());
				asset.Handle = UUID(handle);
				ENGINE_TRY_ASSIGN(asset.Path, r.ReadString());
				ENGINE_TRY_ASSIGN(asset.Type, r.ReadString());
				ENGINE_TRY_ASSIGN(const uint64_t hash, r.ReadU64());
				asset.Hash = UUID(hash).ToString();
				fingerprint.Assets.push_back(std::move(asset));
			}
			return std::optional<ReplayFingerprint>(std::move(fingerprint));
		}

		// --- The game's version and the divergence record (version 6; Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md
		// decisions 3E and 3G) -----------------------------------------------------------------------------------------------

		Status ValidateGame(const ReplayGameVersion& game)
		{
			if (!ParseVersionTriple(game.Version).has_value())
				return std::unexpected(Invalid("/Game/Version", "the game's version must be three decimal parts of at most 65535 without signs or leading zeros"));
			if (!IsBuildLabel(game.Label))
				return std::unexpected(Invalid("/Game/Label", std::format("a build label is empty or 1 to {} ASCII letters, digits, '-' and '.'", MaxBuildLabelBytes)));
			ENGINE_TRY(Text(game.EngineVersion, "/Game/EngineVersion"));
			return {};
		}

		// The checkpoint member and the final member of a document's divergence form.
		std::string_view GetCheckpointMember(ReplayDivergenceMode mode)
		{
			return mode == ReplayDivergenceMode::Exact ? "Changes" : "Sketch";
		}

		std::string_view GetFinalMember(ReplayDivergenceMode mode)
		{
			return mode == ReplayDivergenceMode::Exact ? "FinalChanges" : "FinalSketch";
		}

		Status ValidateDivergence(const ReplayDocument& d)
		{
			if (!d.Divergence.has_value())
			{
				for (size_t i = 0; i < d.Checkpoints.size(); ++i)
				{
					if (d.Checkpoints[i].Divergence.has_value())
						return std::unexpected(Invalid(std::format("/Checkpoints/{}", i), "a checkpoint holds a divergence table, but the replay's Divergence is null"));
				}
				if (d.FinalDivergence.has_value())
					return std::unexpected(Invalid("/Divergence", "the final tick holds a divergence table, but the replay's Divergence is null"));
				return {};
			}
			const ReplayDivergenceMode mode = *d.Divergence;
			ReplayDivergenceDeltaReader chain;
			const auto check = [mode, &chain](const std::vector<std::byte>& blob, std::string pointer) -> Status
			{
				if (blob.size() > std::numeric_limits<uint32_t>::max())
					return std::unexpected(Invalid(std::move(pointer), "a divergence table exceeds the format's length limit"));
				Status valid = mode == ReplayDivergenceMode::Sketch ? ValidateReplayDivergenceSketch(blob) : chain.Apply(blob);
				if (!valid)
					return std::unexpected(Invalid(std::move(pointer), valid.error().GetMessageText()));
				return {};
			};
			for (size_t i = 0; i < d.Checkpoints.size(); ++i)
			{
				if (d.Checkpoints[i].Divergence.has_value())
					ENGINE_TRY(check(*d.Checkpoints[i].Divergence, std::format("/Checkpoints/{}/{}", i, GetCheckpointMember(mode))));
			}
			if (d.FinalDivergence.has_value())
				ENGINE_TRY(check(*d.FinalDivergence, std::format("/{}", GetFinalMember(mode))));
			return {};
		}

		Json BlobJson(const std::optional<std::vector<std::byte>>& blob)
		{
			return blob.has_value() ? Json(EncodeReplayDivergenceText(*blob)) : Json(nullptr);
		}

		Result<std::optional<std::vector<std::byte>>> ReadBlob(const JsonReader& reader)
		{
			if (reader.IsNull())
				return std::optional<std::vector<std::byte>>();
			ENGINE_TRY_ASSIGN(const std::string text, reader.ReadString());
			std::optional<std::vector<std::byte>> blob = DecodeReplayDivergenceText(text);
			if (!blob.has_value())
				return std::unexpected(Invalid(reader.GetPointer(), "expected a divergence table as canonical base64 (RFC 4648, with padding) or null"));
			return blob;
		}

		Json GameJson(const std::optional<ReplayGameVersion>& game)
		{
			if (!game.has_value())
				return Json(nullptr);
			return { { "Version", game->Version }, { "Label", game->Label }, { "Development", game->Development }, { "EngineVersion", game->EngineVersion } };
		}

		Result<std::optional<ReplayGameVersion>> ReadGame(const JsonReader& reader, ReplayLoadReport& report, bool strict)
		{
			if (reader.IsNull())
				return std::optional<ReplayGameVersion>();
			ENGINE_TRY(reader.ExpectType(JsonType::Object));
			constexpr std::array<std::string_view, 4> Keys = { "Version", "Label", "Development", "EngineVersion" };
			ENGINE_TRY(Unknown(reader, Keys, report, strict));
			ReplayGameVersion game;
			ENGINE_TRY_ASSIGN(game.Version, reader.ReadMember<std::string>("Version"));
			ENGINE_TRY_ASSIGN(game.Label, reader.ReadMember<std::string>("Label"));
			ENGINE_TRY_ASSIGN(game.Development, reader.ReadMember<bool>("Development"));
			ENGINE_TRY_ASSIGN(game.EngineVersion, reader.ReadMember<std::string>("EngineVersion"));
			return std::optional<ReplayGameVersion>(std::move(game));
		}

		void WriteBlob(BinaryWriter& w, const std::optional<std::vector<std::byte>>& blob)
		{
			w.WriteU32(blob.has_value() ? static_cast<uint32_t>(blob->size()) : 0U);
			if (blob.has_value())
				w.WriteBytes(*blob);
		}

		Result<std::optional<std::vector<std::byte>>> ReadBlob(BinaryReader& r, std::string_view pointer)
		{
			ENGINE_TRY_ASSIGN(const uint32_t length, r.ReadU32());
			if (length == 0)
				return std::optional<std::vector<std::byte>>();
			if (length > r.GetRemaining())
				return std::unexpected(Invalid(std::string(pointer), "divergence table length exceeds remaining payload"));
			ENGINE_TRY_ASSIGN(const std::span<const std::byte> bytes, r.ReadBytes(length));
			return std::optional<std::vector<std::byte>>(std::vector<std::byte>(bytes.begin(), bytes.end()));
		}

	}

	ReplayData::ReplayData()
		: Asset(StaticType)
	{
	}

	Status ValidateReplayDocument(const ReplayDocument& d)
	{
		if (d.Version > ReplayFormatVersion)
			return std::unexpected(Error(ErrorCode::UnsupportedVersion, "unsupported replay version").WithLocation({ .File = {}, .JsonPointer = "/Version", .Entity = {} }));
		if (d.Version != ReplayFormatVersion)
			return std::unexpected(Invalid("/Version", "invalid replay version"));
		if (!d.Header.Scene.Handle.IsValid())
			return std::unexpected(Invalid("/Scene/Handle", "replay needs a valid starting scene asset handle"));
		ENGINE_TRY(Text(d.Header.Scene.Path, "/Scene/Path"));
		ENGINE_TRY(Text(d.Header.EngineVersion, "/EngineVersion", true));
		ENGINE_TRY(Text(d.Header.Config, "/Config", true));
		if (d.Header.FixedHz == 0 || d.Header.FixedHz > FrameLoopConfig::MaxFixedHz)
			return std::unexpected(Invalid("/FixedHz", "fixed rate out of range"));
		if (!d.Header.Parameters.IsNull())
		{
			JsonReader parameters(d.Header.Parameters.Get(), "/Parameters");
			ENGINE_TRY(parameters.ExpectType(JsonType::Object));
			ENGINE_TRY(CheckTree(parameters));
		}
		if (!d.Header.SaveData.IsNull())
		{
			JsonReader saveData(d.Header.SaveData.Get(), "/SaveData");
			ENGINE_TRY(saveData.ExpectType(JsonType::Object));
			ENGINE_TRY(CheckTree(saveData, JsonNumbers::Double));
		}
		// M38 (Docs/Decisions/0055-m38-runtime-locale.md decision 5): the start locale, empty or a tag.
		if (d.Header.Locale.has_value() && !d.Header.Locale->empty() && !IsLocaleTag(*d.Header.Locale))
			return std::unexpected(Invalid("/Locale", std::format("the start locale must be empty or a locale tag of 1 to {} ASCII letters, digits and '-' starting with a letter", MaxStringTableLocaleBytes)));
		ENGINE_TRY(Hash(d.FinalStateHash, "/FinalStateHash"));
		if (d.Events.size() > std::numeric_limits<uint32_t>::max() || d.Expect.size() > std::numeric_limits<uint32_t>::max()
			|| d.Checkpoints.size() > std::numeric_limits<uint32_t>::max())
			return std::unexpected(Invalid("", "replay item count exceeds format limit"));
		uint64_t previous = 0;
		for (size_t i = 0; i < d.Events.size(); ++i)
		{
			const auto& e = d.Events[i];
			const auto pointer = std::format("/Events/{}", i);
			if (e.Tick < previous || e.Tick >= d.FinalTick)
				return std::unexpected(Invalid(pointer + "/Tick", "events must be ordered and precede FinalTick"));
			previous = e.Tick;
			const Json value = EventJson(e);
			ENGINE_TRY(ReadEvent(JsonReader(value, pointer)));
		}
		previous = 0;
		for (size_t i = 0; i < d.Expect.size(); ++i)
		{
			const auto& e = d.Expect[i];
			const auto pointer = std::format("/Expect/{}", i);
			if (e.Tick < previous || e.Tick > d.FinalTick)
				return std::unexpected(Invalid(pointer + "/Tick", "expectations must be ordered and at or before FinalTick"));
			previous = e.Tick;
			ENGINE_TRY(Text(e.Luau, pointer + "/Luau", true));
		}
		previous = 0;
		for (size_t i = 0; i < d.Checkpoints.size(); ++i)
		{
			const auto& checkpoint = d.Checkpoints[i];
			const auto pointer = std::format("/Checkpoints/{}", i);
			if (checkpoint.Tick <= previous || checkpoint.Tick >= d.FinalTick)
				return std::unexpected(Invalid(pointer + "/Tick", "checkpoint ticks must increase strictly, after tick 0 and before FinalTick"));
			previous = checkpoint.Tick;
			ENGINE_TRY(Hash(checkpoint.StateHash, pointer + "/StateHash"));
		}
		if (d.Fingerprint)
			ENGINE_TRY(ValidateFingerprint(*d.Fingerprint));
		// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decisions 3E and 3G).
		if (d.Header.Game.has_value())
			ENGINE_TRY(ValidateGame(*d.Header.Game));
		ENGINE_TRY(ValidateDivergence(d));
		return {};
	}

	Result<ReplayDocument> ReplayFromJson(const Json& document, ReplayLoadReport& report, bool strictUnknowns)
	{
		report = {};
		const JsonReader root(document);
		ReplayDocument d;
		ENGINE_TRY_ASSIGN(const uint32_t fileVersion, root.ReadFormatHeader(ReplayFormatName, 1, ReplayFormatVersion));
		report.FileVersion = fileVersion;
		// Version 1 had no Checkpoints and versions 1 and 2 no Fingerprint: they migrate to the current version with none
		// (a member of either name is unknown where its version has none).
		d.Version = ReplayFormatVersion;
		const bool hasCheckpoints = fileVersion >= 2;
		const bool hasFingerprint = fileVersion >= ReplayFingerprintFormatVersion;
		const bool hasSaveData = fileVersion >= ReplaySaveDataFormatVersion;
		const bool hasLocale = fileVersion >= ReplayLocaleFormatVersion;
		const bool hasGame = fileVersion >= ReplayGameFormatVersion;
		constexpr std::array<std::string_view, 20> Keys = { "Format", "Version", "Scene", "Parameters", "Seed", "FixedHz", "EngineVersion", "Config", "SaveData", "Locale", "Game", "Fingerprint", "Divergence", "Events", "Expect", "Checkpoints", "FinalTick", "FinalStateHash", "FinalSketch", "FinalChanges" };
		constexpr std::array<std::string_view, 16> KeysVersion5 = { "Format", "Version", "Scene", "Parameters", "Seed", "FixedHz", "EngineVersion", "Config", "SaveData", "Locale", "Fingerprint", "Events", "Expect", "Checkpoints", "FinalTick", "FinalStateHash" };
		constexpr std::array<std::string_view, 15> KeysVersion4 = { "Format", "Version", "Scene", "Parameters", "Seed", "FixedHz", "EngineVersion", "Config", "SaveData", "Fingerprint", "Events", "Expect", "Checkpoints", "FinalTick", "FinalStateHash" };
		constexpr std::array<std::string_view, 14> KeysVersion3 = { "Format", "Version", "Scene", "Parameters", "Seed", "FixedHz", "EngineVersion", "Config", "Fingerprint", "Events", "Expect", "Checkpoints", "FinalTick", "FinalStateHash" };
		constexpr std::array<std::string_view, 13> KeysVersion2 = { "Format", "Version", "Scene", "Parameters", "Seed", "FixedHz", "EngineVersion", "Config", "Events", "Expect", "Checkpoints", "FinalTick", "FinalStateHash" };
		constexpr std::array<std::string_view, 12> KeysVersion1 = { "Format", "Version", "Scene", "Parameters", "Seed", "FixedHz", "EngineVersion", "Config", "Events", "Expect", "FinalTick", "FinalStateHash" };
		const std::span<const std::string_view> known = hasGame ? std::span<const std::string_view>(Keys)
			: hasLocale                                         ? std::span<const std::string_view>(KeysVersion5)
			: hasSaveData                                       ? std::span<const std::string_view>(KeysVersion4)
			: hasFingerprint                                    ? std::span<const std::string_view>(KeysVersion3)
			: hasCheckpoints                                    ? std::span<const std::string_view>(KeysVersion2)
																: std::span<const std::string_view>(KeysVersion1);
		ENGINE_TRY(Unknown(root, known, report, strictUnknowns));
		ENGINE_TRY_ASSIGN(auto scene, root.GetMember("Scene"));
		constexpr std::array<std::string_view, 2> SceneKeys = { "Handle", "Path" };
		ENGINE_TRY(Unknown(scene, SceneKeys, report, strictUnknowns));
		ENGINE_TRY_ASSIGN(d.Header.Scene.Handle, scene.ReadMember<UUID>("Handle"));
		ENGINE_TRY_ASSIGN(d.Header.Scene.Path, scene.ReadMember<std::string>("Path"));
		ENGINE_TRY_ASSIGN(auto parameters, root.GetMember("Parameters"));
		ENGINE_TRY(parameters.ExpectType(JsonType::Object));
		ENGINE_TRY(CheckTree(parameters));
		d.Header.Parameters.Set(parameters.GetValue());
		ENGINE_TRY_ASSIGN(d.Header.Seed, root.ReadMember<uint64_t>("Seed"));
		ENGINE_TRY_ASSIGN(d.Header.FixedHz, root.ReadMember<uint32_t>("FixedHz"));
		ENGINE_TRY_ASSIGN(d.Header.EngineVersion, root.ReadMember<std::string>("EngineVersion"));
		ENGINE_TRY_ASSIGN(d.Header.Config, root.ReadMember<std::string>("Config"));
		if (hasSaveData)
		{
			ENGINE_TRY_ASSIGN(auto saveData, root.GetMember("SaveData"));
			ENGINE_TRY(saveData.ExpectType(JsonType::Object));
			ENGINE_TRY(CheckTree(saveData, JsonNumbers::Double));
			d.Header.SaveData.Set(saveData.GetValue());
		}
		else
			d.Header.SaveData.Set(Json::object());
		// M38 (decision 5): version 5's start locale, a string or null; versions 1 to 4 migrate with null.
		if (hasLocale)
		{
			ENGINE_TRY_ASSIGN(const JsonReader locale, root.GetMember("Locale"));
			if (!locale.IsNull())
			{
				ENGINE_TRY_ASSIGN(d.Header.Locale, locale.Read<std::string>());
			}
		}
		if (hasFingerprint)
		{
			ENGINE_TRY_ASSIGN(const JsonReader fingerprint, root.GetMember("Fingerprint"));
			ENGINE_TRY_ASSIGN(d.Fingerprint, ReadFingerprint(fingerprint, report, strictUnknowns));
		}
		// M71 (decisions 3E and 3G): version 6's Game and divergence form, each an object or string, or null; versions 1 to 5
		// migrate with null ones and no blobs.
		std::string_view checkpointMember;
		if (hasGame)
		{
			ENGINE_TRY_ASSIGN(const JsonReader game, root.GetMember("Game"));
			ENGINE_TRY_ASSIGN(d.Header.Game, ReadGame(game, report, strictUnknowns));
			ENGINE_TRY_ASSIGN(const JsonReader divergence, root.GetMember("Divergence"));
			if (!divergence.IsNull())
			{
				ENGINE_TRY_ASSIGN(const std::string mode, divergence.ReadString());
				d.Divergence = ReplayDivergenceModeFromString(mode);
				if (!d.Divergence.has_value())
					return std::unexpected(Invalid("/Divergence", "expected Sketch, Exact or null"));
			}
			for (const ReplayDivergenceMode mode : { ReplayDivergenceMode::Sketch, ReplayDivergenceMode::Exact })
			{
				const std::string_view member = GetFinalMember(mode);
				const bool expected = d.Divergence == mode;
				if (root.HasMember(member) != expected)
				{
					return std::unexpected(Invalid(std::format("/{}", member), expected ? std::format("a replay whose Divergence is {} needs {}", ReplayDivergenceModeToString(mode), member) : std::format("{} is valid only in a replay whose Divergence is {}", member, ReplayDivergenceModeToString(mode))));
				}
			}
			if (d.Divergence.has_value())
			{
				checkpointMember = GetCheckpointMember(*d.Divergence);
				ENGINE_TRY_ASSIGN(const JsonReader final, root.GetMember(GetFinalMember(*d.Divergence)));
				ENGINE_TRY_ASSIGN(d.FinalDivergence, ReadBlob(final));
			}
		}
		ENGINE_TRY_ASSIGN(d.FinalTick, root.ReadMember<uint64_t>("FinalTick"));
		ENGINE_TRY_ASSIGN(d.FinalStateHash, root.ReadMember<std::string>("FinalStateHash"));
		ENGINE_TRY_ASSIGN(auto events, root.GetMember("Events"));
		ENGINE_TRY_ASSIGN(size_t count, events.GetArraySize());
		for (size_t i = 0; i < count; ++i)
		{
			ENGINE_TRY_ASSIGN(auto item, events.GetElement(i));
			ENGINE_TRY_ASSIGN(auto event, ReadEvent(item));
			if (!hasSaveData && event.Type == "Signal")
				return std::unexpected(Invalid(std::format("/Events/{}/Type", i), "unknown or noncanonical replay event type: Signal needs version 4"));
			d.Events.push_back(std::move(event));
		}
		ENGINE_TRY_ASSIGN(auto expectations, root.GetMember("Expect"));
		ENGINE_TRY_ASSIGN(size_t expectationCount, expectations.GetArraySize());
		constexpr std::array<std::string_view, 2> ExpectKeys = { "Tick", "Luau" };
		for (size_t i = 0; i < expectationCount; ++i)
		{
			ENGINE_TRY_ASSIGN(auto item, expectations.GetElement(i));
			ENGINE_TRY(Unknown(item, ExpectKeys, report, strictUnknowns));
			ReplayExpectation e;
			ENGINE_TRY_ASSIGN(e.Tick, item.ReadMember<uint64_t>("Tick"));
			ENGINE_TRY_ASSIGN(e.Luau, item.ReadMember<std::string>("Luau"));
			d.Expect.push_back(std::move(e));
		}
		if (hasCheckpoints)
		{
			ENGINE_TRY_ASSIGN(auto checkpoints, root.GetMember("Checkpoints"));
			ENGINE_TRY_ASSIGN(size_t checkpointCount, checkpoints.GetArraySize());
			const std::array<std::string_view, 3> checkpointKeyList = { "Tick", "StateHash", checkpointMember };
			const std::span<const std::string_view> checkpointKeys(checkpointKeyList.data(), checkpointMember.empty() ? 2 : 3);
			for (size_t i = 0; i < checkpointCount; ++i)
			{
				ENGINE_TRY_ASSIGN(auto item, checkpoints.GetElement(i));
				ENGINE_TRY(Unknown(item, checkpointKeys, report, strictUnknowns));
				ReplayCheckpoint checkpoint;
				ENGINE_TRY_ASSIGN(checkpoint.Tick, item.ReadMember<uint64_t>("Tick"));
				ENGINE_TRY_ASSIGN(checkpoint.StateHash, item.ReadMember<std::string>("StateHash"));
				if (!checkpointMember.empty())
				{
					ENGINE_TRY_ASSIGN(const JsonReader blob, item.GetMember(checkpointMember));
					ENGINE_TRY_ASSIGN(checkpoint.Divergence, ReadBlob(blob));
				}
				d.Checkpoints.push_back(std::move(checkpoint));
			}
		}
		ENGINE_TRY(ValidateReplayDocument(d));
		return d;
	}

	Result<ReplayDocument> ReplayFromText(std::string_view text, ReplayLoadReport& report, bool strictUnknowns)
	{
		report = {};
		ENGINE_TRY_ASSIGN(auto document, JsonReader::Parse(text));
		return ReplayFromJson(document, report, strictUnknowns);
	}

	Result<Json> ReplayToJson(const ReplayDocument& d)
	{
		ENGINE_TRY(ValidateReplayDocument(d));
		Json j = { { "Format", ReplayFormatName }, { "Version", d.Version }, { "Scene", { { "Handle", d.Header.Scene.Handle.ToString() }, { "Path", d.Header.Scene.Path } } }, { "Parameters", d.Header.Parameters.IsNull() ? Json::object() : d.Header.Parameters.Get() }, { "Seed", d.Header.Seed }, { "FixedHz", d.Header.FixedHz }, { "EngineVersion", d.Header.EngineVersion }, { "Config", d.Header.Config }, { "SaveData", d.Header.SaveData.IsNull() ? Json::object() : d.Header.SaveData.Get() }, { "Locale", d.Header.Locale.has_value() ? Json(*d.Header.Locale) : Json(nullptr) }, { "Game", GameJson(d.Header.Game) }, { "Fingerprint", d.Fingerprint ? FingerprintJson(*d.Fingerprint) : Json(nullptr) }, { "Divergence", d.Divergence.has_value() ? Json(ReplayDivergenceModeToString(*d.Divergence)) : Json(nullptr) }, { "Events", Json::array() }, { "Expect", Json::array() }, { "Checkpoints", Json::array() }, { "FinalTick", d.FinalTick }, { "FinalStateHash", d.FinalStateHash } };
		if (d.Divergence.has_value())
			j[std::string(GetFinalMember(*d.Divergence))] = BlobJson(d.FinalDivergence);
		for (const auto& e : d.Events)
			j["Events"].push_back(EventJson(e));
		for (const auto& e : d.Expect)
			j["Expect"].push_back({ { "Tick", e.Tick }, { "Luau", e.Luau } });
		for (const auto& checkpoint : d.Checkpoints)
		{
			Json item = { { "Tick", checkpoint.Tick }, { "StateHash", checkpoint.StateHash } };
			if (d.Divergence.has_value())
				item[std::string(GetCheckpointMember(*d.Divergence))] = BlobJson(checkpoint.Divergence);
			j["Checkpoints"].push_back(std::move(item));
		}
		return j;
	}

	Result<std::string> ReplayToText(const ReplayDocument& document)
	{
		ENGINE_TRY_ASSIGN(const Json value, ReplayToJson(document));
		// Every member as authored files write it (§6), but the header's SaveData, the save-data store's doubles, which are
		// written exactly (M28, Docs/Decisions/0043-m28-game-services.md decision 7).
		JsonWriter writer;
		writer.BeginObject();
		for (const auto& [key, member] : value.items())
		{
			writer.WriteKey(key);
			writer.WriteJson(member, key == "SaveData" ? JsonNumbers::Double : JsonNumbers::Float);
		}
		writer.EndObject();
		return writer.Finish();
	}

	Result<Json> CanonicalizeReplayParameters(const Json& parameters, std::string_view pointer)
	{
		const JsonReader reader(parameters, std::string(pointer));
		ENGINE_TRY(reader.ExpectType(JsonType::Object));
		ENGINE_TRY(CheckTree(reader));
		// Exactly the text ReplayToText and CookReplay write, read back as ReplayFromJson and LoadCookedReplay read it.
		ENGINE_TRY_ASSIGN(const std::string text, JsonWriter::Write(parameters, JsonStyle::Minified));
		return JsonReader::Parse(text);
	}

	Result<Buffer> CookReplay(const ReplayDocument& d, std::span<const ReplayBytecodeExpectation> expectations, uint32_t importerVersion)
	{
		ENGINE_TRY(ValidateReplayDocument(d));
		if (expectations.size() != d.Expect.size())
			return std::unexpected(Invalid("/Expect", "bytecode expectation count differs from source"));
		BinaryWriter w;
		w.WriteU32(d.Version);
		w.WriteU64(d.Header.Scene.Handle.GetValue());
		w.WriteString(d.Header.Scene.Path);
		ENGINE_TRY_ASSIGN(auto parameters, JsonWriter::Write(d.Header.Parameters.IsNull() ? Json::object() : d.Header.Parameters.Get(), JsonStyle::Minified));
		ENGINE_TRY(Text(parameters, "/Parameters"));
		w.WriteString(parameters);
		w.WriteU64(d.Header.Seed);
		w.WriteU32(d.Header.FixedHz);
		w.WriteString(d.Header.EngineVersion);
		w.WriteString(d.Header.Config);
		ENGINE_TRY_ASSIGN(auto saveData, JsonWriter::Write(d.Header.SaveData.IsNull() ? Json::object() : d.Header.SaveData.Get(), JsonStyle::Minified, JsonNumbers::Double));
		ENGINE_TRY(Text(saveData, "/SaveData"));
		w.WriteString(saveData);
		w.WriteU8(static_cast<uint8_t>(d.Header.Locale.has_value() ? 1 : 0));
		if (d.Header.Locale.has_value())
			w.WriteString(*d.Header.Locale);
		w.WriteU32(static_cast<uint32_t>(d.Events.size()));
		for (const auto& e : d.Events)
			WriteEvent(w, e);
		w.WriteU32(static_cast<uint32_t>(expectations.size()));
		for (size_t i = 0; i < expectations.size(); ++i)
		{
			const auto& e = expectations[i];
			if (e.Tick != d.Expect[i].Tick || e.Script.Kind != ScriptKind::Module)
				return std::unexpected(Invalid(std::format("/Expect/{}", i), "expectation must be a Module at its source tick"));
			ENGINE_TRY_ASSIGN(auto script, CookScript(e.Script, importerVersion));
			if (script.size() > std::numeric_limits<uint32_t>::max())
				return std::unexpected(Invalid(std::format("/Expect/{}", i), "compiled expectation exceeds format size limit"));
			w.WriteU64(e.Tick);
			w.WriteU32(static_cast<uint32_t>(script.size()));
			w.WriteBytes(script);
		}
		w.WriteU32(static_cast<uint32_t>(d.Checkpoints.size()));
		for (const auto& checkpoint : d.Checkpoints)
		{
			w.WriteU64(checkpoint.Tick);
			w.WriteU64(UUID::FromString(checkpoint.StateHash)->GetValue());
		}
		w.WriteU64(d.FinalTick);
		w.WriteU64(UUID::FromString(d.FinalStateHash)->GetValue());
		WriteFingerprint(w, d.Fingerprint);
		// M71 (decisions 3E and 3G): the Game header, the divergence form and its blobs.
		w.WriteU8(static_cast<uint8_t>(d.Header.Game.has_value() ? 1 : 0));
		if (d.Header.Game.has_value())
		{
			w.WriteString(d.Header.Game->Version);
			w.WriteString(d.Header.Game->Label);
			w.WriteBool(d.Header.Game->Development);
			w.WriteString(d.Header.Game->EngineVersion);
		}
		w.WriteU8(!d.Divergence.has_value() ? 0 : *d.Divergence == ReplayDivergenceMode::Sketch ? 1
																								: 2);
		if (d.Divergence.has_value())
		{
			for (const auto& checkpoint : d.Checkpoints)
				WriteBlob(w, checkpoint.Divergence);
			WriteBlob(w, d.FinalDivergence);
		}
		return WriteCookedArtifact(ReplayData::StaticType, ReplayData::FormatVersion, importerVersion, w.GetData());
	}

	Result<AssetRef<ReplayData>> LoadCookedReplay(std::span<const std::byte> cooked)
	{
		ENGINE_TRY_ASSIGN(auto artifact, ReadCookedArtifact(cooked, ReplayData::StaticType, ReplayData::FormatVersion));
		BinaryReader r(artifact.Payload);
		ReplayDocument d;
		ENGINE_TRY_ASSIGN(d.Version, r.ReadU32());
		ENGINE_TRY_ASSIGN(uint64_t handle, r.ReadU64());
		d.Header.Scene.Handle = UUID(handle);
		ENGINE_TRY_ASSIGN(d.Header.Scene.Path, r.ReadString());
		ENGINE_TRY_ASSIGN(auto parametersText, r.ReadString());
		ENGINE_TRY_ASSIGN(auto parameters, JsonReader::Parse(parametersText));
		ENGINE_TRY(JsonReader(parameters, "/Parameters").ExpectType(JsonType::Object));
		d.Header.Parameters.Set(std::move(parameters));
		ENGINE_TRY_ASSIGN(d.Header.Seed, r.ReadU64());
		ENGINE_TRY_ASSIGN(d.Header.FixedHz, r.ReadU32());
		ENGINE_TRY_ASSIGN(d.Header.EngineVersion, r.ReadString());
		ENGINE_TRY_ASSIGN(d.Header.Config, r.ReadString());
		ENGINE_TRY_ASSIGN(auto saveDataText, r.ReadString());
		ENGINE_TRY_ASSIGN(auto saveData, JsonReader::Parse(saveDataText));
		ENGINE_TRY(JsonReader(saveData, "/SaveData").ExpectType(JsonType::Object));
		d.Header.SaveData.Set(std::move(saveData));
		ENGINE_TRY_ASSIGN(const uint8_t hasLocale, r.ReadU8());
		if (hasLocale > 1)
			return std::unexpected(Invalid("/Locale", "invalid locale presence flag"));
		if (hasLocale == 1)
		{
			ENGINE_TRY_ASSIGN(d.Header.Locale, r.ReadString());
		}
		ENGINE_TRY_ASSIGN(uint32_t count, r.ReadU32());
		if (count > r.GetRemaining() / 9)
			return std::unexpected(Invalid("/Events", "event count exceeds remaining payload"));
		for (uint32_t i = 0; i < count; ++i)
		{
			ENGINE_TRY_ASSIGN(auto e, ReadEvent(r));
			d.Events.push_back(std::move(e));
		}
		ENGINE_TRY_ASSIGN(uint32_t expectationCount, r.ReadU32());
		if (expectationCount > r.GetRemaining() / 12)
			return std::unexpected(Invalid("/Expect", "expectation count exceeds remaining payload"));
		auto result = CreateRef<ReplayData>();
		for (uint32_t i = 0; i < expectationCount; ++i)
		{
			ENGINE_TRY_ASSIGN(uint64_t tick, r.ReadU64());
			ENGINE_TRY_ASSIGN(uint32_t length, r.ReadU32());
			ENGINE_TRY_ASSIGN(auto bytes, r.ReadBytes(length));
			ENGINE_TRY_ASSIGN(auto script, LoadCookedScript(bytes));
			if (script->Kind != ScriptKind::Module)
				return std::unexpected(Invalid(std::format("/Expect/{}", i), "expectation bytecode is not a Module"));
			result->Expect.push_back({ tick, *script });
			d.Expect.push_back({ tick, "compiled" });
		}
		ENGINE_TRY_ASSIGN(uint32_t checkpointCount, r.ReadU32());
		if (checkpointCount > r.GetRemaining() / 16)
			return std::unexpected(Invalid("/Checkpoints", "checkpoint count exceeds remaining payload"));
		for (uint32_t i = 0; i < checkpointCount; ++i)
		{
			ReplayCheckpoint checkpoint;
			ENGINE_TRY_ASSIGN(checkpoint.Tick, r.ReadU64());
			ENGINE_TRY_ASSIGN(uint64_t checkpointHash, r.ReadU64());
			checkpoint.StateHash = UUID(checkpointHash).ToString();
			d.Checkpoints.push_back(std::move(checkpoint));
		}
		ENGINE_TRY_ASSIGN(d.FinalTick, r.ReadU64());
		ENGINE_TRY_ASSIGN(uint64_t hash, r.ReadU64());
		d.FinalStateHash = UUID(hash).ToString();
		ENGINE_TRY_ASSIGN(d.Fingerprint, ReadFingerprint(r));
		ENGINE_TRY_ASSIGN(const uint8_t hasGame, r.ReadU8());
		if (hasGame > 1)
			return std::unexpected(Invalid("/Game", "invalid game header presence flag"));
		if (hasGame == 1)
		{
			ReplayGameVersion game;
			ENGINE_TRY_ASSIGN(game.Version, r.ReadString());
			ENGINE_TRY_ASSIGN(game.Label, r.ReadString());
			ENGINE_TRY_ASSIGN(const uint8_t development, r.ReadU8());
			if (development > 1)
				return std::unexpected(Invalid("/Game/Development", "invalid development flag"));
			game.Development = development == 1;
			ENGINE_TRY_ASSIGN(game.EngineVersion, r.ReadString());
			d.Header.Game = std::move(game);
		}
		ENGINE_TRY_ASSIGN(const uint8_t divergence, r.ReadU8());
		if (divergence > 2)
			return std::unexpected(Invalid("/Divergence", "invalid divergence form"));
		if (divergence != 0)
		{
			d.Divergence = divergence == 1 ? ReplayDivergenceMode::Sketch : ReplayDivergenceMode::Exact;
			for (size_t i = 0; i < d.Checkpoints.size(); ++i)
			{
				ENGINE_TRY_ASSIGN(d.Checkpoints[i].Divergence, ReadBlob(r, std::format("/Checkpoints/{}", i)));
			}
			ENGINE_TRY_ASSIGN(d.FinalDivergence, ReadBlob(r, std::format("/{}", GetFinalMember(*d.Divergence))));
		}
		if (!r.IsAtEnd())
			return std::unexpected(Invalid("", "trailing replay payload bytes"));
		ENGINE_TRY(ValidateReplayDocument(d));
		result->Header = std::move(d.Header);
		result->Events = std::move(d.Events);
		result->Checkpoints = std::move(d.Checkpoints);
		result->FinalTick = d.FinalTick;
		result->FinalStateHash = std::move(d.FinalStateHash);
		result->Fingerprint = std::move(d.Fingerprint);
		result->Divergence = d.Divergence;
		result->FinalDivergence = std::move(d.FinalDivergence);
		return AssetRef<ReplayData>(std::move(result));
	}

}
