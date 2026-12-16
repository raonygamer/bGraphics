#pragma once
#include "Rays.hlsli"

// The two storage bindings also hold the mesh streams on the separate geometry debug pass.
RWStructuredBuffer<uint> Samples[2] : register(u2);

bool nearModel(float3 origin, uint offset)
{
    uint3 cell = uint3(int3(floor(origin * 0.5))) & 31;
    return (Samples[1][offset + cell.z * 32 + cell.y] & (1u << cell.x)) != 0;
}

// Two fingerprints of position and orientation. A replacement discards the estimate in one slot.
uint2 surfaceKey(float3 origin, float3 normal, float width, uint level)
{
    const uint3 cell = uint3(int3(floor(origin / width)));
    const uint3 n = uint3(round((normal + 1) * 8));
    uint face = (level << 15) | (n.x << 10) | (n.y << 5) | n.z;
    uint index = hash(cell.x * 73856093u ^ cell.y * 19349663u ^ cell.z * 83492791u ^ face);
    uint tag = hash(cell.z + hash(cell.y + hash(cell.x + hash(face))));
    return uint2(index & 0x3fffff, tag & 0xfffff000);
}

float cachedShare(float3 position, float3 normal, float depth, uint2 seed, uint first, uint rays, float sharedRay)
{
    float3 origin = rayOrigin(position, normal, depth);

    // Publish the key, count and number of unblocked rays as a single atomic word.
    const float3 noise = float3(randomPair(seed, first), randomPair(seed.yx, first).x) - 0.5;
    // A cell spanning multiple pixels would correlate their noise. Close
    // surfaces accumulate independent rays until the filtered signal settles.
    const float footprint = 2 * depth * Size.z / (Viewport.w * abs(ProjectionXY.y));
    const float limit = min(.025, Settings.x * .032);
    if (footprint < .5 * limit)
        return openShare(position, normal, depth, seed, first, rays, sharedRay);
    const uint level = uint(footprint < limit);
    const float width = level ? .5 * limit : limit;
    uint2 key = surfaceKey(origin + (noise - normal * dot(normal, noise)) * width, normal, width, level);
    uint before;
    InterlockedOr(Samples[0][key.x], 0, before);
    uint tally = (before & 0xfffff000) == key.y ? before & 4095 : 0;
    uint count = tally >> 6;
    uint open = tally & 63;
#ifdef METRICS
    const uint retained = count;
#endif
    if (count < 60 && count + rays <= 63)
    {
        open += uint(round(openShare(position, normal, depth, key, count, rays, sharedRay, false) * rays));
        count += rays;
        uint observed;
        InterlockedCompareExchange(Samples[0][key.x], before, key.y | (count << 6) | open, observed);
    }
#ifdef METRICS
    reuse = float(retained) / count;
#endif
    return float(open) / count;
}
