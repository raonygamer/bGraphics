// Spatiotemporal variance guided filtering (Schied et al. 2017) of a single value signal, stored with
// its variance.
#pragma once
#include "Effect.hlsli"
#include "Edge.hlsli"

Texture2D<float4> Guides : register(t3);
Texture2D<float2> Signal : register(t5);
Texture2D<float4> Moments : register(t7); // first and second moment, frames accumulated, reuse state

// how alike two texels' surfaces are: q near the plane through p, and facing the same way
float surfaceWeight(float4 p, float3 position, int2 q, float4 other)
{
    if (other.w <= 0)
        return 0;
    const float3 offset = worldPosition(texelPixel(q), other.w) - position;
    return edgeWeight(normalize(p.xyz), normalize(other.xyz), offset, p.w);
}
