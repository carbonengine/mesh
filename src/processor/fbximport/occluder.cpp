// Copyright © 2026 CCP ehf.

#include "occluder.h"

#include "cmf/bufferstreams.h"
#include "cmf/declutils.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

namespace
{
/** Cells along the longer side of each outline. */
constexpr int GRID_CELLS = 128;
/** Radius of the gap closing, as a share of GRID_CELLS. Gaps up to about twice this share of the outline's size close. */
constexpr float CLOSING_SHARE = 0.05f;

/** Dilates (any cell in the window set) or erodes (every cell in the window set) a grid along rows, then along columns.
 * Cells outside the grid count as not set. */
void Morph( std::vector<uint8_t>& grid, int width, int height, int radius, bool dilate )
{
	const int window = 2 * radius + 1;
	std::vector<uint8_t> pass( grid.size() );
	std::vector<int> sums;

	const auto run = [&]( const std::vector<uint8_t>& from, std::vector<uint8_t>& to, int lines, int length, int lineStride, int cellStride ) {
		sums.assign( size_t( length ) + 1, 0 );
		for( int line = 0; line < lines; ++line )
		{
			for( int i = 0; i < length; ++i )
			{
				sums[i + 1] = sums[i] + from[size_t( line ) * lineStride + size_t( i ) * cellStride];
			}
			for( int i = 0; i < length; ++i )
			{
				const int count = sums[std::min( length, i + radius + 1 )] - sums[std::max( 0, i - radius )];
				to[size_t( line ) * lineStride + size_t( i ) * cellStride] = dilate ? count > 0 : count == window;
			}
		}
	};

	run( grid, pass, height, width, width, 1 );
	run( pass, grid, width, height, 1, width );
}
}

OccluderShape MeasureOccluderShape( const cmf::Mesh& mesh, cmf::BufferManager& bufferAllocator )
{
	const cmf::VertexElement* positionElement = cmf::FindElement( mesh.decl, cmf::Usage::Position );
	if( mesh.topology != cmf::MeshTopology::TriangleList || mesh.lods.empty() || !positionElement )
	{
		return {};
	}

	const auto& lod = mesh.lods[0];
	std::vector<Vector3> positions;
	std::vector<uint32_t> indices;
	for( const Vector3 p : cmf::ConstBufferElementStream<Vector3>( *positionElement, lod.vb, bufferAllocator ) )
	{
		positions.push_back( p );
	}
	for( const uint32_t i : cmf::ConstIndexBufferStream( lod.ib, bufferAllocator ) )
	{
		indices.push_back( i );
	}
	if( positions.empty() || indices.size() < 3 )
	{
		return {};
	}

	// The three axes, the six face diagonals and the four body diagonals.
	static const std::array<Vector3, 13> directions = [] {
		const float a[13][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 }, { 1, 1, 0 }, { 1, -1, 0 }, { 1, 0, 1 }, { 1, 0, -1 }, { 0, 1, 1 },
			{ 0, 1, -1 }, { 1, 1, 1 }, { 1, 1, -1 }, { 1, -1, 1 }, { -1, 1, 1 } };
		std::array<Vector3, 13> result;
		for( size_t i = 0; i < result.size(); ++i )
		{
			result[i] = Normalize( Vector3( a[i][0], a[i][1], a[i][2] ) );
		}
		return result;
	}();

	const int radius = std::max( 1, int( std::lround( GRID_CELLS * CLOSING_SHARE ) ) );
	const int pad = radius + 2;

	double coveredArea = 0.0;
	double closedArea = 0.0;
	double largestArea = 0.0;
	float length = 0.f;
	std::vector<float> us( positions.size() );
	std::vector<float> vs( positions.size() );

	for( const Vector3& direction : directions )
	{
		const Vector3 helper = std::fabs( direction.x ) < 0.9f ? Vector3( 1, 0, 0 ) : Vector3( 0, 1, 0 );
		const Vector3 e1 = Normalize( Cross( direction, helper ) );
		const Vector3 e2 = Cross( direction, e1 );

		float uMin = std::numeric_limits<float>::max();
		float vMin = uMin;
		float uMax = -uMin;
		float vMax = -uMin;
		for( size_t i = 0; i < positions.size(); ++i )
		{
			us[i] = Dot( positions[i], e1 );
			vs[i] = Dot( positions[i], e2 );
			uMin = std::min( uMin, us[i] );
			uMax = std::max( uMax, us[i] );
			vMin = std::min( vMin, vs[i] );
			vMax = std::max( vMax, vs[i] );
		}
		const float extent = std::max( uMax - uMin, vMax - vMin );
		if( !( extent > 0.f ) )
		{
			continue;
		}
		length = std::max( length, extent );

		const float cell = extent / GRID_CELLS;
		const int width = int( std::ceil( ( uMax - uMin ) / cell ) ) + 2 * pad;
		const int height = int( std::ceil( ( vMax - vMin ) / cell ) ) + 2 * pad;
		std::vector<uint8_t> grid( size_t( width ) * height, 0 );

		for( size_t t = 0; t + 2 < indices.size(); t += 3 )
		{
			if( indices[t] >= positions.size() || indices[t + 1] >= positions.size() || indices[t + 2] >= positions.size() )
			{
				continue;
			}
			float x[3];
			float y[3];
			for( int c = 0; c < 3; ++c )
			{
				x[c] = ( us[indices[t + c]] - uMin ) / cell + pad;
				y[c] = ( vs[indices[t + c]] - vMin ) / cell + pad;
			}
			const float area = ( x[1] - x[0] ) * ( y[2] - y[0] ) - ( x[2] - x[0] ) * ( y[1] - y[0] );
			if( std::fabs( area ) < 1e-9f )
			{
				// Seen edge-on, it covers nothing from this side.
				continue;
			}
			const float sign = area > 0.f ? 1.f : -1.f;
			const int i0 = std::max( 0, int( std::floor( std::min( { x[0], x[1], x[2] } ) ) ) );
			const int i1 = std::min( width - 1, int( std::ceil( std::max( { x[0], x[1], x[2] } ) ) ) );
			const int j0 = std::max( 0, int( std::floor( std::min( { y[0], y[1], y[2] } ) ) ) );
			const int j1 = std::min( height - 1, int( std::ceil( std::max( { y[0], y[1], y[2] } ) ) ) );
			for( int j = j0; j <= j1; ++j )
			{
				const float cy = j + 0.5f;
				for( int i = i0; i <= i1; ++i )
				{
					const float cx = i + 0.5f;
					const float w0 = sign * ( ( x[1] - x[0] ) * ( cy - y[0] ) - ( y[1] - y[0] ) * ( cx - x[0] ) );
					const float w1 = sign * ( ( x[2] - x[1] ) * ( cy - y[1] ) - ( y[2] - y[1] ) * ( cx - x[1] ) );
					const float w2 = sign * ( ( x[0] - x[2] ) * ( cy - y[2] ) - ( y[0] - y[2] ) * ( cx - x[2] ) );
					if( w0 >= 0.f && w1 >= 0.f && w2 >= 0.f )
					{
						grid[size_t( j ) * width + i] = 1;
					}
				}
			}
		}

		size_t covered = 0;
		for( const uint8_t c : grid )
		{
			covered += c;
		}
		Morph( grid, width, height, radius, true );
		Morph( grid, width, height, radius, false );
		size_t closed = 0;
		for( const uint8_t c : grid )
		{
			closed += c;
		}

		const double cellArea = double( cell ) * cell;
		coveredArea += covered * cellArea;
		// Closing never removes a covered cell, but the erosion uses a square window that can round off sharp corners.
		closedArea += std::max( closed, covered ) * cellArea;
		largestArea = std::max( largestArea, covered * cellArea );
	}

	OccluderShape shape;
	shape.coverage = closedArea > 0.0 ? float( coveredArea / closedArea ) : 0.f;
	shape.length = length;
	shape.width = length > 0.f ? float( largestArea / length ) : 0.f;
	return shape;
}
