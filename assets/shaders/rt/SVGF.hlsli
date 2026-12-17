// Spatiotemporal variance guided filtering (Schied et al. 2017) of a single value signal, stored with
// its variance.
#pragma once
#include "Effect.hlsli"

Texture2D<float4> Guides : register(t3);
Texture2D<float2> Signal : register(t5);
Texture2D<float4> Moments : register(t7); // first and second moment, frames accumulated, reuse state

// Project the receiver plane once per centre. Changing texels by one step
// changes the view ray linearly. Keep depth differences in camera space.
struct Plane
{
    float3 normal;
    float3 gradient;
    float depth;
};

Plane planeAt(float4 guide, int2 texel)
{
    Plane plane;
    plane.normal = normalize(guide.xyz);
    const float3 n = mul((float3x3)ViewToWorld, plane.normal);
    const float2 slope = float2(2, -2) * Size.z / (Viewport.zw * ProjectionXY.xy);
    plane.gradient = float3(slope * n.xy, dot(n, viewRay(texelPixel(texel)))) / (.01 + guide.w * .004);
    plane.depth = guide.w;
    return plane;
}

// The cosine's 64th power by six squarings, and one exponential for the
// plane distance and any further penalty. Both match pow and a product of
// exponentials, without their transcendental instructions in the tap loop.
float surfaceWeight(Plane plane, int2 delta, float4 other, float penalty = 0)
{
    if (other.w <= 0)
        return 0;
    const float distance = dot(plane.gradient, float3(delta * other.w, other.w - plane.depth));
    float facing = saturate(dot(plane.normal, normalize(other.xyz)));
    [unroll]
    for (int i = 0; i < 6; ++i)
        facing *= facing;
    return facing * exp(-abs(distance) - penalty);
}
