#pragma once

#include "Engine/Asset/AssetType.h"
#include "Engine/Asset/TypedAssetHandle.h"
#include "Engine/Core/Base.h"

namespace Engine {

	// Registry name "RopeRenderer" (M70, Architecture §5.3, §8.2; Docs/Decisions/0094-m70-ropes.md decision 3J): draws its
	// entity's Rope as a lit, shadowed tube of the rope's Radius in Material (the Default material when null), never narrower
	// on screen than MinScreenWidth pixels (presentation only). Requires Rope. Category Ropes.
	struct RopeRendererComponent
	{
		TypedAssetHandle<AssetType::Material> Material{};
		float MinScreenWidth = 1.5f; // px, [0, 8]
		bool CastShadows = true;
		bool ReceiveShadows = true;
	};

}
