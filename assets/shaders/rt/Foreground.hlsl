#include "Hit.hlsli"

// The title can draw the first-person list after blurring the lit world.
// Only unlit foreground materials need a diffuse contribution at this point.
#ifdef MULTISAMPLED
float4 pixel(float4 position : SV_Position, uint index : SV_SampleIndex) : SV_Target
{
#else
float4 pixel(float4 position : SV_Position) : SV_Target
{
    const uint index = 0;
#endif
    const int2 p = int2(position.xy);
    s_Visibility = 1 | 8;
    s_PenumbraPairs = 1;
    const uint mask = Stencil.Load(int3(p, 0));
    if ((mask & 0x28u) != 0x28u)
        discard;
    const float stored = storedDepth(p, index);
    if (isSky(stored))
        discard;

    const float3 centre = viewRay(position.xy) * viewDepth(stored);
    float trust;
    const float3 normal = receiverNormal(position.xy, index, centre, trust);
    const float3 origin = cameraPosition() + worldDirection(centre) + normal * (.009 + centre.z * .0008);
    float incident = 0;
    float3 light = 0;
    if (Trace.x)
    {
        light = nearby(origin, normal);
        const float cosine = saturate(dot(normal, Sun.xyz));
        if (cosine > 0 && visible(origin, Sun.xyz, s_Horizon))
            incident = Tint.w * cosine;
    }
    return diffuseGain(Ambient.rgb + light + Tint.rgb * incident);
}
