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
    float4 VolumeProjection; // sample displacement and previous unjittered projection centre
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

// Where an earlier camera saw the point that this one sees at the given
// world position, for a model that moves with the camera: the first-person
// hands and weapon keep their place in the view, not in the world.
float3 heldPoint(float3 position, float4x4 earlierWorldToView)
{
    const float3 view = mul((float3x3)ViewToWorld, position - cameraPosition());
    return mul((float3x3)earlierWorldToView, view - earlierWorldToView[3].xyz);
}

// The same for a direction, such as a surface normal.
float3 heldDirection(float3 direction, float4x4 earlierWorldToView)
{
    return mul((float3x3)earlierWorldToView, mul((float3x3)ViewToWorld, direction));
}
