// One noisy estimate of how much of the hemisphere above each surface point the level leaves open.
#include "Rays.hlsli"

Texture2D<float4> Guides : register(t3);
[[vk::image_format("rg16f")]] RWTexture2D<float2> Signal : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (!inside(id.xy))
        return;
    const float4 guide = Guides.Load(int3(id.xy, 0));
    const float trust = length(guide.xyz);
    // rays from a surface of unknown direction would start into whatever lies behind it
    if (guide.w <= 0 || trust <= s_LeastTrust * 1.5)
    {
        Signal[id.xy] = float2(1, 0);
        return;
    }
    const float2 pixel = texelPixel(id.xy);
    const float depth = viewDepth(storedDepth(int2(pixel), 0)); // the guide's is rounded
    const float3 normal = normalize(guide.xyz);
    const uint rays = uint(Settings.z);
    const float open = openShare(worldPosition(pixel, depth), normal, depth, id.xy, (Sequence.x % 1024) * rays, rays);
    Signal[id.xy] = float2(lerp(1, open, saturate(trust)), 0);
}
