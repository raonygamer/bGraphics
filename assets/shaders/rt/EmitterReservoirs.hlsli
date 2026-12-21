// ReSTIR DI: spatiotemporal resampling of the level's placed lamps.
// A fresh reservoir enumerates each lamp in reach once, in proportion to
// its unshadowed irradiance. It competes with the receiver's reprojected
// reservoir and neighbouring reservoirs of the previous frame, each
// re-evaluated at this receiver. Only the winner is traced. A shadowed
// winner keeps its confidence without weight, so the reservoirs learn which
// lamps a receiver sees. The estimate is stochastic and joins the filtered
// diffuse history instead of the direct image. Live sources (flames,
// explosions, muzzle flashes, sparks and the game's own lights) change
// faster than that history follows. They stay exact in the direct image,
// which follows them immediately.
#pragma once
#include "ReservoirTable.hlsli"

// Every fresh reservoir already weighs each emitter in reach. Reuse adds
// visibility learned elsewhere, which one neighbour carries at a third of the cost.
static const uint s_EmitterNeighbours = 1;

static bool s_EmitterRests = false; // the receiver's history has settled, so it may repeat its last estimate

// A record holds the lamp's place in the level's light tree, which stays
// put while the level's lights do: the history restarts when they change.
// Confidence is stored in eighths, below the visible share of the lamp.
void storeEmitter(uint2 cell, uint index, float weight, float confidence, float share)
{
    const uint packed = uint(round(confidence * 8)) | (uint(round(saturate(share) * 65535)) << 16);
    reservoirRecords[recordSlot(cell, Trace.w, s_EmitterRecord)] = uint4(index, asuint(weight), packed, Trace.w + 1);
}

float storedConfidence(uint4 record)
{
    return (record.z & 65535u) / 8.;
}

// The last estimate of this receiver, shaded again where it is now. Its lamp
// keeps the visibility found a frame ago, so this takes neither rays nor a
// walk over the lamps.
bool repeatedEmitter(uint2 cell, float3 position, float3 origin, float3 normal, float depth, out float3 light)
{
    light = 0;
    float2 lattice;
    int2 q;
    float3 receiver, surface;
    if (!previousLattice(position, lattice) || !reusableCell(lattice, 0, 0, position, normal, depth, q, receiver, surface))
        return false;
    const uint4 record = reservoirRecords[recordSlot(uint2(q), Trace.w ^ 1, s_EmitterRecord)];
    if (record.w != Trace.w)
        return false;
    const float weight = asfloat(record.y), share = (record.z >> 16) * (1. / 65535);
    if (weight > 0)
    {
        uint address = record.x;
        Emitter source;
        if (address >= Options.w || !nextEmitter(address, address + 1, origin, origin, source))
            return false;
        light = unshadowed(origin, normal, source) * (weight * share);
    }
    storeEmitter(cell, record.x, weight, storedConfidence(record), share);
    return true;
}

float3 resampledEmitters(uint2 cell, float3 position, float3 origin, float3 normal, float depth)
{
    // Workgroups take turns, in the frames in which their bounce is traced.
    float3 last;
    if (s_EmitterRests && (((cell.x >> 3) + (cell.y >> 3) + Trace.w) & 1) == 0 && repeatedEmitter(cell, position, origin, normal, depth, last))
        return last;
    const uint seed = hash(cell.x + cell.y * Grid.x) ^ hash(Trace.w ^ 0x68e31da4u);
    uint cursor = 0, chosen = 0, count = 0;
    float total = 0, chosenTarget = 0;
    Emitter source;
    while (nextEmitter(cursor, Options.w, origin, origin, source))
    {
        const float target = importance(origin, normal, source);
        if (target <= 0)
            continue;
        ++count;
        total += target;
        if (uniformDraw(seed ^ cursor) * total < target)
        {
            chosen = cursor - 1;
            chosenTarget = target;
        }
    }
    // A single emitter in reach would be drawn anyway, and reuse would only
    // add noise: the fresh reservoir is shaded, and stored for neighbours.
    const bool alone = count <= 1;
    float confidence = 1;
    float2 lattice;
    if (!alone && previousLattice(position, lattice))
    {
        [loop]
        for (uint k = 0; k <= s_EmitterNeighbours; ++k)
        {
            int2 q;
            float3 receiver, surface;
            if (!reusableCell(lattice, k, seed, position, normal, depth, q, receiver, surface))
                continue;
            const uint4 record = reservoirRecords[recordSlot(uint2(q), Trace.w ^ 1, s_EmitterRecord)];
            if (record.w != Trace.w)
                continue;
            const float weight = asfloat(record.y);
            float target = 0;
            uint address = record.x;
            if (weight > 0 && address < Options.w && nextEmitter(address, address + 1, origin, origin, source))
                target = importance(origin, normal, source);
            // Shadowed and empty reservoirs count as evidence of darkness. A
            // lit one counts only if its emitter reaches this receiver: else
            // it could not have been drawn here and would only dilute the rest.
            if (weight > 0 && !(target > 0))
                continue;
            // Neighbours share the confidence of one reservoir.
            const float m = min(storedConfidence(record), k ? s_ReuseConfidence / s_EmitterNeighbours : s_ReuseConfidence);
            confidence += m;
            const float mass = target * weight * m;
            if (!(mass > 0))
                continue;
            total += mass;
            if (uniformDraw(seed ^ (0xc2b2ae35u + k)) * total < mass)
            {
                chosen = record.x;
                chosenTarget = target;
            }
        }
    }
    const float limit = min(confidence, s_ReuseConfidence);
    if (!(chosenTarget > 0))
    {
        storeEmitter(cell, 0, 0, limit, 0);
        return 0;
    }
    const float weight = total / (confidence * chosenTarget);
    cursor = chosen;
    nextEmitter(cursor, chosen + 1, origin, origin, source);
    // The winner joins the filtered diffuse history, which integrates its
    // aperture over frames as it does the choice of emitter. One opposite
    // pair, at a point moving on a low-discrepancy sequence per receiver,
    // replaces the fixed pattern that the direct image needs.
    const uint base = hash(cell.x + cell.y * Grid.x);
    const float2 u = frac(float2(base >> 8, hash(base) >> 8) * (1. / 16777216) + float(Trace.w & 4095u) * float2(.75487767, .56984029));
    s_Aperture = sqrt(u.x) * float2(cos(6.2831853 * u.y), sin(6.2831853 * u.y));
    s_MovingAperture = true;
    const uint pairs = s_PenumbraPairs;
    s_PenumbraPairs = 1;
    // Accumulate the unoccluded share from the same tube segments and falloff.
    float3 whole;
    const float3 light = fixture(origin, normal, source, whole);
    s_PenumbraPairs = pairs;
    s_MovingAperture = false;
    storeEmitter(cell, chosen, any(light > 0) ? weight : 0, limit, brightness(light) / max(1e-6, brightness(whole)));
    return light * weight;
}

// The exact direct term of the live sources, which follow the level's
// light tree. A flame takes its pairs over the plume, any other source one
// ray to its centre, as a faint fixture does. Every ray shares one traversal.
float3 liveLights(float3 origin, float3 normal)
{
    float3 sum = 0;
    uint cursor = Options.w;
    Emitter source;
    while (nextEmitter(cursor, Counts.x, origin, origin, source))
    {
        const bool flame = plume(source);
        float3 ray;
        float distance;
        // A flame's pivot can be hidden behind the rim that its plume rises above.
        const uint count = flame ? max(1u, aperturePairs(falloff(origin, source, ray, distance), source)) * 2 : 1;
        // A contribution too faint to show takes no ray, as in fixture().
        const float least = flame ? 0 : .001 / max(source.colour.r, max(source.colour.g, source.colour.b));
        float light = 0;
        for (uint i = 0; i < count; ++i)
        {
            const float weight = flame ? falloff(origin, source, ray, distance, flameOffset(source, i, count)) : falloff(origin, source, ray, distance);
            const float share = weight * saturate(dot(normal, ray));
            if (share > least && visible(origin, ray, max(.003, distance - (flame ? .002 : emitterBias(source)))))
                light += share;
        }
        sum += source.colour.rgb * (light / count);
    }
    return sum;
}
