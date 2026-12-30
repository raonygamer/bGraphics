#include "ffx_fsr3upscaler_prepare_inputs_pass.hlsl"

Texture2D<float> LastLuma : register(t3);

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
    const float boundary = smoothstep(0.5, 2.0, length(difference));

    // Late particles have the depth and velocity of the world behind them.
    // Compare against the footprint of the previous sample, including both
    // jitter offsets. A thin edge can move within that footprint each frame.
    const float2 uv = (pixel + 0.5 - Jitter() + PreviousFrameJitter()) / RenderSize() + surface;
    const float4 last = LastLuma.GatherRed(s_LinearClamp, uv);
    const float low = min(min(last.x, last.y), min(last.z, last.w));
    const float high = max(max(last.x, last.y), max(last.z, last.w));
    const float now = rw_current_luma[pixel];
    const float change = abs(now - clamp(now, low, high));
    const float reactive = FrameIndex() > 0 ? smoothstep(.035, .14, change) : 0;
    MotionBoundary[pixel] = max(boundary, reactive);
}
