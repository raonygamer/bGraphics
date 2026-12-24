#include "Hit.hlsli"

Texture2D<float4> SceneColour : register(t5);
Texture2D<float4> CellGuide : register(t3);
Texture2D<float4> CellLight : register(t7);
// View normal (octahedral, 0..1) in RG, roughness in B. Alpha ranges
// from .5 for polished metal to 1 for paint, or zero for missing maps.
Texture2D<float4> SceneMaterial : register(t19);

float metalness(float alpha)
{
    return alpha >= .5 ? 2 * (1 - alpha) : 0;
}

float grazing(float3 normal, float3 eye)
{
    return pow(saturate(1 + dot(normal, eye)), 5);
}

// A conductor colours reflected light, approaching white at grazing
// angles. Preserve the hue without applying diffuse shading a second time.
float3 reflectionTint(float3 base, float metal, float fresnel)
{
    const float peak = max(max(base.r, base.g), max(base.b, .001));
    return lerp(1., base / peak, metal * (1 - fresnel));
}

// World-space shading uses the same triangle and diffuse mip whether or not
// the hit is on screen. Reconstruct UVs from the ray and triangle plane so
// the reduced-precision distance in a cached record cannot slide the texture.
float3 diffuseAt(uint unit, uint primitive, float3 origin, float3 direction, out float3 normal)
{
    const uint first = 3 * primitive;
    const float3 a = vertexAt(unit, first);
    const float3 ab = vertexAt(unit, first + 1) - a;
    const float3 ac = vertexAt(unit, first + 2) - a;
    const float3 face = cross(ab, ac);
    const float determinant = dot(face, direction);
    normal = normalize(determinant > 0 ? -face : face);
    const uint offset = unit == 0 ? Counts.z : Counts.w;
    if (!offset)
        return .38;
    const uint material = meshWord(unit, offset + primitive);
    const uint map = material >> 24;
    if (!map || abs(determinant) < 1.e-8)
        return unpackRGB(material);
    const float3 axis = cross(origin - a, direction) / determinant;
    float2 weights = saturate(float2(-dot(axis, ac), dot(axis, ab)));
    weights /= max(1., weights.x + weights.y);
    const uint coords = offset + offset / 3;
    const float2 st = uvAt(unit, coords, meshWord(unit, first)) * (1 - weights.x - weights.y) +
                      uvAt(unit, coords, meshWord(unit, first + 1)) * weights.x +
                      uvAt(unit, coords, meshWord(unit, first + 2)) * weights.y;
    return sampleMip(unit, Tables[unit], map, st);
}

// Static geometry keeps a compact triangle reference. For a moving hit the
// ray query has the only copy of its current barycentrics and normal matrix.
// Shade it here and carry its RGB to the resolve for this frame only.
static const uint s_Live = 2u << 29;
static const uint s_LiveCode = 0xffff0u;

// A hit on a visible surface takes the exact direct light that the lighting
// cells traced for it this frame, reconstructed as the composite does for the
// surface itself. Only cells on the hit's plane count. Hits off screen,
// behind other geometry or across a silhouette trace their own light ray.
bool cellLight(float3 hit, float3 normal, out float3 light)
{
    light = 0;
    if (!Cells.x)
        return false;
    const float3 offset = hit - cameraPosition();
    const float3 view = mul((float3x3)ViewToWorld, offset);
    if (view.z <= .05)
        return false;
    const float2 ndc = view.xy / view.z * ProjectionXY.xy + ProjectionXY.zw;
    const float2 pixel = (ndc - float2(-1, 1)) / float2(2, -2) * Viewport.zw + Viewport.xy;
    if (any(pixel < Viewport.xy) || any(pixel >= Viewport.xy + Viewport.zw))
        return false;
    float2 uv = (pixel - float(Grid.z / 2) - .5) / Grid.z;
    if (Trace.x)
        uv -= Jitter / Grid.z;
    const int2 base = int2(floor(uv + .5));
    const float2 f = uv - base;
    float3 sum = 0;
    float weight = 0;
    [unroll]
    for (int i = 0; i < 9; ++i)
    {
        const int2 tap = int2(i % 3, i / 3) - 1;
        const int2 cell = clamp(base + tap, 0, int2(Grid.xy) - 1);
        const float4 guide = CellGuide.Load(int3(cell, 0));
        const float3 facing = unpackNormal(guide.xy);
        if (guide.w <= 0 || dot(facing, normal) < .9)
            continue;
        const float3 delta = worldDirection(viewRay(samplePixel(cell)) * guide.w) - offset;
        const float plane = dot(facing, delta) / (.005 + .002 * view.z);
        const float range = max(0, abs(guide.w - view.z) / (.02 + .05 * view.z) - 1);
        const float2 outer = .5 + f * tap;
        const float2 kernel = select(tap == 0, .75 - f * f, .5 * outer * outer);
        const float support = rcp(1 + plane * plane + range * range);
        const float w = kernel.x * kernel.y * support * support;
        sum += w * CellLight.Load(int3(cell, 0)).rgb;
        weight += w;
    }
    // The composite fills a partial footprint from .375 of the kernel.
    if (weight < .375)
        return false;
    light = sum / weight;
    return true;
}

// One seed per reflection ray and frame, for the lamp its hit draws.
static uint s_Seed = 0;

float3 illuminate(float3 hit, float3 normal, float3 albedo, float3 direction, float distance)
{
    const float3 sky = sqrt(skyRadiance(direction));
    const float3 start = hit + .012 * normal;
    float3 light = Ambient.rgb;
    float3 lamp, axis = 0;
    float limit = 0;
    uint live;
    // A hit the cells do not cover draws one lamp, as a bounce does.
    if (cellLight(hit, normal, lamp))
    {
        light += lamp;
        lamp = 0;
    }
    else
        lamp = sampledLights(start, normal, s_Seed, axis, limit, live);
    // The lamp and the sun share one traversal.
    const float3 sun = Tint.rgb * (saturate(dot(normal, Sun.xyz)) * Tint.w);
    [loop]
    for (uint k = 0; k < 2; ++k)
    {
        const float3 part = k ? sun : lamp;
        if (any(part > 0) && visible(start, k ? Sun.xyz : axis, k ? s_Horizon : max(.003, limit)))
            light += part;
    }
    const float3 colour = saturate(albedo * sqrt(light));
    return lerp(colour, sky, smoothstep(.85, 1., distance / Specular.y));
}

// A static hit keeps a compact triangle reference. A moving hit is tagged
// live and returns the surface its query found, since only the query holds
// its current barycentrics and normal matrix.
uint2 intersection(float3 origin, float3 direction, out float3 normal, out float3 albedo)
{
    normal = albedo = 0;
    RayDesc ray = { origin, .002, direction, Specular.y };
    RayQuery<RAY_FLAG_NONE> query;
    // Reflection rays alone also see the first-person model, which reflects
    // in the world and in itself.
    query.TraceRayInline(Scene, RAY_FLAG_NONE, 1 | 8, ray);
    while (query.Proceed())
    {
        if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && covered(streamOf(query.CandidateInstanceID(), query.CandidateGeometryIndex()), query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics()))
            query.CommitNonOpaqueTriangleHit();
    }
    if (query.CommittedStatus() == COMMITTED_NOTHING)
        return uint2(0, 0);
    const float distance = query.CommittedRayT();
    const uint unit = streamOf(query.CommittedInstanceID(), query.CommittedGeometryIndex());
    const uint primitive = query.CommittedPrimitiveIndex();
    if (unit < 2)
        return uint2(asuint(distance), (unit << 29) | primitive);
    material(unit, primitive, query.CommittedInstanceContributionToHitGroupIndex(),
             query.CommittedTriangleBarycentrics(), (float3x3)query.CommittedWorldToObject3x4(),
             direction, true, normal, albedo);
    return uint2(asuint(distance), s_Live);
}

// Light along a reflection ray. A live hit is shaded with the surface its
// query returned, a static hit with its reconstructed triangle. Both share
// one lighting call, so the shader holds one copy of the light loop.
float3 shade(float3 origin, float3 direction, uint2 sample, float3 normal, float3 albedo)
{
    if (!sample.x)
        return sqrt(skyRadiance(direction));
    const uint unit = sample.y >> 29;
    const float distance = asfloat(sample.x);
    if (unit != 2)
        albedo = diffuseAt(unit, sample.y & 0x1fffffffu, origin, direction, normal);
    return illuminate(origin + direction * distance, normal, albedo, direction, distance);
}

// A stored live hit carries its colour.
float3 radiance(float3 origin, float3 direction, uint2 sample)
{
    if ((sample.y >> 29) == 2)
        return unpackRGB(sample.y);
    return shade(origin, direction, sample, 0, 0);
}

#if defined(REUSE) || defined(RESOLVE)
// Three contiguous planes. Read or write only the header for empty pixels.
// The normal stays at 16 bits per axis, preserving the exact reuse test.
int2 planeOffset()
{
    return int2(0, int(Viewport.w));
}

uint4 loadRecord(Texture2D<uint> field, int2 p)
{
    const uint header = field.Load(int3(p, 0));
    if (!header)
        return 0;
    const uint axis = field.Load(int3(p + planeOffset(), 0));
    const uint hit = field.Load(int3(p + 2 * planeOffset(), 0));
    const uint code = hit & 0xfffffu;
    const uint range = ((header >> 24) << 12) | (hit >> 20);
    if (code >= s_LiveCode)
        return uint4(header & 0x7fffffu, axis, 0, s_Live | ((code & 15u) << 20) | range);
    const uint index = ((code & 1u) << 29) | (code >> 1);
    const uint distance = range ? (range << 7) + 0x3b000000u : 0;
    return uint4(header & 0x7fffffu, axis, distance | ((header & 0x800000u) << 8), index);
}
#endif

#if defined(REUSE)
Texture2D<uint> OldHits : register(t6);
[[vk::image_format("r32ui")]] RWTexture2D<uint> Hits : register(u0);

// Reproject the receiver and validate the ray itself, not the screen colour.
// A displaced hit may be carried once. Exact matches can persist.
bool retained(float3 receiverPoint, float3 origin, float3 direction, uint orientation, out uint2 sample, out bool shifted)
{
    sample = 0;
    shifted = false;
    if (!Specular.w)
        return false;
    const float3 past = pastPoint(receiverPoint);
    const float3 v = mul(float4(past, 1), OldView).xyz;
    if (v.z <= .01)
        return false;
    const float2 ndc = v.xy / v.z * OldLens.xy + OldLens.zw;
    const float2 screen = (ndc * float2(.5, -.5) + .5) * Viewport.zw;
    if (any(screen < 0) || any(screen >= Viewport.zw))
        return false;
    const uint4 prior = loadRecord(OldHits, int2(screen));
    if (!prior.x || prior.y != orientation || (prior.w >> 29) == 2 ||
        abs(f16tof32(prior.x) - v.z) > .001 + v.z * .0008)
        return false;
    const float2 offset = abs(frac(screen) - .5);
    const float3 translation = mul(float4(cameraPosition(), 1), OldView).xyz;
    // A held receiver also moves through the world as the camera turns.
    const float3 carried = receiverPoint - past;
    const float tolerance = .5 * v.z / (Viewport.w * abs(OldLens.y));
    const float moved = max(dot(translation, translation), dot(carried, carried));
    if (max(offset.x, offset.y) > .32 || moved > tolerance * tolerance)
        return false;
    shifted = max(offset.x, offset.y) > .01 || moved > .00000001;
    if (prior.z & 0x80000000u)
        return false;
    sample = uint2(prior.z & 0x7fffffffu, prior.w);
    if (Low.w)
    {
        // Bounds include the previous and current extents of changed solids.
        const float3 end = origin + direction * (sample.x ? asfloat(sample.x) : Specular.y);
        if (all(max(origin, end) >= Low.xyz - .04) && all(min(origin, end) <= High.xyz + .04))
            return false;
    }
    return true;
}
#endif

#ifdef RESOLVE
Texture2D<uint> Hits : register(t6);
float4 pixel(float4 position : SV_Position) : SV_Target
{
    const int2 p = int2(position.xy);
    const uint4 record = loadRecord(Hits, p);
    if (!record.x)
        return 0;
    // Glass retains the depth of the room behind the pane in the depth buffer.
    const uint mask = Stencil.Load(int3(p, 0));
    const float depth = (mask & 0xc1u) == 0xc0u ? f16tof32(record.x & 0x7fffu) : viewDepth(storedDepth(p, 0));
    const float3 offset = worldDirection(viewRay(position.xy) * depth);
    const float3 normal = unpackNormal(float2(record.y & 65535u, record.y >> 16) * (2. / 65535.) - 1);
    const float3 eye = normalize(offset);
    const float3 direction = reflect(eye, normal);
    const float3 origin = cameraPosition() + offset + normal * clamp(depth * .0008, .008, .04);
    float3 colour = radiance(origin, direction, uint2(record.z & 0x7fffffffu, record.w));
    // The cached hit carries incident light. Apply the current opaque
    // receiver's tint here, including when a live hit supplied the RGB.
    if ((mask & 0x86u) == 6u)
    {
        const float metal = metalness(SceneMaterial.Load(int3(p, 0)).w);
        if (metal > 0)
            colour *= reflectionTint(SceneColour.Load(int3(p, 0)).rgb, metal, grazing(normal, eye));
    }
    return float4(colour, float(record.x >> 15) / 255);
}
#else

// Only the stencil-covered pixels pay for this primary intersection.
// Mask 2 isolates the nearest surviving pane from the room behind it.
bool paneSurface(float3 view, float farDepth, out float3 centre, out float3 normal)
{
    centre = normal = 0;
    const float3 direction = worldDirection(view);
    RayDesc ray = { cameraPosition(), .001, direction, farDepth };
    RayQuery<RAY_FLAG_NONE> query;
    query.TraceRayInline(Scene, RAY_FLAG_NONE, 2, ray);
    while (query.Proceed()) {}
    if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
        return false;
    const uint start = 36 * query.CommittedPrimitiveIndex();
    const float3 a = asfloat(Live[0].Load3(start));
    const float3 b = asfloat(Live[0].Load3(start + 12));
    const float3 c = asfloat(Live[0].Load3(start + 24));
    normal = normalize(cross(b - a, c - a));
    if (dot(normal, direction) > 0)
        normal = -normal;
    centre = view * query.CommittedRayT();
    return true;
}

// Smooth value noise on an integer hash, exact far from the origin.
// Matches waveNoise in the raster water shader.
float waveNoise(float2 p)
{
    const float2 cell = floor(p), f = p - cell;
    const uint2 q = uint2(int2(cell));
    float4 corner;
    for (uint i = 0; i < 4; ++i)
    {
        const uint2 k = (q + uint2(i & 1u, i >> 1)) * uint2(1597334673u, 3812015801u);
        corner[i] = float(((k.x ^ k.y) * 1597334673u) >> 8) * (1. / 16777216.);
    }
    const float2 u = f * f * (3 - 2 * f);
    return lerp(lerp(corner.x, corner.y, u.x), lerp(corner.z, corner.w, u.x), u.y);
}

// Rebuild the raster water's surface at a world point. Waves finer than
// the pixel footprint fade out as they do under the raster derivatives.
float3 waveNormal(float3 position, float3 eye, float depth)
{
    if (Water.y <= 0)
        return float3(0, 1, 0);
    float2 p = position.xz / Water.z;
    const float pixel = depth / (.5 * Viewport.w * abs(ProjectionXY.y) * Water.z);
    const float2 forward = normalize(eye.xz + float2(1.e-6, 0));
    const float2 across = float2(-forward.y, forward.x) * pixel;
    const float2 along = forward * pixel / max(abs(eye.y), .05);
    // A slow warp, calm and rough patches and drifting headings keep the
    // sum of wave trains from repeating across the surface or in time.
    p += (float2(waveNoise(p * .045 + float2(0, Water.x * .004)), waveNoise(p * .045 + float2(31.7, -Water.x * .003))) - .5) * 9;
    const float gust = .45 + .55 * waveNoise(p * .021 + float2(Water.x * .006, 7.1));
    float2 gradient = 0;
    for (int i = 0; i < 8; ++i)
    {
        const float angle = i * 2.39996323 + .31 + .7 * (waveNoise(float2(i * 3.1, Water.x * .002)) - .5);
        const float2 heading = float2(cos(angle), sin(angle));
        const float frequency = .65 * pow(1.65, float(i));
        const float phase = dot(p, heading) * frequency;
        const float warp = sin(dot(p, float2(-heading.y, heading.x)) * .19 + Water.x * .13 + i * 1.7);
        const float footprint = frequency * max(abs(dot(across, heading)), abs(dot(along, heading)));
        const float resolved = 1 - smoothstep(.7, 2.5, footprint);
        const float amplitude = .022 * pow(.79, float(i)) * lerp(1., gust, .4 + .08 * i);
        gradient += heading * cos(phase + warp * .9 + Water.x * sqrt(frequency) * .65 + i * 2.1) * amplitude * resolved;
    }
    gradient *= Water.y;
    return normalize(float3(-gradient.x, 1, -gradient.y));
}

#if defined(REUSE) || defined(ROUGH)
uint4 receiver(float4 position, uint index, out uint signal)
{
    signal = 0;
#elif defined(MULTISAMPLED)
float4 pixel(float4 position : SV_Position, uint index : SV_SampleIndex) : SV_Target
{
#else
float4 pixel(float4 position : SV_Position) : SV_Target
{
    const uint index = 0;
#endif
    const int2 p = int2(position.xy);
    const uint mask = Stencil.Load(int3(p, 0));
    s_Held = (mask & 0x20u) != 0;
    s_Seed = hash(p.x + (p.y + index * uint(Viewport.w)) * uint(Viewport.z)) ^ hash(Trace.w ^ 0x2545f491u);
#ifdef FOREGROUND
    if (!(mask & 0x20u))
        return 0;
#endif
    // The viewmodel can receive the world reflection but is absent from the TLAS.
    const bool glass = (mask & 0xc1u) == 0xc0u;
    // Replaced water carries its haze visibility in the scene alpha.
    const bool water = (mask & 0xc1u) == 0xc1u && Water.w > 0;
    if (!(mask & 0x40u))
        return 0;
    // The game modulates its sphere map with base texture alpha and
    // its glossy scenery with both texture and vertex alpha. A single draw
    // may cover polished, painted and completely matte surfaces.
    const float4 base = !glass && (mask & 4u) ? SceneColour.Load(int3(p, 0)) : 1;
    const float coverage = base.a;
    if (coverage <= 0)
        return 0;
    const float stored = storedDepth(p, index);
    float3 centre, normal;
    float trust = 1;
    if (glass)
    {
        if (!paneSurface(viewRay(position.xy), isSky(stored) ? 1500 : viewDepth(stored) + .01, centre, normal))
            return 0;
    }
    else
    {
        if (isSky(stored))
            return 0;
        centre = viewRay(position.xy) * viewDepth(stored);
        if (water)
        {
            const float3 ray = normalize(worldDirection(centre));
            normal = waveNormal(cameraPosition() + worldDirection(centre), ray, centre.z);
            if (dot(normal, ray) > 0)
                normal = -normal;
        }
        else
            normal = receiverNormal(position.xy, index, centre, trust);
        if (trust <= 0)
            return 0;
    }
    // Texture sets carry their own normal and roughness, written by the material.
    const float4 authored = !glass && !water && (mask & 2u) ? SceneMaterial.Load(int3(p, 0)) : 0;
    if (authored.w >= .5)
    {
        const float3 mapped = normalize(worldDirection(unpackNormal(authored.xy * 2 - 1)));
        if (dot(mapped, worldDirection(centre)) < 0)
            normal = mapped;
    }
    const float3 offset = worldDirection(centre);
    const float3 eye = normalize(offset);
    const float3 direction = reflect(eye, normal);
    const float3 origin = cameraPosition() + offset + normal * clamp(centre.z * .0008, .008, .04);
    const float fresnel = grazing(normal, eye);
    const bool rough = !glass && !water && (mask & 0x10u) != 0;
    const float response = water ? lerp(.02, 1., fresnel) : glass ? lerp(.19, .87, fresnel) : rough ? lerp(.075, .46, fresnel) : lerp(.24, .78, fresnel);
    // Original held models reflect about a third of the game's chrome.
    // Polished finishes trade more of the diffuse light for reflection.
    const float finish = s_Held && authored.w < .5 ? .3 : 1;
    const float metal = metalness(authored.w);
    const float reflectance = lerp(response, lerp(.70, 1., fresnel), metal);
    const float weight = saturate(Specular.x * trust * reflectance * coverage * finish);
#ifdef ROUGH
    // The resolve rejects zero-weight samples both at the centre and as
    // neighbours. Skip the ray when the stored weight would round to zero.
    const uint strength = uint(round(weight * 127));
    if (!strength)
        return 0;
#endif
    float3 hitNormal = 0, hitAlbedo = 0;
#ifdef REUSE
    const uint2 xy = uint2(round(saturate(.5 * packNormal(normal) + .5) * 65535));
    const uint orientation = xy.x | (xy.y << 16);
    uint2 sample;
    bool shifted;
    if (!retained(cameraPosition() + offset, origin, direction, orientation, sample, shifted))
        sample = intersection(origin, direction, hitNormal, hitAlbedo);
    else if (shifted)
        sample.x |= 0x80000000u;
#else
    const uint2 sample = intersection(origin, direction, hitNormal, hitAlbedo);
#endif
    const uint2 hit = uint2(sample.x & 0x7fffffffu, sample.y);
#if defined(ROUGH) || !defined(REUSE)
    const float3 colour = shade(origin, direction, hit, hitNormal, hitAlbedo) * reflectionTint(base.rgb, metal, fresnel);
#endif
#ifdef REUSE
    // A live hit cannot be found again. Its record carries its colour.
    if ((sample.y >> 29) == 2)
    {
#ifndef ROUGH
        const float3 colour = shade(origin, direction, hit, hitNormal, hitAlbedo);
#endif
        const uint3 rgb = uint3(round(saturate(colour) * 255));
        sample.y |= (rgb.r << 16) | (rgb.g << 8) | rgb.b;
    }
#endif
#ifdef ROUGH
    // The sphere-map mask carries painted lighting as well as reflectivity.
    // Keep it out of the lobe width so a single surface has one finish.
    const float path = hit.x ? asfloat(hit.x) : Specular.y;
    // Authored roughness 0.35 matches the untextured finish.
    const float spread = Specular.z * (authored.w >= .5 ? authored.z * .31 : glass || water ? .05 : rough ? .15 : .11);
    const float radius = spread * spread * (.5 * Viewport.w * abs(ProjectionXY.y)) * path / (path + centre.z);
    const uint3 rgb = uint3(round(saturate(colour) * 127));
    signal = rgb.x | (rgb.y << 7) | (rgb.z << 14) | (strength << 21) |
             (uint(round(min(radius * 4, 15))) << 28);
#endif
#ifdef REUSE
    return uint4(f32tof16(centre.z) | (uint(round(weight * 255)) << 15), orientation, sample);
#elif defined(ROUGH)
    return 0;
#else
    return float4(colour, weight);
#endif
}

#ifdef ROUGH
[[vk::image_format("r32ui")]] RWTexture2D<uint> Signal : register(u1);
#endif
#if defined(REUSE) || defined(ROUGH)
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(Viewport.zw)))
        return;
    const int2 p = int2(id.xy);
    uint signal;
    const uint4 record = receiver(float4(p + .5, 0, 1), id.z, signal);
#ifdef ROUGH
    Signal[p + int2(0, id.z * uint(Viewport.w))] = signal;
#endif
#ifdef REUSE
    if (!record.x)
    {
        Hits[p] = 0;
        return;
    }
    const uint unit = record.w >> 29;
    // A live hit borrows the 20 distance bits and four otherwise reserved
    // triangle bits for its colour. retained() always rejects that tag.
    const uint code = unit == 2 ? s_LiveCode | ((record.w >> 20) & 15u) : (record.w << 1) | unit;
    // The 16 possible exponents between .002 and 120 m leave 16 mantissa
    // bits. Zero is outside the valid interval and identifies sky.
    const uint bits = record.z & 0x7fffffffu;
    const uint range = unit == 2 ? record.w & 0xfffffu : bits ? ((bits - 0x3b000000u + 64) >> 7) : 0;
    Hits[p] = record.x | ((record.z >> 31) << 23) | ((range >> 12) << 24);
    Hits[p + planeOffset()] = record.y;
    Hits[p + 2 * planeOffset()] = (range << 20) | (code & 0xfffffu);
#endif
}
#endif
#endif
