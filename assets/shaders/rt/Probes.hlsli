#pragma once

// Readers use the completed bank. The first writer at a hash slot owns its
// payload until the next frame barrier. A collision only costs a missed probe.
struct Probe
{
    uint frame;
    uint tag;
    uint rg;
    uint blueMoment;
};
RWStructuredBuffer<Probe> Probes : register(u9);
static const uint s_Bank = 1u << 19;

// Quantize the normal and the plane separately. Two sides of a thin wall
// must not share lighting even when both land inside one world cell.
uint2 probeKey(float3 position, float3 normal, float depth)
{
    const int3 n = int3(round(16 * normal));
    // Use finer probes for close receivers without widening the far grid.
    // Include the scale in both hashes so nested cells cannot alias.
    const float footprint = 2 * depth * Grid.z / (Viewport.w * abs(ProjectionXY.y));
    const uint level = uint(footprint < .015625);
    const uint orientation = (level << 18) | uint(n.x + 16) | (uint(n.y + 16) << 6) | (uint(n.z + 16) << 12);
    const uint plane = asuint(int(round(dot(position, float3(n)) * 2)));
    const uint3 cell = asuint(int3(floor(position * float(8u << level))));
    const uint index = hash(cell.x * 73856093u ^ cell.y * 19349663u ^ cell.z * 83492791u ^ orientation);
    const uint tag = hash(cell.z ^ hash(cell.y ^ hash(cell.x ^ hash(orientation + plane * 524288u))));
    return uint2(index & (s_Bank - 1), tag);
}

bool probeAt(uint2 key, out float4 value)
{
    Probe probe = Probes[key.x + ((Trace.w ^ 1) & 1) * s_Bank];
    value = float4(f16tof32(probe.rg), f16tof32(probe.rg >> 16),
                   f16tof32(probe.blueMoment), f16tof32(probe.blueMoment >> 16));
    return probe.tag == key.y && probe.frame == Trace.w && probe.frame != 0;
}

void publish(uint2 key, float3 irradiance, float moment)
{
    const uint slot = key.x + (Trace.w & 1) * s_Bank;
    uint prior;
    InterlockedExchange(Probes[slot].frame, Trace.w + 1u, prior);
    if (prior == Trace.w + 1u)
        return;
    Probes[slot].tag = key.y;
    Probes[slot].rg = f32tof16(irradiance.r) | (f32tof16(irradiance.g) << 16);
    Probes[slot].blueMoment = f32tof16(irradiance.b) | (f32tof16(moment) << 16);
}
