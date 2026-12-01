#pragma once

#include "Engine/Core/Base.h"

// Jolt/Jolt.h must be included before any other Jolt header (Vendor/JoltPhysics/VENDOR.md).
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Collision/PhysicsMaterial.h>

#include <cstdint>

// The terrain layer materials (M54, Docs/Decisions/0074-m54-terrain-for-islands.md decision 3H): eight immutable Jolt
// materials, one a terrain layer, which a height field with cell layers takes as its material list
// (PhysicsShape.h's HeightFieldShapeGeometry::CellLayers), so Jolt's sub-shape material of a contact, a wheel's ground or a
// character's ground names its cell's layer. Jolt never reads their friction or restitution (it combines bodies'), and the
// contact listener and the queries find a material's layer by its address among the eight, never by a cast. Private to the
// Physics module.

namespace Engine {

	namespace Detail {

		// One terrain layer's material: a JPH::PhysicsMaterial that only carries its layer. Embedded (never freed by its
		// reference count), so the eight live for the process.
		class TerrainLayerMaterial final : public JPH::PhysicsMaterial
		{
		public:
			explicit TerrainLayerMaterial(uint32_t layer);

			[[nodiscard]] uint32_t GetLayer() const { return m_Layer; }
			[[nodiscard]] const char* GetDebugName() const override;
		private:
			uint32_t m_Layer = 0;
		};

		// The eight materials in layer order, as a height field's material list (index i is layer i). Any thread.
		[[nodiscard]] JPH::PhysicsMaterialList MakeTerrainLayerMaterialList();

		// The layer of `material` when it is one of the eight, else NoTerrainLayer (PhysicsShape.h). Any thread; never reads the
		// material itself, so a null or foreign one is safe.
		[[nodiscard]] uint32_t FindTerrainLayerOfMaterial(const JPH::PhysicsMaterial* material);

	}

}
