// One sun ray per render pixel. A shadow edge then follows the depth
// buffer instead of the lighting lattice, which keeps every other light.
#include "Hit.hlsli"

[[vk::image_format("r16f")]] RWTexture2D<float> Shadow : register(u0);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Guide : register(u1);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(Viewport.zw)))
        return;
    const float2 pixel = id.xy + .5;
    const float stored = storedDepth(int2(pixel), 0);
    bool composed = !isSky(stored);
#ifdef WORLD_MASK
    // The composite leaves translucent draws and the original first-person
    // model alone. An unlit replacement material keeps its light.
    const uint material = Stencil.Load(int3(pixel, 0));
    composed = composed && !(material & ((material & 0x08u) ? 0u : 0xa0u));
#endif
    if (!composed)
    {
        Shadow[id.xy] = 0;
        if (Sun.w > 0)
            Guide[id.xy] = 0;
        return;
    }
    const float depth = viewDepth(stored);
    if (firstPerson(pixel))
        s_Visibility = 1 | 8;
    float trust;
    float3 normal = receiverNormal(pixel, 0, viewRay(pixel) * depth, trust);
    const float3 position = cameraPosition() + worldDirection(viewRay(pixel)) * depth;
    // At a subpixel rail the neighbouring depth can belong to the room.
    if (trust < 1)
        recoverNormal(position, depth, normal, patterned(pixel));
    const float3 origin = position + normal * min(.08, .009 + depth * .0008);
    // Half of this pixel's footprint, for cutout coverage and subpixel casters.
    // A hard shadow needs neither: the upscaler integrates the jittered edge.
    const float pixelRadius = Sun.w > 0 ? depth / (Viewport.w * abs(ProjectionXY.y)) : 0;
    const float range = blocker(origin, Sun.xyz, s_Horizon, pixelRadius, normal);
    Shadow[id.xy] = range > 0 ? 1 : -range;
    if (Sun.w > 0)
        Guide[id.xy] = float4(packNormal(normal), range, depth);
}
