#include "EnginePCH.h"
#include "Engine/Physics/Private/TerrainLayerMaterial.h"

#include "Engine/Physics/PhysicsShape.h"

#include <array>

namespace Engine {

	namespace Detail {

		namespace {

			// The eight materials, embedded objects that no reference frees.
			using TerrainLayerMaterialArray = std::array<TerrainLayerMaterial, MaxHeightFieldCellLayers>;

			[[nodiscard]] const TerrainLayerMaterialArray& GetMaterials()
			{
				// Immutable after its thread-safe initialization (Jolt's reference counts are its only change, and an embedded
				// object's never reaches zero).
				static const TerrainLayerMaterialArray Materials = {
					TerrainLayerMaterial(0),
					TerrainLayerMaterial(1),
					TerrainLayerMaterial(2),
					TerrainLayerMaterial(3),
					TerrainLayerMaterial(4),
					TerrainLayerMaterial(5),
					TerrainLayerMaterial(6),
					TerrainLayerMaterial(7),
				};
				return Materials;
			}

		}

		TerrainLayerMaterial::TerrainLayerMaterial(uint32_t layer)
			: m_Layer(layer)
		{
			SetEmbedded();
		}

		const char* TerrainLayerMaterial::GetDebugName() const
		{
			static constexpr std::array<const char*, MaxHeightFieldCellLayers> Names = { "TerrainLayer0", "TerrainLayer1", "TerrainLayer2", "TerrainLayer3",
				"TerrainLayer4", "TerrainLayer5", "TerrainLayer6", "TerrainLayer7" };
			return m_Layer < Names.size() ? Names[m_Layer] : "TerrainLayer";
		}

		JPH::PhysicsMaterialList MakeTerrainLayerMaterialList()
		{
			JPH::PhysicsMaterialList list;
			list.reserve(MaxHeightFieldCellLayers);
			for (const TerrainLayerMaterial& material : GetMaterials())
				list.push_back(&material);
			return list;
		}

		uint32_t FindTerrainLayerOfMaterial(const JPH::PhysicsMaterial* material)
		{
			for (const TerrainLayerMaterial& candidate : GetMaterials())
			{
				if (material == &candidate)
					return candidate.GetLayer();
			}
			return NoTerrainLayer;
		}

	}

}
