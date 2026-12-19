#pragma once

// Slots 3 and 4 follow the two resident units. Slot 5 follows the wind palette.
ByteAddressBuffer Masks[3] : register(t12);

Texture2D<float> Atlases[3] : register(t15);
[[vk::binding(19)]] SamplerState Linear;

// The level's structure holds the solid triangles and the cards of the first
// unit, then those of the second. Units 0 and 1 are the solid triangles, 3 and
// 4 the cards. Every other structure has a single geometry.
uint streamOf(uint instance, uint geometry)
{
    return instance + (geometry >> 1) + 3 * (geometry & 1);
}

float opacityAt(ByteAddressBuffer data, uint address)
{
    return float((data.Load(address & ~3u) >> (8 * (address & 3))) & 255) / 255.;
}

float sampleOpacity(ByteAddressBuffer data, Texture2D<float> atlas, uint address, uint2 size, float2 uv)
{
    if (address & 0x80000000u)
    {
        const uint2 origin = uint2(address & 65535u, (address >> 16) & 32767u);
        float2 p = frac(uv) * size;
        p += float2(p < .5) * size;
        return atlas.SampleLevel(Linear, origin + p, 0);
    }
    const float2 texel = frac(uv) * size - .5;
    const uint2 a = uint2(floor(texel) + size) & (size - 1);
    const uint2 b = (a + 1) & (size - 1);
    const uint row0 = address + a.y * size.x;
    const uint row1 = address + b.y * size.x;
    const float lower = lerp(opacityAt(data, row0 + a.x), opacityAt(data, row0 + b.x), frac(texel.x));
    const float upper = lerp(opacityAt(data, row1 + a.x), opacityAt(data, row1 + b.x), frac(texel.x));
    return lerp(lower, upper, frac(texel.y));
}

float coverage(ByteAddressBuffer data, Texture2D<float> atlas, uint primitive, float2 bary, float footprint, bool wind, bool ambient)
{
    const uint base = 8 + primitive * 36;
    const float4 ab = asfloat(data.Load4(base));
    const uint4 face = data.Load4(base + 16);
    const uint dimensions = data.Load(base + 32);
    const uint2 size = uint2(dimensions & 4095, (dimensions >> 12) & 4095);
    const float3 opacity = float3(face.z & 255, (face.z >> 8) & 255, (face.z >> 16) & 255) / 255.;
    const float3 sampleAt = (1 - bary.x - bary.y) * float3(ab.xy, opacity.x) +
        bary.x * float3(ab.zw, opacity.y) + bary.y * float3(asfloat(face.xy), opacity.z);
    const float cutoff = (face.z >> 24) / 255.;
    const float centre = sampleOpacity(data, atlas, face.w, size, sampleAt.xy) * sampleAt.z;
    const uint density = dimensions >> 24;
    if (footprint <= 0 || !density)
        return float(centre >= cutoff);

    // Integrate the footprint in the mask itself. A centre miss on a wire
    // can still shadow part of the source. Fixed, symmetric taps stay put
    // across jitter phases and do not cost additional BVH traversals.
    const float radius = footprint * exp2((float(density) - 32) / 16);
    // A zero alpha texel must stay open, even at a low cutoff. Otherwise
    // several empty parts of overlapping cards form an opaque rectangle.
    const float band = clamp(radius * .32, 1. / 510., .5);
    const float lo = max(0., cutoff - band), hi = min(1., cutoff + band);
    float sum = smoothstep(lo, hi, centre);
    // AO has several hemisphere samples already. Use the bilinear opacity
    // at each intersection without taking the sun's additional mask taps.
    if (ambient || radius < .25)
        return sum;
    static const float2 disc[4] = { float2(.36,.15), float2(-.26,.58), float2(.73,-.35), float2(.41,.81) };
    const float2 stepUV = min(radius, 6.) / size;
    const uint pairs = wind ? 2 : 4;
    for (uint i = 0; i < pairs; ++i)
    {
        const float2 offset = disc[i] * stepUV;
        sum += smoothstep(lo, hi, sampleAt.z * sampleOpacity(data, atlas, face.w, size, sampleAt.xy + offset));
        sum += smoothstep(lo, hi, sampleAt.z * sampleOpacity(data, atlas, face.w, size, sampleAt.xy - offset));
    }
    return sum / (1 + 2 * pairs);
}

// Rigid models share their streaming slot's metadata. Their local BLAS
// primitive index starts at zero, irrespective of the coverage record base.
void resolveMask(inout uint slot, inout uint primitive)
{
    if (slot >= 16)
    {
        primitive += (slot >> 4) - 1;
        slot = 3 + ((slot >> 3) & 1);
    }
}

float coverage(uint slot, uint primitive, float2 bary, float footprint, bool ambient = false)
{
    resolveMask(slot, primitive);
    // Constant descriptor indices also work without non-uniform indexing support.
    if (slot == 3)
        return coverage(Masks[0], Atlases[0], primitive, bary, footprint, false, ambient);
    if (slot == 4)
        return coverage(Masks[1], Atlases[1], primitive, bary, footprint, false, ambient);
    return coverage(Masks[2], Atlases[2], primitive, bary, footprint, true, ambient);
}

bool covered(uint slot, uint primitive, float2 bary)
{
    return coverage(slot, primitive, bary, 0) > 0;
}
