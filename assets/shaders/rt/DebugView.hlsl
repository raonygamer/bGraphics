// Primary rays over the game's picture, to see the traced scene and how it lines up with the drawn one.
#include "View.hlsli"

#include "Coverage.hlsli"

RaytracingAccelerationStructure Scene : register(t0);
Texture2D<float> Depth : register(t1);
Texture2DMS<float> DepthSamples : register(t2);
#include "Mesh.hlsli"

static const uint s_Geometry = 1;

float4 vertex(uint id : SV_VertexID) : SV_Position
{
    return float4(((id << 1) & 2) * 2.0 - 1, 1 - (id & 2) * 2.0, 0, 1);
}

float4 shadeGeometry(RayDesc ray, uint unit, uint primitive)
{
    if (unit == 2)
        return float4(1, .5, .24, 1);
    if (unit > 2)
        return float4(.3, .8, .35, 1);
    const uint first = primitive * 3;
    const float3 a = vertexAt(unit, first);
    const float3 b = vertexAt(unit, first + 1);
    const float3 c = vertexAt(unit, first + 2);
    float3 normal = normalize(cross(b - a, c - a));
    if (dot(normal, ray.Direction) > 0)
        normal = -normal;
    const float light = 0.7 + 0.3 * dot(normal, normalize(float3(0.4, 0.8, 0.3))); // no face is left black
    const float3 tint = unit ? float3(1, 0.85, 0.65) : float3(0.65, 0.85, 1); // by streaming slot
    return float4((normal * 0.25 + 0.75) * tint * light, 1);
}

float4 shade(float2 pixel, float stored)
{
    RayDesc ray;
    ray.Origin = cameraPosition();
    ray.Direction = worldDirection(viewRay(pixel)); // ray distances are view depths
    ray.TMin = 0.08;
    ray.TMax = 4000;
    RayQuery<RAY_FLAG_NONE> query;
    query.TraceRayInline(Scene, RAY_FLAG_NONE, 0xFF, ray);
    while (query.Proceed())
    {
        if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && covered(query.CandidateInstanceID(), query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics()))
            query.CommitNonOpaqueTriangleHit();
    }
    const bool hit = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
    if (Options.x == s_Geometry)
        return hit ? shadeGeometry(ray, query.CommittedInstanceID(), query.CommittedPrimitiveIndex()) : float4(0.02, 0.02, 0.05, 1);
    if (stored >= DepthTerms.w)
        return 0; // sky
    if (!hit)
        return float4(0, 0.3, 1, 0.5); // blue: drawn by the game, missing from the traced scene
    const float drawn = viewDepth(stored);
    if (abs(query.CommittedRayT() - drawn) <= 0.02 + drawn * 0.005)
        return float4(0, 1, 0.2, 0.45); // green: they agree
    // red: the traced scene has something nearer; yellow: the game does, such as a character
    return query.CommittedRayT() < drawn ? float4(1, 0, 0, 0.55) : float4(1, 0.8, 0, 0.5);
}

float4 pixel(float4 position : SV_Position) : SV_Target
{
    return shade(position.xy, Depth.Load(int3(position.xy, 0)));
}

float4 pixelMultisampled(float4 position : SV_Position) : SV_Target
{
    return shade(position.xy, DepthSamples.Load(int2(position.xy), 0));
}
