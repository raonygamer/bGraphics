#include "Lighting.hlsli"
#include "../Emitters.hlsli"
#include "Rays.hlsli"
#include "Surface.hlsli"
#include "Mesh.hlsli"

Texture2D<float4> Previous : register(t4);
Texture2D<float4> History : register(t6);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Light : register(u0);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Guide : register(u1);

#ifdef MIXED
// Keep the deterministic local term out of the diffuse history.
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Direct : register(u5);
#endif

static const float s_Horizon = 180;
static const float s_Reach = 8;

bool visible(float3 origin, float3 direction, float distance)
{
    RayDesc ray = { origin, .002, direction, distance };
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
    query.TraceRayInline(Scene, RAY_FLAG_NONE, 0xff, ray);
    while (query.Proceed())
    {
        if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && covered(query.CandidateInstanceID(), query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics()))
            query.CommitNonOpaqueTriangleHit();
    }
    return query.CommittedStatus() == COMMITTED_NOTHING;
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

float3 local(float3 origin, float3 normal, Emitter source)
{
    float3 direction;
    float distance;
    float weight = falloff(origin, source, direction, distance);
    weight *= saturate(dot(normal, direction));
    if (weight < .001)
        return 0;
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

// A diffuse hit scatters coherent eye rays across many different light lists.
// Select one visibility ray in proportion to the unoccluded irradiance. Weight
// its result by the reciprocal selection probability before temporal filtering.
float3 indirectLights(float3 hit, float3 normal, uint seed)
{
    float total = 0;
    float3 tint = 0, selected = 0;
    float limit = 0;
    uint cursor = Air.w;
    Emitter source;
    while (nextEmitter(cursor, Counts.x, hit, hit, source))
    {
        float3 axis;
        float distance;
        const float strength = falloff(hit, source, axis, distance) * saturate(dot(normal, axis));
        const float power = strength * brightness(source.colour.rgb);
        if (strength < .001 || power <= 0)
            continue;
        total += power;
        const float u = (hash(seed ^ cursor) >> 8) * (1. / 16777216);
        if (u * total < power)
        {
            tint = source.colour.rgb * (strength / power);
            selected = axis;
            limit = distance;
        }
    }
    if (total <= 0)
        return 0;
    return visible(hit, selected, max(.003, limit - .04)) ? tint * total : 0;
}

float3 bounce(float3 origin, float3 direction, uint seed)
{
    RayDesc ray = { origin, .002, direction, direction.y > 0 ? s_Horizon : s_Reach };
    RayQuery<RAY_FLAG_NONE> query;
    query.TraceRayInline(Scene, RAY_FLAG_NONE, 0xff, ray);
    while (query.Proceed())
    {
        if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && covered(query.CandidateInstanceID(), query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics()))
            query.CommitNonOpaqueTriangleHit();
    }
    if (query.CommittedStatus() == COMMITTED_NOTHING)
    {
        if (direction.y <= 0)
            return 0;
        return Tint.rgb * (Tint.w * (.25 + .5 * direction.y));
    }

    if (query.CommittedRayT() > s_Reach)
        return 0;
    const uint unit = query.CommittedInstanceID();
    const uint primitive = query.CommittedPrimitiveIndex();
    float3 normal = -direction;
    float3 albedo = .38;
    if (unit < 2)
    {
        const uint first = primitive * 3;
        const float3 a = vertexAt(unit, first);
        normal = normalize(cross(vertexAt(unit, first + 1) - a, vertexAt(unit, first + 2) - a));
        if (dot(normal, direction) > 0)
            normal = -normal;
        const uint offset = unit == 0 ? Counts.z : Counts.w;
        if (offset > 0)
        {
            const uint colour = unit == 0 ? Indices[0][offset + primitive] : Indices[1][offset + primitive];
            albedo = float3(colour >> 16, (colour >> 8) & 255, colour & 255) / 255;
        }
    }
    const float3 hit = origin + direction * query.CommittedRayT() + .012 * normal;
    float3 incident = indirectLights(hit, normal, seed);
    const float cosine = saturate(dot(normal, Sun.xyz));
    if (cosine > 0 && visible(hit, Sun.xyz, s_Horizon))
        incident += Tint.rgb * (cosine * Tint.w);
    return albedo * min(incident, 3);
}

// A negative radius denotes a radiance change at a steady flame. Refresh
// direct light immediately while keeping the converged indirect estimate.
void changes(float3 start, float3 end, float reach, out bool dirty, out bool reset, out bool bounceDirty)
{
    dirty = reset = bounceDirty = false;
    float3 delta = end - start;
    const float inv = rcp(max(dot(delta, delta), .00001));
    for (uint i = 0; i < Counts.y; ++i)
    {
        const float4 change = asfloat(emitters.Load4(Counts.x * 64 + i * 16));
        const float3 centre = change.xyz;
        const float3 offset = centre - start;
        const float3 nearest = offset - delta * saturate(dot(offset, delta) * inv);
        const float broad = abs(change.w) + reach;
        const float localRadius = abs(change.w) + .04;
        const float squared = dot(nearest, nearest);
        bounceDirty = bounceDirty || squared <= broad * broad;
        if (squared <= localRadius * localRadius)
        {
            dirty = true;
            reset = change.w > 0;
            if (reset)
                return;
        }
    }
}

// Bound the receivers that may gain or lose an actor shadow, including indirect hits.
bool moving(float3 start, float3 end, float reach, float4 low, float4 high)
{
    if (low.w == 0)
        return false;
    const float3 a = min(start, end) - reach;
    const float3 b = max(start, end) + reach;
#ifndef VOLUME
    const float3 inverse = rcp(max(abs(Sun.xyz), .000001)) * select(Sun.xyz < 0, -1., 1.);
    const float3 entry = (low.xyz - b) * inverse, exit = (high.xyz - a) * inverse;
    const float3 near = min(entry, exit), far = max(entry, exit);
    if (max(0, max(near.x, max(near.y, near.z))) <= min(s_Horizon, min(far.x, min(far.y, far.z))))
        return true;
#endif
    uint cursor = Air.w;
    Emitter source;
#ifdef VOLUME
    // A blocker anywhere across the strip can change its transmission.
    cursor = 0;
    while (nextEmitter(cursor, Air.w, a, b, source))
    {
        const float3 extent = abs(source.cone.xyz) * source.cone.w + max(source.shape.x, source.shape.y);
        if (all(source.position.xyz + extent >= low.xyz) && all(source.position.xyz - extent <= high.xyz))
            return true;
    }
#endif
    while (nextEmitter(cursor, Counts.x, a, b, source))
    {
        const float radius = source.cone.w <= -1 ? source.colour.w : 0;
        if (all(max(b, source.position.xyz + radius) >= low.xyz) && all(min(a, source.position.xyz - radius) <= high.xyz))
            return true;
    }
    return false;
}

// A window strip is a finite volume. Trace back along its own axis at the
// closest approach of the eye ray, preserving the width of both ends.
float3 stripLight(Emitter strip, float3 start, float3 direction, float distance)
{
    const float3 offset = strip.position.xyz - start;
    const float3 axis = strip.cone.xyz;
    const float halfLength = strip.cone.w;
    const float cosine = dot(axis, direction);
    const float centre = dot(offset, direction);
    const float along = dot(offset, axis);
    const float squared = max(0, 1 - cosine * cosine);
    const float t = squared > .0001 ? (centre - cosine * along) / squared : centre;
    const float height = clamp(t * cosine - along, -halfLength, halfLength);
    const float3 delta = offset + height * axis;
    const float projected = dot(delta, direction);
    const float3 radial = delta - projected * direction;
    const float fraction = height / (2 * halfLength) + .5;
    const float radius = max(.025, lerp(strip.shape.x, strip.shape.y, fraction));
    const float r2 = dot(radial, radial) / (radius * radius);
    if (r2 >= 1 || projected < -radius || projected > distance + radius)
        return 0;
    // Start on the emitting side of the opening. Project the sample back
    // parallel to the strip, so a blocker clips only the part it covers.
    const float reach = height + halfLength - .12;
    const float3 source = strip.position.xyz - (halfLength - .12) * axis;
    float visibility = 1;
    if (reach > .04)
    {
        const float3 across = dot(radial, axis) * axis - radial;
        const float3 receiver = source + reach * axis + across;
        const float3 aperture = across * min(1, strip.shape.x / radius);
        const uint samples = Trace.z < 2 || dot(aperture, aperture) < .000004 ? 1 : 3;
        visibility = 0;
        for (uint i = 0; i < samples; ++i)
        {
            const float3 origin = source + aperture * ((i + .5) / samples);
            const float3 delta = receiver - origin;
            const float lengthToPoint = length(delta);
            if (visible(origin, delta / lengthToPoint, lengthToPoint - .02))
                visibility += rcp(float(samples));
        }
    }
    const float coverage = smoothstep(-radius, radius, projected) * smoothstep(-radius, radius, distance - projected);
    return strip.colour.rgb * (visibility * coverage * (1 - fraction) * (1 - r2) * (1 - r2) * exp(-.012 * max(0, projected)));
}

float3 scattering(float3 start, float3 end)
{
    const float3 delta = end - start;
    const float distance = length(delta);
    const float3 direction = delta / max(distance, .0001);
    float3 result = 0;
    // Integrate in the part of the ray inside each sphere, including very short intervals.
    uint cursor = 0;
    Emitter source;
    while (nextEmitter(cursor, Air.w, min(start, end), max(start, end), source))
        result += stripLight(source, start, direction, distance);
    while (nextEmitter(cursor, Counts.x, min(start, end), max(start, end), source))
    {
        // Directed projectors belong to the shafts pass. Isotropic fires and
        // bulbs contribute independently to volumetric lighting.
        if (source.cone.w > -1 ? !Air.y : !Air.x)
            continue;
        const float3 offset = source.position.xyz - start;
        const float along = dot(offset, direction);
        const float3 perpendicular = offset - along * direction;
        const float radial = dot(perpendicular, perpendicular);
        const float halfChord = sqrt(max(0, source.position.w * source.position.w - radial));
        float lo = max(0, along - halfChord), hi = min(distance, along + halfChord);
        if (hi <= lo)
            continue;
        // The original projector mesh includes its luminous cap. Keep that
        // contribution separate from the cone, which vanishes at its apex.
        if (source.cone.w > -1 && along > 0 && along < distance && radial < 1)
        {
            const float facing = smoothstep(-.15, .35, -dot(source.cone.xyz, direction));
            const float radius = clamp(source.position.w * .021, .1, .36);
            const float glow = exp(-radial / (radius * radius));
            if (facing * glow > .001 && visible(start, offset / length(offset), max(.003, length(offset) - .04)))
                result += source.colour.rgb * (facing * glow * .55);
        }
        if (source.cone.w > -1 && source.shape.w > 0 && source.shape.w < 1)
        {
            // Integrate the bright core of a projector. Its wider penumbra illuminates
            // receivers but does not fill the entire sphere with visible mist.
            const float cosine = source.shape.w;
            source.cone.w = cosine;
            source.shape.w = lerp(cosine, 1, .75);
            // Parameterise about closest approach. A narrow beam can fit between
            // two samples of the original sphere, so clip to the cone first.
            const float slope = dot(direction, source.cone.xyz);
            const float height = -dot(perpendicular, source.cone.xyz);
            const float a = cosine * cosine - slope * slope;
            const float b = height * slope;
            const float c = cosine * cosine * radial - height * height;
            const float discriminant = b * b - a * c;
            if (a > .00001)
            {
                if (height <= 0 || discriminant <= 0)
                    continue;
                const float span = sqrt(discriminant);
                lo = max(lo, along + (b - span) / a);
                hi = min(hi, along + (b + span) / a);
            }
            else if (a < -.00001)
            {
                const float span = sqrt(max(0, discriminant));
                if (slope > 0)
                    lo = max(lo, along + (b - span) / a);
                else
                    hi = min(hi, along + (b + span) / a);
            }
            if (hi <= lo)
                continue;
        }
        // Split at closest approach. Integrate each side before testing visibility at its
        // centre of energy, so a moving light never depends on a single random distance.
        const float split = clamp(along, lo, hi);
        for (uint side = 0; side < 2; ++side)
        {
            const float a = side ? split : lo, b = side ? hi : split;
            if (b <= a)
                continue;
            float moment = 0, energy = 0;
            [unroll]
            for (uint k = 0; k < 4; ++k)
            {
                const float t = lerp(a, b, (k + .5) * .25);
                float3 axis;
                float radius;
                const float weight = falloff(start + direction * t, source, axis, radius) * exp(-.012 * t);
                energy += weight;
                moment += t * weight;
            }
            if (energy <= .001)
                continue;
            const float3 p = start + direction * (moment / energy);
            const float3 toLight = source.position.xyz - p;
            const float range = length(toLight);
            if (range <= .04 || visible(p, toLight / max(range, .001), max(.003, range - .04)))
                result += source.colour.rgb * (energy * (b - a) * (source.cone.w > -1 ? .001 : .00075));
        }
    }
    return result / (1 + 3 * max(result.r, max(result.g, result.b)));
}

float3 irradiance(uint2 cell, float3 position, float3 normal, float depth, out float visibility, out float3 direct)
{
    direct = 0;
    float3 gain = 0;
    visibility = 1;
    const float fade = 1 - smoothstep(80, 140, depth);
    const float3 origin = position + normal * min(.08, .009 + depth * .0008);
    if (Trace.x)
    {
        if (!visible(origin, Sun.xyz, s_Horizon))
            visibility -= Tint.w * .68 * fade;
        direct = nearby(origin, normal) * fade;
    }
    if (Trace.y)
        gain = bounce(origin, cosineDirection(normal, randomPair(cell, Trace.w)), hash(cell.x + cell.y * Grid.x) ^ hash(Trace.w));
    return min(gain, 4) * fade;
}

float4 reproject(float3 position, float3 normal, uint2 target, out bool stationary, out float4 guide)
{
    stationary = false;
    guide = 0;
    if (!Grid.w)
        return 0;
    const float3 old = mul(float4(position, 1), OldView).xyz;
    if (old.z <= 0)
        return 0;
    const float2 ndc = old.xy / old.z * OldLens.xy + OldLens.zw;
    const float2 screen = (ndc * float2(.5, -.5) + .5) * Viewport.zw;
    if (any(screen < 0) || any(screen >= Viewport.zw))
        return 0;
    // Match the pixel centres used by samplePixel, including even strides.
    const float2 lattice = (screen - float(Grid.z / 2) - .5) / Grid.z;
    const int2 cell = clamp(int2(floor(lattice + .5)), 0, int2(Grid.xy) - 1);
#ifndef VOLUME
    // Interpolate only diffuse history. A moving eye or projection jitter can
    // otherwise switch a surface between two independent sample sequences.
    if (Trace.y && any(abs(screen - samplePixel(cell)) >= .12))
    {
        const int2 corner = int2(floor(lattice));
        float4 total = 0;
        float second = 0, weight = 0;
        for (int i = 0; i < 4; ++i)
        {
            const int2 q = corner + int2(i & 1, i >> 1);
            if (any(q < 0) || any(q >= int2(Grid.xy)))
                continue;
            const float4 prior = Previous.Load(int3(q, 0));
            if (prior.w <= 0 || abs(prior.w - old.z) > .012 + old.z * .007 || dot(unpackNormal(prior.xy), normal) < .94)
                continue;
            const float2 kernel = 1 - abs(lattice - q);
            const float w = kernel.x * kernel.y;
            const float4 sample = History.Load(int3(q, 0));
            total += w * float4(sample.rgb, abs(sample.w));
            second += w * prior.z;
            weight += w;
        }
        if (weight < .05)
            return 0;
        guide.z = second / weight;
        return float4(total.rgb / weight, total.w);
    }
#endif
    guide = Previous.Load(int3(cell, 0));
    if (abs(guide.w - old.z) > .012 + old.z * .007)
        return 0;
#ifndef VOLUME
    if (dot(unpackNormal(guide.xy), normal) < .94)
        return 0;
#endif
    stationary = all(abs(screen - samplePixel(cell)) < .12);
#ifdef MIXED
    // The direct term is retained in place only for the same lattice cell.
    stationary = stationary && all(uint2(cell) == target);
#endif
#ifdef VOLUME
    const float3 travel = mul(float4(cameraPosition(), 1), OldView).xyz;
    if (dot(travel, travel) > .04)
        return 0;
    stationary = stationary && dot(travel, travel) < .000001;
#endif
    return History.Load(int3(cell, 0));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= Grid.xy))
        return;
    const float2 pixel = samplePixel(id.xy);
    const float stored = storedDepth(int2(pixel), 0);
    const float3 ray = worldDirection(viewRay(pixel));
#ifdef VOLUME
    const float depth = min(isSky(stored) ? 100 : viewDepth(stored), 100);
    const float3 normal = normalize(ray);
    const float3 start = cameraPosition();
    const float reach = .02;
    const float limit = 1;
#else
    if (isSky(stored))
    {
        Light[id.xy] = 1;
#ifdef MIXED
        Direct[id.xy] = 1;
#endif
        Guide[id.xy] = 0;
        return;
    }
    const float depth = viewDepth(stored);
    float trust;
    const float3 normal = normalize(worldDirection(surfaceNormal(pixel, 0, viewRay(pixel) * depth, trust)));
    const float3 start = cameraPosition() + ray * depth;
    const float reach = Trace.y ? s_Reach : .04;
    const float limit = Trace.y ? 32 : 1;
#endif
    const float3 position = cameraPosition() + ray * depth;
    bool stationary;
    float4 guide;
    float4 old = reproject(position, normal, id.xy, stationary, guide);
    // A negative age queues a bounce update even when a short-lived light is
    // already gone by the next visit to this tile.
    const bool queued = old.w < 0;
    old.w = abs(old.w);
    bool dirty = false, reset = false, bounceDirty = false;
    if (old.w > 0)
        changes(start, position, reach, dirty, reset, bounceDirty);
    const bool motion = old.w > 0 && (moving(start, position, reach, Low, High) || moving(start, position, reach, LastLow, LastHigh));
    if (motion)
        old.w = min(old.w, 4);
    // Direct changes update immediately. Refresh the wider bounce footprint and
    // wind-driven visibility in coherent workgroups while their history converges.
    const uint phase = hash(id.x / 8 + (id.y / 8) * Grid.x);
    bool refresh = Air.z && ((phase + Trace.w) & 7u) == 0;
#ifndef VOLUME
    const bool bounceChanged = Trace.y && (queued || bounceDirty);
    dirty = (Trace.x || reset) && dirty;
    refresh = refresh || (bounceChanged && ((phase + Trace.w) & 3u) == 0);
    if (bounceChanged && !refresh && stationary && !motion && !dirty && old.w >= limit)
    {
        Guide[id.xy] = float4(guide.xyz, depth);
        Light[id.xy] = float4(old.rgb, -old.w);
        return;
    }
#endif
    const bool settled = stationary && !motion && !refresh && old.w >= limit;
    if (settled && !dirty)
    {
        Guide[id.xy] = float4(guide.xyz, depth);
        Light[id.xy] = old;
        return;
    }
#ifdef VOLUME
    // The level supplies finite shafts and projectors. Clear air outside
    // those volumes contributes no directional scattering.
    Guide[id.xy] = float4(0, 0, 0, depth);
    Light[id.xy] = float4(scattering(start, position), 1);
#else
    if (reset)
        old.w = min(old.w, 2);
    const float count = min(old.w + 1, stationary ? limit : min(10, limit));
    float visibility;
    float3 direct;
    // The camera-facing normal of unresolved geometry cannot support a sharp
    // terminator. Retain a diffuse response until both tangents are known.
    const float3 sample = irradiance(id.xy, position, normal, depth, visibility, direct) * lerp(.25, 1, trust);
    direct *= lerp(.25, 1, trust);
    // Keep the unfiltered bounce and its second luminance moment across frames.
    // Direct-only frames use the same guide channel for solar visibility.
    const float luminance = brightness(sample);
    const float statistic = Trace.y ? lerp(guide.z, luminance * luminance, rcp(count)) : visibility;
    Guide[id.xy] = float4(packNormal(normal), statistic, depth);
    Light[id.xy] = float4(Trace.y ? lerp(old.xyz, sample, rcp(count)) : min(direct, 4), count);
#ifdef MIXED
    Direct[id.xy] = float4(direct, visibility);
#endif
#endif
}
