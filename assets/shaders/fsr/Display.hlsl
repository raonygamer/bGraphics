// The HUD mask compares against the final, display-referred frame. Apply the
// same lookup and matrix to the HUD-free scene before it enters FG history.
Texture2D<float4> Ramp : register(t0);
SamplerState LinearClamp : register(s0);
RWTexture2D<float4> Picture : register(u0);
cbuffer Display : register(b0)
{
    float4 Red;
    float4 Green;
    float4 Blue;
    uint2 Size;
    uint HasRamp;
};

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= Size))
        return;
    float3 rgb = saturate(Picture[id.xy].rgb);
    if (Red.w == 0)
        rgb = round(rgb * 255) / 255;
    if (HasRamp)
    {
        const float3 index = (rgb * 255 + 0.5) / 256;
        rgb = float3(Ramp.SampleLevel(LinearClamp, float2(index.r, 0.5), 0).r,
                     Ramp.SampleLevel(LinearClamp, float2(index.g, 0.5), 0).g,
                     Ramp.SampleLevel(LinearClamp, float2(index.b, 0.5), 0).b);
    }
    const float noise = frac(52.9829189 * frac(dot(id.xy + 0.5, float2(0.06711056, 0.00583715))));
    rgb = float3(dot(Red.xyz, rgb), dot(Green.xyz, rgb), dot(Blue.xyz, rgb)) + (noise - 0.5) * Red.w;
    Picture[id.xy] = float4(round(saturate(rgb) * 255) / 255, 1);
}
