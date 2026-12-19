// One edge avoiding à-trous wavelet step. Differences the variance explains as noise are smoothed away.
#include "SVGF.hlsli"

[[vk::image_format("rg16f")]] RWTexture2D<float2> Output : register(u0);

static const float s_Sharpness = 2; // standard deviations of difference a step still averages

#ifdef LOCAL_FILTER
// A first-step 5x5 kernel covers a 12x12 footprint for 64 receivers.
// Keep the same tap order as the wider sparse passes.
groupshared uint Active;
groupshared float2 TileSignal[144];
groupshared float4 TileGuides[144];

float2 tap(int2 q, int cell)
{
    return TileSignal[cell];
}

float4 surface(int2 q, int cell)
{
    return TileGuides[cell];
}
#else
float2 tap(int2 q, int cell) { return Signal.Load(int3(q, 0)); }
float4 surface(int2 q, int cell) { return Guides.Load(int3(q, 0)); }
#endif

float smoothedVariance(int2 texel, int cell, float centre)
{
    float variance = 4 * centre, total = 4;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
        {
            const int2 q = texel + int2(x, y);
            if ((!x && !y) || !inside(q))
                continue;
            const float weight = (2 - abs(x)) * (2 - abs(y));
            variance += weight * tap(q, cell + 12 * y + x).y;
            total += weight;
        }
    return variance / total;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 lane : SV_GroupThreadID)
{
    const int cell = (lane.y + 2) * 12 + lane.x + 2;
    const bool present = inside(id.xy);
    const float4 statistics = Moments.Load(int3(min(id.xy, Size.xy - 1), 0));
#ifdef LOCAL_FILTER
    {
        // Even lanes outside a partial tile vote before any lane returns.
        if (all(lane.xy == 0))
            Active = 0;
        GroupMemoryBarrierWithGroupSync();
        if (present && statistics.z != 0 && statistics.w < 1)
            InterlockedOr(Active, 1);
        GroupMemoryBarrierWithGroupSync();
        if (!Active)
        {
            if (present)
                Output[id.xy] = Signal.Load(int3(id.xy, 0));
            return;
        }
        const int2 base = int2(id.xy - lane.xy) - 2;
        const int2 last = int2(Size.xy) - 1;
        // Averaging equal values without variance returns them. A tile wholly
        // in the sun or in shadow needs neither its guides nor the kernel.
        const float2 first = Signal.Load(int3(min(base + 2, last), 0));
        bool varied = first.y != 0;
        for (uint i = lane.y * 8 + lane.x; i < 144; i += 64)
        {
            TileSignal[i] = Signal.Load(int3(clamp(base + int2(i % 12, i / 12), 0, last), 0));
            varied = varied || any(TileSignal[i] != first);
        }
        if (varied)
            InterlockedOr(Active, 2);
        GroupMemoryBarrierWithGroupSync();
        if (Active == 1)
        {
            if (present)
                Output[id.xy] = first;
            return;
        }
        for (uint i = lane.y * 8 + lane.x; i < 144; i += 64)
            TileGuides[i] = Guides.Load(int3(clamp(base + int2(i % 12, i / 12), 0, last), 0));
        GroupMemoryBarrierWithGroupSync();
    }
#endif
    if (!present)
        return;
    const float2 centre = tap(id.xy, cell);
    const float4 guide = surface(id.xy, cell);
    // Wider kernels cannot resolve noise below half an 8-bit output step.
    if (statistics.z == 0 || statistics.w >= 1 ||
        (StepWidth > 1 && Sequence.z && statistics.z >= 4 && centre.y < 0.25 / (255 * 255)))
    {
        Output[id.xy] = centre;
        return;
    }
    static const float s_Kernel[3] = { 3.0 / 8, 1.0 / 4, 1.0 / 16 };
    const Plane plane = planeAt(guide, id.xy);
    const float sharpness = rcp(s_Sharpness * sqrt(smoothedVariance(id.xy, cell, centre.y)) + 0.01);
    const int reach = int(Sequence.y & 0xffu);
    // A sparse wide pass keeps the taps whose offsets sum to one parity, even at
    // widths 2 and 8 and odd at 4 and 16, at twice their weight. Successive
    // passes cover the other half, so the footprint stays that of the full kernel.
    const bool sparse = (Sequence.y & 0x100u) != 0 && StepWidth > 1;
    const int parity = (firstbitlow(StepWidth) & 1u) ? 0 : 1;
    const float scale = sparse ? 2 : 1;
    float value = centre.x, variance = centre.y, total = 1;
    for (int y = -reach; y <= reach; ++y)
        for (int x = sparse ? -reach + ((parity + reach - y) & 1) : -reach; x <= reach; x += sparse ? 2 : 1)
        {
            const int2 q = int2(id.xy) + int2(x, y) * int(StepWidth);
            if ((x == 0 && y == 0) || !inside(q))
                continue;
            const int slot = cell + 12 * y + x;
            const float2 other = tap(q, slot);
            const float weight = scale * s_Kernel[abs(x)] * s_Kernel[abs(y)] / (s_Kernel[0] * s_Kernel[0]) *
                                 surfaceWeight(plane, q - int2(id.xy), surface(q, slot), abs(other.x - centre.x) * sharpness);
            value += weight * other.x;
            variance += weight * weight * other.y;
            total += weight;
        }
    Output[id.xy] = float2(value / total, variance / (total * total));
}
