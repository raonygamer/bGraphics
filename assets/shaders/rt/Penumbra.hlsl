#include "Lighting.hlsli"

Texture2D<float4> Guides : register(t3);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Result : register(u0);

#include "Penumbra.hlsli"

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    loadBlockers(group.xy, lane);
    if (any(id.xy >= Grid.xy))
        return;
    const float4 guide = Guides.Load(int3(id.xy, 0));
    if (guide.w > 0)
        Result[id.xy].w = penumbra(id.xy, guide);
}
