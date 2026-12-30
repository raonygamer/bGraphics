// One sun ray per render pixel. A shadow edge then follows the depth
// buffer instead of the lighting lattice, which keeps every other light.
// Each ray takes one point of the solar disk for the temporal and wavelet
// filters of the ambient occlusion, which integrate the penumbra from
// overlapping casters as it is.
#include "Hit.hlsli"

// Unobstructed fraction and its history code, as the temporal filter reads them.
[[vk::image_format("rg16f")]] RWTexture2D<float2> Samples : register(u0);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Guide : register(u1);

// A direction to a point of the solar disk, uniform in its area.
float3 diskDirection(float2 random)
{
    const float3 axis = Sun.xyz;
    const float3 side = normalize(cross(axis, abs(axis.y) < .98 ? float3(0, 1, 0) : float3(1, 0, 0)));
    const float3 up = cross(side, axis);
    const float radius = Sun.w * sqrt(random.x);
    float s, c;
    sincos(6.2831853 * random.y, s, c);
    return normalize(axis + radius * (c * side + s * up));
}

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
        Samples[id.xy] = float2(1, -2);
        Guide[id.xy] = 0;
        return;
    }
    const float depth = viewDepth(stored);
    const bool held = firstPerson(pixel);
    if (held)
        s_Visibility = 1 | 8;
    float trust;
    float3 normal = receiverNormal(pixel, 0, viewRay(pixel) * depth, trust);
    const float3 position = cameraPosition() + worldDirection(viewRay(pixel)) * depth;
    // At a subpixel rail the neighbouring depth can belong to the room.
    if (trust < 1 && recoverNormal(position, depth, normal, patterned(pixel)))
        trust = 1;
    const float3 origin = position + normal * shadowBias(position, normal, depth);
    // Each pixel turns its own copy of one low-discrepancy sequence, so
    // its history covers the disk and neighbours carry independent errors.
    // A surface turned away from the sun shadows itself: its ray could only
    // meet the surface it starts from. A card lets light through its gaps, and
    // an untrusted normal may face anywhere.
    const bool turned = trust >= 1 && !patterned(pixel) && dot(normal, Sun.xyz) < -.05;
    uint2 hit = 0xffffffffu;
    float range = 1;
    if (!turned)
    {
        const float pixelRadius = depth / (Viewport.w * abs(ProjectionXY.y));
        range = intersectLight(origin, diskDirection(randomPair(id.xy, Trace.w & 4095u)), s_Horizon, pixelRadius, 0, false, hit);
    }
    // The union of the actors' bounds can span the entire street. Only
    // their stream (2) and held receivers need the fast response. The
    // temporal pass carries it through the departure of the shadow.
    const bool moved = held || hit.x == 2;
    // Wind moves many small blades through the disk. Give their hits
    // and misses the same weight across the swept area.
    const float reach = .04 + 20 * Sun.w;
    const bool wind = Air.z && moving(position, position, reach, WindLow, WindHigh, false);
    Samples[id.xy] = float2(range > 0 ? 0 : 1 + range, moved ? s_MovingShare : wind ? s_WindShare : 0);
    Guide[id.xy] = f16tof32(f32tof16(float4(normal * max(trust, s_LeastTrust), depth)));
}
