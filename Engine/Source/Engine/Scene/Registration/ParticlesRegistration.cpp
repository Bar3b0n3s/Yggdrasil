#include "EnginePCH.h"
#include "Engine/Scene/Components/BuiltinComponents.h"

#include "Engine/Asset/SpriteSheetData.h"
#include "Engine/Core/Random.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Reflection/ValidationContext.h"
#include "Engine/Scene/ComponentRegistration.h"

#include <algorithm>
#include <format>
#include <string_view>
#include <utility>
#include <vector>

// The Particles category (M26, C26.1, C-PART; Docs/Decisions/0037-m26-contract.md decision 4; ADR 0028's phase-3 ledger:
// M26's components go in categories of their own after Animation, Particles, Probes and Terrain in that order): the
// ParticleEmitter, whose presentation-only simulation the Particles frame phase advances (Scene/ParticleSystem.h), then
// M33's ParticleLook (Docs/Decisions/0048-m33-particle-look.md decision 1; ADR 0042's phase-5 ledger, the ParticleEmitter
// row), how the emitter's particles look, in a component of its own so the emitter stays version 1, with M61's Lighting and
// Anisotropy appended (Docs/Decisions/0082-m61-weather.md decision 3A); then M59's Trail
// (Docs/Decisions/0080-m59-decals-and-trails.md decision 3A; ADR 0060's phase 11 ledger), a ribbon the same phase records,
// and M61's ParticleWorld, how the particles meet the world (after M59's Trail, ADR 0060's phase 11 ledger).

namespace Engine {

	namespace Utils {

		// A [min, max] range field reads as (x, y): x may not exceed y.
		static void CheckRange(const glm::vec2& range, std::string_view field, ValidationContext& context)
		{
			if (!(range.x <= range.y))
				context.Error(field, std::format("its minimum {} must not exceed its maximum {}", range.x, range.y));
		}

		static void OrderRange(glm::vec2& range)
		{
			if (range.y < range.x)
				std::swap(range.x, range.y);
		}

		// A curve holds at most MaxParticleCurveKeys keys in ascending Time.
		template<typename Key>
		static void CheckCurve(const std::vector<Key>& keys, std::string_view field, ValidationContext& context)
		{
			if (keys.size() > MaxParticleCurveKeys)
				context.Error(field, std::format("must hold at most {} keys, not {}", MaxParticleCurveKeys, keys.size()));
			for (size_t index = 1; index < keys.size(); ++index)
			{
				if (!(keys[index - 1].Time <= keys[index].Time))
					context.Error(field, std::format("key {}'s Time must not precede key {}'s", index, index - 1));
			}
		}

		template<typename Key>
		static void MakeCurveValid(std::vector<Key>& keys)
		{
			if (keys.size() > MaxParticleCurveKeys)
				keys.resize(MaxParticleCurveKeys);
			std::ranges::stable_sort(keys, {}, &Key::Time);
		}

		static void ValidateParticleEmitter(const ParticleEmitterComponent& emitter, ValidationContext& context)
		{
			CheckRange(emitter.Lifetime, "Lifetime", context);
			CheckRange(emitter.Speed, "Speed", context);
			CheckRange(emitter.Size, "Size", context);
			if (emitter.Burst > emitter.MaxParticles)
				context.Error("Burst", std::format("must not exceed MaxParticles ({}), not {}", emitter.MaxParticles, emitter.Burst));
			CheckCurve(emitter.ColorOverLife, "ColorOverLife", context);
			CheckCurve(emitter.SizeOverLife, "SizeOverLife", context);
		}

		static void MakeParticleEmitterValid(ParticleEmitterComponent& emitter, Random& /*random*/)
		{
			OrderRange(emitter.Lifetime);
			OrderRange(emitter.Speed);
			OrderRange(emitter.Size);
			emitter.Burst = std::min(emitter.Burst, emitter.MaxParticles);
			MakeCurveValid(emitter.ColorOverLife);
			MakeCurveValid(emitter.SizeOverLife);
		}

		// M33 (decision 1): the look's angle and spin are ranges like the emitter's.
		static void ValidateParticleLook(const ParticleLookComponent& look, ValidationContext& context)
		{
			CheckRange(look.StartRotation, "StartRotation", context);
			CheckRange(look.Spin, "Spin", context);
		}

		static void MakeParticleLookValid(ParticleLookComponent& look, Random& /*random*/)
		{
			OrderRange(look.StartRotation);
			OrderRange(look.Spin);
		}

		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3A): a trail's keys are curves like an emitter's, and a
		// Surface ribbon needs a plane: SurfaceNormal not zero (its length in double, so no finite vector overflows).
		static void ValidateTrail(const TrailComponent& trail, ValidationContext& context)
		{
			CheckCurve(trail.WidthKeys, "WidthKeys", context);
			CheckCurve(trail.ColorKeys, "ColorKeys", context);
			const glm::dvec3 normal(trail.SurfaceNormal);
			if (!(glm::dot(normal, normal) > 0.0))
				context.Error("SurfaceNormal", "must not be zero: it names the plane a Surface ribbon lies in");
		}

		static void MakeTrailValid(TrailComponent& trail, Random& /*random*/)
		{
			MakeCurveValid(trail.WidthKeys);
			MakeCurveValid(trail.ColorKeys);
			const glm::dvec3 normal(trail.SurfaceNormal);
			if (!(glm::dot(normal, normal) > 0.0))
				trail.SurfaceNormal = glm::vec3(0.0f, 1.0f, 0.0f);
		}

	}

	void RegisterParticlesComponents(TypeRegistry& registry)
	{
		registry.Enum<ParticleEmitterShape>("ParticleEmitterShape", "Where a ParticleEmitter's new particles start and which way they move.")
			.Entry(ParticleEmitterShape::Point, "Point", "At the emitter's origin, moving in a uniformly random direction.")
			.Entry(ParticleEmitterShape::Sphere, "Sphere", "Uniformly inside a sphere of ShapeRadius, moving away from its centre.")
			.Entry(ParticleEmitterShape::Cone, "Cone", "On a disc of ShapeRadius in the local XY plane, moving within ConeAngle of the local -Z axis.")
			.Entry(ParticleEmitterShape::Box, "Box", "Uniformly inside a box of BoxHalfExtents, moving down the local -Z axis.");

		registry.Enum<ParticleSimulationSpace>("ParticleSimulationSpace", "Which space a ParticleEmitter's live particles move in.")
			.Entry(ParticleSimulationSpace::World, "World", "Spawned at the emitter's pose, then independent of it: a moving emitter leaves a trail.")
			.Entry(ParticleSimulationSpace::Local, "Local", "Simulated in the emitter's local space, so they move with the emitter.");

		registry.Enum<ParticleBlend>("ParticleBlend", "How a particle's colour reaches the image.")
			.Entry(ParticleBlend::Alpha, "Alpha", "Straight-alpha blending, the emitter's particles drawn back to front.")
			.Entry(ParticleBlend::Additive, "Additive", "Added to the image (colour times alpha): glows, sparks and fire, in any order.");

		registry.Struct<ParticleColorKey>("ParticleColorKey", "One key of a particle colour curve over the particle's life.")
			.Field("Time", &ParticleColorKey::Time, "The particle's age over its lifetime at this key, from 0 (born) to 1 (dying).", { .Min = 0.0, .Max = 1.0 })
			.ColorField("Color", &ParticleColorKey::Color, "The linear colour with opacity in the fourth component at this key.", { .Min = 0.0, .Max = 1.0 });

		registry.Struct<ParticleSizeKey>("ParticleSizeKey", "One key of a particle size curve over the particle's life.")
			.Field("Time", &ParticleSizeKey::Time, "The particle's age over its lifetime at this key, from 0 (born) to 1 (dying).", { .Min = 0.0, .Max = 1.0 })
			.Field("Size", &ParticleSizeKey::Size, "The factor of the particle's start size at this key.", { .Min = 0.0, .Max = 1000.0 });

		RegisterComponent<ParticleEmitterComponent>(registry, "ParticleEmitter",
			"Emits camera-facing textured particles from the entity: a presentation-only, seeded simulation that never changes the state hash and "
			"has no gameplay collision.")
			.Category("Particles")
			.Version(1)
			.Requires<TransformComponent>()
			.Field("Playing", &ParticleEmitterComponent::Playing, "Whether the emitter emits; live particles finish their lives either way.")
			.Field("Loop", &ParticleEmitterComponent::Loop, "Whether emission repeats every Duration seconds; otherwise it stops after one cycle.")
			.Field("Duration", &ParticleEmitterComponent::Duration, "The length of one emission cycle, in seconds; Burst is emitted at each cycle's start.",
				{ .Min = 0.01, .Max = static_cast<double>(MaxParticleEmitterDuration), .Unit = "s" })
			.Field("Rate", &ParticleEmitterComponent::Rate, "Particles emitted per second while playing.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxParticleRate), .Unit = "1/s" })
			.Field("Burst", &ParticleEmitterComponent::Burst, "Particles emitted at once at the start of each cycle, at most MaxParticles.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxParticlesPerEmitter) })
			.Field("MaxParticles", &ParticleEmitterComponent::MaxParticles,
				"The most particles alive at once; beyond it no new particle is emitted until one dies.",
				{ .Min = 1.0, .Max = static_cast<double>(MaxParticlesPerEmitter) })
			.Field("Seed", &ParticleEmitterComponent::Seed,
				"Seeds the emitter's random stream together with the entity's id, so a replay shows the same particles in every build.")
			.Field("Lifetime", &ParticleEmitterComponent::Lifetime, "The range a new particle's lifetime is drawn from, in seconds: (minimum, maximum).",
				{ .Min = static_cast<double>(MinParticleLifetime), .Max = static_cast<double>(MaxParticleLifetime), .Unit = "s" })
			.Field("Speed", &ParticleEmitterComponent::Speed, "The range a new particle's speed is drawn from, in metres per second: (minimum, maximum).",
				{ .Min = 0.0, .Max = 1000.0, .Unit = "m/s" })
			.Field("Size", &ParticleEmitterComponent::Size, "The range a new particle's size is drawn from, in metres: (minimum, maximum).",
				{ .Min = 0.0001, .Max = 1000.0, .Unit = "m" })
			.Field("Shape", &ParticleEmitterComponent::Shape, "Where new particles start and which way they move.")
			.Field("ShapeRadius", &ParticleEmitterComponent::ShapeRadius, "The radius of the Sphere shape and of the Cone shape's base disc, in metres.",
				{ .Min = 0.0, .Max = 1000.0, .Unit = "m" })
			.Field("ConeAngle", &ParticleEmitterComponent::ConeAngle, "The Cone shape's half angle from the local -Z axis, in degrees.",
				{ .Min = 0.0, .Max = 180.0, .Unit = "deg" })
			.Field("BoxHalfExtents", &ParticleEmitterComponent::BoxHalfExtents, "The Box shape's half extents, in metres.",
				{ .Min = 0.0, .Max = 1000.0, .Unit = "m" })
			.Field("Acceleration", &ParticleEmitterComponent::Acceleration,
				"The acceleration of every live particle, in metres per second squared, in the SimulationSpace (set (0, -9.81, 0) for gravity).",
				{ .Unit = "m/s^2" })
			.Field("Drag", &ParticleEmitterComponent::Drag, "How quickly particles slow down, per second.", { .Min = 0.0, .Max = 100.0, .Unit = "1/s" })
			.Field("SimulationSpace", &ParticleEmitterComponent::SimulationSpace, "Whether live particles stay where they were emitted or move with the emitter.")
			.Field("Texture", &ParticleEmitterComponent::Texture, "The particle's texture; null uses the built-in soft disc (engine://Textures/Particle).")
			.Field("Blend", &ParticleEmitterComponent::Blend, "How particles are blended into the image.")
			.Field("ColorOverLife", &ParticleEmitterComponent::ColorOverLife,
				"At most eight colour keys over a particle's life, in ascending Time, interpolated linearly; empty keeps particles white and opaque.")
			.Field("SizeOverLife", &ParticleEmitterComponent::SizeOverLife,
				"At most eight size factors over a particle's life, in ascending Time, interpolated linearly; empty keeps the start size.")
			.Validate(&Utils::ValidateParticleEmitter)
			.Generate(&Utils::MakeParticleEmitterValid);

		// M33 (Docs/Decisions/0048-m33-particle-look.md decision 1).
		registry.Enum<ParticleFrameMode>("ParticleFrameMode", "Which frame of a ParticleLook's flipbook range a particle shows.")
			.Entry(ParticleFrameMode::OverLife, "OverLife", "The range played over the particle's life, FrameCycles times.")
			.Entry(ParticleFrameMode::Random, "Random", "One frame of the range picked per particle at its birth and held.");

		registry.Enum<ParticleLighting>("ParticleLighting", "Whether a ParticleLook's particles take the view's lights.")
			.Entry(ParticleLighting::Unlit, "Unlit", "Drawn in their colour as it is, as bright at night as at noon.")
			.Entry(ParticleLighting::Lit, "Lit",
				"Lit at their corners by the sun, its shadows, spot and point lights and the ambient light, through Anisotropy's phase.");

		registry.Enum<ParticleAlignment>("ParticleAlignment", "How a particle's quad is laid in the world.")
			.Entry(ParticleAlignment::Camera, "Camera", "A square facing the camera, turned by the particle's angle.")
			.Entry(ParticleAlignment::Velocity, "Velocity",
				"Stretched along the particle's velocity across the view, for sparks, embers and rain; its angle is not used.")
			.Entry(ParticleAlignment::Flat, "Flat",
				"A square in the emitter's local XZ plane (its normal the emitter's +Y), for ground rings and ripples, turned about that "
				"normal by the particle's angle.");

		RegisterComponent<ParticleLookComponent>(registry, "ParticleLook",
			"How the entity's ParticleEmitter's particles look: a flipbook from a sprite sheet, rotation and spin, soft edges against the scene, "
			"alignment and HDR intensity. Presentation only, like the emitter.")
			.Category("Particles")
			.Version(1)
			.Requires<ParticleEmitterComponent>()
			.Field("SpriteSheet", &ParticleLookComponent::SpriteSheet,
				"The flipbook's sprite sheet, whose frames replace the emitter's Texture; null draws the emitter's Texture whole.")
			.Field("FirstFrame", &ParticleLookComponent::FirstFrame, "The first frame of the flipbook's range, an index into the sheet's frames.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxSpriteSheetFrames - 1) })
			.Field("FrameCount", &ParticleLookComponent::FrameCount,
				"The number of frames in the flipbook's range; 0 takes every frame from FirstFrame to the sheet's last.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxSpriteSheetFrames) })
			.Field("FrameMode", &ParticleLookComponent::FrameMode, "Whether the range plays over each particle's life or one frame is picked per particle.")
			.Field("FrameCycles", &ParticleLookComponent::FrameCycles, "How many times OverLife plays the frame range over a particle's life.",
				{ .Min = static_cast<double>(MinParticleFrameCycles), .Max = static_cast<double>(MaxParticleFrameCycles) })
			.Field("BlendFrames", &ParticleLookComponent::BlendFrames,
				"Whether OverLife cross-fades each frame into the next, so a short range plays smoothly.")
			.Field("StartRotation", &ParticleLookComponent::StartRotation,
				"The range a new particle's angle is drawn from, in degrees: (minimum, maximum); positive turns counter-clockwise as seen.",
				{ .Min = -static_cast<double>(MaxParticleStartRotation), .Max = static_cast<double>(MaxParticleStartRotation), .Unit = "deg" })
			.Field("Spin", &ParticleLookComponent::Spin,
				"The range a new particle's spin is drawn from, in degrees per second: (minimum, maximum); positive turns counter-clockwise as seen.",
				{ .Min = -static_cast<double>(MaxParticleSpin), .Max = static_cast<double>(MaxParticleSpin), .Unit = "deg/s" })
			.Field("Alignment", &ParticleLookComponent::Alignment, "How each particle's quad is laid: facing the camera, along its velocity, or flat.")
			.Field("VelocityStretch", &ParticleLookComponent::VelocityStretch,
				"With Velocity alignment, the quad's length is its size plus its speed across the view times this, in seconds.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxParticleVelocityStretch), .Unit = "s" })
			.Field("SoftDistance", &ParticleLookComponent::SoftDistance,
				"The depth over which a particle fades out as it nears the surface behind it, in metres; 0 cuts it hard where it meets it.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxParticleSoftDistance), .Unit = "m" })
			.Field("Intensity", &ParticleLookComponent::Intensity,
				"Multiplies the particles' colour (not their opacity), so above 1 they are brighter than white and bloom.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxParticleIntensity) })
			// M61 (Docs/Decisions/0082-m61-weather.md decision 3A): appended at version 1, no migration; Unlit draws as before.
			.Field("Lighting", &ParticleLookComponent::Lighting,
				"Whether the particles take the view's lights (Lit: the sun, its shadows, spot and point lights and the ambient light) or draw "
				"their colour as it is (Unlit, the default).")
			.Field("Anisotropy", &ParticleLookComponent::Anisotropy,
				"How a Lit particle scatters its lights: above 0 toward the eye (backlit spray glows), below 0 back toward the light, 0 evenly.",
				{ .Min = -static_cast<double>(MaxParticleAnisotropy), .Max = static_cast<double>(MaxParticleAnisotropy) })
			.Validate(&Utils::ValidateParticleLook)
			.Generate(&Utils::MakeParticleLookValid);

		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3A; ADR 0060's phase 11 ledger: after the ParticleLook).
		registry.Enum<TrailSpacing>("TrailSpacing", "When a Trail records a new point.")
			.Entry(TrailSpacing::Distance, "Distance", "Once its entity is Interval metres from the last point.")
			.Entry(TrailSpacing::Time, "Time", "Interval seconds after the last point.");

		registry.Enum<TrailCurveAxis>("TrailCurveAxis", "What a Trail's width and colour keys' Time measures.")
			.Entry(TrailCurveAxis::Age, "Age", "A point's age over the trail's Lifetime: 0 new, 1 dying.")
			.Entry(TrailCurveAxis::Length, "Length", "A point's distance from the head over the trail's length: 0 the head, 1 the tail.");

		registry.Enum<TrailTextureMode>("TrailTextureMode", "How a Trail's texture runs along it.")
			.Entry(TrailTextureMode::Stretch, "Stretch", "Once over the whole trail, head to tail.")
			.Entry(TrailTextureMode::Tile, "Tile", "Repeating every TileLength metres from the head.");

		registry.Enum<TrailAlignment>("TrailAlignment", "How a Trail's ribbon is laid.")
			.Entry(TrailAlignment::Camera, "Camera", "Each segment's width across the view direction, facing the camera.")
			.Entry(TrailAlignment::Surface, "Surface", "Each segment's width across SurfaceNormal, lying flat on that plane, as a wake on water.");

		RegisterComponent<TrailComponent>(registry, "Trail",
			"Draws a ribbon behind the entity from the positions it recorded, unlit and fogged, after the particles: width and colour over "
			"its age or length, a texture along it, facing the camera or lying on a surface. Presentation only, like particles.")
			.Category("Particles")
			.Version(1)
			.Requires<TransformComponent>()
			.Field("Emitting", &TrailComponent::Emitting, "Whether the trail records new points; its recorded points age out either way.")
			.Field("Lifetime", &TrailComponent::Lifetime, "How long a point lives on the world's clock, in seconds.",
				{ .Min = static_cast<double>(MinTrailLifetime), .Max = static_cast<double>(MaxTrailLifetime), .Unit = "s" })
			.Field("Spacing", &TrailComponent::Spacing, "Whether a new point is recorded by the distance moved or by the time passed since the last.")
			.Field("Interval", &TrailComponent::Interval, "The distance in metres (Distance) or the time in seconds (Time) between points; 0 records one every tick.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxTrailInterval) })
			.Field("MaxPoints", &TrailComponent::MaxPoints, "The most points held; past it the oldest drops.",
				{ .Min = static_cast<double>(MinTrailPoints), .Max = static_cast<double>(MaxTrailPoints) })
			.Field("Width", &TrailComponent::Width, "The ribbon's width in metres, which WidthKeys scale along it.",
				{ .Min = static_cast<double>(MinTrailWidth), .Max = static_cast<double>(MaxTrailWidth), .Unit = "m" })
			.Field("WidthKeys", &TrailComponent::WidthKeys,
				"At most eight factors of Width along the trail, in ascending Time (by CurveAxis), interpolated linearly; empty keeps Width.")
			.ColorField("Color", &TrailComponent::Color, "The ribbon's linear colour with opacity in the fourth component.", { .Min = 0.0, .Max = 1.0 })
			.Field("ColorKeys", &TrailComponent::ColorKeys,
				"At most eight colours multiplying Color along the trail, in ascending Time (by CurveAxis), interpolated linearly; empty keeps Color.")
			.Field("CurveAxis", &TrailComponent::CurveAxis, "Whether the keys' Time is a point's age over Lifetime or its distance from the head over the trail's length.")
			.Field("Intensity", &TrailComponent::Intensity, "Multiplies the colour (not its opacity), so above 1 the ribbon is brighter than white and blooms.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxTrailIntensity) })
			.Field("Texture", &TrailComponent::Texture, "The ribbon's texture, its U across and V along the trail; null draws it white.")
			.Field("TextureMode", &TrailComponent::TextureMode, "Whether the texture stretches once over the trail or repeats every TileLength metres.")
			.Field("TileLength", &TrailComponent::TileLength, "The length one repeat of the texture covers with Tile, in metres.",
				{ .Min = static_cast<double>(MinTrailTileLength), .Max = static_cast<double>(MaxTrailTileLength), .Unit = "m" })
			.Field("Alignment", &TrailComponent::Alignment, "Whether the ribbon faces the camera or lies flat across SurfaceNormal.")
			.Field("SurfaceNormal", &TrailComponent::SurfaceNormal, "The world-space normal of the plane a Surface ribbon lies in (up for a wake); not zero.")
			.Field("Blend", &TrailComponent::Blend, "How the ribbon is blended into the image.")
			.Validate(&Utils::ValidateTrail)
			.Generate(&Utils::MakeTrailValid);

		// M61 (Docs/Decisions/0082-m61-weather.md decision 3A; ADR 0060's phase 11 ledger: after the ParticleLook and M59's Trail).
		registry.Enum<ParticleCollisionResponse>("ParticleCollisionResponse", "What a ParticleWorld does to a particle that reaches the ground.")
			.Entry(ParticleCollisionResponse::Kill, "Kill", "The particle dies at once.")
			.Entry(ParticleCollisionResponse::Bounce, "Bounce",
				"The particle is put on the surface, its velocity reflected about the ground's normal by Bounce and Friction.");

		RegisterComponent<ParticleWorldComponent>(registry, "ParticleWorld",
			"How the entity's ParticleEmitter's particles meet the world: collision with terrains, water and a plane (never meshes), bounce, "
			"sub-emitted particles at each contact and the scene wind. Presentation only, like the emitter.")
			.Category("Particles")
			.Version(1)
			.Requires<ParticleEmitterComponent>()
			.Field("CollideTerrain", &ParticleWorldComponent::CollideTerrain,
				"Whether particles reach the surface of every enabled Terrain (its holes let them through).")
			.Field("CollideWater", &ParticleWorldComponent::CollideWater, "Whether particles reach the surface of the water that holds them.")
			.Field("CollidePlane", &ParticleWorldComponent::CollidePlane, "Whether particles reach the horizontal plane at PlaneHeight.")
			.Field("PlaneHeight", &ParticleWorldComponent::PlaneHeight, "The world height of the plane CollidePlane enables, in metres.",
				{ .Min = -static_cast<double>(MaxParticlePlaneHeight), .Max = static_cast<double>(MaxParticlePlaneHeight), .Unit = "m" })
			.Field("Response", &ParticleWorldComponent::Response, "Whether a particle that reaches the ground dies or bounces.")
			.Field("Bounce", &ParticleWorldComponent::Bounce,
				"The share of a bouncing particle's speed into the ground that it keeps away from it, along the ground's normal.", { .Min = 0.0, .Max = 1.0 })
			.Field("Friction", &ParticleWorldComponent::Friction,
				"The share of a bouncing particle's speed along the ground that the contact takes away.", { .Min = 0.0, .Max = 1.0 })
			.Field("SubEmitter", &ParticleWorldComponent::SubEmitter,
				"An entity with a ParticleEmitter that spawns SubEmitCount particles at each contact, at the tick after it; null: none.")
			.Field("SubEmitCount", &ParticleWorldComponent::SubEmitCount, "The particles each contact sub-emits.",
				{ .Min = static_cast<double>(MinParticleSubEmitCount), .Max = static_cast<double>(MaxParticleSubEmitCount) })
			.Field("WindInfluence", &ParticleWorldComponent::WindInfluence,
				"How quickly the scene Wind carries the particles: the share per second of the difference between their horizontal velocity and "
				"the wind's that they take; 0 ignores the wind.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxParticleWindInfluence), .Unit = "1/s" });
	}

}
