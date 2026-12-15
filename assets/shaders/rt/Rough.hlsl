#include "Lighting.hlsli"

Texture2D<uint> Signal : register(t6);

float3 colour(uint data)
{
    return float3(data & 127u, (data >> 7) & 127u, (data >> 14) & 127u) / 127.;
}

#ifdef MULTISAMPLED
float4 pixel(float4 position : SV_Position, uint index : SV_SampleIndex) : SV_Target
{
#else
float4 pixel(float4 position : SV_Position) : SV_Target
{
    const uint index = 0;
#endif
    const int2 p = int2(position.xy);
    const int2 plane = int2(0, index * uint(Viewport.w));
    const uint centre = Signal.Load(int3(p + plane, 0));
    const float response = float((centre >> 21) & 127u) / 127.;
    if (!response)
        return 0;
    const float radius = (centre >> 28) * .25;
    float3 sum = colour(centre);
    float total = 1;
    // Keep the centre pixel's material weight. Only reflected radiance
    // spreads, and only among nearby glossy receivers on the same surface.
    [branch]
    if (radius > 1)
    {
        const float z = viewDepth(storedDepth(p, index));
        const float inverse = rcp(radius * radius);
        const int reach = min(3, int(radius));
        for (int y = -reach; y <= reach; ++y)
            for (int x = -reach; x <= reach; ++x)
            {
                const int2 q = p + int2(x, y);
                const float falloff = 1 - (x * x + y * y) * inverse;
                if ((!x && !y) || falloff <= 0 || any(q < 0) || any(q >= int2(Viewport.zw)))
                    continue;
                const uint tap = Signal.Load(int3(q + plane, 0));
                if ((tap & 0x0fe00000u) == 0)
                    continue;
                const float delta = (viewDepth(storedDepth(q, index)) - z) / (.001 + .006 * z);
                const float w = falloff * falloff / (1 + delta * delta);
                sum += colour(tap) * w;
                total += w;
            }
    }
    return float4(sum / total, response);
}
