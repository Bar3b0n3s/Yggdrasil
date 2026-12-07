#include "TestsPCH.h"

#include "Engine/Core/Random.h"
#include "Engine/Reflection/TypeRegistry.h"
#include "Engine/Reflection/ValidationContext.h"
#include "Engine/Scene/Components/BuiltinComponents.h"
#include "Support/SceneTestFixture.h"

#include <string>
#include <string_view>
#include <vector>

// The Decals category's rules (M59, Docs/Decisions/0080-m59-decals-and-trails.md decision 3A; the W59.1 review's finding 8):
// a Decal's and a DecalSet's fade pairs are ordered, each Start at most its End, and generation orders them.

namespace Engine {

	namespace {

		const ComponentInfo& FindDecalsComponent(const TypeRegistry& registry, std::string_view name)
		{
			const ComponentInfo* info = registry.FindComponent(name);
			REQUIRE_MESSAGE(info != nullptr, name);
			return *info;
		}

		// The JSON pointers of the errors `type`'s rules find in `object`.
		std::vector<std::string> ValidateDecals(const TypeRegistry& registry, const StructInfo& type, const void* object)
		{
			ResolveContext resolve;
			resolve.Registry = &registry;
			ValidationContext context;
			type.Validate(object, resolve, context);
			std::vector<std::string> pointers;
			for (const ValidationIssue& issue : context.GetIssues())
			{
				if (issue.Severity == DiagnosticSeverity::Error)
					pointers.push_back(issue.JsonPointer);
			}
			return pointers;
		}

		template<typename T>
		void CheckFadeOrder(const TypeRegistry& registry, std::string_view name)
		{
			CAPTURE(name);
			const ComponentInfo& info = FindDecalsComponent(registry, name);
			T decal;
			CHECK(ValidateDecals(registry, info, &decal).empty());
			// Equal pairs are allowed (a hard cut, Common/Decals.slang).
			decal.AngleFadeStart = 45.0f;
			decal.AngleFadeEnd = 45.0f;
			decal.FadeDistanceStart = 30.0f;
			decal.FadeDistanceEnd = 30.0f;
			CHECK(ValidateDecals(registry, info, &decal).empty());
			decal.AngleFadeStart = 70.0f;
			decal.AngleFadeEnd = 50.0f;
			CHECK(ValidateDecals(registry, info, &decal) == std::vector<std::string>{ "/AngleFadeStart" });
			decal.FadeDistanceStart = 20.0f;
			decal.FadeDistanceEnd = 10.0f;
			CHECK(ValidateDecals(registry, info, &decal) == std::vector<std::string>{ "/AngleFadeStart", "/FadeDistanceStart" });
			Random random(5);
			info.Generate(&decal, random);
			CHECK(decal.AngleFadeStart == 50.0f);
			CHECK(decal.AngleFadeEnd == 70.0f);
			CHECK(decal.FadeDistanceStart == 10.0f);
			CHECK(decal.FadeDistanceEnd == 20.0f);
			CHECK(ValidateDecals(registry, info, &decal).empty());
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("DecalsRegistration: a decal's fade starts may not exceed their ends, and generation orders them")
		{
			const Scope<TypeRegistry> registry = Test::CreateBuiltinRegistry();
			CheckFadeOrder<DecalComponent>(*registry, "Decal");
			CheckFadeOrder<DecalSetComponent>(*registry, "DecalSet");
		}
	}

}
