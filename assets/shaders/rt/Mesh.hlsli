#pragma once
ByteAddressBuffer Positions[2] : register(t10);
StructuredBuffer<uint> Indices[2] : register(t11);

float3 vertexAt(uint unit, uint vertexIndex)
{
    return asfloat(unit == 0 ? Positions[0].Load3(Indices[0][vertexIndex] * 12) : Positions[1].Load3(Indices[1][vertexIndex] * 12));
}
