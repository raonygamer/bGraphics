#version 450
#extension GL_GOOGLE_include_directive : require

layout(set = 1, binding = 0, std140) uniform Frame { vec4 metrics; };
#define SMAA_INCLUDE_PS 0
#include "Configuration.glsl"

layout(location = 0) out vec2 uv;
#if defined(BLEND)
layout(location = 1) out vec4 neighbour;
#else
layout(location = 1) out vec4 offsets[3];
#endif
#if defined(WEIGHTS)
layout(location = 4) out vec2 pixel;
#endif

void main()
{
    uv = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
#if defined(EDGES)
    SMAAEdgeDetectionVS(uv, offsets);
#elif defined(WEIGHTS)
    SMAABlendingWeightCalculationVS(uv, pixel, offsets);
#else
    SMAANeighborhoodBlendingVS(uv, neighbour);
#endif
}
