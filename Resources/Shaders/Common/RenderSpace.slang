// Render space on the GPU (M68, Docs/Decisions/0092-m68-camera-relative-rendering.md decisions 3D and 3E; Architecture §8.2
// and §8.4): the one rebase of an instance record into the view's render space. A record's World and PreviousWorld
// translations are relative to its Cell times StaticCellSize (Shared/InstanceRecord.h): a static or foliage record's the
// 32 m cell of its precise translation toward zero, written once and shared by every view (its offset in (-32, 32), exact
// for a float translation), a per-view record's the view's origin cell (its translation relative to the render origin).
// ApplyRenderSpace adds the cell's offset from the view's origin cell, an exact integer times 32, to both translations, each
// add under NoContraction, so every program that reads a record (Common/Instances.slang's LoadInstanceRecord for the Scene
// and Shadow programs, Selection.slang's VSMain) places it at the same bits: at a cell equal to the origin cell every add is
// x + 0, the record's own bits, and at an origin of 0 a static record of a float translation lands on it exactly.
#pragma once

#include "Shared/InstanceRecord.h"

// StaticCellSize (Renderer/RenderStaticSet.h), the side of a record's cell in metres.
static const float RenderSpaceCellSize = 32.0;

// x + y without a fused multiply-add (NoContraction).
float RenderSpaceAdd(float x, float y)
{
	return spirv_asm {
		%sum:$$float = OpFAdd $x $y;
		OpDecorate %sum NoContraction;
		result:$$float = OpCopyObject %sum
	};
}

// The cell offset of `cell` from `originCell`, in metres: exact while the cells lie within 2^19 of each other (16,777 km).
float3 RenderSpaceCellOffset(int3 cell, int3 originCell)
{
	return float3(cell - originCell) * RenderSpaceCellSize;
}

// `record`'s World and PreviousWorld in the render space of the view whose origin is `originCell` times StaticCellSize.
void ApplyRenderSpace(inout InstanceRecord record, int3 originCell)
{
	// Slang indexes a matrix by row (mul(M, v)), so a translation is the last column: M[0][3], M[1][3], M[2][3].
	const float3 offset = RenderSpaceCellOffset(record.Cell, originCell);
	record.World[0][3] = RenderSpaceAdd(offset.x, record.World[0][3]);
	record.World[1][3] = RenderSpaceAdd(offset.y, record.World[1][3]);
	record.World[2][3] = RenderSpaceAdd(offset.z, record.World[2][3]);
	record.PreviousWorld[0][3] = RenderSpaceAdd(offset.x, record.PreviousWorld[0][3]);
	record.PreviousWorld[1][3] = RenderSpaceAdd(offset.y, record.PreviousWorld[1][3]);
	record.PreviousWorld[2][3] = RenderSpaceAdd(offset.z, record.PreviousWorld[2][3]);
}
