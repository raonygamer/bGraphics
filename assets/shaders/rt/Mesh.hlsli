#pragma once
ByteAddressBuffer Meshes[2] : register(t11);

uint meshWord(uint unit, uint index)
{
    const uint address = IndexOffsets[unit] + 4 * index;
    return unit == 0 ? Meshes[0].Load(address) : Meshes[1].Load(address);
}

float3 vertexAt(uint unit, uint vertexIndex)
{
    const uint address = meshWord(unit, vertexIndex) * 12;
    return asfloat(unit == 0 ? Meshes[0].Load3(address) : Meshes[1].Load3(address));
}

float3 faceNormal(uint unit, uint primitive, float3 direction)
{
    const uint first = primitive * 3;
    const float3 a = vertexAt(unit, first);
    float3 normal = normalize(cross(vertexAt(unit, first + 1) - a, vertexAt(unit, first + 2) - a));
    return dot(normal, direction) > 0 ? -normal : normal;
}
