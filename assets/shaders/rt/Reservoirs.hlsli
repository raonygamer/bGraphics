// ReSTIR DI for overlapping static fixtures. A fresh reservoir enumerates
// its candidates exactly once. Reuse is restricted to identical support,
// with the chosen light evaluated at the new receiver before the merge.
#pragma once

struct Reservoir
{
    uint index;
    float weight; // inverse selection probability
    uint support;
    uint frame;
};
RWStructuredBuffer<Reservoir> reservoirs : register(u10);

uint sampleSlot(uint2 cell, uint frame)
{
    return ((frame & 1) * Grid.y + cell.y) * Grid.x + cell.x;
}

// The frame after a pan resolves stationary receivers exactly. A random
// visibility decision must never be locked in by the converged light cache.
bool sampledLastFrame(uint2 cell)
{
    return Grid.w && Trace.w && reservoirs[sampleSlot(cell, Trace.w ^ 1)].frame == Trace.w;
}

float importance(float3 origin, float3 normal, Emitter source)
{
    float3 light;
    if (source.tubes.w > 0)
        light = tubeIrradiance(origin, normal, source, false);
    else
    {
        float3 direction;
        float distance;
        light = source.colour.rgb * (falloff(origin, source, direction, distance) * saturate(dot(normal, direction)));
    }
    const float power = max(light.r, max(light.g, light.b));
    return power < .001 ? 0 : power;
}

float draw(uint seed)
{
    return (hash(seed) >> 8) * (1. / 16777216);
}

float3 resampled(uint2 cell, float3 position, float3 origin, float3 normal)
{
    const uint limit = Options.w;
    const uint seed = hash(cell.x + cell.y * Grid.x) ^ hash(Trace.w);
    uint cursor = 0;
    uint count = 0, support = 0, chosen = 0;
    float total = 0, density = 0;
    Emitter source;
    while (nextEmitter(cursor, limit, origin, origin, source))
    {
        const float target = importance(origin, normal, source);
        // Strong contributors and all live sources keep exact shadows.
        if (target <= 0 || target > .04)
            continue;
        support = hash(support ^ cursor);
        ++count;
        total += target;
        if (draw(seed ^ cursor) * total < target)
        {
            chosen = cursor - 1;
            density = target;
        }
    }
    if (count < 3)
        return nearby(origin, normal);

    // Fresh, temporal and spatial reservoirs each represent one normalized
    // estimate of the same sum. Cap their weight by giving each one vote.
    float votes = 1;
    if (Grid.w && Trace.w)
    {
        const float3 old = mul(float4(position, 1), OldView).xyz;
        const float2 ndc = old.xy / max(old.z, .01) * OldLens.xy + OldLens.zw;
        const float2 screen = (ndc * float2(.5, -.5) + .5) * Viewport.zw;
        const int2 prior = int2(round((screen - float(Grid.z / 2) - .5) / Grid.z));
        const int2 side = seed & 1 ? int2(1, 0) : int2(0, 1);
        for (uint i = 0; i < 2; ++i)
        {
            const int2 q = prior + (i ? (seed & 2 ? side : -side) : 0);
            if (old.z <= .01 || any(q < 0) || any(q >= int2(Grid.xy)))
                continue;
            const Reservoir candidate = reservoirs[sampleSlot(q, Trace.w ^ 1)];
            if (candidate.frame != Trace.w || candidate.support != support || candidate.index >= Options.w)
                continue;
            const float4 guide = Previous.Load(int3(q, 0));
            if (abs(guide.w - old.z) > .02 + .01 * old.z || dot(unpackNormal(guide.xy), normal) < .97)
                continue;
            uint address = candidate.index;
            if (!nextEmitter(address, address + 1, origin, origin, source))
                continue;
            const float target = importance(origin, normal, source);
            if (target <= 0 || target > .04)
                continue;
            const float mass = target * candidate.weight;
            total += mass;
            votes += 1;
            if (draw(seed ^ (0x80000000u + i)) * total < mass)
            {
                chosen = candidate.index;
                density = target;
            }
        }
    }
    Reservoir result = { chosen, total / (votes * density), support, Trace.w + 1 };
    reservoirs[sampleSlot(cell, Trace.w)] = result;

    // No visibility or colour crosses frames. Trace the winner again against
    // this frame's geometry, alongside the exact strong and transient lights.
    float3 sum = 0;
    cursor = 0;
    while (nextEmitter(cursor, Counts.x, origin, origin, source))
    {
        const bool selected = cursor == chosen + 1;
        if (cursor <= limit && !selected && importance(origin, normal, source) <= .04)
            continue;
        sum += local(origin, normal, source) * (selected ? result.weight : 1);
    }
    return sum;
}
