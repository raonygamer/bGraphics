#pragma once
#include "Lighting.hlsli"
#include "../Emitters.hlsli"
#include "Rays.hlsli"
#include "Surface.hlsli"
#include "Mesh.hlsli"

static const float s_Horizon = 180;

// For a thin solid caster a point sample can cover an entire lighting
// cell and then disappear on the next camera step. Test the projected
// triangle against the receiver footprint before committing that sample.
// Only sky rays near an edge use the extra visibility tests. This result
// lives in the same direct-light cache as the centre ray.
float solidShadow(float3 origin, float3 direction, float3 normal, float radius,
                  uint unit, uint primitive, float2 bary, float distance, float clear)
{
    const uint first = primitive * 3;
    const float3 a = vertexAt(unit, first);
    const float3 u = vertexAt(unit, first + 1) - a;
    const float3 v = vertexAt(unit, first + 2) - a;
    const float area = abs(dot(cross(u, v), direction));
    const float3 sides = float3(length(cross(direction, v)), length(cross(direction, u)),
                                length(cross(direction, u - v)));
    // Distances to the three edges in the plane perpendicular to the sun.
    const float3 margin = area * float3(bary, 1 - bary.x - bary.y);
    if (all(margin >= radius * sides))
        return distance;

    // Project a rotated four-point pattern onto the receiving plane.
    // Include the centre. A neighbouring triangle on the same solid
    // keeps full coverage, including on internal tessellation edges.
    const float3 eye = origin - cameraPosition();
    const float facing = dot(eye, normal);
    if (abs(facing) < .12 * length(eye))
        return distance;
    const float3 x = ViewToWorld[0].xyz;
    const float3 y = ViewToWorld[1].xyz;
    const float3 dx = radius * (x - eye * (dot(x, normal) / facing));
    const float3 dy = radius * (y - eye * (dot(y, normal) / facing));
    uint misses = 0;
    for (uint i = 0; i < 4; ++i)
    {
        const float3 offset = (i & 1) ? .25 * dx + .75 * dy : .75 * dx - .25 * dy;
        RayDesc sub = { origin + ((i & 2) ? -offset : offset), .002, direction, s_Horizon };
        RayQuery<RAY_FLAG_CULL_NON_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> probe;
        probe.TraceRayInline(Scene, RAY_FLAG_NONE, 1, sub);
        while (probe.Proceed()) {}
        misses += probe.CommittedStatus() == COMMITTED_NOTHING;
    }
    return misses ? clear * (.2 * misses) - 1 : distance;
}

// Opaque blockers carry positive distances. Negative values encode the
// integrated coverage of cutouts and subpixel solid edges.
float intersectLight(float3 origin, float3 direction, float distance, float pixelRadius, float3 normal, bool nearest, out uint2 hit)
{
    hit = 0xffffffffu;
    RayDesc ray = { origin, .002, direction, distance };
    // Private to this invocation. Sequential inlined calls can share one
    // traversal stack. TraceRayInline initializes it afresh for every ray.
    static RayQuery<RAY_FLAG_NONE> query;
    // Only finite-source shadows need the nearest blocker. A traversal's
    // first accepted triangle can lie well behind a small foreground caster.
    query.TraceRayInline(Scene, nearest ? RAY_FLAG_NONE : RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 1, ray);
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
    const float gap = query.CommittedRayT();
    hit = uint2(query.CommittedInstanceID(), query.CommittedPrimitiveIndex());
    if (pixelRadius > 0 && gap >= .025 && query.CommittedInstanceID() < 2)
        return solidShadow(origin, direction, normal, pixelRadius, query.CommittedInstanceID(),
                           query.CommittedPrimitiveIndex(), query.CommittedTriangleBarycentrics(), gap, clear);
    return gap;
}

float blocker(float3 origin, float3 direction, float distance, float pixelRadius = 0, float3 normal = 0)
{
    uint2 hit;
    return intersectLight(origin, direction, distance, pixelRadius, normal, pixelRadius > 0, hit);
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
    const float radius = source.cone.w <= -1 ? source.colour.w : 0;
    const float radiusSquared = max(squared, radius * radius);
    weight /= max(.01, dot(source.shape.xyz, float3(1, distance, radiusSquared)));
    return Air.y > 0 ? weight * exp(-Air.y * distance) : weight;
}

// Opposite pairs on a unit disk. The sample frame is independent of the camera.
static const float2 s_Disk[4] = { float2(.53,.24), float2(-.38,.74), float2(-.78,.18), float2(.24,.82) };

// Intersect the plane through the receiver and a real blocker edge with the
// finite light disk. Use the circular segment area only if this single edge
// explains every visibility ray. At corners and overlapping silhouettes keep
// the measured coverage instead of extrapolating an internal triangle edge.
float diskVisibility(float3 origin, float3 centre, float3 x, float3 y, uint2 hit, uint open, uint pairs)
{
    const uint full = (1u << (2 * pairs)) - 1;
    const float sampled = float(countbits(open)) / (2 * pairs);
    if (open == 0 || open == full || hit.x >= 2 || pairs < 2)
        return sampled;

    const uint first = 3 * hit.y;
    float3 a = vertexAt(hit.x, first + 2) - origin;
    for (uint i = 0; i < 3; ++i)
    {
        const float3 b = vertexAt(hit.x, first + i) - origin;
        const float3 plane = cross(a, b);
        a = b;
        const float2 along = float2(dot(plane, x), dot(plane, y));
        const float offset = dot(plane, centre);
        if (offset * offset >= dot(along, along))
            continue;
        uint side = 0;
        for (uint j = 0; j < pairs; ++j)
        {
            const float v = dot(along, s_Disk[j]);
            side |= (uint(offset + v >= 0) | (uint(offset - v >= 0) << 1)) << (2 * j);
        }
        if (side != open && side != (full ^ open))
            continue;
        const float d = clamp((side == open ? offset : -offset) / length(along), -1., 1.);
        return (acos(-d) + d * sqrt(saturate(1 - d * d))) / 3.14159265;
    }
    return sampled;
}

float transmission(float3 origin, float3 normal, float3 direction, float distance, float radius)
{
    if (radius <= 0)
        return visible(origin, direction, max(.003, distance - .04)) ? 1 : 0;
    const float3 tangent = normalize(cross(direction, abs(direction.y) < .98 ? float3(0,1,0) : float3(1,0,0)));
    const float3 x = tangent * min(radius, distance);
    const float3 y = cross(direction, x);
    const float3 centre = direction * distance;
    const uint pairs = Trace.z + 1;
    uint open = 0;
    uint2 edge = 0xffffffffu;
    float furthest = 0;
    for (uint i = 0; i < pairs; ++i)
    {
        const float3 shift = s_Disk[i].x * x + s_Disk[i].y * y;
        for (uint side = 0; side < 2; ++side)
        {
            const float3 delta = centre + (side ? -shift : shift);
            const float lengthToSample = length(delta);
            const float3 ray = delta / lengthToSample;
            if (dot(normal, ray) <= 0)
                continue;
            uint2 hit;
            const float gap = intersectLight(origin, ray, max(.003, lengthToSample - .04), 0, 0, true, hit);
            if (gap == 0)
                open |= 1u << (2 * i + side);
            else if (gap > furthest)
            {
                // The ray which travels furthest through an opening before
                // hitting its reveal is closest to the silhouette at the exit.
                edge = hit;
                furthest = gap;
            }
        }
    }
    return diskVisibility(origin, centre, x, y, edge, open, pairs);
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
    uint cursor = 0;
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
