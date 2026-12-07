#include "EnginePCH.h"
#include "Engine/App/InputBindingsFile.h"

#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Json/JsonWriter.h"
#include "Engine/Core/VirtualFileSystem.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <format>
#include <span>

namespace Engine {

	namespace Utils {

		// A list of binding names, the member `key` of `action`.
		[[nodiscard]] static Result<std::vector<std::string>> ReadBindingList(const JsonReader& action, std::string_view key)
		{
			ENGINE_TRY_ASSIGN(const JsonReader list, action.GetMember(key));
			ENGINE_TRY(list.ExpectType(JsonType::Array));
			ENGINE_TRY_ASSIGN(const size_t count, list.GetArraySize());
			if (count > MaxActionBindings)
			{
				return std::unexpected(list.MakeLocatedError(ErrorCode::Validation,
					std::format("{} lists {} bindings, more than the {} a rebinding may hold", key, count, MaxActionBindings)));
			}
			std::vector<std::string> names;
			names.reserve(count);
			for (size_t index = 0; index < count; ++index)
			{
				ENGINE_TRY_ASSIGN(const JsonReader element, list.GetElement(index));
				ENGINE_TRY_ASSIGN(std::string name, element.ReadString());
				if (name.size() > MaxInputBindingNameBytes)
				{
					return std::unexpected(element.MakeLocatedError(ErrorCode::Validation,
						std::format("a binding name of {} bytes is longer than any input binding ({} bytes at most)", name.size(), MaxInputBindingNameBytes)));
				}
				names.push_back(std::move(name));
			}
			return names;
		}

		// The serializer's check of one list: what ReadBindingList refuses.
		[[nodiscard]] static Status CheckBindingList(std::string_view action, std::string_view key, std::span<const std::string> names)
		{
			if (names.size() > MaxActionBindings)
				return MakeError(ErrorCode::InvalidArgument, "action '{}' lists {} {} bindings, more than {}", action, names.size(), key, MaxActionBindings);
			for (const std::string& name : names)
			{
				if (name.size() > MaxInputBindingNameBytes)
					return MakeError(ErrorCode::InvalidArgument, "action '{}' has a binding name of {} bytes, more than {}", action, name.size(), MaxInputBindingNameBytes);
			}
			return {};
		}

	}

	Result<std::vector<InputActionDefinition>> ParseInputBindingsFile(std::string_view text)
	{
		if (text.size() > MaxInputBindingsFileBytes)
			return MakeError(ErrorCode::Validation, "{} is {} bytes, more than {}", InputBindingsPath, text.size(), MaxInputBindingsFileBytes);
		ENGINE_TRY_ASSIGN(const Json document, JsonReader::Parse(text));
		const JsonReader root(document);
		ENGINE_TRY(root.ExpectType(JsonType::Object));
		ENGINE_TRY(root.ReadFormatHeader(InputBindingsFormatName, 1, InputBindingsFormatVersion));
		ENGINE_TRY_ASSIGN(const JsonReader actions, root.GetMember("Actions"));
		ENGINE_TRY(actions.ExpectType(JsonType::Object));
		ENGINE_TRY_ASSIGN(const std::vector<std::string> names, actions.GetMemberNames());
		std::vector<InputActionDefinition> definitions;
		definitions.reserve(names.size());
		for (const std::string& name : names)
		{
			ENGINE_TRY_ASSIGN(const JsonReader action, actions.GetMember(name));
			if (name.empty())
				return std::unexpected(action.MakeLocatedError(ErrorCode::Validation, "an action name is empty"));
			ENGINE_TRY(action.ExpectType(JsonType::Object));
			ENGINE_TRY_ASSIGN(const JsonReader typeMember, action.GetMember("Type"));
			ENGINE_TRY_ASSIGN(const std::string type, typeMember.ReadString());
			InputActionDefinition definition{ .Name = name };
			if (type == "Button")
			{
				definition.Type = InputActionType::Button;
				ENGINE_TRY_ASSIGN(definition.Bindings, Utils::ReadBindingList(action, "Bindings"));
			}
			else if (type == "Axis")
			{
				definition.Type = InputActionType::Axis;
				ENGINE_TRY_ASSIGN(definition.Positive, Utils::ReadBindingList(action, "Positive"));
				ENGINE_TRY_ASSIGN(definition.Negative, Utils::ReadBindingList(action, "Negative"));
				ENGINE_TRY_ASSIGN(const JsonReader gamepad, action.GetMember("Gamepad"));
				ENGINE_TRY_ASSIGN(definition.Gamepad, gamepad.ReadString());
				if (definition.Gamepad.size() > MaxInputBindingNameBytes)
				{
					return std::unexpected(gamepad.MakeLocatedError(ErrorCode::Validation,
						std::format("a binding name of {} bytes is longer than any input binding ({} bytes at most)", definition.Gamepad.size(), MaxInputBindingNameBytes)));
				}
				ENGINE_TRY_ASSIGN(definition.Invert, action.ReadMember<bool>("Invert"));
			}
			else
			{
				return std::unexpected(typeMember.MakeLocatedError(ErrorCode::Validation, std::format("'{}' is not an action type: Button or Axis", type)));
			}
			definitions.push_back(std::move(definition));
		}
		// Byte-wise name order, whatever the file's member order.
		std::ranges::sort(definitions, std::ranges::less{}, &InputActionDefinition::Name);
		return definitions;
	}

	Result<std::string> SerializeInputBindingsFile(std::span<const InputActionDefinition> actions)
	{
		// The actions by byte-wise name, so the file's keys are sorted whatever the order given.
		std::vector<const InputActionDefinition*> sorted;
		for (const InputActionDefinition& action : actions)
			sorted.push_back(&action);
		std::ranges::sort(sorted, std::ranges::less{}, [](const InputActionDefinition* action)
		{
			return std::string_view(action->Name);
		});
		Json entries = Json::object();
		for (const InputActionDefinition* entryAction : sorted)
		{
			const InputActionDefinition& action = *entryAction;
			if (action.Name.empty())
				return MakeError(ErrorCode::InvalidArgument, "an action of the player's bindings has no name");
			if (entries.contains(action.Name))
				return MakeError(ErrorCode::InvalidArgument, "the player's bindings name action '{}' more than once", action.Name);
			Json entry = Json::object();
			if (action.Type == InputActionType::Axis)
			{
				ENGINE_TRY(Utils::CheckBindingList(action.Name, "Positive", action.Positive));
				ENGINE_TRY(Utils::CheckBindingList(action.Name, "Negative", action.Negative));
				ENGINE_TRY(Utils::CheckBindingList(action.Name, "Gamepad", std::span(&action.Gamepad, 1)));
				entry["Type"] = "Axis";
				entry["Positive"] = action.Positive;
				entry["Negative"] = action.Negative;
				entry["Gamepad"] = action.Gamepad;
				entry["Invert"] = action.Invert;
			}
			else
			{
				ENGINE_TRY(Utils::CheckBindingList(action.Name, "Bindings", action.Bindings));
				entry["Type"] = "Button";
				entry["Bindings"] = action.Bindings;
			}
			entries[action.Name] = std::move(entry);
		}
		Json document = Json::object();
		document["Format"] = InputBindingsFormatName;
		document["Version"] = InputBindingsFormatVersion;
		document["Actions"] = std::move(entries);
		ENGINE_TRY_ASSIGN(std::string text, JsonWriter::Write(document));
		if (text.size() > MaxInputBindingsFileBytes)
			return MakeError(ErrorCode::InvalidArgument, "the player's bindings take {} bytes, more than {}", text.size(), MaxInputBindingsFileBytes);
		return text;
	}

	Status WriteInputBindingsFile(VirtualFileSystem& vfs, std::span<const InputActionDefinition> actions)
	{
		if (!vfs.IsMounted("user"))
			return MakeError(ErrorCode::InvalidState, "the player's bindings require a user:// mount");
		ENGINE_TRY_ASSIGN(const std::string text, SerializeInputBindingsFile(actions));
		ENGINE_TRY_ASSIGN(const VfsPath path, VfsPath::Parse(InputBindingsPath));
		return vfs.WriteFileAtomic(path, std::as_bytes(std::span(text.data(), text.size())));
	}

	InputBindingsFileLoad ReadInputBindingsFile(const VirtualFileSystem& vfs)
	{
		if (!vfs.IsMounted("user"))
			return {};
		const Result<VfsPath> path = VfsPath::Parse(InputBindingsPath);
		if (!path.has_value() || !vfs.Exists(*path))
			return {};
		const Result<std::string> text = vfs.ReadText(*path);
		if (!text.has_value())
			return { .Problem = std::format("the player's bindings in {} cannot be read, so the project's apply: {}", InputBindingsPath, text.error().ToString()) };
		Result<std::vector<InputActionDefinition>> actions = ParseInputBindingsFile(*text);
		if (!actions.has_value())
			return { .Problem = std::format("the player's bindings in {} are invalid, so the project's apply: {}", InputBindingsPath, actions.error().ToString()) };
		return { .Actions = std::move(*actions) };
	}

}
