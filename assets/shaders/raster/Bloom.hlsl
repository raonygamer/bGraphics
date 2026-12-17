Texture2D<float4> Source : register(t0);
Texture2D<float4> Scene : register(t1);
SamplerState Linear : register(s0);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Target : register(u0);

cbuffer Lens : register(b0)
{
    float4 Pixel; // scene and reduced reciprocal sizes
    float Fraction;
    float Threshold;
    float Radius;
};

// BLACK's display ramp evaluates 2.2 * pow(x, 1.2) before the
// user brightness, fades and channel gains. Keep white in scene units.
static const float White = pow(1 / 2.2, 1 / 1.2);

// Scatter only the energy above the lens threshold. Use the same
// fraction for every channel to preserve the colour of the source.
float scattered(float3 c)
{
    const float peak = max(c.r, max(c.g, c.b));
    return Fraction * saturate(1 - Threshold * Threshold * (White * White) / max(peak * peak, 1e-8));
}

[numthreads(8, 8, 1)]
void extract(uint3 id : SV_DispatchThreadID)
{
    uint width, height;
    Source.GetDimensions(width, height);
    const uint2 size = uint2(width, height);
    const uint2 first = id.xy * 4;
    if (any(first >= size))
        return;

    // Decode and threshold before decimation. Bilinear averaging in
    // display space loses narrow highlights as they cross texel centres.
    float3 sum = 0;
    [unroll]
    for (uint i = 0; i < 16; ++i)
    {
        const uint2 p = min(first + uint2(i & 3, i >> 2), size - 1);
        const float3 c = Source.Load(int3(p, 0)).rgb;
        sum += c * c * scattered(c);
    }
    Target[id.xy] = float4(sum / 16, 1);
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
    // The blend applies transmission to each original sample. Add
    // only the difference made by the light scattered into this pixel.
    const float3 c = Scene.Load(int3(pixel.xy, 0)).rgb;
    const float transmission = sqrt(1 - scattered(c));
    const float3 direct = c * transmission;
    const float3 halo = Source.SampleLevel(Linear, pixel.xy * Pixel.xy, 0).rgb;
    const float3 exposed = direct * direct + halo;
    // Leave shadows and midtones linear. Roll the upper stop smoothly
    // into display range, scaling channels together to preserve hue.
    const float peak = max(exposed.r, max(exposed.g, exposed.b)) / (White * White);
    const float inv = rcp(max(peak, .5));
    const float response = sqrt(inv * (1 - .25 * inv));
    return response * float4(sqrt(exposed) - direct, transmission);
}
