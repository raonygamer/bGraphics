#pragma once

// Slots 3 and 4 follow the two resident units. Slot 5 follows the wind palette.
ByteAddressBuffer Masks[3] : register(t12);

Texture2D<float> Atlases[3] : register(t15);
[[vk::binding(19)]] SamplerState Linear;

float opacityAt(ByteAddressBuffer data, uint address)
{
    return float((data.Load(address & ~3u) >> (8 * (address & 3))) & 255) / 255.;
}

bool covered(ByteAddressBuffer data, Texture2D<float> atlas, uint primitive, float2 bary)
{
    const uint base = primitive * 36;
    const float4 ab = asfloat(data.Load4(base));
    const uint4 face = data.Load4(base + 16);
    const uint dimensions = data.Load(base + 32);
    const uint2 size = uint2(dimensions & 4095, dimensions >> 12);
    const float3 opacity = float3(face.z & 255, (face.z >> 8) & 255, (face.z >> 16) & 255) / 255.;
    const float3 sampleAt = (1 - bary.x - bary.y) * float3(ab.xy, opacity.x) +
        bary.x * float3(ab.zw, opacity.y) + bary.y * float3(asfloat(face.xy), opacity.z);
    if (face.w & 0x80000000u)
    {
        const uint2 origin = uint2(face.w & 65535u, (face.w >> 16) & 32767u);
        float2 p = frac(sampleAt.xy) * size;
        p += float2(p < .5) * size;
        const float alpha = atlas.SampleLevel(Linear, origin + p, 0);
        return sampleAt.z * alpha >= (face.z >> 24) / 255.;
    }
    const float2 texel = frac(sampleAt.xy) * size - .5;
    const uint2 a = uint2(floor(texel) + size) & (size - 1);
    const uint2 b = (a + 1) & (size - 1);
    const uint row0 = face.w + a.y * size.x;
    const uint row1 = face.w + b.y * size.x;
    const float lower = lerp(opacityAt(data, row0 + a.x), opacityAt(data, row0 + b.x), frac(texel.x));
    const float upper = lerp(opacityAt(data, row1 + a.x), opacityAt(data, row1 + b.x), frac(texel.x));
    return sampleAt.z * lerp(lower, upper, frac(texel.y)) >= (face.z >> 24) / 255.;
}

bool covered(uint slot, uint primitive, float2 bary)
{
    // Constant descriptor indices also work without non-uniform indexing support.
    if (slot == 3)
        return covered(Masks[0], Atlases[0], primitive, bary);
    if (slot == 4)
        return covered(Masks[1], Atlases[1], primitive, bary);
    return covered(Masks[2], Atlases[2], primitive, bary);
}
