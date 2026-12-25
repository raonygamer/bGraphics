#pragma once
#include "Hit.hlsli"

// Live is the live light that lit the hit, counted from one, or zero, and
// share its part of the result.
float3 bounce(float3 origin, float3 direction, uint seed, out float distance, out float3 facing, out uint live, out float share)
{
    facing = 0;
    live = 0;
    share = 0;
    RayDesc ray = { origin, s_Share ? 0 : .002, direction, direction.y > 0 ? s_Horizon : Filter.z };
    traceSurface(ray, RAY_FLAG_NONE);
    if (s_Query.CommittedStatus() == COMMITTED_NOTHING)
    {
        distance = s_Horizon;
        return skyRadiance(direction);
    }

    distance = s_Query.CommittedRayT();
    const uint unit = streamOf(s_Query.CommittedInstanceID(), s_Query.CommittedGeometryIndex());
    const uint primitive = s_Query.CommittedPrimitiveIndex();
    float3 normal, albedo;
    material(unit, primitive, s_Query.CommittedInstanceContributionToHitGroupIndex(),
             s_Query.CommittedTriangleBarycentrics(), (float3x3)s_Query.CommittedWorldToObject3x4(),
             direction, false, normal, albedo);
    facing = normal;
    // Distant walls visible through an opening still reflect the sun.
    // Restrict the local light search to bounce reach without turning
    // off daylight on a facade as the receiver moves across that limit.
    const float3 hit = origin + direction * distance + .012 * normal;
    float3 lamp = 0, axis = 0;
    float limit = 0;
    uint drawn = 0;
    if (distance < Filter.z)
        lamp = sampledLights(hit, normal, seed, axis, limit, drawn) * (1 - smoothstep(.8 * Filter.z, Filter.z, distance));
    const float cosine = saturate(dot(normal, Sun.xyz));
    const float3 sun = Tint.w > 0 ? Tint.rgb * (cosine * Tint.w) : 0;
    // One ray tests the lamp or the sun, drawn by unshadowed brightness. The
    // weight of the draw never lifts the result above the sum of both.
    float3 incident = Ambient.rgb;
    const float lampPower = brightness(lamp), sunPower = brightness(sun);
    const float power = lampPower + sunPower;
    if (power > 0)
    {
        const bool solar = (hash(seed ^ 0x3c6ef372u) >> 8) * (1. / 16777216) * power < sunPower;
        const float3 light = (solar ? sun : lamp) * (power / max(1e-6, solar ? sunPower : lampPower));
        if (visible(hit, solar ? Sun.xyz : axis, solar ? s_Horizon : max(.003, limit)))
        {
            incident += light;
            // A record has eight bits for the place.
            if (!solar && drawn < 256)
            {
                live = drawn;
                share = drawn ? brightness(light) / brightness(incident) : 0;
            }
        }
    }
    return albedo * albedo * min(incident, 3) * exp(-Air.y * distance);
}
