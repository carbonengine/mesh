// Copyright (c) 2026 CCP ehf.

#version 450

// Inputs
layout( location = 0 ) in vec2 uv;

// Outputs
layout( location = 0 ) out vec4 outFragColor;

// Unlit UV coordinates as colour: red is frac(u), green is frac(v), so tiling UVs repeat the gradient and a UV seam or a torn
// UV chart shows as a jump in colour.
void main() 
{
    outFragColor = vec4( fract( uv ), 0.0, 1.0 );
}
