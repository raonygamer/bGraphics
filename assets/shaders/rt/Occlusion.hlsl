// One noisy estimate of how much of the hemisphere above each surface point the level leaves open.
#include "Rays.hlsli"
#ifdef STATIC_CACHE
#include "Visibility.hlsli"
Texture2D<uint> Stencil : register(t5);
#endif

Texture2D<float4> Guides : register(t3);
Texture2D<float4> PreviousGuides : register(t4);
Texture2D<float2> Filtered : register(t6);
Texture2D<float4> PreviousMoments : register(t7);
[[vk::image_format("rg16f")]] RWTexture2D<float2> Signal : register(u0);

// Reuse the final filtered value in place. Accumulate subpixel movement since
// the last trace so a slow pan cannot drag a converged edge with the camera.
bool settled(uint2 texel, float3 position, float4 guide, out float travel)
{
    travel = 0;
    if (Settings.w == 0 || Sequence.z == 0)
        return false;
    const float4 moments = PreviousMoments.Load(int3(texel, 0));
    if (moments.z < 16 || moments.w < 0)
        return false;
    const float3 previous = mul(float4(position, 1), PreviousWorldToView).xyz;
    const float4 other = PreviousGuides.Load(int3(texel, 0));
    if (previous.z <= 0 || other.w <= 0 || abs(previous.z - other.w) > 0.002 + previous.z * 0.001 ||
        dot(guide.xyz - other.xyz, guide.xyz - other.xyz) > 0.001)
        return false;
    const float2 ndc = previous.xy / previous.z * PreviousProjectionXY.xy + PreviousProjectionXY.zw;
    const float2 offset = (ndc * float2(0.5, -0.5) + 0.5) * Viewport.zw - texelPixel(texel);
    travel = max(0, moments.w - 1) + length(offset);
    return travel < 0.5;
}

#ifdef STATIC_CACHE
// Only the preset budget is adaptive. Explicit counts always use all their
// rays. Require both small variance and near-unanimous visibility so a flat
// history of partial coverage cannot starve a contact shadow.
uint budget(float3 position, float4 guide, uint maximum)
{
    const float3 previous = mul(float4(position, 1), PreviousWorldToView).xyz;
    if (previous.z <= 0)
        return maximum;
    const float2 ndc = previous.xy / previous.z * PreviousProjectionXY.xy + PreviousProjectionXY.zw;
    const int2 q = int2(round(((ndc * float2(.5, -.5) + .5) * Viewport.zw - .5) / Size.z));
    if (!inside(q))
        return maximum;
    const float4 other = PreviousGuides.Load(int3(q, 0));
    const float4 moments = PreviousMoments.Load(int3(q, 0));
    if (moments.z < 8 || moments.w < 0 || abs(previous.z - other.w) > .01 + previous.z * .005 || dot(guide.xyz, other.xyz) < .97)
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
    const float4 guide = Guides.Load(int3(id.xy, 0));
    if (guide.w <= 0)
    {
        Signal[id.xy] = float2(1, -2);
        return;
    }
    const float2 pixel = texelPixel(id.xy);
    const float depth = viewDepth(storedDepth(int2(pixel), 0)); // the guide's is rounded
    const float3 normal = normalize(guide.xyz);
    uint rays = uint(Settings.z);
    const float3 position = worldPosition(pixel, depth);
    const uint first = (Sequence.x % 1024) * rays;
    bool live = false, moving = false, refresh = false;
#ifdef STATIC_CACHE
    if (Stencil.Load(int3(int2(pixel), 0)) & 0xa0u)
    {
        Signal[id.xy] = float2(1, -2);
        return;
    }
    const float3 origin = rayOrigin(position, normal, depth);
    live = nearModel(origin, 0);
    moving = nearModel(origin, 1024);
    // Keep testing the depth and normal every frame. Only stagger the live
    // hemisphere queries for settled receivers in reach of swaying plants.
    const uint phase = hash(id.x / 8 + (id.y / 8) * Size.x);
    refresh = nearModel(origin, 2048) && ((phase + Sequence.x) & 7u) == 0;
#endif
    float travel;
    if (!moving && !refresh && settled(id.xy, position, guide, travel))
    {
        Signal[id.xy] = float2(Filtered.Load(int3(id.xy, 0)).x, 1 + travel);
        return;
    }
#ifdef STATIC_CACHE
    // Reserve a full sequence interval even when skipping rays. Rotate a
    // full-budget check through the workgroups to catch changes promptly.
    if (Options.y && Settings.w && rays > 1 && !moving && !refresh && ((phase + Sequence.x) & 7u))
        rays = budget(position, guide, rays);
    float open;
    if (live)
        open = openShare(position, normal, depth, id.xy, first, rays);
    else
        open = cachedShare(position, normal, depth, id.xy, first, rays);
#else
    const float open = openShare(position, normal, depth, id.xy, first, rays);
#endif
    // For a thin silhouette the hemisphere faces the camera. Its visible
    // surroundings still occlude it even if neither tangent was recovered.
    Signal[id.xy] = float2(open, moving ? -1 : 0);
}
