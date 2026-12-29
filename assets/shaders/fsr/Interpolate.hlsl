#include "ffx_frameinterpolation_pass.hlsl"

// Optical flow already builds these 8-bit luminance levels for both endpoints.
Texture2D<uint> PreviousLuma : register(t9);
Texture2D<uint> CurrentLuma : register(t10);
Texture2D<float> PreviousDepth : register(t11);
Texture2D<float> CurrentDepth : register(t12);

// A priority above .5 puts the source within a metre of the eye.
// Allow some depth change without pulling the wall along with it.
float NearLimit()
{
    const float2 lens = DeviceToViewSpaceTransformFactors().xy;
    return lens.x + lens.y / 1.25;
}

float Change(int2 tile)
{
    const int2 p = clamp(tile, 0, (int2(DisplaySize()) >> 6) - 1);
    return float(CurrentLuma[p]) - float(PreviousLuma[p]);
}

// The reconstructed colour still contains subpixel coverage at a depth
// edge. Steer the fallback sample away from the near side of that edge.
float2 BackgroundOffset(float2 uv, bool current, float nearLimit)
{
    const float4 depth = current ? CurrentDepth.GatherRed(s_LinearClamp, uv) : PreviousDepth.GatherRed(s_LinearClamp, uv);
    const float4 mask = float4(depth < nearLimit);
    return .5 * float2(mask.x + mask.w - mask.y - mask.z, mask.z + mask.w - mask.x - mask.y) / RenderSize();
}

// Interpolate the signed change across 64-pixel tiles. Opposing changes from
// moving edges cancel, whereas a flash lights up a whole neighbourhood.
float FlashWeight(int2 pixel, float2 uv, VectorFieldEntry field, float2 shift, out float3 midpoint)
{
    midpoint = 0;
    const float2 grid = (pixel + 0.5) / 64.0 - 0.5;
    const int2 tile = int2(floor(grid));
    const float2 f = frac(grid);
    const float top = lerp(Change(tile), Change(tile + int2(1, 0)), f.x);
    const float bottom = lerp(Change(tile + int2(0, 1)), Change(tile + 1), f.x);
    const float delta = lerp(top, bottom, f.y);
    const float change = smoothstep(8.0, 28.0, abs(delta));
    if (change == 0 || !IsInRect(pixel, ColorRectBase(), ColorRectSize()))
        return 0;

    // A flash changes radiance without changing the depth buffer. Reproject
    // both exposures along the geometry, including camera kick. At an edge
    // one endpoint can land on the gun. The SDK then drops that exposure
    // completely, leaving a dark copy of the sight in the lit background.
    const float2 prior = uv + field.fMotionVector;
    const float2 next = uv - field.fMotionVector;
    if (!IsUvInside(prior) || !IsUvInside(next))
        return 0;

    // Test the full bilinear footprint. At FSR Quality one raster texel
    // may contain both the bright background and a subpixel gun sight.
    const float4 a = PreviousDepth.GatherRed(s_LinearClamp, prior);
    const float4 b = CurrentDepth.GatherRed(s_LinearClamp, next);
    const float nearLimit = NearLimit();
    const bool prevEdge = any(a < nearLimit);
    const bool nextEdge = any(b < nearLimit);
    const int2 centre = int2(uv * RenderSize());
    const bool prevNear = PreviousDepth[centre] < nearLimit;
    const bool nextNear = CurrentDepth[centre] < nearLimit;
    if ((prevEdge && nextEdge && field.uHighPriorityFactor > .5) ||
        (prevNear && (prevEdge || !field.bValid)) || (nextNear && (nextEdge || !field.bValid)))
        return 0;

    // A flash is attached to the emitter. When the pulse is visible
    // on this ray, keep it here and move the background underneath.
    const float2 pos = pixel + .5;
    const bool rising = delta > 0;
    const bool darkEdge = rising ? prevEdge : nextEdge;
    const bool litEdge = rising ? nextEdge : prevEdge;
    const float2 offset = rising ? shift : -shift;
    const float2 background = (pos + (darkEdge ? 0 : offset)) / DisplaySize();
    const float3 dark = rising ? SamplePreviousBackbuffer(background) : SampleCurrentBackbuffer(background);
    const bool covered = rising ? nextNear : prevNear;
    float2 lit = (pos - (covered ? offset : 0)) / DisplaySize();
    if (!covered && litEdge)
        lit += BackgroundOffset(uv, rising, nearLimit);
    const float3 bright = rising ? SampleCurrentBackbuffer(lit) : SamplePreviousBackbuffer(lit);
    const float3 luma = float3(.2126, .7152, .0722);
    float response = dot(bright - dark, luma);

    // On a pan, a bright wall crossing a tile also changes its average.
    // Require a light change on the moving surface wherever both
    // projections are visible.
    if (!prevEdge && !nextEdge && !covered && dot(shift, shift) > 1)
    {
        const float2 projected = (pos - offset) / DisplaySize();
        const float3 moving = rising ? SampleCurrentBackbuffer(projected) : SamplePreviousBackbuffer(projected);
        response = min(response, dot(moving - dark, luma));
    }
    midpoint = (bright + dark) * .5;
    return change * smoothstep(.015, .08, response);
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

    // A near surface visible at both geometric endpoints already
    // determines this pixel. Optical flow across a flash can replace
    // even two black samples with light from behind a moving sight.
    if (field.bPrimary && field.uHighPriorityFactor > .5)
    {
        const float2 prior = uv + field.fMotionVector;
        const float2 next = uv - field.fMotionVector;
        const float nearLimit = NearLimit();
        if (IsUvInside(prior) && IsUvInside(next) && all(SampleDisocclusionMask(uv).xy >= 1) &&
            PreviousDepth[int2(prior * RenderSize())] < nearLimit && CurrentDepth[int2(next * RenderSize())] < nearLimit)
        {
            const float3 past = SamplePreviousBackbuffer((pixel + .5 + shift) / DisplaySize());
            const float3 current = SampleCurrentBackbuffer((pixel + .5 - shift) / DisplaySize());
            StoreFrameinterpolationOutput(pixel, float4((past + current) * .5, 0));
            return;
        }
    }

    // Secondary vectors extend past moving edges. For long trails, take
    // only the previous sample on the side that its depth supports.
    if (field.bSecondary && field.uHighPriorityFactor > .5 && dot(shift, shift) > 64)
    {
        const float2 prior = uv + field.fMotionVector;
        if (IsUvInside(prior) && PreviousDepth[int2(prior * RenderSize())] < NearLimit())
        {
            const float3 sample = SamplePreviousBackbuffer((pixel + .5 + shift) / DisplaySize());
            StoreFrameinterpolationOutput(pixel, float4(sample, 0));
            return;
        }
        if (PreviousDepth[int2(uv * RenderSize())] > NearLimit())
        {
            StoreFrameinterpolationOutput(pixel, float4(LoadPreviousBackbuffer(pixel), 0));
            return;
        }
    }
    float3 midpoint;
    const float weight = FlashWeight(pixel, uv, field, shift, midpoint);
    float3 colour = 0;
    float holes = 0;
    if (weight < 1)
        computeInterpolatedColor(pixel, colour, holes);
    if (weight > 0)
    {
        colour = weight < 1 ? lerp(colour, midpoint, weight) : midpoint;
        holes *= 1 - weight;
    }
    StoreFrameinterpolationOutput(pixel, float4(colour, holes));
}
