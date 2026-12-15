#include "EnginePCH.h"
#include "Engine/Scripting/Private/BindingRegistration.h"

#include "Engine/Physics/PhysicsTypes.h"
#include "Engine/Scene/AudioPropagation.h"
#include "Engine/Scene/AudioSystem.h"
#include "Engine/Scene/Components/AudioSourceComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SessionMusic.h"
#include "Engine/Scene/TransformSystem.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Engine/Scripting/ScriptHost.h"
#include "Engine/Scripting/ScriptProxy.h"

#include <lua.h>
#include <lualib.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace Engine {

	namespace Utils {

		// The session's AudioSystem, or null in a play session without an audio engine (it has the session's music, M40):
		// there the mixer calls check their arguments and are then ignored, GetGroupVolume reading 1, the default mix
		// (Docs/Decisions/0057-m40-music.md decision 6: test discovery's scratch sessions run each scene's startup callbacks
		// without audio). "audio is unavailable" outside a play session.
		static AudioSystem* ScriptAudio(ScriptCall& call)
		{
			auto& host = call.Engine->GetHost();
			AudioSystem* audio = host.GetAudio();
			if (audio == nullptr && host.GetMusic() == nullptr)
				Lua::RaiseError(call, "audio is unavailable");
			return audio;
		}
		static int AudioSetGroupVolume(ScriptCall& call)
		{
			AudioSystem* audio = ScriptAudio(call);
			const auto group = static_cast<AudioGroup>(Lua::CheckEnum(call, 1, "AudioGroup"));
			const float volume = Lua::Check<float>(call, 2);
			if (volume < 0)
				return Lua::RaiseError(call, "volume must be nonnegative");
			if (!std::isfinite(volume))
				return Lua::RaiseError(call, "volume must be finite");
			auto permission = call.PrepareHostMutation();
			if (!permission)
				return Lua::RaiseError(call, permission.error());
			if (audio == nullptr)
				return 0;
			auto result = audio->SetGroupVolume(group, volume);
			if (!result)
				return Lua::RaiseError(call, result.error());
			return 0;
		}
		static int AudioGetGroupVolume(ScriptCall& call)
		{
			AudioSystem* audio = ScriptAudio(call);
			const auto group = static_cast<AudioGroup>(Lua::CheckEnum(call, 1, "AudioGroup"));
			Lua::Push(call, audio != nullptr ? audio->GetGroupVolume(group) : 1.0f);
			return 1;
		}

		// M56 (Docs/Decisions/0076-m56-audio-effects-and-ambience.md decision 3H): the keys of an AudioFilterOptions table, the
		// longest ramp it asks for, and the longest key an error names in full.
		constexpr std::array<std::string_view, 3> FilterOptionKeys = { "LowPass", "HighPass", "Seconds" };
		constexpr double MaxGroupFilterSeconds = 60.0;
		constexpr size_t MaxShownFilterOptionKeyBytes = 32;

		// The number member `name` of the AudioFilterOptions table at `index`, read raw: nil leaves `fallback`; another type
		// raises, naming the member.
		static double ReadFilterNumber(ScriptCall& call, int index, const char* name, double fallback)
		{
			lua_rawgetfield(call.State, index, name);
			if (lua_isnil(call.State, -1))
			{
				lua_pop(call.State, 1);
				return fallback;
			}
			if (lua_type(call.State, -1) != LUA_TNUMBER)
				Lua::RaiseError(call, std::format("filter.{} expected number, got {}", name, luaL_typename(call.State, -1)));
			const double value = lua_tonumber(call.State, -1);
			lua_pop(call.State, 1);
			return value;
		}

		// A cutoff of an AudioFilterOptions table: 0 (off) or MinAudioFilterHz to MaxAudioFilterHz.
		static float CheckCutoff(ScriptCall& call, const char* name, double cutoff)
		{
			if (!std::isfinite(cutoff) || (cutoff != 0.0 && (cutoff < MinAudioFilterHz || cutoff > MaxAudioFilterHz)))
			{
				Lua::RaiseError(call, std::format("filter.{} must be 0 (off) or {} to {} Hz, got {}", name, MinAudioFilterHz, MaxAudioFilterHz, cutoff));
			}
			return static_cast<float>(cutoff);
		}

		// Audio.SetGroupFilter's filter (argument `index`): a table holding only FilterOptionKeys.
		static std::pair<AudioFilterSettings, double> ReadFilterOptions(ScriptCall& call, int index)
		{
			if (!lua_istable(call.State, index))
				Lua::RaiseError(call, std::format("argument #{} expected AudioFilterOptions table, got {}", index, luaL_typename(call.State, index)));
			lua_pushnil(call.State);
			while (lua_next(call.State, index) != 0)
			{
				if (lua_type(call.State, -2) != LUA_TSTRING)
					Lua::RaiseError(call, std::format("filter has a {} key; AudioFilterOptions keys are LowPass, HighPass and Seconds", luaL_typename(call.State, -2)));
				size_t length = 0;
				const char* text = lua_tolstring(call.State, -2, &length);
				const std::string_view key(text, length);
				if (std::ranges::find(FilterOptionKeys, key) == FilterOptionKeys.end())
				{
					const std::string shown = length <= MaxShownFilterOptionKeyBytes ? std::string(key) : std::format("a key of {} bytes", length);
					Lua::RaiseError(call, std::format("unknown AudioFilterOptions key '{}': expected LowPass, HighPass or Seconds", shown));
				}
				lua_pop(call.State, 1);
			}
			AudioFilterSettings filter;
			filter.LowPass = CheckCutoff(call, "LowPass", ReadFilterNumber(call, index, "LowPass", 0.0));
			filter.HighPass = CheckCutoff(call, "HighPass", ReadFilterNumber(call, index, "HighPass", 0.0));
			const double seconds = ReadFilterNumber(call, index, "Seconds", 0.0);
			if (!std::isfinite(seconds) || seconds < 0.0 || seconds > MaxGroupFilterSeconds)
				Lua::RaiseError(call, std::format("filter.Seconds must be 0 to {}, got {}", MaxGroupFilterSeconds, seconds));
			return { filter, seconds };
		}

		static int AudioSetGroupFilter(ScriptCall& call)
		{
			AudioSystem* audio = ScriptAudio(call);
			const auto group = static_cast<AudioGroup>(Lua::CheckEnum(call, 1, "AudioGroup"));
			const auto [filter, seconds] = ReadFilterOptions(call, 2);
			auto permission = call.PrepareHostMutation();
			if (!permission)
				return Lua::RaiseError(call, permission.error());
			if (audio == nullptr)
				return 0;
			if (const Status set = audio->SetGroupFilter(group, filter, seconds); !set)
				return Lua::RaiseError(call, set.error());
			return 0;
		}

		static int AudioGetGroupFilter(ScriptCall& call)
		{
			AudioSystem* audio = ScriptAudio(call);
			const auto group = static_cast<AudioGroup>(Lua::CheckEnum(call, 1, "AudioGroup"));
			const AudioFilterSettings filter = audio != nullptr ? audio->GetGroupFilter(group) : MakeDefaultAudioMix().Filters[std::to_underlying(group)];
			lua_createtable(call.State, 0, 2);
			Lua::Push(call, filter.LowPass);
			lua_setfield(call.State, -2, "LowPass");
			Lua::Push(call, filter.HighPass);
			lua_setfield(call.State, -2, "HighPass");
			return 1;
		}

		static int AudioSetGroupSend(ScriptCall& call)
		{
			AudioSystem* audio = ScriptAudio(call);
			const auto group = static_cast<AudioGroup>(Lua::CheckEnum(call, 1, "AudioGroup"));
			const float level = Lua::Check<float>(call, 2);
			if (!std::isfinite(level) || level < 0.0f || level > 1.0f)
				return Lua::RaiseError(call, std::format("a group's reverb send must be 0 to 1, got {}", level));
			auto permission = call.PrepareHostMutation();
			if (!permission)
				return Lua::RaiseError(call, permission.error());
			if (audio == nullptr)
				return 0;
			if (const Status set = audio->SetGroupSend(group, level); !set)
				return Lua::RaiseError(call, set.error());
			return 0;
		}

		static int AudioGetGroupSend(ScriptCall& call)
		{
			AudioSystem* audio = ScriptAudio(call);
			const auto group = static_cast<AudioGroup>(Lua::CheckEnum(call, 1, "AudioGroup"));
			Lua::Push(call, audio != nullptr ? audio->GetGroupSend(group) : MakeDefaultAudioMix().Sends[std::to_underlying(group)]);
			return 1;
		}

		// M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3I): the longest group pitch ramp, as a
		// group filter's.
		constexpr double MaxGroupPitchSeconds = MaxGroupFilterSeconds;

		static int AudioSetGroupPitch(ScriptCall& call)
		{
			AudioSystem* audio = ScriptAudio(call);
			const auto group = static_cast<AudioGroup>(Lua::CheckEnum(call, 1, "AudioGroup"));
			const double pitch = Lua::Check<double>(call, 2);
			const double seconds = Lua::IsNoneOrNil(call, 3) ? 0.0 : Lua::Check<double>(call, 3);
			if (!std::isfinite(pitch) || pitch < static_cast<double>(MinAudioPitch) || pitch > static_cast<double>(MaxAudioPitch))
				return Lua::RaiseError(call, std::format("a group's pitch must be {} to {}, got {}", MinAudioPitch, MaxAudioPitch, pitch));
			if (!std::isfinite(seconds) || seconds < 0.0 || seconds > MaxGroupPitchSeconds)
				return Lua::RaiseError(call, std::format("a group's pitch ramp must be 0 to {} seconds, got {}", MaxGroupPitchSeconds, seconds));
			auto permission = call.PrepareHostMutation();
			if (!permission)
				return Lua::RaiseError(call, permission.error());
			if (audio == nullptr)
				return 0;
			if (const Status set = audio->SetGroupPitch(group, static_cast<float>(pitch), seconds); !set)
				return Lua::RaiseError(call, set.error());
			return 0;
		}

		static int AudioGetGroupPitch(ScriptCall& call)
		{
			AudioSystem* audio = ScriptAudio(call);
			const auto group = static_cast<AudioGroup>(Lua::CheckEnum(call, 1, "AudioGroup"));
			Lua::Push(call, audio != nullptr ? audio->GetGroupPitch(group) : MakeDefaultAudioMix().Pitches[std::to_underlying(group)]);
			return 1;
		}

		// M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3I): the gameplay queries of sound
		// through walls. A point of a query: an Entity's simulation world position (TransformSystem::ComputeWorldMatrix, never
		// the interpolated pose), whose own colliders the casts leave out, or a vector.
		struct PropagationPoint
		{
			glm::vec3 Position{ 0.0f };
			UUID Entity{};
		};

		// Raises unless `position` is finite and within MaxPhysicsCoordinate, before the model casts anything.
		static void CheckPropagationPosition(ScriptCall& call, const glm::vec3& position, std::string_view name)
		{
			if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
				Lua::RaiseError(call, std::format("{} ({}, {}, {}) is not finite", name, position.x, position.y, position.z));
			else if (!IsWithinPhysicsRange(position))
				Lua::RaiseError(call, std::format("{} ({}, {}, {}) is out of range: each coordinate must be at most {} m", name, position.x, position.y, position.z, MaxPhysicsCoordinate));
		}

		static PropagationPoint CheckPropagationPoint(ScriptCall& call, int index, std::string_view name)
		{
			PropagationPoint point;
			if (lua_type(call.State, index) == LUA_TVECTOR)
			{
				point.Position = Lua::Check<glm::vec3>(call, index);
			}
			else
			{
				const ScriptEntityIdentity identity = Lua::Check<ScriptEntityIdentity>(call, index);
				if (const Status valid = ScriptProxy::ValidateEntityForRead(call.Engine->GetHost(), identity); !valid)
				{
					Lua::RaiseError(call, valid.error());
					return point;
				}
				const ConstEntity entity = std::as_const(call.Engine->GetHost().GetScene()).FindEntityByID(identity.ID);
				point.Position = glm::vec3(TransformSystem::ComputeWorldMatrix(entity)[3]);
				point.Entity = identity.ID;
			}
			CheckPropagationPosition(call, point.Position, name);
			return point;
		}

		// The default listener of the queries: the selected AudioListener's entity (else the primary camera's) at its
		// simulation world position, its body left out; the origin when the scene has neither (AudioSystem's rule).
		static PropagationPoint GetSimulationListener(const Scene& scene)
		{
			const AudioListenerSelection selection = SelectAudioListener(scene);
			const ConstEntity entity = selection.Entity.IsValid() ? scene.FindEntityByID(selection.Entity) : ConstEntity();
			if (!entity.IsValid())
				return PropagationPoint{};
			return PropagationPoint{ .Position = glm::vec3(TransformSystem::ComputeWorldMatrix(entity)[3]), .Entity = selection.Entity };
		}

		// The propagation from argument `fromIndex` to the point at `listenerIndex` (nil: the default listener). Raises
		// "audio is unavailable" outside a play session (no occlusion model), and for an invalid argument.
		static AudioPropagation ComputeScriptPropagation(ScriptCall& call, int fromIndex, int listenerIndex, PropagationPoint& from)
		{
			IScriptHost& host = call.Engine->GetHost();
			const AudioOcclusionModel* model = host.GetAudioOcclusion();
			PhysicsSystem* physics = host.GetPhysics();
			if (model == nullptr || physics == nullptr)
			{
				Lua::RaiseError(call, "audio is unavailable");
				return AudioPropagation{};
			}
			from = CheckPropagationPoint(call, fromIndex, "the source point");
			PropagationPoint listener;
			if (Lua::IsNoneOrNil(call, listenerIndex))
			{
				listener = GetSimulationListener(host.GetScene());
			}
			else
			{
				listener.Position = Lua::Check<glm::vec3>(call, listenerIndex);
				CheckPropagationPosition(call, listener.Position, "the listener point");
			}
			Result<AudioPropagation> propagation = ComputeAudioPropagation(host.GetScene(), *physics, *model,
				AudioPropagationRequest{ .From = from.Position,
					.To = listener.Position,
					.IgnoredEntities = { from.Entity, listener.Entity },
					.Tick = host.GetFrameState().Tick });
			if (!propagation)
			{
				Lua::RaiseError(call, propagation.error());
				return AudioPropagation{};
			}
			return *propagation;
		}

		// Audio.GetPropagation(from, to?) -> AudioPropagation.
		static int AudioGetPropagation(ScriptCall& call)
		{
			PropagationPoint from;
			const AudioPropagation propagation = ComputeScriptPropagation(call, 1, 2, from);
			lua_createtable(call.State, 0, 6);
			Lua::Push(call, propagation.Gain);
			lua_setfield(call.State, -2, "Gain");
			Lua::Push(call, propagation.LowPass);
			lua_setfield(call.State, -2, "LowPass");
			Lua::Push(call, propagation.Distance);
			lua_setfield(call.State, -2, "Distance");
			Lua::Push(call, propagation.Position);
			lua_setfield(call.State, -2, "Position");
			if (propagation.Portal.IsValid())
			{
				Lua::Push(call, ScriptEntityIdentity{ propagation.Portal, call.Engine->GetHost().GetSceneGeneration() });
				lua_setfield(call.State, -2, "Portal");
			}
			Lua::Push(call, propagation.Direct);
			lua_setfield(call.State, -2, "Direct");
			return 1;
		}

		// Audio.GetAudibility(from, source?, listener?) -> number: the propagation's gain times the distance law of `source`'s
		// AudioSource, else `from`'s when it is an entity with one, else the default AudioSpatialization; a non-spatial
		// source is heard at 1.
		static int AudioGetAudibility(ScriptCall& call)
		{
			PropagationPoint from;
			UUID sourceId = {};
			if (!Lua::IsNoneOrNil(call, 2))
			{
				const ScriptEntityIdentity identity = Lua::Check<ScriptEntityIdentity>(call, 2);
				if (const Status valid = ScriptProxy::ValidateEntityForRead(call.Engine->GetHost(), identity); !valid)
					return Lua::RaiseError(call, valid.error());
				sourceId = identity.ID;
			}
			const AudioPropagation propagation = ComputeScriptPropagation(call, 1, 3, from);
			const Scene& scene = call.Engine->GetHost().GetScene();
			AudioSpatialization spatialization;
			for (const UUID id : { sourceId, from.Entity })
			{
				const ConstEntity entity = id.IsValid() ? scene.FindEntityByID(id) : ConstEntity();
				if (!entity.IsValid() || !entity.HasComponent<AudioSourceComponent>())
					continue;
				const AudioSourceComponent& source = entity.GetComponent<AudioSourceComponent>();
				if (!source.Spatial)
				{
					Lua::Push(call, 1.0);
					return 1;
				}
				spatialization = AudioSpatialization{ .Model = source.Attenuation,
					.MinDistance = source.MinDistance,
					.MaxDistance = source.MaxDistance,
					.Rolloff = source.Rolloff,
					.DopplerFactor = source.DopplerFactor };
				break;
			}
			Lua::Push(call, static_cast<double>(ComputeAudioAudibility(propagation, spatialization)));
			return 1;
		}

		// M72 (decision 3I): the keys of a OneShotOptions table.
		constexpr std::array<std::string_view, 5> OneShotOptionKeys = { "Pitch", "Occluded", "LowPass", "HighPass", "Send" };

		// Audio.PlayOneShot's options (argument `index`): nil, or a table holding only OneShotOptionKeys whose values are
		// numbers, Occluded a boolean (nil leaves a default); the ranges are ValidateAudioOneShotOptions'.
		static AudioOneShotOptions ReadOneShotOptions(ScriptCall& call, int index)
		{
			AudioOneShotOptions options;
			if (Lua::IsNoneOrNil(call, index))
				return options;
			if (!lua_istable(call.State, index))
				Lua::RaiseError(call, std::format("argument #{} expected OneShotOptions table, got {}", index, luaL_typename(call.State, index)));
			lua_pushnil(call.State);
			while (lua_next(call.State, index) != 0)
			{
				if (lua_type(call.State, -2) != LUA_TSTRING)
					Lua::RaiseError(call, std::format("options has a {} key; OneShotOptions keys are Pitch, Occluded, LowPass, HighPass and Send", luaL_typename(call.State, -2)));
				size_t length = 0;
				const char* text = lua_tolstring(call.State, -2, &length);
				const std::string_view key(text, length);
				if (std::ranges::find(OneShotOptionKeys, key) == OneShotOptionKeys.end())
				{
					const std::string shown = length <= MaxShownFilterOptionKeyBytes ? std::string(key) : std::format("a key of {} bytes", length);
					Lua::RaiseError(call, std::format("unknown OneShotOptions key '{}': expected Pitch, Occluded, LowPass, HighPass or Send", shown));
				}
				lua_pop(call.State, 1);
			}
			const auto readNumber = [&call, index](const char* name) -> std::optional<double>
			{
				lua_rawgetfield(call.State, index, name);
				if (lua_isnil(call.State, -1))
				{
					lua_pop(call.State, 1);
					return std::nullopt;
				}
				if (lua_type(call.State, -1) != LUA_TNUMBER)
					Lua::RaiseError(call, std::format("options.{} expected number, got {}", name, luaL_typename(call.State, -1)));
				const double value = lua_tonumber(call.State, -1);
				lua_pop(call.State, 1);
				return value;
			};
			// A double out of a float's range is refused as the value itself, never as the float it would round to.
			const auto toFloat = [&call](const char* name, double value)
			{
				if (!std::isfinite(value) || std::abs(value) > static_cast<double>(std::numeric_limits<float>::max()))
					Lua::RaiseError(call, std::format("options.{} must be a finite number, got {}", name, value));
				return static_cast<float>(value);
			};
			if (const std::optional<double> pitch = readNumber("Pitch"); pitch.has_value())
				options.Pitch = toFloat("Pitch", *pitch);
			lua_rawgetfield(call.State, index, "Occluded");
			if (!lua_isnil(call.State, -1))
			{
				if (!lua_isboolean(call.State, -1))
					Lua::RaiseError(call, std::format("options.Occluded expected boolean, got {}", luaL_typename(call.State, -1)));
				options.Occluded = lua_toboolean(call.State, -1) != 0;
			}
			lua_pop(call.State, 1);
			if (const std::optional<double> lowPass = readNumber("LowPass"); lowPass.has_value())
				options.Filter.LowPass = toFloat("LowPass", *lowPass);
			if (const std::optional<double> highPass = readNumber("HighPass"); highPass.has_value())
				options.Filter.HighPass = toFloat("HighPass", *highPass);
			if (const std::optional<double> send = readNumber("Send"); send.has_value())
				options.Send = toFloat("Send", *send);
			return options;
		}

		static int AudioPlayOneShot(ScriptCall& call)
		{
			AudioSystem* audio = ScriptAudio(call);
			const auto clip = Lua::Check<AssetHandle>(call, 1);
			const auto position = Lua::IsNoneOrNil(call, 2) ? std::nullopt : std::optional{ Lua::Check<glm::vec3>(call, 2) };
			const float volume = Lua::IsNoneOrNil(call, 3) ? 1.0f : Lua::Check<float>(call, 3);
			const auto group = static_cast<AudioGroup>(Lua::CheckEnum(call, 4, "AudioGroup"));
			const AudioOneShotOptions options = ReadOneShotOptions(call, 5);
			if (!clip.IsValid() || volume < 0)
				return Lua::RaiseError(call, "one-shot needs a valid clip and nonnegative volume");
			// The checks AudioSystem::PlayOneShot and the engine make, so a call is refused alike with or without an engine.
			if (!std::isfinite(volume) || (position.has_value() && !(std::isfinite(position->x) && std::isfinite(position->y) && std::isfinite(position->z))))
				return Lua::RaiseError(call, "one-shot needs a finite volume and position");
			if (const Status valid = ValidateAudioOneShotOptions(options); !valid)
				return Lua::RaiseError(call, valid.error());
			auto permission = call.PrepareHostMutation();
			if (!permission)
				return Lua::RaiseError(call, permission.error());
			if (audio == nullptr)
				return 0;
			auto voice = audio->PlayOneShot(clip, position, volume, group, options);
			if (!voice)
				return Lua::RaiseError(call, voice.error());
			return 0;
		}

		// M40 (Docs/Decisions/0057-m40-music.md decision 6): the session's music (a session without an audio engine has one
		// too), or "audio is unavailable" outside a play session (the edit evaluation, fixtures without one).
		static SessionMusic& ScriptMusic(ScriptCall& call)
		{
			SessionMusic* music = call.Engine->GetHost().GetMusic();
			if (music == nullptr)
				Lua::RaiseError(call, "audio is unavailable");
			return *music;
		}

		// The keys of a MusicOptions table, and the longest key an error names in full.
		constexpr std::array<std::string_view, 5> MusicOptionKeys = { "Volume", "FadeSeconds", "Loop", "Intro", "Pitch" };
		constexpr size_t MaxShownMusicOptionKeyBytes = 32;

		// The MusicOptions member `name` of the table at `index`, read raw: nil leaves the request's default; a value of
		// another type than `type` raises, naming the member. Leaves the value on the stack when it returns true.
		static bool PushMusicOption(ScriptCall& call, int index, const char* name, int type, std::string_view typeName)
		{
			lua_rawgetfield(call.State, index, name);
			if (lua_isnil(call.State, -1))
			{
				lua_pop(call.State, 1);
				return false;
			}
			if (lua_type(call.State, -1) != type)
				Lua::RaiseError(call, std::format("options.{} expected {}, got {}", name, typeName, luaL_typename(call.State, -1)));
			return true;
		}

		// Audio.PlayMusic's options (argument `index`): nil, or a table holding only MusicOptionKeys, whose values have
		// their types (the ranges are ValidateMusicRequest's).
		static void ReadMusicOptions(ScriptCall& call, int index, MusicRequest& request)
		{
			if (Lua::IsNoneOrNil(call, index))
				return;
			if (!lua_istable(call.State, index))
				Lua::RaiseError(call, std::format("argument #{} expected MusicOptions table, got {}", index, luaL_typename(call.State, index)));
			lua_pushnil(call.State);
			while (lua_next(call.State, index) != 0)
			{
				if (lua_type(call.State, -2) != LUA_TSTRING)
					Lua::RaiseError(call, std::format("options has a {} key; MusicOptions keys are Volume, FadeSeconds, Loop, Intro and Pitch", luaL_typename(call.State, -2)));
				size_t length = 0;
				const char* text = lua_tolstring(call.State, -2, &length);
				const std::string_view key(text, length);
				if (std::ranges::find(MusicOptionKeys, key) == MusicOptionKeys.end())
				{
					const std::string shown = length <= MaxShownMusicOptionKeyBytes ? std::string(key) : std::format("a key of {} bytes", length);
					Lua::RaiseError(call, std::format("unknown MusicOptions key '{}': expected Volume, FadeSeconds, Loop, Intro or Pitch", shown));
				}
				lua_pop(call.State, 1);
			}
			if (PushMusicOption(call, index, "Volume", LUA_TNUMBER, "number"))
			{
				// Kept as asked (ValidateMusicRequest checks its range), so Audio.GetMusic returns the very number.
				request.Volume = lua_tonumber(call.State, -1);
				lua_pop(call.State, 1);
			}
			if (PushMusicOption(call, index, "FadeSeconds", LUA_TNUMBER, "number"))
			{
				request.FadeSeconds = lua_tonumber(call.State, -1);
				lua_pop(call.State, 1);
			}
			if (PushMusicOption(call, index, "Loop", LUA_TBOOLEAN, "boolean"))
			{
				request.Loop = lua_toboolean(call.State, -1) != 0;
				lua_pop(call.State, 1);
			}
			if (PushMusicOption(call, index, "Intro", LUA_TUSERDATA, "AssetRef"))
			{
				// Another engine value (an Entity, a Color) is a userdata too: only an AssetRef is an intro.
				if (lua_userdatatag(call.State, -1) != std::to_underlying(Detail::ScriptValueTag::AssetRef))
					Lua::RaiseError(call, "options.Intro expected AssetRef, got another engine value");
				request.Intro = Lua::Check<AssetHandle>(call, lua_gettop(call.State));
				lua_pop(call.State, 1);
			}
			if (PushMusicOption(call, index, "Pitch", LUA_TNUMBER, "number"))
			{
				// M72: kept as asked (ValidateMusicRequest checks its range), as Volume.
				request.Pitch = lua_tonumber(call.State, -1);
				lua_pop(call.State, 1);
			}
		}

		static int AudioPlayMusic(ScriptCall& call)
		{
			SessionMusic& music = ScriptMusic(call);
			MusicRequest request;
			request.Clip = Lua::Check<AssetHandle>(call, 1);
			ReadMusicOptions(call, 2, request);
			// Every check, the intro's format included, before the host mutation, so a refused call changes nothing.
			if (const Status valid = music.Check(request); !valid)
				return Lua::RaiseError(call, valid.error());
			const auto permission = call.PrepareHostMutation();
			if (!permission)
				return Lua::RaiseError(call, permission.error());
			if (const Status played = music.Play(request); !played)
				return Lua::RaiseError(call, played.error());
			return 0;
		}

		static int AudioStopMusic(ScriptCall& call)
		{
			SessionMusic& music = ScriptMusic(call);
			const double fadeSeconds = Lua::IsNoneOrNil(call, 1) ? 0.0 : Lua::Check<double>(call, 1);
			if (const Status valid = ValidateMusicFade(fadeSeconds); !valid)
				return Lua::RaiseError(call, valid.error());
			const auto permission = call.PrepareHostMutation();
			if (!permission)
				return Lua::RaiseError(call, permission.error());
			if (const Status stopped = music.Stop(fadeSeconds); !stopped)
				return Lua::RaiseError(call, stopped.error());
			return 0;
		}

		static int AudioGetMusic(ScriptCall& call)
		{
			const std::optional<MusicState>& state = ScriptMusic(call).GetState();
			if (!state.has_value())
			{
				Lua::PushNil(call);
				return 1;
			}
			lua_createtable(call.State, 0, 5);
			Lua::Push(call, state->Clip);
			lua_setfield(call.State, -2, "Clip");
			// nil for a request without an intro (an invalid handle pushes nil).
			Lua::Push(call, state->Intro);
			lua_setfield(call.State, -2, "Intro");
			Lua::Push(call, state->Volume);
			lua_setfield(call.State, -2, "Volume");
			Lua::Push(call, state->Loop);
			lua_setfield(call.State, -2, "Loop");
			Lua::Push(call, state->Pitch);
			lua_setfield(call.State, -2, "Pitch");
			return 1;
		}

	}

	namespace ScriptBindings {

		Status RegisterAudio(ScriptApiRegistry& api)
		{
			// M40 (Docs/Decisions/0057-m40-music.md decision 6): the session's music.
			ENGINE_TRY(api.RegisterAlias("MusicOptions", "{Volume: number?, FadeSeconds: number?, Loop: boolean?, Intro: AssetRef?, Pitch: number?}",
				std::format("Audio.PlayMusic's options: Volume, the music's linear level (0 to 1; default 1; louder music raises the Music group with SetGroupVolume); FadeSeconds, the "
							"fade to it (0 to {}; default 0, at once); Loop (default true), which loops the clip after its intro; Intro, a "
							"clip played once before the clip, which follows it from the first frame after its last (both of one sample rate, "
							"channel count and sample format: two sound effects or two imported files); Pitch, a multiplier of the clip's speed "
							"({} to {}; default 1): a voice that starts plays at it and the music already playing takes it at once, while a "
							"voice fading out keeps its own (ramp the Music group with SetGroupPitch to slide it). No other key is accepted.",
					MaxMusicFadeSeconds, MinAudioPitch, MaxAudioPitch)));
			ENGINE_TRY(api.RegisterAlias("MusicState", "{Clip: AssetRef, Intro: AssetRef?, Volume: number, Loop: boolean, Pitch: number}",
				"The session's music as scripts last asked for it with Audio.PlayMusic: its clip, intro, Volume, Loop and Pitch."));
			// M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3I): a one-shot's options.
			ENGINE_TRY(api.RegisterAlias("OneShotOptions", "{Pitch: number?, Occluded: boolean?, LowPass: number?, HighPass: number?, Send: number?}",
				std::format("Audio.PlayOneShot's options: Pitch, a multiplier of the clip's speed (at least {}; default 1; played at its pitch "
							"times its group's, at most {}, as an AudioSource's Pitch); Occluded, whether a spatial one-shot is heard through "
							"walls and rooms as Audio.GetPropagation describes (default nil: the project's Audio.Occlusion.Enabled; a one-shot "
							"names no entity, so a collider its position lies inside muffles it: play it just outside the surface); LowPass and "
							"HighPass, the one-shot's own filter cutoffs in Hz ({} to {}; nil or 0 is off; occlusion muffles further); Send, its "
							"reverb send, a multiplier of its group's (0 to {}; default 1). No other key is accepted.",
					MinAudioPitch, MaxAudioPitch, MinAudioFilterHz, MaxAudioFilterHz, MaxAudioReverbSend)));
			ENGINE_TRY(api.RegisterAlias("AudioPropagation", "{Gain: number, LowPass: number, Distance: number, Position: vector, Portal: Entity?, Direct: boolean}",
				"How a sound reaches the listener through walls and rooms (Audio.GetPropagation): Gain, its level (0 to 1); LowPass, the "
				"cutoff in Hz it is muffled to (0 none); Distance, the path's length in metres; Position, where it is heard from (the point "
				"itself, or along the doorway its path enters the listener's room through, at the path's length); Portal, that doorway's "
				"AudioPortal (nil for the direct path); Direct, whether it came straight through the walls between."));
			// M56 (Docs/Decisions/0076-m56-audio-effects-and-ambience.md decision 3H): the group filters.
			ENGINE_TRY(api.RegisterAlias("AudioFilterOptions", "{LowPass: number?, HighPass: number?, Seconds: number?}",
				std::format("Audio.SetGroupFilter's filter: LowPass and HighPass, cutoffs in Hz ({} to {}; nil or 0 is off), and Seconds, the ramp "
							"to them (0 to {}; default 0, at once). No other key is accepted.",
					MinAudioFilterHz, MaxAudioFilterHz, Utils::MaxGroupFilterSeconds)));
			ENGINE_TRY(api.RegisterAlias("AudioFilter", "{LowPass: number, HighPass: number}",
				"A group's filter as scripts last asked for it with Audio.SetGroupFilter: its cutoffs in Hz, 0 for a section that is off."));
			const ScriptMemberOptions read{ .Mutates = false };
			api.Module("Audio", "Session-scoped mixing, one-shot playback, the session's music and sound through walls.")
				.Function("PlayOneShot", Utils::AudioPlayOneShot, "(clip: AssetRef, position: vector?, volume: number?, group: AudioGroup?, options: OneShotOptions?) -> ()",
					std::format("Play a non-spatial one-shot when position is nil, otherwise spatial; volume defaults 1 and group Sfx; options sets its pitch, occlusion, filter and reverb send (the bell's last stroke slow and low: {{Pitch = 0.5}}; a chime heard through the inn's walls: {{Occluded = true}}). At most {} one-shots start per frame; a later call in the frame raises an error. Raises for an unknown option or one out of range. A play session without audio (a test run's discovery of its suites) checks the call and plays nothing.", MaxAudioOneShotsPerFrame),
					{ .EnumParameters = { { 4, "AudioGroup", true, "Sfx" } } })
				.Function("SetGroupVolume", Utils::AudioSetGroupVolume, "(group: AudioGroup, volume: number) -> ()", "Set nonnegative session group gain; the prior mix is restored when the audio system stops. A play session without audio checks the call and ignores it.", { .EnumParameters = { { 1, "AudioGroup", false, {} } } })
				.Function("GetGroupVolume", Utils::AudioGetGroupVolume, "(group: AudioGroup) -> number", "Read the session group gain; 1, the default mix, in a play session without audio.", { .Mutates = false, .EnumParameters = { { 1, "AudioGroup", false, {} } } })
				.Function("SetGroupFilter", Utils::AudioSetGroupFilter, "(group: AudioGroup, filter: AudioFilterOptions) -> ()",
					"Filter the session's group, its reverb send included: a low-pass (LowPass, Hz) and a high-pass (HighPass, Hz), each off when nil "
					"or 0, reached over filter.Seconds (default 0, at once): the world under water or behind a pause menu (Time.PauseWorld(\"Finish\") "
					"with a low-pass on Sfx and Ambience). The mix is the session's: it holds through Scene.Load and Scene.Reload, every session "
					"starts with every filter off, and the prior mix is restored when the audio system stops. Raises for an unknown key or a value "
					"out of range; a play session without audio checks the call and ignores it.",
					{ .EnumParameters = { { 1, "AudioGroup", false, {} } } })
				.Function("GetGroupFilter", Utils::AudioGetGroupFilter, "(group: AudioGroup) -> AudioFilter",
					"Read the filter the session's group goes to, as scripts last asked for it (never a ramp's progress, so it reads the same in "
					"every run); both cutoffs 0, the default mix, in a play session without audio.",
					{ .Mutates = false, .EnumParameters = { { 1, "AudioGroup", false, {} } } })
				.Function("SetGroupSend", Utils::AudioSetGroupSend, "(group: AudioGroup, level: number) -> ()",
					"Set how much of the session's group reaches the listener's reverb, 0 to 1 (an AudioSourceEffects' ReverbSend scales its source's "
					"share); the default mix sends Sfx and Ambience at 1, Music and Ui at 0. The mix is the session's, as SetGroupFilter's. A play "
					"session without audio checks the call and ignores it.",
					{ .EnumParameters = { { 1, "AudioGroup", false, {} } } })
				.Function("GetGroupSend", Utils::AudioGetGroupSend, "(group: AudioGroup) -> number",
					"Read the session group's reverb send; the default mix's in a play session without audio.",
					{ .Mutates = false, .EnumParameters = { { 1, "AudioGroup", false, {} } } })
				.Function("SetGroupPitch", Utils::AudioSetGroupPitch, "(group: AudioGroup, pitch: number, seconds: number?) -> ()",
					std::format("Set the session group's pitch, a multiplier of every voice of the group ({} to {}; a voice plays at its own "
								"pitch times its group's, at most {}), reached linearly over seconds (0 to {}; default 0, at once): every "
								"group sinking to a quarter over three seconds as the world winds down, beside Time.SetTimeScale, which never "
								"moves audio by itself. A pitch never reaches 0: hold the voices that must fall silent with Time.PauseWorld. "
								"The mix is the session's, as SetGroupFilter's: it holds through Scene.Load and Scene.Reload, a ramp in progress "
								"included, every session starts at 1, and the prior mix is restored when the audio system stops. Ramps follow "
								"the mixed frames: simulation time in lockstep, test runs and replays. Raises for a value out of range; a play "
								"session without audio checks the call and ignores it.",
						MinAudioPitch, MaxAudioPitch, MaxAudioPitch, Utils::MaxGroupPitchSeconds),
					{ .EnumParameters = { { 1, "AudioGroup", false, {} } } })
				.Function("GetGroupPitch", Utils::AudioGetGroupPitch, "(group: AudioGroup) -> number",
					"Read the pitch the session's group goes to, as scripts last asked for it (never a ramp's progress, so it reads the same "
					"in every run); 1, the default mix, in a play session without audio.",
					{ .Mutates = false, .EnumParameters = { { 1, "AudioGroup", false, {} } } })
				.Function("GetPropagation", Utils::AudioGetPropagation, "(from: Entity | vector, to: vector?) -> AudioPropagation",
					"How a sound at from (an Entity's simulation position, its own colliders left out, or a point) reaches to (nil: the listener, the "
					"primary AudioListener's entity, else the primary camera's, at its simulation position): straight through the physics "
					"colliders between, each muffling by its AudioOccluder, its layer's material or the project's Audio.Occlusion.Default, or "
					"round through open AudioPortals from AudioRoom to AudioRoom, whichever is louder. It reads the simulation's transforms "
					"and the physics world as the last step left it, so called from OnFixedUpdate it is the same in every configuration and "
					"frame rate, provided the listener is simulation state too (an AudioListener moved only in the fixed step, or the "
					"player's position passed as to). The from entity's and the listener's own colliders never occlude them, but any other "
					"entity's does, the one a point lies inside included (a listener camera inside its player's body: keep the AudioListener "
					"outside colliders, or pass to). It describes the project's model whether or not voices are occluded "
					"(Audio.Occlusion.Enabled). Works without an audio engine; raises for a point that is not finite or out of the physics "
					"range, and \"audio is unavailable\" outside a play session.",
					read)
				.Function("GetAudibility", Utils::AudioGetAudibility, "(from: Entity | vector, source: Entity?, listener: vector?) -> number",
					"How audible a sound at from is at the listener, 0 to 1 (subtitles shown, faded or \"[muffled voices]\"): "
					"Audio.GetPropagation's gain times the distance law of source's AudioSource, else from's when it is an entity with one, "
					"else the default (Inverse, 1 to 50 m); a non-spatial source is 1. listener replaces the listener as GetPropagation's to "
					"does. Deterministic in OnFixedUpdate under GetPropagation's condition; works without an audio engine; raises as "
					"GetPropagation does.",
					read)
				.Function("PlayMusic", Utils::AudioPlayMusic, "(clip: AssetRef, options: MusicOptions?) -> ()",
					std::format("Plays clip as the session's music: non-spatial, in the Music group, at music priority (effects never steal "
								"it), owned by the play session, so it plays on through Scene.Load and Scene.Reload. With no music playing, "
								"clip starts, its level rising from 0 to Volume over FadeSeconds. When clip is the music already playing, its "
								"voice is kept, never restarted: its level fades from where it is to Volume (which also ducks it) and Loop is "
								"applied, so every scene of a chain calls PlayMusic with its track and the track goes on through each "
								"doorway. Another clip crossfades over FadeSeconds: the playing voice fades out and stops while clip fades "
								"in, and a clip still fading out is taken back and fades up again. At most {} music voices play at once (the "
								"current one and those still fading out; the oldest fading one stops first). A clip played once (Loop false) stays the "
								"session's music until StopMusic or another PlayMusic, and starts again when asked for after it ended. With "
								"Intro, a voice that starts plays the intro once, then the clip from the first frame after the intro's last, "
								"sample-accurate, Loop looping the clip (an opening and its loop as two files); the intro matters only when a "
								"voice starts, and a missing one plays the clip alone. Fades "
								"follow the voice's mixed frames: simulation time in lockstep, test runs and replays. Callable in every "
								"callback, phase and test case; the engine's own failures (a voice pool full of higher-priority voices) are "
								"logged, not raised; a session without audio (a test run's discovery of its suites) records the request and "
								"plays nothing. Raises for a nil clip, an unknown option or one out of range, an intro whose sample rate, "
								"channel count or sample format differs from the clip's (a sound effect and an imported file never chain), and \"audio is unavailable\" outside a play session (edit "
								"evaluations).",
						MaxMusicVoices))
				.Function("StopMusic", Utils::AudioStopMusic, "(fadeSeconds: number?) -> ()",
					std::format("Fades the session's music out over fadeSeconds (0 to {}; default 0, at once) and stops it; Audio.GetMusic returns "
								"nil from then on. Does nothing without music. Raises for a fade out of range and \"audio is unavailable\" "
								"outside a play session.",
						MaxMusicFadeSeconds))
				.Function("GetMusic", Utils::AudioGetMusic, "() -> MusicState?",
					"Returns the session's music as scripts last asked for it with Audio.PlayMusic (its clip, intro, Volume, Loop and Pitch), or nil before "
					"the first PlayMusic and after StopMusic. It never reports the voice's progress, so it reads the same in live play, "
					"lockstep, test runs and replays, with or without audio. Raises \"audio is unavailable\" outside a play session.",
					read);
			return {};
		}

	}
}
