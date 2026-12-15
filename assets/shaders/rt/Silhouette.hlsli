// Estimate the part of a single-sampled pixel covered by the other side of
// a depth step. Only the added lighting is resolved. Never resample scene colour.
#pragma once
#include "Effect.hlsli"

#ifndef MULTISAMPLED
float adjacentDepth(int2 pixel)
{
    const int2 p = clamp(pixel, int2(Viewport.xy), int2(Viewport.xy + Viewport.zw) - 1);
    const float z = storedDepth(p, 0);
    return isSky(z) ? 0 : viewDepth(z);
}

// Measure how far the opposing surface turns into this row or column.
float crossing(int2 pixel, int2 along, float other, float tolerance)
{
    const float2 z = float2(adjacentDepth(pixel + along), adjacentDepth(pixel + 2 * along));
    return dot(saturate(1 - abs(z - other) / tolerance), float2(.125, .0625));
}

float silhouette(float2 pixel, float depth, out int2 neighbour, out float other)
{
    const int2 p = int2(pixel);
    float weight = 0;
    neighbour = p;
    other = depth;
    const float threshold = .03 + .013 * depth;
    [unroll]
    for (int axis = 0; axis < 2; ++axis)
    {
        const int2 across = int2(axis, 1 - axis);
        const int2 along = across.yx;
        const float a = adjacentDepth(p - across);
        const float b = adjacentDepth(p + across);
        const float da = a > 0 ? abs(a - depth) : 0;
        const float db = b > 0 ? abs(b - depth) : 0;
        // Reciprocal depth varies linearly on a plane, even at grazing angles.
        const float error = abs(a + b - 2 * a * b / depth);
        if (max(da, db) <= threshold || error <= threshold)
            continue;
        const int2 q = p + (da > db ? -across : across);
#ifdef WORLD_MASK
        if (Stencil.Load(int3(q, 0)) & 0xa0u)
            continue;
#endif
        const float z = da > db ? a : b;
        // A straight post can change coverage by a whole pixel in one
        // frame. Integrate the central lobe even along a straight edge.
        const float tolerance = .01 + min(.05 * z, .5 * abs(depth - z));
        const float bend = max(crossing(p, along, z, tolerance), crossing(p, -along, z, tolerance));
        const float w = (.25 + bend) * smoothstep(threshold, threshold * 2, error);
        if (w > weight)
        {
            weight = w;
            neighbour = q;
            other = z;
        }
    }
    return weight;
}
#endif
