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
    uint cursor = 0;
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
            limit = distance - emitterBias(source);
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
        return skyRadiance(direction);
    }

    distance = query.CommittedRayT();
    const uint unit = query.CommittedInstanceID();
    const uint primitive = query.CommittedPrimitiveIndex();
    float3 normal, albedo;
    material(unit, primitive, query.CommittedInstanceContributionToHitGroupIndex(),
             query.CommittedTriangleBarycentrics(), (float3x3)query.CommittedWorldToObject3x4(),
             direction, false, normal, albedo);
    // Distant walls visible through an opening still reflect the sun.
    // Restrict the local light search to bounce reach without turning
    // off daylight on a facade as the receiver moves across that limit.
    const float3 hit = origin + direction * distance + .012 * normal;
    float3 incident = Ambient.rgb;
    if (distance < Filter.z)
        incident += indirectLights(hit, normal, seed) * (1 - smoothstep(.8 * Filter.z, Filter.z, distance));
    const float cosine = saturate(dot(normal, Sun.xyz));
    if (cosine > 0 && Tint.w > 0 && visible(hit, Sun.xyz, s_Horizon))
        incident += Tint.rgb * (cosine * Tint.w);
    return albedo * albedo * min(incident, 3) * exp(-Air.y * distance);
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
        const float radius = source.radius;
        if (all(max(b, source.position.xyz + radius) >= low.xyz) && all(min(a, source.position.xyz - radius) <= high.xyz))
            return true;
    }
    return false;
}

// A cone of neighbouring eye rays projects a finite footprint at each
// scattering site. Keep partial transmission through foliage and grilles.
// No receiver plane or surface shadow filter is involved in the medium.
float airVisibility(float3 origin, float3 direction, float radius, float extent)
{
    RayDesc ray = { origin, .002, direction, s_Horizon };
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
    query.TraceRayInline(Scene, RAY_FLAG_NONE, 1, ray);
    float clear = 1;
    while (query.Proceed())
    {
        if (query.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE)
            continue;
        const float footprint = radius + extent * query.CandidateTriangleRayT();
        clear *= 1 - coverage(query.CandidateInstanceID(), query.CandidatePrimitiveIndex(),
                              query.CandidateTriangleBarycentrics(), footprint, true);
        if (clear < 1. / 255.)
            query.CommitNonOpaqueTriangleHit();
    }
    return query.CommittedStatus() == COMMITTED_NOTHING ? clear : 0;
}

// Estimate the fraction of the sky visible from the eye ray. Sample the
// upper hemisphere in proportion to its radiance (1 + 2y). The phase
// function is the only remaining weight. Preserve both sums until after
// reconstruction so a clear sky has exactly unit visibility, even in motion.
float2 skySample(float3 origin, float3 direction, float2 sample, float radius)
{
    const float y = .5 * (sqrt(1 + 8 * sample.x) - 1);
    float sine, cosine;
    sincos(6.2831853 * sample.y, sine, cosine);
    const float2 horizontal = sqrt(saturate(1 - y * y)) * float2(cosine, sine);
    const float3 ray = float3(horizontal.x, y, horizontal.y);
    const float weight = 12.5663706 * phaseFunction(dot(direction, ray));
    return float2(weight * airVisibility(origin, ray, radius, 0), weight);
}

// Adjacent camera rays share the four quarters of each distance stratum.
// Permute the other dimensions independently to cover both sky coordinates.
uint stratum(uint2 cell)
{
    const uint2 bits = uint2(cell.x ^ cell.y, cell.y);
    return ((bits.x & 1u) << 3) | ((bits.y & 1u) << 2) | (bits.x & 2u) | ((bits.y & 2u) >> 1);
}

float3 scattering(float3 start, float3 end, uint2 cell, float age, out float3 distant)
{
    distant = 0;
    if (Air.x <= 0)
        return 0;
    const float3 delta = end - start;
    const float distance = length(delta);
    const float3 direction = delta / max(distance, .0001);

    // Sample the truncated exponential along the eye ray. Constant incident
    // radiance integrates analytically. Only visibility requires ray queries.
    const float loss = 1 - exp(-Air.y * distance);
    const float spread = Grid.z / (Viewport.w * abs(ProjectionXY.y));
    const uint rank = stratum(cell) * 16 + stratum(cell >> 2);
    const float2 jitter = randomPair(cell, uint(age));
    const float shift = (rank + jitter.x) / 256;
    if (any(Ambient.rgb > 0) && loss > 0)
    {
        const uint samples = 1 + ((1 + Trace.z) >> 1);
        const float2 rotation = frac((rank * float2(21, 29) + float2(jitter.y, jitter.x)) / 256 +
                                    age * float2(.41421356, .73205081));
        for (uint k = 0; k < samples; ++k)
        {
            const float t = -log(max(1e-7, 1 - (k + shift) * loss / samples)) / max(Air.y, 1e-8);
            distant.xy += skySample(start + t * direction, direction, frac(rotation + k * float2(.754877666, .569840296)), t * spread);
        }
        distant.xy /= samples;
    }
    if (Tint.w > 0 && loss > 0)
    {
        const uint count = 2 + 2 * Trace.z;
        float exposure = 0;
        for (uint i = 0; i < count; ++i)
        {
            const float u = (float(i) + shift) / count;
            const float t = -log(max(1e-7, 1 - u * loss)) / max(Air.y, 1e-8);
            exposure += airVisibility(start + t * direction, Sun.xyz, t * spread, Sun.w);
        }
        distant.z = exposure / count;
    }

    // Local sources have colour and finite distance. Integrate their actual
    // radiance independently of the normalized sky and sun visibility.
    float3 result = 0;

    // Use the same source shape, angular distribution, attenuation and
    // radiance as direct light and GI. Clip integration to each light sphere.
    uint cursor = 0;
    Emitter source;
    while (nextEmitter(cursor, Counts.x, min(start, end), max(start, end), source))
    {
        const float3 offset = source.position.xyz - start;
        const float along = dot(offset, direction);
        const float3 perpendicular = offset - along * direction;
        const float radial = dot(perpendicular, perpendicular);
        const float halfChord = sqrt(max(0, source.position.w * source.position.w - radial));
        float lo = max(0, along - halfChord), hi = min(distance, along + halfChord);
        if (source.cone.w >= 0)
        {
            // Discard the half-space behind a directed aperture, including
            // when the entire contributing segment fits between two taps.
            const float slope = dot(direction, source.cone.xyz);
            const float plane = dot(offset, source.cone.xyz);
            if (slope > .00001)
                lo = max(lo, plane / slope);
            else if (slope < -.00001)
                hi = min(hi, plane / slope);
            else if (plane >= 0)
                continue;
        }
        if (hi <= lo)
            continue;
        // Map distance x from closest approach to x/(width+x). Uniform
        // steps in this coordinate resolve the inverse-square peak even
        // when a narrow fixture has a long throw. Live sources may carry
        // their own finite attenuation core.
        const float core = source.shape.z > 0 ? source.shape.x / source.shape.z : source.position.w * source.position.w;
        const float width = sqrt(max(.01 / 3.14159265, radial + source.radius * source.radius + core));
        // Split at closest approach. Integrate each side before testing visibility at its
        // centre of energy, so a moving light never depends on a single random distance.
        const float split = clamp(along, lo, hi);
        for (uint side = 0; side < 2; ++side)
        {
            const float a = side ? split : lo, b = side ? hi : split;
            if (b <= a)
                continue;
            // Invert the map in interval form to avoid subtracting nearly
            // equal distances far from the source. dt/du = span * Jacobian.
            const float wa = width + abs(a - along), wb = width + abs(b - along);
            float moment = 0, energy = 0;
            [unroll]
            for (uint k = 0; k < 4; ++k)
            {
                const float u = (k + .5) * .25;
                const float inv = rcp(lerp(wb, wa, u));
                const float t = lerp(a, b, u * wa * inv);
                const float jacobian = (wa * inv) * (wb * inv);
                float3 axis;
                float radius;
                const float radiance = falloff(start + direction * t, source, axis, radius);
                const float weight = jacobian * 3.14159265 * radiance * phaseFunction(dot(direction, axis)) * exp(-Air.y * t);
                energy += weight;
                moment += t * weight;
            }
            if (energy <= 0)
                continue;
            const float3 p = start + direction * (moment / energy);
            const float3 toLight = source.position.xyz - p;
            const float range = length(toLight);
            const float bias = emitterBias(source);
            if (range <= bias || visible(p, toLight / max(range, .001), max(.003, range - bias)))
                result += source.colour.rgb * (energy * (b - a) * .25 * Air.x);
        }
    }
    return result;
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
            direct = resampled(cell, position, receiver, normal);
        else
#endif
            direct = nearby(receiver, normal);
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
    return min(gain, 4);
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
        stationary = true;
#else
        if (trust < .98 || dot(unpackNormal(guide.xy), normal) < .999 || !samePlane(ray, normal, depth, guide.w))
            return 0;
        stationary = true;
#endif
        return diffuseHistory(History.Load(int3(target, 0)));
    }
    const float3 old = mul(float4(position, 1), OldView).xyz;
    if (old.z <= 0)
        return 0;
#ifdef VOLUME
    // Reproject at the mean free path conditioned on scattering before
    // the surface. At low optical depth the centroid tends to the midpoint.
    const float3 eye = mul(float4(cameraPosition(), 1), OldView).xyz;
    const float tau = Air.y * depth * length(ray);
    const float fraction = tau < .1 ? .5 - tau / 12 : rcp(tau) - rcp(exp(min(tau, 80.)) - 1);
    const float3 centre = lerp(eye, old, fraction);
    const float footprint = 2 * Grid.z * centre.z / (Viewport.w * abs(OldLens.y));
    const float travel = length(eye) / max(.001, footprint);
    if (centre.z <= 0 || travel >= 3)
        return 0;
    const float2 ndc = centre.xy / centre.z * OldLens.xy + OldLens.zw;
#else
    const float2 ndc = old.xy / old.z * OldLens.xy + OldLens.zw;
#endif
    const float2 screen = (ndc * float2(.5, -.5) + .5) * Viewport.zw;
    if (any(screen < 0) || any(screen >= Viewport.zw))
        return 0;
    // Match the pixel centres used by samplePixel, including even strides.
    const float2 lattice = (screen - float(Grid.z / 2) - .5) / Grid.z;
    const int2 cell = clamp(int2(floor(lattice + .5)), 0, int2(Grid.xy) - 1);
#ifdef VOLUME
    // A new camera always retraces the current segment. Blend only the
    // sky component where endpoints still agree, with short, continuous
    // confidence through movement and immediate rejection at disocclusions.
    const int2 corner = int2(floor(lattice));
    float4 total = 0;
    for (int i = 0; i < 4; ++i)
    {
        const int2 q = corner + int2(i & 1, i >> 1);
        if (any(q < 0) || any(q >= int2(Grid.xy)))
            continue;
        const float4 prior = Previous.Load(int3(q, 0));
        const float error = abs(prior.w - min(old.z, 100)) / (.025 + .06 * old.z);
        if (prior.w <= 0 || error >= 1)
            continue;
        const float2 kernel = 1 - abs(lattice - q);
        const float age = History.Load(int3(q, 0)).w;
        total += kernel.x * kernel.y * (1 - error) * min(2., age) * float4(prior.rgb, 1);
    }
    if (total.w < .05)
        return 0;
    guide = float4(total.rgb / total.w, depth);
    return float4(0, 0, 0, total.w * (1 - smoothstep(.5, 3, travel)));
#else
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
    guide = Previous.Load(int3(cell, 0));
    if (abs(guide.w - old.z) > .012 + old.z * .007 || dot(unpackNormal(guide.xy), normal) < .94)
        return 0;
    stationary = all(abs(screen - samplePixel(cell)) < .12);
#ifdef MIXED
    // The direct term is retained in place only for the same lattice cell.
    stationary = stationary && all(uint2(cell) == target);
#endif
    return diffuseHistory(History.Load(int3(cell, 0)));
#endif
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
    const float limit = Air.x > 0 && (Tint.w > 0 || any(Ambient.rgb > 0)) ? 4 : 1;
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
#ifdef VOLUME
    if (old.w > 0)
        motion = moving(start, position, reach, Low, High, reusable) || moving(start, position, reach, LastLow, LastHigh, reusable);
#else
    if (reusable || (stationary && limit > 1 && old.w >= Filter.y))
        motion = moving(start, position, reach, Low, High) || moving(start, position, reach, LastLow, LastHigh);
#endif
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
    // Moving geometry can change sky visibility independently of the eye.
    // Updating a local source only invalidates the deterministic integral.
    const float age = !motion && !refresh ? min(old.w, limit - 1) : 0;
    const float sequence = !Grid.w || stationary || !age ? floor(age) : float(Trace.w & 255u);
    float3 distant;
    const float3 local = scattering(start, position, id.xy, sequence, distant);
    const float3 sky = lerp(distant, guide.rgb, age / (age + 1));
    Guide[id.xy] = float4(sky, depth);
    Light[id.xy] = float4(local, age + 1);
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
