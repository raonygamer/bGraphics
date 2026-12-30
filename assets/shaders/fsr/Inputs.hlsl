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
    // Project into the previous raster, including both sample offsets.
    const float2 uv = (pixel + 0.5 - Jitter() + PreviousFrameJitter()) / RenderSize() + surface;
    const float4 last = LastLuma.GatherRed(s_LinearClamp, uv);
    const float low = min(min(last.x, last.y), min(last.z, last.w));
    const float high = max(max(last.x, last.y), max(last.z, last.w));
    const float now = rw_current_luma[pixel];
    // A blade or rail can miss all four old samples and cover the new
    // centre. Reject history only if the two luminance ranges are disjoint.
    // Most pixels overlap at the centre and need no additional reads.
    float reactive = 0;
    [branch]
    if (FrameIndex() > 0 && max(now - high, low - now) > .035)
    {
        const int2 limit = RenderSize() - 1;
        const float2 leftRight = float2(GetCurrentFrameLuma(max(pixel - int2(1, 0), 0)),
                                        GetCurrentFrameLuma(min(pixel + int2(1, 0), limit)));
        const float2 upDown = float2(GetCurrentFrameLuma(max(pixel - int2(0, 1), 0)),
                                     GetCurrentFrameLuma(min(pixel + int2(0, 1), limit)));
        const float2 lower = min(leftRight, upDown);
        const float2 upper = max(leftRight, upDown);
        const float change = max(min(now, min(lower.x, lower.y)) - high,
                                 low - max(now, max(upper.x, upper.y)));
        reactive = smoothstep(.035, .14, change);
    }
    MotionBoundary[pixel] = max(boundary, reactive);
}
