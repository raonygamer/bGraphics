#version 450
#extension GL_GOOGLE_include_directive : require

layout(set = 1, binding = 1, std140) uniform Frame { vec4 metrics; };
#define SMAA_INCLUDE_VS 0
#include "Configuration.glsl"

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 colour;
layout(set = 0, binding = 2) uniform sampler2D source;
#if defined(BLEND)
layout(location = 1) in vec4 neighbour;
layout(set = 0, binding = 3) uniform sampler2D weights;
#else
layout(location = 1) in vec4 offsets[3];
#endif
#if defined(WEIGHTS)
layout(location = 4) in vec2 pixel;
layout(set = 0, binding = 3) uniform sampler2D area;
layout(set = 0, binding = 4) uniform sampler2D search;
#endif

void main()
{
#if defined(EDGES)
    colour = vec4(SMAALumaEdgeDetectionPS(uv, offsets, source), 0.0, 0.0);
#elif defined(WEIGHTS)
    colour = SMAABlendingWeightCalculationPS(uv, pixel, offsets, source, area, search, vec4(0.0));
#else
    colour = SMAANeighborhoodBlendingPS(uv, neighbour, source, weights);
#endif
}
