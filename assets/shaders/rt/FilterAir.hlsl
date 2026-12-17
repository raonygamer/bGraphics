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
// Filter visibility before applying the path length, phase and extinction.
// Diffuse illumination varies over the hemisphere. The disk and finite
// lamps retain much narrower support. Reuse the tile across both axes.
groupshared float4 s_Sky[26 * 26];
groupshared float4 s_Rows[26 * 8];
groupshared float3 s_Lamps[12 * 12];

static const float s_Hemisphere[10] = { 1, .9756, .906, .8007, .6736, .5394, .4111, .2982, .2059, .1353 };
static const float s_Sun[6] = { 1, .8825, .6065, .32465, .1353, .04394 };
static const float s_Source[3] = { 6, 4, 1 };

void accumulateSky(inout float3 total, inout float support, float4 sample, float depth, float z, uint offset)
{
    const float difference = depth - z;
    const float2 scale = .05 + z * float2(.15, .06);
    const float2 distance = difference / scale;
    const float2 kernel = float2(s_Hemisphere[offset], offset <= 5 ? s_Sun[min(offset, 5u)] : 0);
    const float2 weight = kernel / (1 + distance * distance);
    support += weight.y * sample.w;
    total += sample.xyz * weight.xxy;
}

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
    const int2 base = int2(id.xy - local.xy);
    for (uint i = index; i < 26 * 26; i += 64)
    {
        const int2 cell = clamp(base + int2(i % 26, i / 26) - 9, 0, int2(Grid.xy) - 1);
        s_Sky[i] = Guide.Load(int3(cell, 0));
    }
    for (uint i = index; i < 12 * 12; i += 64)
    {
        const int2 cell = clamp(base + int2(i % 12, i / 12) - 2, 0, int2(Grid.xy) - 1);
        s_Lamps[i] = Signal.Load(int3(cell, 0)).rgb;
    }
    GroupMemoryBarrierWithGroupSync();
    for (uint row = index; row < 26 * 8; row += 64)
    {
        const int middle = (row >> 3) * 26 + (row & 7) + 9;
        const float z = s_Sky[middle].w;
        float3 sum = 0;
        float support = 0;
        [unroll]
        for (int x = -9; x <= 9; ++x)
            accumulateSky(sum, support, float4(s_Sky[middle + x].rgb, 1), s_Sky[middle + x].w, z, abs(x));
        s_Rows[row] = float4(sum, support);
    }
    GroupMemoryBarrierWithGroupSync();
    if (any(id.xy >= Grid.xy))
        return;
    const int centre = int(index + 9 * 8);
    const int middle = (local.y + 9) * 26 + local.x + 9;
    const float depth = s_Sky[middle].w;
    float3 sky = 0;
    float weight = 0;
    [unroll]
    for (int y = -9; y <= 9; ++y)
        accumulateSky(sky, weight, s_Rows[centre + y * 8], s_Sky[middle + y * 26].w, depth, abs(y));
    const float scale = rcp(.05 + .06 * depth);
    const int lamp = (local.y + 2) * 12 + local.x + 2;
    float4 lamps = 0;
    [unroll]
    for (int y = -2; y <= 2; ++y)
    {
        [unroll]
        for (int x = -2; x <= 2; ++x)
        {
            const float error = (s_Sky[middle + y * 26 + x].w - depth) * scale;
            const float w = s_Source[abs(x)] * s_Source[abs(y)] / (1 + error * error);
            lamps += w * float4(s_Lamps[lamp + y * 12 + x], 1);
        }
    }
    const float3 ray = worldDirection(viewRay(samplePixel(id.xy)));
    const float distance = depth * length(ray);
    const float3 direction = normalize(ray);
    const float fraction = (1 - exp(-Air.y * distance)) * Air.x / max(Air.y, 1e-8);
    const float visibleSky = sky.x / max(1e-7, sky.y);
    const float visibleSun = sky.z / weight;
    const float3 dome = Ambient.rgb * (skyIntegral(direction.y) * visibleSky);
    const float3 disk = Tint.rgb * (3.14159265 * Tint.w * phaseFunction(dot(direction, Sun.xyz)) * visibleSun);
    Result[id.xy] = float4(lamps.rgb / lamps.w + fraction * (dome + disk), 1);
}
