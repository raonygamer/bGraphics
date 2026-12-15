// Darkens the game's picture by the filtered occlusion, upsampled along the surfaces of each sample.
#include "Upsample.hlsli"
#include "Silhouette.hlsli"

// where texels stand for several pixels: each pixel's openness, view depth, frames traced and 1
Texture2D<float4> Refined : register(t6);

static const float s_FadeStart = 60, s_FadeEnd = 120; // view depths over which the effect leaves the haze alone

float openness(float2 pixel, uint index, float depth)
{
#ifndef MULTISAMPLED
    // A guide or its full-resolution refinement already covers this sample.
    const int3 texel = int3(pixel - Viewport.xy, 0);
    if (Size.z == 1)
        return Signal.Load(texel).x;
    return Refined.Load(texel).x;
#else
    if (Size.z == 1)
    {
        const int3 texel = int3(pixel - Viewport.xy, 0);
        const float z = Guides.Load(texel).w;
        if (z > 0 && abs(z - depth) <= 0.001 * depth)
            return Signal.Load(texel).x;
    }
    else
    {
        // resolved for the pixel's first sample, which most of the others share a surface with
        const float4 resolved = Refined.Load(int3(pixel - Viewport.xy, 0));
        if (resolved.w > 0 && abs(resolved.y - depth) < 0.01 + depth * 0.01)
            return resolved.x;
    }
    Surface surface = surfaceAt(pixel, depth);
    float support;
    return upsampled(surface, pixel, index, support);
#endif
}

float attenuation(float2 pixel, uint index, float depth)
{
    const float strength = Settings.y * (1 - smoothstep(s_FadeStart, s_FadeEnd, depth));
    return strength > 0 ? saturate(1 - (1 - openness(pixel, index, depth)) * strength) : 1;
}

float shade(float2 pixel, uint index)
{
#ifdef WORLD_MASK
    if (Stencil.Load(int3(pixel, 0)) & 0xa0u)
        discard;
#endif
    const float stored = storedDepth(int2(pixel), index);
    if (isSky(stored))
        discard;
    const float depth = viewDepth(stored);
    const float ao = attenuation(pixel, index, depth);
#ifndef MULTISAMPLED
    int2 neighbour;
    float other;
    const float weight = silhouette(pixel, depth, neighbour, other);
    if (weight > 0)
        return lerp(ao, attenuation(neighbour + .5, index, other), weight);
#endif
    return ao;
}

// multiplied into the picture, or shown alone
#ifdef MULTISAMPLED
float4 pixel(float4 position : SV_Position, uint index : SV_SampleIndex) : SV_Target
{
#else
float4 pixel(float4 position : SV_Position) : SV_Target
{
    const uint index = 0;
#endif
    return float4(shade(position.xy, index).xxx, 1);
}
