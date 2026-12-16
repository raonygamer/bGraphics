#pragma once

// One 8x8 group shares a three-cell apron. Only the unfiltered sky ray
// participates. Neither local illumination nor diffuse history is blurred.
groupshared float2 s_Blockers[196];
groupshared uint s_Coverage;

void loadBlockers(uint2 group, uint lane)
{
    if (!lane)
        s_Coverage = 0;
    GroupMemoryBarrierWithGroupSync();
    uint states = 0;
    for (uint i = lane; i < 196; i += 64)
    {
        const int2 p = int2(group * 8) + int2(i % 14, i / 14) - 3;
        const float4 guide = Guides.Load(int3(clamp(p, 0, int2(Grid.xy) - 1), 0));
#ifdef WIDE
        const float range = Direct.Load(int3(clamp(p, 0, int2(Grid.xy) - 1), 0)).w;
#else
        const float range = guide.z;
#endif
        s_Blockers[i] = float2(guide.w, range);
        if (guide.w > 0)
            states |= range < 0 ? 3u : (range > 0 ? 1u : 2u);
    }
    InterlockedOr(s_Coverage, states);
    GroupMemoryBarrierWithGroupSync();
}

float obscured(float blocker)
{
    return blocker > 0 ? 1 : -blocker;
}

float penumbra(int2 cell, float4 guide)
{
    const int2 local = (cell & 7) + 3;
    const int centre = local.y * 14 + local.x;
    const float hard = obscured(s_Blockers[centre].y);
    // A uniformly clear or covered tile needs no spatial search.
    if (s_Coverage != 3)
        return hard;
    const float depth = guide.w;
    const float3 normal = unpackNormal(guide.xy);
    // Predict depth on the receiving plane, including steeply sloping floors.
    const float facing = dot(worldDirection(viewRay(samplePixel(cell))), normal);
    const float2 scale = 2 * float(Grid.z) / (Viewport.zw * ProjectionXY.xy);
    const float2 slope = scale * float2(dot(ViewToWorld[0].xyz, normal), -dot(ViewToWorld[1].xyz, normal));
    const float tolerance = rcp(.01 + depth * .004);
    float total = 0, count = 0;
    float partial = 0;
    for (int y = -2; y <= 2; ++y)
        for (int x = -2; x <= 2; ++x)
        {
            const float2 tap = s_Blockers[centre + y * 14 + x];
            const float error = (tap.x - depth) * facing + tap.x * dot(slope, float2(x, y));
            const float w = tap.x > 0 ? saturate(1 - abs(error) * tolerance) : 0;
            total += w * max(0, tap.y);
            count += tap.y > 0 ? w : 0;
            partial += w * saturate(-tap.y);
        }
    // Convolve the projected disk with the sampling footprint. Distant
    // crate shadows can span less than one cell even at maximum softness.
    // Keep a reconstruction footprint there and tighten it at contact.
    const float gap = total / max(.0001, count);
    const float projected = gap * Sun.w / max(.00001, depth * abs(scale.y));
    // Fractional hits carry coverage instead of a distance. Losing the
    // last solid tap along a wire must not collapse the filter to contact.
    const float footprint = lerp(.75, 1.45, max(smoothstep(0, .38, gap), saturate(partial)));
    const float radius = min(3., sqrt(projected * projected + footprint * footprint));

    float shadow = 0, weight = 0;
    const float inverse = rcp((radius + .5) * (radius + .5));
    for (int j = -3; j <= 3; ++j)
        for (int i = -3; i <= 3; ++i)
        {
            const float2 tap = s_Blockers[centre + j * 14 + i];
            const float error = (tap.x - depth) * facing + tap.x * dot(slope, float2(i, j));
            const float disk = saturate(1 - (i * i + j * j) * inverse);
            const float w = tap.x > 0 ? disk * saturate(1 - abs(error) * tolerance) : 0;
            shadow += obscured(tap.y) * w;
            weight += w;
        }
    return shadow / max(weight, 1.);
}
