// Reconstruct the line integral, keeping rays ending at different depths
// separate. This pass never feeds the spatially filtered result into history.
#include "Lighting.hlsli"

Texture2D<float4> Guide : register(t3);
Texture2D<float4> Signal : register(t5);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Result : register(u0);

// One two-cell border per group. A 5x5 neighbourhood then costs 144 source
// pairs per 64 output rays, including partial groups along the framebuffer.
groupshared float4 s_Rays[144];

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 local : SV_GroupThreadID, uint index : SV_GroupIndex)
{
    const int2 base = int2(id.xy - local.xy) - 2;
    for (uint i = index; i < 144; i += 64)
    {
        const int2 cell = clamp(base + int2(i % 12, i / 12), 0, int2(Grid.xy) - 1);
        s_Rays[i] = float4(Signal.Load(int3(cell, 0)).rgb, Guide.Load(int3(cell, 0)).w);
    }
    GroupMemoryBarrierWithGroupSync();
    if (any(id.xy >= Grid.xy))
        return;

    const uint start = local.y * 12 + local.x;
    const float depth = s_Rays[start + 26].w;
    const float scale = rcp(.05 + .06 * depth);
    static const float kernel[5] = { 1, 4, 6, 4, 1 };
    float4 sum = 0;
    [unroll]
    for (uint y = 0; y < 5; ++y)
    {
        [unroll]
        for (uint x = 0; x < 5; ++x)
        {
            const float4 sample = s_Rays[start + y * 12 + x];
            const float error = (sample.w - depth) * scale;
            const float w = kernel[x] * kernel[y] / (1 + error * error);
            sum += w * float4(sample.rgb, 1);
        }
    }
    Result[id.xy] = float4(sum.rgb / sum.w, 1);
}
