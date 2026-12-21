// ReSTIR GI: spatiotemporal resampling of diffuse bounce paths.
// Each receiver keeps one path vertex with its unbiased contribution weight
// and confidence. The fresh bounce competes with the receiver's reprojected
// reservoir and with neighbouring reservoirs of the previous frame. Reused
// vertices are reconnected to this receiver with the solid angle Jacobian
// and evaluated for its normal and the air between them. A reused winner is
// traced again, since visibility never crosses receivers. A path lit by a
// live light follows that light's radiance from frame to frame, and the
// paths around a receiver tell how far its diffuse history has to follow.
#pragma once
#include "ReservoirTable.hlsli"

static bool s_BounceStale = false;            // a light appeared within the bounce reach
static float3 s_BounceBefore = 0;             // light of the stored paths in the previous frame
static float3 s_BounceAfter = 0;              // light of the same paths now
static const float s_BounceConfidence = 20;   // confidence limit of a bounce reservoir, in fresh paths
static const float s_RestConfidence = 4;      // confidence from which a receiver may skip a fresh path

struct PathVertex
{
    float3 position; // bounce hit, or direction for the sky
    float3 normal;   // facing the receiver that found it, zero for the sky
    float3 radiance; // leaving the hit, before extinction in the air
    uint light;      // live light that the hit was lit by, counted from one, or zero
    float share;     // part of the radiance that comes from that light
    float3 past;     // radiance in the previous frame
};

// The live lights of the previous frame follow the changes: each has its
// radiance now over its radiance then, and its place now, counted from one.
// One that went out has neither.
void followLight(inout PathVertex vertex)
{
    vertex.past = vertex.radiance;
    if (!vertex.light)
        return;
    const float4 heir = vertex.light <= Cells.w ? asfloat(emitters.Load4(Counts.x * 64 + Counts.y * 32 + (vertex.light - 1) * 16)) : 0;
    const float rest = 1 - vertex.share, lit = vertex.share * brightness(heir.rgb);
    // The same limit as a fresh path has, so that a light that flares up
    // cannot turn a path into a spark.
    vertex.radiance = min(vertex.radiance * (rest + vertex.share * heir.rgb), 4);
    vertex.light = lit > 0 ? uint(heir.w) : 0;
    vertex.share = lit > 0 ? lit / (rest + lit) : 0;
}

// A record holds the frame it belongs to in 16 bits. One that old was never
// written since, and its receiver has no surface to reuse it from.
void storeBounce(uint2 cell, PathVertex vertex, float weight, float confidence)
{
    const uint slot = recordSlot(cell, Trace.w, 0);
    const uint2 normal = uint2(round(saturate(packNormal(vertex.normal) * .5 + .5) * 65534));
    reservoirRecords[slot] = uint4(asuint(vertex.position), any(vertex.normal != 0) ? normal.x | (normal.y << 16) : ~0u);
    reservoirRecords[slot + 1] = uint4(f32tof16(vertex.radiance.r) | (f32tof16(vertex.radiance.g) << 16),
                                       f32tof16(vertex.radiance.b) | (uint(round(confidence)) << 16) | (vertex.light << 24), asuint(weight),
                                       ((Trace.w + 1) & 65535u) | (uint(round(saturate(vertex.share) * 65535)) << 16));
}

// The record must have been written in the previous frame.
bool loadBounce(int2 cell, out PathVertex vertex, out float weight, out float confidence)
{
    const uint slot = recordSlot(uint2(cell), Trace.w ^ 1, 0);
    const uint4 b = reservoirRecords[slot + 1];
    const uint4 a = reservoirRecords[slot];
    vertex.position = asfloat(a.xyz);
    vertex.normal = a.w == ~0u ? 0 : unpackNormal(float2(a.w & 65535u, a.w >> 16) / 32767 - 1);
    vertex.radiance = float3(f16tof32(b.x), f16tof32(b.x >> 16), f16tof32(b.y));
    vertex.light = b.y >> 24;
    vertex.share = (b.w >> 16) * (1. / 65535);
    confidence = (b.y >> 16) & 255u;
    weight = asfloat(b.z);
    followLight(vertex);
    return (b.w & 65535u) == (Trace.w & 65535u) && weight >= 0 && confidence > 0 && all(isfinite(vertex.radiance));
}

// Part of the vertex's radiance that the receiver takes up, per solid angle.
float transport(PathVertex vertex, float3 origin, float3 normal, out float3 direction, out float distance)
{
    if (all(vertex.normal == 0))
    {
        direction = vertex.position;
        distance = s_Horizon;
        return saturate(dot(normal, direction)) / 3.14159265;
    }
    const float3 offset = vertex.position - origin;
    distance = length(offset);
    direction = offset / max(distance, 1e-4);
    // The diffuse surface emits only on the side it was found from.
    if (dot(vertex.normal, direction) >= 0)
        return 0;
    return saturate(dot(normal, direction)) / 3.14159265 * exp(-Air.y * distance);
}

// Integrand over the receiver's hemisphere in solid angle. The cosine
// density of a fresh bounce cancels it to the radiance of the traced path.
float3 bounceIntegrand(PathVertex vertex, float3 origin, float3 normal, out float3 direction, out float distance)
{
    return vertex.radiance * transport(vertex, origin, normal, direction, distance);
}

static const float s_ReconnectionNear = .1;   // closest reusable path vertex, in metres
static const float s_ReconnectionRange = 2;   // largest Jacobian of a reconnection, and its reciprocal

// Solid angle Jacobian of the path vertex seen from another receiver, or
// zero where it may not be reused. Near a corner the receivers of one plane
// see the vertex at very different distances and angles. Its Jacobian then
// varies with the sampling jitter, and resampling keeps its largest values.
float reconnection(PathVertex vertex, float3 from, float3 to)
{
    if (all(vertex.normal == 0))
        return 1;
    const float3 a = from - vertex.position, b = to - vertex.position;
    const float near = dot(a, a), far = dot(b, b);
    if (min(near, far) < s_ReconnectionNear * s_ReconnectionNear)
        return 0;
    const float before = abs(dot(vertex.normal, a)) * rsqrt(max(near, 1e-8));
    const float after = abs(dot(vertex.normal, b)) * rsqrt(max(far, 1e-8));
    return after / max(before, 1e-4) * near / max(far, 1e-8);
}

// Visibility of a reused vertex over the extent of the bounce ray that found
// it. Below the horizon a bounce ends at its reach, where a miss counts as
// sky, so a sky vertex below the horizon is not tested against the ground.
bool reconnects(PathVertex vertex, float3 origin, float3 normal)
{
    float3 way;
    float span;
    bounceIntegrand(vertex, origin, normal, way, span);
    return visible(origin, way, all(vertex.normal == 0) ? (way.y > 0 ? s_Horizon : Filter.z) : max(.003, span - .02));
}

bool reconnectable(float jacobian)
{
    return jacobian * s_ReconnectionRange >= 1 && jacobian <= s_ReconnectionRange;
}

// Candidates are weighted by confidence. A balance heuristic over the
// receivers would need each one's visibility of every candidate: without
// it, a path hidden from a neighbour behind grass blades counts as one that
// neighbour could have drawn, and foliage darkens by a quarter.
float3 resampledBounce(uint2 cell, float3 position, float3 origin, float3 normal, float depth, out float distance)
{
    const uint seed = hash(cell.x + cell.y * Grid.x) ^ hash(Trace.w);
    float3 way, receiver, surface;
    float span, weight, count;
    float2 lattice;
    int2 q;
    PathVertex vertex;
    const bool history = !s_BounceStale && previousLattice(position, lattice);
    float3 before = 0, after = 0;
    // The reservoir of the reprojected receiver. It samples this receiver's
    // surface within a cell, so its Jacobian differs from one only by the
    // sampling jitter. A weight carried across frames would compound that
    // difference. Only this reservoir is stored: spatial winners would carry
    // a neighbour's Jacobian into later frames.
    float past = 0, trusted = 0;
    if (history && reusableCell(lattice, 0, seed, position, normal, depth, q, receiver, surface) && loadBounce(q, vertex, weight, count) &&
        reconnection(vertex, origin, origin) > 0)
    {
        const float taken = transport(vertex, origin, normal, way, span);
        past = brightness(vertex.radiance * taken);
        trusted = min(count, s_BounceConfidence);
        before = vertex.past * (taken * weight * trusted);
        after = vertex.radiance * (taken * weight * trusted);
    }
    PathVertex chosen = vertex;
    float chosenTarget = past;
    float total = trusted > 0 ? past * weight * trusted : 0;
    float confidence = trusted;
    bool reused = true;
    distance = s_Horizon;
    // A receiver whose reservoir still lights it takes a fresh path every other
    // frame. Whole workgroups alternate, so that no lane waits for another's rays.
    const bool resting = total > 0 && trusted >= s_RestConfidence && (((cell.x >> 3) + (cell.y >> 3) + Trace.w) & 1) != 0;
    if (!resting)
    {
        const float3 direction = cosineDirection(normal, diffuseSample(cell, Trace.w));
        float3 facing;
        PathVertex fresh;
        const float3 gain = bounce(origin, direction, seed, distance, facing, fresh.light, fresh.share);
        const bool sky = all(facing == 0);
        fresh.position = sky ? direction : origin + direction * distance;
        fresh.normal = facing;
        // Clamp the path as the regular estimate clamps each sample, so a rare
        // spark cannot persist for the whole confidence of a reservoir.
        fresh.radiance = sky ? min(gain, 4) : min(gain, 4) * exp(Air.y * distance);
        const float density = saturate(dot(normal, direction)) / 3.14159265;
        const float target = brightness(bounceIntegrand(fresh, origin, normal, way, span));
        const float mass = total;
        total += density > 0 ? target / density : 0;
        confidence += 1;
        if (!(mass > 0 && uniformDraw(seed ^ 0xc2b2ae35u) * total < mass))
        {
            chosen = fresh;
            chosenTarget = target;
            reused = false;
        }
    }
    // A reused vertex hidden from this receiver contributes nothing this
    // frame. Replacing it with a visible path would brighten every partly
    // occluded receiver. Its reservoir is stored unchanged: in foliage the
    // jittered receiver sees a vertex only in some frames, and a reservoir
    // emptied by one hidden frame would darken it.
    const float stored = chosenTarget > 0 ? total / (confidence * chosenTarget) : 0;
    storeBounce(cell, chosen, stored, min(confidence, s_BounceConfidence));

    // Spatial resampling for this frame's shading: the temporal reservoir
    // and the stored reservoirs of nearby receivers.
    PathVertex shaded = chosen;
    float shadedTarget = chosenTarget;
    float sum = chosenTarget * stored * confidence, votes = confidence;
    bool neighbour = false;
    if (history)
    {
        [loop]
        for (uint k = 1; k <= s_ReuseNeighbours; ++k)
        {
            if (!reusableCell(lattice, k, seed, position, normal, depth, q, receiver, surface) || !loadBounce(q, vertex, weight, count))
                continue;
            const float jacobian = reconnection(vertex, receiver, origin);
            if (!reconnectable(jacobian))
                continue;
            // Count only a path this receiver could have drawn. One behind
            // its surface says nothing about the light here.
            const float taken = transport(vertex, origin, normal, way, span);
            const float target = brightness(vertex.radiance * taken);
            const float mass = target * weight * jacobian;
            // Neighbours share the confidence of one reservoir.
            const float m = min(count, s_BounceConfidence / s_ReuseNeighbours);
            before += vertex.past * (taken * weight * jacobian * m);
            after += vertex.radiance * (taken * weight * jacobian * m);
            if (!(mass > 0))
                continue;
            votes += m;
            sum += mass * m;
            if (uniformDraw(seed ^ (0x27d4eb2fu + k)) * sum < mass * m)
            {
                shaded = vertex;
                shadedTarget = target;
                neighbour = reused = true;
            }
        }
    }
    s_BounceBefore = before / votes;
    s_BounceAfter = after / votes;
    // Only the shaded path is traced: a temporal winner that a neighbour
    // displaces is never tested.
    if (!(shadedTarget > 0) || (reused && !reconnects(shaded, origin, normal)))
        return 0;
    // The temporal path keeps its own weight. The fresh path is visible by
    // construction and reused ones are not, so the combined weight falls
    // short wherever neighbours' paths are often hidden: under trees it
    // darkened the bounce by a fifth, against a tenth with this weight.
    return bounceIntegrand(shaded, origin, normal, way, span) * (neighbour ? sum / (votes * shadedTarget) : stored);
}
