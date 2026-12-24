// Occlusion and the sun's visibility filtered as one signal, up to the first wavelet step. Both are
// traced at every pixel from the same receivers, so one guide, reprojection and kernel weight serves
// the two. Each keeps the history length, blend and edge stop it has in a filter of its own (Temporal,
// Variance and Wavelet), and takes its wider steps alone: there a settled texel is skipped.
#define JOINT
#include "SVGF.hlsli"

// The variance of a receiver the sun's signal leaves out, the first-person model. Occlusion marks the
// ones it leaves out by their frames alone: its composite ignores them.
static const float s_Absent = -1;

#if defined(TEMPORAL)
Texture2D<float4> PreviousGuides : register(t4);
Texture2D<float2> Samples : register(t5); // occlusion and sun as Occlusion.hlsl packs them
Texture2D<float4> History : register(t6); // occlusion, sun and their ages. A negative sun age carries the remaining motion response.
Texture2D<float4> Moments : register(t7); // first and second moment of occlusion, then of the sun
Texture2D<uint> Stencil : register(t19);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Integrated : register(u0);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Accumulated : register(u1);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Ages : register(u5);

static const float2 s_HistoryLimit = float2(float(Sequence.w), 32); // frames of occlusion and of the sun

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (!inside(id.xy))
        return;
    const float4 guide = Guides.Load(int3(id.xy, 0));
    float2 value = Samples.Load(int3(id.xy, 0));
    const bool2 present = and(value >= 0, guide.w > 0);
    if (!any(present))
    {
        Integrated[id.xy] = float4(1, 0, 1, s_Absent);
        Accumulated[id.xy] = 1;
        Ages[id.xy] = float4(0, 1, 0, 0);
        return;
    }
    s_Held = (Stencil.Load(int3(texelPixel(id.xy), 0)) & 0x20u) != 0;
    const bool wind = value.y >= s_WindSample;
    const bool moved = !wind && value.y >= s_MovedSample;
    value.y -= wind ? s_WindSample : moved ? s_MovedSample : 0;
    const bool rested = value.x >= s_RestedSample;
    value = select(and(present, bool2(!rested, true)), value, 1);

    float2 history = 0, frames = 0, found = 0;
    float motion = 0;
    float4 moments = 0;
    int2 corner = 0;
    float2 part = 0;
    float lowest = 1e4, highest = -1e4;
    const bool2 wanted = and(present, float2(Settings.x, Settings.w) > 0);
    const float2 pixel = texelPixel(id.xy);
    const float3 position = worldPosition(pixel, viewDepth(storedDepth(int2(pixel), 0)));
    const float3 before = mul(float4(pastPoint(position), 1), PreviousWorldToView).xyz;
    if (any(wanted) && before.z > 0)
    {
        const float3 facing = normalize(pastDirection(guide.xyz));
        const float2 texel = previousTexel(before);
        corner = int2(floor(texel));
        part = texel - corner;
        for (int i = 0; i < 4; ++i)
        {
            const int2 q = corner + int2(i & 1, i >> 1);
            if (!inside(q))
                continue;
            // the same surface: about the expected depth and facing the same way
            const float4 other = PreviousGuides.Load(int3(q, 0));
            if (other.w <= 0 || abs(other.w - before.z) > 0.02 + before.z * 0.02 || dot(normalize(other.xyz), facing) < 0.85)
                continue;
            float4 prior = History.Load(int3(q, 0));
            const float weight = ((i & 1) ? part.x : 1 - part.x) * ((i & 2) ? part.y : 1 - part.y);
            // Four frames suffice for the temporal variance while the
            // signal is changing. Keep the countdown in the same half.
            if (prior.w < 0)
            {
                motion -= weight * prior.w;
                prior.w = 4;
            }
            const float2 share = select(and(wanted, prior.zw > 0), weight, 0);
            if (share.y > 0)
            {
                lowest = min(lowest, prior.y);
                highest = max(highest, prior.y);
            }
            history += share * prior.xy;
            moments += share.xxyy * Moments.Load(int3(q, 0));
            frames += share * prior.zw;
            found += share;
        }
    }
    const bool2 kept = found > 0.01;
    const float2 scale = 1 / max(found, 0.01);
    history *= scale;
    moments *= scale.xxyy;
    // Occlusion that was not traced keeps its history as it is.
    const float2 traced = float2(rested && kept.x ? 0 : 1, 1);
    frames = select(kept, min(frames * scale + traced, s_HistoryLimit), 1);
    // The sun's edges are sharp and take the sharp kernel.
    if (found.y > .999 && highest > lowest)
    {
        const float4 across = catmullRom(part.x), down = catmullRom(part.y);
        float sharp = 0;
        for (int j = 0; j < 4; ++j)
            for (int i = 0; i < 4; ++i)
                sharp += across[i] * down[j] * History.Load(int3(clamp(corner + int2(i, j) - 1, 0, int2(Size.xy) - 1), 0)).y;
        history.y = clamp(sharp, lowest, highest);
    }
    float recent;
    const float disk = diskShare(moved, wind, kept.y ? motion * scale.y : 0, recent);
    const float2 least = max(float2(s_SignalBlend, disk), 1 / frames);
    const float2 signalShare = select(kept, least, 1);
    const float2 momentShare = select(kept, max(s_MomentBlend, least), 1);
    moments = lerp(moments, float4(value.x, value.x * value.x, value.y, value.y * value.y), (momentShare * traced).xxyy);
    const float2 remaining = signalShare / (2 - signalShare);
    const float2 mean = select(present, lerp(history, value, signalShare * traced), 1);
    const float2 variance = select(present, max(0, moments.yw - moments.xz * moments.xz) * remaining, float2(0, s_Absent));
    frames = select(present, frames, 0);
    Integrated[id.xy] = float4(mean.x, variance.x, mean.y, variance.y);
    Accumulated[id.xy] = select(present.xxyy, moments, 1);
    Ages[id.xy] = float4(frames.y, mean.y, frames.x, present.y ? -recent : 0);
}

#elif defined(VARIANCE)
Texture2D<float4> Signal : register(t5); // each value and its variance, occlusion first
Texture2D<float4> Ages : register(t6);   // frames of the sun, its accumulated value, frames of occlusion
Texture2D<float4> Moments : register(t7);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Output : register(u0);

static const float s_EnoughFrames = 4;

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (!inside(id.xy))
        return;
    const float4 centre = Signal.Load(int3(id.xy, 0));
    const float2 frames = Ages.Load(int3(id.xy, 0)).zx;
    const bool2 young = and(frames > 0, frames < s_EnoughFrames);
    if (!any(young))
    {
        Output[id.xy] = centre;
        return;
    }
    const Plane plane = planeAt(Guides.Load(int3(id.xy, 0)), id.xy);
    float2 value = 0, total = 0;
    float4 moments = 0;
    for (int y = -3; y <= 3; ++y)
        for (int x = -3; x <= 3; ++x)
        {
            const int2 q = int2(id.xy) + int2(x, y);
            if (!inside(q))
                continue;
            const float weight = surfaceWeight(plane, q - int2(id.xy), Guides.Load(int3(q, 0)));
            const float4 other = Signal.Load(int3(q, 0));
            const float2 share = float2(weight, other.w < 0 ? 0 : weight);
            value += share * other.xz;
            moments += share.xxyy * Moments.Load(int3(q, 0));
            total += share;
        }
    const bool2 supported = and(young, total > 0);
    const float2 scale = 1 / max(total, 1e-6);
    value *= scale;
    moments *= scale.xxyy;
    // Without support occlusion assumes the open value and the sun keeps its own, as in Variance.hlsl.
    const float2 confidence = saturate((total * frames - 1) / (s_EnoughFrames - 1));
    const float2 mean = lerp(float2(1, value.y), value, confidence);
    const float2 variance = max(0, moments.yw - moments.xz * moments.xz) * s_EnoughFrames / max(frames, 1);
    Output[id.xy] = float4(supported.x ? float2(mean.x, variance.x) : centre.xy, supported.y ? float2(mean.y, variance.y) : centre.zw);
}

#else
// The first wavelet step of both, over the 3x3 texels Wavelet.hlsl's takes.
Texture2D<float4> Signal : register(t5);
Texture2D<float4> Ages : register(t7);
[[vk::image_format("rg16f")]] RWTexture2D<float2> Occlusion : register(u0);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Kept : register(u1); // the history the next frame's temporal pass reads
[[vk::image_format("rg16f")]] RWTexture2D<float2> Sunlight : register(u5);

static const int s_Row = 10; // texels in a row of the tile: 8 receivers and a neighbour on either side
static const int s_Tile = s_Row * s_Row;

groupshared uint Active;
groupshared float4 TileSignal[s_Tile];
groupshared float4 TileGuides[s_Tile];

void store(uint2 texel, float4 value, float4 ages)
{
    Occlusion[texel] = value.xy;
    Sunlight[texel] = float2(value.z, max(0, value.w));
    // The sun keeps what it accumulated: fed back, the step would lighten
    // thin shadows more every frame.
    Kept[texel] = float4(value.x, ages.yz, ages.w < 0 ? ages.w : ages.x);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 lane : SV_GroupThreadID)
{
    const int cell = (lane.y + 1) * s_Row + lane.x + 1;
    const bool present = inside(id.xy);
    const float4 ages = Ages.Load(int3(min(id.xy, Size.xy - 1), 0));
    const float2 frames = ages.zx;
    // Even lanes outside a partial tile vote before any lane returns.
    if (all(lane.xy == 0))
        Active = 0;
    GroupMemoryBarrierWithGroupSync();
    if (present && any(frames > 0))
        InterlockedOr(Active, 1);
    GroupMemoryBarrierWithGroupSync();
    if (!Active)
    {
        if (present)
            store(id.xy, Signal.Load(int3(id.xy, 0)), ages);
        return;
    }
    const int2 base = int2(id.xy - lane.xy) - 1;
    const int2 last = int2(Size.xy) - 1;
    for (uint i = lane.y * 8 + lane.x; i < s_Tile; i += 64)
    {
        const int3 q = int3(clamp(base + int2(i % s_Row, i / s_Row), 0, last), 0);
        TileSignal[i] = Signal.Load(q);
        TileGuides[i] = Guides.Load(q);
    }
    GroupMemoryBarrierWithGroupSync();
    if (!present)
        return;
    const float4 centre = TileSignal[cell];
    if (all(frames == 0))
    {
        store(id.xy, centre, ages);
        return;
    }
    float2 smoothed = 4 * max(0, centre.yw);
    float corners = 4;
    int x, y;
    for (y = -1; y <= 1; ++y)
        for (x = -1; x <= 1; ++x)
        {
            if ((x == 0 && y == 0) || !inside(int2(id.xy) + int2(x, y)))
                continue;
            const float weight = (2 - abs(x)) * (2 - abs(y));
            smoothed += weight * max(0, TileSignal[cell + s_Row * y + x].yw);
            corners += weight;
        }
    const Plane plane = planeAt(TileGuides[cell], id.xy);
    const float2 sharpness = rcp(s_Sharpness * sqrt(smoothed / corners) + 0.01);
    float2 value = centre.xz, variance = centre.yw, total = 1;
    for (y = -1; y <= 1; ++y)
        for (x = -1; x <= 1; ++x)
        {
            if ((x == 0 && y == 0) || !inside(int2(id.xy) + int2(x, y)))
                continue;
            const float4 other = TileSignal[cell + s_Row * y + x];
            float2 weight = s_Kernel[abs(x)] * s_Kernel[abs(y)] / (s_Kernel[0] * s_Kernel[0]) *
                            surfaceWeights(plane, int2(x, y), TileGuides[cell + s_Row * y + x], abs(other.xz - centre.xz) * sharpness);
            weight.y = other.w < 0 ? 0 : weight.y;
            value += weight * other.xz;
            variance += weight * weight * other.yw;
            total += weight;
        }
    value /= total;
    variance /= total * total;
    store(id.xy, float4(frames.x > 0 ? float2(value.x, variance.x) : centre.xy, frames.y > 0 ? float2(value.y, variance.y) : centre.zw), ages);
}
#endif
