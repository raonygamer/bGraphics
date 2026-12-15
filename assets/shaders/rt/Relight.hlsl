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
    if (Stencil.Load(int3(position.xy, 0)) & 0xa0u)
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
    const int2 base = int2(floor(uv));
    const float2 f = frac(uv);
    float4 sum = 0;
    float weight = 0;
    [unroll]
    for (uint i = 0; i < 4; ++i)
    {
        const int2 offset = int2(i & 1, i >> 1);
        const int2 cell = clamp(base + offset, 0, int2(Grid.xy) - 1);
        const float4 guide = Guide.Load(int3(cell, 0));
        const float depth = guide.w;
        const float2 tent = lerp(1 - f, f, offset);
        const float error = (depth - z) / (.012 + .014 * z);
        const float w = depth > 0 ? tent.x * tent.y / (1 + error * error) : 0;
        const float4 sample = Light.Load(int3(cell, 0));
        sum += w * float4(sample.rgb, Trace.y ? sample.w : guide.z);
        weight += w;
    }
    if (weight < .001)
        discard;
#ifdef VOLUME
    return float4(sum.rgb / weight, 1);
#else
    const float4 lighting = sum / weight;
    // Add diffuse radiance independently of the already shaded colour in the UNORM target.
    return float4(.21 * lighting.rgb / (1 + .65 * lighting.rgb), lighting.a);
#endif
}
