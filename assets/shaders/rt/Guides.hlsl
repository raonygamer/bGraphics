// World space normal and view depth of every signal texel, from the game's depth. Depth 0 marks sky.
// The normal's length is how far it can be trusted: geometry a pixel or two wide shows no direction.
#include "Surface.hlsli"

[[vk::image_format("rgba16f")]] RWTexture2D<float4> Guides : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (!inside(id.xy))
        return;
    const float2 pixel = texelPixel(id.xy);
    if (isSky(storedDepth(int2(pixel), 0)))
    {
        Guides[id.xy] = 0;
        return;
    }
    const float3 centre = viewPosition(pixel, 0);
    float trust;
    const float3 normal = surfaceNormal(pixel, 0, centre, trust);
    Guides[id.xy] = float4(normalize(worldDirection(normal)) * max(trust, s_LeastTrust), centre.z);
}
