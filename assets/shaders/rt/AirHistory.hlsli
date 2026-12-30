#pragma once

#include "Lighting.hlsli"

Texture2D<float4> Previous : register(t4); // Distant radiance per unit opacity and endpoint.
Texture2D<float4> History : register(t6); // Local lamp radiance and beam end.

/// Catmull-Rom weights for the adjacent samples of a projected ray.
/// Repeated linear interpolation would diffuse a beam on every turn.
float4 airWeights(float t)
{
    const float u = 1 - t;
    return float4(-.5 * t * u * u, 1 - t * t * (1 + 1.5 * u), 1 - u * u * (1 + 1.5 * t), -.5 * t * t * u);
}

/// Reconstruct last frame's filtered estimate, independently of the raw
/// samples used by the ray integrator. The path along an unchanged world
/// direction survives a turn. Translation changes the origin as well.
void reprojectAir(float3 ray, float depth, float opacity, float age, bool changed, inout float3 source, inout float3 local)
{
    if (!Grid.w || age < 2)
        return;
    const float3 origin = mul(float4(cameraPosition(), 1), OldView).xyz;
    const float3 endpoint = origin + mul(float4(ray, 0), OldView).xyz * depth;
    if (endpoint.z <= .01)
        return;
    // Measure translation in cells at half the segment length.
    const float travel = length(origin) * Viewport.w * abs(OldLens.y) / (Grid.z * endpoint.z);
    if (travel >= .8)
        return;
    const float2 ndc = endpoint.xy / endpoint.z * OldLens.xy + VolumeProjection.zw;
    const float2 grid = ((ndc * float2(.5, -.5) + .5) * Viewport.zw - float(Grid.z / 2) - .5) / Grid.z;
    const int2 corner = int2(floor(grid));
    if (any(corner < 1) || any(corner + 2 >= int2(Grid.xy)))
        return;

    const float4 xw = airWeights(frac(grid.x)), yw = airWeights(frac(grid.y));
    float3 sky = 0, lamp = 0;
    float3 skyLow = 65504, skyHigh = 0, lampLow = 65504, lampHigh = 0;
    float weight = 0;
    [unroll]
    for (int i = 0; i < 16; ++i)
    {
        const int x = i & 3, y = i >> 2;
        const int3 tap = int3(corner + int2(x, y) - 1, 0);
        const float4 distant = Previous.Load(tap);
        const float3 beam = History.Load(tap).rgb;
        const float error = abs(distant.w - min(endpoint.z, 100)) / (.025 + .075 * endpoint.z);
        const float agree = 1 - smoothstep(.25, 1., error);
        const float w = xw[x] * yw[y] * agree;
        sky += distant.rgb * w;
        lamp += beam * w;
        weight += w;
        // Bound the negative lobes by the four texels enclosing the
        // projected ray. Never borrow a bound across an occlusion.
        if (min(x, y) >= 1 && max(x, y) <= 2 && agree > 0)
        {
            skyLow = min(skyLow, distant.rgb);
            skyHigh = max(skyHigh, distant.rgb);
            lampLow = min(lampLow, beam);
            lampHigh = max(lampHigh, beam);
        }
    }
    if (weight < .55 || !all(isfinite(sky + lamp)))
        return;
    const float trust = (1 - smoothstep(.05, .8, travel)) * smoothstep(.55, .92, weight) * smoothstep(1, 6, age);
    // Compare changes in integrated linear radiance. A light switching
    // or a moving shadow must not wait for a settled average to decay.
    sky = clamp(sky / weight, skyLow, skyHigh);
    const float3 difference = abs((sky - source) * opacity);
    const float change = max(difference.x, max(difference.y, difference.z));
    source = lerp(source, sky, .98 * trust * (1 - smoothstep(.002, .01, change)));
    // No lamp reached this footprint. A previously lit neighbour must
    // not leave a residual along an edge as it moves out of view.
    if (!changed && any(local > 0))
    {
        lamp = clamp(lamp / weight, lampLow, lampHigh);
        const float3 delta = abs(local - lamp);
        const float peak = max(delta.x, max(delta.y, delta.z));
        local = lerp(local, lamp, .97 * trust * (1 - smoothstep(.004, .025, peak)));
    }
}
