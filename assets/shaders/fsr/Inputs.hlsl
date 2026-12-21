#include "ffx_fsr3upscaler_prepare_inputs_pass.hlsl"

#ifdef COMPACT_BOUNDARY
[[vk::image_format("r16f")]]
#endif
RWTexture2D<float> MotionBoundary : register(u5);

[numthreads(8, 8, 1)]
void main(int2 pixel : SV_DispatchThreadID)
{
    if (any(pixel >= RenderSize()))
        return;

    PrepareInputs(pixel);

    // FSR dilates foreground motion across the silhouette. Where it differs
    // from the visible surface by more than half a raster pixel, reduce
    // history confidence without changing the depth or the motion field.
    const float2 surface = LoadInputMotionVector(pixel);
    const float2 difference = (surface - rw_dilated_motion_vectors[pixel]) * RenderSize();
    MotionBoundary[pixel] = smoothstep(0.5, 2.0, length(difference));
}
