// Rays over the hemisphere above a surface, into the level.
#pragma once
#include "Effect.hlsli"

#include "Coverage.hlsli"
#include "Mesh.hlsli"

RaytracingAccelerationStructure Scene : register(t0);

#ifdef METRICS
[[vk::image_format("rg16f")]] RWTexture2D<float2> Metrics : register(u5);
static uint queries, candidates;
static float reuse;
#endif

// The raster alpha test has already selected a wire or slat. Read its
// actual plane instead of testing the mask again at a different mip.
float3 cardNormal(ByteAddressBuffer data, uint primitive)
{
    const uint2 offsets = data.Load2(0);
    const uint3 vertices = data.Load3(offsets.y + primitive * 12) * 24 + offsets.x;
    const float3 a = asfloat(data.Load3(vertices.x));
    return cross(asfloat(data.Load3(vertices.y)) - a, asfloat(data.Load3(vertices.z)) - a);
}

// The driver gives each query object its own traversal stack in shared
// memory, which limits how many waves can run. Every query here completes,
// and its committed hit is read, before the next one starts, so all of them
// share one object, private to the invocation.
static RayQuery<RAY_FLAG_NONE> s_Query;

// Instance mask of visibility rays: AO, shadows and light visibility. A
// first-person receiver adds the held model, mask 8, so the hands and the
// weapon occlude and shadow each other. They never occlude the world.
static uint s_Visibility = 1;

// When adjacent samples see different surfaces, a camera-facing hemisphere
// can point into the very floor that produced the depth sample. Intersect
// only a short segment around that sample. Moving instances have no
// corresponding triangle in the opaque unit streams. A card lies in the
// cutouts, or among the solid triangles where a mesh stands in for it.
bool recoverNormal(float3 position, float depth, inout float3 normal, bool card)
{
    const float3 direction = normalize(position - cameraPosition());
    // All BLAS contain triangles. Both flag sets resolve every hit internally,
    // so one Proceed completes this query even on a cutout.
    const float span = .002 + .0005 * depth;
    RayDesc ray = { position - span * direction, 0, direction, 2 * span };
#ifdef METRICS
    ++queries;
#endif
#ifdef LIGHTING
    // The lighting passes' other traversals set their register peak, and a
    // second copy of this one cost more than the run-time flags.
    s_Query.TraceRayInline(Scene, card ? RAY_FLAG_FORCE_OPAQUE : RAY_FLAG_CULL_NON_OPAQUE, card ? 5 : 1, ray);
    s_Query.Proceed();
#else
    // Constant flags let each traversal drop the handling the other needs.
    // With the card case selected at run time, masked AO needed 16 more
    // registers and lost a quarter of its waves.
    if (card)
    {
        s_Query.TraceRayInline(Scene, RAY_FLAG_FORCE_OPAQUE, 5, ray);
        s_Query.Proceed();
    }
    else
    {
        s_Query.TraceRayInline(Scene, RAY_FLAG_CULL_NON_OPAQUE, 1, ray);
        s_Query.Proceed();
    }
#endif
    if (s_Query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
        return false;
    const uint unit = streamOf(s_Query.CommittedInstanceID(), s_Query.CommittedGeometryIndex());
    if (card && (unit == 3 || unit == 4 || unit >= 16))
    {
        uint face = s_Query.CommittedPrimitiveIndex();
        uint slot = unit;
        resolveMask(slot, face);
        float3 n = slot == 3 ? cardNormal(Masks[0], face) : cardNormal(Masks[1], face);
        if (unit >= 16)
            n = mul(n, (float3x3)s_Query.CommittedWorldToObject3x4());
        if (dot(n, n) <= 0)
            return false;
        normal = normalize(dot(n, direction) > 0 ? -n : n);
        return true;
    }
    if (unit >= 2)
        return false;
    normal = faceNormal(unit, s_Query.CommittedPrimitiveIndex(), direction);
    return true;
}

uint hash(uint value)
{
    value = value * 747796405u + 2891336453u;
    value = ((value >> ((value >> 28u) + 4u)) ^ value) * 277803737u;
    return (value >> 22u) ^ value;
}

// a low discrepancy sequence over time and rays, shifted differently for every texel
float2 randomPair(uint2 texel, uint index)
{
    const uint seed = hash(texel.x + hash(texel.y));
    const float2 shift = float2(seed & 0xFFFF, seed >> 16) / 65536.0;
    return frac(shift + index * float2(0.7548776662, 0.5698402909));
}

float3 cosineDirection(float3 normal, float2 random)
{
    // a point on a sphere around the normal's tip is cosine distributed about the normal
    const float height = 1 - 2 * random.x;
    const float radius = sqrt(saturate(1 - height * height));
    const float angle = 6.283185307 * random.y;
    return normalize(normal + float3(radius * cos(angle), radius * sin(angle), height) * 0.999);
}

float3 rayOrigin(float3 position, float3 normal, float depth)
{
    return position + normal * (0.01 + depth * 0.002);
}

// The share of rays from a surface point that leave the occlusion radius without meeting the level. The
// sequence is carried on from the given index, shifted differently for every seed.
float openShare(float3 position, float3 normal, float depth, uint2 seed, uint first, uint rays, float sharedRay = -1, bool integrate = true)
{
    RayDesc ray;
    ray.Origin = rayOrigin(position, normal, depth);
    ray.TMin = 0;
    ray.TMax = Settings.x;
    // The three preset samples are spaced by a little under a quarter of
    // the sphere height. Visit the northernmost first across neighbouring
    // lanes without changing a single sample index or the accumulated tally.
    uint offset = 0;
    if (rays == 3)
        offset = min(2u, uint(randomPair(seed, first).x / (1 - .7548776662)));
    float open = max(0, sharedRay);
    const float radius = integrate ? depth / (Viewport.w * abs(ProjectionXY.y)) : 0;
    for (uint i = uint(sharedRay >= 0); i < rays; ++i)
    {
        const uint sample = rays == 3 && sharedRay < 0 ? (offset + 3 - i) % 3 : i;
        ray.Direction = cosineDirection(normal, randomPair(seed, first + sample));
        // Private to this invocation. Sequential inlined calls can share one
        // traversal stack. TraceRayInline initializes it afresh for every ray.
        static RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
#ifdef METRICS
        ++queries;
#endif
        query.TraceRayInline(Scene, RAY_FLAG_NONE, s_Visibility, ray);
        float clear = 1;
        while (query.Proceed())
        {
#ifdef METRICS
            ++candidates;
#endif
            if (query.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE)
                continue;
            clear *= 1 - coverage(streamOf(query.CandidateInstanceID(), query.CandidateGeometryIndex()), query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics(), radius, true);
            if (clear < 1. / 255.)
                query.CommitNonOpaqueTriangleHit();
        }
        open += query.CommittedStatus() == COMMITTED_NOTHING ? clear : 0;
    }
    return open / rays;
}
