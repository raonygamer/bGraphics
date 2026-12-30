#include "Hit.hlsli"
#ifdef PROBES
#include "Probes.hlsli"
#endif

Texture2D<float4> Previous : register(t4);
Texture2D<float4> History : register(t6);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Light : register(u0);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Guide : register(u1);

#ifdef VOLUME
[[vk::image_format("rg16f")]] RWTexture2D<float2> BeamSpan : register(u5);
#endif

#ifdef RESAMPLE
#include "Reservoirs.hlsli"
#endif

#ifdef MIXED
// Keep the deterministic local term out of the diffuse history.
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Direct : register(u5);
#endif

#include "Bounce.hlsli"

static const uint s_LightFaded = 1; // a burst that flares or fades, or a light that went out
static const uint s_LightAppeared = 2;
static const float s_TurningFrames = 32; // including this frame

// Changes of the live sources, which are lit exactly every frame, so direct
// light is refreshed at once. One that only moved or flickered leaves the
// converged indirect estimate alone. A burst that fades and a light that
// appears or goes out shorten the diffuse history to its moving length where
// the light they bounce changes most. Stored bounce paths follow the lights
// they know: only one that appears makes them stale.
void changes(float3 start, float3 end, float reach, out bool dirty, out bool switched, out bool bounceDirty, out bool bounceSwitched, out bool bounceStale)
{
    dirty = switched = bounceDirty = bounceSwitched = bounceStale = false;
    float3 delta = end - start;
    const float inv = rcp(max(dot(delta, delta), .00001));
    for (uint i = 0; i < Counts.y; ++i)
    {
        const uint address = Counts.x * 64 + i * 32;
        const float4 change = asfloat(emitters.Load4(address));
        const uint kind = emitters.Load(address + 16);
        const float3 centre = change.xyz;
        const float3 offset = centre - start;
        const float3 nearest = offset - delta * saturate(dot(offset, delta) * inv);
        const float broad = change.w + reach;
        const float localRadius = change.w + .04;
        const float squared = dot(nearest, nearest);
        if (squared > broad * broad)
            continue;
        bounceDirty = true;
        bounceSwitched = bounceSwitched || kind >= s_LightFaded;
        bounceStale = bounceStale || kind == s_LightAppeared;
        if (squared <= localRadius * localRadius)
        {
            dirty = true;
            switched = switched || kind >= s_LightFaded;
            if (switched && bounceStale)
                return;
        }
    }
}

// Intersect the camera segment with the emitting half of a spotlight.
// Relative to the closest approach, the cone inequality is
// slope*x - plane >= cosine*sqrt(x*x + radial). For a cone facing the
// camera one root of the squared equation belongs to the opposite nappe.
bool clipSpot(float3 direction, float3 perpendicular, float along, float radial, float4 cone, inout float lo, inout float hi)
{
    const float slope = dot(direction, cone.xyz);
    const float plane = dot(perpendicular, cone.xyz);
    const float cosine = cone.w;
    if (cosine <= 0)
    {
        if (slope > 0)
            lo = max(lo, along + plane / slope);
        else if (slope < 0)
            hi = min(hi, along + plane / slope);
        else
            return plane < 0;
        return hi > lo;
    }

    const float a = (slope - cosine) * (slope + cosine);
    const float b = slope * plane;
    const float c = plane * plane - cosine * cosine * radial;
    const float delta = plane * plane + a * radial;
    if (a <= 0 && (plane >= 0 || delta <= 0))
        return false;

    // Evaluate the near root by the product of the roots. This also
    // handles a camera ray parallel to a generator of the cone (a = 0).
    const float root = cosine * sqrt(max(delta, 0));
    const float q = b + (b < 0 ? -root : root);
    const float nearRoot = q != 0 ? c / q : 0;
    if (a < 0)
    {
        const float farRoot = q / a;
        lo = max(lo, along + min(nearRoot, farRoot));
        hi = min(hi, along + max(nearRoot, farRoot));
    }
    else
    {
        const float edge = along + (plane < 0 ? nearRoot : q / a);
        if (slope > 0)
            lo = max(lo, edge);
        else
            hi = min(hi, edge);
    }
    return hi > lo;
}


// A cone of neighbouring eye rays projects a finite footprint at each
// scattering site. Keep partial transmission through foliage and grilles.
// No receiver plane or surface shadow filter is involved in the medium.
float airVisibility(float3 origin, float3 direction, float radius, float extent, float limit = s_Horizon)
{
    RayDesc ray = { origin, .002, direction, limit };
    s_Query.TraceRayInline(Scene, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 1, ray);
    float clear = 1;
    while (s_Query.Proceed())
    {
        if (s_Query.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE)
            continue;
        const float footprint = radius + extent * s_Query.CandidateTriangleRayT();
        clear *= 1 - coverage(streamOf(s_Query.CandidateInstanceID(), s_Query.CandidateGeometryIndex()), s_Query.CandidatePrimitiveIndex(),
                              s_Query.CandidateTriangleBarycentrics(), footprint, true);
        if (clear < 1. / 255.)
            s_Query.CommitNonOpaqueTriangleHit();
    }
    return s_Query.CommittedStatus() == COMMITTED_NOTHING ? clear : 0;
}

// Estimate the fraction of the sky visible from the eye ray. Sample the
// upper hemisphere in proportion to its radiance (1 + 2y). The phase
// function is the only remaining weight. Preserve both sums until after
// reconstruction so a clear sky has exactly unit visibility, even in motion.
float3 skyRay(float3 direction, float2 sample, out float weight)
{
    const float y = .5 * (sqrt(1 + 8 * sample.x) - 1);
    float sine, cosine;
    sincos(6.2831853 * sample.y, sine, cosine);
    const float2 horizontal = sqrt(saturate(1 - y * y)) * float2(cosine, sine);
    const float3 ray = float3(horizontal.x, y, horizontal.y);
    weight = 12.5663706 * phaseFunction(dot(direction, ray));
    return ray;
}

// Adjacent camera rays share the four quarters of each distance stratum.
// Permute the other dimensions independently to cover both sky coordinates.
uint stratum(uint2 cell)
{
    const uint2 bits = uint2(cell.x ^ cell.y, cell.y);
    return ((bits.x & 1u) << 3) | ((bits.y & 1u) << 2) | (bits.x & 2u) | ((bits.y & 2u) >> 1);
}

// Integrate both strips at every point along the eye ray. The phase
// function varies smoothly across a span, so take it towards the middle
// of the visible part. Visibility needs a separate sample to resolve
// occluders such as a grille or a railing.
float tubePhase(Tube segment, float3 direction)
{
    if (segment.weight <= 0)
        return 0;
    const float3 middle = segment.radial * segment.distance + segment.axis * (.5 * (segment.span.x + segment.span.y));
    const float d = length(middle);
    return segment.weight * phaseFunction(dot(direction, middle) / d) * exp(-Air.y * d);
}

float tubeScatter(float3 p, Emitter source, float3 direction)
{
    float light = tubePhase(tubeAt(p, 0, source, -1), direction);
    light += tubePhase(tubeAt(p, 0, source, 1), direction);
    return light * tubeRange(p, source);
}

// Stratify visibility over the emitting aperture as well as the path.
// An unoccluded point still uses the full integrated radiance. Returns the
// length of the visibility ray, or zero when nothing can block the source.
float localRay(float3 p, Emitter source, uint sample, float3 shift, out float3 ray)
{
    const float3 centre = source.position.xyz - p;
    ray = 0;
    if (source.tubes.w > 0)
    {
        Tube left = tubeAt(p, 0, source, -1);
        Tube right = tubeAt(p, 0, source, 1);
        const float target = ((sample + .5) / 8) * (left.weight + right.weight);
        if (left.inside)
            return 0;
        float distance;
        if (target < left.weight)
            distance = tubeRay(left, source, target / left.weight, ray);
        else
            distance = tubeRay(right, source, (target - left.weight) / max(1e-12, right.weight), ray);
        return distance <= 0 ? 0 : max(.003, distance);
    }
    float shell = 0;
    if (!plume(source) && source.radius > 0)
    {
        const bool sphere = source.cone.w <= -1;
        if (sphere && dot(centre, centre) <= source.radius * source.radius)
            return 0;
        const float3 axis = sphere ? normalize(centre) : source.cone.xyz;
        const float3 tangent = normalize(cross(axis, abs(axis.y) < .98 ? float3(0,1,0) : float3(1,0,0)));
        const float2 disk = s_Disk[sample >> 1] * (sample & 1 ? -source.radius : source.radius);
        shift = disk.x * tangent + disk.y * cross(axis, tangent);
        shell = sphere ? source.radius : 0;
    }
    const float distance = apertureRay(centre, shift, shell, ray);
    const float bias = source.radius > 0 ? .002 : emitterBias(source);
    return distance <= bias ? 0 : max(.003, distance - bias);
}

// The sky integral is normalized by the total phase weight. The solar
// disk contributes a separate visibility estimate over the same segment.
float3 skyScattering(float3 start, float3 end, uint2 cell, float age, float spread)
{
    float3 distant = 0;
    const float3 delta = end - start;
    const float distance = length(delta);
    const float3 direction = delta / max(distance, .0001);

    // Sample the truncated exponential along the eye ray. Constant incident
    // radiance integrates analytically. Only visibility requires ray queries.
    const float loss = 1 - exp(-Air.y * distance);
    const uint rank = stratum(cell) * 16 + stratum(cell >> 2);
    const float2 jitter = randomPair(cell, uint(age));
    const float shift = frac((rank + jitter.x) / 256 + age * .61803399);
    // Sky and sun samples share one traversal.
    const uint samples = any(Ambient.rgb > 0) && loss > 0 ? 1 + (Trace.z >> 1) : 0;
    const uint count = Tint.w > 0 && loss > 0 ? 1 + Trace.z : 0;
    const float2 rotation = frac((rank * float2(21, 29) + float2(jitter.y, jitter.x)) / 256 +
                                age * float2(.41421356, .73205081));
    float exposure = 0;
    [loop]
    for (uint k = 0; k < samples + count; ++k)
    {
        const bool sky = k < samples;
        const float u = sky ? (k + shift) / samples : (float(k - samples) + shift) / count;
        const float t = -log(max(1e-7, 1 - u * loss)) / max(Air.y, 1e-8);
        float weight = 0;
        const float3 ray = sky ? skyRay(direction, frac(rotation + k * float2(.754877666, .569840296)), weight) : Sun.xyz;
        const float open = airVisibility(start + t * direction, ray, t * spread, sky ? 0 : Sun.w);
        if (sky)
            distant.xy += float2(weight * open, weight);
        else
            exposure += open;
    }
    if (samples)
        distant.xy /= samples;
    if (count)
        distant.z = exposure / count;
    return distant;
}

// A narrow aperture can enter or leave a whole row of cells during a
// turn. Integrate over the angular footprint as well as along the ray.
// Keep a permutation of all sixteen path strata in each 4x4 group.
float3 lampScattering(float3 start, float depth, uint2 cell, uint frame, float spread, out float2 span)
{
    span = float2(0, depth);
    float3 moments = 0;
    if (!Counts.x)
        return 0;
    const uint rank = stratum(cell);
    const float2 phase = frac((rank + .5) / 16 * float2(3, 7) + frame * float2(.754877666, .569840296));
    const float2 pixel = samplePixel(cell) + VolumeProjection.xy + (phase - .5) * Grid.z;
    const float3 ray = worldDirection(viewRay(pixel));
    const float3 end = start + ray * depth;
    const float distance = length(ray) * depth;
    const float3 direction = normalize(ray);
    const uint path = rank ^ ((frame * 11u) & 15u);
    float3 result = 0;

    // Use the same source shape, angular distribution, attenuation and
    // radiance as direct light and GI. Clip integration to each light sphere.
    uint cursor = 0;
    Emitter source;
    while (nextEmitter(cursor, Counts.x, min(start, end), max(start, end), source))
    {
        const float3 offset = source.position.xyz - start;
        float along = dot(offset, direction);
        const float3 perpendicular = offset - along * direction;
        const float radial = dot(perpendicular, perpendicular);
        const float halfChord = sqrt(max(0, source.position.w * source.position.w - radial));
        float lo = max(0, along - halfChord), hi = min(distance, along + halfChord);
        if (hi <= lo)
            continue;
        if (source.cone.w >= 0)
        {
            if (!clipSpot(direction, perpendicular, along, radial, source.cone, lo, hi))
                continue;
        }
        // Map distance x from closest approach to x/(width+x). Uniform
        // steps in this coordinate resolve the inverse-square peak even
        // when a narrow fixture has a long throw. Live sources may carry
        // their own finite attenuation core.
        const float core = source.shape.z > 0 ? source.shape.x / source.shape.z : source.position.w * source.position.w;
        float gap = radial;
        if (source.tubes.w > 0)
            gap = tubeFocus(direction, perpendicular, source, along);
        const float width = sqrt(max(.01 / 3.14159265, gap + source.radius * source.radius + core));
        // The integral spans many different occluders. Interleave the
        // distance and source samples across a 4x4 patch. Keep the analytic
        // radiance sum for unobstructed paths through the entire patch.
        const float split = clamp(along, lo, hi);
        float3 origins[2], rays[2], shares[2];
        float2 lengths[2];
        float2 limits = -1, footprints = 0;
        [unroll]
        for (uint side = 0; side < 2; ++side)
        {
            origins[side] = rays[side] = shares[side] = 0;
            lengths[side] = 0;
            const float a = side ? split : lo, b = side ? hi : split;
            if (b <= a)
                continue;
            // Invert the map in interval form to avoid subtracting nearly
            // equal distances far from the source. dt/du = span * Jacobian.
            const float wa = width + abs(a - along), wb = width + abs(b - along);
            const uint index = path ^ (side * 15u);
            // Permute the path strata so each aperture sample occurs twice.
            const uint sample = ((index * 11u) & 15u) >> 1;
            const float3 flame = plume(source) ? flameOffset(source, sample, 8) : 0;
            float4 weights;
            [unroll]
            for (uint k = 0; k < 4; ++k)
            {
                const float u = (k + .5) * .25;
                const float inv = rcp(lerp(wb, wa, u));
                const float t = lerp(a, b, u * wa * inv);
                const float jacobian = (wa * inv) * (wb * inv);
                const float3 p = start + direction * t;
                float radiance;
                if (source.tubes.w > 0)
                    radiance = tubeScatter(p, source, direction);
                else
                {
                    float3 axis;
                    float radius;
                    radiance = falloff(p, source, axis, radius, flame) * phaseFunction(dot(direction, axis));
                }
                weights[k] = jacobian * 3.14159265 * radiance * exp(-Air.y * t);
                lengths[side] += weights[k] * float2(t, t * t);
            }
            const float energy = dot(weights, 1.);
            if (energy <= 0)
                continue;
            lengths[side] /= energy;
            // Stratify visibility by radiant energy, avoiding steps as a
            // shadow cuts across the previous single centre-of-energy ray.
            const float target = energy * ((index + .5) / 16);
            const float3 cdf = float3(weights.x, weights.x + weights.y, dot(weights.xyz, 1.));
            const uint bin = uint(target >= cdf.x) + uint(target >= cdf.y) + uint(target >= cdf.z);
            const float accumulated = bin ? cdf[max(1u, bin) - 1] : 0;
            const float quantile = saturate((target - accumulated) / max(1e-12, weights[bin]));
            const float u = (bin + quantile) * .25;
            const float t = lerp(a, b, u * wa / lerp(wb, wa, u));
            origins[side] = start + direction * t;
            limits[side] = localRay(origins[side], source, sample, flame, rays[side]);
            footprints[side] = t * spread;
            shares[side] = source.colour.rgb * (energy * (b - a) * .25 * Air.x);
        }
        // Trace after both path segments are set up, so that the source is
        // not held across the traversal.
        [loop]
        for (uint side = 0; side < 2; ++side)
        {
            if (limits[side] < 0)
                continue;
            const float open = limits[side] > 0 ? airVisibility(origins[side], rays[side], footprints[side], 0, limits[side]) : 1;
            result += shares[side] * open;
            moments += dot(shares[side], float3(.2126, .7152, .0722)) * open * float3(1, lengths[side]);
        }
    }
    // A rail in front of a distant wall can still be behind the entire
    // illuminated part of the ray. Fit a uniform segment with the same
    // mean distance and variance, using the quadrature already evaluated.
    if (moments.x > 0)
    {
        const float2 mean = moments.yz / moments.x;
        const float radius = sqrt(3 * max(0, mean.y - mean.x * mean.x));
        span = clamp(mean.x + float2(-radius, radius), 0, distance) * (depth / distance);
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

#ifdef BOUNCE_RESERVOIRS
#include "Bounces.hlsli"
#endif
#ifdef EMITTER_RESERVOIRS
#include "EmitterReservoirs.hlsli"
#endif

float3 irradiance(uint2 cell, float3 position, float3 normal, float depth, bool traceDirect, bool traceSun, bool traceBounce, bool exact, out float blockerRange, out float3 direct, out float ageScale)
{
    direct = 0;
    float3 gain = 0;
    blockerRange = 0;
    const float3 origin = position + normal * shadowBias(position, normal, depth);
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
        // The composite may trace its own sun ray at every pixel.
        if (!Cells.z)
        {
            const float pixelRadius = Sun.w > 0 ? depth * Grid.z / (Viewport.w * abs(ProjectionXY.y)) : 0;
            blockerRange = blocker(receiver, Sun.xyz, s_Horizon, pixelRadius, normal);
        }
#ifdef RESAMPLE
        if (!exact)
            direct = resampled(cell, position, receiver, normal);
        else
#endif
#ifdef EMITTER_RESERVOIRS
            direct = liveLights(receiver, normal);
#else
            direct = nearby(receiver, normal);
#endif
    }
    ageScale = 1;
    if (traceBounce)
    {
        // Use the same origin and hemisphere as the full-resolution AO guide.
        // Beyond the diffuse bias limit keep the independent, shorter offset.
        float distance;
        const float3 start = s_Share ? position + normal * min(.08, .01 + depth * .002) : origin;
#ifdef BOUNCE_RESERVOIRS
        gain = resampledBounce(cell, position, start, normal, depth, distance);
#else
        float3 facing;
        uint live;
        float share;
        gain = bounce(start, cosineDirection(normal, diffuseSample(cell, Trace.w)),
                      hash(cell.x + cell.y * Grid.x) ^ hash(Trace.w), distance, facing, live, share);
#endif
        if (s_Share && depth <= 35)
            ageScale = distance <= asfloat(Options.z) ? -s_BounceScale : s_BounceScale;
    }
    gain = min(gain, 4);
#ifdef EMITTER_RESERVOIRS
    // Resampled local light is stochastic. It shares the diffuse history and
    // its filter, with room above the bounce limit for receivers near a source.
    if (traceBounce)
    {
        const float3 lamps = min(resampledEmitters(cell, position, origin, normal, depth), 16);
        gain += lamps;
#ifdef BOUNCE_RESERVOIRS
        s_BounceBefore += lamps;
        s_BounceAfter += lamps;
#endif
    }
#endif
    return gain;
}

#ifndef VOLUME
static const float s_RestingAge = 8;       // frames of history from which lamps are sampled every other frame
static const uint s_InheritedTaps = 12;    // previous cells asked for their light
static const float s_InheritedRadius = 20; // furthest of them, in cells
static const float s_InheritedAge = 4;     // frames their average counts as

static bool s_Inherited = false; // the history comes from receivers around this one

// A receiver that motion has just uncovered has no history of its own. Start
// it from the settled receivers around it on the same surface. A single bounce
// path for each cell would show as dark blotches until enough others follow.
float4 inheritedLight(float2 lattice, float3 position, float3 normal, float depth, uint2 target, out float second)
{
    second = 0;
    const float3 place = pastPoint(position), facing = pastDirection(normal);
    const float2 centre = clamp(lattice, 0, float2(Grid.xy) - 1);
    const float turn = (hash((target.x + target.y * Grid.x) ^ hash(Trace.w)) >> 8) * (6.2831853 / 16777216);
    const float spread = .05 + .03 * depth;
    float4 total = 0;
    float weight = 0;
    for (uint i = 0; i < s_InheritedTaps; ++i)
    {
        float2 offset;
        sincos(turn + i * 2.3999632, offset.y, offset.x);
        const int2 q = int2(floor(centre + offset * (s_InheritedRadius * (i + .5) / s_InheritedTaps) + .5));
        if (any(q < 0) || any(q >= int2(Grid.xy)))
            continue;
        const float4 prior = Previous.Load(int3(q, 0));
        if (prior.w <= 0 || dot(unpackNormal(prior.xy), facing) < .9)
            continue;
        const float3 apart = previousReceiver(q, prior.w) - place;
        if (abs(dot(facing, apart)) > .012 + .003 * depth)
            continue;
        const float4 sample = diffuseHistory(History.Load(int3(q, 0)));
        const float age = abs(sample.w);
        const float w = age / (1 + dot(apart, apart) / (spread * spread));
        total += w * float4(sample.rgb, age);
        second += w * prior.z;
        weight += w;
    }
    if (weight <= 0)
        return 0;
    s_Inherited = true;
    second /= weight;
    return float4(total.rgb / weight, min(total.w / weight, s_InheritedAge));
}
#endif

float4 reproject(float3 position, float3 ray, float depth, float3 normal, float trust, uint2 target, out bool stationary, out float4 guide)
{
    stationary = false;
    guide = 0;
    if (!Grid.w)
        return 0;
    position = pastPoint(position);
    normal = pastDirection(normal);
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
    // Without the jitter cache a fixed eye still has a jittered projection.
    // Its view is unchanged, so each cell keeps its segment and refines it
    // in place, as with a fixed sample. A jittered edge that changes its
    // endpoint falls back to the moving blend.
    const float3 here = mul((float3x3)ViewToWorld, position - cameraPosition());
    const float spacing = 2 * Grid.z * old.z / (Viewport.w * abs(OldLens.y));
    if (length(old - here) <= .02 * spacing + .0005)
    {
        const float4 same = Previous.Load(int3(target, 0));
        if (same.w > 0 && abs(same.w - depth) <= .012 + depth * .007)
        {
            guide = same;
            stationary = true;
            return diffuseHistory(History.Load(int3(target, 0)));
        }
    }
    // Reproject at the mean free path conditioned on scattering before
    // the surface. At low optical depth the centroid tends to the midpoint.
    const float3 eye = mul(float4(cameraPosition(), 1), OldView).xyz;
    const float tau = Air.y * depth * length(ray);
    const float fraction = tau < .1 ? .5 - tau / 12 : rcp(tau) - rcp(exp(min(tau, 80.)) - 1);
    const float3 centre = lerp(eye, old, fraction);
    const float footprint = 2 * Grid.z * centre.z / (Viewport.w * abs(OldLens.y));
    const float travel = length(eye) / max(.001, footprint);
    if (centre.z <= 0 || travel >= 5)
        return 0;
    const float2 ndc = centre.xy / centre.z * OldLens.xy + VolumeProjection.zw;
#else
    const float2 ndc = old.xy / old.z * OldLens.xy + OldLens.zw;
#endif
    const float2 screen = (ndc * float2(.5, -.5) + .5) * Viewport.zw;
    // Match the pixel centres used by samplePixel, including even strides.
    const float2 lattice = latticePosition(screen);
    if (any(screen < 0) || any(screen >= Viewport.zw))
#ifdef VOLUME
        return 0;
#else
        return Trace.y ? inheritedLight(lattice, position, normal, depth, target, guide.z) : 0;
#endif
    const int2 cell = clamp(int2(floor(lattice + .5)), 0, int2(Grid.xy) - 1);
#ifdef VOLUME
    // A new camera always retraces the current segment. Blend the sky and
    // the local beams where endpoints still agree. Reject disocclusions.
    // Without this a moving eye sees each beam from one visibility sample
    // per cell, and occluders in the beam leave blotches after filtering.
    const int2 corner = int2(floor(lattice));
    float4 total = 0;
    float3 beams = 0;
    // Turning in place preserves the path through the medium. Reuse a
    // longer estimate for sub-cell turns. A translating eye changes
    // that path even if its centroid still lands on the same cell.
    const float pan = length(lattice - float2(target));
    const float confidence = 1 - smoothstep(.25, 1.25, max(pan, 2 * travel));
    const float frames = lerp(7., s_TurningFrames - 1, confidence);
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
        const float4 past = History.Load(int3(q, 0));
        // Keep full rejection at an occlusion, with a flat response
        // near zero so a sloped receiver can accumulate across cells.
        const float agreement = 1 - error * error;
        // A negative count marked a changed lamp in the previous resolve.
        const float weight = kernel.x * kernel.y * agreement * min(frames, abs(past.w));
        total += weight * float4(prior.rgb, 1);
        beams += weight * past.rgb;
    }
    if (total.w < .05)
        return 0;
    guide = float4(total.rgb / total.w, depth);
    return float4(beams / total.w, total.w * (1 - smoothstep(.5, 5, travel)));
#else
    // Interpolate only diffuse history. A moving eye or projection jitter can
    // otherwise switch a surface between two independent sample sequences.
    if (Trace.y && any(abs(screen - samplePixel(cell)) >= .12))
    {
        // Each step flips the shift on the other axis. Find the surrounding
        // four samples, then interpolate along their two slanted edges.
        // Using the unshifted cell corners drops a neighbour mid-pan.
        const float2 shift = sampleShift(cell);
        const float2 delta = lattice - cell - shift;
        const int2 side = select(delta + 2 * shift * abs(delta.yx) < 0, -1, 1);
        const float determinant = side.x * side.y - 4 * shift.x * shift.y;
        const float2 blend = saturate((side.yx * delta + 2 * shift * delta.yx) / determinant);
        // Compare each tap to the receiver plane in the previous view. On
        // sloping floors a one-cell offset can exceed the depth tolerance.
        const float3 oldNormal = mul(float4(normal, 0), OldView).xyz;
        const float2 slope = float2(2, -2) / (Viewport.zw * OldLens.xy);
        const float3 view = old / old.z;
        float4 total = 0;
        float second = 0, weight = 0;
        for (int i = 0; i < 4; ++i)
        {
            const int2 index = int2(i & 1, i >> 1);
            const int2 q = cell + index * side;
            if (any(q < 0) || any(q >= int2(Grid.xy)))
                continue;
            const float4 prior = Previous.Load(int3(q, 0));
            if (prior.w <= 0 || abs(prior.w - old.z) > .02 + old.z * .05 || dot(unpackNormal(prior.xy), normal) < .94)
                continue;
            const float3 offset = view * (prior.w - old.z) + float3((samplePixel(q) - screen) * slope * prior.w, 0);
            if (abs(dot(oldNormal, offset)) > .012 + old.z * .003)
                continue;
            const float2 kernel = select(index == 0, 1 - blend, blend);
            const float w = kernel.x * kernel.y;
            const float4 sample = diffuseHistory(History.Load(int3(q, 0)));
            total += w * float4(sample.rgb, abs(sample.w));
            second += w * prior.z;
            weight += w;
        }
        if (weight < .05)
            return inheritedLight(lattice, position, normal, depth, target, guide.z);
        guide.z = second / weight;
        // The accepted taps lie on this receiver's plane. Their history is
        // as converged as their mean age. Scaling the age by the accepted
        // weight would shorten history on foliage every frame in motion.
        return float4(total.rgb / weight, total.w / weight);
    }
    guide = Previous.Load(int3(cell, 0));
    if (abs(guide.w - old.z) > .012 + old.z * .007 || dot(unpackNormal(guide.xy), normal) < .94)
        return Trace.y ? inheritedLight(lattice, position, normal, depth, target, guide.z) : 0;
    stationary = all(abs(screen - samplePixel(cell)) < .12);
#ifdef MIXED
    // The direct term is retained in place only for the same lattice cell.
    stationary = stationary && all(uint2(cell) == target);
#endif
    return diffuseHistory(History.Load(int3(cell, 0)));
#endif
}

#ifdef VOLUME
float segmentDepth(float stored)
{
    const float depth = viewDepth(stored);
    return isSky(stored) || !(depth > 0) ? 100 : min(depth, 100);
}

// Subpixel jitter can flip an air cell between a branch and the sky.
// When the camera is fixed, prefer the same endpoint if it still lies
// in the bilinear footprint. Always use a depth from the current frame.
float volumeDepth(uint2 cell, int2 pixel, float stored)
{
    const float depth = segmentDepth(stored);
    if (Grid.w != 2)
        return depth;
    const float prior = Previous.Load(int3(cell, 0)).w;
    const float tolerance = .012 + .007 * prior;
    if (prior <= 0 || abs(depth - prior) <= tolerance)
        return depth;
    const int2 delta = int2(sign(VolumeProjection.xy));
    const int2 last = int2(Viewport.zw) - 1;
    const bool horizontal = abs(VolumeProjection.x) >= abs(VolumeProjection.y);
    const int2 first = horizontal ? int2(delta.x, 0) : int2(0, delta.y);
    [unroll]
    for (int i = 0; i < 3; ++i)
    {
        const int2 offset = i == 0 ? first : i == 1 ? delta - first : delta;
        const float other = segmentDepth(storedDepth(clamp(pixel + offset, 0, last), 0));
        if (abs(other - prior) <= tolerance)
            return other;
    }
    return depth;
}
#endif

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= Grid.xy))
        return;
    const float2 pixel = samplePixel(id.xy);
    const float stored = storedDepth(int2(pixel), 0);
#ifdef VOLUME
    // Keep the same integration path through the emitting aperture
    // across subpixel shifts, even when tracing every frame.
    const float3 ray = worldDirection(viewRay(pixel + VolumeProjection.xy));
    const float depth = volumeDepth(id.xy, int2(pixel), stored);
    const float3 normal = normalize(ray);
    const float trust = 1;
    const float3 start = cameraPosition();
    const float reach = .02;
    const float limit = Air.x > 0 && (Tint.w > 0 || any(Ambient.rgb > 0)) ? s_TurningFrames : 1;
#else
    const float3 ray = worldDirection(viewRay(pixel));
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
    if (firstPerson(pixel))
    {
        s_Visibility = 1 | 8;
        s_Held = true;
    }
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
#ifdef VOLUME
    // A single invalid history tap otherwise spreads on every subpixel
    // pan. Zero blend weight alone cannot discard a NaN in the old guide.
    if (!all(isfinite(old)) || !all(isfinite(guide)))
    {
        old = guide = 0;
        stationary = false;
    }
#else
    // Direct-only history needs no age. Its output alpha is available for
    // the penumbra pass, while Guide.z keeps the unfiltered blocker range.
    if (!Trace.y && stationary)
        old.w = 1;
#endif
    // A negative age queues a bounce update even when a short-lived light is
    // already gone by the next visit to this tile.
    const bool queued = old.w < 0;
    old.w = abs(old.w);
    bool dirty = false, switched = false, bounceDirty = false, bounceSwitched = false, bounceStale = false;
    // A shifted sample always retraces direct visibility and already has
    // a short diffuse history. Only stationary cells can reuse actor shadows.
    const bool cache = Filter.w != 0;
    const bool reusable = cache && stationary && old.w > 0;
#ifdef VOLUME
    // Newly exposed rays can also contribute to a neighbour's lamp filter.
    if (Counts.y)
#else
    if (reusable || (limit > 1 && old.w > 2))
#endif
        changes(start, position, reach, dirty, switched, bounceDirty, bounceSwitched, bounceStale);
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
    dirty = (Trace.x || switched) && dirty;
#ifdef RESAMPLE
    if (stationary && sampledLastFrame(id.xy))
        dirty = true;
#endif
    refresh = refresh || (bounceChanged && ((phase + Trace.w) & 3u) == 0);
    if (reusable && bounceChanged && !refresh && stationary && !motion && !dirty && old.w >= limit)
    {
        Guide[id.xy] = float4(guide.xyz, depth);
        // Only a light that appeared, fades or went out is queued for the bounce
        // paths. One that moves or flickers sends its change every frame.
        Light[id.xy] = float4(old.rgb, queued || bounceSwitched ? -old.w : old.w);
        return;
    }
#endif
#ifdef VOLUME
    // A fixed ray can settle completely. For camera motion the
    // reprojection already limited the age by the change of path.
    const bool calm = !motion && !(Air.z && moving(start, position, reach, WindLow, WindHigh, false));
    const bool still = stationary && old.w > 0 && limit > 1 && calm;
    const float horizon = still ? 64 : limit;
#else
    const float horizon = limit;
#endif
    const bool settled = reusable && !motion && !refresh && old.w >= horizon;
    if (settled && !dirty)
    {
        Guide[id.xy] = float4(guide.xyz, depth);
        Light[id.xy] = old;
        return;
    }
#ifdef VOLUME
    // The swept bounds of distant casters can cover the whole camera.
    // Refresh visibility there, but keep a short average on segments
    // that passed reprojection. A lone visibility sample otherwise
    // spreads into a bright or dark patch in the spatial filter.
    const float age = min(old.w, horizon - 1);
    const float movingAge = min(age, 4.);
    const uint sequence = Grid.w ? Trace.w & 255u : 0;
    const float spread = Grid.z / (Viewport.w * abs(ProjectionXY.y));
    float3 distant = Air.x > 0 ? skyScattering(start, position, id.xy, sequence, spread) : 0;
    float2 span = float2(0, depth);
    float3 local = Air.x > 0 ? lampScattering(start, depth, id.xy, sequence, spread, span) : 0;
    BeamSpan[id.xy] = span;
    // Keep both histories representable in RGBA16F before the separable
    // sky filter gives each sample a 25 by 25 cell footprint. Preserve the
    // paired visibility and phase weights when rejecting a sky estimate.
    if (!all(isfinite(distant)))
        distant = guide.rgb;
    if (!all(isfinite(local)))
        local = old.rgb;
    const float diskAge = motion || wind ? movingAge : age;
    const float3 history = float3(age, age, diskAge);
    const float3 sky = lerp(distant, guide.rgb, history / (history + 1));
    // A change to the lamp itself must still reach the air immediately.
    const float beamAge = dirty ? 0 : (calm ? age : movingAge);
    Guide[id.xy] = float4(min(sky, 65504.), depth);
    // Invalidate the reconstructed lamp footprint for this frame only.
    // Sky visibility and its sample count survive a muzzle flash.
    Light[id.xy] = float4(min(lerp(local, old.rgb, beamAge / (beamAge + 1)), 65504.), dirty ? -(age + 1) : age + 1);
#else
    // The light a live source bounces arrives as promptly as in motion.
    if (switched)
        old.w = min(old.w, Filter.y);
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
    if (reliable && !stationary && Grid.w && ((old.w >= 4 && !s_Inherited) || Counts.y == 0) && probeAt(key, prior))
    {
        // Lighting changes take precedence over a valid world address. Never
        // transfer a converged estimate across moving silhouettes.
        if (!moving(start, position, reach, Low, High) && !moving(start, position, reach, LastLow, LastHigh))
        {
            if (old.w < 3 || s_Inherited)
            {
                old = float4(prior.rgb, 3);
                guide.z = prior.w;
            }
            traceBounce = ((phase + Trace.w) & 3u) == 0;
        }
    }
#endif
    float ageScale;
#ifdef BOUNCE_RESERVOIRS
    // Stored paths know nothing of a light that appears within the bounce reach.
    s_BounceStale = queued || bounceStale;
#endif
#ifdef EMITTER_RESERVOIRS
    s_EmitterRests = old.w >= s_RestingAge && !motion;
#endif
    const float3 sample = irradiance(id.xy, position, normal, depth, traceDirect, traceSun, traceBounce, stationary, blockerRange, direct, ageScale) * lerp(.25, 1, trust);
    direct *= lerp(.25, 1, trust);
#ifdef BOUNCE_RESERVOIRS
    // The stored paths know how much the live lights changed since the last
    // frame. The average of earlier frames changes with them, or it would
    // trail every burst by its own length. The lamps beside them stay put.
    if (any(s_BounceBefore != s_BounceAfter))
    {
        const float3 follow = clamp(s_BounceAfter / max(s_BounceBefore, 1e-6), .5, 2);
        const float dimmed = brightness(old.rgb * follow) / max(brightness(old.rgb), 1e-6);
        old.rgb *= follow;
        guide.z *= dimmed * dimmed;
    }
#endif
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
