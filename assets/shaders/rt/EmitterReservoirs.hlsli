// ReSTIR DI: spatiotemporal resampling of every local emitter.
// A fresh reservoir enumerates each emitter in reach once, in proportion to
// its unshadowed irradiance. It competes with the receiver's reprojected
// reservoir and neighbouring reservoirs of the previous frame, each
// re-evaluated at this receiver. Only the winner is traced. A shadowed
// winner keeps its confidence without weight, so the reservoirs learn which
// emitters a receiver sees. The estimate is stochastic and joins the
// filtered diffuse history instead of the direct image. Flames flicker every
// frame and stay exact in the direct image, which follows them immediately.
#pragma once
#include "ReservoirTable.hlsli"

// Every fresh reservoir already weighs each emitter in reach. Reuse adds
// visibility learned elsewhere, which one neighbour carries at a third of the cost.
static const uint s_EmitterNeighbours = 1;

// Emitters are matched by position across frames: the list is rebuilt
// every frame and live sources may change their place in it.
uint emitterIdentity(Emitter source)
{
    return hash(asuint(source.position.x) ^ hash(asuint(source.position.y) ^ hash(asuint(source.position.z)))) & ~255u;
}

// Confidence is stored in eighths below the identity.
void storeEmitter(uint2 cell, uint index, uint identity, float weight, float confidence)
{
    reservoirRecords[recordSlot(cell, Trace.w, s_EmitterRecord)] = uint4(index, asuint(weight), identity | uint(round(confidence * 8)), Trace.w + 1);
}

float3 resampledEmitters(uint2 cell, float3 position, float3 origin, float3 normal, float depth)
{
    const uint seed = hash(cell.x + cell.y * Grid.x) ^ hash(Trace.w ^ 0x68e31da4u);
    uint cursor = 0, chosen = 0, count = 0;
    float total = 0, chosenTarget = 0;
    Emitter source;
    while (nextEmitter(cursor, Counts.x, origin, origin, source))
    {
        const float target = plume(source) ? 0 : importance(origin, normal, source);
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
    // add noise: it is shaded exactly, and the fresh reservoir is stored for
    // neighbours to reuse. Two would cost twice the queries, and paired
    // fixtures cover many receivers. Both estimates share one evaluation.
    const bool exact = count <= 1;
    float confidence = 1;
    float2 lattice;
    if (!exact && previousLattice(position, lattice))
    {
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
            // The list can shrink between frames. The change records that
            // follow it carry the positions of vanished lights, so an index
            // past its end would match their identity.
            if (weight > 0 && address < Counts.x && nextEmitter(address, address + 1, origin, origin, source) && emitterIdentity(source) == (record.z & ~255u) && !plume(source))
                target = importance(origin, normal, source);
            // Shadowed and empty reservoirs count as evidence of darkness. A
            // lit one counts only if its emitter reaches this receiver: else
            // it could not have been drawn here and would only dilute the rest.
            if (weight > 0 && !(target > 0))
                continue;
            // Neighbours share the confidence of one reservoir.
            const float m = min((record.z & 255u) / 8., k ? s_ReuseConfidence / s_EmitterNeighbours : s_ReuseConfidence);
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
        storeEmitter(cell, 0, 0, 0, limit);
        return 0;
    }
    const float weight = total / (confidence * chosenTarget);
    cursor = chosen;
    nextEmitter(cursor, chosen + 1, origin, origin, source);
    // A resampled winner joins the filtered diffuse history, which integrates
    // its aperture over frames as it does the choice of emitter. One opposite
    // pair, at a point moving on a low-discrepancy sequence per receiver,
    // replaces the fixed pattern that an exact estimate needs.
    const uint base = hash(cell.x + cell.y * Grid.x);
    const float2 u = frac(float2(base >> 8, hash(base) >> 8) * (1. / 16777216) + float(Trace.w & 4095u) * float2(.75487767, .56984029));
    s_Aperture = sqrt(u.x) * float2(cos(6.2831853 * u.y), sin(6.2831853 * u.y));
    s_MovingAperture = !exact;
    const uint pairs = s_PenumbraPairs;
    if (!exact)
        s_PenumbraPairs = 1;
    // Flames never enter the reservoirs.
    const float3 light = fixture(origin, normal, source);
    s_PenumbraPairs = pairs;
    s_MovingAperture = false;
    storeEmitter(cell, chosen, emitterIdentity(source), any(light > 0) ? weight : 0, limit);
    return light * weight;
}

// The exact direct term left beside the reservoirs.
float3 flames(float3 origin, float3 normal)
{
    float3 sum = 0;
    // Flames are live sources, which follow the static tree.
    uint cursor = Options.w;
    Emitter source;
    while (nextEmitter(cursor, Counts.x, origin, origin, source))
    {
        if (plume(source))
            sum += source.colour.rgb * flameIrradiance(origin, normal, source);
    }
    return sum;
}
