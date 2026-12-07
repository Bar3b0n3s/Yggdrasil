#include "EnginePCH.h"
#include "Engine/Scene/ParticleWorldValidation.h"

#include "Engine/Scene/Components/ParticleEmitterComponent.h"
#include "Engine/Scene/Components/ParticleWorldComponent.h"
#include "Engine/Scene/Entity.h"
#include "Engine/Scene/Scene.h"

#include <format>
#include <string_view>

namespace Engine {

	namespace Utils {

		// Why `entity`'s ParticleWorld sub-emits nothing, or empty when its SubEmitter is null or holds a ParticleEmitter
		// (ParticleWorldDiagnosticCodes' rule).
		static std::string FindInvalidSubEmitter(const Scene& scene, ConstEntity entity, const ParticleWorldComponent& world)
		{
			if (!world.SubEmitter.IsValid())
				return {};
			if (world.SubEmitter == entity.GetUUID())
				return "names its own entity";
			const ConstEntity target = scene.FindEntityByID(world.SubEmitter);
			if (!target.IsValid())
				return std::format("names {}, which is not in the scene", world.SubEmitter.ToString());
			if (!target.HasComponent<ParticleEmitterComponent>())
				return std::format("names '{}', which holds no ParticleEmitter", scene.GetEntityPath(target));
			return {};
		}

	}

	std::vector<ParticleWorldSceneIssue> FindParticleWorldIssues(const Scene& scene)
	{
		std::vector<ParticleWorldSceneIssue> issues;
		if (scene.GetRegistry().view<ParticleWorldComponent>().empty())
			return issues;
		scene.ForEachCanonical([&scene, &issues](ConstEntity entity)
		{
			const ParticleWorldComponent* world = entity.TryGetComponent<ParticleWorldComponent>();
			if (world == nullptr)
				return;
			const std::string invalid = Utils::FindInvalidSubEmitter(scene, entity, *world);
			if (invalid.empty())
				return;
			issues.push_back(ParticleWorldSceneIssue{
				.Code = std::string(ParticleSubemitterInvalidCode),
				.Entity = entity.GetUUID(),
				.Component = "ParticleWorld",
				.Field = "SubEmitter",
				.Message = std::format("the ParticleWorld of '{}' sub-emits nothing: its SubEmitter {}", scene.GetEntityPath(entity), invalid),
				.Hint = "Set ParticleWorld.SubEmitter to another entity with a ParticleEmitter (the splash), or to null.",
			});
		});
		return issues;
	}

}
