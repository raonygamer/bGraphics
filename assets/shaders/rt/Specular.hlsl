#include "Hit.hlsli"

Texture2D<float4> SceneColour : register(t5);

// A hit visible from the camera can use the rendered material. Check every
// bilinear tap against the hit so silhouettes and the view model cannot bleed.
float4 projected(float3 hit, uint index)
{
    const float3 v = mul((float3x3)ViewToWorld, hit - cameraPosition());
    if (v.z <= .01)
        return 0;
    const float2 ndc = v.xy / v.z * ProjectionXY.xy + ProjectionXY.zw;
    const float2 p = (ndc * float2(.5, -.5) + .5) * Viewport.zw - .5;
    if (any(p < 0) || any(p >= Viewport.zw - 1))
        return 0;
    float4 result = 0;
    [unroll]
    for (uint i = 0; i < 4; ++i)
    {
        const int2 offset = int2(i & 1, i >> 1);
        const int2 tap = int2(p) + offset;
        const float2 w = 1 - abs(frac(p) - offset);
        const float z = storedDepth(tap, index);
        if (!isSky(z) && !(Stencil.Load(int3(tap, 0)) & 0xa0u))
        {
            const float error = abs(v.z - viewDepth(z)) / (.025 + .006 * v.z);
            result += float4(SceneColour.Load(int3(tap, 0)).rgb, 1) * (w.x * w.y * saturate(2 - error));
        }
    }
    return result * saturate(20 * (1 - max(abs(ndc.x), abs(ndc.y))));
}

// Store the intersection independently of its radiance. Even an unchanged
// mirror ray must see this frame's moving image and emitter intensities.
uint2 intersection(float3 origin, float3 direction)
{
    RayDesc ray = { origin, .002, direction, Specular.y };
    RayQuery<RAY_FLAG_NONE> query;
    query.TraceRayInline(Scene, RAY_FLAG_NONE, 1, ray);
    while (query.Proceed())
    {
        if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && covered(query.CandidateInstanceID(), query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics()))
            query.CommitNonOpaqueTriangleHit();
    }
    if (query.CommittedStatus() == COMMITTED_NOTHING)
        return uint2(0, 0);
    return uint2(asuint(query.CommittedRayT()), (query.CommittedInstanceID() << 29) | query.CommittedPrimitiveIndex());
}

float3 radiance(float3 origin, float3 direction, uint index, uint2 sample)
{
    const float3 sky = Tint.rgb * Tint.w * (.15 + .45 * saturate(direction.y));
    if (sample.x == 0)
        return sky;

    const float distance = asfloat(sample.x);
    const float3 hit = origin + direction * distance;
    const float4 screen = projected(hit, index);
    float3 colour = screen.rgb;
    if (screen.a < .999)
    {
        float3 normal, albedo;
        material(sample.y >> 29, sample.y & 0x1fffffffu, direction, normal, albedo);
        const float3 start = hit + .012 * normal;
        float3 light = .1 + nearby(start, normal);
        const float cosine = saturate(dot(normal, Sun.xyz));
        if (cosine > 0 && visible(start, Sun.xyz, s_Horizon))
            light += Tint.rgb * (cosine * Tint.w);
        colour += (1 - screen.a) * saturate(albedo * light);
    }
    return lerp(colour, sky, smoothstep(.85, 1., distance / Specular.y));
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
    // Only opaque static geometry needs a primitive for the material lookup.
    const uint index = code < 0xffffeu ? ((code & 1u) << 29) | (code >> 1) : (code == 0xffffeu ? 3u : 2u) << 29;
    const uint range = ((header >> 24) << 12) | (hit >> 20);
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
    const float3 v = mul(float4(receiverPoint, 1), OldView).xyz;
    if (v.z <= .01)
        return false;
    const float2 ndc = v.xy / v.z * OldLens.xy + OldLens.zw;
    const float2 screen = (ndc * float2(.5, -.5) + .5) * Viewport.zw;
    if (any(screen < 0) || any(screen >= Viewport.zw))
        return false;
    const uint4 prior = loadRecord(OldHits, int2(screen));
    if (!prior.x || prior.y != orientation || (prior.w >> 29) == 2 || (prior.w >> 29) == 5 ||
        abs(f16tof32(prior.x) - v.z) > .001 + v.z * .0008)
        return false;
    const float2 offset = abs(frac(screen) - .5);
    const float3 translation = mul(float4(cameraPosition(), 1), OldView).xyz;
    const float tolerance = .5 * v.z / (Viewport.w * abs(OldLens.y));
    if (max(offset.x, offset.y) > .32 || dot(translation, translation) > tolerance * tolerance)
        return false;
    shifted = max(offset.x, offset.y) > .01 || dot(translation, translation) > .00000001;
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
    const float depth = (Stencil.Load(int3(p, 0)) & 0xc0u) == 0xc0u ? f16tof32(record.x & 0x7fffu) : viewDepth(storedDepth(p, 0));
    const float3 offset = worldDirection(viewRay(position.xy) * depth);
    const float3 normal = unpackNormal(float2(record.y & 65535u, record.y >> 16) * (2. / 65535.) - 1);
    const float3 direction = reflect(normalize(offset), normal);
    const float3 origin = cameraPosition() + offset + normal * clamp(depth * .0008, .008, .04);
    return float4(radiance(origin, direction, 0, uint2(record.z & 0x7fffffffu, record.w)), float(record.x >> 15) / 255);
}
#else
ByteAddressBuffer Panes : register(t10);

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
    const float3 a = asfloat(Panes.Load3(start));
    const float3 b = asfloat(Panes.Load3(start + 12));
    const float3 c = asfloat(Panes.Load3(start + 24));
    normal = normalize(cross(b - a, c - a));
    if (dot(normal, direction) > 0)
        normal = -normal;
    centre = view * query.CommittedRayT();
    return true;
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
    // The viewmodel shares the world depth range. It can receive a
    // reflection, but it must never appear as scenery in projected().
    const bool glass = (mask & 0xc0u) == 0xc0u;
    if (!(mask & 0x40u))
        return 0;
    // The game modulates its sphere map with base texture alpha and
    // its glossy scenery with interpolated vertex alpha. A single draw
    // may cover polished, painted and completely matte surfaces.
    const float coverage = !glass && (mask & 4u) ? SceneColour.Load(int3(p, 0)).a : 1;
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
        normal = receiverNormal(position.xy, index, centre, trust);
        if (trust <= 0)
            return 0;
    }
    const float3 offset = worldDirection(centre);
    const float3 eye = normalize(offset);
    const float3 direction = reflect(eye, normal);
    const float3 origin = cameraPosition() + offset + normal * clamp(centre.z * .0008, .008, .04);
    const float fresnel = pow(saturate(1 + dot(normal, eye)), 5);
    const bool rough = !glass && (mask & 0x10u) != 0;
    const float response = glass ? lerp(.19, .87, fresnel) : rough ? lerp(.075, .46, fresnel) : lerp(.24, .78, fresnel);
    const float weight = saturate(Specular.x * trust * response * coverage);
#ifdef REUSE
    const uint2 xy = uint2(round(saturate(.5 * packNormal(normal) + .5) * 65535));
    const uint orientation = xy.x | (xy.y << 16);
    uint2 sample;
    bool shifted;
    if (!retained(cameraPosition() + offset, origin, direction, orientation, sample, shifted))
        sample = intersection(origin, direction);
    else if (shifted)
        sample.x |= 0x80000000u;
#else
    const uint2 sample = intersection(origin, direction);
#endif
#ifdef ROUGH
    const uint2 hit = uint2(sample.x & 0x7fffffffu, sample.y);
    const float3 colour = radiance(origin, direction, index, hit);
    // BLACK has gloss classes and coverage, not a microfacet texture.
    // Project the lobe at the virtual hit. Reflections tighten near contact.
    const float path = hit.x ? asfloat(hit.x) : Specular.y;
    const float spread = Specular.z * (glass ? .05 : rough ? .15 : lerp(.13, .085, coverage));
    const float radius = spread * spread * (.5 * Viewport.w * abs(ProjectionXY.y)) * path / (path + centre.z);
    const uint3 rgb = uint3(round(saturate(colour) * 127));
    signal = rgb.x | (rgb.y << 7) | (rgb.z << 14) | (uint(round(weight * 127)) << 21) |
             (uint(round(min(radius * 4, 15))) << 28);
#endif
#ifdef REUSE
    return uint4(f32tof16(centre.z) | (uint(round(weight * 255)) << 15), orientation, sample);
#elif defined(ROUGH)
    return 0;
#else
    return float4(radiance(origin, direction, index, sample), weight);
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
    const uint code = unit < 2 ? (record.w << 1) | unit : (unit == 2 || unit == 5 ? 0xfffffu : 0xffffeu);
    // The 16 possible exponents between .002 and 120 m leave 16 mantissa
    // bits. Zero is outside the valid interval and identifies sky.
    const uint bits = record.z & 0x7fffffffu;
    const uint range = bits ? ((bits - 0x3b000000u + 64) >> 7) : 0;
    Hits[p] = record.x | ((record.z >> 31) << 23) | ((range >> 12) << 24);
    Hits[p + planeOffset()] = record.y;
    Hits[p + 2 * planeOffset()] = (range << 20) | (code & 0xfffffu);
#endif
}
#endif
#endif
