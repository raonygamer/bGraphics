// Blends each new estimate into the history found where its surface point was last frame.
#include "SVGF.hlsli"

Texture2D<float4> PreviousGuides : register(t4);
Texture2D<float2> History : register(t6);
#ifdef WORLD_MASK
// The previous guides take the mask's usual binding.
Texture2D<uint> Stencil : register(t19);
#endif
[[vk::image_format("rg16f")]] RWTexture2D<float2> Integrated : register(u0);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Accumulated : register(u1);

#ifdef METRICS
[[vk::image_format("rg16f")]] RWTexture2D<float2> Metrics : register(u5);
#endif

static const float s_SignalBlend = 0.08;  // the newest frame's least share of the signal
static const float s_MomentBlend = 0.2;

// Catmull-Rom weights of the four taps around a fraction, from the one before.
float4 catmullRom(float f)
{
    return float4(f * (-.5 + f * (1 - .5 * f)), 1 + f * f * (-2.5 + 1.5 * f), f * (.5 + f * (2 - 1.5 * f)), f * f * (-.5 + .5 * f));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (!inside(id.xy))
        return;
#ifdef WORLD_MASK
    s_Held = (Stencil.Load(int3(texelPixel(id.xy), 0)) & 0x20u) != 0;
#endif
    const float4 guide = Guides.Load(int3(id.xy, 0));
    const float2 estimate = Signal.Load(int3(id.xy, 0));
    const float value = estimate.x;
    if (estimate.y == -2)
    {
#ifdef METRICS
        Metrics[id.xy] = -1;
#endif
        Integrated[id.xy] = float2(1, 0);
        Accumulated[id.xy] = float4(1, 1, 0, -2);
        return;
    }
    if (estimate.y >= 1)
    {
#ifdef METRICS
        Metrics[id.xy] = 0;
#endif
        Integrated[id.xy] = float2(value, 0);
        int2 source = id.xy;
        const bool shifted = estimate.y >= 2;
        if (shifted)
        {
            const float2 pixel = texelPixel(id.xy);
            const float3 position = worldPosition(pixel, viewDepth(storedDepth(int2(pixel), 0)));
            source = int2(round(previousTexel(mul(float4(pastPoint(position), 1), PreviousWorldToView).xyz)));
        }
        Accumulated[id.xy] = float4(Moments.Load(int3(source, 0)).xyz, estimate.y - float(shifted));
        return;
    }
    // Report the last gate reached by any contributing tap.
    uint gate = Settings.w > 0 ? 2 : 1;
    float2 history = 0;
    float2 moments = 0;
    float frames = 0, found = 0;
    int2 corner = 0;
    float2 part = 0;
    float lowest = 1e4, highest = -1e4;
    if (guide.w > 0 && Settings.w > 0)
    {
        const float2 pixel = texelPixel(id.xy);
        const float depth = viewDepth(storedDepth(int2(pixel), 0));
        const float3 before = mul(float4(pastPoint(worldPosition(pixel, depth)), 1), PreviousWorldToView).xyz;
        if (before.z > 0)
        {
            const float2 texel = previousTexel(before);
            corner = int2(floor(texel));
            part = texel - corner;
            for (int i = 0; i < 4; ++i)
            {
                const int2 q = corner + int2(i & 1, i >> 1);
                if (!inside(q))
                    continue;
                const float weight = ((i & 1) ? part.x : 1 - part.x) * ((i & 2) ? part.y : 1 - part.y);
#ifdef METRICS
                if (weight == 0)
                    continue;
#endif
                const float4 other = PreviousGuides.Load(int3(q, 0));
                // the same surface: about the expected depth and facing the same way
                if (other.w <= 0 || abs(other.w - before.z) > 0.02 + before.z * 0.02)
                {
                    gate = max(gate, 3u);
                    continue;
                }
                gate = max(gate, 4u);
                if (dot(normalize(other.xyz), normalize(pastDirection(guide.xyz))) < 0.85)
                    continue;
                gate = 5;
                const float4 stored = Moments.Load(int3(q, 0));
                if (stored.z == 0 || (stored.w < 0) != (estimate.y < 0))
                    continue;
                const float2 prior = History.Load(int3(q, 0));
                lowest = min(lowest, prior.x);
                highest = max(highest, prior.x);
                history += weight * prior;
                moments += weight * stored.xy;
                frames += weight * stored.z;
                found += weight;
            }
        }
    }
    if (found > 0.01)
    {
        history /= found;
        moments /= found;
        frames = min(frames / found + 1, float(Sequence.w));
    }
    else
        frames = 1;
    const bool kept = found > 0.01;
    // The upscaler moves each sample within its pixel, so the history is
    // resampled every frame, which compounds into a blur. A signal with
    // sharp edges takes a Catmull-Rom kernel over the surrounding texels
    // when all four nearest belong to this surface, kept within their range.
    // Equal neighbours leave it none to add.
    if ((Sequence.y & 0x200u) && found > .999 && highest > lowest)
    {
        const float4 across = catmullRom(part.x), down = catmullRom(part.y);
        float sharp = 0;
        for (int j = 0; j < 4; ++j)
            for (int i = 0; i < 4; ++i)
                sharp += across[i] * down[j] * History.Load(int3(clamp(corner + int2(i, j) - 1, 0, int2(Size.xy) - 1), 0)).x;
        history.x = clamp(sharp, lowest, highest);
    }
#ifdef METRICS
    Metrics[id.xy] = float2(kept ? 6 : gate, found);
#endif
    // A code between 0 and 1 raises both shares to it, for a receiver whose
    // casters moved since the history was gathered.
    const float least = max(0, estimate.y);
    const float signalShare = kept ? max(max(s_SignalBlend, least), 1 / frames) : 1;
    const float momentShare = kept ? max(max(s_MomentBlend, least), 1 / frames) : 1;
    moments = lerp(moments, float2(value, value * value), momentShare);
    // the blend over time varies less than one estimate: by this much for an exponential average
    const float remaining = signalShare / (2 - signalShare);
    Integrated[id.xy] = float2(lerp(history.x, value, signalShare), max(0, moments.y - moments.x * moments.x) * remaining);
    Accumulated[id.xy] = float4(moments, frames, estimate.y);
}
