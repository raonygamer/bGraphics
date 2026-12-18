#pragma once

// One 8x8 group shares an apron of three taps. Only the unfiltered sky ray
// participates. Neither local illumination nor diffuse history is blurred.
// On the lattice a tap is a cell. A sun ray traced at every pixel takes its
// taps a lattice step apart: the penumbra reaches as far, and each pixel
// keeps its own ray at the centre. A step spans at most four pixels.
#ifdef PIXEL
groupshared float2 s_Blockers[1024];

uint tapStep()
{
    return Grid.z;
}

int2 tapLimit()
{
    return int2(Viewport.zw);
}

float2 tapPixel(int2 tap)
{
    return tap + .5;
}
#else
groupshared float2 s_Blockers[196];

uint tapStep()
{
    return 1;
}

int2 tapLimit()
{
    return int2(Grid.xy);
}

float2 tapPixel(int2 tap)
{
    return samplePixel(tap);
}
#endif
groupshared uint s_Coverage;

uint tileWidth()
{
    return 8 + 6 * tapStep();
}

void loadBlockers(uint2 group, uint lane)
{
    if (!lane)
        s_Coverage = 0;
    GroupMemoryBarrierWithGroupSync();
    uint states = 0;
    const uint width = tileWidth();
    for (uint i = lane; i < width * width; i += 64)
    {
        const int2 p = clamp(int2(group * 8 + uint2(i % width, i / width)) - int(3 * tapStep()), 0, tapLimit() - 1);
        const float4 guide = Guides.Load(int3(p, 0));
#ifdef WIDE
        const float range = Direct.Load(int3(p, 0)).w;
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
    const int step = tapStep();
    const int row = tileWidth() * step;
    const int2 local = (cell & 7) + 3 * step;
    const int centre = local.y * tileWidth() + local.x;
    const float hard = obscured(s_Blockers[centre].y);
    // A uniformly clear or covered tile needs no spatial search.
    if (s_Coverage != 3)
        return hard;
    const float depth = guide.w;
    const float3 normal = unpackNormal(guide.xy);
    // Predict depth on the receiving plane, including steeply sloping floors.
    const float3 ray = worldDirection(viewRay(tapPixel(cell)));
    const float facing = dot(ray, normal);
    const float2 scale = 2 * float(Grid.z) / (Viewport.zw * ProjectionXY.xy);
    const float2 slope = scale * float2(dot(ViewToWorld[0].xyz, normal), -dot(ViewToWorld[1].xyz, normal));
    const float tolerance = rcp(.01 + depth * .004);
    float total = 0, count = 0;
    for (int y = -2; y <= 2; ++y)
        for (int x = -2; x <= 2; ++x)
        {
            const float2 tap = s_Blockers[centre + y * row + x * step];
            const float error = (tap.x - depth) * facing + tap.x * dot(slope, float2(x, y));
            const float w = tap.x > 0 ? saturate(1 - abs(error) * tolerance) : 0;
            total += w * max(0, tap.y);
            count += tap.y > 0 ? w : 0;
        }
    // A solar disk of angular radius a projects a radius gap * tan(a)
    // perpendicular to the light. A screen cell subtends a much longer
    // strip of a floor in the distance than a cell at the viewer's feet.
    if (count == 0 || abs(facing) < .0001)
        return hard;
    const float radius = (total / count) * Sun.w;
    float3 dx = depth * (scale.x * ViewToWorld[0].xyz - ray * (slope.x / facing));
    float3 dy = depth * (-scale.y * ViewToWorld[1].xyz - ray * (slope.y / facing));
    dx -= Sun.xyz * dot(Sun.xyz, dx);
    dy -= Sun.xyz * dot(Sun.xyz, dy);
    // M maps offsets squared into the light plane. Broaden the disk by
    // the integration footprint of one ray, then invert r² M⁻¹ + s² I.
    // A pixel covers a step's square fraction of a cell.
    const float3 metric = float3(dot(dx, dx), dot(dx, dy), dot(dy, dy));
    const float determinant = max(0, metric.x * metric.z - metric.y * metric.y);
    const float rr = radius * radius;
    const float ss = .55 / (step * step);
    const float3 ellipse = (rr * metric + ss * determinant * float3(1, 0, 1)) /
        max(1e-20, rr * rr + rr * ss * (metric.x + metric.z) + ss * ss * determinant);
    float shadow = 0, weight = 0;
    for (int j = -3; j <= 3; ++j)
        for (int i = -3; i <= 3; ++i)
        {
            const float2 tap = s_Blockers[centre + j * row + i * step];
            const float error = (tap.x - depth) * facing + tap.x * dot(slope, float2(i, j));
            const float r2 = dot(float3(i * i, 2 * i * j, j * j), ellipse);
            const float disk = saturate(2 - 2 * r2);
            const float w = tap.x > 0 ? disk * saturate(1 - abs(error) * tolerance) : 0;
            shadow += obscured(tap.y) * w;
            weight += w;
        }
    return shadow / max(weight, 1.);
}
