// The frame's camera. Matrices multiply row vectors; view space looks along +z.
#pragma once
cbuffer View : register(b0)
{
    row_major float4x4 ViewToWorld;
    float4 ProjectionXY; // x and y scale, x and y centre
    float4 DepthTerms;   // z scale, z offset, the depth range written
    float4 Viewport;     // left, top, width, height in pixels
    uint4 Options;
    float4 SampleShift; // previous minus current ray at unit depth, w set only for jitter on a fixed view
    uint2 IndexOffsets; // byte offset of each unit triangle list
    float2 Jitter; // displacement of the projected scene in render pixels
};

// the view space step that gains one unit of view depth through a pixel
float3 viewRay(float2 pixel)
{
    const float2 ndc = (pixel - Viewport.xy) / Viewport.zw * float2(2, -2) + float2(-1, 1);
    return float3((ndc - ProjectionXY.zw) / ProjectionXY.xy, 1);
}

float viewDepth(float stored)
{
    const float ndc = (stored - DepthTerms.z) / (DepthTerms.w - DepthTerms.z);
    return DepthTerms.y / (ndc - DepthTerms.x);
}

float3 worldDirection(float3 view)
{
    return mul(float4(view, 0), ViewToWorld).xyz;
}

float3 cameraPosition()
{
    return ViewToWorld[3].xyz;
}
