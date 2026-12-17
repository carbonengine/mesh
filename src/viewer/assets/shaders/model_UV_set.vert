// Copyright (c) 2026 CCP ehf.

#version 450
#pragma multi_usage inTexCoord

// Constants
layout( binding = 0 ) uniform PerFrame 
{
    mat4 projectionMatrix;
    mat4 viewMatrix;
} perframe;


// Inputs
layout( location = 0 ) in vec3 inPosition;
// The selected UV set. Missing components read as 0, so a one-component set gives v = 0.
layout( location = 1 ) in vec2 inTexCoord;

// Outputs
layout( location = 0 ) out vec2 uv;


void main() 
{
    uv = inTexCoord;
    gl_Position = perframe.projectionMatrix * perframe.viewMatrix * vec4( inPosition, 1.0 );
}
