Texture2D<float4> Source : register(t0);
SamplerState Linear : register(s0);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Target : register(u0);

cbuffer Lens : register(b0)
{
    float4 Pixel; // scene and reduced reciprocal sizes
    float Strength;
    float Threshold;
    float Radius;
};

float3 highlights(float2 uv)
{
    const float3 c = Source.SampleLevel(Linear, uv, 0).rgb;
    const float peak = max(c.r, max(c.g, c.b));
    return c * saturate((peak - Threshold) / max(peak, .0001));
}

[numthreads(8, 8, 1)]
void extract(uint3 id : SV_DispatchThreadID)
{
    const float2 centre = (id.xy + .5) * Pixel.zw;
    if (any(centre >= 1))
        return;
    const float2 d = Pixel.xy;
    const float3 sum = highlights(centre - d) + highlights(centre + d)
        + highlights(centre + float2(d.x, -d.y)) + highlights(centre + float2(-d.x, d.y));
    Target[id.xy] = float4(.25 * sum, 1);
}

[numthreads(8, 8, 1)]
void blur(uint3 id : SV_DispatchThreadID)
{
    const float2 uv = (id.xy + .5) * Pixel.zw;
    if (any(uv >= 1))
        return;
#ifdef HORIZONTAL
    const float2 step = float2(Pixel.z, 0);
#else
    const float2 step = float2(0, Pixel.w);
#endif
    // Pair adjacent weights so five linear samples cover a nine-tap Gaussian.
    float3 result = .227027 * Source.SampleLevel(Linear, uv, 0).rgb;
    const float2 inner = step * (1.384615 * Radius);
    const float2 outer = step * (3.230769 * Radius);
    result += .316216 * (Source.SampleLevel(Linear, uv - inner, 0).rgb + Source.SampleLevel(Linear, uv + inner, 0).rgb);
    result += .070270 * (Source.SampleLevel(Linear, uv - outer, 0).rgb + Source.SampleLevel(Linear, uv + outer, 0).rgb);
    Target[id.xy] = float4(result, 1);
}

float4 composite(float4 pixel : SV_Position) : SV_Target
{
    return float4(Strength * Source.SampleLevel(Linear, pixel.xy * Pixel.xy, 0).rgb, 1);
}
