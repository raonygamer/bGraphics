// What the ambient occlusion and denoising passes share. A signal texel stands for one pixel of the
// camera's area, every Size.z pixels in each direction.
#pragma once
#include "View.hlsli"

cbuffer Effect : register(b1)
{
    row_major float4x4 PreviousWorldToView;
    float4 PreviousProjectionXY;
    uint4 Size;      // signal width and height, pixels per texel, depth samples
    float4 Settings; // occlusion radius and strength, rays per texel, 1 while the history is usable
    uint4 Sequence;  // frame number, à-trous kernel radius with 0x100 for sparse wide passes and 0x200 for hard edges, static reuse enabled, history limit
};

// the shortest a guide's normal is stored, so that it keeps its direction
static const float s_LeastTrust = 1.0 / 32;

#ifndef LIGHTING
cbuffer Step : register(b2)
{
    uint StepWidth; // pixels between à-trous taps
};

// Set for a first-person receiver. Its history is found where the previous
// view saw it, which moved with the camera, not where the world point was.
static bool s_Held = false;

// the receiver's position as the previous frame's history knows it
float3 pastPoint(float3 position)
{
    return s_Held ? heldPoint(position, PreviousWorldToView) : position;
}

// a receiver's direction as the previous frame's history knows it
float3 pastDirection(float3 direction)
{
    return s_Held ? heldDirection(direction, PreviousWorldToView) : direction;
}
#endif

Texture2D<float> Depth : register(t1);
Texture2DMS<float> DepthSamples : register(t2);

float storedDepth(int2 pixel, uint index)
{
#ifdef MULTISAMPLED
    return DepthSamples.Load(pixel, index);
#else
    return Depth.Load(int3(pixel, 0));
#endif
}

bool isSky(float stored)
{
    return stored >= DepthTerms.w;
}

// the centre of the pixel a signal texel stands for
float2 texelPixel(int2 texel)
{
    return Viewport.xy + texel * Size.z + 0.5;
}

float3 worldPosition(float2 pixel, float depth)
{
    return cameraPosition() + worldDirection(viewRay(pixel)) * depth;
}

// Centre of a previous signal texel, in units of the sampling grid.
float2 previousTexel(float3 previous)
{
    const float2 ndc = previous.xy / previous.z * PreviousProjectionXY.xy + PreviousProjectionXY.zw;
    return ((ndc * float2(.5, -.5) + .5) * Viewport.zw - .5) / Size.z;
}

// The same cell touches slightly different points on a sloped surface.
// Test separation along its normal, allowing for the previous FP16 depth.
// Also cap the depth gap so a grazing ray cannot jump between distant hits.
bool samePlane(float3 ray, float3 normal, float depth, float prior)
{
    const float gap = prior - depth;
    const float3 delta = ray * gap + SampleShift.xyz * prior;
    return prior > 0 && abs(gap) <= .005 + .01 * depth &&
           abs(dot(normal, delta)) <= .001 + .00065 * depth;
}

// At half resolution a fixed corner misses every other row and column.
// Take one sample from each row and column of a four-pixel square. The
// pattern stays fixed so a stationary receiver keeps its lighting history.
// Cached AO can reuse a bounce only at this same receiver.
uint2 halfResolutionTap(uint2 cell)
{
    return (cell.yx ^ uint2(1, 0)) & 1u;
}

// History ages are at most 64. A fresh diffuse ray has age >= 1, so a
// power-of-two scale reserves a disjoint range without losing half precision.
// A negative ordinary age queues a refresh. A negative scaled age means blocked.
[[vk::constant_id(0)]] const bool s_Share = false;
static const float s_BounceScale = 256;

float4 diffuseHistory(float4 signal)
{
    if (s_Share && abs(signal.w) >= s_BounceScale)
        signal.w = abs(signal.w) / s_BounceScale;
    return signal;
}

// The joint filter packs visibility in [0,1] and its motion class into
// one half. Wind bounds span many stationary receivers under a canopy.
// Keep more disk samples there than behind a moving actor or weapon.
static const float s_MovedSample = 2;
static const float s_WindSample = 4;
static const float s_MovingShare = .5;
static const float s_WindShare = .05;

// An occlusion sample that was not traced this frame, since its history has settled.
static const float s_RestedSample = 2;

bool inside(int2 texel)
{
    return all(texel >= 0) && all(texel < int2(Size.xy));
}
