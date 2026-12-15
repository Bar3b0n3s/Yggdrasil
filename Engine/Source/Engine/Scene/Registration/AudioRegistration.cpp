#include "EnginePCH.h"
#include "Engine/Scene/Components/BuiltinComponents.h"

#include "Engine/Audio/AudioTypes.h"
#include "Engine/Core/Random.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Scene/AudioSystem.h"
#include "Engine/Scene/ComponentRegistration.h"

#include <utility>

// The Audio category (Docs/Decisions/0006-m3-decisions.md, decision 9; Architecture §10.2). Distances are metres and at
// least MinAudioDistance, so distance attenuation never divides zero by zero; pitch is at least MinAudioPitch (both in
// Audio/AudioTypes.h, which the AudioEngine checks voices against too).

namespace Engine {

	namespace Utils {

		// The attenuation range runs from MinDistance out to MaxDistance (equal is allowed: no attenuation).
		static void ValidateAudioSource(const AudioSourceComponent& source, ValidationContext& context)
		{
			if (source.MinDistance > source.MaxDistance)
				context.Error("MinDistance", "must not exceed MaxDistance");
		}

		static void MakeAudioSourceValid(AudioSourceComponent& source, Random& /*random*/)
		{
			if (source.MinDistance > source.MaxDistance)
				std::swap(source.MinDistance, source.MaxDistance);
		}

		// M56 (Docs/Decisions/0076-m56-audio-effects-and-ambience.md decision 3K): a cutoff is 0 (off) or at least
		// MinAudioFilterHz; the registry's ranges give the rest.
		static bool IsCutoffBelowFloor(float cutoff)
		{
			return cutoff > 0.0f && cutoff < MinAudioFilterHz;
		}

		static void ValidateAudioSourceEffects(const AudioSourceEffectsComponent& effects, ValidationContext& context)
		{
			if (IsCutoffBelowFloor(effects.LowPass))
				context.Error("LowPass", std::format("must be 0 (off) or at least {} Hz", MinAudioFilterHz));
			if (IsCutoffBelowFloor(effects.HighPass))
				context.Error("HighPass", std::format("must be 0 (off) or at least {} Hz", MinAudioFilterHz));
		}

		static void MakeAudioSourceEffectsValid(AudioSourceEffectsComponent& effects, Random& /*random*/)
		{
			if (IsCutoffBelowFloor(effects.LowPass))
				effects.LowPass = 0.0f;
			if (IsCutoffBelowFloor(effects.HighPass))
				effects.HighPass = 0.0f;
		}

		// M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3E): a Custom occluder's cutoff is 0 (none)
		// or at least MinAudioFilterHz, as an AudioSourceEffects' (the registry's range gives the rest).
		static void ValidateAudioOccluder(const AudioOccluderComponent& occluder, ValidationContext& context)
		{
			if (IsCutoffBelowFloor(occluder.LowPass))
				context.Error("LowPass", std::format("must be 0 (none) or at least {} Hz", MinAudioFilterHz));
		}

		static void MakeAudioOccluderValid(AudioOccluderComponent& occluder, Random& /*random*/)
		{
			if (IsCutoffBelowFloor(occluder.LowPass))
				occluder.LowPass = 0.0f;
		}

	}

	void RegisterAudioComponents(TypeRegistry& registry)
	{
		registry.Enum<Attenuation>("Attenuation", "How a spatial sound's volume falls off with distance.")
			.Entry(Attenuation::None, "None", "No distance attenuation.")
			.Entry(Attenuation::Inverse, "Inverse", "Inverse-distance falloff, like sound in open air (the default).")
			.Entry(Attenuation::Linear, "Linear", "Linear falloff from MinDistance to silence at MaxDistance.")
			.Entry(Attenuation::Exponential, "Exponential", "Exponential falloff, steeper than inverse-distance.");

		registry.Enum<AudioGroup>("AudioGroup", "The mixer group a sound plays in.")
			.Entry(AudioGroup::Music, "Music", "Background music.")
			.Entry(AudioGroup::Sfx, "Sfx", "Sound effects (the default).")
			.Entry(AudioGroup::Ui, "Ui", "User-interface sounds.")
			.Entry(AudioGroup::Ambience, "Ambience", "Environmental loops (surf, wind, rain, birds), with their own volume; held by the world pause.");

		RegisterComponent<AudioSourceComponent>(registry, "AudioSource", "Plays an audio clip, optionally positioned at the entity.")
			.Category("Audio")
			.Version(1)
			.Field("Clip", &AudioSourceComponent::Clip, "The audio clip to play; null plays nothing.")
			.Field("Volume", &AudioSourceComponent::Volume, "The linear volume multiplier (1 is the clip's own level).", { .Min = 0.0 })
			.Field("Pitch", &AudioSourceComponent::Pitch, "The playback speed and pitch multiplier (1 is unchanged).",
				{ .Min = MinAudioPitch })
			.Field("Loop", &AudioSourceComponent::Loop, "Whether the clip restarts when it ends.")
			.Field("PlayOnStart", &AudioSourceComponent::PlayOnStart, "Whether the clip starts playing when the play session starts.")
			.Field("Spatial", &AudioSourceComponent::Spatial, "Whether the sound is positioned at the entity and attenuated with distance.")
			.Field("MinDistance", &AudioSourceComponent::MinDistance, "The distance within which the sound plays at full volume, in metres.",
				{ .Min = MinAudioDistance, .Unit = "m" })
			.Field("MaxDistance", &AudioSourceComponent::MaxDistance, "The distance beyond which the sound stops getting quieter, in metres.",
				{ .Min = MinAudioDistance, .Unit = "m" })
			.Field("Attenuation", &AudioSourceComponent::Attenuation, "The distance attenuation model of a spatial sound.")
			.Field("Rolloff", &AudioSourceComponent::Rolloff, "How quickly the attenuation model falls off (1 is the model's own rate).",
				{ .Min = 0.0 })
			.Field("DopplerFactor", &AudioSourceComponent::DopplerFactor, "The strength of the Doppler pitch shift (0 disables it).",
				{ .Min = 0.0 })
			.Field("Group", &AudioSourceComponent::Group, "The mixer group the sound plays in.")
			.Validate(&Utils::ValidateAudioSource)
			.Generate(&Utils::MakeAudioSourceValid);

		RegisterComponent<AudioListenerComponent>(registry, "AudioListener", "Hears the scene from the entity's position and orientation.")
			.Category("Audio")
			.Version(1)
			.Field("Primary", &AudioListenerComponent::Primary,
				"Whether this listener is used; with several primaries the first in canonical order wins, without any the primary camera listens.");

		// M56 (Docs/Decisions/0076-m56-audio-effects-and-ambience.md decision 3F).
		registry.Enum<AudioZoneShape>("AudioZoneShape", "The volume of an AudioReverbZone.")
			.Entry(AudioZoneShape::Box, "Box", "A box of HalfExtents along the entity's axes (the default).")
			.Entry(AudioZoneShape::Sphere, "Sphere", "A sphere of Radius.");

		registry.Enum<AudioReverbPreset>("AudioReverbPreset", "The reverb an AudioReverbZone stands for.")
			.Entry(AudioReverbPreset::Custom, "Custom", "The zone's own RoomSize, Damping, Width and Wet.")
			.Entry(AudioReverbPreset::OpenAir, "OpenAir", "Open ground: a short, faint, damped echo.")
			.Entry(AudioReverbPreset::Cave, "Cave", "A cave: a long, bright, strong echo (the default).")
			.Entry(AudioReverbPreset::Hall, "Hall", "A hall: a long, warm echo.")
			.Entry(AudioReverbPreset::Room, "Room", "A room: a short echo.")
			.Entry(AudioReverbPreset::Underwater, "Underwater", "Under water: a dull, narrow echo.");

		RegisterComponent<AudioSourceEffectsComponent>(registry, "AudioSourceEffects",
			"Filters an AudioSource's voice, scales its reverb send and chooses where in its clip it starts.")
			.Category("Audio")
			.Version(1)
			.Requires<AudioSourceComponent>()
			.Field("LowPass", &AudioSourceEffectsComponent::LowPass,
				"The low-pass filter's cutoff in Hz, which muffles the sound above it (a distant engine, behind a wall); 0 is off.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxAudioFilterHz), .Unit = "Hz" })
			.Field("HighPass", &AudioSourceEffectsComponent::HighPass, "The high-pass filter's cutoff in Hz, which thins the sound below it (a radio); 0 is off.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxAudioFilterHz), .Unit = "Hz" })
			.Field("ReverbSend", &AudioSourceEffectsComponent::ReverbSend,
				"How much of the sound reaches the listener's reverb, a multiplier of its group's send (0 keeps it dry).",
				{ .Min = 0.0, .Max = static_cast<double>(MaxAudioReverbSend) })
			.Field("StartOffset", &AudioSourceEffectsComponent::StartOffset, "Where in its clip the sound starts, in seconds (modulo the clip for a loop).",
				{ .Min = 0.0, .Max = static_cast<double>(MaxAudioStartOffsetSeconds), .Unit = "s" })
			.Field("RandomStartOffset", &AudioSourceEffectsComponent::RandomStartOffset,
				"Whether the sound starts at a frame of its clip picked from the entity's id and the clip instead of StartOffset, so copies "
				"of one loop never play in phase; the same frame in every session.")
			.Validate(&Utils::ValidateAudioSourceEffects)
			.Generate(&Utils::MakeAudioSourceEffectsValid);

		RegisterComponent<AudioReverbZoneComponent>(registry, "AudioReverbZone", "A space whose reverb the listener hears inside it, blended at its edges.")
			.Category("Audio")
			.Version(1)
			.Requires<TransformComponent>()
			.Field("Shape", &AudioReverbZoneComponent::Shape, "The zone's volume.")
			.Field("HalfExtents", &AudioReverbZoneComponent::HalfExtents, "A box's half sizes along the entity's axes, in metres.",
				{ .Min = 0.01, .Unit = "m" })
			.Field("Radius", &AudioReverbZoneComponent::Radius, "A sphere's radius in metres.", { .Min = 0.01, .Unit = "m" })
			.Field("BlendDistance", &AudioReverbZoneComponent::BlendDistance,
				"How far inside its surface the zone's reverb fades in, in metres: fully heard deeper in, not at all outside.",
				{ .Min = 0.0, .Unit = "m" })
			.Field("Preset", &AudioReverbZoneComponent::Preset, "The reverb the zone stands for; Custom uses RoomSize, Damping, Width and Wet.")
			.Field("RoomSize", &AudioReverbZoneComponent::RoomSize, "A Custom zone's room size: how long its echo lasts (0 to 1).",
				{ .Min = 0.0, .Max = 1.0 })
			.Field("Damping", &AudioReverbZoneComponent::Damping, "A Custom zone's damping: how fast its echo loses its highs (0 to 1).",
				{ .Min = 0.0, .Max = 1.0 })
			.Field("Width", &AudioReverbZoneComponent::Width, "A Custom zone's stereo width (0 to 1).", { .Min = 0.0, .Max = 1.0 })
			.Field("Wet", &AudioReverbZoneComponent::Wet, "A Custom zone's echo level (0 to 1).", { .Min = 0.0, .Max = 1.0 })
			.Field("Priority", &AudioReverbZoneComponent::Priority,
				"The order of overlapping zones, the highest first: a zone the listener is fully inside wins over lower ones.",
				{ .Min = -1000.0, .Max = 1000.0 });

		// M72 (Docs/Decisions/0096-m72-sound-through-walls-and-group-pitch.md decision 3E): sound through walls, after
		// AudioReverbZone (ADR 0091's phase 14 ledger). The model that reads them is Scene/AudioPropagation.h's.
		registry.Enum<AudioOccluderMaterial>("AudioOccluderMaterial", "What a crossed collider lets a sound through.")
			.Entry(AudioOccluderMaterial::Custom, "Custom", "The occluder's own Transmission and LowPass.")
			.Entry(AudioOccluderMaterial::Stone, "Stone", "Stone or brick: lets 6 % through, muffled below 350 Hz (the default).")
			.Entry(AudioOccluderMaterial::Wood, "Wood", "A plank door or a wooden wall: lets 35 % through, muffled below 1,200 Hz.")
			.Entry(AudioOccluderMaterial::Glass, "Glass", "A window: lets half through, muffled below 3,000 Hz.")
			.Entry(AudioOccluderMaterial::Cloth, "Cloth", "A curtain or a tent's canvas: lets 70 % through, muffled below 5,000 Hz.")
			.Entry(AudioOccluderMaterial::Metal, "Metal", "An iron door or a grate's plate: lets 15 % through, muffled below 600 Hz.");

		RegisterComponent<AudioOccluderComponent>(registry, "AudioOccluder",
			"The acoustic material of the colliders on its entity, or of a body's colliders when on the body's entity: how much of a "
			"sound passing through them is heard, and how muffled.")
			.Category("Audio")
			.Version(1)
			.Requires<TransformComponent>()
			.Field("Material", &AudioOccluderComponent::Material, "The material's preset; Custom uses Transmission and LowPass.")
			.Field("Transmission", &AudioOccluderComponent::Transmission, "A Custom material's level through one crossing (0 blocks, 1 lets all through).",
				{ .Min = 0.0, .Max = 1.0 })
			.Field("LowPass", &AudioOccluderComponent::LowPass, "A Custom material's muffling: the low-pass cutoff in Hz of a sound through it; 0 none.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxAudioFilterHz), .Unit = "Hz" })
			.Validate(&Utils::ValidateAudioOccluder)
			.Generate(&Utils::MakeAudioOccluderValid);

		RegisterComponent<AudioRoomComponent>(registry, "AudioRoom",
			"A room of sound through walls: a box a sound in another room reaches only through open AudioPortals (or through the walls).")
			.Category("Audio")
			.Version(1)
			.Requires<TransformComponent>()
			.Field("HalfExtents", &AudioRoomComponent::HalfExtents, "The room's half sizes along the entity's axes, in metres.", { .Min = 0.01, .Unit = "m" })
			.Field("Priority", &AudioRoomComponent::Priority,
				"The order of overlapping rooms, the highest first: a cellar under a hall takes the points of both.", { .Min = -1000.0, .Max = 1000.0 })
			.Field("Outdoor", &AudioRoomComponent::Outdoor,
				"Whether the room is open air (a yard, a street): between two outdoor points a sound bends round what stands between them, "
				"never quieter than the project's Diffraction.");

		RegisterComponent<AudioPortalComponent>(registry, "AudioPortal",
			"An opening between two AudioRooms on a doorway's or a window's frame (never its moving leaf): sound in one room is heard "
			"in the other through it, as open as Openness.")
			.Category("Audio")
			.Version(1)
			.Requires<TransformComponent>()
			.Field("HalfExtents", &AudioPortalComponent::HalfExtents,
				"The opening's half width (X), half height (Y) and half depth (Z, through the wall), in metres; its rooms lie beyond its depth "
				"along Z.",
				{ .Min = 0.01, .Unit = "m" })
			.Field("Openness", &AudioPortalComponent::Openness,
				"How open it is, the level it lets through (0 closed, 1 wide open): a door's script writes it as the leaf swings.", { .Min = 0.0, .Max = 1.0 });

		RegisterComponent<AudioOcclusionComponent>(registry, "AudioOcclusion",
			"Whether its AudioSource is heard through walls, over the project's Audio.Occlusion.Enabled.")
			.Category("Audio")
			.Version(1)
			.Requires<AudioSourceComponent>()
			.Field("Occluded", &AudioOcclusionComponent::Occluded,
				"Whether the source is occluded by walls and heard through portals: false plays it unoccluded whatever the project says, "
				"true occludes it where the project leaves occlusion off.");
	}

}
