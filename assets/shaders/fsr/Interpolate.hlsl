#include "ffx_frameinterpolation_pass.hlsl"

// Optical flow already builds these 8-bit luminance levels for both endpoints.
Texture2D<uint> PreviousLuma : register(t9);
Texture2D<uint> CurrentLuma : register(t10);
Texture2D<float> PreviousDepth : register(t11);

float Change(int2 tile)
{
    const int2 p = clamp(tile, 0, (int2(DisplaySize()) >> 6) - 1);
    return float(CurrentLuma[p]) - float(PreviousLuma[p]);
}

// Interpolate the signed change across 64-pixel tiles. Opposing changes from
// moving edges cancel, whereas a flash lights up a whole neighbourhood.
float FlashWeight(int2 pixel, float2 uv, VectorFieldEntry field, float2 shift)
{
    const float2 grid = (pixel + 0.5) / 64.0 - 0.5;
    const int2 tile = int2(floor(grid));
    const float2 f = frac(grid);
    const float top = lerp(Change(tile), Change(tile + int2(1, 0)), f.x);
    const float bottom = lerp(Change(tile + int2(0, 1)), Change(tile + 1), f.x);
    const float change = smoothstep(8.0, 28.0, abs(lerp(top, bottom, f.y)));

    // The two exposures share a screen pixel only on stationary surfaces.
    // Let the regular interpolator handle holes and moving silhouettes.
    if (change == 0 || !IsInRect(pixel, ColorRectBase(), ColorRectSize()))
        return 0;
    if (!field.bPrimary || dot(shift, shift) >= 1)
        return 0;
    const float2 visibility = SampleDisocclusionMask(uv * (float2(RenderSize()) / GetMaxRenderSize())).xy;
    return all(visibility >= 1) ? change * (1 - smoothstep(.25, 1., dot(shift, shift))) : 0;
}

[numthreads(8, 8, 1)]
void main(int2 pixel : SV_DispatchThreadID)
{
    if (any(pixel >= int2(DisplaySize())))
        return;

    // Keep the SDK reset and rectangle rules, with one copy of the
    // interpolation kernel for both ordinary pixels and partial flashes.
    if (FrameIndexSinceLastReset() == 0 || !IsInRect(pixel, InterpolationRectBase(), InterpolationRectSize()))
    {
        StoreFrameinterpolationOutput(pixel, float4(LoadCurrentBackbuffer(pixel), 0));
        return;
    }
    const float2 uv = (float2(pixel - ColorRectBase()) + .5) / ColorRectSize();
    VectorFieldEntry field;
    UnpackVectorFieldEntries(LoadGameFieldMv(int2(uv * RenderSize())), field);
    const float2 shift = field.fMotionVector * ColorRectSize();

    // Secondary vectors extend past moving edges. A priority above .5
    // puts the source within one metre of the eye. For long trails,
    // allow some depth change but never pull the wall along with the gun.
    if (field.bSecondary && field.uHighPriorityFactor > .5 && dot(shift, shift) > 64)
    {
        const float2 prior = uv + field.fMotionVector;
        if (IsUvInside(prior) && ConvertFromDeviceDepthToViewSpace(PreviousDepth[int2(prior * RenderSize())]) < 1.25)
        {
            const float3 sample = SamplePreviousBackbuffer((pixel + .5 + shift) / DisplaySize());
            StoreFrameinterpolationOutput(pixel, float4(sample, 0));
            return;
        }
        if (ConvertFromDeviceDepthToViewSpace(PreviousDepth[int2(uv * RenderSize())]) > 1.25)
        {
            StoreFrameinterpolationOutput(pixel, float4(LoadPreviousBackbuffer(pixel), 0));
            return;
        }
    }
    const float weight = FlashWeight(pixel, uv, field, shift);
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
