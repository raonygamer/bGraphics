#pragma once
#include "Lighting.hlsli"
#include "../Emitters.hlsli"
#include "Rays.hlsli"
#include "Surface.hlsli"
#include "Mesh.hlsli"

ByteAddressBuffer Live[2] : register(t10); // Surviving panes and posed actors.

static const float s_Horizon = 180;

// Projection, interpolation and storage can move a distant receiver by
// several depth steps. Project three 24-bit steps onto its normal using
// dz/d(stored) = z² / |DepthTerms.y|. The dot product supplies one z,
// so a grazing surface needs less offset and keeps its contact shadows.
float shadowBias(float3 position, float3 normal, float depth)
{
    const float facing = abs(dot(position - cameraPosition(), normal));
    const float error = (3.0 / 16777216) * depth * facing / abs(DepthTerms.y);
    return max(error, min(.08, .009 + depth * .0008));
}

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
    // Only opaque triangles survive the cull, so Proceed has no candidates to yield.
    uint misses = 0;
    [loop]
    for (uint i = 0; i < 4; ++i)
    {
        const float3 offset = (i & 1) ? .25 * dx + .75 * dy : .75 * dx - .25 * dy;
        RayDesc sub = { origin + ((i & 2) ? -offset : offset), .002, direction, s_Horizon };
        s_Query.TraceRayInline(Scene, RAY_FLAG_CULL_NON_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, s_Visibility, sub);
        s_Query.Proceed();
        misses += s_Query.CommittedStatus() == COMMITTED_NOTHING;
    }
    return misses ? clear * (.2 * misses) - 1 : distance;
}

// Opaque blockers carry positive distances. Negative values encode the
// integrated coverage of cutouts and subpixel solid edges.
float intersectLight(float3 origin, float3 direction, float distance, float pixelRadius, float3 normal, bool nearest, out uint2 hit)
{
    hit = 0xffffffffu;
    RayDesc ray = { origin, .002, direction, distance };
    // Only finite-source shadows need the nearest blocker. A traversal's
    // first accepted triangle can lie well behind a small foreground caster.
    s_Query.TraceRayInline(Scene, nearest ? RAY_FLAG_NONE : RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, s_Visibility, ray);
    float clear = 1;
    while (s_Query.Proceed())
    {
        if (s_Query.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE)
            continue;
        // The centre ray estimates the whole disk. The per-pixel pass
        // already samples the disk, so only filter its pixel footprint.
        const float radius = nearest && pixelRadius > 0 ? max(pixelRadius, Sun.w * s_Query.CandidateTriangleRayT()) : pixelRadius;
        const float fraction = coverage(streamOf(s_Query.CandidateInstanceID(), s_Query.CandidateGeometryIndex()), s_Query.CandidatePrimitiveIndex(), s_Query.CandidateTriangleBarycentrics(), radius, !nearest);
        if (fraction >= 1)
            s_Query.CommitNonOpaqueTriangleHit();
        else
            clear *= 1 - fraction;
    }
    if (s_Query.CommittedStatus() == COMMITTED_NOTHING)
        return clear - 1;
    const float gap = s_Query.CommittedRayT();
    hit = uint2(streamOf(s_Query.CommittedInstanceID(), s_Query.CommittedGeometryIndex()), s_Query.CommittedPrimitiveIndex());
    if (nearest && pixelRadius > 0 && gap >= .025 && hit.x < 2)
        return solidShadow(origin, direction, normal, pixelRadius, hit.x, hit.y, s_Query.CommittedTriangleBarycentrics(), gap, clear);
    return gap;
}

float blocker(float3 origin, float3 direction, float distance, float pixelRadius = 0, float3 normal = 0)
{
    uint2 hit;
    return intersectLight(origin, direction, distance, pixelRadius, normal, pixelRadius > 0, hit);
}

// Point rays test the cutout once. They need neither fractional coverage
// nor a blocker distance to decide visibility.
void traceSurface(RayDesc ray, uint flags)
{
    s_Query.TraceRayInline(Scene, flags, s_Visibility, ray);
    while (s_Query.Proceed())
    {
        if (s_Query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && covered(streamOf(s_Query.CandidateInstanceID(), s_Query.CandidateGeometryIndex()), s_Query.CandidatePrimitiveIndex(), s_Query.CandidateTriangleBarycentrics()))
            s_Query.CommitNonOpaqueTriangleHit();
    }
}

bool visible(float3 origin, float3 direction, float distance)
{
    RayDesc ray = { origin, .002, direction, distance };
    traceSurface(ray, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH);
    return s_Query.CommittedStatus() == COMMITTED_NOTHING;
}

// A fire fills a volume. Its light can escape above the rim of a barrel
// or through a car window even when the effect pivot is occluded.
bool plume(Emitter source)
{
    return source.cone.w == -2 && source.cone.x > 0;
}

// Bound the receivers that may gain or lose an actor shadow, including indirect hits.
bool moving(float3 start, float3 end, float reach, float4 low, float4 high, bool includeLocal = true)
{
    if (low.w == 0)
        return false;
    const float3 a = min(start, end) - reach;
    const float3 b = max(start, end) + reach;
    const float3 inverse = rcp(max(abs(Sun.xyz), .000001)) * select(Sun.xyz < 0, -1., 1.);
    const float3 entry = (low.xyz - b) * inverse, exit = (high.xyz - a) * inverse;
    const float3 near = min(entry, exit), far = max(entry, exit);
    if (max(0, max(near.x, max(near.y, near.z))) <= min(s_Horizon, min(far.x, min(far.y, far.z))))
        return true;
    if (!includeLocal)
        return false;
    uint cursor = 0;
    Emitter source;
    while (nextEmitter(cursor, Counts.x, a, b, source))
    {
        const float3 radius = source.radius + abs(source.tubes.xyz) + source.tubes.w +
                              (plume(source) ? float3(0, source.cone.x + abs(source.cone.y), 0) : 0);
        if (all(max(b, source.position.xyz + radius) >= low.xyz) && all(min(a, source.position.xyz - radius) <= high.xyz))
            return true;
    }
    return false;
}

#include "Tubes.hlsli"

// Direct point or spot irradiance, limited to the visible part of the emitter's range.
float falloff(float3 origin, Emitter source, out float3 direction, out float distance, float3 shift = 0)
{
    const float3 centre = source.position.xyz - origin;
    const float3 offset = centre + shift;
    const float squared = dot(offset, offset);
    direction = 0;
    distance = 0;
    if (dot(centre, centre) >= source.position.w * source.position.w || squared < .0001)
        return 0;
    distance = sqrt(squared);
    direction = offset / distance;
    float weight = 1;
    if (source.cone.w > -1)
    {
        float alignment = saturate((-dot(direction, source.cone.xyz) - source.cone.w) / max(.0001, source.shape.w - source.cone.w));
        weight *= pow(alignment, source.colour.w);
    }
    weight *= 1 - smoothstep(.55, 1, length(centre) / source.position.w);
    // A disk seen on-axis subtends a projected solid angle of
    // πR²/(r²+R²). A sphere presents the full hemisphere inside its shell.
    const float r2 = source.radius * source.radius;
    const float radiusSquared = source.cone.w > -1 ? squared + r2 : max(squared, plume(source) ? 0 : r2);
    weight /= max(.01, dot(source.shape.xyz, float3(1, distance, radiusSquared)));
    return Air.y > 0 ? weight * exp(-Air.y * distance) : weight;
}

// Most visibility pairs across one emitter. The lighting lattice resolves
// penumbrae with the quality's full set; a pass that shades every pixel
// takes one pair to spend the same rays per screen area. A reflection hit
// takes none: one ray to the centre of each fixture, since the rough
// resolve blurs any penumbra in the reflection wider than a pair resolves.
static uint s_PenumbraPairs = 4;
static const float s_FaintLight = .02; // irradiance below which a penumbra needs no extra rays

// Pairs of visibility rays across an emitter. A contribution too faint to
// show steps in its penumbra needs only one.
uint aperturePairs(float weight, Emitter source)
{
    if (!s_PenumbraPairs)
        return 0;
    return weight * max(source.colour.r, max(source.colour.g, source.colour.b)) < s_FaintLight ? 1 : min(s_PenumbraPairs, Trace.z + 1);
}

// Opposite pairs on a unit disk. The sample frame is independent of the camera.
static const float2 s_Disk[4] = { float2(.53,.24), float2(-.38,.74), float2(-.78,.18), float2(.24,.82) };
// A stochastic estimate that a filtered history integrates over frames may
// take a single pair at a point that moves across the aperture every frame.
static bool s_MovingAperture = false;
static float2 s_Aperture = 0;

// Cone.xy is a fit to the inverse CDF of emitted power along the column.
// Opposite offsets integrate the width without moving with the camera.
float3 flameOffset(Emitter source, uint layer, uint count)
{
    const float h = (2 * layer + 1.) / count - 1;
    const float rise = source.cone.x * h + source.cone.y * (1.5 * h * h - .5);
    const float2 disc = s_Disk[min(layer, count - 1 - layer)] * source.radius;
    const float2 offset = layer < count / 2 ? disc : -disc;
    return float3(offset.x, rise, offset.y);
}

// The traversal bounds a whole light by its influence sphere. Keep the
// smooth range window centred on that sphere as individual samples move.
float flameIrradiance(float3 origin, float3 normal, Emitter source)
{
    float3 axis;
    float span;
    // A flame's pivot can be hidden behind the rim that its plume rises above.
    const uint count = max(1u, aperturePairs(falloff(origin, source, axis, span), source)) * 2;
    float sum = 0;
    for (uint i = 0; i < count; ++i)
    {
        float3 ray;
        float distance;
        const float weight = falloff(origin, source, ray, distance, flameOffset(source, i, count));
        const float cosine = saturate(dot(normal, ray));
        if (cosine > 0 && visible(origin, ray, max(.003, distance - .002)))
            sum += cosine * weight;
    }
    return sum / count;
}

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

// For a centre sample the visible endpoint of a bulb is on the near
// side of its shell. Resolve the much smaller gaps at a measured lens.
float emitterBias(Emitter source)
{
    if (source.radius <= 0)
        return .04;
    return source.cone.w <= -1 ? source.radius + .002 : .002;
}

// Intersect a sample in the projected disk with a luminous sphere, or
// stop at the sample itself for a planar lens. Work in the small offset
// from the centre to avoid cancellation at distance.
float apertureRay(float3 centre, float3 shift, float shell, out float3 ray)
{
    const float3 delta = centre + shift;
    const float distance = max(.0001, length(delta));
    ray = delta / distance;
    if (shell <= 0)
        return distance;
    const float3 offset = cross(shift, ray);
    return dot(centre, ray) - sqrt(max(0, shell * shell - dot(offset, offset)));
}

// Without a radius or pairs one ray tests the centre of the emitter. The
// same traversal serves every ray, so a shader holds a single copy of it.
float transmission(float3 origin, float3 normal, float3 direction, float distance, Emitter source, uint pairs)
{
    const float radius = source.radius;
    if (radius <= 0)
        pairs = 0;
    const bool sphere = source.cone.w <= -1;
    const float3 axis = sphere ? direction : source.cone.xyz;
    // Spheres present a circular silhouette to each receiver. A flat
    // aperture stays in its mounting plane, even at grazing angles.
    const float3 tangent = normalize(cross(axis, abs(axis.y) < .98 ? float3(0,1,0) : float3(1,0,0)));
    const float3 x = tangent * min(radius, distance);
    const float3 y = cross(axis, x);
    const float3 centre = direction * distance;
    uint open = 0;
    uint2 edge = 0xffffffffu;
    float furthest = 0;
    const uint rays = pairs ? 2 * pairs : 1;
    for (uint k = 0; k < rays; ++k)
    {
        const uint i = k >> 1, side = k & 1;
        float3 ray = direction;
        float limit = distance - emitterBias(source);
        if (pairs)
        {
            const float2 disk = s_MovingAperture ? s_Aperture : s_Disk[i];
            const float3 shift = disk.x * x + disk.y * y;
            limit = apertureRay(centre, side ? -shift : shift, sphere ? radius : 0, ray) - .002;
            if (dot(normal, ray) <= 0)
                continue;
        }
        // Only the edge estimate of two or more pairs needs the nearest blocker.
        uint2 hit;
        const float gap = intersectLight(origin, ray, max(.003, limit), 0, 0, pairs >= 2, hit);
        if (gap == 0)
            open |= 1u << k;
        else if (gap > furthest)
        {
            // The ray which travels furthest through an opening before
            // hitting its reveal is closest to the silhouette at the exit.
            edge = hit;
            furthest = gap;
        }
    }
    return pairs ? diskVisibility(origin, centre, x, y, edge, open, pairs) : float(open);
}

// Both tubes in closed form, with one visibility ray each. The rays sit on
// opposite halves of the visible spans to separate the edges they resolve.
float3 tubeIrradiance(float3 origin, float3 normal, Emitter source, bool shadows, out float3 whole)
{
    const float range = tubeRange(origin, source);
    const float peak = max(source.colour.r, max(source.colour.g, source.colour.b));
    Tube segments[2];
    float2 strength = 0;
    [unroll]
    for (uint i = 0; i < 2; ++i)
    {
        segments[i] = tubeAt(origin, normal, source, i ? 1 : -1);
        if (segments[i].weight > 0)
            strength[i] = tubeCosine(segments[i], normal) * range;
    }
    // A fixture too faint to show steps in its penumbra, or one lighting a
    // reflection hit, takes one ray, from the middle of its stronger tube.
    const bool faint = !s_PenumbraPairs || (strength.x + strength.y) * peak < s_FaintLight;
    float light = 0;
    float total = 0;
    for (uint k = 0; k < 2; ++k)
    {
        const uint j = faint ? uint(strength.y > strength.x) : k;
        if (strength[j] <= 0)
            continue;
        float3 ray;
        const float distance = tubeRay(segments[j], source, faint ? .5 : .25 + .5 * j, ray);
        const float share = (faint ? strength.x + strength.y : strength[j]) * exp(-Air.y * distance);
        if (share * peak > .0005)
        {
            total += share;
            if (!shadows || segments[j].inside || visible(origin, ray, max(.003, distance)))
                light += share;
        }
        if (faint)
            break;
    }
    whole = total * source.colour.rgb;
    return light * source.colour.rgb;
}

// Shadowed light of a tube pair or lamp, never a flame.
float3 fixture(float3 origin, float3 normal, Emitter source, out float3 whole)
{
    if (source.tubes.w > 0)
        return tubeIrradiance(origin, normal, source, true, whole);
    float3 direction;
    float distance;
    float weight = falloff(origin, source, direction, distance);
    weight *= saturate(dot(normal, direction));
    whole = source.colour.rgb * weight;
    if (weight * max(source.colour.r, max(source.colour.g, source.colour.b)) < .001)
        return 0;
    return source.colour.rgb * (weight * transmission(origin, normal, direction, distance, source, aperturePairs(weight, source)));
}

float3 local(float3 origin, float3 normal, Emitter source)
{
    // A flame is never a tube pair.
    if (plume(source))
        return source.colour.rgb * flameIrradiance(origin, normal, source);
    float3 whole;
    return fixture(origin, normal, source, whole);
}

// Light of a tube pair or lamp with nothing in its way.
float3 unshadowed(float3 origin, float3 normal, Emitter source)
{
    if (source.tubes.w > 0)
    {
        float3 whole;
        return tubeIrradiance(origin, normal, source, false, whole);
    }
    float3 direction;
    float distance;
    const float weight = falloff(origin, source, direction, distance);
    return source.colour.rgb * (weight * saturate(dot(normal, direction)));
}

// Unshadowed brightness of one emitter at a receiver, for resampling.
float importance(float3 origin, float3 normal, Emitter source)
{
    const float3 light = unshadowed(origin, normal, source);
    const float power = max(light.r, max(light.g, light.b));
    return power < .001 ? 0 : power;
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

// A bounce or reflection hit scatters coherent eye rays across many light
// lists. Draw one emitter by its unshadowed irradiance and return the
// irradiance of all of them, to be shadowed by the one ray to the emitter
// drawn: the reciprocal selection probability weights that ray's result.
// Live is the drawn emitter's place among the live sources, counted from
// one, or zero for a lamp of the level.
float3 sampledLights(float3 hit, float3 normal, uint seed, out float3 selected, out float limit, out uint live)
{
    float total = 0;
    float3 tint = 0;
    selected = 0;
    limit = 0;
    live = 0;
    uint cursor = 0;
    Emitter source;
    while (nextEmitter(cursor, Counts.x, hit, hit, source))
    {
        // One unbiased stratum per path, independent of light selection.
        const uint sample = hash(seed + cursor);
        float3 axis;
        float distance, strength;
        if (source.tubes.w > 0)
        {
            Tube segment = tubeAt(hit, normal, source, sample & 1 ? 1 : -1);
            if (segment.weight <= 0)
                continue;
            distance = tubeRay(segment, source, (sample >> 8) * (1. / 16777216), axis);
            strength = 2 * segment.weight * tubeRange(hit, source) * exp(-Air.y * distance);
        }
        else
        {
            const float3 shift = plume(source) ? flameOffset(source, sample & 7u, 8) : 0;
            strength = falloff(hit, source, axis, distance, shift);
        }
        strength *= saturate(dot(normal, axis));
        const float power = strength * brightness(source.colour.rgb);
        if (strength < .001 || power <= 0)
            continue;
        total += power;
        const float u = (hash(seed ^ cursor) >> 8) * (1. / 16777216);
        if (u * total < power)
        {
            tint = source.colour.rgb * (strength / power);
            live = cursor > Options.w ? cursor - Options.w : 0;
            selected = axis;
            limit = distance;
            if (source.tubes.w <= 0)
                limit -= plume(source) ? .002 : emitterBias(source);
        }
    }
    return total > 0 ? tint * total : 0;
}

float2 uvAt(uint unit, uint base, uint vertex)
{
    uint address = IndexOffsets[unit] + 4 * (base + 2 * vertex);
    return asfloat(unit == 0 ? Meshes[0].Load2(address) : Meshes[1].Load2(address));
}

float3 unpackRGB(uint packed)
{
    return float3((packed >> 16) & 255, (packed >> 8) & 255, packed & 255) / 255;
}

uint texel(uint unit, uint index)
{
    if (unit == 2)
        return Live[1].Load(index * 4);
    return meshWord(unit, index);
}

float3 sampleImage(uint unit, uint table, uint descriptor, float2 st)
{
    const uint2 size = 1u << (uint2(descriptor >> 24, descriptor >> 28) & 15);
    const uint base = table + (descriptor & 0xffffffu);
    const float2 p = frac(st) * size - .5;
    const uint2 low = uint2(int2(floor(p))) & (size - 1);
    const uint2 high = (low + 1) & (size - 1);
    const uint2 rows = base + uint2(low.y, high.y) * size.x;
    const float2 f = frac(p);
    return lerp(lerp(unpackRGB(texel(unit, rows.x + low.x)), unpackRGB(texel(unit, rows.x + high.x)), f.x),
                lerp(unpackRGB(texel(unit, rows.y + low.x)), unpackRGB(texel(unit, rows.y + high.x)), f.x), f.y);
}

// A packed bank keeps each unit's mip indices and texel addresses local.
// The directory is sorted by both first world triangle (column 0) and
// first material word (column 1). Only textured hits need this lookup.
float3 sampleMip(uint unit, uint key, uint column, uint map, float2 st)
{
    uint table = Tables[unit] & 0x7fffffffu;
    if (Tables[unit] & 0x80000000u)
    {
        uint first = 0, end = meshWord(unit, table);
        [loop]
        while (end > first + 1)
        {
            const uint middle = (first + end) / 2;
            if (meshWord(unit, table + 1 + 2 * middle + column) <= key)
                first = middle;
            else
                end = middle;
        }
        table += meshWord(unit, table + 2 + 2 * first);
    }
    return sampleImage(unit, table, meshWord(unit, table + map), st);
}

// Derive the actual animated face from the same vertices and strip indices
// as the acceleration build. No projection through the current camera.
float3 actorSurface(uint primitive, float2 bary, inout float3 albedo)
{
    uint3 points = Live[1].Load3(4 * Tables.z + primitive * 12) * 12;
    const float3 a = asfloat(Live[1].Load3(points.x));
    const float3 b = asfloat(Live[1].Load3(points.y));
    const float3 c = asfloat(Live[1].Load3(points.z));
    if (Tables.w)
    {
        points += 4 * Tables.w;
        const uint3 first = Live[1].Load3(points.x);
        if (first.z)
        {
            const float2 st = asfloat(first.xy) * (1 - bary.x - bary.y) +
                asfloat(Live[1].Load2(points.y)) * bary.x + asfloat(Live[1].Load2(points.z)) * bary.y;
            // The map offsets start at one so a 1x1 first map is valid.
            albedo = sampleImage(2, Tables.w + Tables.z - 1, first.z, st);
        }
    }
    return cross(b - a, c - a);
}

// The instance record is independent of the alpha-test tag. A rigid mesh
// can occur at many poses. Barycentrics stay in its local frame and the
// inverse transpose carries its normal through non-uniform transforms.
void material(uint unit, uint primitive, uint record, float2 bary, float3x3 inverse,
              float3 direction, bool detailed, out float3 normal, out float3 albedo)
{
    normal = -direction;
    albedo = .38;
    // The first-person structure indexes the actor stream from its own start.
    if (unit == 8)
    {
        unit = 2;
        primitive += Cells.y;
    }
    if (unit < 2)
    {
        normal = faceNormal(unit, primitive, direction);
        const uint offset = Counts[2 + unit];
        if (offset > 0)
            albedo = unpackRGB(meshWord(unit, offset + primitive));
        return;
    }
    float3 n = 0;
    const uint slot = record & 1;
    if (unit == 2 && Tables.z)
        n = actorSurface(primitive, bary, albedo);
    else if (record && Tables[slot])
    {
        const uint surface = (Tables[slot] & 0x7fffffffu) + (record >> 1);
        const uint colour = meshWord(slot, surface);
        const uint map = colour >> 24;
        const uint face = surface + 1 + primitive * (map ? 7 : 1);
        const uint packed = meshWord(slot, face);
        n = float3(int3(packed << 22, packed << 12, packed << 2) >> 22);
        n = mul(n, inverse);
        albedo = unpackRGB(colour);
        if (detailed && map)
        {
            const float2 st = (1 - bary.x - bary.y) * uvAt(slot, face + 1, 0)
                + bary.x * uvAt(slot, face + 1, 1) + bary.y * uvAt(slot, face + 1, 2);
            albedo = sampleMip(slot, record >> 1, 1, map, st);
        }
    }
    else if (unit == 3 || unit == 4 || unit == 5)
    {
        n = unit == 3 ? cardNormal(Masks[0], primitive) :
            unit == 4 ? cardNormal(Masks[1], primitive) : cardNormal(Masks[2], primitive);
    }
    if (dot(n, n) > 0)
        normal = normalize(dot(n, direction) > 0 ? -n : n);
}
