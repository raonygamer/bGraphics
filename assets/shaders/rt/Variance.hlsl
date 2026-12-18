// A texel with little history has no useful variance over time yet: its neighbourhood stands in.
#include "SVGF.hlsli"

[[vk::image_format("rg16f")]] RWTexture2D<float2> Output : register(u0);

static const float s_EnoughFrames = 4;

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (!inside(id.xy))
        return;
    const float2 centre = Signal.Load(int3(id.xy, 0));
    const float4 guide = Guides.Load(int3(id.xy, 0));
    const float frames = Moments.Load(int3(id.xy, 0)).z;
    if (frames == 0 || frames >= s_EnoughFrames)
    {
        Output[id.xy] = centre;
        return;
    }
    const Plane plane = planeAt(guide, id.xy);
    float value = 0, total = 0;
    float2 moments = 0;
    for (int y = -3; y <= 3; ++y)
        for (int x = -3; x <= 3; ++x)
        {
            const int2 q = int2(id.xy) + int2(x, y);
            if (!inside(q))
                continue;
            const float weight = surfaceWeight(plane, q - int2(id.xy), Guides.Load(int3(q, 0)));
            value += weight * Signal.Load(int3(q, 0)).x;
            moments += weight * Moments.Load(int3(q, 0)).xy;
            total += weight;
        }
    if (total <= 0)
    {
        Output[id.xy] = centre;
        return;
    }
    moments /= total;
    // At a disocclusion an isolated hit has neither neighbouring receivers nor
    // temporal evidence. An all-blocked first sample has zero measured variance,
    // so occlusion assumes the open value. A hard-edged signal keeps its own
    // estimate: an isolated texel inside a shadow is still in it.
    const float confidence = saturate((total * frames - 1) / (s_EnoughFrames - 1));
    const float fallback = (Sequence.y & 0x200u) ? value / total : 1;
    Output[id.xy] = float2(lerp(fallback, value / total, confidence), max(0, moments.y - moments.x * moments.x) * s_EnoughFrames / frames);
}
