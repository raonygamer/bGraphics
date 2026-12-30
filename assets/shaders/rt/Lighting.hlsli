#pragma once
#define LIGHTING
#include "Effect.hlsli"

cbuffer Illumination : register(b2)
{
    float4 Sun; // direction and angular radius
    float4 Tint;
    float4 Low;
    float4 High;
    float4 LastLow;
    float4 LastHigh;
    row_major float4x4 OldView;
    float4 OldLens;
    uint4 GroundGrid;
    uint4 VolumeGrid;
    uint4 Trace;
    float4 Air; // sigma_s, sigma_t, moving foliage, scattering anisotropy
    float4 Filter; // history at rest, history in motion, bounce reach, reuse permission
    float4 Specular; // strength, distance, roughness, hit history valid
    float4 WindLow;
    float4 WindHigh;
    uint4 Counts;
    float4 Ambient; // RGB diffuse irradiance divided by pi
    uint4 Tables; // word offsets from each unit's index stream and live model data
    uint4 Cells; // x: reflection hits may read this frame's direct light cells; y: first first-person triangle; z: the sun is sampled over its disk at every pixel; w: live lights of the previous frame
    float4 Water; // wave phase, amplitude, period and presence of the traced water
};

#ifdef VOLUME
#define Grid VolumeGrid
#else
#define Grid GroundGrid
#endif

// Set for a first-person receiver. Its history is found where the previous
// view saw it, which moved with the camera, not where the world point was.
static bool s_Held = false;

// the receiver's position as the previous frame's history knows it
float3 pastPoint(float3 position)
{
    return s_Held ? heldPoint(position, OldView) : position;
}

// a receiver's direction as the previous frame's history knows it
float3 pastDirection(float3 direction)
{
    return s_Held ? heldDirection(direction, OldView) : direction;
}

float2 sampleShift(int2 cell)
{
#ifndef VOLUME
    if (Grid.z == 2)
        return float2(halfResolutionTap(cell)) * .5 - .25;
#endif
    return 0;
}

// The shift above is measured in cells from this centre in render pixels.
float latticeOrigin()
{
#ifndef VOLUME
    if (Grid.z == 2)
        return 1;
#endif
    return float(Grid.z / 2) + .5;
}

float2 latticePosition(float2 pixel)
{
    return (pixel - latticeOrigin()) / Grid.z;
}

// Pick the texel in integer coordinates and add its centre once. The
// last partial cell must still land inside the world viewport.
float2 samplePixel(uint2 cell)
{
    uint2 offset = Grid.z / 2;
#ifndef VOLUME
    if (Grid.z == 2)
        offset = halfResolutionTap(cell);
#endif
    return min(float2(cell * Grid.z + offset) + .5, Viewport.zw - .5);
}

// Quadratic B-spline at the actual displacement from the receiver, in cells.
float2 lightKernel(float2 delta)
{
    const float2 d = abs(delta);
    const float2 edge = max(0, 1.5 - d);
    return select(d < .5, .75 - d * d, .5 * edge * edge);
}

// Receiver of a previous lattice cell in world space.
float3 previousReceiver(int2 cell, float depth)
{
    const float2 ndc = samplePixel(uint2(cell)) / Viewport.zw * float2(2, -2) + float2(-1, 1);
    const float3 view = float3((ndc - OldLens.zw) / OldLens.xy, 1) * depth;
    return mul((float3x3)OldView, view - OldView[3].xyz);
}

float2 fold(float2 v)
{
    return (1 - abs(v.yx)) * select(v.xy >= 0, 1., -1.);
}

float2 packNormal(float3 normal)
{
    normal /= max(dot(abs(normal), 1.), .00001);
    return normal.z >= 0 ? normal.xy : fold(normal.xy);
}

float3 unpackNormal(float2 xy)
{
    float3 normal = float3(xy, 1 - dot(abs(xy), 1.));
    if (normal.z < 0)
        normal.xy = fold(xy);
    return normalize(normal);
}

float brightness(float3 rgb)
{
    return dot(rgb, float3(.2126, .7152, .0722));
}

// The title stores colour textures in display space. Approximate its transfer
// with gamma two. The equivalent display-space gain for linear irradiance E
// is sqrt(E), independent of albedo. The blend computes 2 * src * dst.
float4 diffuseGain(float3 irradiance)
{
    return float4(.5 * sqrt(clamp(irradiance, 0., 4.)), 1);
}

// Overcast sky distribution. Its cosine-weighted integral over the upper
// hemisphere divided by pi is Ambient. The solar disk is sampled separately.
float3 skyRadiance(float3 direction)
{
    return direction.y > 0 ? Ambient.rgb * ((3. / 7.) * (1 + 2 * direction.y)) : 0;
}

// Normalized Henyey-Greenstein phase function. Both directions point
// away from the camera side of their respective segments.
float phaseFunction(float cosine)
{
    const float g = Air.w;
    const float d = max(.01, 1 + g * g - 2 * g * clamp(cosine, -1., 1.));
    return (1 - g * g) * (.25 / 3.14159265) * rsqrt(d) / d;
}
