#include "EnginePCH.h"
#include "Engine/Scene/RenderExtraction.h"

#include "Engine/Core/Assert.h"
#include "Engine/Core/DetMath.h"
#include "Engine/Core/Profiler.h"
#include "Engine/Renderer/RenderStaticSet.h"
#include "Engine/Scene/AnimationSystem.h"
#include "Engine/Scene/BoneAttachments.h"
#include "Engine/Scene/Components/AnimationPoseComponent.h"
#include "Engine/Scene/Components/CameraComponent.h"
#include "Engine/Scene/Components/CameraLensComponent.h"
#include "Engine/Scene/Components/CameraTargetComponent.h"
#include "Engine/Scene/Components/DecalComponent.h"
#include "Engine/Scene/Components/DecalSetComponent.h"
#include "Engine/Scene/Components/DecalSetStateComponent.h"
#include "Engine/Scene/Components/DirectionalLightComponent.h"
#include "Engine/Scene/Components/EnvironmentComponent.h"
#include "Engine/Scene/Components/FogComponent.h"
#include "Engine/Scene/Components/FoliageComponent.h"
#include "Engine/Scene/Components/IrradianceVolumeComponent.h"
#include "Engine/Scene/Components/Light2DComponent.h"
#include "Engine/Scene/Components/MaterialParametersComponent.h"
#include "Engine/Scene/Components/MeshRendererComponent.h"
#include "Engine/Scene/Components/ParticleEmitterComponent.h"
#include "Engine/Scene/Components/ParticleLookComponent.h"
#include "Engine/Scene/Components/ParticleStateComponent.h"
#include "Engine/Scene/Components/PixelPerfectCameraComponent.h"
#include "Engine/Scene/Components/PlanarReflectionComponent.h"
#include "Engine/Scene/Components/PointLightComponent.h"
#include "Engine/Scene/Components/PostProcessComponent.h"
#include "Engine/Scene/Components/ReflectionProbeComponent.h"
#include "Engine/Scene/Components/RenderDistanceComponent.h"
#include "Engine/Scene/Components/RopeRendererComponent.h"
#include "Engine/Scene/Components/RuntimeComponents.h"
#include "Engine/Scene/Components/SkinnedMeshComponent.h"
#include "Engine/Scene/Components/SpotLightComponent.h"
#include "Engine/Scene/Components/SpriteRendererComponent.h"
#include "Engine/Scene/Components/TerrainComponent.h"
#include "Engine/Scene/Components/TextComponent.h"
#include "Engine/Scene/Components/TilemapRendererComponent.h"
#include "Engine/Scene/Components/TrailComponent.h"
#include "Engine/Scene/Components/TrailStateComponent.h"
#include "Engine/Scene/Components/UiRawImageComponent.h"
#include "Engine/Scene/Components/VolumetricFogComponent.h"
#include "Engine/Scene/Components/WaterComponent.h"
#include "Engine/Scene/Components/WeatherComponent.h"
#include "Engine/Scene/Components/WindComponent.h"
#include "Engine/Scene/DecalSets.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/ParticleSimulation.h"
#include "Engine/Scene/PixelPerfectCamera.h"
#include "Engine/Scene/Private/AnimationTargets.h"
#include "Engine/Scene/Private/SpriteDrawing.h"
#include "Engine/Scene/Private/TilemapDrawing.h"
#include "Engine/Scene/RenderLayers.h"
#include "Engine/Scene/RenderStaticCache.h"
#include "Engine/Scene/RopeExtraction.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SkyExtraction.h"
#include "Engine/Scene/TrailSystem.h"
#include "Engine/Scene/TransformSystem.h"
#include "Engine/Scene/UiExtraction.h"
#include "Engine/Scene/UiLayout.h"
#include "Engine/Scene/WaterQueries.h"
#include "Engine/Scene/Weather.h"
#include "Engine/Scene/Wind.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <memory_resource>
#include <optional>
#include <span>
#include <string>
#include <vector>

// Simulation path (§4.12): only + - * /, sqrt (glm's normalize, cross, inverse and mat4_cast are built from them) and
// Core/DetMath, so a snapshot is bit-identical in every configuration.

namespace Engine {

	namespace Utils {

		// cos(theta) above which the rendered rotation falls back to a normalized lerp: sin(theta) is too small to divide by.
		// The same threshold as TransformSystem's slerp, so the rendered pose and Transform.RenderRotation agree.
		constexpr double RenderSlerpLinearThreshold = 0.9995;
		// The length below which a camera's up vector is parallel to its view direction (ExplicitRenderCamera looking straight
		// up or down), or a light's -Z axis is degenerate (a zero scale).
		constexpr float DegenerateAxisLength = 1e-6f;

		// The previous world matrix to interpolate from, or nullptr when the entity renders at its current pose (§5.2):
		// outside a runtime scene, when it or an ancestor has InterpolationResetTag, or before its first snapshot. The rule of
		// TransformSystem::GetRenderPosition and GetRenderRotation.
		static const PreviousWorldTransformComponent* FindInterpolationStart(ConstEntity entity)
		{
			if (!entity.GetScene()->IsRuntime())
				return nullptr;
			for (ConstEntity current = entity; current.IsValid(); current = current.GetParent())
			{
				if (current.HasComponent<InterpolationResetTag>())
					return nullptr;
			}
			return entity.TryGetComponent<PreviousWorldTransformComponent>();
		}

		// Spherical interpolation along the shorter arc through DetMath, `alpha` in (0, 1): TransformSystem's slerp, so the
		// rendered rotation equals Transform.RenderRotation up to the decomposition's rounding.
		static glm::quat SlerpRotation(const glm::quat& from, const glm::quat& to, float alpha)
		{
			const glm::dquat start(from.w, from.x, from.y, from.z);
			glm::dquat end(to.w, to.x, to.y, to.z);
			double cosTheta = glm::dot(start, end);
			if (cosTheta < 0.0)
			{
				end = -end;
				cosTheta = -cosTheta;
			}

			const double t = alpha;
			double startWeight = 1.0 - t;
			double endWeight = t;
			if (cosTheta < RenderSlerpLinearThreshold)
			{
				const double theta = DetMath::ACos(cosTheta);
				const double sinTheta = DetMath::Sin(theta);
				startWeight = DetMath::Sin((1.0 - t) * theta) / sinTheta;
				endWeight = DetMath::Sin(t * theta) / sinTheta;
			}
			const glm::dquat blended = glm::normalize(start * startWeight + end * endWeight);
			return glm::quat(static_cast<float>(blended.w), static_cast<float>(blended.x), static_cast<float>(blended.y), static_cast<float>(blended.z));
		}

		// T(translation) * R(rotation) * S(scale).
		static glm::mat4 ComposeMatrix(const glm::vec3& translation, const glm::quat& rotation, const glm::vec3& scale)
		{
			glm::mat4 matrix = glm::mat4_cast(rotation);
			matrix[0] *= scale.x;
			matrix[1] *= scale.y;
			matrix[2] *= scale.z;
			matrix[3] = glm::vec4(translation, 1.0f);
			return matrix;
		}

		// The world matrix extraction reads: the WorldTransformComponent, or the chain walk before the first
		// TransformSystem::Update gave the entity one.
		static glm::mat4 GetCurrentWorldMatrix(ConstEntity entity)
		{
			if (const WorldTransformComponent* world = entity.TryGetComponent<WorldTransformComponent>())
				return world->Matrix;
			return TransformSystem::ComputeWorldMatrix(entity);
		}

		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3A): the precise translation extraction reads, as
		// GetCurrentWorldMatrix: the WorldTransformComponent's, or the chain walk's before the first update.
		static glm::dvec3 GetCurrentWorldTranslation(ConstEntity entity)
		{
			if (const WorldTransformComponent* world = entity.TryGetComponent<WorldTransformComponent>())
				return world->Translation;
			return TransformSystem::ComputeWorldTranslation(entity);
		}

		// M68 (decision 3A): an entity's rendered pose: the float matrix of ComputeRenderedWorldMatrix's rule (its rotation and
		// scale; its translation unused) and its precise absolute translation, which the render space takes once.
		struct RenderedPose
		{
			glm::mat4 Matrix{ 1.0f };
			glm::dvec3 Translation{ 0.0 };
		};

		// M68 (decision 3A): ComputeRenderedWorldMatrix's rule with the translation in double: lerped from the previous precise
		// translation to the current one; an attached subtree's (M41) its Animator's pose times its pose relative to that Animator's
		// entity, the translation composed in double.
		static RenderedPose ComputeRenderedPose(ConstEntity entity, float alpha)
		{
			if (alpha < 1.0f)
			{
				if (const ConstEntity animator = FindAttachedRenderAnimator(entity); animator.IsValid())
				{
					const RenderedPose parent = ComputeRenderedPose(animator, alpha);
					const glm::mat4 relative = ComputeAttachedRelativeMatrix(animator, entity);
					return RenderedPose{ .Matrix = parent.Matrix * relative,
						.Translation = parent.Translation + glm::dmat3(glm::mat3(parent.Matrix)) * glm::dvec3(glm::vec3(relative[3])) };
				}
			}
			const glm::mat4 current = GetCurrentWorldMatrix(entity);
			const glm::dvec3 currentTranslation = GetCurrentWorldTranslation(entity);
			const PreviousWorldTransformComponent* previous = FindInterpolationStart(entity);
			if (previous == nullptr || alpha >= 1.0f)
				return RenderedPose{ .Matrix = current, .Translation = currentTranslation };
			const glm::dvec3 translation = previous->Translation + (currentTranslation - previous->Translation) * static_cast<double>(alpha);
			if (previous->Matrix == current)
				return RenderedPose{ .Matrix = current, .Translation = translation };
			const Result<TransformDecomposition> start = TransformSystem::DecomposeMatrix(previous->Matrix);
			const Result<TransformDecomposition> end = TransformSystem::DecomposeMatrix(current);
			if (!start.has_value() || !end.has_value())
				return RenderedPose{ .Matrix = current, .Translation = translation };
			const glm::quat rotation = alpha <= 0.0f ? start->Rotation : SlerpRotation(start->Rotation, end->Rotation, alpha);
			const glm::vec3 scale = start->Scale + (end->Scale - start->Scale) * alpha;
			return RenderedPose{ .Matrix = ComposeMatrix(glm::vec3(translation), rotation, scale), .Translation = translation };
		}

		// M68 (decision 3C): `pose` in the render space of `origin`: its matrix with the translation less `origin`, rounded once.
		static glm::mat4 ToRelativeMatrix(const RenderedPose& pose, const glm::dvec3& origin)
		{
			glm::mat4 matrix = pose.Matrix;
			matrix[3] = glm::vec4(glm::vec3(pose.Translation - origin), 1.0f);
			return matrix;
		}

		static bool IsEffectivelyEnabled(ConstEntity entity)
		{
			return !entity.HasComponent<HierarchyDisabledTag>();
		}

		// M23 (C23.3; Docs/Decisions/0034-m23-contract.md decisions 27 and 29): a SkinnedMesh's deformation. Its driving
		// Animator's pose (the runtime AnimationPoseComponent the AnimationSystem phase or the editor's preview wrote) gives the
		// palette, each skin matrix taken into the item's space at the rendered poses (inverse(World) * the Animator entity's
		// rendered world matrix * Skin[j]), and the morph weights of the entity's path from the Animator, which replace the
		// component's at their indices; without a pose the item has no palette (its bind pose) and the component's weights.
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3A): the palette in double, inverse(item.World) times
		// the Animator's rendered matrix in render space at its precise translation less `origin`, times each skin matrix, rounded
		// once, so a skin far from the origin is as precise as at home.
		static void ExtractSkinnedItem(ConstEntity entity, const SkinnedMeshComponent& skinned, float alpha, const glm::dvec3& origin, MeshDrawItem& item)
		{
			std::span<const float> animated;
			const ConstEntity animator = FindDrivingAnimator(entity);
			if (const AnimationPoseComponent* pose = animator.IsValid() ? animator.TryGetComponent<AnimationPoseComponent>() : nullptr)
			{
				const RenderedPose animatorPose = ComputeRenderedPose(animator, alpha);
				glm::dmat4 animatorMatrix(animatorPose.Matrix);
				animatorMatrix[3] = glm::dvec4(animatorPose.Translation - origin, 1.0);
				const glm::dmat4 toItem = glm::inverse(glm::dmat4(item.World)) * animatorMatrix;
				item.JointPalette.reserve(pose->Skin.size());
				for (const glm::mat4& skin : pose->Skin)
					item.JointPalette.push_back(glm::mat4(toItem * glm::dmat4(skin)));
				if (const std::optional<std::string> target = Detail::GetAnimationTargetPath(animator, entity))
				{
					if (const AnimationMorphWeights* morph = Detail::FindPoseMorphWeights(pose->Morphs, *target))
						animated = morph->Weights;
				}
			}
			item.MorphWeights = Detail::MergeAnimatedMorphWeights(skinned.MorphWeights, animated);
		}

		// M33 (Docs/Decisions/0048-m33-particle-look.md decision 3): the largest float below 1, the most an OverLife phase's age
		// over lifetime reaches, so a dying particle never wraps to its range's first frame.
		constexpr float LastParticleAge = 0.99999994f;

		static RenderParticleAlignment ToRenderParticleAlignment(ParticleAlignment alignment)
		{
			switch (alignment)
			{
				case ParticleAlignment::Camera:   return RenderParticleAlignment::Camera;
				case ParticleAlignment::Velocity: return RenderParticleAlignment::Velocity;
				case ParticleAlignment::Flat:     return RenderParticleAlignment::Flat;
			}
			return RenderParticleAlignment::Camera;
		}

		// `axis` normalized, or `fallback` when it is not finite or has no length (a degenerate emitter scale).
		static glm::vec3 NormalizeAxisOr(const glm::vec3& axis, const glm::vec3& fallback)
		{
			const float length = std::sqrt(glm::dot(axis, axis));
			if (!std::isfinite(length) || !(length > 0.0f))
				return fallback;
			return axis / length;
		}

		// M26 (C26.1, C-PART; Docs/Decisions/0037-m26-contract.md decision 7; stream P-B): appends one emitter's live particles
		// (its runtime state's, in emission order) to snapshot.Particles and its item to snapshot.ParticleEmitters, even when
		// none is alive. A particle is drawn at `alpha` between its PreviousPosition and its Position (its Position at 1), in
		// world space, through `emitterWorld` (the emitter's rendered world matrix) for a Local emitter; its size is its
		// StartSize times SizeOverLife and its colour ColorOverLife, both at its age over its lifetime as of its last step
		// (clamped to [0, 1]; extraction does not know the fixed step, so the curves are not interpolated between steps).
		// M33 (Docs/Decisions/0048-m33-particle-look.md decision 3): with the emitter's ParticleLook `look` (or null), each
		// particle also takes its angle at `alpha` between its last two steps', its world velocity, its flipbook phase and its
		// serial, and its colour's RGB times the look's Intensity; the item takes the look's flipbook, alignment, stretch and
		// soft distance, and for Flat the plane of `emitterWorld`'s local +X and -Z axes.
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3I): `emitterWorld` in render space; a World
		// particle's position, relative to its state's Anchor, taken into render space as (Anchor - origin) + position in double.
		static void AppendParticleItems(const ParticleEmitterComponent& emitter, const ParticleLookComponent* look, const ParticleStateComponent& state,
			const glm::mat4& emitterWorld, float alpha, UUID entity, const glm::dvec3& origin, RenderSnapshot& snapshot)
		{
			const auto first = static_cast<uint32_t>(snapshot.Particles.size());
			const bool local = emitter.SimulationSpace == ParticleSimulationSpace::Local;
			const glm::dvec3 toRender = state.State.Anchor - origin;
			const bool random = look != nullptr && look->FrameMode == ParticleFrameMode::Random;
			const float frameCycles = look != nullptr ? look->FrameCycles : 1.0f;
			for (const Particle& particle : state.State.Particles)
			{
				glm::vec3 position = alpha >= 1.0f ? particle.Position : particle.PreviousPosition + (particle.Position - particle.PreviousPosition) * alpha;
				glm::vec3 velocity = particle.Velocity;
				if (local)
				{
					position = glm::vec3(emitterWorld * glm::vec4(position, 1.0f));
					velocity = glm::vec3(emitterWorld * glm::vec4(velocity, 0.0f));
				}
				else
				{
					position = glm::vec3(toRender + glm::dvec3(position));
				}
				// A NaN ratio (a zero age over a zero lifetime, which the fields' range excludes) takes the curves' start.
				const float ratio = particle.Age / particle.Lifetime;
				const float normalizedAge = ratio >= 1.0f ? 1.0f : (ratio > 0.0f ? ratio : 0.0f);
				glm::vec4 color = EvaluateParticleColor(emitter, normalizedAge);
				if (look != nullptr)
				{
					color.r *= look->Intensity;
					color.g *= look->Intensity;
					color.b *= look->Intensity;
				}
				snapshot.Particles.push_back(ParticleItem{
					.Position = position,
					.Size = particle.StartSize * EvaluateParticleSize(emitter, normalizedAge),
					.Color = color,
					.Rotation = alpha >= 1.0f ? particle.Rotation : particle.PreviousRotation + (particle.Rotation - particle.PreviousRotation) * alpha,
					.Velocity = velocity,
					.FramePhase = random ? particle.FrameDraw : std::min(normalizedAge, Utils::LastParticleAge) * frameCycles,
					.Serial = particle.Serial,
				});
			}
			ParticleEmitterItem item{
				.Texture = emitter.Texture.GetHandle(),
				.Blend = emitter.Blend == ParticleBlend::Additive ? RenderParticleBlend::Additive : RenderParticleBlend::Alpha,
				.First = first,
				.Count = static_cast<uint32_t>(snapshot.Particles.size()) - first,
				.Entity = entity,
				.Incarnation = state.Incarnation,
			};
			if (look != nullptr)
			{
				item.FrameCycles = look->FrameCycles;
				item.Sheet = look->SpriteSheet.GetHandle();
				item.FirstFrame = look->FirstFrame;
				item.FrameCount = look->FrameCount;
				item.BlendFrames = look->BlendFrames && !random;
				item.Alignment = Utils::ToRenderParticleAlignment(look->Alignment);
				item.VelocityStretch = look->VelocityStretch;
				item.SoftDistance = look->SoftDistance;
				// M61 (Docs/Decisions/0082-m61-weather.md decision 3C): a Lit look's emitter carries its lighting.
				item.Lit = look->Lighting == ParticleLighting::Lit;
				item.Anisotropy = look->Anisotropy;
				if (look->Alignment == ParticleAlignment::Flat)
				{
					item.PlaneRight = Utils::NormalizeAxisOr(glm::vec3(emitterWorld[0]), glm::vec3(0.0f));
					item.PlaneUp = Utils::NormalizeAxisOr(-glm::vec3(emitterWorld[2]), glm::vec3(0.0f));
				}
			}
			snapshot.ParticleEmitters.push_back(item);
		}

		// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3B): the snapshot's VolumetricFog from `volume`.
		static RenderVolumetricFog MakeRenderVolumetricFog(const VolumetricFogComponent& volume)
		{
			RenderVolumetricFogQuality quality = RenderVolumetricFogQuality::Medium;
			switch (volume.Quality)
			{
				case VolumetricFogQuality::Low:    quality = RenderVolumetricFogQuality::Low; break;
				case VolumetricFogQuality::Medium: quality = RenderVolumetricFogQuality::Medium; break;
				case VolumetricFogQuality::High:   quality = RenderVolumetricFogQuality::High; break;
				case VolumetricFogQuality::Ultra:  quality = RenderVolumetricFogQuality::Ultra; break;
			}
			return RenderVolumetricFog{
				.Enabled = true,
				.Quality = quality,
				.MaxDistance = volume.MaxDistance,
				.Scattering = volume.Scattering,
				.Anisotropy = volume.Anisotropy,
				.SunIntensity = volume.SunIntensity,
				.LightIntensity = volume.LightIntensity,
			};
		}

		// M61 (Docs/Decisions/0082-m61-weather.md decision 3G): the snapshot's Weather from `weather` on `entity` at `time`.
		static RenderWeather MakeRenderWeather(const WeatherComponent& weather, UUID entity, double time)
		{
			RenderPrecipitation precipitation = RenderPrecipitation::None;
			switch (weather.Precipitation)
			{
				case WeatherPrecipitation::None: precipitation = RenderPrecipitation::None; break;
				case WeatherPrecipitation::Rain: precipitation = RenderPrecipitation::Rain; break;
				case WeatherPrecipitation::Snow: precipitation = RenderPrecipitation::Snow; break;
			}
			return RenderWeather{
				.Enabled = true,
				.Precipitation = precipitation,
				.Rate = weather.Rate,
				.Area = weather.Area,
				.FallSpeed = weather.FallSpeed,
				.DropLength = weather.DropLength,
				.DropWidth = weather.DropWidth,
				.Color = weather.Color,
				.Splashes = weather.Splashes,
				.SplashSize = weather.SplashSize,
				.Wetness = weather.Wetness,
				.Seed = weather.Seed,
				.Time = time,
				.Entity = entity,
			};
		}

		static RenderProjection ToRenderProjection(ProjectionType projection)
		{
			return projection == ProjectionType::Orthographic ? RenderProjection::Orthographic : RenderProjection::Perspective;
		}

		static RenderTonemapper ToRenderTonemapper(Tonemapper tonemapper)
		{
			switch (tonemapper)
			{
				case Tonemapper::AgX:        return RenderTonemapper::AgX;
				case Tonemapper::ACES:       return RenderTonemapper::Aces;
				case Tonemapper::PbrNeutral: return RenderTonemapper::PbrNeutral;
				case Tonemapper::Linear:     return RenderTonemapper::Linear;
			}
			return RenderTonemapper::AgX;
		}

		static RenderSsaoQuality ToRenderSsaoQuality(SsaoQuality quality)
		{
			switch (quality)
			{
				case SsaoQuality::Low:    return RenderSsaoQuality::Low;
				case SsaoQuality::Medium: return RenderSsaoQuality::Medium;
				case SsaoQuality::High:   return RenderSsaoQuality::High;
			}
			return RenderSsaoQuality::Medium;
		}

		// M26 (Docs/Decisions/0037-m26-contract.md decision 12): PostProcess version 2's enums.
		static RenderExposureMode ToRenderExposureMode(ExposureMode mode)
		{
			switch (mode)
			{
				case ExposureMode::Manual: return RenderExposureMode::Manual;
				case ExposureMode::Auto:   return RenderExposureMode::Auto;
			}
			return RenderExposureMode::Manual;
		}

		static RenderAntiAliasing ToRenderAntiAliasing(AntiAliasing antiAliasing)
		{
			switch (antiAliasing)
			{
				case AntiAliasing::None: return RenderAntiAliasing::None;
				case AntiAliasing::Fxaa: return RenderAntiAliasing::Fxaa;
				case AntiAliasing::Taa:  return RenderAntiAliasing::Taa;
			}
			return RenderAntiAliasing::Fxaa;
		}

		// The snapshot's post-processing of a PostProcess component: every member of version 2, its enums mapped.
		static PostProcessSettings MakePostProcessSettings(const PostProcessComponent& component)
		{
			return PostProcessSettings{
				.ExposureEV = component.ExposureEV,
				.ExposureMode = ToRenderExposureMode(component.ExposureMode),
				.AutoExposureMinEV = component.AutoExposureMinEV,
				.AutoExposureMaxEV = component.AutoExposureMaxEV,
				.AutoExposureSpeedUp = component.AutoExposureSpeedUp,
				.AutoExposureSpeedDown = component.AutoExposureSpeedDown,
				.Tonemap = ToRenderTonemapper(component.Tonemap),
				.Lut = component.Lut.GetHandle(),
				.LutIntensity = component.LutIntensity,
				.SsaoEnabled = component.SsaoEnabled,
				.SsaoRadius = component.SsaoRadius,
				.SsaoIntensity = component.SsaoIntensity,
				.SsaoQuality = ToRenderSsaoQuality(component.SsaoQuality),
				.SsrEnabled = component.SsrEnabled,
				.SsrIntensity = component.SsrIntensity,
				.SsrMaxDistance = component.SsrMaxDistance,
				.SsrThickness = component.SsrThickness,
				.SsrMaxRoughness = component.SsrMaxRoughness,
				.BloomEnabled = component.BloomEnabled,
				.BloomIntensity = component.BloomIntensity,
				.AntiAliasing = ToRenderAntiAliasing(component.AntiAliasing),
			};
		}

		static RenderTextSpace ToRenderTextSpace(TextSpace space)
		{
			switch (space)
			{
				case TextSpace::Screen: return RenderTextSpace::Screen;
				case TextSpace::World:  return RenderTextSpace::World;
			}
			return RenderTextSpace::Screen;
		}

		static RenderTextAlignment ToRenderTextAlignment(TextAlignment alignment)
		{
			switch (alignment)
			{
				case TextAlignment::Left:   return RenderTextAlignment::Left;
				case TextAlignment::Center: return RenderTextAlignment::Center;
				case TextAlignment::Right:  return RenderTextAlignment::Right;
				// M38 (decision 11): the Text component's frozen, unshaped TextLayout lays out left to right.
				case TextAlignment::Start: return RenderTextAlignment::Left;
				case TextAlignment::End:   return RenderTextAlignment::Right;
			}
			return RenderTextAlignment::Center;
		}

		// The world -> view matrix of a camera at `position` whose rotation is `rotation` (it looks down its local -Z with
		// +Y up): the inverse of T(position) * R(rotation).
		static glm::mat4 MakeViewMatrix(const glm::vec3& position, const glm::quat& rotation)
		{
			const glm::mat3 inverseRotation = glm::transpose(glm::mat3_cast(rotation));
			glm::mat4 view(inverseRotation);
			view[3] = glm::vec4(-(inverseRotation * position), 1.0f);
			return view;
		}

		// The view matrix of a camera at `position` turned as `world`, a camera entity's rendered world matrix, with its scale
		// removed: the rotation of its decomposition, or the identity rotation for a matrix that does not decompose (a zero
		// scale, which the Transform.Scale field rule already rejects for authored data).
		static glm::mat4 MakeEntityViewMatrix(const glm::mat4& world, const glm::vec3& position)
		{
			const Result<TransformDecomposition> decomposed = TransformSystem::DecomposeMatrix(world);
			return MakeViewMatrix(position, decomposed.has_value() ? decomposed->Rotation : glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
		}

		// The view matrix of a camera at `position` looking at `target` with +Y up. Looking straight up or down, where +Y
		// is the view direction, the view's up is -Z (looking down) or +Z (looking up), so the image keeps the world's -Z
		// at its top when seen from above.
		static glm::mat4 MakeLookAtViewMatrix(const glm::vec3& position, const glm::vec3& target)
		{
			const glm::vec3 forward = glm::normalize(target - position);
			glm::vec3 up(0.0f, 1.0f, 0.0f);
			if (glm::length(glm::cross(forward, up)) < DegenerateAxisLength)
				up = forward.y < 0.0f ? glm::vec3(0.0f, 0.0f, -1.0f) : glm::vec3(0.0f, 0.0f, 1.0f);
			const glm::vec3 right = glm::normalize(glm::cross(forward, up));
			const glm::vec3 cameraUp = glm::cross(right, forward);
			// The camera's basis in world space: +X right, +Y up, -Z forward; the view matrix is its transpose.
			glm::mat4 view(1.0f);
			view[0][0] = right.x;
			view[1][0] = right.y;
			view[2][0] = right.z;
			view[0][1] = cameraUp.x;
			view[1][1] = cameraUp.y;
			view[2][1] = cameraUp.z;
			view[0][2] = -forward.x;
			view[1][2] = -forward.y;
			view[2][2] = -forward.z;
			view[3][0] = -glm::dot(right, position);
			view[3][1] = -glm::dot(cameraUp, position);
			view[3][2] = glm::dot(forward, position);
			return view;
		}

		// The direction a light shines: the normalized -Z axis of its rendered world matrix, or -Z for a degenerate one.
		static glm::vec3 GetLightDirection(const glm::mat4& world)
		{
			const glm::vec3 axis(world[2]);
			const float length = glm::length(axis);
			if (!(length >= DegenerateAxisLength))
				return glm::vec3(0.0f, 0.0f, -1.0f);
			return -axis / length;
		}

		// The camera data of a CameraComponent seen through `world` (its rendered world matrix) in a `width` x `height` view.
		// Through the entity's PixelPerfectCamera when it holds one (Docs/Decisions/0032-m21-contract.md decision 6): at the
		// position ComputePixelPerfectView snaps to the pixel grid, orthographic with its half height at the reference
		// resolution's aspect whatever the Camera's own Projection and OrthographicSize, with the reference resolution as the
		// viewport (the scene resolution), and `output` set to the view's output stage; otherwise `output` is left as it is.
		// M52: a texture view's camera (`pixelPerfect` false) ignores the PixelPerfectCamera and keeps its target's size.
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decisions 3C and 3H): in the render space of `origin`, from the
		// camera's rendered pose `pose`: its Position the precise translation less `origin` (a PixelPerfectCamera's snapped to the
		// world's pixel grid in double first, SnapPixelPerfectPosition), rounded once.
		static CameraData MakeEntityCameraData(ConstEntity entity, const CameraComponent& camera, const RenderedPose& pose, const glm::dvec3& origin,
			uint32_t width, uint32_t height, RenderOutputSettings& output, bool pixelPerfect = true)
		{
			CameraData data;
			data.Position = glm::vec3(pose.Translation - origin);
			data.ProjectionKind = ToRenderProjection(camera.Projection);
			data.VerticalFov = camera.VerticalFov;
			data.OrthographicSize = camera.OrthographicSize;
			data.ViewportWidth = width;
			data.ViewportHeight = height;
			if (const PixelPerfectCameraComponent* pixelCamera = pixelPerfect ? entity.TryGetComponent<PixelPerfectCameraComponent>() : nullptr)
			{
				const PixelPerfectView view = ComputePixelPerfectView(*pixelCamera, glm::vec3(pose.Translation));
				data.Position = glm::vec3(SnapPixelPerfectPosition(*pixelCamera, pose.Translation) - origin);
				data.ProjectionKind = RenderProjection::Orthographic;
				data.OrthographicSize = view.OrthographicSize;
				// M22's landing: the output stage's settings from the one function the play session's UI takes them from too.
				output = GetCameraOutputSettings(entity);
				data.ViewportWidth = output.SceneWidth;
				data.ViewportHeight = output.SceneHeight;
			}
			data.View = MakeEntityViewMatrix(pose.Matrix, data.Position);
			data.NearClip = camera.NearClip;
			data.FarClip = camera.FarClip;
			data.Projection = ComputeReverseZProjection(data.ProjectionKind, data.VerticalFov, data.OrthographicSize, data.NearClip, data.FarClip,
				data.ViewportWidth, data.ViewportHeight);
			data.ClearColor = camera.ClearColor;
			data.ClearToSkybox = camera.Clear == ClearMode::Skybox;
			data.Entity = entity.GetUUID();
			return data;
		}

		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3E): the lens of the camera `entity`, its CameraLens as the
		// snapshot's RenderLens (disabled without one). The values pass unchanged: the renderer bounds them where it applies
		// them (Renderer/DepthOfFieldPass.h, Renderer/TonemapPass.h).
		static RenderLens MakeRenderLens(ConstEntity entity)
		{
			static_assert(std::to_underlying(DepthOfFieldQuality::Low) == std::to_underlying(RenderLensQuality::Low)
				&& std::to_underlying(DepthOfFieldQuality::Medium) == std::to_underlying(RenderLensQuality::Medium)
				&& std::to_underlying(DepthOfFieldQuality::High) == std::to_underlying(RenderLensQuality::High));
			const CameraLensComponent* lens = entity.TryGetComponent<CameraLensComponent>();
			if (lens == nullptr)
				return {};
			return RenderLens{ .Enabled = true,
				.DepthOfField = lens->DepthOfField,
				.FocusDistance = lens->FocusDistance,
				.FStop = lens->FStop,
				.Quality = static_cast<RenderLensQuality>(std::to_underlying(lens->Quality)),
				.MaxBlur = lens->MaxBlur,
				.VignetteIntensity = lens->VignetteIntensity,
				.VignetteSmoothness = lens->VignetteSmoothness };
		}

		// M68 (decision 3C): in the render space of `origin`, the position and target less it, each rounded once.
		static CameraData MakeExplicitCameraData(const ExplicitRenderCamera& camera, const glm::dvec3& origin, uint32_t width, uint32_t height)
		{
			CameraData data;
			data.Position = glm::vec3(camera.Position - origin);
			data.View = MakeLookAtViewMatrix(data.Position, glm::vec3(camera.Target - origin));
			data.ProjectionKind = camera.Projection;
			data.VerticalFov = camera.VerticalFov;
			data.OrthographicSize = camera.OrthographicSize;
			data.NearClip = camera.NearClip;
			data.FarClip = camera.FarClip;
			data.Projection = ComputeReverseZProjection(data.ProjectionKind, data.VerticalFov, data.OrthographicSize, data.NearClip, data.FarClip,
				width, height);
			data.ViewportWidth = width;
			data.ViewportHeight = height;
			data.ClearColor = camera.ClearColor;
			data.ClearToSkybox = false;
			data.Entity = UUID();
			return data;
		}

		static void AddLight(RenderSnapshot& snapshot, LightData light, const glm::mat4& world, UUID entity)
		{
			light.Position = glm::vec3(world[3]);
			light.Direction = GetLightDirection(world);
			light.Entity = entity;
			snapshot.Lights.push_back(light);
		}

		// M26 (C26.1, R-GI-PROBE; Docs/Decisions/0037-m26-contract.md decision 16; stream Q-B): the irradiance volume and the
		// reflection probe of `entity` (`id`) whose Data is set, at the rendered world matrix `getWorld` gives.
		template<typename GetWorld>
		static void AddProbeItems(ConstEntity entity, UUID id, const GetWorld& getWorld, RenderSnapshot& snapshot)
		{
			if (const IrradianceVolumeComponent* volume = entity.TryGetComponent<IrradianceVolumeComponent>(); volume != nullptr && volume->Data.IsValid())
			{
				snapshot.IrradianceVolumes.push_back(IrradianceVolumeItem{
					.World = getWorld(),
					.Size = volume->Size,
					.Data = volume->Data.GetHandle(),
					.Intensity = volume->Intensity,
					.BlendDistance = volume->BlendDistance,
					.Entity = id,
				});
			}
			if (const ReflectionProbeComponent* probe = entity.TryGetComponent<ReflectionProbeComponent>(); probe != nullptr && probe->Data.IsValid())
			{
				snapshot.ReflectionProbes.push_back(ReflectionProbeItem{
					.World = getWorld(),
					.Size = probe->Size,
					.Data = probe->Data.GetHandle(),
					.BoxProjection = probe->BoxProjection,
					.Intensity = probe->Intensity,
					.BlendDistance = probe->BlendDistance,
					.Entity = id,
				});
			}
		}

		// M26 (C26.1, C-TERR; Docs/Decisions/0037-m26-contract.md decision 22; stream T-C): the drawing of `terrain` (whose
		// Heightfield is set) at the rendered world matrix `world`, with its first MaxTerrainLayers layers; its PickId is
		// assigned after the canonical loop (AssignTerrainPickIds).
		static TerrainItem MakeTerrainItem(const TerrainComponent& terrain, const glm::mat4& world, UUID id)
		{
			TerrainItem item;
			item.World = world;
			item.Heightfield = terrain.Heightfield.GetHandle();
			item.Size = terrain.Size;
			item.HeightScale = terrain.HeightScale;
			const size_t layerCount = std::min<size_t>(terrain.Layers.size(), MaxTerrainLayers);
			item.Layers.reserve(layerCount);
			for (size_t index = 0; index < layerCount; ++index)
			{
				const TerrainLayer& layer = terrain.Layers[index];
				item.Layers.push_back(TerrainLayerItem{
					.BaseColorMap = layer.BaseColorMap.GetHandle(),
					.NormalMap = layer.NormalMap.GetHandle(),
					.Tint = layer.Tint,
					.Tiling = layer.Tiling,
					.Roughness = layer.Roughness,
					.Metallic = layer.Metallic,
					.Triplanar = layer.Triplanar,
				});
			}
			item.SplatMap = terrain.SplatMap.GetHandle();
			item.ReceiveShadows = terrain.ReceiveShadows;
			item.LodBias = terrain.LodBias;
			item.Entity = id;
			item.CastShadows = terrain.CastShadows;
			item.SplatMap2 = terrain.SplatMap2.GetHandle();
			item.ShadowLodOffset = terrain.ShadowLodOffset;
			item.TriplanarSlope = terrain.TriplanarSlope;
			return item;
		}

		// M26 (decision 22): each terrain's PickId after the meshes' (RenderSnapshot::Terrains): its entity's entry when its
		// MeshRenderer made one, so the table never lists an entity twice, else a new entry appended in the terrains' order
		// (M43: also for an entity whose mesh is a static item, which makes no entry).
		static void AssignTerrainPickIds(RenderSnapshot& snapshot)
		{
			for (TerrainItem& terrain : snapshot.Terrains)
			{
				const auto found = std::find(snapshot.PickTable.begin(), snapshot.PickTable.end(), terrain.Entity);
				if (found == snapshot.PickTable.end())
				{
					snapshot.PickTable.push_back(terrain.Entity);
					terrain.PickId = static_cast<uint32_t>(snapshot.PickTable.size());
				}
				else
					terrain.PickId = static_cast<uint32_t>(found - snapshot.PickTable.begin()) + 1;
			}
		}

		// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3): appends the live, effectively enabled holders of T.
		template<typename T>
		static void AppendHolders(const entt::registry& registry, std::vector<entt::entity>& entities)
		{
			for (const entt::entity entity : registry.view<T>(entt::exclude<PendingDestroyTag, HierarchyDisabledTag>))
				entities.push_back(entity);
		}

		// M43: the entities ExtractRenderSnapshot's per-entity pass visits, in canonical order (§5.1), each once: the live,
		// effectively enabled holders of every component the pass reads, as each component's view sorted by canonical key
		// (Scene::CollectCanonical's way, over the union), except an entity whose MeshRenderer the scene's static cache
		// `cache` (null without one) holds as an item and that holds nothing else the pass reads. Every entity the
		// whole-scene walk drew or lit from is among them, in the walk's order, so a scene without Static extracts as before,
		// and a static entity costs a view entry and one cache lookup, never a visit.
		static void CollectExtractedEntities(const Scene& scene, const RenderStaticCache* cache, std::vector<entt::entity>& entities)
		{
			const entt::registry& registry = scene.GetRegistry();
			entities.clear();
			for (const entt::entity entity : registry.view<MeshRendererComponent>(entt::exclude<PendingDestroyTag, HierarchyDisabledTag>))
			{
				if (cache == nullptr || !cache->HoldsItem(entity))
					entities.push_back(entity);
			}
			// The other drawn and lit components of the pass below, M47's Water after the terrains.
			AppendHolders<DirectionalLightComponent>(registry, entities);
			AppendHolders<PointLightComponent>(registry, entities);
			AppendHolders<SpotLightComponent>(registry, entities);
			AppendHolders<TextComponent>(registry, entities);
			AppendHolders<EnvironmentComponent>(registry, entities);
			AppendHolders<PostProcessComponent>(registry, entities);
			AppendHolders<FogComponent>(registry, entities);
			AppendHolders<SpriteRendererComponent>(registry, entities);
			AppendHolders<Light2DComponent>(registry, entities);
			AppendHolders<TilemapRendererComponent>(registry, entities);
			AppendHolders<ParticleEmitterComponent>(registry, entities);
			AppendHolders<IrradianceVolumeComponent>(registry, entities);
			AppendHolders<ReflectionProbeComponent>(registry, entities);
			AppendHolders<PlanarReflectionComponent>(registry, entities);
			AppendHolders<TerrainComponent>(registry, entities);
			AppendHolders<WaterComponent>(registry, entities);
			AppendHolders<RopeRendererComponent>(registry, entities); // M70
			std::ranges::sort(entities);
			entities.erase(std::unique(entities.begin(), entities.end()), entities.end());
			scene.SortCanonical(entities);
		}

		// M47 (Docs/Decisions/0065-m47-water.md decision 3): the drawing of `water` at the rendered world matrix `world` and the
		// view's `time`: its waves resolved at its WaveScale (Physics/WaterWaves.h: ResolveWaterSurface, so the drawn surface
		// is the one the queries sample) with their phases at `time`, its detail drift at `time` wrapped (WrapWaterDetailDrift), and its
		// look; its PickId is assigned after the canonical loop (AssignWaterPickIds).
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3C): its waves resolved at its absolute rendered matrix
		// `world` as before M68, the item at `relativeWorld`, the same matrix in render space.
		static WaterItem MakeWaterItem(const WaterComponent& water, const glm::mat4& world, const glm::mat4& relativeWorld, UUID id, double time)
		{
			const ResolvedWater resolved = ResolveWater(water, world, id);
			const std::array<double, MaxWaterSurfaceWaves> phases = ComputeWaterWavePhases(resolved.Surface, time);
			WaterItem item;
			item.World = relativeWorld;
			item.Shape = water.Shape == WaterShape::Rectangle ? RenderWaterShape::Rectangle : RenderWaterShape::Ocean;
			item.Size = water.Size;
			item.Depth = water.Depth;
			item.Headroom = water.Headroom;
			item.WaveCount = resolved.Surface.WaveCount;
			for (uint32_t index = 0; index < item.WaveCount; ++index)
			{
				const WaterSurfaceWave& wave = resolved.Surface.Waves[index];
				item.Waves[index] = WaterWaveItem{
					.Direction = glm::vec2(wave.Direction),
					.WaveNumber = static_cast<float>(wave.WaveNumber),
					.Amplitude = static_cast<float>(wave.Amplitude),
					.Steepness = static_cast<float>(wave.Steepness),
					.Phase = static_cast<float>(phases[index]),
				};
			}
			item.ShallowColor = water.ShallowColor;
			item.DeepColor = water.DeepColor;
			item.Clarity = water.Clarity;
			item.Roughness = water.Roughness;
			item.RefractionStrength = water.RefractionStrength;
			item.FoamAmount = water.FoamAmount;
			item.ShoreFoamDepth = water.ShoreFoamDepth;
			item.DetailNormalStrength = water.DetailNormalStrength;
			item.DetailScale = water.DetailScale;
			// The drift wrapped in double, so the offset keeps its precision at any time; M68: on the detail layers' common period.
			item.DetailOffset = glm::vec2(WrapWaterDetailDrift(water.DetailDrift.x, water.DetailScale, time), WrapWaterDetailDrift(water.DetailDrift.y, water.DetailScale, time));
			item.UnderwaterColor = water.UnderwaterColor;
			item.UnderwaterVisibility = water.UnderwaterVisibility;
			item.NormalMap = water.NormalMap.GetHandle();
			item.FoamTexture = water.FoamTexture.GetHandle();
			item.Entity = id;
			return item;
		}

		// M49 (decision 3E): one FoliageItem per effectively enabled Foliage with Instances, in canonical order, at its entity's
		// rendered world matrix: its layers' look and distance, never its placement rules or colliders. M52, at its
		// merge (the LayerMask rule, ADR 0060 decision 2): with its entity's render layer, resolved only in a scene
		// that holds a RenderLayer (Default otherwise), as the other items' are.
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3C): the item's World relative to its Cell, the
		// StaticCellSize cell of the precise rendered translation, so it does not change with the snapshot's Origin.
		static void AppendFoliageItems(const Scene& scene, const RenderExtractionRequest& request, RenderSnapshot& snapshot)
		{
			if (scene.GetRegistry().view<FoliageComponent>().empty())
				return;
			const bool layered = HasRenderLayers(scene);
			const bool decaled = HasDecals(scene); // M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3D)
			std::vector<entt::entity> holders;
			scene.CollectCanonical<FoliageComponent>(holders);
			for (const entt::entity handle : holders)
			{
				const ConstEntity entity(handle, &scene);
				const FoliageComponent& foliage = entity.GetComponent<FoliageComponent>();
				if (!IsEffectivelyEnabled(entity) || !foliage.Instances.IsValid())
					continue;
				const RenderedPose pose = ComputeRenderedPose(entity, request.Alpha);
				const glm::ivec3 cell = ComputeStaticCell(pose.Translation);
				FoliageItem item{ .Entity = entity.GetUUID(), .Instances = foliage.Instances.GetHandle(), .World = ToRelativeMatrix(pose, glm::dvec3(cell) * static_cast<double>(StaticCellSize)), .Layers = {} };
				item.Cell = cell;
				item.Layers.reserve(foliage.Layers.size());
				for (const FoliageLayer& layer : foliage.Layers)
				{
					FoliageLayerItem drawn{ .Mesh = layer.Mesh.GetHandle(), .Materials = {}, .CastShadows = layer.CastShadows, .ReceiveShadows = layer.ReceiveShadows, .Distance = MeshDrawDistance{ .CullDistance = layer.CullDistance, .LodBias = layer.LodBias, .ShadowLodOffset = layer.ShadowLodOffset, .FadeWidth = layer.FadeWidth } };
					drawn.Materials.reserve(layer.Materials.size());
					for (const TypedAssetHandle<AssetType::Material>& material : layer.Materials)
						drawn.Materials.push_back(material.GetHandle());
					item.Layers.push_back(std::move(drawn));
				}
				item.LayerMask = layered ? ResolveRenderLayerMask(entity, request.RenderLayers) : DefaultRenderLayerMask;
				item.ReceiveDecals = !decaled || ResolveReceiveDecals(entity); // M59
				snapshot.Foliage.push_back(std::move(item));
			}
		}

		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3D): the decal items, every effectively enabled Decal with a
		// Material in canonical order, then every effectively enabled DecalSet's live placements oldest first, in canonical order
		// of their entities, at the request's alpha (a Decal's rendered matrix) and SimulationTime (a placement's fades).
		// M68 (decision 3C): in the render space of snapshot.Origin, a placement's float world position less it, rounded once.
		static void AppendDecalItems(const Scene& scene, const RenderExtractionRequest& request, RenderSnapshot& snapshot)
		{
			if (!HasDecals(scene))
				return;
			const glm::dvec3 origin = snapshot.Origin;
			const bool layered = HasRenderLayers(scene);
			const auto affect = [](const auto& component)
			{
				DecalAffect bits = DecalAffect::None;
				if (component.AffectBaseColor)
					bits |= DecalAffect::BaseColor;
				if (component.AffectNormal)
					bits |= DecalAffect::Normal;
				if (component.AffectRoughness)
					bits |= DecalAffect::Roughness;
				if (component.AffectEmissive)
					bits |= DecalAffect::Emissive;
				return static_cast<uint32_t>(bits);
			};
			std::vector<entt::entity> holders;
			scene.CollectCanonical<DecalComponent>(holders);
			for (const entt::entity handle : holders)
			{
				const ConstEntity entity(handle, &scene);
				const DecalComponent& decal = entity.GetComponent<DecalComponent>();
				if (!IsEffectivelyEnabled(entity) || !decal.Material.IsValid())
					continue;
				snapshot.Decals.push_back(DecalItem{
					.World = glm::scale(ComputeRenderedRelativeMatrix(entity, request.Alpha, origin), decal.Size),
					.Material = decal.Material.GetHandle(),
					.Opacity = decal.Opacity,
					.AngleFadeStart = decal.AngleFadeStart,
					.AngleFadeEnd = decal.AngleFadeEnd,
					.FadeDistanceStart = decal.FadeDistanceStart,
					.FadeDistanceEnd = decal.FadeDistanceEnd,
					.SortOrder = decal.SortOrder,
					.Affect = affect(decal),
					.Entity = entity.GetUUID(),
					.Serial = 0,
					.LayerMask = layered ? ResolveRenderLayerMask(entity, request.RenderLayers) : DefaultRenderLayerMask,
				});
			}
			scene.CollectCanonical<DecalSetComponent>(holders);
			for (const entt::entity handle : holders)
			{
				const ConstEntity entity(handle, &scene);
				const DecalSetComponent& set = entity.GetComponent<DecalSetComponent>();
				const DecalSetStateComponent* state = entity.TryGetComponent<DecalSetStateComponent>();
				if (state == nullptr || !IsEffectivelyEnabled(entity) || !set.Material.IsValid())
					continue;
				const uint32_t layer = layered ? ResolveRenderLayerMask(entity, request.RenderLayers) : DefaultRenderLayerMask;
				const uint32_t bits = affect(set);
				const uint32_t held = std::min(static_cast<uint32_t>(state->Ring.size()), set.Capacity);
				ForEachDecalPlacement(*state, set.Capacity, [&](const DecalPlacement& placement, uint32_t rank)
				{
					const std::optional<float> opacity = ComputeDecalOpacity(set, placement, request.SimulationTime, rank, held);
					if (!opacity.has_value())
						return;
					snapshot.Decals.push_back(DecalItem{
						.World = glm::scale(glm::translate(glm::mat4(1.0f), ToRenderSpace(placement.Position, origin)) * glm::mat4_cast(placement.Rotation), placement.Size),
						.Material = set.Material.GetHandle(),
						.Opacity = *opacity,
						.AngleFadeStart = set.AngleFadeStart,
						.AngleFadeEnd = set.AngleFadeEnd,
						.FadeDistanceStart = set.FadeDistanceStart,
						.FadeDistanceEnd = set.FadeDistanceEnd,
						.SortOrder = set.SortOrder,
						.Affect = bits,
						.Entity = entity.GetUUID(),
						.Serial = placement.Serial,
						.LayerMask = layer,
					});
				});
			}
		}

		// M59 (decision 3D): the trail items, every effectively enabled Trail with a recorded point, in canonical order: while
		// it is Emitting a head at its entity's rendered position, then its points newest first, each with its distance from the
		// head along the trail and its width and colour at its age over Lifetime (the head's 0; ages at the request's
		// SimulationTime) or at its distance over the trail's length (CurveAxis). A trail that is not Emitting keeps its points
		// without a head. The W59.1 review's finding 1: the head lies between the poses of the trail's last two ticks at an
		// alpha below 1, so the points recorded at its last tick (at the newer pose, ahead of the head) are left out then.
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3I): in the render space of snapshot.Origin: the head
		// from the entity's rendered pose, the points, relative to the trail's Anchor, as (Anchor - Origin) + position in double.
		static void AppendTrailItems(const Scene& scene, const RenderExtractionRequest& request, RenderSnapshot& snapshot)
		{
			if (scene.GetRegistry().view<TrailStateComponent>().empty())
				return;
			const glm::dvec3 origin = snapshot.Origin;
			const bool layered = HasRenderLayers(scene);
			std::vector<entt::entity> holders;
			std::vector<double> ages;
			scene.CollectCanonical<TrailComponent>(holders);
			for (const entt::entity handle : holders)
			{
				const ConstEntity entity(handle, &scene);
				const TrailStateComponent* state = entity.TryGetComponent<TrailStateComponent>();
				if (state == nullptr || state->Points.empty() || !IsEffectivelyEnabled(entity))
					continue;
				const TrailComponent& trail = entity.GetComponent<TrailComponent>();
				const auto first = static_cast<uint32_t>(snapshot.TrailPoints.size());
				// The positions head first, each with its distance from the head along the trail and its age.
				double distance = 0.0;
				ages.clear();
				const auto append = [&snapshot, &distance, &ages, first](const glm::vec3& position, double age)
				{
					if (snapshot.TrailPoints.size() > first)
						distance += glm::length(glm::dvec3(position) - glm::dvec3(snapshot.TrailPoints.back().Position));
					snapshot.TrailPoints.push_back(TrailPointItem{ .Position = position, .Width = 0.0f, .Color = glm::vec4(1.0f), .Distance = static_cast<float>(distance) });
					ages.push_back(age);
				};
				const bool ahead = trail.Emitting && request.Alpha < 1.0f && state->LastTick.has_value();
				if (trail.Emitting)
					append(glm::vec3(ComputeRenderedTranslation(entity, request.Alpha) - origin), 0.0);
				const glm::dvec3 toRender = state->Anchor - origin;
				for (auto point = state->Points.rbegin(); point != state->Points.rend(); ++point)
				{
					if (ahead && point->Tick >= *state->LastTick)
						continue;
					append(glm::vec3(toRender + glm::dvec3(point->Position)), std::max(request.SimulationTime - point->Time, 0.0));
				}
				const auto count = static_cast<uint32_t>(snapshot.TrailPoints.size()) - first;
				// The width and colour of each, by its age over Lifetime or its distance over the trail's length.
				const float length = snapshot.TrailPoints.back().Distance;
				for (uint32_t index = 0; index < count; ++index)
				{
					TrailPointItem& point = snapshot.TrailPoints[first + index];
					const float at = trail.CurveAxis == TrailCurveAxis::Age ? static_cast<float>(ages[index] / static_cast<double>(trail.Lifetime))
																			: (length > 0.0f ? point.Distance / length : 0.0f);
					point.Width = EvaluateTrailWidth(trail, at);
					point.Color = EvaluateTrailColor(trail, at);
				}
				const glm::dvec3 normal(trail.SurfaceNormal);
				const double normalLength = glm::length(normal);
				snapshot.Trails.push_back(TrailItem{
					.Entity = entity.GetUUID(),
					.First = first,
					.Count = count,
					.Texture = trail.Texture.GetHandle(),
					.Blend = trail.Blend == ParticleBlend::Additive ? RenderParticleBlend::Additive : RenderParticleBlend::Alpha,
					.Alignment = trail.Alignment == TrailAlignment::Surface ? RenderTrailAlignment::Surface : RenderTrailAlignment::Camera,
					.SurfaceNormal = normalLength > 0.0 ? glm::vec3(normal / normalLength) : glm::vec3(0.0f, 1.0f, 0.0f),
					.TextureMode = trail.TextureMode == TrailTextureMode::Tile ? RenderTrailTextureMode::Tile : RenderTrailTextureMode::Stretch,
					.TileLength = trail.TileLength,
					.LayerMask = layered ? ResolveRenderLayerMask(entity, request.RenderLayers) : DefaultRenderLayerMask,
				});
			}
		}

		// M47 (decision 3): each water's PickId after the terrains' (RenderSnapshot::Waters), by AssignTerrainPickIds' rule.
		static void AssignWaterPickIds(RenderSnapshot& snapshot)
		{
			for (WaterItem& water : snapshot.Waters)
			{
				const auto found = std::find(snapshot.PickTable.begin(), snapshot.PickTable.end(), water.Entity);
				if (found == snapshot.PickTable.end())
				{
					snapshot.PickTable.push_back(water.Entity);
					water.PickId = static_cast<uint32_t>(snapshot.PickTable.size());
				}
				else
					water.PickId = static_cast<uint32_t>(found - snapshot.PickTable.begin()) + 1;
			}
		}

		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3B): whether `origin` is a render origin, a finite
		// multiple of RenderOriginGrid on every axis.
		static bool IsRenderOrigin(const glm::dvec3& origin)
		{
			for (glm::length_t axis = 0; axis < 3; ++axis)
			{
				const double cells = origin[axis] / RenderOriginGrid;
				if (!std::isfinite(origin[axis]) || cells != std::floor(cells))
					return false;
			}
			return true;
		}

		// M68 (decision 3B): the view's render origin: the request's Origin when it sets one (a bake, a test), else
		// SelectRenderOrigin of the camera's rendered absolute translation in double (the primary or named entity camera's,
		// ComputeRenderedTranslation; an explicit camera's Position) and the view's last origin (PreviousOrigin), which it keeps
		// while the camera stays within reach of it. A view without a camera (no primary one, an entity that is not a camera)
		// or whose camera is not finite keeps its last origin, or takes 0.
		static glm::dvec3 ChooseRenderOrigin(const Scene& scene, const RenderExtractionRequest& request)
		{
			if (request.Origin.has_value())
				return *request.Origin;
			std::optional<glm::dvec3> camera;
			switch (request.Camera)
			{
				case RenderCameraSource::Primary:
					if (const ConstEntity entity = FindPrimaryCamera(scene); entity.IsValid())
						camera = ComputeRenderedTranslation(entity, request.Alpha);
					break;
				case RenderCameraSource::Entity:
					if (const ConstEntity entity = scene.FindEntityByID(request.CameraEntity); entity.IsValid() && entity.HasComponent<CameraComponent>())
						camera = ComputeRenderedTranslation(entity, request.Alpha);
					break;
				case RenderCameraSource::Explicit:
					camera = request.ExplicitCamera.Position;
					break;
			}
			if (!camera.has_value() || !std::isfinite(camera->x) || !std::isfinite(camera->y) || !std::isfinite(camera->z))
				return request.PreviousOrigin.value_or(glm::dvec3(0.0));
			return SelectRenderOrigin(*camera, request.PreviousOrigin);
		}

		// The camera of `request` in `snapshot`. Errors: those of ExtractRenderSnapshot for Entity and Explicit requests.
		static Status ExtractCamera(const Scene& scene, const RenderExtractionRequest& request, RenderSnapshot& snapshot)
		{
			snapshot.Camera.ViewportWidth = request.Width;
			snapshot.Camera.ViewportHeight = request.Height;
			switch (request.Camera)
			{
				case RenderCameraSource::Primary:
				{
					const ConstEntity camera = FindPrimaryCamera(scene);
					if (!camera.IsValid())
						return {}; // a game view without a primary camera: no camera, the default clear colour
					snapshot.Camera = MakeEntityCameraData(camera, camera.GetComponent<CameraComponent>(), ComputeRenderedPose(camera, request.Alpha), snapshot.Origin,
						request.Width, request.Height, snapshot.Output);
					snapshot.Camera.LayerMask = ComputeCameraLayerMask(camera, request.RenderLayers); // M52
					snapshot.Camera.Lens = MakeRenderLens(camera);                                    // M60
					snapshot.HasCamera = true;
					return {};
				}
				case RenderCameraSource::Entity:
				{
					const ConstEntity camera = scene.FindEntityByID(request.CameraEntity);
					if (!camera.IsValid())
						return MakeError(ErrorCode::NotFound, "no entity of the scene has the id {}", request.CameraEntity);
					const CameraComponent* component = camera.TryGetComponent<CameraComponent>();
					if (component == nullptr)
					{
						return std::unexpected(Error(ErrorCode::InvalidArgument,
							std::format("entity {} '{}' has no Camera component, so it cannot render a view", request.CameraEntity, camera.GetName()))
								.WithHint("add a Camera component to it, or name a camera entity"));
					}
					snapshot.Camera = MakeEntityCameraData(camera, *component, ComputeRenderedPose(camera, request.Alpha), snapshot.Origin, request.Width,
						request.Height, snapshot.Output);
					snapshot.Camera.LayerMask = ComputeCameraLayerMask(camera, request.RenderLayers); // M52
					snapshot.Camera.Lens = MakeRenderLens(camera);                                    // M60
					snapshot.HasCamera = true;
					return {};
				}
				case RenderCameraSource::Explicit:
				{
					const ExplicitRenderCamera& camera = request.ExplicitCamera;
					if (camera.Target == camera.Position)
					{
						return MakeError(ErrorCode::InvalidArgument, "an explicit camera must look at a target other than its position ({}, {}, {})",
							camera.Position.x, camera.Position.y, camera.Position.z);
					}
					snapshot.Camera = MakeExplicitCameraData(camera, snapshot.Origin, request.Width, request.Height);
					snapshot.Camera.LayerMask = camera.LayerMask; // M52
					snapshot.HasCamera = true;
					return {};
				}
			}
			return MakeError(ErrorCode::InvalidArgument, "unknown camera source {}", std::to_underlying(request.Camera));
		}

		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3D): the World canvases' render layers, in a
		// scene that holds a RenderLayer (their DefaultRenderLayerMask otherwise).
		static void ResolveWorldCanvasLayers(const Scene& scene, const RenderExtractionRequest& request, UiDrawList& ui)
		{
			for (UiWorldCanvas& canvas : ui.WorldCanvases)
			{
				if (const ConstEntity entity = scene.FindEntityByID(canvas.Canvas); entity.IsValid())
					canvas.LayerMask = ResolveRenderLayerMask(entity, request.RenderLayers);
			}
		}

		// ExtractRenderSnapshot's extraction; without `textureViews`, a far texture view's own snapshot (ExtractTextureViews),
		// which lists no texture view of its own.
		static Result<RenderSnapshot> ExtractSnapshot(const Scene& scene, const RenderExtractionRequest& request, std::pmr::memory_resource* resource,
			bool textureViews);

		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3J): whether a texture view's camera at `camera`
		// (absolute, in double) lies farther than RenderTextureViewOwnOriginDistance from its parent's `origin` on any axis; never
		// for a camera that is not finite (whose view the renderer refuses).
		static bool IsFarTextureView(const glm::dvec3& camera, const glm::dvec3& origin)
		{
			if (!std::isfinite(camera.x) || !std::isfinite(camera.y) || !std::isfinite(camera.z))
				return false;
			for (glm::length_t axis = 0; axis < 3; ++axis)
			{
				if (std::abs(camera[axis] - origin[axis]) > RenderTextureViewOwnOriginDistance)
					return true;
			}
			return false;
		}

		// M52 (decision 3D): RenderSnapshot::TextureViews from the drawn raw images (ExtractRenderSnapshot's M52 paragraph), and
		// each such raw image's UiDrawItem::TextureView. M68 (decision 3J): a view whose camera is far from the snapshot's
		// origin (IsFarTextureView) gets a snapshot of its own (TextureViewItem::Snapshot): the request's extraction from that
		// camera at its target's size, without Screen UI or texture views, at the camera's own render origin, SelectRenderOrigin
		// without a previous origin (a pure function of the camera, since the extraction keeps no view's state; the slot that
		// renders it rebases its history across a move, rule 5), allocated from the default memory resource (it may outlive the
		// request's arena). Errors: those of that extraction.
		static Status ExtractTextureViews(const Scene& scene, const RenderExtractionRequest& request, RenderSnapshot& snapshot)
		{
			UiDrawList& ui = snapshot.Ui;
			std::vector<std::pair<size_t, entt::entity>> shown; // a raw image's item and the target camera it names
			std::vector<entt::entity> cameras;
			for (size_t index = 0; index < ui.Items.size(); ++index)
			{
				const UiDrawItem& item = ui.Items[index];
				// M60 (decision 3D): a raw image showing a presentation image draws it in place of its camera's view.
				if (item.Kind != UiDrawKind::RawImage || item.PresentationImage != nullptr)
					continue;
				if (item.WorldCanvas != UiScreenCanvas
					&& (item.WorldCanvas >= ui.WorldCanvases.size() || (ui.WorldCanvases[item.WorldCanvas].LayerMask & snapshot.Camera.LayerMask) == 0))
					continue;
				const ConstEntity element = scene.FindEntityByID(item.Entity);
				const UiRawImageComponent* image = element.IsValid() ? element.TryGetComponent<UiRawImageComponent>() : nullptr;
				if (image == nullptr || !image->Camera.IsValid())
					continue;
				const ConstEntity camera = scene.FindEntityByID(image->Camera);
				if (!camera.IsValid() || !IsEffectivelyEnabled(camera) || !camera.HasComponent<CameraComponent>() || !camera.HasComponent<CameraTargetComponent>())
					continue;
				shown.emplace_back(index, camera.GetHandle());
				cameras.push_back(camera.GetHandle());
			}
			if (cameras.empty())
				return {};
			std::ranges::sort(cameras);
			cameras.erase(std::unique(cameras.begin(), cameras.end()), cameras.end());
			scene.SortCanonical(cameras);
			snapshot.TextureViews.reserve(cameras.size());
			for (const entt::entity handle : cameras)
			{
				const ConstEntity camera(handle, &scene);
				const CameraTargetComponent& target = camera.GetComponent<CameraTargetComponent>();
				const RenderedPose pose = ComputeRenderedPose(camera, request.Alpha);
				Ref<const RenderSnapshot> own;
				if (IsFarTextureView(pose.Translation, snapshot.Origin))
				{
					RenderExtractionRequest ownRequest = request;
					ownRequest.Camera = RenderCameraSource::Entity;
					ownRequest.CameraEntity = camera.GetUUID();
					ownRequest.Width = std::max(target.Width, 1u);
					ownRequest.Height = std::max(target.Height, 1u);
					ownRequest.ScreenUi = false;
					ownRequest.PreviousOrigin.reset();
					ownRequest.Origin = SelectRenderOrigin(pose.Translation, std::nullopt);
					ENGINE_TRY_ASSIGN(RenderSnapshot extracted, ExtractSnapshot(scene, ownRequest, std::pmr::get_default_resource(), false));
					own = CreateRef<RenderSnapshot>(std::move(extracted));
				}
				RenderOutputSettings unused;
				TextureViewItem view{
					.Camera = MakeEntityCameraData(camera, camera.GetComponent<CameraComponent>(), pose, own != nullptr ? own->Origin : snapshot.Origin, target.Width,
						target.Height, unused, false),
					.Width = target.Width,
					.Height = target.Height,
					.UpdateInterval = target.UpdateInterval,
					.Path = target.Path == CameraTargetPath::Full ? RenderTextureViewPath::Full : RenderTextureViewPath::Simple,
				};
				view.Camera.LayerMask = ComputeCameraLayerMask(camera, request.RenderLayers);
				view.Camera.Lens = MakeRenderLens(camera); // M60 (decision 3E): the view's renderer applies it on the Full path only
				view.Snapshot = std::move(own);            // M68
				snapshot.TextureViews.push_back(std::move(view));
			}
			for (const auto& [index, handle] : shown)
			{
				const auto found = std::ranges::find(cameras, handle);
				ui.Items[index].TextureView = static_cast<uint32_t>(found - cameras.begin());
			}
			return {};
		}

	}

	ConstEntity FindPrimaryCamera(const Scene& scene)
	{
		// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3): the Camera view in canonical order, collected at each call
		// (a handful of entities), so the first match is the whole-scene walk's and is never stale.
		std::vector<entt::entity> cameras;
		scene.CollectCanonical<CameraComponent>(cameras);
		for (const entt::entity handle : cameras)
		{
			const ConstEntity entity(handle, &scene);
			// M52 (decision 3D): a camera with a CameraTarget renders into a texture view, never the game view.
			if (Utils::IsEffectivelyEnabled(entity) && entity.GetComponent<CameraComponent>().Primary && !entity.HasComponent<CameraTargetComponent>())
				return entity;
		}
		return {};
	}

	RenderOutputSettings GetCameraOutputSettings(ConstEntity camera)
	{
		ENGINE_CORE_ASSERT(camera.IsValid(), "GetCameraOutputSettings needs a valid entity");
		const PixelPerfectCameraComponent* pixelPerfect = camera.TryGetComponent<PixelPerfectCameraComponent>();
		if (pixelPerfect == nullptr)
			return RenderOutputSettings{};
		// The view's Output depends on the component alone (PixelPerfectCamera.h), so the origin stands for any position.
		return ComputePixelPerfectView(*pixelPerfect, glm::vec3(0.0f)).Output;
	}

	RenderOutputMapping ComputeGameViewOutputMapping(const Scene& scene, glm::uvec2 viewSize)
	{
		const ConstEntity camera = FindPrimaryCamera(scene);
		return ComputeRenderOutputMapping(viewSize.x, viewSize.y, camera.IsValid() ? GetCameraOutputSettings(camera) : RenderOutputSettings{});
	}

	glm::mat4 ComputeRenderedWorldMatrix(ConstEntity entity, float alpha)
	{
		ENGINE_CORE_ASSERT(entity.IsValid(), "ComputeRenderedWorldMatrix needs a valid entity");
		ENGINE_CORE_ASSERT(alpha >= 0.0f && alpha <= 1.0f, "ComputeRenderedWorldMatrix needs an alpha in [0, 1], got {}", alpha);

		// M41 (Docs/Decisions/0058-m41-bone-attachments.md decision R): an attached subtree renders at its Animator's rendered
		// pose times its current pose relative to that Animator's entity, the skin's rule; at alpha 1 that is its current pose.
		if (alpha < 1.0f)
		{
			if (const ConstEntity animator = FindAttachedRenderAnimator(entity); animator.IsValid())
				return ComputeRenderedWorldMatrix(animator, alpha) * ComputeAttachedRelativeMatrix(animator, entity);
		}
		const glm::mat4 current = Utils::GetCurrentWorldMatrix(entity);
		const PreviousWorldTransformComponent* previous = Utils::FindInterpolationStart(entity);
		if (previous == nullptr || alpha >= 1.0f || previous->Matrix == current)
			return current;

		// The translation always interpolates (TransformSystem::GetRenderPosition's arithmetic).
		const glm::vec3 startTranslation(previous->Matrix[3]);
		const glm::vec3 currentTranslation(current[3]);
		const glm::vec3 translation = startTranslation + (currentTranslation - startTranslation) * alpha;

		// Rotation and scale interpolate when both poses decompose; otherwise the current ones are kept (GetRenderRotation's
		// fallback for a previous pose that does not decompose).
		const Result<TransformDecomposition> start = TransformSystem::DecomposeMatrix(previous->Matrix);
		const Result<TransformDecomposition> end = TransformSystem::DecomposeMatrix(current);
		if (!start.has_value() || !end.has_value())
		{
			glm::mat4 rendered = current;
			rendered[3] = glm::vec4(translation, 1.0f);
			return rendered;
		}
		const glm::quat rotation = alpha <= 0.0f ? start->Rotation : Utils::SlerpRotation(start->Rotation, end->Rotation, alpha);
		const glm::vec3 scale = start->Scale + (end->Scale - start->Scale) * alpha;
		return Utils::ComposeMatrix(translation, rotation, scale);
	}

	glm::mat4 ComputeRenderedRelativeMatrix(ConstEntity entity, float alpha, const glm::dvec3& origin)
	{
		ENGINE_CORE_ASSERT(entity.IsValid(), "ComputeRenderedRelativeMatrix needs a valid entity");
		ENGINE_CORE_ASSERT(alpha >= 0.0f && alpha <= 1.0f, "ComputeRenderedRelativeMatrix needs an alpha in [0, 1], got {}", alpha);
		return Utils::ToRelativeMatrix(Utils::ComputeRenderedPose(entity, alpha), origin);
	}

	glm::dvec3 ComputeRenderedTranslation(ConstEntity entity, float alpha)
	{
		ENGINE_CORE_ASSERT(entity.IsValid(), "ComputeRenderedTranslation needs a valid entity");
		ENGINE_CORE_ASSERT(alpha >= 0.0f && alpha <= 1.0f, "ComputeRenderedTranslation needs an alpha in [0, 1], got {}", alpha);
		return Utils::ComputeRenderedPose(entity, alpha).Translation;
	}

	MeshMaterialParameters ResolveMaterialParameters(const MaterialParametersComponent& component, double time)
	{
		// One offset component scrolled to `time` and wrapped into [0, 1).
		const auto scroll = [time](float offset, float speed)
		{
			const double value = static_cast<double>(offset) + static_cast<double>(speed) * time;
			const auto wrapped = static_cast<float>(value - std::floor(value));
			return wrapped < 1.0f ? wrapped : 0.0f;
		};
		MeshMaterialParameters result;
		result.Tint = component.Tint;
		result.Emissive = component.Emissive * component.EmissiveStrength;
		result.UVOffset = glm::vec2(scroll(component.UVOffset.x, component.UVScroll.x), scroll(component.UVOffset.y, component.UVScroll.y));
		result.DissolveAmount = component.DissolveAmount;
		if (component.DissolveAmount > 0.0f)
		{
			result.DissolveEdge = component.DissolveEdgeColor * component.DissolveEdgeStrength;
			result.DissolveEdgeWidth = component.DissolveEdgeWidth;
			result.DissolveNoiseScale = component.DissolveNoiseScale;
		}
		result.Opacity = component.Opacity;
		return result;
	}

	Result<RenderSnapshot> ExtractRenderSnapshot(const Scene& scene, const RenderExtractionRequest& request, std::pmr::memory_resource* resource)
	{
		ENGINE_PROFILE_SCOPE("ExtractRenderSnapshot");
		ENGINE_CORE_ASSERT(resource != nullptr, "ExtractRenderSnapshot needs a memory resource");
		return Utils::ExtractSnapshot(scene, request, resource, true);
	}

	Result<RenderSnapshot> Utils::ExtractSnapshot(const Scene& scene, const RenderExtractionRequest& request, std::pmr::memory_resource* resource, bool textureViews)
	{
		// M30 (Docs/Decisions/0045-m30-navigation.md decision 12): through Navigation, 1 << 7.
		constexpr uint32_t ValidFlags = (1u << 8) - 1u;
		if ((std::to_underlying(request.Flags) & ~ValidFlags) != 0)
			return MakeError(ErrorCode::InvalidArgument, "render extraction has unknown view flags");
		if (request.Annotations.Labels > RenderAnnotationLabels::Explicit
			|| (request.Annotations.Labels != RenderAnnotationLabels::Explicit && !request.Annotations.LabelEntities.empty()))
			return MakeError(ErrorCode::InvalidArgument, "render extraction has invalid annotation labels");
		const uint32_t shadowSize = request.Quality.ShadowMapSize;
		if (shadowSize < 256 || shadowSize > 8192 || (shadowSize & (shadowSize - 1)) != 0)
			return MakeError(ErrorCode::InvalidArgument, "shadow map size must be a power of two from 256 to 8192");
		if (!IsValidMaxShadedLights(request.Quality.MaxShadedLights))
			return MakeError(ErrorCode::InvalidArgument, "the shaded-light cap must be 256, 512, 1024 or 2048, got {}", request.Quality.MaxShadedLights);
		if (request.Width == 0 || request.Height == 0)
			return MakeError(ErrorCode::InvalidArgument, "a render extraction needs a view of at least 1x1 pixels, got {}x{}", request.Width, request.Height);
		if (!std::isfinite(request.Alpha) || request.Alpha < 0.0f || request.Alpha > 1.0f)
			return MakeError(ErrorCode::InvalidArgument, "a render extraction needs an interpolation alpha in [0, 1], got {}", request.Alpha);
		if (!std::isfinite(request.SimulationTime) || request.SimulationTime < 0.0)
			return MakeError(ErrorCode::InvalidArgument, "a render extraction needs a finite simulation time of at least 0 s, got {}", request.SimulationTime);
		// M68 (Docs/Decisions/0092-m68-camera-relative-rendering.md decision 3B): an origin is exact, a multiple of the grid.
		for (const std::optional<glm::dvec3>& origin : { request.PreviousOrigin, request.Origin })
		{
			if (origin.has_value() && !Utils::IsRenderOrigin(*origin))
			{
				return MakeError(ErrorCode::InvalidArgument, "a render origin must be a finite multiple of {} m on every axis, got ({}, {}, {})", RenderOriginGrid,
					origin->x, origin->y, origin->z);
			}
		}

		RenderSnapshot snapshot(resource != nullptr ? resource : std::pmr::get_default_resource());
		snapshot.Alpha = request.Alpha;
		snapshot.Flags = request.Flags;
		snapshot.Quality = request.Quality;
		snapshot.Annotations = request.Annotations;
		snapshot.SelectedEntities = request.SelectedEntities;
		const auto canonicalize = [&scene](std::vector<UUID>& ids)
		{
			std::erase_if(ids, [&scene](UUID id)
			{
				return !scene.FindEntityByID(id).IsValid();
			});
			std::ranges::sort(ids);
			ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
		};
		canonicalize(snapshot.SelectedEntities);
		canonicalize(snapshot.Annotations.LabelEntities);
		// M68 (decisions 3B and 3C): the render origin every position and matrix below is relative to, and the anchor of the
		// world-anchored patterns, which extraction sets to it.
		const glm::dvec3 origin = Utils::ChooseRenderOrigin(scene, request);
		snapshot.Origin = origin;
		snapshot.AnchorOrigin = origin;
		ENGINE_TRY(Utils::ExtractCamera(scene, request, snapshot));

		std::optional<RenderEnvironment> environment;
		std::optional<PostProcessSettings> post;
		std::optional<RenderFog> fog;
		// M64 (Docs/Decisions/0086-m64-volumetric-light.md decision 3B): the VolumetricFog of the Fog's entity, if it holds one.
		std::optional<RenderVolumetricFog> volumetricFog;
		// M21 (C21.2, Docs/Decisions/0032-m21-contract.md decision 24): the sprites' places in the one 2D draw order and the
		// tilemaps' canonical positions, from which the tilemaps are placed among the sprites below.
		std::vector<Utils::SpriteDrawKey> spriteKeys;
		std::vector<uint32_t> tilemapPositions;
		// M43 (Docs/Decisions/0061-m43-static-scenery.md decision 3): the scene's static set, brought up to date and shared by
		// every view, and the entities the pass below visits: the holders of what it draws or lights from, in canonical order
		// (CollectExtractedEntities), never the static set's. canonicalPosition counts the entities the pass visits: it rises
		// in canonical order as the whole-scene walk's count did, and the 2D draw order only compares positions.
		snapshot.StaticSet = scene.RefreshStaticSet(request.RenderLayers);
		const RenderStaticCache* staticCache = scene.GetStaticCache();
		std::vector<entt::entity> extracted;
		Utils::CollectExtractedEntities(scene, staticCache, extracted);
		uint32_t canonicalPosition = 0;
		bool ocean = false; // M47: whether the scene's first Ocean was extracted
		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3C): items resolve their entities' layers
		// only in a scene that holds a RenderLayer.
		const bool layered = HasRenderLayers(scene);
		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3D): meshes and terrains resolve whether they receive decals
		// only in a scene that holds a Decal or a DecalSet.
		const bool decaled = HasDecals(scene);
		const auto extractEntity = [&snapshot, &environment, &post, &fog, &volumetricFog, &request, &spriteKeys, &tilemapPositions, &canonicalPosition, staticCache, &ocean,
									   layered, decaled, &origin](ConstEntity entity)
		{
			if (!Utils::IsEffectivelyEnabled(entity))
				return;
			const uint32_t position = canonicalPosition++;
			const UUID id = entity.GetUUID();
			// The rendered matrix is computed once per entity, and only for entities that draw or light. M68 (decision 3C): in
			// render space, from the precise rendered translation less the origin.
			std::optional<glm::mat4> world;
			const auto getWorld = [&world, entity, &request, &origin]() -> const glm::mat4&
			{
				if (!world.has_value())
					world = ComputeRenderedRelativeMatrix(entity, request.Alpha, origin);
				return *world;
			};
			// M52: the entity's render layer, resolved once and only for entities that draw, beside the rendered matrix.
			std::optional<uint32_t> layer;
			const auto getLayer = [&layer, entity, &request, layered]() -> uint32_t
			{
				if (!layered)
					return DefaultRenderLayerMask;
				if (!layer.has_value())
					layer = ResolveRenderLayerMask(entity, request.RenderLayers);
				return *layer;
			};

			// M43: a MeshRenderer the static set holds is drawn from there.
			if (const MeshRendererComponent* renderer = entity.TryGetComponent<MeshRendererComponent>();
				renderer != nullptr && renderer->Visible && renderer->Mesh.IsValid() && (staticCache == nullptr || !staticCache->HoldsItem(entity.GetHandle())))
			{
				MeshDrawItem item;
				item.World = getWorld();
				item.Mesh = renderer->Mesh.GetHandle();
				item.Materials.reserve(renderer->Materials.size());
				for (const TypedAssetHandle<AssetType::Material>& material : renderer->Materials)
					item.Materials.push_back(material.GetHandle());
				item.CastShadows = renderer->CastShadows;
				item.ReceiveShadows = renderer->ReceiveShadows;
				item.Entity = id;
				if (const SkinnedMeshComponent* skinned = entity.TryGetComponent<SkinnedMeshComponent>())
					Utils::ExtractSkinnedItem(entity, *skinned, request.Alpha, origin, item);
				if (const MaterialParametersComponent* parameters = entity.TryGetComponent<MaterialParametersComponent>())
					item.Parameters = ResolveMaterialParameters(*parameters, request.SimulationTime);
				// M46 (decision 3C): the entity's RenderDistance, or its defaults.
				if (const RenderDistanceComponent* distance = entity.TryGetComponent<RenderDistanceComponent>())
				{
					item.Distance = MeshDrawDistance{ .CullDistance = distance->CullDistance, .LodBias = distance->LodBias, .ShadowLodOffset = distance->ShadowLodOffset, .FadeWidth = distance->FadeWidth };
				}
				item.LayerMask = getLayer();                                   // M52
				item.ReceiveDecals = !decaled || ResolveReceiveDecals(entity); // M59
				snapshot.PickTable.push_back(id);
				item.PickId = static_cast<uint32_t>(snapshot.PickTable.size());
				snapshot.Meshes.push_back(std::move(item));
			}
			// M70 (Docs/Decisions/0094-m70-ropes.md decision 3J): a RopeRenderer's tube, right after the entity's own mesh item.
			if (entity.HasComponent<RopeRendererComponent>())
				AppendRopeDrawItem(entity, request.Alpha, getLayer(), !decaled || ResolveReceiveDecals(entity), snapshot);
			if (const DirectionalLightComponent* light = entity.TryGetComponent<DirectionalLightComponent>())
			{
				Utils::AddLight(snapshot,
					LightData{
						.Type = RenderLightType::Directional,
						.Color = light->Color,
						.Intensity = light->Intensity,
						.LightAngle = light->LightAngle,
						.CastShadows = light->CastShadows,
						.ShadowDistance = light->ShadowDistance,
						.CascadeCount = light->CascadeCount,
						.CascadeSplitLambda = light->CascadeSplitLambda,
						.DepthBias = light->DepthBias,
						.NormalBias = light->NormalBias,
					},
					getWorld(), id);
			}
			if (const PointLightComponent* light = entity.TryGetComponent<PointLightComponent>())
			{
				Utils::AddLight(snapshot,
					LightData{
						.Type = RenderLightType::Point,
						.Color = light->Color,
						.Intensity = light->Intensity,
						.Range = light->Range,
						.SourceRadius = light->SourceRadius,
						.CastShadows = light->CastShadows,
					},
					getWorld(), id);
			}
			if (const SpotLightComponent* light = entity.TryGetComponent<SpotLightComponent>())
			{
				Utils::AddLight(snapshot,
					LightData{
						.Type = RenderLightType::Spot,
						.Color = light->Color,
						.Intensity = light->Intensity,
						.Range = light->Range,
						.InnerConeAngle = light->InnerConeAngle,
						.OuterConeAngle = light->OuterConeAngle,
						.SourceRadius = light->SourceRadius,
						.CastShadows = light->CastShadows,
					},
					getWorld(), id);
			}
			if (const TextComponent* text = entity.TryGetComponent<TextComponent>(); text != nullptr && !text->Text.empty())
			{
				snapshot.Texts.push_back(TextItem{
					.Text = text->Text,
					.Font = text->Font.GetHandle(),
					.Size = text->Size,
					.Color = text->Color,
					.Space = Utils::ToRenderTextSpace(text->Space),
					.Anchor = text->Anchor,
					.Pivot = text->Pivot,
					.Offset = text->Offset,
					.Alignment = Utils::ToRenderTextAlignment(text->Alignment),
					.Billboard = text->Billboard,
					.World = getWorld(),
					.Entity = id,
					.LayerMask = getLayer(), // M52
				});
			}
			if (const EnvironmentComponent* component = entity.TryGetComponent<EnvironmentComponent>(); component != nullptr && !environment.has_value())
			{
				environment = RenderEnvironment{
					.Environment = component->Environment.GetHandle(),
					.Intensity = component->Intensity,
					.Rotation = component->Rotation,
					.ShowSkybox = component->ShowSkybox,
					.SkyboxBlur = component->SkyboxBlur,
					.FallbackColor = component->FallbackColor,
				};
			}
			if (const PostProcessComponent* component = entity.TryGetComponent<PostProcessComponent>(); component != nullptr && !post.has_value())
				post = Utils::MakePostProcessSettings(*component);
			// M32 (Docs/Decisions/0047-m32-fog-ssr.md decision 4): the first effectively enabled Fog, as Environment and PostProcess.
			if (const FogComponent* component = entity.TryGetComponent<FogComponent>(); component != nullptr && !fog.has_value())
			{
				fog = RenderFog{
					.Enabled = true,
					.Color = component->Color,
					.AmbientTint = component->AmbientTint,
					.Density = component->Density,
					.StartDistance = component->StartDistance,
					.MaxOpacity = component->MaxOpacity,
					.HeightDensity = component->HeightDensity,
					.HeightFalloff = component->HeightFalloff,
					// M68 (decision 3C): in render space.
					.BaseHeight = static_cast<float>(static_cast<double>(component->BaseHeight) - origin.y),
					.SunGlow = component->SunGlow,
					.SunGlowExponent = component->SunGlowExponent,
					.FogSkybox = component->FogSkybox,
				};
				// M64 (decision 3B): one entity drives both, so the volume always lights the Fog the view takes.
				if (const VolumetricFogComponent* volume = entity.TryGetComponent<VolumetricFogComponent>(); volume != nullptr)
					volumetricFog = Utils::MakeRenderVolumetricFog(*volume);
			}
			// M21 (Docs/Decisions/0032-m21-contract.md decision 4): listed in canonical order, sorted into draw order below.
			if (const SpriteRendererComponent* sprite = entity.TryGetComponent<SpriteRendererComponent>())
			{
				snapshot.Sprites.push_back(Utils::MakeSpriteItem(*sprite, getWorld(), id, request.SortingLayers));
				snapshot.Sprites.back().LayerMask = getLayer(); // M52
				const SpriteItem& item = snapshot.Sprites.back();
				spriteKeys.push_back(Utils::SpriteDrawKey{ .SortingLayer = item.SortingLayer, .OrderInLayer = item.OrderInLayer, .Canonical = position });
			}
			// M21 (C21.2, Docs/Decisions/0032-m21-contract.md decision 22): in canonical order, the order the Lights2D pass adds
			// them in, at the rendered world position.
			if (const Light2DComponent* light = entity.TryGetComponent<Light2DComponent>())
			{
				snapshot.Lights2D.push_back(Light2DItem{
					.Type = light->Type == Light2DType::Global ? RenderLight2DType::Global : RenderLight2DType::Point,
					.Position = glm::vec3(getWorld()[3]),
					.Color = light->Color,
					.Intensity = light->Intensity,
					.Radius = light->Radius,
					.Falloff = light->Falloff,
					.Height = light->Height,
					.Entity = id,
				});
			}
			// M21 (C21.2, decision 24): listed in canonical order, placed among the sprites below.
			if (const TilemapRendererComponent* tilemap = entity.TryGetComponent<TilemapRendererComponent>(); tilemap != nullptr && tilemap->Tilemap.IsValid())
			{
				snapshot.Tilemaps.push_back(Utils::MakeTilemapItem(*tilemap, getWorld(), id, request.SortingLayers));
				snapshot.Tilemaps.back().LayerMask = getLayer(); // M52
				tilemapPositions.push_back(position);
			}
			// M26 (C26.1, C-PART; Docs/Decisions/0037-m26-contract.md decision 7): an emitter with a runtime state (a play scene's,
			// once its first Particles phase made it; an edit scene holds none, so its views draw no particles), in canonical
			// order. Only a Local emitter's particles and a Flat look's plane (M33) need its rendered matrix.
			if (const ParticleEmitterComponent* emitter = entity.TryGetComponent<ParticleEmitterComponent>(); emitter != nullptr)
			{
				if (const ParticleStateComponent* particles = entity.TryGetComponent<ParticleStateComponent>(); particles != nullptr)
				{
					const ParticleLookComponent* look = entity.TryGetComponent<ParticleLookComponent>();
					const bool posed = emitter->SimulationSpace == ParticleSimulationSpace::Local || (look != nullptr && look->Alignment == ParticleAlignment::Flat);
					const size_t emitters = snapshot.ParticleEmitters.size();
					Utils::AppendParticleItems(*emitter, look, *particles, posed ? getWorld() : glm::mat4(1.0f), request.Alpha, id, origin, snapshot);
					for (size_t index = emitters; index < snapshot.ParticleEmitters.size(); ++index)
						snapshot.ParticleEmitters[index].LayerMask = getLayer(); // M52
				}
			}
			// M26 (C26.1, R-GI-PROBE; Docs/Decisions/0037-m26-contract.md decision 16): the baked probes, in canonical order, in
			// every view (an edit scene's included: baked lighting shows while editing).
			Utils::AddProbeItems(entity, id, getWorld, snapshot);
			// M42 (Docs/Decisions/0059-m42-planar-reflections.md decision 3): a planar reflection whose entity draws a mesh, in
			// canonical order, in every view (an edit scene's included: a mirror shows while authoring), at the rendered pose its
			// mesh item draws at. M47 (W47.3): a Water entity's is the water's (below), whatever it draws.
			if (const PlanarReflectionComponent* reflection = entity.TryGetComponent<PlanarReflectionComponent>();
				reflection != nullptr && !entity.HasComponent<WaterComponent>())
			{
				const MeshRendererComponent* renderer = entity.TryGetComponent<MeshRendererComponent>();
				if (renderer != nullptr && renderer->Visible && renderer->Mesh.IsValid())
				{
					snapshot.PlanarReflections.push_back(PlanarReflectionItem{
						.World = getWorld(),
						.Normal = reflection->Normal,
						.Offset = reflection->Offset,
						.ResolutionScale = reflection->ResolutionScale,
						.Entity = id,
					});
				}
			}
			// M26 (C26.1, C-TERR; Docs/Decisions/0037-m26-contract.md decision 22): a terrain with a heightfield, in canonical
			// order, in every view (an edit scene's included: terrain is edited in the scene view).
			if (const TerrainComponent* terrain = entity.TryGetComponent<TerrainComponent>(); terrain != nullptr && terrain->Heightfield.IsValid())
			{
				snapshot.Terrains.push_back(Utils::MakeTerrainItem(*terrain, getWorld(), id));
				snapshot.Terrains.back().LayerMask = getLayer();                                   // M52
				snapshot.Terrains.back().ReceiveDecals = !decaled || ResolveReceiveDecals(entity); // M59
			}
			// M47 (Docs/Decisions/0065-m47-water.md decision 3): a water in canonical order, in every view (an edit scene's
			// included, at time 0), but an Ocean after the scene's first, which is neither drawn nor sampled (WATER_INVALID).
			if (const WaterComponent* water = entity.TryGetComponent<WaterComponent>(); water != nullptr && (water->Shape != WaterShape::Ocean || !ocean))
			{
				ocean = ocean || water->Shape == WaterShape::Ocean;
				snapshot.Waters.push_back(Utils::MakeWaterItem(*water, ComputeRenderedWorldMatrix(entity, request.Alpha), getWorld(), id, request.SimulationTime));
				snapshot.Waters.back().LayerMask = getLayer(); // M52
				// The planar opt-in (decision 3, W47.3): a PlanarReflection on a drawn water reflects in its base plane, level at
				// its rendered position (the water draws level whatever its entity's pitch or roll), Normal +Y and Offset 0: the
				// component's Normal and Offset are not read, its ResolutionScale is.
				if (const PlanarReflectionComponent* reflection = entity.TryGetComponent<PlanarReflectionComponent>(); reflection != nullptr)
				{
					glm::mat4 level(1.0f);
					level[3] = getWorld()[3];
					snapshot.PlanarReflections.push_back(PlanarReflectionItem{
						.World = level,
						.Normal = glm::vec3(0.0f, 1.0f, 0.0f),
						.Offset = 0.0f,
						.ResolutionScale = reflection->ResolutionScale,
						.Entity = id,
					});
				}
			}
		};
		for (const entt::entity handle : extracted)
			extractEntity(ConstEntity(handle, &scene));
		Utils::AssignTerrainPickIds(snapshot);
		Utils::AssignWaterPickIds(snapshot);
		snapshot.Environment = environment.value_or(RenderEnvironment{});
		snapshot.Post = post.value_or(PostProcessSettings{});
		snapshot.Fog = fog.value_or(RenderFog{});
		snapshot.VolumetricFog = volumetricFog.value_or(RenderVolumetricFog{});
		// M45 (Docs/Decisions/0063-m45-sky-and-time-of-day.md decision 3): the scene's Sky, its roles resolved against the lights
		// above and driven (Scene/SkyExtraction.h).
		ExtractRenderSky(scene, request, snapshot);
		// M46 (decision 3G; ADR 0060's ledger: after M45's sky): the scene's effectively enabled Wind at the request's time.
		if (const WindComponent* wind = FindSceneWind(scene); wind != nullptr)
		{
			snapshot.Wind = RenderWind{ .Enabled = true, .Direction = wind->Direction, .Strength = wind->Strength, .GustStrength = wind->GustStrength, .GustFrequency = wind->GustFrequency, .Turbulence = wind->Turbulence, .Time = request.SimulationTime };
		}
		// M61 (Docs/Decisions/0082-m61-weather.md decision 3G; ADR 0060's phase 11 ledger: after the Wind): the scene's
		// effectively enabled Weather at the request's time.
		if (const SceneWeather weather = FindSceneWeather(scene); weather.Weather != nullptr)
			snapshot.Weather = Utils::MakeRenderWeather(*weather.Weather, weather.Entity, request.SimulationTime);
		// M49 (Docs/Decisions/0068-m49-scatter.md decision 3E; phase 9's ledger: after M46's Wind): the scatters, in canonical
		// order, each at its entity's rendered world matrix.
		Utils::AppendFoliageItems(scene, request, snapshot);
		// M59 (Docs/Decisions/0080-m59-decals-and-trails.md decision 3D; phase 11's ledger: after M49's scatters): the decals and
		// the trails.
		Utils::AppendDecalItems(scene, request, snapshot);
		Utils::AppendTrailItems(scene, request, snapshot);
		Utils::SortSpritesForDrawing(snapshot.Sprites);
		Utils::PlaceTilemapsForDrawing(snapshot.Tilemaps, tilemapPositions, std::move(spriteKeys));
		// M22 (C22.1, Docs/Decisions/0033-m22-contract.md decision 7): the view's UI, laid out at the scene resolution of the
		// snapshot's Output (the view's size by default), for the game view and a camera's view. Its widgets take their theme's
		// tints from the session's interaction state (C22.2, decision 25), null outside a play session. C22.3 (decision 51):
		// World canvases draw in every view that draws the world, so the editor's scene view (Explicit) draws them and no
		// Screen canvas, each at the request's alpha, as the meshes (the milestone review).
		const RenderOutputMapping mapping = ComputeRenderOutputMapping(request.Width, request.Height, snapshot.Output);
		// M60 (Docs/Decisions/0081-m60-photo-mode.md decision 3D): a request without Screen UI (a photo without UI) draws the
		// World canvases alone, as the Explicit source does; the session's presentation images replace their raw images'.
		AppendUiDrawItems(scene, ComputeUiLayout(scene, glm::uvec2(mapping.SceneWidth, mapping.SceneHeight)), snapshot.Ui, request.UiInteraction,
			request.Camera == RenderCameraSource::Explicit || !request.ScreenUi, request.Alpha, request.UiPresentation, request.UiPresentationImages, origin);
		// M52 (Docs/Decisions/0071-m52-camera-targets-and-render-layers.md decision 3D): the World canvases' layers, then the
		// texture views the drawn raw images name.
		if (layered)
			Utils::ResolveWorldCanvasLayers(scene, request, snapshot.Ui);
		if (textureViews)
			ENGINE_TRY(Utils::ExtractTextureViews(scene, request, snapshot));
		// Moved, so the containers keep `resource` (a copy would allocate from the default resource).
		return Result<RenderSnapshot>(std::move(snapshot));
	}

}
