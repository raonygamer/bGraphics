#pragma once

// Unit normals and world-space displacement between two receivers.
float edgeWeight(float3 normal, float3 neighbour, float3 offset, float depth)
{
    const float plane = abs(dot(offset, normal));
    const float facing = pow(saturate(dot(normal, neighbour)), 64);
    return facing * exp(-plane / (.01 + depth * .004));
}
