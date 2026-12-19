// Spatiotemporal variance guided filtering (Schied et al. 2017) of a single value signal, stored with
// its variance.
#pragma once
#include "Effect.hlsli"

Texture2D<float4> Guides : register(t3);
#ifndef JOINT
Texture2D<float2> Signal : register(t5);
Texture2D<float4> Moments : register(t7); // first and second moment, frames accumulated, reuse state
#endif

static const float s_SignalBlend = 0.08;  // the newest frame's least share of the signal
static const float s_MomentBlend = 0.2;

// Catmull-Rom weights of the four taps around a fraction, from the one before.
float4 catmullRom(float f)
{
    return float4(f * (-.5 + f * (1 - .5 * f)), 1 + f * f * (-2.5 + 1.5 * f), f * (.5 + f * (2 - 1.5 * f)), f * f * (-.5 + .5 * f));
}

static const float s_Sharpness = 2; // standard deviations of difference a wavelet step still averages
static const float s_Kernel[3] = { 3.0 / 8, 1.0 / 4, 1.0 / 16 };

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
// Two signals of one receiver share all but that penalty.
float2 surfaceWeights(Plane plane, int2 delta, float4 other, float2 penalty)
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

float surfaceWeight(Plane plane, int2 delta, float4 other, float penalty = 0)
{
    return surfaceWeights(plane, delta, other, penalty).x;
}
