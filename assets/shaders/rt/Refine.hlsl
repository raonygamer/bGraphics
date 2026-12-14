// The signal of every pixel where texels stand for several. Pixels that no texel stands for, surfaces
// thinner than a texel and met by it only here and there, are traced themselves: each keeps a short history
// of its own, and a new one gets more rays.
#include "Rays.hlsli"
#include "Upsample.hlsli"

Texture2D<float4> History : register(t6);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Refined : register(u0); // openness, view depth, frames traced, 1

static const uint s_FirstRays = 8, s_Rays = 2;
static const float s_LeastTrustToTrace = 0.5;
static const float s_LongestHistory = 16;

// what the same surface point had last frame, with the frames behind it; 0 without
float2 earlier(float3 position)
{
    const float3 before = mul(float4(position, 1), PreviousWorldToView).xyz;
    if (Settings.w <= 0 || before.z <= 0)
        return 0;
    const float2 ndc = before.xy / before.z * PreviousProjectionXY.xy + PreviousProjectionXY.zw;
    const int2 pixel = int2(floor((ndc * float2(0.5, -0.5) + 0.5) * Viewport.zw));
    if (any(pixel < 0) || any(pixel >= int2(Viewport.zw)))
        return 0;
    const float4 stored = History.Load(int3(pixel, 0));
    return stored.z > 0 && abs(stored.y - before.z) < 0.02 + before.z * 0.02 ? stored.xz : 0;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(Viewport.zw)))
        return;
    Refined[id.xy] = 0;
    const float2 pixel = Viewport.xy + id.xy + 0.5;
    const float stored = storedDepth(int2(pixel), 0);
    if (isSky(stored))
        return;
    Surface surface = surfaceAt(pixel, viewDepth(stored));
    float support;
    const float value = upsampled(surface, pixel, 0, support);
    if (support >= s_FullSupport || surface.Trust < s_LeastTrustToTrace)
    {
        Refined[id.xy] = float4(value, surface.Depth, 0, 1);
        return;
    }
    const float2 history = earlier(surface.Position);
    const uint rays = history.y > 0 ? s_Rays : s_FirstRays;
    const float open = openShare(surface.Position, surface.Normal, surface.Depth, id.xy, (Sequence.x % 1024) * s_FirstRays, rays);
    const float frames = min(history.y + 1, s_LongestHistory);
    Refined[id.xy] = float4(lerp(history.x, lerp(1, open, surface.Trust), history.y > 0 ? 1 / frames : 1), surface.Depth, frames, 1);
}
