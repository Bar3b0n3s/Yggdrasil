#include "EnginePCH.h"
#include "Engine/Scripting/Private/BindingRegistration.h"

#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scripting/LuaHelpers.h"
#include "Engine/Scripting/PhotoTypes.h"
#include "Engine/Scripting/ScriptApiRegistry.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Scripting/ScriptHost.h"
#include "Engine/Scripting/ScriptLimits.h"
#include "Engine/Scripting/ScriptProxy.h"

#include <lua.h>
#include <lualib.h>

#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The Photos module (M60, Docs/Decisions/0081-m60-photo-mode.md decision 3A): photos a game takes for its player, captured
// by the play session's host at the end of a frame phase, written as PNG files in the session's album folder and shown in
// UI through UiRawImage:SetPresentationImage. Take checks only its arguments, so it may be called in any callback, the
// fixed step included, and gives the same result in a recording and its replay; GetStatus, Delete and List read the
// album, frame-paced observation that a fixed-step gameplay callback cannot read (Application.GetStats' rule).

namespace Engine {

	namespace Utils {

		// The longest option key an error repeats; a longer one is named by its size.
		inline constexpr size_t MaxShownPhotoOptionKeyBytes = 64;

		// Raises in a fixed-step gameplay callback (OnFixedUpdate, a task, a physics, animation or UI event): the album's state
		// is frame-paced, so the fixed step never reads it. Test cases and evaluations pass.
		static void CheckPhotosFramePaced(ScriptCall& call, std::string_view function)
		{
			const bool gameplay = call.Execution != nullptr && call.Execution->Origin == ScriptExecutionOrigin::Gameplay;
			if (gameplay && call.Engine->GetHost().GetFrameState().Phase == InputPhase::Step)
			{
				Lua::RaiseError(call, std::format("a photo's state is frame-paced and outside the state hash, so a fixed-step callback (OnFixedUpdate, a "
												  "task, a physics, animation or UI event) cannot call Photos.{}; call it in OnUpdate or OnLateUpdate, and "
												  "record a photo's name when you call Photos.Take",
										  function));
			}
		}

		// The photo name of argument `index`: a string of 1 to MaxPhotoNameBytes bytes of [A-Za-z0-9_-]; raises otherwise.
		static std::string CheckPhotoName(ScriptCall& call, int index)
		{
			std::string name = Lua::CheckBoundedString(call, index, MaxPhotoNameBytes);
			if (const Status valid = ValidatePhotoName(name); !valid)
				Lua::RaiseError(call, valid.error());
			return name;
		}

		// PhotoOptions (argument `index`): nil, or a table of Width, Height (integers, each MinPhotoDimension to
		// MaxPhotoDimension), Ui (a boolean) and Camera (a live entity holding a Camera). Raises for another key, a value of
		// another type and one out of range.
		static void CheckPhotoOptions(ScriptCall& call, int index, PhotoRequest& request)
		{
			if (Lua::IsNoneOrNil(call, index))
				return;
			if (!lua_istable(call.State, index))
				Lua::RaiseError(call, std::format("argument #{} expected PhotoOptions table, got {}", index, luaL_typename(call.State, index)));
			lua_pushnil(call.State);
			while (lua_next(call.State, index) != 0)
			{
				if (lua_type(call.State, -2) != LUA_TSTRING)
					Lua::RaiseError(call, std::format("options has a {} key; PhotoOptions keys are Width, Height, Ui and Camera", luaL_typename(call.State, -2)));
				size_t length = 0;
				const char* text = lua_tolstring(call.State, -2, &length);
				const std::string_view key(text, length);
				if (key != "Width" && key != "Height" && key != "Ui" && key != "Camera")
				{
					const std::string shown = length <= MaxShownPhotoOptionKeyBytes ? std::string(key) : std::format("a key of {} bytes", length);
					Lua::RaiseError(call, std::format("unknown PhotoOptions key '{}': expected Width, Height, Ui or Camera", shown));
				}
				lua_pop(call.State, 1);
			}
			const auto side = [&call, index](const char* name) -> uint32_t
			{
				lua_rawgetfield(call.State, index, name);
				uint32_t value = 0;
				if (!lua_isnil(call.State, -1))
				{
					const double number = lua_type(call.State, -1) == LUA_TNUMBER ? lua_tonumber(call.State, -1) : 0.0;
					if (lua_type(call.State, -1) != LUA_TNUMBER || !(number >= MinPhotoDimension && number <= MaxPhotoDimension) || number != static_cast<double>(static_cast<uint32_t>(number)))
					{
						Lua::RaiseError(call, std::format("options.{} must be a whole number of pixels from {} to {}", name, MinPhotoDimension, MaxPhotoDimension));
					}
					value = static_cast<uint32_t>(number);
				}
				lua_pop(call.State, 1);
				return value;
			};
			request.Width = side("Width");
			request.Height = side("Height");
			lua_rawgetfield(call.State, index, "Ui");
			if (!lua_isnil(call.State, -1))
			{
				if (lua_type(call.State, -1) != LUA_TBOOLEAN)
					Lua::RaiseError(call, std::format("options.Ui expected boolean, got {}", luaL_typename(call.State, -1)));
				request.Ui = lua_toboolean(call.State, -1) != 0;
			}
			lua_pop(call.State, 1);
			lua_rawgetfield(call.State, index, "Camera");
			if (!lua_isnil(call.State, -1))
			{
				IScriptHost& host = call.Engine->GetHost();
				// The W60.1 review's finding 8: a value that is no entity is refused by the option's name, not by the stack slot
				// the field was read into.
				if (lua_userdatatag(call.State, -1) != std::to_underlying(Detail::ScriptValueTag::Entity))
					Lua::RaiseError(call, std::format("options.Camera expected Entity, got {}", luaL_typename(call.State, -1)));
				const auto identity = Lua::Check<ScriptEntityIdentity>(call, lua_gettop(call.State));
				if (const Status live = ScriptProxy::ValidateEntity(host, identity); !live)
					Lua::RaiseError(call, live.error());
				const Entity camera = host.GetScene().FindEntityByID(identity.ID);
				if (!camera.IsValid() || !camera.HasComponent<CameraComponent>())
					Lua::RaiseError(call, "options.Camera must be an entity with a Camera component");
				request.Camera = identity.ID;
			}
			lua_pop(call.State, 1);
		}

		static int PhotosTake(ScriptCall& call)
		{
			PhotoRequest request;
			request.Name = CheckPhotoName(call, 1);
			CheckPhotoOptions(call, 2, request);
			if (const Status checked = CheckPhotoRequest(request); !checked)
				return Lua::RaiseError(call, checked.error());
			// The album's own state (a full queue or folder, a name that clashes in letter case) is the photo's Failed state,
			// never an error here: the fixed step that calls Take runs the same in a recording and its replay.
			if (const Status requested = call.Engine->GetHost().RequestPhoto(request); !requested)
				return Lua::RaiseError(call, requested.error());
			return 0;
		}

		static int PhotosGetStatus(ScriptCall& call)
		{
			CheckPhotosFramePaced(call, "GetStatus");
			const std::string name = CheckPhotoName(call, 1);
			const Result<std::optional<PhotoState>> state = call.Engine->GetHost().GetPhotoState(name);
			if (!state)
				return Lua::RaiseError(call, state.error());
			if (!state->has_value())
			{
				Lua::PushNil(call);
				return 1;
			}
			Lua::PushString(call, PhotoStatusToString((*state)->Status));
			if ((*state)->Reason.empty())
				return 1;
			Lua::PushString(call, (*state)->Reason);
			return 2;
		}

		static int PhotosDelete(ScriptCall& call)
		{
			CheckPhotosFramePaced(call, "Delete");
			const std::string name = CheckPhotoName(call, 1);
			const Result<bool> deleted = call.Engine->GetHost().DeletePhoto(name);
			if (!deleted)
				return Lua::RaiseError(call, deleted.error());
			Lua::Push(call, *deleted);
			return 1;
		}

		static int PhotosList(ScriptCall& call)
		{
			CheckPhotosFramePaced(call, "List");
			const Result<std::vector<std::string>> names = call.Engine->GetHost().ListPhotos();
			if (!names)
				return Lua::RaiseError(call, names.error());
			lua_createtable(call.State, static_cast<int>(names->size()), 0);
			for (size_t index = 0; index < names->size(); ++index)
			{
				Lua::PushString(call, (*names)[index]);
				lua_rawseti(call.State, -2, static_cast<int>(index + 1));
			}
			return 1;
		}

	}

	namespace ScriptBindings {

		Status RegisterPhotos(ScriptApiRegistry& api)
		{
			const ScriptMemberOptions read{ .Mutates = false };
			ENGINE_TRY(api.RegisterAlias("PhotoOptions", "{Width: number?, Height: number?, Ui: boolean?, Camera: Entity?}",
				std::format("A photo's options: its Width and Height in pixels ({} to {}; one given, the other follows the view's aspect; "
							"neither, the view's size), Ui (true draws the Screen canvases too; World canvases are always drawn) and Camera "
							"(an entity with a Camera; the primary camera by default).",
					MinPhotoDimension, MaxPhotoDimension)));
			ENGINE_TRY(api.RegisterAlias("PhotoStatus", "\"Pending\" | \"Saved\" | \"Failed\" | \"Unavailable\"",
				"A photo's state: Pending until its image is written, Saved once it is, Failed or Unavailable with a reason."));
			api.Module("Photos",
				   "Photos the game takes for its player: the view rendered again at the end of the frame, written as a PNG file in the game's "
				   "photo folder (user://Photos/ in a game, the project's Library/Photos/ in editor play and editor test runs) and shown in UI "
				   "with UiRawImage:SetPresentationImage. Photos never reach the state hash or a recording.")
				.Function("Take", &Utils::PhotosTake, "(name: string, options: PhotoOptions?) -> ()",
					std::format("Takes a photo named name (1 to {} bytes of letters, digits, underscores and hyphens; its file is <name>.png, "
								"replaced when present), captured at the end of this frame or a later one (one photo a frame, at most {} waiting). "
								"It raises only for its arguments, so any callback may call it, the fixed step included: record the name in your "
								"game's state when you call it, and read its state with Photos.GetStatus. A full queue, a folder of {} photos or a "
								"name that differs from a saved photo's only in letter case reads Failed.",
						MaxPhotoNameBytes, MaxPendingPhotos, MaxPhotosPerFolder))
				.Function("GetStatus", &Utils::PhotosGetStatus, "(name: string) -> (PhotoStatus?, string?)",
					"Returns the state of this session's last photo named name (Pending, Saved or Failed), else Saved for a photo the folder "
					"holds, else nil; Failed and Unavailable come with the reason. A session that takes no photos (a replay, no renderer, a "
					"plain headless run, a read-only editor) reads Unavailable for every name. Frame-paced: a fixed-step gameplay callback "
					"raises an error.",
					read)
				.Function("Delete", &Utils::PhotosDelete, "(name: string) -> boolean",
					"Deletes the saved photo named name and the image shown for it; returns whether there was one. Frame-paced: a fixed-step "
					"gameplay callback raises an error.")
				.Function("List", &Utils::PhotosList, "() -> {string}",
					"Returns the names of the saved photos, sorted by their bytes (none in a session that takes no photos). Frame-paced: a "
					"fixed-step gameplay callback raises an error.",
					read);
			return {};
		}

	}

}
