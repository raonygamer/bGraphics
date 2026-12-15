// Read the actual signal lattice. Interpolation would invent work at edges.
#include "Effect.hlsli"
Texture2D<float2> Metrics : register(t5);

float3 diagnostic(float2 data)
{
    if (data.x < 0)
        return 0;
    if (Options.x == 7)
        return lerp(float3(.95, .06, .02), float3(.02, .95, .4), saturate(data.y));
    if (Options.x == 8)
    {
        switch (uint(data.x))
        {
        case 0: return float3(.03, .35, .85); // settled
        case 1: return .45; // history reset
        case 2: return float3(.8, .1, .9); // off screen
        case 3: return float3(1, .05, .02); // depth
        case 4: return float3(1, .65, .05); // normal
        case 5: return float3(.1, .9, 1); // motion or empty history
        default: return float3(.02, .9, .22) * (.35 + .65 * saturate(data.y));
        }
    }
    // Traversal work counts starts and resumptions. Hardware-internal BVH
    // node visits are invisible to an inline query.
    float level = data.x / 4;
    if (Options.x == 5)
        level = log2(1 + data.x + data.y) / 4;
    if (Options.x == 6)
        level = log2(1 + data.y) / 4;
    return saturate(1.5 - abs(4 * saturate(level) - float3(3, 2, 1))) * (level > 0 ? 1 : 0);
}

float4 pixel(float4 position : SV_Position) : SV_Target
{
    const uint2 texel = uint2(position.xy - Viewport.xy) / Size.z;
    return float4(diagnostic(Metrics.Load(int3(texel, 0))), 1);
}
