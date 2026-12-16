#include "TestsPCH.h"
#include "Engine/Session/PlaySession.h"

#include "EditorCore/Play/EditorPlayController.h"
#include "Engine/Core/Random.h"
#include "Engine/Scene/Components/AnimatorComponent.h"
#include "Engine/Scene/Components/AnimatorIkComponent.h"
#include "Engine/Scene/Components/AudioSourceComponent.h"
#include "Engine/Scene/Components/CharacterControllerComponent.h"
#include "Engine/Scene/Components/DecalSetComponent.h"
#include "Engine/Scene/Components/NavAccessComponent.h"
#include "Engine/Scene/Components/NavAgentComponent.h"
#include "Engine/Scene/Components/NavObstacleComponent.h"
#include "Engine/Scene/Components/NavPassageComponent.h"
#include "Engine/Scene/Components/TransformComponent.h"
#include "Engine/Scene/Components/SubSceneComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Components/TrailComponent.h"
#include "Engine/Scene/Components/UiCanvasComponent.h"
#include "Engine/Scene/Components/UiRawImageComponent.h"
#include "Engine/Scene/Components/UiRectComponent.h"
#include "Engine/Scene/Components/VehicleWheelComponent.h"
#include "Engine/Scene/Components/WaterComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Scene/PhysicsSystem.h"
#include "Engine/Scripting/ScriptEngine.h"
#include "Support/AutomationTestClient.h"
#include "Support/ExpectLog.h"
#include "Support/Fuzz.h"
#include "Support/PhysicsTestScene.h"
#include "Support/TestTimeout.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Engine {

	namespace Test {

		struct ScriptBindingFuzzCase
		{
			std::string Name{};
			std::string Statement{};
			std::string ErrorMember{};
			bool Valid = false;
		};

		static std::string SubstituteFuzzArgument(std::string text, std::string_view argument)
		{
			size_t position = 0;
			while ((position = text.find('@', position)) != std::string::npos)
			{
				text.replace(position, 1, argument);
				position += argument.size();
			}
			return text;
		}

		static void AddFuzzFamily(std::vector<ScriptBindingFuzzCase>& cases, std::string_view member,
			std::string_view statement, std::span<const std::string_view> invalid, std::span<const std::string_view> valid)
		{
			for (const std::string_view argument : invalid)
				cases.push_back({ std::format("{} rejects {}", member, argument), SubstituteFuzzArgument(std::string(statement), argument), std::string(member), false });
			for (const std::string_view argument : valid)
				cases.push_back({ std::format("{} accepts {}", member, argument), SubstituteFuzzArgument(std::string(statement), argument), {}, true });
		}

		static std::vector<ScriptBindingFuzzCase> BindingFuzzCorpus()
		{
			// Numeric-looking strings must not coerce. Vector components vary independently so validation cannot check x only.
			const std::array<std::string_view, 10> invalidNumbers = { "0/0", "math.huge", "-math.huge", "-1", "1e30", "'1'", "{}", "true", "nil", "-1e30" };
			const std::array<std::string_view, 9> invalidVectors = {
				"vector.create(0/0,0,0)", "vector.create(0,math.huge,0)", "vector.create(0,0,-math.huge)",
				"vector.create(1e30,0,0)", "vector.create(0,-1e30,0)", "'vector'", "{}", "42", "Color.New(1,1,1)"
			};
			const std::array<std::string_view, 3> finiteVectors = { "vector.zero", "vector.create(1,-2,3)", "vector.create(-2,1,-1)" };
			const std::array<std::string_view, 3> positiveNumbers = { "0.25", "1", "7" };
			const std::array<std::string_view, 2> durations = { "0", "1" };
			const std::array<std::string_view, 5> invalidRotations = { "Quat.New(0,0,0,0)", "Quat.New(0,0/0,0,1)", "Quat.New(0,0,math.huge,1)", "vector.zero", "{}" };
			std::vector<ScriptBindingFuzzCase> cases;
			AddFuzzFamily(cases, "Physics.Raycast", "Physics.Raycast(@, vector.create(0,0,-1), 10)", invalidVectors, finiteVectors);
			AddFuzzFamily(cases, "Physics.RaycastAll", "Physics.RaycastAll(vector.create(0,0,3), vector.create(0,0,-1), @)", invalidNumbers, positiveNumbers);
			AddFuzzFamily(cases, "Physics.SphereCast", "Physics.SphereCast(vector.create(0,0,3), @, vector.create(0,0,-1), 10)", invalidNumbers, positiveNumbers);
			AddFuzzFamily(cases, "Physics.OverlapSphere", "Physics.OverlapSphere(vector.zero, @)", invalidNumbers, positiveNumbers);
			AddFuzzFamily(cases, "Physics.OverlapBox", "Physics.OverlapBox(@, vector.create(1,1,1))", invalidVectors, finiteVectors);
			// M55 (Docs/Decisions/0075-m55-riding-and-seating.md decision 6): the capsule query's base, height and radius.
			AddFuzzFamily(cases, "Physics.OverlapCapsule", "Physics.OverlapCapsule(@, 1.8, 0.3)", invalidVectors, finiteVectors);
			AddFuzzFamily(cases, "Physics.OverlapCapsule", "Physics.OverlapCapsule(vector.zero, @, 0.1)", invalidNumbers, positiveNumbers);
			AddFuzzFamily(cases, "Physics.OverlapCapsule", "Physics.OverlapCapsule(vector.zero, 20, @)", invalidNumbers, positiveNumbers);
			AddFuzzFamily(cases, "Physics.SetGravity", "Physics.SetGravity(@)", invalidVectors, std::array<std::string_view, 1>{ "vector.zero" });
			AddFuzzFamily(cases, "RigidBody:AddForce", "dynamic:AddForce(@)", invalidVectors, finiteVectors);
			AddFuzzFamily(cases, "RigidBody:AddForceAtPosition", "dynamic:AddForceAtPosition(vector.create(1,0,0), @)", invalidVectors, finiteVectors);
			AddFuzzFamily(cases, "RigidBody:AddTorque", "dynamic:AddTorque(@)", invalidVectors, finiteVectors);
			AddFuzzFamily(cases, "RigidBody:AddImpulse", "dynamic:AddImpulse(@)", invalidVectors, finiteVectors);
			AddFuzzFamily(cases, "RigidBody:AddAngularImpulse", "dynamic:AddAngularImpulse(@)", invalidVectors, finiteVectors);
			AddFuzzFamily(cases, "RigidBody:SetLinearVelocity", "dynamic:SetLinearVelocity(@); assert(dynamic:GetLinearVelocity() == @)", invalidVectors, finiteVectors);
			AddFuzzFamily(cases, "RigidBody:SetAngularVelocity", "dynamic:SetAngularVelocity(@); assert(dynamic:GetAngularVelocity() == @)", invalidVectors, finiteVectors);
			AddFuzzFamily(cases, "RigidBody:Teleport", "dynamic:Teleport(@)", invalidVectors, std::array<std::string_view, 1>{ "vector.create(10,2,0)" });
			AddFuzzFamily(cases, "RigidBody:MoveKinematic", "kinematic:MoveKinematic(@, Quat.Identity())", invalidVectors, std::array<std::string_view, 1>{ "vector.create(20,2,0)" });
			AddFuzzFamily(cases, "CharacterController:Move", "character:Move(@)", invalidVectors, finiteVectors);
			// M47 (Docs/Decisions/0065-m47-water.md decision 6): the water queries' point and time, through Physics.SampleWater
			// and the Pool's Water proxy (phase 8's ledger: before M48's MoveFree). A time is any finite number, nil the world's.
			const std::array<std::string_view, 6> invalidTimes = { "0/0", "math.huge", "-math.huge", "'1'", "{}", "true" };
			const std::array<std::string_view, 4> finiteTimes = { "0", "1", "-1", "nil" };
			AddFuzzFamily(cases, "Physics.SampleWater", "Physics.SampleWater(@)", invalidVectors, finiteVectors);
			AddFuzzFamily(cases, "Physics.SampleWater", "Physics.SampleWater(vector.zero, @)", invalidTimes, finiteTimes);
			AddFuzzFamily(cases, "Water:SampleHeight", "water:SampleHeight(@)", invalidVectors, finiteVectors);
			AddFuzzFamily(cases, "Water:IsUnderwater", "water:IsUnderwater(vector.zero, @)", invalidTimes, finiteTimes);
			AddFuzzFamily(cases, "CharacterController:MoveFree", "character:MoveFree(@)", invalidVectors, finiteVectors);
			// M54 (Docs/Decisions/0074-m54-terrain-for-islands.md decision 6), where its branch put it: beside the physics families
			// it extends, before M50's, M56's and M57's (the corpus order seeds each round's permutation, so the landing kept it).
			// A terrain point is any finite vector (a point off the terrain reads nil), so the huge finite ones are valid
			// here; the reads without arguments refuse a wrong receiver, and a wheel without a vehicle in force.
			const std::array<std::string_view, 6> invalidPoints = { "vector.create(0/0,0,0)", "vector.create(0,math.huge,0)", "vector.create(0,0,-math.huge)",
				"'vector'", "{}", "42" };
			const std::array<std::string_view, 3> finitePoints = { "vector.zero", "vector.create(1e30,0,0)", "vector.create(-2,1,-1)" };
			AddFuzzFamily(cases, "Physics.GetSurface", "Physics.GetSurface(Scene.FindByName('Fixed'), @)", invalidPoints, finitePoints);
			AddFuzzFamily(cases, "Terrain:SampleLayer", "assert(terrain:SampleLayer(@) == nil)", invalidPoints, finitePoints);
			cases.push_back({ "character ground surface", "assert(character:GetGroundSurface() == nil or character:GetGroundSurface().Friction ~= nil)", {}, true });
			cases.push_back({ "wrong ground surface receiver", "character.GetGroundSurface(dynamic)", "CharacterController:GetGroundSurface" });
			cases.push_back({ "wrong sample layer receiver", "terrain.SampleLayer(water, vector.zero)", "Terrain:SampleLayer" });
			cases.push_back({ "wheel without a vehicle", "wheel:GetContactSurface()", "VehicleWheel:GetContactSurface" });
			// M50 (Docs/Decisions/0069-m50-island-scenes-in-one-world.md decision 6): the Island anchor's requests, whatever the
			// order (a load leaves it Preparing, an unload cancels it), and its receiver and read-only fields refused. The anchor is
			// disabled, so no SubScenes phase prepares it.
			cases.push_back({ "SubScene:Load", "anchor:Load(); assert(anchor.State == 'Preparing')", {}, true });
			cases.push_back({ "SubScene:Unload", "anchor:Unload(); assert(anchor.State == 'Unloaded')", {}, true });
			cases.push_back({ "wrong sub-scene receiver", "anchor.Load(dynamic)", "SubScene:Load" });
			cases.push_back({ "wrong sub-scene table", "anchor.Unload({})", "SubScene:Unload" });
			cases.push_back({ "read-only sub-scene state", "anchor.State = 'Loaded'", "State" });
			cases.push_back({ "read-only activation tick", "anchor.ActivationTick = 1", "ActivationTick" });
			// M56 (Docs/Decisions/0076-m56-audio-effects-and-ambience.md decision 6): the group filters' and sends' arguments,
			// refused before the mixer (this session has no audio engine: valid calls are checked and ignored), and AudioSource:Play's
			// offset, refused before the source is reached (its valid offsets need an audio system, AudioBindings' cases).
			const std::array<std::string_view, 10> invalidFilters = { "{ LowPass = 5 }", "{ HighPass = 20001 }", "{ LowPass = 0/0 }",
				"{ HighPass = -1 }", "{ Seconds = -1 }", "{ Seconds = 61 }", "{ Seconds = 0/0 }", "{ Q = 1 }", "{ LowPass = '500' }", "500" };
			const std::array<std::string_view, 4> validFilters = { "{}", "{ LowPass = 500 }", "{ HighPass = 10, LowPass = 20000 }", "{ LowPass = 800, Seconds = 60 }" };
			AddFuzzFamily(cases, "Audio.SetGroupFilter", "Audio.SetGroupFilter('Ambience', @)", invalidFilters, validFilters);
			const std::array<std::string_view, 3> sendLevels = { "0", "0.5", "1" };
			AddFuzzFamily(cases, "Audio.SetGroupSend", "Audio.SetGroupSend('Sfx', @)", invalidNumbers, sendLevels);
			const std::array<std::string_view, 4> invalidGroups = { "'Wind'", "{}", "nil", "true" };
			const std::array<std::string_view, 4> groups = { "'Music'", "'Sfx'", "'Ui'", "'Ambience'" };
			AddFuzzFamily(cases, "Audio.GetGroupFilter", "Audio.GetGroupFilter(@)", invalidGroups, groups);
			AddFuzzFamily(cases, "Audio.GetGroupSend", "Audio.GetGroupSend(@)", invalidGroups, groups);
			const std::array<std::string_view, 7> invalidOffsets = { "-1", "0/0", "math.huge", "3601", "'1'", "{}", "true" };
			AddFuzzFamily(cases, "AudioSource:Play", "radio:Play(@)", invalidOffsets, std::span<const std::string_view>{});
			// M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 6): the group pitch, a one-shot's options
			// and the music's pitch, refused before the mixer (valid calls are checked and ignored without an audio engine; the
			// music records its request). A one-shot or a track of another asset type plays the silent clip.
			const std::array<std::string_view, 13> invalidPitches = { "0/0", "math.huge", "-math.huge", "-1", "1e30", "'1'", "{}", "true", "nil", "-1e30",
				"0", "0.005", "16.5" };
			const std::array<std::string_view, 4> validPitches = { "0.01", "0.25", "1", "16" };
			AddFuzzFamily(cases, "Audio.SetGroupPitch", "Audio.SetGroupPitch('Ambience', @, 3)", invalidPitches, validPitches);
			const std::array<std::string_view, 7> invalidPitchRamps = { "-1", "61", "0/0", "math.huge", "'1'", "{}", "true" };
			const std::array<std::string_view, 4> pitchRamps = { "nil", "0", "3", "60" };
			AddFuzzFamily(cases, "Audio.SetGroupPitch", "Audio.SetGroupPitch('Sfx', 0.5, @)", invalidPitchRamps, pitchRamps);
			AddFuzzFamily(cases, "Audio.SetGroupPitch", "Audio.SetGroupPitch(@, 1)", invalidGroups, groups);
			AddFuzzFamily(cases, "Audio.GetGroupPitch", "assert(Audio.GetGroupPitch(@) == 1)", invalidGroups, groups);
			const std::array<std::string_view, 12> invalidOneShotOptions = { "{ Pitch = 0 }", "{ Pitch = 0/0 }", "{ Pitch = 1e300 }", "{ LowPass = 5 }",
				"{ HighPass = 20001 }", "{ Send = 4.5 }", "{ Send = -1 }", "{ Volume = 1 }", "{ Pitch = '1' }", "{ Occluded = 1 }", "{ Occluded = 'yes' }", "2" };
			const std::array<std::string_view, 5> oneShotOptions = { "nil", "{}", "{ Pitch = 0.5, Occluded = true, LowPass = 800, HighPass = 40, Send = 2 }",
				"{ Pitch = 40 }", "{ Occluded = false }" };
			AddFuzzFamily(cases, "Audio.PlayOneShot", "Audio.PlayOneShot(Assets.Load('Assets/Prefabs/FuzzBody.prefab'), nil, 1, 'Sfx', @)", invalidOneShotOptions,
				oneShotOptions);
			// M72 (decision 3G): a spatial one-shot's options, with its position, checked before the mixer as the other mixer
			// families are (this session has no audio engine, so a valid call is checked and ignored). The occlusion at a one-shot's
			// start is AudioSystemTests.cpp's (an occluded spatial one-shot, a voice whose propagation fails).
			AddFuzzFamily(cases, "Audio.PlayOneShot",
				"Audio.PlayOneShot(Assets.Load('Assets/Prefabs/FuzzBody.prefab'), vector.create(1, 2, 3), 1, 'Sfx', @)", invalidOneShotOptions,
				oneShotOptions);
			const std::array<std::string_view, 5> invalidMusicPitches = { "{ Pitch = 0 }", "{ Pitch = 17 }", "{ Pitch = 0/0 }", "{ Pitch = true }", "{ Pitch = '1' }" };
			const std::array<std::string_view, 3> musicPitches = { "{ Pitch = 0.01 }", "{ Pitch = 16 }", "{ Pitch = 0.5, Volume = 0.5 }" };
			AddFuzzFamily(cases, "Audio.PlayMusic", "Audio.PlayMusic(Assets.Load('Assets/Prefabs/FuzzBody.prefab'), @)", invalidMusicPitches, musicPitches);
			// M72 (decision 3I): the propagation queries' points, refused before the physics casts (not finite, beyond the physics
			// range, another type); an entity is its simulation position, a listener point any point within the range.
			const std::array<std::string_view, 7> invalidQueryPoints = { "vector.create(0/0,0,0)", "vector.create(0,math.huge,0)", "vector.create(1e30,0,0)",
				"'vector'", "{}", "42", "nil" };
			const std::array<std::string_view, 3> queryPoints = { "vector.zero", "vector.create(-2,1,-1)", "Scene.FindByName('Fixed')" };
			const std::array<std::string_view, 5> invalidListenerPoints = { "vector.create(0/0,0,0)", "vector.create(0,0,-1e30)", "'vector'", "{}", "true" };
			const std::array<std::string_view, 3> listenerPoints = { "nil", "vector.zero", "vector.create(3,1,2)" };
			AddFuzzFamily(cases, "Audio.GetPropagation", "assert(Audio.GetPropagation(@).Gain >= 0)", invalidQueryPoints, queryPoints);
			AddFuzzFamily(cases, "Audio.GetPropagation", "assert(Audio.GetPropagation(vector.zero, @).Gain >= 0)", invalidListenerPoints, listenerPoints);
			AddFuzzFamily(cases, "Audio.GetAudibility", "assert(Audio.GetAudibility(@) <= 1)", invalidQueryPoints, queryPoints);
			AddFuzzFamily(cases, "Audio.GetAudibility", "assert(Audio.GetAudibility(vector.zero, nil, @) <= 1)", invalidListenerPoints, listenerPoints);
			const std::array<std::string_view, 4> invalidAudibilitySources = { "42", "'Radio'", "{}", "true" };
			const std::array<std::string_view, 2> audibilitySources = { "nil", "Scene.FindByName('Radio')" };
			AddFuzzFamily(cases, "Audio.GetAudibility", "assert(Audio.GetAudibility(vector.zero, @) >= 0)", invalidAudibilitySources, audibilitySources);
			// M57 (Docs/Decisions/0077-m57-ik-and-additive-layers.md decision 3I): the Rig's AnimatorIk helpers (two arms, then a
			// grounded leg) and its Animator's joint names, without a Skeleton: a limb, a goal, the weights, a look target, and the
			// read-only state refused. Finite vectors are goals, whatever their size, so only non-finite ones and other types fail.
			const std::array<std::string_view, 7> invalidGoals = { "vector.create(0/0,0,0)", "vector.create(0,math.huge,0)",
				"vector.create(0,0,-math.huge)", "'vector'", "{}", "42", "Color.New(1,1,1)" };
			const std::array<std::string_view, 8> invalidLimbs = { "0", "4", "-1", "0.5", "0/0", "'1'", "nil", "{}" };
			const std::array<std::string_view, 2> validLimbs = { "1", "2" };
			const std::array<std::string_view, 7> invalidWeights = { "0/0", "math.huge", "-1", "1.5", "'1'", "{}", "true" };
			const std::array<std::string_view, 3> validWeights = { "0", "0.5", "1" };
			AddFuzzFamily(cases, "AnimatorIk:SetLimbTarget", "rig.AnimatorIk:SetLimbTarget(1, @)", invalidGoals, finiteVectors);
			AddFuzzFamily(cases, "AnimatorIk:SetLimbTarget", "rig.AnimatorIk:SetLimbTarget(@, vector.zero)", invalidLimbs, validLimbs);
			AddFuzzFamily(cases, "AnimatorIk:SetLimbWeight", "rig.AnimatorIk:SetLimbWeight(2, @)", invalidWeights, validWeights);
			AddFuzzFamily(cases, "AnimatorIk:SetLimbWeight", "rig.AnimatorIk:SetLimbWeight(1, 1, @)", invalidWeights, validWeights);
			AddFuzzFamily(cases, "AnimatorIk:SetLookAt", "rig.AnimatorIk:SetLookAt(@)", invalidGoals, finiteVectors);
			AddFuzzFamily(cases, "AnimatorIk:SetLookAt", "rig.AnimatorIk:SetLookAt(vector.zero, @)", invalidWeights, validWeights);
			cases.push_back({ "Animator:GetJointNames", "assert(#rig.Animator:GetJointNames() == 0)", {}, true });
			cases.push_back({ "grounded limb target", "rig.AnimatorIk:SetLimbTarget(3, vector.zero)", "AnimatorIk:SetLimbTarget" });
			cases.push_back({ "stale look target", "rig.AnimatorIk:SetLookAt(saved.Stale)", "AnimatorIk:SetLookAt" });
			cases.push_back({ "read-only pelvis offset", "rig.AnimatorIk.PelvisOffset = -0.1", "PelvisOffset" });
			cases.push_back({ "read-only look direction", "rig.AnimatorIk.LookDirection = vector.create(0,0,1)", "LookDirection" });
			// M62 (Docs/Decisions/0083-m62-wildlife-crowds.md decision 6): FindPath's options and the other queries' refusal of
			// AroundObstacles (the scene has no navigation mesh, so the arguments are checked and nothing is found), the
			// crowd's proxies' writes with Velocity read only, and Move on a CharacterController added in the call, before its
			// character exists, removed again whether Move accepts or refuses (so the session's bodies stay ExpectedBodies).
			const std::array<std::string_view, 5> invalidOptions = { "{AroundObstacles = 1}", "{AroundObstacles = 'yes'}", "{Around = true}", "5",
				"{MinY = 0/0, AroundObstacles = true}" };
			const std::array<std::string_view, 3> validOptions = { "{AroundObstacles = true}", "{AroundObstacles = false, MinY = -1}", "nil" };
			AddFuzzFamily(cases, "Navigation.FindPath", "Navigation.FindPath(vector.zero, vector.create(1,0,1), nil, @)", invalidOptions, validOptions);
			AddFuzzFamily(cases, "Navigation.ClosestPoint", "Navigation.ClosestPoint(vector.zero, nil, nil, @)",
				std::array<std::string_view, 2>{ "{AroundObstacles = true}", "{AroundObstacles = false}" }, std::array<std::string_view, 1>{ "{MinY = -1}" });
			AddFuzzFamily(cases, "MaxSpeed", "herd.MaxSpeed = @", invalidNumbers, std::array<std::string_view, 2>{ "0", "7" });
			AddFuzzFamily(cases, "DesiredVelocity", "herd.DesiredVelocity = @", invalidVectors, finiteVectors);
			AddFuzzFamily(cases, "Radius", "post.Radius = @", invalidNumbers, positiveNumbers);
			cases.push_back({ "read-only agent velocity", "herd.Velocity = vector.zero", "Velocity" });
			// M73 (Docs/Decisions/0097-m73-doors-that-change-paths.md decision 6): the walking queries' passage keys (FindPath's
			// and IsReachable's), ClosestPoint's refusal of them, IsPassageOpen's argument (the scene has no navigation mesh, so
			// the arguments are checked and nothing is found), and the passage's and the access's proxies' writes.
			const std::array<std::string_view, 9> invalidPassageOptions = { "{Keys = 'Inn'}", "{Keys = {''}}", "{Keys = {string.rep('k', 33)}}", "{Keys = {1}}",
				"{Avoid = {true}}", "{AvoidPassages = {1}}", "{AvoidPassages = 'Gate'}", "{Access = 5}", "{Keys = table.create(33, 'Inn')}" };
			const std::array<std::string_view, 3> validPassageOptions = { "{Keys = {'Inn'}, Avoid = {'Cellar'}}",
				"{AvoidPassages = {Scene.FindByName('Gate')}, Access = Scene.FindByName('Porter')}", "nil" };
			AddFuzzFamily(cases, "Navigation.FindPath", "Navigation.FindPath(vector.zero, vector.create(1,0,1), nil, @)", invalidPassageOptions, validPassageOptions);
			AddFuzzFamily(cases, "Navigation.IsReachable", "Navigation.IsReachable(vector.zero, vector.create(1,0,1), nil, @)", invalidPassageOptions,
				validPassageOptions);
			AddFuzzFamily(cases, "Navigation.ClosestPoint", "Navigation.ClosestPoint(vector.zero, nil, nil, @)",
				std::array<std::string_view, 2>{ "{Keys = {'Inn'}}", "{Access = Scene.FindByName('Porter')}" }, std::array<std::string_view, 1>{ "{MinY = 0}" });
			AddFuzzFamily(cases, "Navigation.IsPassageOpen", "Navigation.IsPassageOpen(@)", std::array<std::string_view, 3>{ "nil", "5", "'Gate'" },
				std::array<std::string_view, 1>{ "Scene.FindByName('Gate')" });
			AddFuzzFamily(cases, "Key", "gate.Key = @", std::array<std::string_view, 3>{ "string.rep('k', 33)", "5", "nil" },
				std::array<std::string_view, 2>{ "''", "'Inn'" });
			AddFuzzFamily(cases, "Keys", "porter.Keys = @", std::array<std::string_view, 4>{ "{''}", "{string.rep('k', 33)}", "table.create(33, 'Inn')", "'Inn'" },
				std::array<std::string_view, 2>{ "{}", "{'Inn', 'Cellar'}" });
			AddFuzzFamily(cases, "AvoidPassages", "porter.AvoidPassages = @", std::array<std::string_view, 2>{ "{5}", "'Gate'" },
				std::array<std::string_view, 1>{ "{Scene.FindByName('Gate')}" });
			AddFuzzFamily(cases, "CharacterController:Move",
				"local fresh = Scene.FindByName('Fresh'); fresh:AddComponent('CharacterController'); "
				"local moved, failure = pcall(function() fresh.CharacterController:Move(@) end); fresh:RemoveComponent('CharacterController'); "
				"if not moved then error(failure, 0) end",
				invalidVectors, finiteVectors);
			// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 6): DecalSet:Place's position, rotation, size and opacity,
			// each refused before the ring, the set's and the trail's other methods, and their receivers refused.
			const std::array<std::string_view, 4> invalidDecalRotations = { "vector.zero", "{}", "42", "Color.New(1,1,1)" };
			const std::array<std::string_view, 2> decalRotations = { "Quat.Identity()", "Quat.New(0,0,0,7)" };
			const std::array<std::string_view, 8> invalidDecalSizes = { "vector.create(0,1,1)", "vector.create(1,-1,1)", "vector.create(1,1,1001)",
				"vector.create(0/0,1,1)", "vector.create(1,math.huge,1)", "'vector'", "{}", "42" };
			const std::array<std::string_view, 2> decalSizes = { "vector.create(0.5,0.5,0.5)", "vector.create(0.01,1000,2)" };
			AddFuzzFamily(cases, "DecalSet:Place", "tracks:Place(@)", invalidVectors, finiteVectors);
			AddFuzzFamily(cases, "DecalSet:Place", "tracks:Place(vector.zero, @)", invalidDecalRotations, decalRotations);
			AddFuzzFamily(cases, "DecalSet:Place", "tracks:Place(vector.zero, nil, @)", invalidDecalSizes, decalSizes);
			AddFuzzFamily(cases, "DecalSet:Place", "tracks:Place(vector.zero, nil, nil, @)", invalidWeights, validWeights);
			cases.push_back({ "DecalSet:GetCount", "assert(tracks:GetCount() >= 0)", {}, true });
			cases.push_back({ "DecalSet:Clear", "tracks:Clear(); assert(tracks:GetCount() == 0)", {}, true });
			cases.push_back({ "Trail:Clear", "wake:Clear()", {}, true });
			cases.push_back({ "Trail:GetPointCount", "assert(wake:GetPointCount() >= 0)", {}, true });
			cases.push_back({ "wrong decal set receiver", "tracks.Place(wake, vector.zero)", "DecalSet:Place" });
			cases.push_back({ "wrong trail receiver", "wake.Clear(tracks)", "Trail:Clear" });
			cases.push_back({ "wrong trail count receiver", "wake.GetPointCount(tracks)", "Trail:GetPointCount" });
			AddFuzzFamily(cases, "Time.SetTimeScale", "Time.SetTimeScale(@); assert(Time.GetTimeScale() == @)", invalidNumbers, durations);
			AddFuzzFamily(cases, "Task.Delay", "local task = Task.Delay(@, function() end); Task.Cancel(task)", invalidNumbers, durations);
			AddFuzzFamily(cases, "Input.IsGamepadConnected", "Input.IsGamepadConnected(@)", invalidNumbers, durations);
			// M63 (Docs/Decisions/0084-m63-rumble-and-rebinding.md decision 6): rebinding, in a session whose project has no
			// action, so every name is unknown and a reset of every action changes nothing; editor play keeps no player bindings.
			const std::array<std::string_view, 5> invalidActionNames = { "'Jump'", "''", "{}", "1", "true" };
			AddFuzzFamily(cases, "Input.GetBindings", "Input.GetBindings(@)", invalidActionNames, std::span<const std::string_view>{});
			AddFuzzFamily(cases, "Input.SetBindings", "Input.SetBindings(@, {})", invalidActionNames, std::span<const std::string_view>{});
			AddFuzzFamily(cases, "Input.SetBindings", "Input.SetBindings('Jump', @)", std::array<std::string_view, 4>{ "nil", "'Key.K'", "1", "{ Bindings = 'Key.K' }" },
				std::span<const std::string_view>{});
			AddFuzzFamily(cases, "Input.ResetBindings", "Input.ResetBindings(@)", invalidActionNames, std::array<std::string_view, 1>{ "nil" });
			const std::array<std::string_view, 8> invalidBindings = { "'Key.Nope'", "'Space'", "'Gamepad.Up'", "string.rep('K', 100)", "''", "{}", "nil", "1" };
			const std::array<std::string_view, 4> validBindings = { "'Key.F'", "'mouse.left'", "'Gamepad.LeftTrigger'", "'Gamepad.RightY'" };
			AddFuzzFamily(cases, "Input.FindBindingConflicts", "assert(#Input.FindBindingConflicts(@) == 0)", invalidBindings, validBindings);
			AddFuzzFamily(cases, "Input.FindBindingConflicts", "Input.FindBindingConflicts('Key.F', @)", invalidActionNames, std::array<std::string_view, 1>{ "nil" });
			AddFuzzFamily(cases, "Input.GetPressedControl", "Input.GetPressedControl(@)", std::array<std::string_view, 5>{ "'Joystick'", "''", "{}", "1", "true" },
				std::array<std::string_view, 4>{ "nil", "'Key'", "'Mouse'", "'Gamepad'" });
			cases.push_back({ "Input.GetActions", "assert(#Input.GetActions() == 0)", {}, true });
			cases.push_back({ "Input.SaveBindings", "local saved, reason = Input.SaveBindings(); assert(saved == false and type(reason) == 'string')", {}, true });
			cases.push_back({ "Input.GetBindingsLoadError", "assert(Input.GetBindingsLoadError() == nil)", {}, true });
			// M63 (decision 3H): rumble requests, kept in the paused editor session whatever its pads.
			const std::array<std::string_view, 7> invalidPads = { "-1", "4", "0.5", "0/0", "'0'", "{}", "nil" };
			const std::array<std::string_view, 2> validPads = { "0", "3" };
			AddFuzzFamily(cases, "Input.SetGamepadRumble", "Input.SetGamepadRumble(@, 1, 1, 0.5)", invalidPads, validPads);
			AddFuzzFamily(cases, "Input.SetGamepadRumble", "Input.SetGamepadRumble(0, @, 0, 0.5)",
				std::array<std::string_view, 7>{ "-0.1", "1.5", "0/0", "math.huge", "'1'", "{}", "nil" }, std::array<std::string_view, 3>{ "0", "0.5", "1" });
			AddFuzzFamily(cases, "Input.SetGamepadRumble", "Input.SetGamepadRumble(0, 0, 1, @)",
				std::array<std::string_view, 8>{ "0", "-1", "10.5", "0/0", "math.huge", "'1'", "{}", "nil" }, std::array<std::string_view, 3>{ "0.001", "1", "10" });
			AddFuzzFamily(cases, "Input.StopGamepadRumble", "Input.StopGamepadRumble(@)", std::span<const std::string_view>(invalidPads).first(6),
				std::array<std::string_view, 3>{ "nil", "0", "3" });
			AddFuzzFamily(cases, "Input.GetGamepadRumble", "Input.GetGamepadRumble(@)", invalidPads, validPads);
			AddFuzzFamily(cases, "Input.IsGamepadRumbleSupported", "assert(Input.IsGamepadRumbleSupported(@) == false)", invalidPads, validPads);
			AddFuzzFamily(cases, "Random.Integer", "Random.Integer(0, @)", invalidNumbers, durations);
			AddFuzzFamily(cases, "Mass", "dynamic.Mass = @", invalidNumbers, std::array<std::string_view, 1>{ "2" });
			// Zero is a valid velocity and wait duration, but not a cast direction or collision volume.
			cases.push_back({ "zero ray direction", "Physics.Raycast(vector.zero, vector.zero, 10)", "Physics.Raycast" });
			cases.push_back({ "zero cast distance", "Physics.Raycast(vector.zero, vector.create(0,0,1), 0)", "Physics.Raycast" });
			cases.push_back({ "zero sphere radius", "Physics.OverlapSphere(vector.zero, 0)", "Physics.OverlapSphere" });
			cases.push_back({ "negative box extent", "Physics.OverlapBox(vector.zero, vector.create(1,-1,1))", "Physics.OverlapBox" });
			cases.push_back({ "zero box extent", "Physics.OverlapBox(vector.zero, vector.create(1,1,0))", "Physics.OverlapBox" });
			cases.push_back({ "huge box extent", "Physics.OverlapBox(vector.zero, vector.create(1,1e30,1))", "Physics.OverlapBox" });
			cases.push_back({ "NaN box extent", "Physics.OverlapBox(vector.zero, vector.create(0/0,1,1))", "Physics.OverlapBox" });
			cases.push_back({ "infinite ray direction", "Physics.Raycast(vector.zero, vector.create(0,math.huge,0), 10)", "Physics.Raycast" });
			cases.push_back({ "subnormal ray direction", "Physics.Raycast(vector.zero, vector.create(0,0,1e-38), 10)", "Physics.Raycast" });
			cases.push_back({ "negative layer mask", "Physics.Raycast(vector.zero, vector.create(0,0,1), 1, -1)", "Physics.Raycast" });
			cases.push_back({ "fractional layer mask", "Physics.OverlapSphere(vector.zero, 1, 1.5)", "Physics.OverlapSphere" });
			cases.push_back({ "overflow layer mask", "Physics.OverlapBox(vector.zero, vector.create(1,1,1), nil, 4294967296)", "Physics.OverlapBox" });
			cases.push_back({ "unknown collision layer", "Physics.LayerMask('MissingFuzzLayer')", "Physics.LayerMask" });
			cases.push_back({ "static impulse", "fixed:AddImpulse(vector.create(1,0,0))", "RigidBody:AddImpulse" });
			cases.push_back({ "kinematic velocity", "kinematic:SetLinearVelocity(vector.create(1,0,0))", "RigidBody:SetLinearVelocity" });
			cases.push_back({ "dynamic kinematic movement", "dynamic:MoveKinematic(vector.zero, Quat.Identity())", "RigidBody:MoveKinematic" });
			cases.push_back({ "stale entity bounds", "Physics.GetBodyBounds(saved.Stale)", "Physics.GetBodyBounds" });
			cases.push_back({ "stale collider bounds", "Physics.GetColliderBounds(saved.Stale)", "Physics.GetColliderBounds" });
			// M36 (Docs/Decisions/0053-m36-contact-surfaces.md decision 5).
			cases.push_back({ "stale surface entity", "Physics.GetSurface(saved.Stale)", "Physics.GetSurface" });
			cases.push_back({ "wrong surface entity type", "Physics.GetSurface({})", "Physics.GetSurface" });
			cases.push_back({ "stale body proxy", "saved.StaleBody:AddForce(vector.create(1,0,0))", "RigidBody:AddForce" });
			cases.push_back({ "stale transform proxy", "saved.StaleTransform:Teleport(vector.zero)", "Transform:Teleport" });
			cases.push_back({ "wrong entity type", "Physics.GetBodyBounds({})", "Physics.GetBodyBounds" });
			cases.push_back({ "wrong task function", "Task.Spawn({})", "Task.Spawn" });
			cases.push_back({ "fractional wait ticks", "Task.WaitTicks(0.5)", "Task.WaitTicks" });
			for (const std::string_view rotation : invalidRotations)
			{
				// Constructor failures are intentional: malformed rotations must fail before the consuming physics call.
				const std::string member = rotation.starts_with("Quat.") ? "Quat.New" : "Physics.OverlapBox";
				cases.push_back({ std::format("invalid rotation {}", rotation), std::format("Physics.OverlapBox(vector.zero, vector.create(1,1,1), {})", rotation), member });
				const std::string capsuleMember = rotation.starts_with("Quat.") ? "Quat.New" : "Physics.OverlapCapsule";
				cases.push_back({ std::format("invalid capsule rotation {}", rotation), std::format("Physics.OverlapCapsule(vector.zero, 1.8, 0.3, {})", rotation),
					capsuleMember });
			}
			// M55: a capsule without a cylinder; the ridden body's read and its wrong receiver.
			cases.push_back({ "capsule without a cylinder", "Physics.OverlapCapsule(vector.zero, 0.6, 0.3)", "Physics.OverlapCapsule" });
			cases.push_back({ "CharacterController:GetRideBody", "assert(character:GetRideBody() == nil)", {}, true });
			cases.push_back({ "wrong ride-body receiver", "character.GetRideBody(dynamic)", "CharacterController:GetRideBody" });
			cases.push_back({ "known ray hit", "local hit = Physics.Raycast(vector.create(0,0,3), vector.create(0,0,-7), 10); assert(hit and hit.Entity.Name == 'Fixed' and math.abs(hit.Distance - 2.5) < 0.001)", {}, true });
			// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 6): the Photos family's arguments, refused before the album (this
			// editor renders nothing, so every valid name reads Unavailable), and the UiRawImage presentation methods' receiver. One
			// case per check: the Debug run's count is the corpus's first round (`minimum` below), which grows with every case.
			const std::array<std::string_view, 4> invalidPhotoNames = { "''", "string.rep('a', 65)", "'two words'", "42" };
			const std::array<std::string_view, 2> validPhotoNames = { "'Goat'", "string.rep('a', 64)" };
			AddFuzzFamily(cases, "Photos.Take", "Photos.Take(@)", invalidPhotoNames, validPhotoNames);
			const std::array<std::string_view, 6> invalidPhotoOptions = { "{ Width = 15 }", "{ Height = 8193 }", "{ Width = 0/0 }", "{ Ui = 'yes' }",
				"{ Camera = dynamic }", "{ Depth = 1 }" };
			const std::array<std::string_view, 2> validPhotoOptions = { "{ Width = 16, Height = 8192 }", "{ Ui = true }" };
			AddFuzzFamily(cases, "Photos.Take", "Photos.Take('Goat', @)", invalidPhotoOptions, validPhotoOptions);
			const std::array<std::string_view, 1> invalidPhotoName = { "'goat.png'" };
			const std::array<std::string_view, 1> validPhotoName = { "'a_B-9'" };
			AddFuzzFamily(cases, "Photos.GetStatus", "assert(Photos.GetStatus(@) == 'Unavailable')", invalidPhotoName, validPhotoName);
			AddFuzzFamily(cases, "Photos.Delete", "assert(Photos.Delete(@) == false)", invalidPhotoName, validPhotoName);
			AddFuzzFamily(cases, "UiRawImage:SetPresentationImage", "page:SetPresentationImage(@)", invalidPhotoName, validPhotoName);
			cases.push_back({ "Photos.List", "assert(#Photos.List() == 0)", {}, true });
			cases.push_back({ "UiRawImage:GetPresentationImage", "page:SetPresentationImage(nil); assert(page:GetPresentationImage() == nil)", {}, true });
			cases.push_back({ "wrong presentation image receiver", "page.SetPresentationImage(dynamic, 'Goat')", "UiRawImage:SetPresentationImage" });
			cases.push_back({ "zero mask excludes all", "assert(Physics.Raycast(vector.create(0,0,3), vector.create(0,0,-1), 10, 0) == nil)", {}, true });
			cases.push_back({ "known overlap", "local hits = Physics.OverlapSphere(vector.zero, 0.6); assert(#hits == 1 and hits[1].Name == 'Fixed')", {}, true });
			cases.push_back({ "finite huge direction normalizes safely", "local hit = Physics.Raycast(vector.create(0,0,3), vector.create(0,0,-1e30), 10); assert(hit and hit.Entity.Name == 'Fixed')", {}, true });
			cases.push_back({ "non-unit finite rotation normalizes safely", "local hits = Physics.OverlapBox(vector.zero, vector.create(1,1,1), Quat.New(0,0,0,7)); assert(#hits == 1 and hits[1].Name == 'Fixed')", {}, true });
			return cases;
		}

		static std::string BindingFuzzSource(const ScriptBindingFuzzCase& item, int64_t magnitude)
		{
			// Keep the call on authored line six, independent of seed or transport. k adds finite nonzero force samples.
			return std::format("local dynamic = Scene.FindByName('Dynamic').RigidBody\n"
							   "local kinematic = Scene.FindByName('Kinematic').RigidBody\n"
							   "local fixed = Scene.FindByName('Fixed').RigidBody\n"
							   "local character = Scene.FindByName('Character').CharacterController\n"
							   "local saved = Scene.FindByName('Keeper'):GetScript(); local k = {} / 4; local water = Scene.FindByName('Pool').Water; local anchor = Scene.FindByName('Island').SubScene; local radio = Scene.FindByName('Radio').AudioSource; local rig = Scene.FindByName('Rig'); local herd = Scene.FindByName('Herd').NavAgent; local post = Scene.FindByName('Post').NavObstacle; local gate = Scene.FindByName('Gate').NavPassage; local porter = Scene.FindByName('Porter').NavAccess; local terrain = Scene.FindByName('Islet').Terrain; local wheel = Scene.FindByName('Rim').VehicleWheel; local page = Scene.FindByName('Page').UiRawImage; local tracks = Scene.FindByName('Tracks').DecalSet; local wake = Scene.FindByName('Wake').Trail\n"
							   "{}\nreturn true",
				magnitude, item.Statement);
		}

		static void CheckFuzzBody(const PhysicsSystem& physics, UUID id)
		{
			const auto body = physics.GetBodyInfo(id);
			REQUIRE(body);
			CHECK(IsPlaceablePhysicsPose(body->Pose));
			for (int axis = 0; axis < 3; ++axis)
			{
				CHECK(std::isfinite(body->LinearVelocity[axis]));
				CHECK(std::isfinite(body->AngularVelocity[axis]));
				CHECK(std::isfinite(body->Bounds.Min[axis]));
				CHECK(std::isfinite(body->Bounds.Max[axis]));
			}
		}

		// Seeded argument generation for the surfaces through which script values reach transforms, colliders, bodies and
		// prefab instantiation: every value class (NaN, infinities, zero, negative, huge, subnormal, wrong type, stale).
		static std::string FuzzNumber(Random& random)
		{
			static constexpr std::array<std::string_view, 15> Classes = { "0/0", "math.huge", "-math.huge", "0", "-0", "-1", "1e30", "-1e30", "3e38", "-3e38", "1e-40", "1e-45", "'1'", "true", "nil" };
			if (random.RangeInt(0, 2) == 0)
				return std::format("{:.9g}", random.RangeDouble(-1000.0, 1000.0));
			return std::string(Classes[static_cast<size_t>(random.RangeInt(0, static_cast<int64_t>(Classes.size()) - 1))]);
		}

		static std::string FuzzVector(Random& random)
		{
			static constexpr std::array<std::string_view, 5> WrongTypes = { "'v'", "{}", "Color.New(1,1,1)", "Quat.Identity()", "nil" };
			if (random.RangeInt(0, 6) == 0)
				return std::string(WrongTypes[static_cast<size_t>(random.RangeInt(0, static_cast<int64_t>(WrongTypes.size()) - 1))]);
			return std::format("vector.create({}, {}, {})", FuzzNumber(random), FuzzNumber(random), FuzzNumber(random));
		}

		static std::string FuzzQuat(Random& random)
		{
			if (random.RangeInt(0, 3) == 0)
				return "Quat.Identity()";
			return std::format("Quat.New({}, {}, {}, {})", FuzzNumber(random), FuzzNumber(random), FuzzNumber(random), FuzzNumber(random));
		}

		static std::string FuzzParent(Random& random)
		{
			static constexpr std::array<std::string_view, 8> Parents = { "nil", "holder", "tiny", "far", "child", "dynamic", "stale", "{}" };
			return std::string(Parents[static_cast<size_t>(random.RangeInt(0, static_cast<int64_t>(Parents.size()) - 1))]);
		}

		static std::string FuzzBool(Random& random)
		{
			static constexpr std::array<std::string_view, 4> Values = { "true", "false", "nil", "1" };
			return std::string(Values[static_cast<size_t>(random.RangeInt(0, static_cast<int64_t>(Values.size()) - 1))]);
		}

		static std::string GeneratedFuzzStatement(Random& random)
		{
			switch (random.RangeInt(0, 21))
			{
				case 0:  return "dynamic.Transform.Translation = " + FuzzVector(random);
				case 1:  return "dynamic.Transform.Scale = " + FuzzVector(random);
				case 2:  return "dynamic.Transform.Rotation = " + FuzzQuat(random);
				case 3:  return "dynamic.Transform.EulerAngles = " + FuzzVector(random);
				case 4:  return "child.Transform.WorldPosition = " + FuzzVector(random);
				case 5:  return "holder.Transform.Scale = " + FuzzVector(random);
				case 6:  return "holder.Transform.Translation = " + FuzzVector(random);
				case 7:  return std::format("dynamic.Transform:Teleport({}, {})", FuzzVector(random), FuzzQuat(random));
				case 8:  return std::format("dynamic.Transform:LookAt({})", FuzzVector(random));
				case 9:  return std::format("dynamic.Transform:Translate({})", FuzzVector(random));
				case 10: return std::format("dynamic.Transform:Rotate({})", FuzzVector(random));
				case 11: return "dynamic.BoxCollider.HalfExtents = " + FuzzVector(random);
				case 12: return "ball.SphereCollider.Radius = " + FuzzNumber(random);
				case 13: return "dynamic.RigidBody.Mass = " + FuzzNumber(random);
				case 14: return std::format("Scene.CreateEntity('Gen'):AddComponent('BoxCollider', {{HalfExtents = {}}})", FuzzVector(random));
				case 15: return std::format("local e = Scene.CreateEntity('Gen'); e:AddComponent('BoxCollider'); e:AddComponent('RigidBody', {{Mass = {}}})", FuzzNumber(random));
				case 16: return std::format("Scene.Instantiate(prefab, {}, {}, {})", FuzzVector(random), FuzzQuat(random), FuzzParent(random));
				case 17: return std::format("Scene.Instantiate(prefab, {}, nil, {})", FuzzVector(random), FuzzParent(random));
				case 18: return std::format("child:SetParent({}, {})", FuzzParent(random), FuzzBool(random));
				case 19: return std::format("dynamic:SetParent({}, {})", FuzzParent(random), FuzzBool(random));
				case 20: return "tiny.Transform.Scale = " + FuzzVector(random);
				default: return std::format("ball.Transform.WorldPosition = {}", FuzzVector(random));
			}
		}

		// The statement is on line 6. Line 7 always raises, so every generated call publishes exactly one error: line 6 when
		// the bindings rejected the statement, line 7 (fuzz-accepted) when the statement ran and its effects remain.
		static std::string GeneratedFuzzSource(std::string_view statement)
		{
			return std::format("local dynamic, holder, child = Scene.FindByName('Dynamic'), Scene.FindByName('Holder'), Scene.FindByName('Child')\n"
							   "local tiny, far, ball = Scene.FindByName('Tiny'), Scene.FindByName('Far'), Scene.FindByName('Ball')\n"
							   "local prefab = Assets.Load('Assets/Prefabs/FuzzBody.prefab')\n"
							   "local saved = Scene.FindByName('Keeper'):GetScript()\n"
							   "local stale = saved.Stale\n"
							   "{}\nerror('fuzz-accepted')",
				statement);
		}

		static constexpr std::string_view GeneratedFuzzReset = R"(
for _, name in {'Gen', 'FuzzBody'} do
	for _, e in Scene.FindAllByName(name) do e:Destroy() end
end
local dynamic, holder, child = Scene.FindByName('Dynamic'), Scene.FindByName('Holder'), Scene.FindByName('Child')
local tiny, ball = Scene.FindByName('Tiny'), Scene.FindByName('Ball')
dynamic:SetParent(nil, false)
child:SetParent(holder, false)
ball:SetParent(nil, false)
holder:SetParent(nil, false)
for _, entity in {dynamic, holder, child, ball, tiny} do
	entity.Transform.Rotation = Quat.Identity()
	entity.Transform.Scale = vector.one
end
dynamic.Transform.Translation = vector.create(10, 0, 0)
holder.Transform.Translation = vector.create(80, 0, 0)
child.Transform.Translation = vector.zero
ball.Transform.Translation = vector.create(100, 0, 0)
tiny.Transform.Scale = vector.create(0.00011, 0.00011, 0.00011)
dynamic.BoxCollider.HalfExtents = vector.create(0.5, 0.5, 0.5)
dynamic.RigidBody.Mass = 1
ball.SphereCollider.Radius = 0.5
return true
)";

		// No script value may leave a non-finite or degenerate transform anywhere in the scene, nor a non-finite body.
		static void CheckGeneratedFuzzScene(PlaySession& session)
		{
			auto& physics = session.GetPhysics();
			for (const UUID id : session.GetScene().GetCanonicalOrder())
			{
				const Entity entity = session.GetScene().FindEntityByID(id);
				if (!entity)
					continue;
				const auto& transform = entity.GetComponent<TransformComponent>();
				for (int axis = 0; axis < 3; ++axis)
				{
					CHECK(std::isfinite(transform.Translation[axis]));
					CHECK(std::isfinite(transform.Scale[axis]));
				}
				for (int axis = 0; axis < 4; ++axis)
					CHECK(std::isfinite(transform.Rotation[axis]));
				if (physics.GetBodyInfo(id))
					CheckFuzzBody(physics, id);
			}
		}

	}

	TEST_SUITE("Session")
	{
		// The case sets a limit of 300 s (M63, ADR 0060's phase 11 ledger): its Debug run, the first tenth of the count (Test.py's
		// --fuzz-scale=0.1, ADR 0024 decision 14), is one corpus round, which every family appended to the corpus lengthens.
		// --test-timeout-scale still multiplies it, which the sanitized unit run and the hardening stage's 1,000,000-iteration
		// shards rely on; a manual Debug run of the whole count passes --test-timeout-scale=2.
		TEST_CASE("Bindings: 10,000 seeded play-session calls reject invalid inputs before physics" * doctest::test_suite(Test::FuzzSuite))
		{
			Test::SetTestCaseTimeLimit(300.0);
			Test::AutomationFixture fixture("ScriptBindingFuzz");
			Scene& edit = fixture.GetEditor().GetScene();
			Test::AddBoxBody(edit, "Fixed", glm::vec3(0), glm::vec3(0.5f), BodyType::Static);
			const UUID dynamicId = Test::AddBoxBody(edit, "Dynamic", glm::vec3(10, 0, 0), glm::vec3(0.5f), BodyType::Dynamic).GetUUID();
			const UUID kinematicId = Test::AddBoxBody(edit, "Kinematic", glm::vec3(20, 0, 0), glm::vec3(0.5f), BodyType::Kinematic).GetUUID();
			const UUID staleId = Test::AddBoxBody(edit, "Stale", glm::vec3(40, 0, 0), glm::vec3(0.5f), BodyType::Dynamic).GetUUID();
			const Entity character = edit.CreateEntity("Character");
			character.Patch<TransformComponent>([](auto& transform)
			{
				transform.Translation = glm::vec3(30, 0, 0);
			});
			character.AddComponent<CharacterControllerComponent>();
			const UUID characterId = character.GetUUID();
			// Targets of the generated phase, far from the corpus's bodies at the origin: a body under a plain parent, a parent
			// with the smallest allowed scale, one with a huge translation, and a sphere body.
			const Entity holder = edit.CreateEntity("Holder");
			holder.Patch<TransformComponent>([](auto& transform)
			{
				transform.Translation = glm::vec3(80, 0, 0);
			});
			Test::AddBoxBody(edit, "Child", glm::vec3(0), glm::vec3(0.5f), BodyType::Dynamic, holder);
			edit.CreateEntity("Tiny").Patch<TransformComponent>([](auto& transform)
			{
				transform.Translation = glm::vec3(70, 0, 0);
				transform.Scale = glm::vec3(0.00011f);
			});
			edit.CreateEntity("Far").Patch<TransformComponent>([](auto& transform)
			{
				transform.Translation = glm::vec3(3e38f, 0, 0);
			});
			Test::AddSphereBody(edit, "Ball", glm::vec3(100, 0, 0), 0.5f, BodyType::Dynamic);
			// M47: the water proxy's receiver, a Rectangle at the origin with the default 20 x 20 m footprint, 5 m deep with 10 m
			// of headroom, whose volume holds Fixed and, on its boundary, Dynamic (it floats nothing: no entity has a Buoyancy).
			edit.CreateEntity("Pool").AddComponent<WaterComponent>(WaterComponent{ .Shape = WaterShape::Rectangle });
			// M56: AudioSource:Play's receiver, a source without a clip.
			edit.CreateEntity("Radio").AddComponent<AudioSourceComponent>();
			// M50: the sub-scene proxy's receiver, a disabled Manual anchor, which no SubScenes phase prepares.
			const Entity island = edit.CreateEntity("Island");
			island.AddComponent<SubSceneComponent>();
			island.SetActive(false);
			// M57: the AnimatorIk helpers' receiver, two arms and a grounded leg on an Animator without a Skeleton, which poses nothing.
			const Entity rig = edit.CreateEntity("Rig");
			rig.AddComponent<AnimatorComponent>();
			AnimatorIkComponent ik;
			ik.Limbs = { AnimatorIkLimb{ .Root = "UpperArmL", .Mid = "ForearmL", .Tip = "HandL" },
				AnimatorIkLimb{ .Root = "UpperArmR", .Mid = "ForearmR", .Tip = "HandR" },
				AnimatorIkLimb{ .Root = "ThighL", .Mid = "ShinL", .Tip = "FootL", .Ground = true } };
			ik.Ground.Pelvis = "Pelvis";
			rig.AddComponent<AnimatorIkComponent>(ik);
			// M54: the terrain proxy's receiver, a Terrain without a heightfield (every point reads nil), and a VehicleWheel
			// without a WheeledVehicle above it (no vehicle in force).
			edit.CreateEntity("Islet").AddComponent<TerrainComponent>();
			edit.CreateEntity("Rim").AddComponent<VehicleWheelComponent>();
			// M62: the crowd's proxies' receivers, a Report agent and a cylinder obstacle far from the bodies, and an entity a
			// CharacterController is added to and removed from.
			const Entity herd = edit.CreateEntity("Herd");
			herd.Patch<TransformComponent>([](auto& transform)
			{
				transform.Translation = glm::vec3(140, 0, 0);
			});
			herd.AddComponent<NavAgentComponent>(NavAgentComponent{ .Move = NavAgentMove::Report });
			const Entity post = edit.CreateEntity("Post");
			post.Patch<TransformComponent>([](auto& transform)
			{
				transform.Translation = glm::vec3(150, 0, 0);
			});
			post.AddComponent<NavObstacleComponent>();
			edit.CreateEntity("Fresh").Patch<TransformComponent>([](auto& transform)
			{
				transform.Translation = glm::vec3(160, 0, 0);
			});
			// M73: the passage's and the access's proxies' receivers.
			edit.CreateEntity("Gate").AddComponent<NavPassageComponent>(NavPassageComponent{ .Key = "Inn" });
			edit.CreateEntity("Porter").AddComponent<NavAccessComponent>(NavAccessComponent{ .Keys = { "Inn" } });
			// M60: the UiRawImage presentation methods' receiver, a raw image on a Screen canvas.
			const Entity journal = edit.CreateEntity("Journal");
			journal.AddComponent<UiCanvasComponent>();
			const Entity page = edit.CreateEntity("Page", journal);
			page.AddComponent<UiRectComponent>();
			page.AddComponent<UiRawImageComponent>();
			// M59: a DecalSet's ring and a Trail's points, written by the corpus's decal and trail families.
			edit.CreateEntity("Tracks").AddComponent<DecalSetComponent>();
			edit.CreateEntity("Wake").AddComponent<TrailComponent>();
			Test::AddBoxBody(edit, "FuzzBody", glm::vec3(120, 0, 0), glm::vec3(0.5f), BodyType::Dynamic);
			REQUIRE(fixture.Call("prefab.create", Json{ { "entity", "/FuzzBody" }, { "path", "Assets/Prefabs/FuzzBody.prefab" }, { "replaceWithInstance", false } }));
			REQUIRE(fixture.Call("entity.destroy", Json{ { "entities", Json::array({ "/FuzzBody" }) } }));
			const auto written = fixture.Call("script.write", Json{ { "path", "Assets/Scripts/FuzzKeeper.luau" }, { "source", R"(
local T = {}
function T.OnCreate(self: any)
	self.Stale = Scene.FindByName("Stale")
	self.StaleBody = self.Stale.RigidBody
	self.StaleTransform = self.Stale.Transform
	self.Stale:Destroy()
end
return Script.Define("FuzzKeeper", T)
)" } });
			REQUIRE_MESSAGE(written, (written ? "" : written.error().ToString()));
			REQUIRE(fixture.Call("entity.create", Json{ { "name", "Keeper" }, { "components", { { "Script", Json{ { "Scripts", Json::array({ Json{ { "Script", "Assets/Scripts/FuzzKeeper.luau" } } }) } } } } } }));
			REQUIRE(fixture.Call("play.start", Json{ { "mode", "play" }, { "paused", true }, { "seed", 0x13f022 } }));
			auto* session = fixture.GetEditor().GetPlay().GetSession();
			REQUIRE(session != nullptr);
			// Fixed, Dynamic, Kinematic, Character, Child and Ball; Stale is destroyed by its keeper's OnCreate.
			constexpr uint32_t ExpectedBodies = 6;
			session->SetExtractionEnabled(false);
			REQUIRE(session->GetPhysics().SetGravity(glm::vec3(0)));
			session->Tick();
			CHECK_FALSE(session->GetScene().FindEntityByID(staleId));
			CHECK_FALSE(session->GetPhysics().GetBodyInfo(staleId));
			CHECK(session->GetPhysics().GetStats().BodyCount == ExpectedBodies);
			REQUIRE(session->GetScriptErrors().GetErrors().empty());
			const auto path = VfsPath::Parse("project://Assets/Tests/BindingFuzz.luau");
			REQUIRE(path);
			auto corpus = Test::BindingFuzzCorpus();
			for (const std::string_view method : { "AddForce", "AddImpulse", "AddTorque", "AddAngularImpulse", "SetLinearVelocity", "SetAngularVelocity" })
				corpus.push_back({ std::format("seeded finite {}", method), std::format("dynamic:{}(vector.create(k,-k,k/2))", method), {}, true });
			// The index mapping of decision 13 (Support/Fuzz.h): iteration i is a corpus call when i % 10 < 7 and a generated
			// call otherwise. The corpus calls, numbered in index order, form rounds of 2 x the corpus size, each a seeded
			// permutation of every case over both transports, so every boundary is visited in each complete round.
			constexpr uint64_t CaseSeed = 0x139af022;
			constexpr uint64_t RoundSeed = CaseSeed ^ 0x526F756E64ull; // the permutation of corpus round r: Random(GetFuzzIterationSeed(RoundSeed, r))
			const uint64_t roundSize = corpus.size() * 2;
			const auto corpusCallsBelow = [](uint64_t index)
			{
				return index / 10 * 7 + std::min<uint64_t>(index % 10, 7);
			};
			const auto generatedCallsBelow = [](uint64_t index)
			{
				return index / 10 * 3 + (index % 10 > 7 ? index % 10 - 7 : 0);
			};
			// The smallest count whose corpus calls complete the first round.
			const uint64_t minimum = (roundSize - 1) / 7 * 10 + (roundSize - 1) % 7 + 1;
			std::vector<size_t> order(roundSize);
			uint64_t orderRound = UINT64_MAX;
			const auto permutationOf = [&order, &orderRound](uint64_t round) -> const std::vector<size_t>&
			{
				if (round != orderRound)
				{
					for (size_t slot = 0; slot < order.size(); ++slot)
						order[slot] = slot;
					Random shuffle(Test::GetFuzzIterationSeed(RoundSeed, round));
					for (size_t remaining = order.size(); remaining > 1; --remaining)
						std::swap(order[remaining - 1], order[static_cast<size_t>(shuffle.RangeInt(0, static_cast<int64_t>(remaining - 1)))]);
					orderRound = round;
				}
				return order;
			};

			// Every call starts from the same physics state: the corpus's bodies at rest where they began, no gravity and the
			// normal time scale. The scene's structure is restored after every generated call (reset below), and corpus calls
			// change none of it, so an iteration's outcome depends on its index alone. The mass a valid "Mass" case sets is
			// observed by no check.
			const auto resetPhysics = [session, dynamicId, kinematicId, characterId]()
			{
				auto& physics = session->GetPhysics();
				const glm::quat identity(1, 0, 0, 0);
				REQUIRE(session->SetTimeScale(1.0));
				REQUIRE(physics.SetGravity(glm::vec3(0)));
				REQUIRE(physics.Teleport(dynamicId, glm::vec3(10, 0, 0), identity));
				REQUIRE(physics.SetLinearVelocity(dynamicId, glm::vec3(0)));
				REQUIRE(physics.SetAngularVelocity(dynamicId, glm::vec3(0)));
				REQUIRE(physics.Teleport(kinematicId, glm::vec3(20, 0, 0), identity));
				REQUIRE(physics.Teleport(characterId, glm::vec3(30, 0, 0), identity));
				REQUIRE(physics.MoveCharacter(characterId, glm::vec3(0)));
			};
			const auto reset = [session, &path]()
			{
				const auto restored = session->GetScripts()->Evaluate(Test::GeneratedFuzzReset, *path);
				REQUIRE_MESSAGE(restored, (restored ? "" : restored.error().ToString()));
				session->Tick();
				auto& physics = session->GetPhysics();
				for (const std::string_view name : { "/Dynamic", "/Holder/Child", "/Ball" })
				{
					const UUID id = Test::GetEntityId(session->GetScene(), name);
					REQUIRE(id.IsValid());
					if (physics.GetBodyInfo(id))
					{
						REQUIRE(physics.SetLinearVelocity(id, glm::vec3(0)));
						REQUIRE(physics.SetAngularVelocity(id, glm::vec3(0)));
					}
				}
			};
			// A generated call either fails at line 6 (the bindings rejected it) or reaches line 7, which always raises. The
			// guard in Scene.Instantiate's host path rejects an unrepresentable position before anything is created. Callers
			// declare the logged error (and any physics diagnostic an accepted extreme value causes) with ExpectLog. The
			// failure is the evaluation's caller's (ADR 0038, friction F01): returned as its scriptError (ScriptErrorToJson's
			// form), never retained in the session's script errors.
			const auto runGenerated = [&fixture, session, &path](const std::string& source, bool automation) -> Json
			{
				const uint64_t cursor = session->GetScriptErrors().GetCursor();
				Json failure;
				if (automation)
				{
					const Json response = fixture.Request("script.eval", Json{ { "context", "play" }, { "code", source } });
					REQUIRE_MESSAGE(response.contains("error"), response.dump());
					failure = response["error"]["data"]["scriptError"];
				}
				else
				{
					std::optional<ScriptError> raised;
					CHECK_FALSE(session->GetScripts()->Evaluate(source, *path, std::nullopt, {}, &raised));
					REQUIRE(raised.has_value());
					failure = ScriptErrorToJson(*raised);
				}
				CHECK(session->GetScriptErrors().GetCursor() == cursor);
				CHECK(failure["kind"] == Json("runtime"));
				const uint32_t line = JsonReader(failure["line"]).ReadUInt32().value_or(0);
				CHECK((line == 6 || line == 7));
				CHECK((line == 7) == (JsonReader(failure["message"]).ReadString().value_or(std::string()).find("fuzz-accepted") != std::string::npos));
				return failure;
			};

			// Once per process, before any call: the scene's canonical state and the three fixed generated statements.
			reset();
			for (const auto& [statement, expected] : { std::pair<std::string_view, std::string_view>{ "Scene.Instantiate(prefab, vector.create(1e36, 0, 0), nil, tiny)", "cannot be represented relative to parent" },
					 std::pair<std::string_view, std::string_view>{ "Scene.Instantiate(prefab, vector.create(-3e38, 0, 0), Quat.Identity(), far)", "cannot be represented relative to parent" },
					 std::pair<std::string_view, std::string_view>{ "child.Transform.WorldPosition = vector.create(1e36, 0, 0); tiny.Transform.Scale = vector.one", "" } })
			{
				CAPTURE(statement);
				Test::ExpectLog published(LogLevel::Error, "");
				const size_t before = session->GetScene().GetEntityCount();
				Json failure = runGenerated(Test::GeneratedFuzzSource(statement), false);
				CHECK(failure["line"] == Json(expected.empty() ? 7u : 6u));
				CHECK(JsonReader(failure["message"]).ReadString().value_or(std::string()).find(expected) != std::string::npos);
				CHECK(session->GetScene().GetEntityCount() == before);
				reset();
			}

			std::vector<uint32_t> visits(roundSize);
			uint64_t accepted = 0;
			uint64_t rejected = 0;
			uint64_t generatedAccepted = 0;
			uint64_t generatedRejected = 0;
			const auto corpusCall = [&](Random& random, uint64_t index) -> bool
			{
				const uint64_t number = corpusCallsBelow(index);
				const size_t selected = permutationOf(number / roundSize)[static_cast<size_t>(number % roundSize)];
				++visits[selected];
				const auto& item = corpus[selected / 2];
				const bool automation = selected % 2 != 0;
				const std::string source = Test::BindingFuzzSource(item, random.RangeInt(1, 28));
				CAPTURE(item.Name);
				CAPTURE(automation);
				CAPTURE(source);
				auto& physics = session->GetPhysics();
				// The session keeps every physics diagnostic it raised (a generated call's extreme values may raise some): a
				// corpus call raises none of its own.
				const size_t diagnostics = physics.GetDiagnostics().size();
				const uint64_t before = session->ComputeStateHash();
				const double timeScale = session->GetTimeScale();
				const uint64_t errorCursor = session->GetScriptErrors().GetCursor();
				// Runs the call; for a rejected one, its error (ScriptErrorToJson's form), its caller's (ADR 0038, friction F01).
				const auto execute = [&fixture, session, automation, &source, &path, &item]() -> Json
				{
					if (automation)
					{
						const Json response = fixture.Request("script.eval", Json{ { "context", "play" }, { "code", source } });
						if (item.Valid)
						{
							REQUIRE_MESSAGE(response.contains("result"), response.dump());
							CHECK(response["result"]["value"] == Json(true));
							return Json();
						}
						REQUIRE_MESSAGE(response.contains("error"), response.dump());
						CHECK(response["error"]["data"]["errorCode"] == Json("Script"));
						return response["error"]["data"]["scriptError"];
					}
					std::optional<ScriptError> failure;
					const auto result = session->GetScripts()->Evaluate(source, *path, std::nullopt, {}, &failure);
					if (item.Valid)
					{
						REQUIRE_MESSAGE(result, (result ? "" : result.error().ToString()));
						CHECK(result->Value.Get() == Json(true));
						return Json();
					}
					REQUIRE_FALSE(result);
					CHECK(result.error().GetCode() == ErrorCode::Script);
					CHECK(result.error().GetLocation().File == "Assets/Tests/BindingFuzz.luau");
					CHECK(result.error().GetLocation().Line == 6);
					REQUIRE(failure.has_value());
					return ScriptErrorToJson(*failure);
				};
				if (item.Valid)
				{
					execute();
					++accepted;
					CHECK(session->GetScriptErrors().GetCursor() == errorCursor);
				}
				else
				{
					Test::ExpectLog expected(LogLevel::Error, item.ErrorMember);
					Json failure = execute();
					CHECK(expected.GetMatchCount() == 1);
					++rejected;
					CHECK(session->GetScriptErrors().GetCursor() == errorCursor);
					CHECK(failure["kind"] == Json("runtime"));
					CHECK(failure["line"] == Json(6));
					CHECK(failure["script"] == Json(automation ? "eval" : "Assets/Tests/BindingFuzz.luau"));
					CHECK(JsonReader(failure["message"]).ReadString().value_or(std::string()).find(item.ErrorMember) != std::string::npos);
					CHECK_FALSE(failure["traceback"].empty());
					CHECK(session->ComputeStateHash() == before);
					CHECK(session->GetTimeScale() == timeScale);
				}
				const uint64_t tick = session->GetTick();
				session->Tick();
				REQUIRE(session->GetScripts() != nullptr);
				CHECK_FALSE(session->GetScripts()->IsStopped());
				CHECK_FALSE(session->GetQuitRequest());
				CHECK(session->GetTick() == tick + 1);
				CHECK(physics.GetDiagnostics().size() == diagnostics);
				CHECK(physics.GetStats().BodyCount == ExpectedBodies);
				Test::CheckFuzzBody(physics, dynamicId);
				Test::CheckFuzzBody(physics, kinematicId);
				Test::CheckFuzzBody(physics, characterId);
				if (item.Valid && item.Name.starts_with("seeded finite"))
				{
					const auto body = physics.GetBodyInfo(dynamicId);
					REQUIRE(body);
					const bool angular = item.Name.find("Torque") != std::string::npos || item.Name.find("Angular") != std::string::npos;
					const glm::vec3 velocity = angular ? body->AngularVelocity : body->LinearVelocity;
					CHECK(glm::dot(velocity, velocity) > 0.0f);
				}
				if (!item.Valid)
				{
					// Queued forces are not part of an immediate hash: advancing Jolt catches partial writes before rejection.
					const auto body = physics.GetBodyInfo(dynamicId);
					REQUIRE(body);
					CHECK(body->Pose.Position == glm::vec3(10, 0, 0));
					CHECK(body->LinearVelocity == glm::vec3(0));
					CHECK(body->AngularVelocity == glm::vec3(0));
					CHECK(physics.GetGravity() == glm::vec3(0));
				}
				return item.Valid;
			};
			const auto generatedCall = [&](Random& random, uint64_t index) -> bool
			{
				const std::string statement = Test::GeneratedFuzzStatement(random);
				const bool automation = generatedCallsBelow(index) % 2 != 0;
				CAPTURE(statement);
				CAPTURE(automation);
				Test::ExpectLog published(LogLevel::Error, "");
				Json failure = runGenerated(Test::GeneratedFuzzSource(statement), automation);
				const uint32_t line = JsonReader(failure["line"]).ReadUInt32().value_or(0);
				++(line == 7 ? generatedAccepted : generatedRejected);
				const uint64_t tick = session->GetTick();
				session->Tick();
				REQUIRE(session->GetScripts() != nullptr);
				CHECK_FALSE(session->GetScripts()->IsStopped());
				CHECK_FALSE(session->GetQuitRequest());
				CHECK(session->GetTick() == tick + 1);
				Test::CheckGeneratedFuzzScene(*session);
				reset();
				Test::CheckGeneratedFuzzScene(*session);
				return line == 7;
			};
			const Test::FuzzRun run = Test::RunFuzzCase(CaseSeed, 10000, [&](Random& random, uint64_t index)
			{
				resetPhysics();
				return index % 10 < 7 ? corpusCall(random, index) : generatedCall(random, index);
			}, minimum);

			// The thresholds are ratios of the calls this process ran, checked when they hold a complete corpus round.
			const uint64_t firstCorpus = corpusCallsBelow(run.Range.Begin);
			const uint64_t corpusCalls = corpusCallsBelow(run.Range.End) - firstCorpus;
			const uint64_t generatedCalls = generatedCallsBelow(run.Range.End) - generatedCallsBelow(run.Range.Begin);
			CHECK(accepted + rejected == corpusCalls);
			CHECK(generatedAccepted + generatedRejected == generatedCalls);
			const uint64_t firstCompleteRound = (firstCorpus + roundSize - 1) / roundSize * roundSize;
			if (Test::IsFuzzSample(run.Range) && firstCompleteRound + roundSize <= firstCorpus + corpusCalls)
			{
				CHECK(accepted * 10 > corpusCalls);
				CHECK(rejected * 2 > corpusCalls);
				for (const uint32_t count : visits)
					CHECK(count > 0);
				CHECK(generatedAccepted * 10 > generatedCalls);
				CHECK(generatedRejected * 2 > generatedCalls);
			}
			const auto healthy = fixture.Call("script.eval", Json{ { "context", "play" }, { "code", "local e = Scene.CreateEntity('StillUsable'); return e:IsValid()" } });
			REQUIRE_MESSAGE(healthy, (healthy ? "" : healthy.error().ToString()));
			CHECK((*healthy)["value"] == Json(true));
			CHECK(Test::GetEntityId(session->GetScene(), "/StillUsable").IsValid());
		}
	}

}
