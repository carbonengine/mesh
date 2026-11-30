// Copyright © 2026 CCP ehf.

#pragma once

#include "cmf/cmf.h"
#include "cmf/memallocator.h"

/** How much a mesh can block sound, measured from the outlines of its full-detail LOD. */
struct OccluderShape
{
	/** Share [0, 1] of the mesh's outline, with gaps narrower than about a tenth of its size closed, that the mesh itself covers.
	 * Summed over 13 viewing directions, weighted by area. Lattices and debris clouds score low; walls, plates and blocks score high. */
	float coverage = 0.f;
	/** Largest area the mesh covers from any of those directions, divided by its length, in mesh units. Low for poles, beams and spires. */
	float width = 0.f;
	/** Longest extent of the mesh seen from any of those directions, in mesh units. */
	float length = 0.f;
};

/** @brief Measures how much a mesh can block sound from the triangles of its first LOD. Does not need Simplygon.
 *
 * Each viewing direction draws the triangles onto a grid laid over their outline, then closes gaps narrower than about a tenth
 * of the outline's size. Gaps in a lattice or between pieces of debris close, so the mesh covers little of the closed outline;
 * a wall, plate or block covers nearly all of it. Large openings such as the middle of a ring stay open.
 *
 * @return All zero when the mesh has no triangle list LOD with positions.
 */
OccluderShape MeasureOccluderShape( const cmf::Mesh& mesh, cmf::BufferManager& bufferAllocator );
