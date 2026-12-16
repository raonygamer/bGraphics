#include "Hit.hlsli"
#ifdef PROBES
#include "Probes.hlsli"
#endif

Texture2D<float4> Previous : register(t4);
Texture2D<float4> History : register(t6);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Light : register(u0);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Guide : register(u1);

#ifdef RESAMPLE
#include "Reservoirs.hlsli"
#endif

#ifdef MIXED
// Keep the deterministic local term out of the diffuse history.
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Direct : register(u5);
#endif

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
            limit = distance - (source.tubes.w > 0 ? .002 : .04);
        }
    }
    if (total <= 0)
        return 0;
    return visible(hit, selected, max(.003, limit)) ? tint * total : 0;
}

float3 bounce(float3 origin, float3 direction, uint seed, out float distance)
{
    RayDesc ray = { origin, s_Share ? 0 : .002, direction, direction.y > 0 ? s_Horizon : Filter.z };
    RayQuery<RAY_FLAG_NONE> query;
    query.TraceRayInline(Scene, RAY_FLAG_NONE, 1, ray);
    while (query.Proceed())
    {
        if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && covered(query.CandidateInstanceID(), query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics()))
            query.CommitNonOpaqueTriangleHit();
    }
    if (query.CommittedStatus() == COMMITTED_NOTHING)
    {
        distance = s_Horizon;
        if (direction.y <= 0)
            return 0;
        return Tint.rgb * (Tint.w * (.25 + .5 * direction.y));
    }

    distance = query.CommittedRayT();
    if (query.CommittedRayT() > Filter.z)
        return 0;
    const uint unit = query.CommittedInstanceID();
    const uint primitive = query.CommittedPrimitiveIndex();
    float3 normal, albedo;
    material(unit, primitive, direction, normal, albedo);
    const float3 hit = origin + direction * query.CommittedRayT() + .012 * normal;
    float3 incident = Ambient.rgb + indirectLights(hit, normal, seed);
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

// Intersect the visible eye segment with the finite taper of a window beam.
// Its closest point on an infinite ray can be behind the eye or beyond a wall.
float3 stripLight(Emitter strip, float3 start, float3 direction, float distance)
{
    const float3 axis = strip.cone.xyz;
    const float length = 2 * strip.cone.w;
    const float3 source = strip.position.xyz - strip.cone.w * axis;
    const float3 offset = start - source;
    const float height = dot(offset, axis);
    const float slope = dot(direction, axis);
    float2 interval = float2(0, distance);
    if (abs(slope) > .00001)
    {
        const float2 ends = (float2(0, length) - height) / slope;
        interval.x = max(interval.x, min(ends.x, ends.y));
        interval.y = min(interval.y, max(ends.x, ends.y));
    }
    else if (height < 0 || height > length)
        return 0;
    if (interval.y <= interval.x)
        return 0;

    // In units of the local radius the taper becomes a cylinder. Clip the
    // chord in that space, then undo the perspective divide at both ends.
    const float3 radial = offset - height * axis;
    const float3 tangent = direction - slope * axis;
    const float2 radii = max(.025, strip.shape.xy);
    const float2 radius = lerp(radii.x, radii.y, saturate((height + slope * interval) / length));
    const float3 first = (radial + tangent * interval.x) / radius.x;
    const float3 last = (radial + tangent * interval.y) / radius.y;
    const float3 chord = last - first;
    const float squared = dot(chord, chord);
    if (squared > .000001)
    {
        const float centre = -dot(first, chord) / squared;
        const float3 nearest = first + chord * saturate(centre);
        if (dot(nearest, nearest) >= 1)
            return 0;
        const float3 normal = first + chord * centre;
        const float halfChord = sqrt(max(0, 1 - dot(normal, normal)) / squared);
        const float2 ends = saturate(centre + float2(-halfChord, halfChord));
        const float2 weight = ends * radius.x / lerp(radius.y, radius.x, ends);
        interval = lerp(interval.x, interval.y, weight);
    }
    else if (dot(first, first) >= 1)
        return 0;

    // Integrate visibility along the chord. A stair tread should block
    // only the part of the view segment lying in its shadow.
    const float span = interval.y - interval.x;
    const uint samples = Trace.z < 2 ? 1 : 3;
    // Stratify the existing visibility rays across the lens. Neighbouring
    // strips use the same world-space aperture as the camera turns.
    const float3 up = abs(axis.y) < .95 ? float3(0, 1, 0) : float3(1, 0, 0);
    const float3 vertical = normalize(up - dot(up, axis) * axis);
    const float3 horizontal = cross(vertical, axis);

    // Integrate the smooth profile first. A uniform subdivision can
    // assign most of a beam to a single binary visibility test.
    const uint steps = samples == 1 ? 1 : 5;
    float3 moments = 0;
    for (uint k = 0; k < steps; ++k)
    {
        const float x = (k + .5) / steps;
        const float t = interval.x + span * x;
        const float depth = height + t * slope;
        const float fraction = saturate(depth / length);
        const float width = lerp(radii.x, radii.y, fraction);
        const float3 across = radial + tangent * t;
        const float edge = saturate(1 - dot(across, across) / (width * width));
        const float profile = strip.shape.w > 0 ? 4 * fraction * (1 - fraction) : 1 - fraction;
        const float weight = edge * edge * profile * saturate(span / (2 * width)) * exp(-.012 * t);
        moments += weight * float3(1, x, x * x);
    }
    if (moments.x <= 0)
        return 0;

    // Three equally weighted positions centred on the mean have variance
    // 2 * spread^2 / 3. With one sample the spread is zero at the midpoint.
    const float mean = moments.y / moments.x;
    const float spread = sqrt(1.5 * max(0, moments.z / moments.x - mean * mean));
    float energy = 0;
    for (uint i = 0; i < samples; ++i)
    {
        const float t = interval.x + span * saturate(mean + (float(i) - 1) * spread);
        const float depth = height + t * slope;
        const float width = lerp(radii.x, radii.y, saturate(depth / length));
        const float3 across = radial + tangent * t;
        const float3 lens = samples == 1 ? 0 : strip.shape.z * ((float(i) - 1) * .68 * vertical + (i == 1 ? .7 : -.35) * horizontal);
        const float3 delta = axis * (depth - .12) + across * (1 - min(1, radii.x / width)) - lens;
        const float reach = sqrt(dot(delta, delta));
        if (depth <= .16 || visible(start + direction * t - delta, delta / max(.001, reach), max(.003, reach - .02)))
            energy += moments.x;
    }
    return strip.colour.rgb * (energy / (samples * steps));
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
            const float cosine = lerp(source.shape.w, source.cone.w, .06);
            source.cone.w = cosine;
            source.shape.w = lerp(source.shape.w, 1, .65);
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
                // A soft pool of scattering near the bulb gives a regular lamp
                // a short visible shaft without brightening the whole room.
                float weight = falloff(start + direction * t, source, axis, radius) * exp(-.012 * t);
                if (source.cone.w > -1)
                    weight *= 1 + 6 * (1 - smoothstep(.02, .26, radius / min(12, source.position.w)));
                energy += weight;
                moment += t * weight;
            }
            if (energy <= .001)
                continue;
            const float3 p = start + direction * (moment / energy);
            const float3 toLight = source.position.xyz - p;
            const float range = length(toLight);
            const float bias = source.tubes.w > 0 ? .002 : .04;
            if (range <= bias || visible(p, toLight / max(range, .001), max(.003, range - bias)))
                result += source.colour.rgb * (energy * (b - a) * (source.cone.w > -1 ? .001 : .00075));
        }
    }
    return result / (1 + 3 * max(result.r, max(result.g, result.b)));
}

// Give each 2x2 neighbourhood all four quadrants of the diffuse sampling
// domain before the wavelet passes gather them. Rotate the set over time.
float2 diffuseSample(uint2 cell, uint frame)
{
    const uint seed = hash((cell.x >> 1) + hash(cell.y >> 1));
    const uint2 rotation = uint2(seed, hash(seed)) + frame * uint2(0xc13fa9a9u, 0x91e10da5u);
    const uint2 sample = rotation ^ ((cell & 1u) << 31);
    return (sample >> 8) * (1. / 16777216);
}

float3 irradiance(uint2 cell, float3 position, float3 normal, float depth, bool traceDirect, bool traceSun, bool traceBounce, bool exact, out float blockerRange, out float3 direct, out float ageScale)
{
    direct = 0;
    float3 gain = 0;
    blockerRange = 0;
    const float fade = 1 - smoothstep(80, 140, depth);
    const float3 origin = position + normal * min(.08, .009 + depth * .0008);
    if (traceDirect)
    {
        // The cache lives on an unjittered lattice. Intersect the centre ray
        // with this receiver so a refresh samples the same side of a shadow
        // edge regardless of the current FSR phase. Keep the actual sampled
        // depth for history rejection, bounce rays and disocclusions.
        float3 receiver = origin;
        if (any(Jitter))
        {
            const float3 centre = worldDirection(viewRay(samplePixel(cell) + Jitter));
            const float facing = dot(normal, centre);
            const float z = dot(normal, position - cameraPosition()) / min(facing, -.001);
            if (facing < -.05 && abs(z - depth) < .005 + depth * .01)
                receiver += cameraPosition() + centre * z - position;
        }
#ifdef MIXED
        if (!traceSun)
            blockerRange = Direct[cell].w;
        else
#endif
        {
            const float pixelRadius = Sun.w > 0 ? depth * Grid.z / (Viewport.w * abs(ProjectionXY.y)) : 0;
            blockerRange = blocker(receiver, Sun.xyz, s_Horizon, pixelRadius, normal);
        }
#ifdef RESAMPLE
        if (!exact)
            direct = resampled(cell, position, receiver, normal) * fade;
        else
#endif
            direct = nearby(receiver, normal) * fade;
    }
    ageScale = 1;
    if (traceBounce)
    {
        // Use the same origin and hemisphere as the full-resolution AO guide.
        // Beyond the diffuse bias limit keep the independent, shorter offset.
        float distance;
        const float3 start = s_Share ? position + normal * min(.08, .01 + depth * .002) : origin;
        gain = bounce(start, cosineDirection(normal, diffuseSample(cell, Trace.w)),
                      hash(cell.x + cell.y * Grid.x) ^ hash(Trace.w), distance);
        if (s_Share && depth <= 35)
            ageScale = distance <= asfloat(Options.z) ? -s_BounceScale : s_BounceScale;
    }
    return min(gain, 4) * fade;
}

float4 reproject(float3 position, float3 ray, float depth, float3 normal, float trust, uint2 target, out bool stationary, out float4 guide)
{
    stationary = false;
    guide = 0;
    if (!Grid.w)
        return 0;
    if (SampleShift.w)
    {
        // A fixed eye permits in-place reuse only for the same receiver.
        // The caller still invalidates moving casters and changed lights.
        guide = Previous.Load(int3(target, 0));
#ifdef VOLUME
        if (guide.w <= 0 || abs(guide.w - depth) > .012 + depth * .007)
            return 0;
        stationary = guide.x < .75 && guide.y < .001;
#else
        if (trust < .98 || dot(unpackNormal(guide.xy), normal) < .999 || !samePlane(ray, normal, depth, guide.w))
            return 0;
        stationary = true;
#endif
        return diffuseHistory(History.Load(int3(target, 0)));
    }
#ifdef VOLUME
    // A translating eye changes the whole integration segment. Reject it
    // before loading any history when it has exceeded the origin tolerance.
    const float3 travel = mul(float4(cameraPosition(), 1), OldView).xyz;
    const float offset = length(travel);
    if (offset > .001)
        return 0;
#endif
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
        // Compare each tap to the receiver plane in the previous view. On
        // sloping floors a one-cell offset can exceed the depth tolerance.
        const float3 oldNormal = mul(float4(normal, 0), OldView).xyz;
        const float2 slope = float2(2, -2) / (Viewport.zw * OldLens.xy);
        const float3 view = old / old.z;
        float4 total = 0;
        float second = 0, weight = 0;
        for (int i = 0; i < 4; ++i)
        {
            const int2 q = corner + int2(i & 1, i >> 1);
            if (any(q < 0) || any(q >= int2(Grid.xy)))
                continue;
            const float4 prior = Previous.Load(int3(q, 0));
            if (prior.w <= 0 || abs(prior.w - old.z) > .02 + old.z * .05 || dot(unpackNormal(prior.xy), normal) < .94)
                continue;
            const float3 offset = view * (prior.w - old.z) + float3((samplePixel(q) - screen) * slope * prior.w, 0);
            if (abs(dot(oldNormal, offset)) > .012 + old.z * .003)
                continue;
            const float2 kernel = 1 - abs(lattice - q);
            const float w = kernel.x * kernel.y;
            const float4 sample = diffuseHistory(History.Load(int3(q, 0)));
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
#ifdef VOLUME
    // The air lattice is at least four pixels apart. Bound total movement
    // since the last integration so a slow pan cannot drag a shaft along.
    const float drift = length(screen - samplePixel(cell));
    guide.x += drift > .001 ? drift : 0;
    guide.y += offset > .0001 ? offset : 0;
    stationary = guide.x < .75 && guide.y < .001;
#else
    stationary = all(abs(screen - samplePixel(cell)) < .12);
#ifdef MIXED
    // The direct term is retained in place only for the same lattice cell.
    stationary = stationary && all(uint2(cell) == target);
#endif
#endif
    return diffuseHistory(History.Load(int3(cell, 0)));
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
    const float trust = 1;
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
    float3 normal = receiverNormal(pixel, 0, viewRay(pixel) * depth, trust);
    const float3 start = cameraPosition() + ray * depth;
    // At a subpixel rail the neighbouring depth can belong to the room.
    // Recover the actual receiving plane before projecting the light sample.
    if (trust < 1 && recoverNormal(start, depth, normal, patterned(pixel)))
        trust = 1;
    const float reach = Trace.y ? Filter.z : .04;
    const float limit = Trace.y ? max(1, Filter.x) : 1;
#endif
    const float3 position = cameraPosition() + ray * depth;
    bool stationary;
    float4 guide;
    float4 old = reproject(position, ray, depth, normal, trust, id.xy, stationary, guide);
#ifndef VOLUME
    // Direct-only history needs no age. Its output alpha is available for
    // the penumbra pass, while Guide.z keeps the unfiltered blocker range.
    if (!Trace.y && stationary)
        old.w = 1;
#endif
    // A negative age queues a bounce update even when a short-lived light is
    // already gone by the next visit to this tile.
    const bool queued = old.w < 0;
    old.w = abs(old.w);
    bool dirty = false, reset = false, bounceDirty = false;
    // A shifted sample always retraces direct visibility and already has
    // a short diffuse history. Only stationary cells can reuse actor shadows.
    const bool cache = Filter.w != 0;
    const bool reusable = cache && stationary && old.w > 0;
    if (reusable || (limit > 1 && old.w > 2))
        changes(start, position, reach, dirty, reset, bounceDirty);
    bool motion = false;
    if (reusable || (stationary && limit > 1 && old.w >= Filter.y))
        motion = moving(start, position, reach, Low, High) || moving(start, position, reach, LastLow, LastHigh);
    // Direct changes update immediately. Refresh the wider bounce footprint and
    // wind-driven visibility in coherent workgroups while their history converges.
    const uint phase = hash(id.x / 8 + (id.y / 8) * Grid.x);
    bool wind = false;
    if (reusable && Air.z && ((phase + Trace.w) & 7u) == 0)
        wind = moving(start, position, reach, WindLow, WindHigh);
    bool refresh = wind;
#ifndef VOLUME
    const bool bounceChanged = Trace.y && (queued || bounceDirty);
    dirty = (Trace.x || reset) && dirty;
#ifdef RESAMPLE
    if (stationary && sampledLastFrame(id.xy))
        dirty = true;
#endif
    refresh = refresh || (bounceChanged && ((phase + Trace.w) & 3u) == 0);
    if (reusable && bounceChanged && !refresh && stationary && !motion && !dirty && old.w >= limit)
    {
        Guide[id.xy] = float4(guide.xyz, depth);
        Light[id.xy] = float4(old.rgb, -old.w);
        return;
    }
#endif
    const bool settled = reusable && !motion && !refresh && old.w >= limit;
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
    float blockerRange;
    float3 direct;
    // The camera-facing normal of unresolved geometry cannot support a sharp
    // terminator. Retain a diffuse response until both tangents are known.
#ifdef MIXED
    // The direct image stays in place. An unchanged receiver can keep its
    // shadow rays even while the diffuse estimate gathers more samples.
    // Only the bounce reaches across the whole indirect radius. A nearby
    // actor may invalidate that estimate without touching the direct path.
    bool traceSun = !reusable || wind;
    if (!traceSun && motion)
        traceSun = moving(start, position, .04, Low, High) || moving(start, position, .04, LastLow, LastHigh);
    const bool traceDirect = traceSun || dirty;
#else
    const bool traceDirect = Trace.x != 0;
    const bool traceSun = traceDirect;
#endif
    bool traceBounce = Trace.y != 0;
#ifdef PROBES
    const bool reliable = trust >= .98 && depth < 80 && !refresh && !queued && !bounceDirty && !dirty && !motion;
    const uint2 key = probeKey(position, normal, depth);
    float4 prior;
    if (reliable && !stationary && Grid.w && (old.w >= 4 || Counts.y == 0) && probeAt(key, prior))
    {
        // Lighting changes take precedence over a valid world address. Never
        // transfer a converged estimate across moving silhouettes.
        if (!moving(start, position, reach, Low, High) && !moving(start, position, reach, LastLow, LastHigh))
        {
            if (old.w < 3)
            {
                old = float4(prior.rgb, 3);
                guide.z = prior.w;
            }
            traceBounce = ((phase + Trace.w) & 3u) == 0;
        }
    }
#endif
    float ageScale;
    const float3 sample = irradiance(id.xy, position, normal, depth, traceDirect, traceSun, traceBounce, stationary, blockerRange, direct, ageScale) * lerp(.25, 1, trust);
    direct *= lerp(.25, 1, trust);
    if (Trace.y && !Filter.x)
    {
        // Without SVGF the composite consumes this result directly.
        Guide[id.xy] = float4(packNormal(normal), blockerRange, depth);
        Light[id.xy] = float4(min(direct + sample, 4), blockerRange);
        return;
    }
    // Keep the unfiltered bounce and its second luminance moment across frames.
    // Direct-only frames use the same guide channel for the blocker range.
    const float count = min(old.w + float(traceBounce || !Trace.y), stationary && !motion ? limit : min(Filter.y, limit));
    const float weight = traceBounce ? rcp(max(count, 1.)) : 0;
    const float luminance = brightness(sample);
    const float statistic = Trace.y ? lerp(guide.z, luminance * luminance, weight) : blockerRange;
    Guide[id.xy] = float4(packNormal(normal), statistic, depth);
    const float3 filtered = Trace.y ? lerp(old.xyz, sample, weight) : min(direct, 4);
    Light[id.xy] = float4(filtered, count * ageScale);
#ifdef PROBES
    if (reliable && count >= 4)
        publish(key, filtered, statistic);
#endif
#ifdef MIXED
    if (traceDirect)
        Direct[id.xy] = float4(direct, blockerRange);
#endif
#endif
}
