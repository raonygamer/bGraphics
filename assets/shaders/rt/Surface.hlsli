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
    const float tolerance = .01 + centre.z * .001;
    if (error <= tolerance)
        return aheadMiss < behindMiss ? ahead - centre : centre - behind;

    // A three-pixel strip can lose both outer samples while its immediate
    // neighbours still lie on the same plane. Test the centred span too.
    const float middleMiss = abs(2 * ahead.z * behind.z / (ahead.z + behind.z) - centre.z);
    if (middleMiss <= tolerance && max(ahead.z, behind.z) < 1.1 * centre.z)
    {
        error = middleMiss;
        return .5 * (ahead - behind);
    }
    // A two-pixel gap between rails has only one usable difference. Bound
    // its slope in pixel footprints so it cannot reach the wall behind it.
    const float a = abs(ahead.z - centre.z), b = abs(behind.z - centre.z);
    const float span = 2 * centre.z / abs(dot(axis, Viewport.zw * ProjectionXY.xy));
    const float single = tolerance * min(a, b) / (6 * span);
    if (single < error)
    {
        error = single;
        return a < b ? ahead - centre : centre - behind;
    }
    return aheadMiss < behindMiss ? ahead - centre : centre - behind;
}

// Face the camera where even the closest neighbours miss the receiver.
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

#ifdef LIGHTING_MASK
// Lighting uses t4 for the previous surface. Its current guide is an output.
Texture2D<uint> Stencil : register(t3);
#elif defined(WORLD_MASK)
Texture2D<uint> Stencil : register(t4);
#endif

static const float s_FadeStart = 60, s_FadeEnd = 120; // view depths over which the effect leaves the haze alone

bool patterned(float2 pixel)
{
#ifdef WORLD_MASK
    return (Stencil.Load(int3(pixel, 0)) & 0xf4u) == 4u;
#else
    return false;
#endif
}

// The first-person model draws with the camera. It receives the world's
// light as any surface does.
bool firstPerson(float2 pixel)
{
#ifdef WORLD_MASK
    return (Stencil.Load(int3(pixel, 0)) & 0x20u) != 0;
#else
    return false;
#endif
}

// No AO signal or refinement is needed where the composite has zero weight.
bool occlusionDepth(float2 pixel, out float depth)
{
    const float stored = storedDepth(int2(pixel), 0);
    depth = isSky(stored) ? 0 : viewDepth(stored);
#ifdef WORLD_MASK
    if (Stencil.Load(int3(pixel, 0)) & 0x80u)
        return false;
#endif
    return depth > 0 && depth < s_FadeEnd;
}

float3 receiverNormal(float2 pixel, uint index, float3 centre, out float trust)
{
#ifdef WORLD_MASK
    // The crossed cards of a grass clump carry colour and wind weights only.
    // Gather sky visibility above its roots, independent of the visible card.
    if ((Stencil.Load(int3(pixel, 0)) & 0x50u) == 0x10u)
    {
        trust = 1;
        return float3(0, 1, 0);
    }
#endif
    return normalize(worldDirection(surfaceNormal(pixel, index, centre, trust)));
}
