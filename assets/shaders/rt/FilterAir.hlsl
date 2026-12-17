// Reconstruct the line integral, keeping rays ending at different depths
// separate. This pass never feeds the spatially filtered result into history.
#include "Lighting.hlsli"

Texture2D<float4> Guide : register(t3);
Texture2D<float4> Signal : register(t5);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Result : register(u0);

// Sky visibility is integrated from a small stochastic sample set. Lamps
// use deterministic quadrature and should keep their sharper silhouettes.
// Both signals already exist in the history pair, in linear radiance.
groupshared float4 s_Sky[196];
groupshared float3 s_Lamps[196];

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 local : SV_GroupThreadID, uint index : SV_GroupIndex)
{
    const int2 base = int2(id.xy - local.xy) - 3;
    for (uint i = index; i < 196; i += 64)
    {
        const int2 cell = clamp(base + int2(i % 14, i / 14), 0, int2(Grid.xy) - 1);
        const float4 sky = Guide.Load(int3(cell, 0));
        s_Sky[i] = sky;
        s_Lamps[i] = max(0, Signal.Load(int3(cell, 0)).rgb - sky.rgb);
    }
    GroupMemoryBarrierWithGroupSync();
    if (any(id.xy >= Grid.xy))
        return;

    const uint start = local.y * 14 + local.x;
    const float depth = s_Sky[start + 45].w;
    const float scale = rcp(.05 + .06 * depth);
    static const float broad[7] = { 1, 4, 7, 9, 7, 4, 1 };
    static const float narrow[7] = { 0, 1, 4, 6, 4, 1, 0 };
    float4 sky = 0, lamps = 0;
    [unroll]
    for (uint y = 0; y < 7; ++y)
    {
        [unroll]
        for (uint x = 0; x < 7; ++x)
        {
            const uint i = start + y * 14 + x;
            const float4 sample = s_Sky[i];
            const float error = (sample.w - depth) * scale;
            const float w = rcp(1 + error * error);
            sky += broad[x] * broad[y] * w * float4(sample.rgb, 1);
            lamps += narrow[x] * narrow[y] * w * float4(s_Lamps[i], 1);
        }
    }
    Result[id.xy] = float4(sky.rgb / sky.w + lamps.rgb / lamps.w, 1);
}
