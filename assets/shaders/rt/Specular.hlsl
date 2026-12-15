#include "Hit.hlsli"

Texture2D<float4> SceneColour : register(t5);

// A hit visible from the camera can use the rendered material. Check every
// bilinear tap against the hit so silhouettes and the view model cannot bleed.
float4 projected(float3 hit, uint index)
{
    const float3 v = mul((float3x3)ViewToWorld, hit - cameraPosition());
    if (v.z <= .01)
        return 0;
    const float2 ndc = v.xy / v.z * ProjectionXY.xy + ProjectionXY.zw;
    const float2 p = (ndc * float2(.5, -.5) + .5) * Viewport.zw - .5;
    if (any(p < 0) || any(p >= Viewport.zw - 1))
        return 0;
    float4 result = 0;
    [unroll]
    for (uint i = 0; i < 4; ++i)
    {
        const int2 offset = int2(i & 1, i >> 1);
        const int2 tap = int2(p) + offset;
        const float2 w = 1 - abs(frac(p) - offset);
        const float z = storedDepth(tap, index);
        if (!isSky(z) && !(Stencil.Load(int3(tap, 0)) & 0xa0u))
        {
            const float error = abs(v.z - viewDepth(z)) / (.025 + .006 * v.z);
            result += float4(SceneColour.Load(int3(tap, 0)).rgb, 1) * (w.x * w.y * saturate(2 - error));
        }
    }
    return result * saturate(20 * (1 - max(abs(ndc.x), abs(ndc.y))));
}

float3 radiance(float3 origin, float3 direction, uint index)
{
    RayDesc ray = { origin, .002, direction, Specular.y };
    RayQuery<RAY_FLAG_NONE> query;
    query.TraceRayInline(Scene, RAY_FLAG_NONE, 0xff, ray);
    while (query.Proceed())
    {
        if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && covered(query.CandidateInstanceID(), query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics()))
            query.CommitNonOpaqueTriangleHit();
    }
    const float3 sky = Tint.rgb * Tint.w * (.15 + .45 * saturate(direction.y));
    if (query.CommittedStatus() == COMMITTED_NOTHING)
        return sky;

    const float distance = query.CommittedRayT();
    const float3 hit = origin + direction * distance;
    const float4 screen = projected(hit, index);
    float3 colour = screen.rgb;
    if (screen.a < .999)
    {
        float3 normal, albedo;
        material(query.CommittedInstanceID(), query.CommittedPrimitiveIndex(), direction, normal, albedo);
        const float3 start = hit + .012 * normal;
        float3 light = .1 + nearby(start, normal);
        const float cosine = saturate(dot(normal, Sun.xyz));
        if (cosine > 0 && visible(start, Sun.xyz, s_Horizon))
            light += Tint.rgb * (cosine * Tint.w);
        colour += (1 - screen.a) * saturate(albedo * light);
    }
    return lerp(colour, sky, smoothstep(.85, 1., distance / Specular.y));
}

#ifdef MULTISAMPLED
float4 pixel(float4 position : SV_Position, uint index : SV_SampleIndex) : SV_Target
{
#else
float4 pixel(float4 position : SV_Position) : SV_Target
{
    const uint index = 0;
#endif
    const int2 p = int2(position.xy);
    const uint mask = Stencil.Load(int3(p, 0));
    if ((mask & 0xe0u) != 0x40u)
        return 0;
    const float stored = storedDepth(p, index);
    if (isSky(stored))
        return 0;
    const float3 centre = viewRay(position.xy) * viewDepth(stored);
    float trust;
    const float3 normal = receiverNormal(position.xy, index, centre, trust);
    if (trust <= 0)
        return 0;
    const float3 offset = worldDirection(centre);
    const float3 eye = normalize(offset);
    const float3 direction = reflect(eye, normal);
    const float3 origin = cameraPosition() + offset + normal * clamp(centre.z * .0008, .008, .04);
    const float fresnel = pow(saturate(1 + dot(normal, eye)), 5);
    const bool rough = (mask & 0x10u) != 0;
    const float response = rough ? lerp(.075, .46, fresnel) : lerp(.24, .78, fresnel);
    const float weight = saturate(Specular.x * trust * response);
    return float4(radiance(origin, direction, index), weight);
}
