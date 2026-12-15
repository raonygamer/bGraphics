#pragma once
#include "Lighting.hlsli"
#include "../Emitters.hlsli"
#include "Rays.hlsli"
#include "Surface.hlsli"
#include "Mesh.hlsli"

static const float s_Horizon = 180;

// Opaque blockers carry positive distances. Negative values encode the
// integrated coverage of cutouts along an otherwise clear sun ray.
float blocker(float3 origin, float3 direction, float distance, float pixelRadius = 0)
{
    RayDesc ray = { origin, .002, direction, distance };
    // Private to this invocation. Sequential inlined calls can share one
    // traversal stack. TraceRayInline initializes it afresh for every ray.
    static RayQuery<RAY_FLAG_NONE> query;
    // Only finite-source shadows need the nearest blocker. A traversal's
    // first accepted triangle can lie well behind a small foreground caster.
    query.TraceRayInline(Scene, pixelRadius > 0 ? RAY_FLAG_NONE : RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 1, ray);
    float clear = 1;
    while (query.Proceed())
    {
        if (query.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE)
            continue;
        const float radius = pixelRadius > 0 ? max(pixelRadius, Sun.w * query.CandidateTriangleRayT()) : 0;
        const float fraction = coverage(query.CandidateInstanceID(), query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics(), radius);
        if (fraction >= 1)
            query.CommitNonOpaqueTriangleHit();
        else
            clear *= 1 - fraction;
    }
    if (query.CommittedStatus() == COMMITTED_NOTHING)
        return clear - 1;
    return query.CommittedRayT();
}

bool visible(float3 origin, float3 direction, float distance)
{
    return blocker(origin, direction, distance) == 0;
}

// Direct point or spot irradiance, limited to the visible part of the emitter's range.
float falloff(float3 origin, Emitter source, out float3 direction, out float distance)
{
    const float3 offset = source.position.xyz - origin;
    const float squared = dot(offset, offset);
    direction = 0;
    distance = 0;
    if (squared >= source.position.w * source.position.w || squared < .0001)
        return 0;
    distance = sqrt(squared);
    direction = offset / distance;
    float weight = 1;
    if (source.cone.w > -1)
    {
        float alignment = saturate((-dot(direction, source.cone.xyz) - source.cone.w) / max(.0001, source.shape.w - source.cone.w));
        weight *= pow(alignment, source.colour.w);
    }
    weight *= 1 - smoothstep(.55, 1, distance / source.position.w);
    weight /= max(.1, dot(source.shape.xyz, float3(1, distance, squared)));
    return weight;
}

// Symmetric samples on the projected source disk. Keep them fixed in the world
// so neither camera motion nor the temporal integration sequence moves an edge.
float transmission(float3 origin, float3 normal, float3 direction, float distance, float radius)
{
    if (radius < .04)
        return visible(origin, direction, max(.003, distance - .04)) ? 1 : 0;
    float3 tangent = normalize(cross(direction, abs(direction.y) < .98 ? float3(0,1,0) : float3(1,0,0)));
    float3 bitangent = cross(direction, tangent);
    static const float2 offsets[4] = { float2(.53,.24), float2(-.38,.74), float2(-.78,.18), float2(.24,.82) };
    uint pairs = Trace.z + 1;
    float light = 0;
    for (uint i = 0; i < pairs; ++i)
    {
        float3 shift = (offsets[i].x * tangent + offsets[i].y * bitangent) * min(radius, distance);
        for (uint side = 0; side < 2; ++side)
        {
            float3 delta = direction * distance + (side ? shift : -shift);
            float lengthToSample = length(delta);
            float3 ray = delta / lengthToSample;
            if (dot(normal, ray) > 0 && visible(origin, ray, max(.003, lengthToSample - .04)))
                light += 1;
        }
    }
    return light / (2 * pairs);
}

// The fluorescent mesh is behind its grille. The gap is smaller than the
// endpoint bias for ordinary projectors. Sample both tubes in world space.
float tubes(float3 origin, Emitter source)
{
    const float3 span = source.tubes.xyz;
    const float3 side = normalize(cross(source.cone.xyz, span)) * source.tubes.w;
    const float3 sample = side + .5 * span;
    float light = 0;
    for (uint j = 0; j < 2; ++j)
    {
        const float3 delta = source.position.xyz - origin + (j ? -sample : sample);
        const float distance = max(.005, length(delta));
        if (visible(origin, delta / distance, distance - .002))
            light += .5;
    }
    return light;
}

float3 local(float3 origin, float3 normal, Emitter source)
{
    float3 direction;
    float distance;
    float weight = falloff(origin, source, direction, distance);
    weight *= saturate(dot(normal, direction));
    if (weight < .001)
        return 0;
    if (source.tubes.w > 0)
        return source.colour.rgb * (weight * tubes(origin, source));
    float radius = source.cone.w <= -1 ? source.colour.w : 0;
    return source.colour.rgb * (weight * transmission(origin, normal, direction, distance, radius));
}

float3 nearby(float3 origin, float3 normal)
{
    float3 sum = 0;
    uint cursor = Air.w;
    Emitter source;
    while (nextEmitter(cursor, Counts.x, origin, origin, source))
        sum += local(origin, normal, source);
    return sum;
}

// Static hits carry a per-triangle diffuse colour. Dynamic instances only supply visibility.
void material(uint unit, uint primitive, float3 direction, out float3 normal, out float3 albedo)
{
    normal = -direction;
    albedo = .38;
    if (unit < 2)
    {
        normal = faceNormal(unit, primitive, direction);
        const uint offset = unit == 0 ? Counts.z : Counts.w;
        if (offset > 0)
        {
            const uint colour = meshWord(unit, offset + primitive);
            albedo = float3((colour >> 16) & 255, (colour >> 8) & 255, colour & 255) / 255;
        }
    }
}
