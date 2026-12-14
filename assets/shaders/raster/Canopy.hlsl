struct Transform
{
    float4 rows[3];
    uint offset;
    uint2 size;
    float cutoff;
};
[[vk::push_constant]] Transform light;
ByteAddressBuffer opacity : register(t0);

struct Patch
{
    float4 position : SV_Position;
    float3 mask : TEXCOORD0;
};

Patch Project(float3 position : POSITION, float4 colour : COLOR, float2 uv : TEXCOORD0)
{
    float4 vertex = float4(position, 1);
    Patch output;
    output.position = float4(dot(light.rows[0], vertex), -dot(light.rows[1], vertex), dot(light.rows[2], vertex), 1);
    output.mask = float3(uv, colour.a);
    return output;
}

float Alpha(uint2 pixel)
{
    uint address = light.offset + pixel.y * light.size.x + pixel.x;
    return ((opacity.Load(address & ~3u) >> (8u * (address & 3u))) & 255u) / 255.0;
}

void Cutout(Patch input)
{
    float2 texel = frac(input.mask.xy) * light.size - .5;
    uint2 a = uint2(floor(texel) + light.size) % light.size;
    uint2 b = (a + 1) % light.size;
    float lower = lerp(Alpha(a), Alpha(uint2(b.x, a.y)), frac(texel.x));
    float upper = lerp(Alpha(uint2(a.x, b.y)), Alpha(b), frac(texel.x));
    clip(input.mask.z * lerp(lower, upper, frac(texel.y)) - light.cutoff);
}
