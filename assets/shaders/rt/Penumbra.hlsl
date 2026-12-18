#include "Lighting.hlsli"

Texture2D<float4> Guides : register(t3);
#ifdef PIXEL
// The trace has already written the hard visibility of every pixel.
[[vk::image_format("r16f")]] RWTexture2D<float> Result : register(u0);
#else
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Result : register(u0);
#endif

#include "Penumbra.hlsli"

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    loadBlockers(group.xy, lane);
    if (any(id.xy >= uint2(tapLimit())))
        return;
    const float4 guide = Guides.Load(int3(id.xy, 0));
#ifdef PIXEL
    // A uniformly clear or covered tile keeps its hard visibility.
    if (guide.w > 0 && s_Coverage == 3)
        Result[id.xy] = penumbra(id.xy, guide);
#else
    if (guide.w > 0)
        Result[id.xy].w = penumbra(id.xy, guide);
#endif
}
