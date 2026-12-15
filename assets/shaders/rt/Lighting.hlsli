#pragma once
#define LIGHTING
#include "Effect.hlsli"

struct Emitter
{
    float4 position;
    float4 colour;
    float4 cone;
    float4 shape;
};

cbuffer Illumination : register(b2)
{
    float4 Sun;
    float4 Tint;
    Emitter Lights[8];
    float4 Low;
    float4 High;
    float4 LastLow;
    float4 LastHigh;
    row_major float4x4 OldView;
    float4 OldLens;
    uint4 GroundGrid;
    uint4 VolumeGrid;
    uint4 Trace;
    uint4 Air;
    uint4 Counts;
    float4 Changes[16];
};

#ifdef VOLUME
#define Grid VolumeGrid
#else
#define Grid GroundGrid
#endif

// Integrate at the centre of a cell. Clamp the last partial cell inside the world viewport.
float2 samplePixel(uint2 cell)
{
    return min(float2(cell * Grid.z + Grid.z / 2) + .5, Viewport.zw - .5);
}
