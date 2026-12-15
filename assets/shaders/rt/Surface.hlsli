// The direction of the surface under a pixel, from the game's depth.
#pragma once
#include "Effect.hlsli"

// view space position of a pixel, with a depth far beyond everything for sky
float3 viewPosition(float2 pixel, uint index)
{
    const float stored = storedDepth(int2(pixel), index);
    const float depth = isSky(stored) ? 1e7 : viewDepth(stored);
    return viewRay(pixel) * depth;
}

// How far, in metres of depth, a surface through the two pixels to one side of the centre misses it.
// The reciprocal of depth changes linearly across the screen over a plane.
float miss(float centre, float near, float far)
{
    const float reciprocal = 2 / near - 1 / far;
    return reciprocal > 0 ? abs(1 / reciprocal - centre) : 1e7;
}

// the step across a pixel on the side that continues its surface better, and how badly that side does
float3 tangent(float2 pixel, uint index, float3 centre, float2 axis, out float error)
{
    const float3 ahead = viewPosition(pixel + axis, index), behind = viewPosition(pixel - axis, index);
    const float aheadMiss = miss(centre.z, ahead.z, viewPosition(pixel + 2 * axis, index).z);
    const float behindMiss = miss(centre.z, behind.z, viewPosition(pixel - 2 * axis, index).z);
    error = min(aheadMiss, behindMiss);
    return aheadMiss < behindMiss ? ahead - centre : centre - behind;
}

// The view space normal at a pixel, and how far it can be trusted: geometry a pixel or two wide shows no
// direction, and is taken to face the camera.
float3 surfaceNormal(float2 pixel, uint index, float3 centre, out float trust)
{
    float2 error;
    const float3 down = tangent(pixel, index, centre, float2(0, 1), error.y);
    const float3 across = tangent(pixel, index, centre, float2(1, 0), error.x);
    float3 normal = normalize(cross(down, across));
    if (dot(normal, centre) > 0)
        normal = -normal;
    // full trust within the tolerance, none from twice it on
    trust = saturate(2 - max(error.x, error.y) / (0.01 + centre.z * 0.001));
    return normalize(lerp(-normalize(centre), normal, trust));
}

#ifdef WORLD_MASK
Texture2D<uint> Stencil : register(t4);
#endif

float3 receiverNormal(float2 pixel, uint index, float3 centre, out float trust)
{
#ifdef WORLD_MASK
    // The crossed cards of a grass clump carry colour and wind weights only.
    // Gather sky visibility above its roots, independent of the visible card.
    if (Stencil.Load(int3(pixel, 0)) & 0x10u)
    {
        trust = 1;
        return float3(0, 1, 0);
    }
#endif
    return normalize(worldDirection(surfaceNormal(pixel, index, centre, trust)));
}
