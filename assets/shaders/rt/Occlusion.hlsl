// One noisy estimate of how much of the hemisphere above each surface point the level leaves open.
#include "Rays.hlsli"
#include "Surface.hlsli"
#ifdef STATIC_CACHE
#include "Visibility.hlsli"
Texture2D<float4> Bounce : register(t5);

// Only the exact receiver of a ray traced this frame can reuse its answer.
// Grass uses an upward-facing guide, unlike the geometric GI normal.
float diffuseVisibility(uint2 pixel)
{
    if (!s_Share)
        return -1;
    if (any((pixel & 1u) != halfResolutionTap(pixel >> 1)) || (Stencil.Load(int3(pixel, 0)) & 0x50u) == 0x10u)
        return -1;
    const float age = Bounce.Load(int3(pixel >> 1, 0)).w;
    return abs(age) >= s_BounceScale ? float(age > 0) : -1;
}
#else
// The sun's guide of this frame, bound when s_Share is set.
Texture2D<float4> Receivers : register(t5);
#endif

#ifdef JOINT
// The sun's sample and its code, packed beside the occlusion for the filter
// both share: below zero for a receiver the signal leaves out.
Texture2D<float2> Sunlight : register(t6);

float sunSample(uint2 texel)
{
    const float2 sun = Sunlight.Load(int3(texel, 0));
    return sun.y < 0 ? -1 : sun.x + (sun.y >= s_MovingShare ? s_MovedSample : sun.y > 0 ? s_WindSample : 0);
}
#else
Texture2D<float2> Filtered : register(t6);
#endif
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Guides : register(u1);
Texture2D<float4> PreviousGuides : register(t3);
#ifdef JOINT
Texture2D<float4> PreviousHistory : register(t7); // occlusion, the sun, and the frames of each
#else
Texture2D<float4> PreviousMoments : register(t7);
#endif
[[vk::image_format("rg16f")]] RWTexture2D<float2> Signal : register(u0);

#ifdef JOINT
static const float s_RestFrames = 16; // frames of history from which a receiver may skip its rays

// A receiver with a long history traces every other frame. Whole workgroups
// alternate, so that no lane waits for another's rays. The previous texel has
// to pass the temporal filter's own test, which then finds that history too.
bool rests(uint2 texel, float3 position, float3 normal)
{
    if (Settings.w == 0 || (((texel.x >> 3) + (texel.y >> 3) + Sequence.x) & 1) == 0)
        return false;
    const float3 before = mul(float4(pastPoint(position), 1), PreviousWorldToView).xyz;
    if (before.z <= 0)
        return false;
    const int2 q = int2(round(previousTexel(before)));
    if (!inside(q) || PreviousHistory.Load(int3(q, 0)).z < s_RestFrames)
        return false;
    const float4 other = PreviousGuides.Load(int3(q, 0));
    return other.w > 0 && abs(other.w - before.z) <= .02 + before.z * .02 && dot(normalize(other.xyz), normalize(pastDirection(normal))) >= .85;
}
#else
// Only the subpixel residual represents drift on a camera move. Carry the
// prior filtered value and its moments together, bounding both the cumulative
// error and the number of successive transfers across the sampling lattice.
bool settled(uint2 texel, float3 position, float depth, float4 guide, out int2 source, out float travel)
{
    source = texel;
    travel = 0;
    if (Settings.w == 0 || Sequence.z == 0)
        return false;
    if (SampleShift.w)
    {
        // Stay in this cell and keep the accumulated travel from real motion.
        // Shifting to the nearest jittered texel walks visibility across edges.
        const float4 moments = PreviousMoments.Load(int3(texel, 0));
        if (moments.z < 16 || moments.w < 0 || dot(guide.xyz, guide.xyz) < .96)
            return false;
        travel = max(0, moments.w - 1);
        const float4 other = PreviousGuides.Load(int3(texel, 0));
        const float3 ray = worldDirection(viewRay(texelPixel(texel)));
        return travel < .5 && dot(guide.xyz - other.xyz, guide.xyz - other.xyz) <= .001 &&
               samePlane(ray, guide.xyz, depth, other.w);
    }
    const float3 previous = mul(float4(pastPoint(position), 1), PreviousWorldToView).xyz;
    if (previous.z <= 0)
        return false;
    const float2 projected = previousTexel(previous);
    const int2 nearest = int2(round(projected));
    const bool shift = any(nearest != int2(texel));
    if (shift && (!inside(nearest) || dot(guide.xyz, guide.xyz) < .9))
        return false;
    source = nearest;
    const float4 moments = PreviousMoments.Load(int3(source, 0));
    if (moments.z < 16 || moments.w < 0)
        return false;
    travel = max(0, moments.w - 1) + length(projected - source) * Size.z;
    if (shift)
        travel += .0625;
    if (travel >= .5)
        return false;
    const float4 other = PreviousGuides.Load(int3(source, 0));
    const float3 facing = pastDirection(guide.xyz);
    return other.w > 0 && abs(previous.z - other.w) <= .002 + previous.z * .001 &&
           dot(facing - other.xyz, facing - other.xyz) <= .001;
}
#endif

#ifdef STATIC_CACHE
// Only the preset budget is adaptive. Explicit counts always use all their
// rays. Require both small variance and near-unanimous visibility so a flat
// history of partial coverage cannot starve a contact shadow.
uint budget(float3 position, float4 guide, uint maximum)
{
    const float3 previous = mul(float4(pastPoint(position), 1), PreviousWorldToView).xyz;
    if (previous.z <= 0)
        return maximum;
    const int2 q = int2(round(previousTexel(previous)));
    if (!inside(q))
        return maximum;
    const float4 other = PreviousGuides.Load(int3(q, 0));
    const float4 moments = PreviousMoments.Load(int3(q, 0));
    if (moments.z < 8 || moments.w < 0 || abs(previous.z - other.w) > .01 + previous.z * .005 || dot(pastDirection(guide.xyz), other.xyz) < .97)
        return maximum;
    const float variance = max(0, moments.y - moments.x * moments.x);
    const float minority = min(moments.x, 1 - moments.x);
    if (variance < .005 && minority < .03)
        return 1;
    return variance < .02 && minority < .1 ? min(2u, maximum) : maximum;
}
#endif

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (!inside(id.xy))
        return;
#ifdef METRICS
    Metrics[id.xy] = -1;
#endif
    const float2 pixel = texelPixel(id.xy);
    float depth;
    if (!occlusionDepth(pixel, depth))
    {
#ifdef JOINT
        // The guide stays the sun's, which reaches farther than occlusion.
        Signal[id.xy] = float2(-1, sunSample(id.xy));
        return;
#endif
        Guides[id.xy] = 0;
        Signal[id.xy] = float2(1, -2);
        return;
    }
    if (firstPerson(pixel))
    {
        s_Visibility = 1 | 8;
        s_Held = true;
    }
    const float3 position = worldPosition(pixel, depth);
#ifdef STATIC_CACHE
    float trust;
    float3 receiver = receiverNormal(pixel, 0, viewRay(pixel) * depth, trust);
    bool recovered = false;
    [branch]
    if (trust < 1)
    {
        recovered = recoverNormal(position, depth, receiver, patterned(pixel));
        if (recovered)
            trust = 1;
    }
    // Match the guide read by the temporal filter without an intervening dispatch.
    const float4 guide = f16tof32(f32tof16(float4(receiver * max(trust, s_LeastTrust), depth)));
    const float3 normal = s_Share ? receiver : normalize(guide.xyz);
#else
    // The sun's trace has found the same receivers. It leaves out the
    // first-person model, whose normals no ray recovers either.
#ifdef JOINT
    float4 guide = Guides[id.xy];
    const bool recovered = true;
#else
    float4 guide = s_Share ? Receivers.Load(int3(id.xy, 0)) : 0;
    const bool recovered = s_Share;
#endif
    if (guide.w <= 0)
    {
        float trust;
        float3 receiver = receiverNormal(pixel, 0, viewRay(pixel) * depth, trust);
        if (!recovered && trust < 1 && recoverNormal(position, depth, receiver, patterned(pixel)))
            trust = 1;
        // Match the guide read by the temporal filter without an intervening dispatch.
        guide = f16tof32(f32tof16(float4(receiver * max(trust, s_LeastTrust), depth)));
#ifdef JOINT
        Guides[id.xy] = guide;
#endif
    }
    const float3 normal = normalize(guide.xyz);
#endif
#ifndef JOINT
    Guides[id.xy] = guide;
#endif
    uint rays = uint(Settings.z);
    const uint first = (Sequence.x % 1024) * rays;
    bool live = false, moving = false, refresh = false;
#ifdef STATIC_CACHE
    const float3 origin = rayOrigin(position, normal, depth);
    live = nearModel(origin, 0);
    moving = nearModel(origin, 1024);
    // Keep testing the depth and normal every frame. Only stagger the live
    // hemisphere queries for settled receivers in reach of swaying plants.
    const uint phase = hash(id.x / 8 + (id.y / 8) * Size.x);
    refresh = nearModel(origin, 2048) && ((phase + Sequence.x) & 7u) == 0;
#endif
#ifdef JOINT
    const float open = rests(id.xy, position, normal) ? s_RestedSample : openShare(position, normal, depth, id.xy, first, rays);
    Signal[id.xy] = float2(open, sunSample(id.xy));
#else
    float travel;
    int2 source;
    if (!moving && !refresh && settled(id.xy, position, depth, guide, source, travel))
    {
#ifdef METRICS
        Metrics[id.xy] = float2(queries, Options.x == 7 ? 1 : 0);
#endif
        Signal[id.xy] = float2(Filtered.Load(int3(source, 0)).x, (any(source != int2(id.xy)) ? 2 : 1) + travel);
        return;
    }
#ifdef STATIC_CACHE
    // Reserve a full sequence interval even when skipping rays. Rotate a
    // full-budget check through the workgroups to catch changes promptly.
    if (Options.y && Settings.w && rays > 1 && !moving && !refresh && ((phase + Sequence.x) & 7u))
        rays = budget(position, guide, rays);
    const float sharedRay = recovered ? -1 : diffuseVisibility(id.xy);
    float open;
    if (live)
        open = openShare(position, normal, depth, id.xy, first, rays, sharedRay);
    else
        open = cachedShare(position, normal, depth, id.xy, first, rays, sharedRay);
#else
    const float open = openShare(position, normal, depth, id.xy, first, rays);
#endif
#ifdef METRICS
    Metrics[id.xy] = float2(queries, Options.x == 7 ? reuse : float(candidates));
#endif
    Signal[id.xy] = float2(open, moving ? -1 : 0);
#endif
}
