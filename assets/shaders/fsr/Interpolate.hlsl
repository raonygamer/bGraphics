#include "ffx_frameinterpolation_pass.hlsl"

// Optical flow already builds these 8-bit luminance levels for both endpoints.
Texture2D<uint> PreviousLuma : register(t9);
Texture2D<uint> CurrentLuma : register(t10);

float Change(int2 tile)
{
    const int2 p = clamp(tile, 0, (int2(DisplaySize()) >> 6) - 1);
    return float(CurrentLuma[p]) - float(PreviousLuma[p]);
}

// Interpolate the signed change across 64-pixel tiles. Opposing changes from
// moving edges cancel, whereas a flash lights up a whole neighbourhood.
float FlashWeight(int2 pixel)
{
    const float2 grid = (pixel + 0.5) / 64.0 - 0.5;
    const int2 tile = int2(floor(grid));
    const float2 f = frac(grid);
    const float top = lerp(Change(tile), Change(tile + int2(1, 0)), f.x);
    const float bottom = lerp(Change(tile + int2(0, 1)), Change(tile + 1), f.x);
    return smoothstep(8.0, 28.0, abs(lerp(top, bottom, f.y)));
}

[numthreads(8, 8, 1)]
void main(int2 pixel : SV_DispatchThreadID)
{
    if (any(pixel >= int2(DisplaySize())))
        return;

    // Keep the SDK reset and rectangle rules, with one copy of the
    // interpolation kernel for both ordinary pixels and partial flashes.
    if (FrameIndexSinceLastReset() == 0)
    {
        StoreFrameinterpolationOutput(pixel, float4(LoadCurrentBackbuffer(pixel), 0));
        return;
    }
    const float weight = FlashWeight(pixel);
    if (weight == 0 && !IsInRect(pixel, InterpolationRectBase(), InterpolationRectSize()))
    {
        StoreFrameinterpolationOutput(pixel, float4(LoadCurrentBackbuffer(pixel), 0));
        return;
    }
    float3 colour = 0;
    float holes = 0;
    if (weight < 1)
        computeInterpolatedColor(pixel, colour, holes);
    if (weight > 0)
    {
        // A light pulse has no optical correspondence. Blend
        // the two exposures directly before HUD composition.
        const float3 midpoint = (LoadPreviousBackbuffer(pixel) + LoadCurrentBackbuffer(pixel)) * 0.5;
        colour = weight < 1 ? lerp(colour, midpoint, weight) : midpoint;
        holes *= 1 - weight;
    }
    StoreFrameinterpolationOutput(pixel, float4(colour, holes));
}
