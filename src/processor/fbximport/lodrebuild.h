// Copyright © 2026 CCP ehf.

#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>
#include "cmf/cmf.h"
#include "cmf/memallocator.h"
#include "lodmeshopt.h"
#include "options.h"

/** @brief Vertex attributes of a LOD, rebuilt from LOD0. */
struct LodAttributes
{
	/** Vertex positions. */
	std::vector<Vector3> positions;
	/** Vertex normals; empty if LOD0 has none. */
	std::vector<Vector3> normals;
	/** Texture coordinates per UV set, as LodSourceMesh::uvSets. */
	std::vector<std::vector<Vector2>> uvSets;
	/** Usage index of the TexCoord element of each UV set. */
	std::vector<uint8_t> uvUsageIndices;
	/** Usage index of the Tangent and Binormal elements of each rebuilt tangent set. */
	std::vector<uint8_t> tangentUsageIndices;
	/** Tangents per rebuilt tangent set. */
	std::vector<std::vector<Vector3>> tangents;
	/** Binormals per rebuilt tangent set. */
	std::vector<std::vector<Vector3>> binormals;
	/** Per vertex: the LOD0 vertex, in the vertex's own mesh area, that every vertex element that isn't rebuilt is copied from. */
	std::vector<uint32_t> sourceVertex;
	/** Per vertex: the locked LOD0 vertex at the vertex's position, or ~0u if the vertex isn't locked. Empty if LOD0 has no locked vertices. */
	std::vector<uint32_t> lockedSource;
	/** Triangle list indices, grouped by mesh area in ascending order. */
	std::vector<uint32_t> indices;
	/** Mesh area index of each triangle. */
	std::vector<uint32_t> triangleAreas;
	/** Vertex count the LOD would have without corner normal splits. */
	size_t unsplitVertices = 0;
	/** Most vertices corner normal splits may add (with limitNormalSplits). */
	size_t splitBudget = 0;
};

namespace lod
{
struct Source;

/** @brief Rebuilds the vertex attributes of LODs of one mesh from its LOD0. Holds per-chart triangle lists, so build it once per mesh. */
class Rebuilder
{
public:
	/** @param src LOD0, as built for the shape step. @param source The LOD0 the source was built from (tangent sets, UV usage indices). Both must outlive the rebuilder. */
	Rebuilder( const Source& src, const LodSourceMesh& source );

	/** @brief Rebuilds the attributes of a LOD's cut mesh (LodShape::cutPositions / cutIndices). See RebuildLodAttributes. */
	[[nodiscard]] LodAttributes Rebuild( const LodShape& shape, const MeshOptimizerRebuildOptions& options ) const;

	/** Lookup groups: the UV sets' charts, then smooth normal regions (if LOD0 has normals), then mesh areas. */
	[[nodiscard]] size_t Groups() const
	{
		return m_groupLabel.size();
	}

private:
	const Source* m_src;
	const LodSourceMesh* m_source;
	// [group][LOD0 triangle]: label
	std::vector<const std::vector<uint32_t>*> m_groupLabel;
	// [group]: label -> LOD0 triangles with that label
	std::vector<std::unordered_map<uint32_t, std::vector<uint32_t>>> m_groupTris;
	bool m_hasSmooth = false;
	size_t m_smoothGroup = 0;
	size_t m_areaGroup = 0;
	// Locked LOD0 vertex by position (x, y, z bits)
	std::unordered_map<uint64_t, std::vector<uint32_t>> m_lockedAt;
};
} // namespace lod

/** @brief Rebuilds the vertex attributes of a LOD's cut mesh from LOD0.
 *
 * Every corner of a cut triangle looks its attributes up on LOD0, in the triangle's mesh area:
 * - UVs of each set: the closest point of the triangle's chart (LodShape::cutCharts); with uvInsets, a hair inside the triangles that share the vertex and chart.
 *   With uvRefitIterations, vertex UVs are then fitted to LOD0's UVs sampled across each triangle, within its chart.
 * - Normal: the closest point of the triangle's smooth normal region (the region most of its shape triangle lies on). With cornerNormals, a corner whose own side
 *   (within normalReach pixels, the normal that fits the triangle best) differs by more than normalSplitAngle splits the vertex; with limitNormalSplits, the splits
 *   may add at most splitAllowance % of the vertices (full at allowanceFullSize px and above, none at allowanceZeroSize px and below), largest angle first.
 * - Tangent and binormal of each set: LOD0's tangent at the UV lookup point, made orthogonal to the normal, with LOD0's handedness.
 * - Every other vertex element: copied from the best-matching LOD0 corner (largest barycentric weight at the first UV set's lookup point) in the same area.
 * Corners with the same attributes share a vertex. Pixels are at the LOD's threshold.
 *
 * @param source LOD0.
 * @param shape The LOD.
 * @param options Rebuild settings.
 * @return The rebuilt LOD.
 */
LodAttributes RebuildLodAttributes( const LodSourceMesh& source, const LodShape& shape, const MeshOptimizerRebuildOptions& options );

/** @brief Writes rebuilt LOD attributes into a new LOD of a mesh, with the mesh's vertex declaration.
 *
 * Elements that were rebuilt are written; every other element is copied from LodAttributes::sourceVertex. The locked vertex color channel is non-zero only on
 * vertices at locked LOD0 positions. The index buffer is 32-bit, with one LodMeshArea per mesh area.
 *
 * @param mesh The mesh, with LOD0.
 * @param lod The rebuilt attributes.
 * @param threshold Threshold of the new LOD.
 * @param allocator The memory allocator for mesh data.
 * @param bufferAllocator The buffer manager for mesh buffers.
 * @return The new LOD; not added to the mesh.
 */
cmf::MeshLod WriteMeshLod( const cmf::Mesh& mesh, const LodAttributes& lod, uint32_t threshold, cmf::MemoryAllocator& allocator, cmf::BufferManager& bufferAllocator );
