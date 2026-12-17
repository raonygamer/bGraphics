// Reconstruct the line integral, keeping rays ending at different depths
// separate. This pass never feeds the spatially filtered result into history.
#include "Lighting.hlsli"

Texture2D<float4> Guide : register(t3);
Texture2D<float4> Signal : register(t5);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Result : register(u0);

// Sky visibility is integrated from a small stochastic sample set. Lamps
// use deterministic quadrature and should keep their sharper silhouettes.
// Guide stores weighted sky visibility, total phase weight and solar
// visibility. Signal stores integrated local radiance in linear light.
groupshared float4 s_Sky[196];
groupshared float3 s_Lamps[196];

// Hemispherical convolution of skyRadiance with Henyey-Greenstein. The
// coefficients are (2l+1)/2 times the integral of (1+2y) P_l(y) from 0 to 1.
// The phase multiplies each Legendre band by g^l. There is no angular noise
// in the unoccluded term, even for the first frame following a camera cut.
float skyIntegral(float y)
{
    static const float coefficient[] = {
        1., 1.75, .625, -.4375, -.1875, .34375, .1015625, -.29296875,
        -.06640625, .259765625, .0478515625, -.235839844, -.036621094, .217529297,
        .029205322, -.20292664, -.024002075, .1909256, .020183563, -.18083382,
        -.017282486, .17219257, .015016794, -.16468418, -.013207078, .15808064,
        .011734277, -.1522135, -.010516569, .14695521, .0094960467, -.14220719
    };
    float last = 1, band = y;
    float scale = Air.w;
    float sum = 1 + coefficient[1] * y * scale;
    [unroll]
    for (uint i = 2; i < 32; ++i)
    {
        if (i == 8 && abs(Air.w) <= .45)
            break;
        if (i == 16 && abs(Air.w) <= .72)
            break;
        const float next = ((2 * i - 1) * y * band - (i - 1) * last) / i;
        scale *= Air.w;
        sum += coefficient[i] * next * scale;
        last = band;
        band = next;
    }
    return (3. / 7.) * max(sum, 0);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 local : SV_GroupThreadID, uint index : SV_GroupIndex)
{
    const int2 base = int2(id.xy - local.xy) - 3;
    for (uint i = index; i < 196; i += 64)
    {
        const int2 cell = clamp(base + int2(i % 14, i / 14), 0, int2(Grid.xy) - 1);
        const float4 sky = Guide.Load(int3(cell, 0));
        s_Sky[i] = sky;
        s_Lamps[i] = Signal.Load(int3(cell, 0)).rgb;
    }
    GroupMemoryBarrierWithGroupSync();
    if (any(id.xy >= Grid.xy))
        return;

    const uint start = local.y * 14 + local.x;
    const float depth = s_Sky[start + 45].w;
    const float scale = rcp(.05 + .06 * depth);
    static const float broad[7] = { 1, 4, 7, 9, 7, 4, 1 };
    static const float narrow[7] = { 0, 1, 4, 6, 4, 1, 0 };
    float4 sky = 0, lamps = 0;
    [unroll]
    for (uint y = 0; y < 7; ++y)
    {
        [unroll]
        for (uint x = 0; x < 7; ++x)
        {
            const uint i = start + y * 14 + x;
            const float4 sample = s_Sky[i];
            const float error = (sample.w - depth) * scale;
            const float w = rcp(1 + error * error);
            sky += broad[x] * broad[y] * w * float4(sample.rgb, 1);
            lamps += narrow[x] * narrow[y] * w * float4(s_Lamps[i], 1);
        }
    }
    const float3 ray = worldDirection(viewRay(samplePixel(id.xy)));
    const float distance = depth * length(ray);
    const float3 direction = normalize(ray);
    const float fraction = (1 - exp(-Air.y * distance)) * Air.x / max(Air.y, 1e-8);
    const float visibleSky = sky.x / max(1e-7, sky.y);
    const float visibleSun = sky.z / sky.w;
    const float3 dome = Ambient.rgb * (skyIntegral(direction.y) * visibleSky);
    const float3 disk = Tint.rgb * (3.14159265 * Tint.w * phaseFunction(dot(direction, Sun.xyz)) * visibleSun);
    Result[id.xy] = float4(lamps.rgb / lamps.w + fraction * (dome + disk), 1);
}
