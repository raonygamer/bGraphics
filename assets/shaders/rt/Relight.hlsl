#include "Lighting.hlsli"

Texture2D<float4> Guide : register(t3);
Texture2D<float4> Light : register(t5);
#ifdef WORLD_MASK
Texture2D<uint> Stencil : register(t4);
#endif

#ifndef VOLUME
#include "Silhouette.hlsli"
#endif

float4 resolveLight(float2 pixel, float z)
{
#ifndef VOLUME
    const float3 receiver = viewRay(pixel) * z;
#endif
    float2 uv = (pixel - float(Grid.z / 2) - .5) / Grid.z;
#ifndef VOLUME
    // Visibility rays are centred on the unjittered receiver plane.
    if (Trace.x)
        uv -= Jitter / Grid.z;
#endif
    const int2 base = int2(floor(uv + .5));
    const float2 f = uv - base;
    float4 sum = 0;
    float weight = 0;
#ifndef VOLUME
    float shadowWeight = 0;
#endif
    [unroll]
    for (int i = 0; i < 9; ++i)
    {
        const int2 offset = int2(i % 3, i / 3) - 1;
        const int2 cell = clamp(base + offset, 0, int2(Grid.xy) - 1);
        const float4 guide = Guide.Load(int3(cell, 0));
        const float depth = guide.w;
        // A quadratic footprint keeps neighbouring cells in play even at a grid centre.
        const float2 outer = .5 + f * offset;
        const float2 kernel = select(offset == 0, .75 - f * f, .5 * outer * outer);
        const float4 sample = Light.Load(int3(cell, 0));
#ifdef VOLUME
        // A shorter ray still shares part of the integral. Prefer matching endpoints,
        // but never punch a hole through the fog at a thin foreground edge.
        const float error = (depth - z) / (.05 + .08 * z);
        const float w = kernel.x * kernel.y / (1 + error * error);
        sum.rgb += w * sample.rgb * saturate(z / max(depth, .001));
#else
        // Compare the receiver to the guide plane. Depth alone rejects samples
        // on a continuous slope, even when both points lie on the same face.
        const float3 delta = worldDirection(viewRay(samplePixel(cell)) * depth - receiver);
        const float plane = dot(unpackNormal(guide.xy), delta) / (.005 + .002 * z);
        const float range = max(0, abs(depth - z) / (.02 + .05 * z) - 1);
        const float support = rcp(1 + plane * plane + range * range);
        const float w = depth > 0 ? kernel.x * kernel.y * support * support : 0;
        sum.rgb += w * sample.rgb;
        // Occlusion of the sun is independent of the receiver's orientation.
        // A narrow rail can have just one match on the lighting lattice.
        const float d = (depth - z) / (.01 + .007 * z);
        const float shadow = depth > 0 ? max(w, kernel.x * kernel.y / (1 + d * d)) : 0;
        sum.w += shadow * (Trace.y ? sample.w : guide.z);
        shadowWeight += shadow;
#endif
        weight += w;
    }
#ifdef VOLUME
    return float4(sum.rgb / max(weight, 1e-12), 1);
#else
    // A surface on one side of a silhouette may have just half the
    // reconstruction footprint. Keep its radiance until support runs out.
    const float3 lighting = sum.rgb / max(weight, .375);
    const float visibility = 1 - (shadowWeight - sum.w) / max(shadowWeight, .015);
    // Add diffuse radiance independently of the already shaded colour in the UNORM target.
    return float4(.21 * lighting / (1 + .65 * lighting), visibility);
#endif
}

#ifdef MULTISAMPLED
float4 pixel(float4 position : SV_Position, uint index : SV_SampleIndex) : SV_Target
{
#else
float4 pixel(float4 position : SV_Position) : SV_Target
{
    const uint index = 0;
#endif
#ifdef WORLD_MASK
#ifdef VOLUME
    // A translucent draw does not remove the air between the camera and the depth buffer.
    const uint exclude = 0x20u;
#else
    const uint exclude = 0xa0u;
#endif
    if (Stencil.Load(int3(position.xy, 0)) & exclude)
        discard;
#endif
    float stored = storedDepth(int2(position.xy), index);
#ifdef VOLUME
    return resolveLight(position.xy, min(100, isSky(stored) ? 100 : viewDepth(stored)));
#else
    if (isSky(stored))
        discard;
    const float z = viewDepth(stored);
    const float4 light = resolveLight(position.xy, z);
#ifndef MULTISAMPLED
    int2 neighbour;
    float other;
    const float weight = silhouette(position.xy, z, neighbour, other);
    [branch]
    if (weight > 0)
        return lerp(light, resolveLight(neighbour + .5, other), weight);
#endif
    return light;
#endif
}
