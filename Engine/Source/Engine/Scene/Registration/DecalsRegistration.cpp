#include "EnginePCH.h"
#include "Engine/Scene/Components/BuiltinComponents.h"

#include "Engine/Core/Random.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Reflection/ValidationContext.h"
#include "Engine/Scene/ComponentRegistration.h"

#include <format>
#include <utility>

// The Decals category (M59; Docs/Decisions/0080-m59-decals-and-trails.md decision 3A; ADR 0060's phase 11 ledger: the
// twenty-first category, after M47's Water): the Decal, one authored box projector, and the DecalSet, a ring of placements
// a script makes at run time (Scene/DecalSets.h). Both are drawn by the renderer's clustered decals (Renderer/DecalPrepare.h).

namespace Engine {

	namespace Utils {

		// A decal's fade pairs are ordered: each Start at most its End.
		template<typename T>
		static void ValidateDecalFades(const T& decal, ValidationContext& context)
		{
			if (!(decal.AngleFadeStart <= decal.AngleFadeEnd))
			{
				context.Error("AngleFadeStart", std::format("must not exceed AngleFadeEnd ({}), not {}", decal.AngleFadeEnd, decal.AngleFadeStart));
			}
			if (!(decal.FadeDistanceStart <= decal.FadeDistanceEnd))
			{
				context.Error("FadeDistanceStart",
					std::format("must not exceed FadeDistanceEnd ({}), not {}", decal.FadeDistanceEnd, decal.FadeDistanceStart));
			}
		}

		template<typename T>
		static void MakeDecalFadesValid(T& decal, Random& /*random*/)
		{
			if (decal.AngleFadeEnd < decal.AngleFadeStart)
				std::swap(decal.AngleFadeStart, decal.AngleFadeEnd);
			if (decal.FadeDistanceEnd < decal.FadeDistanceStart)
				std::swap(decal.FadeDistanceStart, decal.FadeDistanceEnd);
		}

		// The fields a Decal and a DecalSet share, from the fades on, in the order both declare them.
		template<typename T>
		static void AddDecalLookFields(ComponentBuilder<T>& builder)
		{
			builder
				.Field("AngleFadeStart", &T::AngleFadeStart,
					"The angle between a surface's normal and the projection's reverse (the entity's +Y) at which the decal starts to fade, in "
					"degrees; at most AngleFadeEnd.",
					{ .Min = 0.0, .Max = 90.0, .Unit = "deg" })
				.Field("AngleFadeEnd", &T::AngleFadeEnd, "The angle at and past which the decal is gone, in degrees.", { .Min = 0.0, .Max = 90.0, .Unit = "deg" })
				.Field("FadeDistanceStart", &T::FadeDistanceStart,
					"The camera distance at which the decal starts to fade, in metres; at most FadeDistanceEnd (both 0: no distance fade).",
					{ .Min = 0.0, .Max = static_cast<double>(MaxDecalFadeDistance), .Unit = "m" })
				.Field("FadeDistanceEnd", &T::FadeDistanceEnd, "The camera distance at and past which the decal is gone, in metres; 0 with Start 0: no distance fade.",
					{ .Min = 0.0, .Max = static_cast<double>(MaxDecalFadeDistance), .Unit = "m" })
				.Field("SortOrder", &T::SortOrder, "The order overlapping decals blend in: higher blends later (on top); ties by entity, then placement.",
					{ .Min = -static_cast<double>(MaxDecalSortOrder), .Max = static_cast<double>(MaxDecalSortOrder) })
				.Field("AffectBaseColor", &T::AffectBaseColor, "Whether the decal blends its material's base colour into the surface's.")
				.Field("AffectNormal", &T::AffectNormal, "Whether the decal blends its material's normal map into the surface's normal.")
				.Field("AffectRoughness", &T::AffectRoughness, "Whether the decal blends its material's roughness and metallic into the surface's.")
				.Field("AffectEmissive", &T::AffectEmissive, "Whether the decal adds its material's emission to the surface.");
		}

	}

	void RegisterDecalsComponents(TypeRegistry& registry)
	{
		ComponentBuilder<DecalComponent> decal = RegisterComponent<DecalComponent>(registry, "Decal",
			"Projects a Material onto the meshes and terrains inside a box below the entity (along its -Y), fading by angle and distance; "
			"receivers tagged NoDecals, and their children, take none. Presentation only.");
		decal.Category("Decals")
			.Version(1)
			.Requires<TransformComponent>()
			.Field("Material", &DecalComponent::Material,
				"The material projected: its base colour and alpha, normal, roughness, metallic and emission, with its factors and UV transform; "
				"a Mask material cuts at its AlphaCutoff. Null draws nothing.")
			.Field("Size", &DecalComponent::Size,
				"The box in metres before the entity's scale: X and Z across the surface, Y the projection depth along the entity's -Y.",
				{ .Min = static_cast<double>(MinDecalSize), .Max = static_cast<double>(MaxDecalSize), .Unit = "m" })
			.Field("Opacity", &DecalComponent::Opacity, "Multiplies the material's alpha.", { .Min = 0.0, .Max = 1.0 });
		Utils::AddDecalLookFields(decal);
		decal.Validate(&Utils::ValidateDecalFades<DecalComponent>).Generate(&Utils::MakeDecalFadesValid<DecalComponent>);

		ComponentBuilder<DecalSetComponent> set = RegisterComponent<DecalSetComponent>(registry, "DecalSet",
			"A ring of decals of one Material that scripts place at run time (DecalSet:Place) for tracks and footprints: past Capacity the "
			"oldest is recycled, each fades in and out by its age on the world's clock. Presentation only: the placements are never saved or "
			"hashed.");
		set.Category("Decals")
			.Version(1)
			.Requires<TransformComponent>()
			.Field("Material", &DecalSetComponent::Material, "The material every placement projects, as a Decal's. Null draws nothing.")
			.Field("Capacity", &DecalSetComponent::Capacity, "The most placements held; a placement past it recycles the oldest.",
				{ .Min = 1.0, .Max = static_cast<double>(MaxDecalSetCapacity) })
			.Field("Size", &DecalSetComponent::Size, "The box of a placement that names none, in metres: X and Z across the surface, Y the projection depth.",
				{ .Min = static_cast<double>(MinDecalSize), .Max = static_cast<double>(MaxDecalSize), .Unit = "m" })
			.Field("Opacity", &DecalSetComponent::Opacity, "Multiplies every placement's opacity.", { .Min = 0.0, .Max = 1.0 })
			.Field("Lifetime", &DecalSetComponent::Lifetime, "How long a placement lives on the world's clock, in seconds; 0 keeps it until recycled or cleared.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxDecalLifetime), .Unit = "s" })
			.Field("FadeInTime", &DecalSetComponent::FadeInTime, "How long a new placement takes to fade in, in seconds.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxDecalFadeTime), .Unit = "s" })
			.Field("FadeOutTime", &DecalSetComponent::FadeOutTime, "How long a placement fades out before its Lifetime ends, in seconds.",
				{ .Min = 0.0, .Max = static_cast<double>(MaxDecalFadeTime), .Unit = "s" })
			.Field("RecycleFade", &DecalSetComponent::RecycleFade,
				"The oldest share of a full ring that fades out by rank, so the placement the next one recycles is already invisible; 0 fades none.",
				{ .Min = 0.0, .Max = 1.0 });
		Utils::AddDecalLookFields(set);
		set.Validate(&Utils::ValidateDecalFades<DecalSetComponent>).Generate(&Utils::MakeDecalFadesValid<DecalSetComponent>);
	}

}
