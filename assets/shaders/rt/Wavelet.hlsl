// One edge avoiding à-trous wavelet step. Differences the variance explains as noise are smoothed away.
#include "SVGF.hlsli"

[[vk::image_format("rg16f")]] RWTexture2D<float2> Output : register(u0);

static const float s_Sharpness = 2; // standard deviations of difference a step still averages

float smoothedVariance(int2 texel, float centre)
{
    float variance = 4 * centre, total = 4;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
        {
            const int2 q = texel + int2(x, y);
            if ((!x && !y) || !inside(q))
                continue;
            const float weight = (2 - abs(x)) * (2 - abs(y));
            variance += weight * Signal.Load(int3(q, 0)).y;
            total += weight;
        }
    return variance / total;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (!inside(id.xy))
        return;
    const float2 centre = Signal.Load(int3(id.xy, 0));
    const float4 guide = Guides.Load(int3(id.xy, 0));
    const float4 statistics = Moments.Load(int3(id.xy, 0));
    // Wider kernels cannot resolve noise below half an 8-bit output step.
    if (statistics.z == 0 || statistics.w >= 1 ||
        (StepWidth > 1 && Sequence.z && statistics.z >= 4 && centre.y < 0.25 / (255 * 255)))
    {
        Output[id.xy] = centre;
        return;
    }
    static const float s_Kernel[3] = { 3.0 / 8, 1.0 / 4, 1.0 / 16 };
    const Plane plane = planeAt(guide, id.xy);
    const float tolerance = s_Sharpness * sqrt(smoothedVariance(id.xy, centre.y)) + 0.01;
    const int reach = int(Sequence.y);
    float value = centre.x, variance = centre.y, total = 1;
    for (int y = -reach; y <= reach; ++y)
        for (int x = -reach; x <= reach; ++x)
        {
            const int2 q = int2(id.xy) + int2(x, y) * int(StepWidth);
            if ((x == 0 && y == 0) || !inside(q))
                continue;
            const float2 other = Signal.Load(int3(q, 0));
            const float weight = s_Kernel[abs(x)] * s_Kernel[abs(y)] / (s_Kernel[0] * s_Kernel[0]) *
                                 surfaceWeight(plane, q - int2(id.xy), Guides.Load(int3(q, 0))) * exp(-abs(other.x - centre.x) / tolerance);
            value += weight * other.x;
            variance += weight * weight * other.y;
            total += weight;
        }
    Output[id.xy] = float2(value / total, variance / (total * total));
}
