// Reservoir records of the spatiotemporal resampling options. Each receiver
// keeps its bounce path records first, then its emitter record, for two
// generations. Reuse searches the reprojected cell and random cells nearby
// that lie on this receiver's plane, as the diffuse history does.
#pragma once

RWStructuredBuffer<uint4> reservoirRecords : register(u10);

#ifdef BOUNCE_RESERVOIRS
static const uint s_EmitterRecord = 2;
#else
static const uint s_EmitterRecord = 0;
#endif
#ifdef EMITTER_RESERVOIRS
static const uint s_RecordCount = s_EmitterRecord + 1;
#else
static const uint s_RecordCount = s_EmitterRecord;
#endif

static const float s_ReuseConfidence = 20; // confidence limit of a reservoir, in fresh samples
static const uint s_ReuseNeighbours = 3;   // spatial reservoirs besides the reprojected one
static const float s_ReuseRadius = 10;     // spatial search radius in cells

uint recordSlot(uint2 cell, uint frame, uint record)
{
    return (((frame & 1) * Grid.y + cell.y) * Grid.x + cell.x) * s_RecordCount + record;
}

float uniformDraw(uint seed)
{
    return (hash(seed) >> 8) * (1. / 16777216);
}

// Receiver of a previous lattice cell in world space.
float3 previousReceiver(int2 cell, float depth)
{
    const float2 ndc = samplePixel(uint2(cell)) / Viewport.zw * float2(2, -2) + float2(-1, 1);
    const float3 view = float3((ndc - OldLens.zw) / OldLens.xy, 1) * depth;
    return mul((float3x3)OldView, view - OldView[3].xyz);
}

// Continuous lattice position of this receiver in the previous frame.
bool previousLattice(float3 position, out float2 lattice)
{
    lattice = 0;
    if (!Grid.w || !Trace.w)
        return false;
    const float3 old = mul(float4(pastPoint(position), 1), OldView).xyz;
    if (old.z <= .01)
        return false;
    const float2 ndc = old.xy / old.z * OldLens.xy + OldLens.zw;
    const float2 screen = (ndc * float2(.5, -.5) + .5) * Viewport.zw;
    lattice = (screen - float(Grid.z / 2) - .5) / Grid.z;
    return true;
}

// Candidate k of a reuse pass: the reprojected cell, then random cells within
// the search radius. The previous receiver must share this receiver's plane.
bool reusableCell(float2 lattice, uint k, uint seed, float3 position, float3 normal, float depth, out int2 cell, out float3 receiver, out float3 surface)
{
    float2 offset = 0;
    if (k)
    {
        const float radius = s_ReuseRadius * sqrt(uniformDraw(seed ^ (0x9e3779b9u * k)));
        const float angle = 6.2831853 * uniformDraw(seed ^ (0x85ebca6bu * k));
        offset = radius * float2(cos(angle), sin(angle));
    }
    cell = int2(floor(lattice + offset + .5));
    receiver = surface = 0;
    if (any(cell < 0) || any(cell >= int2(Grid.xy)))
        return false;
    const float4 guide = Previous.Load(int3(cell, 0));
    surface = unpackNormal(guide.xy);
    const float3 past = pastDirection(normal);
    if (guide.w <= 0 || dot(surface, past) < .9)
        return false;
    receiver = previousReceiver(cell, guide.w);
    return abs(dot(past, receiver - pastPoint(position))) <= .012 + .003 * depth;
}
