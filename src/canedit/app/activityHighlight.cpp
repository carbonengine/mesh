// Copyright © 2026 CCP ehf.

#include "activityHighlight.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>

namespace canedit
{
namespace
{

/** Length of a stripe and of the gap after it, in screen pixels. */
constexpr float STRIPE_LENGTH = 10.f;
/** Speed of the stripes in screen pixels per second. */
constexpr double STRIPE_SPEED = 40.0;
/** How far the colors of unused nodes, edges and states are faded into the background. */
constexpr float UNUSED_FADE = 0.6f;

ImVec2 Lerp( ImVec2 a, ImVec2 b, float t )
{
	return { a.x + ( b.x - a.x ) * t, a.y + ( b.y - a.y ) * t };
}

float Distance( ImVec2 a, ImVec2 b )
{
	return std::hypot( b.x - a.x, b.y - a.y );
}

}

ImU32 FadeIfUnused( ImU32 color, bool used )
{
	if( used )
	{
		return color;
	}
	const auto from = ImGui::ColorConvertU32ToFloat4( color );
	const auto to = ImGui::ColorConvertU32ToFloat4( CANVAS_BACKGROUND_COLOR );
	const auto mix = []( float a, float b ) { return a + ( b - a ) * UNUSED_FADE; };
	return ImGui::ColorConvertFloat4ToU32( { mix( from.x, to.x ), mix( from.y, to.y ), mix( from.z, to.z ), from.w } );
}

namespace
{

// Draws the part of a polyline between two distances from its start
void DrawPathPart( ImDrawList& drawList, const std::vector<ImVec2>& points, const std::vector<float>& distances, float begin, float end, ImU32 color, float thickness )
{
	for( size_t i = 0; i + 1 < points.size(); ++i )
	{
		const float segmentBegin = distances[i];
		const float segmentEnd = distances[i + 1];
		const float from = std::max( begin, segmentBegin );
		const float to = std::min( end, segmentEnd );
		const float length = segmentEnd - segmentBegin;
		if( from >= to || length <= 0.f )
		{
			continue;
		}
		drawList.AddLine( Lerp( points[i], points[i + 1], ( from - segmentBegin ) / length ), Lerp( points[i], points[i + 1], ( to - segmentBegin ) / length ), color, thickness );
	}
}

}

ImU32 ScaleBrightness( ImU32 color, float brightness, float opacity )
{
	const auto rgba = ImGui::ColorConvertU32ToFloat4( color );
	float hue = 0.f;
	float saturation = 0.f;
	float value = 0.f;
	ImGui::ColorConvertRGBtoHSV( rgba.x, rgba.y, rgba.z, hue, saturation, value );
	ImVec4 result{ 0.f, 0.f, 0.f, rgba.w * std::clamp( opacity, 0.f, 1.f ) };
	ImGui::ColorConvertHSVtoRGB( hue, saturation, value * std::clamp( brightness, 0.f, 1.f ), result.x, result.y, result.z );
	return ImGui::ColorConvertFloat4ToU32( result );
}

std::vector<ImVec2> SampleBezier( ImVec2 p0, ImVec2 p1, ImVec2 p2, ImVec2 p3, int segments )
{
	std::vector<ImVec2> points;
	points.reserve( static_cast<size_t>( segments ) + 1 );
	for( int i = 0; i <= segments; ++i )
	{
		points.push_back( ImBezierCubicCalc( p0, p1, p2, p3, static_cast<float>( i ) / static_cast<float>( segments ) ) );
	}
	return points;
}

void DrawMovingStripes( ImDrawList& drawList, const std::vector<ImVec2>& points, float extent, ImU32 color, float thickness, double time )
{
	if( points.size() < 2 )
	{
		return;
	}
	std::vector<float> distances( points.size(), 0.f );
	for( size_t i = 1; i < points.size(); ++i )
	{
		distances[i] = distances[i - 1] + Distance( points[i - 1], points[i] );
	}
	const float end = distances.back() * std::clamp( extent, 0.f, 1.f );
	constexpr float period = STRIPE_LENGTH * 2.f;
	// Stripes start a period before the path, so that a stripe entering at its start is drawn
	const auto offset = static_cast<float>( std::fmod( time * STRIPE_SPEED, static_cast<double>( period ) ) );
	const auto stripeCount = static_cast<int>( std::ceil( ( end - offset ) / period ) ) + 1;
	for( int i = 0; i < stripeCount; ++i )
	{
		const float begin = offset + static_cast<float>( i - 1 ) * period;
		DrawPathPart( drawList, points, distances, std::max( begin, 0.f ), std::min( begin + STRIPE_LENGTH, end ), color, thickness );
	}
}

}
