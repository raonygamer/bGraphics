#include "Hit.hlsli"

// The title can draw the first-person list after blurring the lit world.
// Only unlit foreground materials need a diffuse contribution at this point.
// Trace direct light on the lighting lattice. The hands and weapon
// share one directional estimate of the indirect illumination.

// a late first-person receiver and the origin of its visibility rays
bool heldReceiver(float2 position, uint index, out float3 centre, out float3 normal, out float3 origin)
{
    centre = normal = origin = 0;
    const int2 p = int2(position);
    if ((Stencil.Load(int3(p, 0)) & 0x28u) != 0x28u)
        return false;
    const float stored = storedDepth(p, index);
    if (isSky(stored))
        return false;
    centre = viewRay(position) * viewDepth(stored);
    float trust;
    normal = receiverNormal(position, index, centre, trust);
    origin = cameraPosition() + worldDirection(centre) + normal * (.009 + centre.z * .0008);
    return true;
}

#ifdef CELLS
#include "Bounce.hlsli"

[[vk::image_format("rgba16f")]] RWTexture2D<float4> CellLight : register(u0);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> CellGuide : register(u1);

// The world history describes the blurred scene behind the gun. Integrate
// an ambient cube at the camera for the moving hands and weapon instead.
// Each extra group covers one cosine-weighted hemisphere. Static directions
// keep the diffuse response stable without reading stale world history.
groupshared float3 contributions[64];

void probe(uint face, uint lane)
{
    const uint axis = face >> 1;
    float3 normal = 0;
    normal[axis] = (face & 1) ? -1 : 1;
    const float2 sample = float2((lane + .5) / 64, frac(lane * .618033989));
    float distance, share;
    float3 facing;
    uint live;
    contributions[lane] = min(4, bounce(cameraPosition(), cosineDirection(normal, sample), hash(lane), distance, facing, live, share));
    [unroll]
    for (uint step = 32; step > 0; step >>= 1)
    {
        GroupMemoryBarrierWithGroupSync();
        if (lane < step)
            contributions[lane] += contributions[lane + step];
    }
    if (lane == 0)
        CellLight[uint2(face, Grid.y)] = float4(contributions[0] / 64, 0);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    if (group.y == (Grid.y + 7) / 8)
    {
        if (Trace.y && group.x < 6)
            probe(group.x, lane);
        return;
    }
    const uint2 cell = id.xy;
    if (any(cell >= Grid.xy))
        return;
    float3 centre, normal, origin;
    if (!Trace.x || !heldReceiver(samplePixel(cell), 0, centre, normal, origin))
    {
        CellGuide[cell] = 0;
        return;
    }
    s_Visibility = 1 | 8;
    s_PenumbraPairs = 1;
    const float sun = dot(normal, Sun.xyz) > 0 && visible(origin, Sun.xyz, s_Horizon) ? 1 : 0;
    CellLight[cell] = float4(nearby(origin, normal), sun);
    CellGuide[cell] = float4(packNormal(normal), 0, centre.z);
}
#else
Texture2D<float4> CellGuide : register(t3);
Texture2D<float4> CellLight : register(t5);

// Interpolate the cells on the receiver's plane with the world composite's
// quadratic footprint. A silhouette keeps the cells on its own side. A part
// thinner than a cell, with no cell on its surface, takes the cells nearest
// its plane whatever their orientation. As the world composite, no pixel
// traces its own rays: their code alone would cost this pass most of its
// occupancy for the few pixels that need them.
bool cellLight(float2 pixel, float3 centre, float3 normal, out float4 light)
{
    light = 0;
    float4 loose = 0;
    float looseWeight = 0;
    const float2 uv = (pixel - float(Grid.z / 2) - .5) / Grid.z;
    const int2 base = int2(floor(uv + .5));
    const float2 f = uv - base;
    const float3 offset = worldDirection(centre);
    float weight = 0;
    [unroll]
    for (int i = 0; i < 9; ++i)
    {
        const int2 tap = int2(i % 3, i / 3) - 1;
        const int2 cell = clamp(base + tap, 0, int2(Grid.xy) - 1);
        const float4 guide = CellGuide.Load(int3(cell, 0));
        const float3 facing = unpackNormal(guide.xy);
        if (guide.w <= 0)
            continue;
        const float3 delta = worldDirection(viewRay(samplePixel(cell)) * guide.w) - offset;
        const float plane = dot(facing, delta) / (.005 + .002 * centre.z);
        const float range = max(0, abs(guide.w - centre.z) / (.02 + .05 * centre.z) - 1);
        const float2 outer = .5 + f * tap;
        const float2 kernel = select(tap == 0, .75 - f * f, .5 * outer * outer);
        const float support = rcp(1 + plane * plane + range * range);
        const float w = kernel.x * kernel.y * support * support;
        const float4 sample = CellLight.Load(int3(cell, 0));
        loose += w * sample;
        looseWeight += w;
        if (dot(facing, normal) < .9)
            continue;
        light += w * sample;
        weight += w;
    }
    if (weight >= .05)
    {
        light /= weight;
        return true;
    }
    if (looseWeight <= 0)
        return false;
    light = loose / looseWeight;
    return true;
}

#ifdef MULTISAMPLED
float4 pixel(float4 position : SV_Position, uint index : SV_SampleIndex) : SV_Target
{
#else
float4 pixel(float4 position : SV_Position) : SV_Target
{
    const uint index = 0;
#endif
    float3 centre, normal, origin;
    if (!heldReceiver(position.xy, index, centre, normal, origin))
        discard;
    float3 light = Ambient.rgb;
    if (Trace.y)
    {
        // Squared components interpolate the three facing lobes with unit sum.
        light = 0;
        [unroll]
        for (uint axis = 0; axis < 3; ++axis)
        {
            const uint face = 2 * axis + uint(normal[axis] < 0);
            light += normal[axis] * normal[axis] * CellLight.Load(int3(face, Grid.y, 0)).rgb;
        }
    }
    float4 cells;
    if (Trace.x && cellLight(position.xy, centre, normal, cells))
        light += cells.rgb + Tint.rgb * (Tint.w * saturate(dot(normal, Sun.xyz)) * cells.w);
    return diffuseGain(light);
}
#endif
