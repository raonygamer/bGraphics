#pragma once

// Slots 3 and 4 follow the two resident units. Slot 5 follows the wind palette.
ByteAddressBuffer Masks[3] : register(t12);

float3 attributeAt(ByteAddressBuffer data, uint offset)
{
    uint3 attr = data.Load3(offset);
    return float3(asfloat(attr.yz), float(attr.x >> 24) / 255.);
}

float opacityAt(ByteAddressBuffer data, uint address)
{
    return float((data.Load(address & ~3u) >> (8 * (address & 3))) & 255) / 255.;
}

bool covered(ByteAddressBuffer data, uint primitive, float2 bary)
{
    const uint base = primitive * 20;
    const uint4 face = data.Load4(base);
    const uint dimensions = data.Load(base + 16);
    const uint2 size = uint2(dimensions & 4095, (dimensions >> 12) & 4095);
    const float3 sampleAt = (1 - bary.x - bary.y) * attributeAt(data, face.x) +
        bary.x * attributeAt(data, face.y) + bary.y * attributeAt(data, face.z);
    const float2 texel = frac(sampleAt.xy) * size - .5;
    const uint2 a = uint2(floor(texel) + size) & (size - 1);
    const uint2 b = (a + 1) & (size - 1);
    const uint row0 = face.w + a.y * size.x;
    const uint row1 = face.w + b.y * size.x;
    const float lower = lerp(opacityAt(data, row0 + a.x), opacityAt(data, row0 + b.x), frac(texel.x));
    const float upper = lerp(opacityAt(data, row1 + a.x), opacityAt(data, row1 + b.x), frac(texel.x));
    return sampleAt.z * lerp(lower, upper, frac(texel.y)) >= (dimensions >> 24) / 255.;
}

bool covered(uint slot, uint primitive, float2 bary)
{
    // Constant descriptor indices also work without non-uniform indexing support.
    if (slot == 3)
        return covered(Masks[0], primitive, bary);
    if (slot == 4)
        return covered(Masks[1], primitive, bary);
    return covered(Masks[2], primitive, bary);
}
