// Copyright © 2026 CCP ehf.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>
#include "cmf/cmf.h"
#include "cmf/memallocator.h"
#include "options.h"

/** @brief Default target screen size of LOD1, in pixels (see GenerateLodShapes). */
constexpr uint32_t LOD_DEFAULT_FIRST_TARGET_SIZE = 2048;

/** @brief One tangent frame set of LOD0 (Tangent and Binormal elements with the same usage index). */
struct LodTangentSet
{
	/** Usage index of the Tangent and Binormal elements. */
	uint8_t usageIndex = 0;
	/** Per vertex tangent. */
	std::vector<Vector3> tangents;
	/** Per vertex binormal. */
	std::vector<Vector3> binormals;
};

/** @brief LOD0 of a static mesh, as the meshoptimizer LOD method reads it. */
struct LodSourceMesh
{
	/** Vertex positions. */
	std::vector<Vector3> positions;
	/** Vertex normals, or empty if the mesh has none. */
	std::vector<Vector3> normals;
	/** Texture coordinates per UV set, ordered by usage index. */
	std::vector<std::vector<Vector2>> uvSets;
	/** Usage index of the TexCoord element of each UV set. */
	std::vector<uint8_t> uvUsageIndices;
	/** Tangent frame sets (only read if the mesh has normals), ordered by usage index. */
	std::vector<LodTangentSet> tangentSets;
	/** Triangle list indices. */
	std::vector<uint32_t> indices;
	/** Mesh area index of each triangle. */
	std::vector<uint32_t> triangleAreas;
	/** Per vertex: non-zero if the vertex must not move. Empty if no vertex is locked. */
	std::vector<uint8_t> locked;
};

/** @brief The shape of one generated LOD: positions, triangles and areas, without vertex attributes (see RebuildLodAttributes). */
struct LodShape
{
	/** Largest screen size (bounding sphere diameter in pixels) at which this LOD is used: where its measured surface error equals the maximum pixel error. */
	uint32_t threshold = 0;
	/** Screen size the LOD was simplified for. */
	uint32_t targetSize = 0;
	/** Measured two-sided surface error of the cut LOD, in pixels at targetSize. */
	float surfaceError = 0;
	/** Share (%) of each UV set's seam edges that were kept with priority; 0 if none. */
	float keptSeamShare = 0;
	/** Wrong-chart area in square pixels that was not worth a cut. */
	float cutKeep = 0;

	/** Simplified positions, before the cuts. */
	std::vector<Vector3> positions;
	/** Simplified triangles, before the cuts. */
	std::vector<uint32_t> indices;
	/** Mesh area index of each simplified triangle. */
	std::vector<uint32_t> triangleAreas;

	/** Positions of the LOD cut along UV chart borders. */
	std::vector<Vector3> cutPositions;
	/** Triangles of the cut LOD. */
	std::vector<uint32_t> cutIndices;
	/** Mesh area index of each cut triangle. */
	std::vector<uint32_t> cutTriangleAreas;
	/** For each cut triangle, the simplified triangle it lies in. */
	std::vector<uint32_t> cutShapeTriangle;
	/** For each cut triangle and UV set (triangle * uvSetCount + set), the LOD0 UV chart it takes its UVs from (a LOD0 triangle index naming the chart). */
	std::vector<uint32_t> cutCharts;
};

/** @brief Screen size at which a LOD reaches the maximum pixel error.
 *
 * @param targetSize Screen size (px) the LOD was made for.
 * @param surfaceError Measured surface error in pixels at targetSize.
 * @param maxPixelError Allowed surface error in pixels.
 * @return targetSize * maxPixelError / surfaceError rounded down, at most targetSize and at least 1.
 */
uint32_t LodThresholdForError( uint32_t targetSize, float surfaceError, float maxPixelError );

/** @brief Chooses which LODs to keep when a chain has more than maxLods LODs.
 *
 * Keeps the remaining switch sizes as evenly spread as possible in log scale: removes, one at a time, the LOD (other than the first and the last)
 * whose removal leaves the smallest gap, i.e. the smallest log( thresholds[previous] / thresholds[next] ) between its kept neighbours.
 * On a tie, the LOD with the smaller relative triangle reduction from the LOD before it goes.
 * If only the first and last are left and maxLods is still exceeded, LODs are removed from the end.
 *
 * @param thresholds Switch size (px) of each LOD, LOD0 first. LOD0 has no switch size: pass a reference size such as the chain's first target size.
 * @param triangleCounts Triangle count of each LOD, LOD0 first; the same length as thresholds.
 * @param maxLods Maximum number of LODs, including LOD0.
 * @return Indices into thresholds of the LODs that are kept, in order.
 */
std::vector<size_t> TrimLodChain( const std::vector<uint32_t>& thresholds, const std::vector<size_t>& triangleCounts, uint32_t maxLods );

/** @brief Throws if the mesh can't be simplified by the meshoptimizer LOD method: it must be a static triangle mesh (no bone bindings or bone elements, no morph targets; a skeleton reference alone is allowed) with LOD0 positions.
 *
 * @param mesh The mesh to check.
 */
void ValidateMeshOptimizerLodSource( const cmf::Mesh& mesh );

/** @brief Reads LOD0 of a mesh for the meshoptimizer LOD method. Throws if the mesh isn't supported (see ValidateMeshOptimizerLodSource).
 *
 * Vertices with a non-zero red value in the Color element with usage index LOCKED_VERTEX_USAGE_INDEX are locked.
 *
 * @param mesh The mesh; LOD0 is read.
 * @param bufferManager The buffer manager holding the mesh's buffers.
 * @return The source mesh.
 */
LodSourceMesh ExtractLodSource( const cmf::Mesh& mesh, const cmf::BufferManager& bufferManager );

/** @brief Two-sided surface distance between LOD0 and a mesh, in pixels at the given screen size.
 *
 * Samples both surfaces and returns the largest distance from a sample to the other surface. A LOD0 part never counts for more than its own size.
 *
 * @param source LOD0.
 * @param positions Positions of the mesh to compare.
 * @param indices Triangles of the mesh to compare.
 * @param screenSize Screen size (bounding sphere diameter of LOD0 in pixels).
 * @return The largest distance in pixels.
 */
float MeasureLodSurfaceError( const LodSourceMesh& source, const std::vector<Vector3>& positions, const std::vector<uint32_t>& indices, float screenSize );

/** @brief Generates the LOD shapes of the meshoptimizer method's error-driven chain.
 *
 * Target screen sizes halve from firstTargetSize. Each LOD's shape is simplified until its measured surface error is about maxPixelError at its target size: MeshOptimizer's
 * error target is searched with a few simplify + measure steps, starting from the previous LOD's error target per pixel. The shape is then cut along UV chart borders,
 * the cut triangles added on top. Cuts may add at most a quarter of the shape's triangles: past that, the wrong-chart area not worth a cut doubles until they fit
 * (a bounded number of times). Only if shape + cuts exceed 90% of the LOD before it is the shape simplified further.
 * Its threshold is where the cut LOD's measured surface error equals maxPixelError; the next target is half of that.
 * The chain stops at 20 px or when nothing is left, and is trimmed to maxLods.
 *
 * @param source LOD0.
 * @param options Method options.
 * @param firstTargetSize Target screen size of LOD1.
 * @return LOD1 and up.
 */
std::vector<LodShape> GenerateLodShapes( const LodSourceMesh& source, const MeshOptimizerLodOptions& options, uint32_t firstTargetSize = LOD_DEFAULT_FIRST_TARGET_SIZE );

/** @brief Generates LODs for a mesh with meshoptimizer.
 *
 * Computes the LOD shapes (GenerateLodShapes), rebuilds each LOD's vertex attributes from LOD0 (see lodrebuild.h) and appends the LODs to the mesh.
 * Prints a timing line per LOD target and a summary line per written LOD to stderr.
 *
 * @param mesh The mesh; must have only LOD0.
 * @param options Method options.
 * @param allocator The memory allocator for mesh data.
 * @param bufferAllocator The buffer manager for mesh buffers.
 */
void MeshOptimizerGenerateLods( cmf::Mesh& mesh, const MeshOptimizerLodOptions& options, cmf::MemoryAllocator& allocator, cmf::BufferManager& bufferAllocator );
