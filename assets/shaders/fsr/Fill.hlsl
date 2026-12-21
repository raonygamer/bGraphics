#include "ffx_frameinterpolation_inpainting_pass.hlsl"

[numthreads(8, 8, 1)]
void main(int2 pixel : SV_DispatchThreadID)
{
    if (any(pixel >= int2(DisplaySize())))
        return;

    // The HUD-free scene and the presented SDR image round independently.
    // One code step near black can trip the SDK's relative HUD test and
    // paste pieces of the next pose over a moving silhouette.
    const float3 scene = LoadCurrentBackbuffer(pixel);
    const float3 present = LoadPresentBackbuffer(pixel).rgb;
    const bool overlay = any(abs(scene - present) > 1.5 / 255.0);
    const float4 sample = RWLoadFrameinterpolationOutput(pixel);
    const bool hole = sample.a > FFX_FRAMEINTERPOLATION_EPSILON;
    if (!overlay && !hole)
        return;

    float3 colour = sample.rgb;
    if (hole)
        colour = lerp(colour, ComputeInpainting(pixel), sample.a);
    if (overlay)
    {
        const float weight = CalculateStaticContentFactor(RawRGBToLinear(scene), RawRGBToLinear(present));
        colour = lerp(colour, present, weight);
    }
    StoreFrameinterpolationOutput(pixel, float4(colour, 1));
}
