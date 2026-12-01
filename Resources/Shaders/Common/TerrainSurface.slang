// The terrain's surface in shaders (M54, Docs/Decisions/0074-m54-terrain-for-islands.md decisions 3D and 3E): the placement
// of a heightfield sample and the hole rule, shared by Passes/Terrain.slang and Passes/TerrainShadow.slang so the drawing and
// the shadows cut the same holes as Asset/TerrainGeometry.h's rule (which the collider and the queries follow). The includer
// declares the terrain's set 1 first: `Terrain` (TerrainConstants, b0), `Heights` (t0) and `Holes` (t19, an R8_UINT
// Texture2D<uint> declared [vk::image_format("r8ui")]: 1 for a hole sample).

// The height in metres of sample `sample`, clamped to the heightfield.
float LoadHeight(int2 sample)
{
	const int last = int(Terrain.Resolution) - 1;
	return Heights.Load(int3(clamp(sample, int2(0, 0), int2(last, last)), 0)) * Terrain.HeightScale;
}

// Whether sample `sample` (inside the heightfield) is a hole.
bool IsHoleSample(int2 sample)
{
	return Holes.Load(int3(sample, 0)) != 0;
}

// Whether the local point `localXZ` (metres) lies on a hole triangle by the full-resolution rule of TerrainGeometry.h: its
// cell is floor(localXZ / CellSize), clamped to the last cell (a point on the far edge is in the last cell), its triangle the
// (x, z), (x, z + 1), (x + 1, z + 1) one where the fractions have fz >= fx, else (x, z), (x + 1, z + 1), (x + 1, z); a
// triangle with a hole sample is a hole. False without holes (TerrainFlagHoles), whatever the point.
bool IsTerrainHole(float2 localXZ)
{
	if ((Terrain.Flags & TerrainFlagHoles) == 0)
		return false;
	const int lastCell = int(Terrain.Resolution) - 2;
	const float2 scaled = localXZ / Terrain.CellSize;
	const int2 cell = clamp(int2(floor(scaled)), int2(0, 0), int2(lastCell, lastCell));
	const float2 fraction = saturate(scaled - float2(cell));
	if (IsHoleSample(cell) || IsHoleSample(cell + int2(1, 1)))
		return true;
	return fraction.y >= fraction.x ? IsHoleSample(cell + int2(0, 1)) : IsHoleSample(cell + int2(1, 0));
}
