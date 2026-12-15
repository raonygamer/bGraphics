#include "Lighting.hlsli"

Texture2D<float4> Guide : register(t3);
Texture2D<float4> Light : register(t5);
#ifdef WORLD_MASK
Texture2D<uint> Stencil : register(t4);
#endif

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
    const float z = min(100, isSky(stored) ? 100 : viewDepth(stored));
#else
    if (isSky(stored))
        discard;
    const float z = viewDepth(stored);
#endif
    const float2 uv = (position.xy - float(Grid.z / 2) - .5) / Grid.z;
    const int2 base = int2(floor(uv + .5));
    const float2 f = uv - base;
    float4 sum = 0;
    float weight = 0;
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
        const float error = (depth - z) / (.012 + .014 * z);
        const float support = rcp(1 + error * error);
        const float w = depth > 0 ? kernel.x * kernel.y * support * support : 0;
        sum += w * float4(sample.rgb, Trace.y ? sample.w : guide.z);
#endif
        weight += w;
    }
#ifdef VOLUME
    return float4(sum.rgb / max(weight, 1e-12), 1);
#else
    // Unsupported surfaces tend continuously to zero added light and full visibility.
    const float4 lighting = lerp(float4(0, 0, 0, 1), sum / max(weight, 1e-8), smoothstep(0, .45, weight));
    // Add diffuse radiance independently of the already shaded colour in the UNORM target.
    return float4(.21 * lighting.rgb / (1 + .65 * lighting.rgb), lighting.a);
#endif
}
