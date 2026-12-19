// Variance-guided à-trous reconstruction of the diffuse bounce.
#include "Lighting.hlsli"
#include "Edge.hlsli"

Texture2D<float4> Guides : register(t3);
Texture2D<float4> Signal : register(t5);
#ifdef WIDE
Texture2D<float4> Direct : register(t6);
#include "Penumbra.hlsli"
#endif

[[vk::image_format("rgba16f")]] RWTexture2D<float4> Result : register(u0);

static const uint s_FreshTaps = 16;    // extra taps of a receiver with little history
static const float s_FreshRadius = 12; // how far they reach, in cells

float4 readSignal(int2 cell)
{
    float4 value = Signal.Load(int3(cell, 0));
#ifndef WIDE
    value = diffuseHistory(value);
#endif
    return value;
}

float noise(float4 guide, float4 sample)
{
#ifdef WIDE
    return sample.w;
#else
    float mean = brightness(sample.rgb);
    float variance = max(0, guide.z - mean * mean);
    // A single sample has no temporal variance estimate.
    return (variance + .012 * saturate(1 - abs(sample.w) * .25)) / max(1, abs(sample.w) - 1);
#endif
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
#ifdef WIDE
    // A sun traced at every pixel has its own penumbra pass.
    const bool soften = Trace.x && Sun.w > 0 && !Cells.z;
    if (soften)
        loadBlockers(group.xy, lane);
#endif
    if (any(id.xy >= Grid.xy))
        return;
    int2 cell = id.xy;
    float4 guide = Guides.Load(int3(cell, 0));
    if (guide.w <= 0)
    {
        Result[cell] = 0;
        return;
    }
    float4 centre = readSignal(cell);
    float3 normal = unpackNormal(guide.xy);
    float3 position = viewRay(samplePixel(cell)) * guide.w;
    float luminance = brightness(centre.rgb);
    float variance = noise(guide, centre);
    float3 sum = centre.rgb;
    float weight = 1;
    float propagated = variance;
#ifdef WIDE
    const int stepWidth = 2;
#else
    const int stepWidth = 1;
#endif
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
        {
            int2 q = cell + int2(x, y) * stepWidth;
            if ((!x && !y) || any(q < 0) || any(q >= int2(Grid.xy)))
                continue;
            float4 other = Guides.Load(int3(q, 0));
            if (other.w <= 0)
                continue;
            float3 offset = worldDirection(viewRay(samplePixel(q)) * other.w - position);
            float4 signal = readSignal(q);
            float otherVariance = noise(other, signal);
            float tolerance = .012 + 3 * sqrt(variance + otherVariance);
            float kernel = x && y ? .49 : .7;
            float w = kernel * edgeWeight(normal, unpackNormal(other.xy), offset, guide.w);
            // With too little history, a bright first hit can reject every
            // dark neighbour and survive both passes as an isolated spark.
            float agreement = exp(-abs(brightness(signal.rgb) - luminance) / tolerance);
#ifndef WIDE
            agreement = lerp(1, agreement, smoothstep(1, 8, min(abs(centre.w), abs(signal.w))));
#endif
            w *= agreement;
            sum += w * signal.rgb;
            propagated += w * w * otherVariance;
            weight += w;
        }
#ifndef WIDE
    // A receiver seen for a few frames holds a few bounce paths. Average it over
    // a wider part of its surface, where longer histories count for more, until
    // it reaches the history that receivers keep in motion.
    const float fresh = saturate((Filter.y - abs(centre.w)) / max(1, Filter.y - 1));
    if (fresh > 0)
    {
        const float turn = 6.2831853 * frac(52.9829189 * frac(dot(float2(id.xy) + 5.588238 * float(Trace.w & 63u), float2(.06711056, .00583715))));
        for (uint i = 0; i < s_FreshTaps; ++i)
        {
            float2 direction;
            sincos(turn + i * 2.3999632, direction.y, direction.x);
            const int2 q = cell + int2(round(direction * (2 + s_FreshRadius * (i + .5) / s_FreshTaps)));
            if (any(q < 0) || any(q >= int2(Grid.xy)))
                continue;
            const float4 other = Guides.Load(int3(q, 0));
            if (other.w <= 0)
                continue;
            const float3 offset = worldDirection(viewRay(samplePixel(q)) * other.w - position);
            const float4 signal = readSignal(q);
            const float w = fresh * min(abs(signal.w), Filter.y) * .25 * edgeWeight(normal, unpackNormal(other.xy), offset, guide.w);
            sum += w * signal.rgb;
            propagated += w * w * noise(other, signal);
            weight += w;
        }
    }
#endif
#ifdef WIDE
    float4 light = Trace.x ? Direct.Load(int3(cell, 0)) : float4(0, 0, 0, 1);
    if (soften)
        light.w = penumbra(cell, guide);
    Result[cell] = float4(min(sum / weight + light.rgb, 4), light.w);
#else
    Result[cell] = float4(sum / weight, propagated / (weight * weight));
#endif
}
