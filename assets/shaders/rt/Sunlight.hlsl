// One sun ray per render pixel. A shadow edge then follows the depth
// buffer instead of the lighting lattice, which keeps every other light.
// With DISK each ray takes one point of the solar disk for the temporal
// and wavelet filters of the ambient occlusion, which integrate the
// penumbra from overlapping casters as it is.
#include "Hit.hlsli"

#ifdef DISK
// Unobstructed fraction and its history code, as the temporal filter reads them.
[[vk::image_format("rg16f")]] RWTexture2D<float2> Samples : register(u0);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Guide : register(u1);
#else
[[vk::image_format("r16f")]] RWTexture2D<float> Shadow : register(u0);
#endif

#ifdef DISK
// The newest sample's least share where a caster moves, as the air keeps its disk.
static const float s_MovingShare = .5;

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
#endif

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
#ifdef DISK
        Samples[id.xy] = float2(1, -2);
        Guide[id.xy] = 0;
#else
        Shadow[id.xy] = 0;
#endif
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
    if (trust < 1)
        recoverNormal(position, depth, normal, patterned(pixel));
    const float3 origin = position + normal * min(.08, .009 + depth * .0008);
#ifdef DISK
    // Each pixel turns its own copy of one low-discrepancy sequence, so
    // its history covers the disk and neighbours carry independent errors.
    const float range = blocker(origin, diskDirection(randomPair(id.xy, Trace.w & 4095u)), s_Horizon);
    // A caster that moved since the last frame leaves or casts a shadow the
    // history does not know. So does the world under a held model that
    // turns with the camera. A disk ray leaves the sun's axis by Sun.w per
    // metre, which the reach covers for casters within 20 metres.
    const float reach = .04 + 20 * Sun.w;
    const bool moved = held || moving(position, position, reach, Low, High, false) || moving(position, position, reach, LastLow, LastHigh, false) ||
                       (Air.z && moving(position, position, reach, WindLow, WindHigh, false));
    Samples[id.xy] = float2(range > 0 ? 0 : 1 + range, moved ? s_MovingShare : 0);
    Guide[id.xy] = f16tof32(f32tof16(float4(normal * max(trust, s_LeastTrust), depth)));
#else
    // A point sun casts a hard shadow: the upscaler integrates its jittered edge.
    const float range = blocker(origin, Sun.xyz, s_Horizon);
    Shadow[id.xy] = range > 0 ? 1 : -range;
#endif
}
