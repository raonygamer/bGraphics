// Reconstruct the line integral, keeping rays ending at different depths
// separate. This pass never feeds the spatially filtered result into history.
#include "Lighting.hlsli"

Texture2D<float4> Guide : register(t3);
Texture2D<float4> Signal : register(t5);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Result : register(u0);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> Distant : register(u1);

// Reconstruct sky visibility and finite lamps independently so that
// the broader diffuse filter preserves the shapes of local beams.
// Guide stores weighted sky visibility, total phase weight and solar
// visibility. Signal stores integrated local radiance in linear light.
// Filter visibility before applying the path length, phase and extinction.
// Diffuse illumination varies over the hemisphere. The disk and finite
// lamps retain much narrower support. Reuse the tile across both axes.
// Keep the RGBA16F guide packed in shared memory. Even with the halo
// and both scratch arrays the workgroup uses less than 16 KiB.
groupshared uint2 s_Sky[32 * 32];
groupshared float4 s_Rows[32 * 8];
groupshared float3 s_Lamps[14 * 14];

static const float s_Hemisphere[13] = { 1, 0.98361, 0.93602, 0.86178, 0.76762, 0.66151, 0.55154, 0.44489, 0.3472, 0.26215, 0.1915, 0.13534, 0.09254 };
static const float s_Sun[6] = { 1, 0.90981, 0.68518, 0.42713, 0.22041, 0.09414 };
// A four-cell box convolved with itself. Every 4x4 stratum has equal
// weight on a continuous segment, with no phase left on the grid.
static const float s_Source[4] = { 4, 3, 2, 1 };

float4 loadSky(uint index)
{
    const uint2 packed = s_Sky[index];
    return float4(f16tof32(packed & 65535u), f16tof32(packed >> 16));
}

void accumulateSky(inout float3 total, inout float support, float4 sample, float depth, float z, uint offset)
{
    const float difference = depth - z;
    // Visibility is independent of integrated path length. Give a pair
    // of rays the same weight whichever ends first, so a few distant
    // samples through a moving canopy cannot dominate the whole filter.
    const float2 scale = .05 + max(z, depth) * float2(.32, .14);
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
    for (uint i = index; i < 32 * 32; i += 64)
    {
        const int2 cell = clamp(base + int2(i % 32, i / 32) - 12, 0, int2(Grid.xy) - 1);
        const float4 g = Guide.Load(int3(cell, 0));
        s_Sky[i] = f32tof16(g.xy) | (f32tof16(g.zw) << 16);
    }
    for (uint i = index; i < 14 * 14; i += 64)
    {
        const int2 cell = clamp(base + int2(i % 14, i / 14) - 3, 0, int2(Grid.xy) - 1);
        s_Lamps[i] = Signal.Load(int3(cell, 0)).rgb;
    }
    GroupMemoryBarrierWithGroupSync();
    for (uint row = index; row < 32 * 8; row += 64)
    {
        const int middle = (row >> 3) * 32 + (row & 7) + 12;
        const float z = loadSky(middle).w;
        float3 sum = 0;
        float support = 0;
        [unroll]
        for (int x = -12; x <= 12; ++x)
            accumulateSky(sum, support, float4(loadSky(middle + x).rgb, 1), loadSky(middle + x).w, z, abs(x));
        s_Rows[row] = float4(sum, support);
    }
    GroupMemoryBarrierWithGroupSync();
    if (any(id.xy >= Grid.xy))
        return;
    const int centre = int(index + 12 * 8);
    const int middle = (local.y + 12) * 32 + local.x + 12;
    const float depth = loadSky(middle).w;
    float3 sky = 0;
    float weight = 0;
    [unroll]
    for (int y = -12; y <= 12; ++y)
        accumulateSky(sky, weight, s_Rows[centre + y * 8], loadSky(middle + y * 32).w, depth, abs(y));
    const float scale = rcp(.05 + .06 * depth);
    const int lamp = (local.y + 3) * 14 + local.x + 3;
    float4 lamps = 0;
    [unroll]
    for (int y = -3; y <= 3; ++y)
    {
        [unroll]
        for (int x = -3; x <= 3; ++x)
        {
            const float error = (loadSky(middle + y * 32 + x).w - depth) * scale;
            const float w = s_Source[abs(x)] * s_Source[abs(y)] / (1 + error * error);
            lamps += w * float4(s_Lamps[lamp + y * 14 + x], 1);
        }
    }
    const float3 ray = worldDirection(viewRay(samplePixel(id.xy) + VolumeProjection.xy));
    const float distance = depth * length(ray);
    const float3 direction = normalize(ray);
    const float opacity = 1 - exp(-Air.y * distance);
    const float visibleSky = sky.x / max(1e-7, sky.y);
    const float visibleSun = sky.z / weight;
    const float3 dome = Ambient.rgb * (skyIntegral(direction.y) * visibleSky);
    const float3 disk = Tint.rgb * (3.14159325 * Tint.w * phaseFunction(dot(direction, Sun.xyz)) * visibleSun);
    // Keep the distant source per unit opacity. A leaf can end the cell
    // ray much earlier than a neighbouring pixel looking through the canopy.
    const float3 source = (dome + disk) * (Air.x / max(Air.y, 1e-8));
    Distant[id.xy] = float4(source, depth);
    Result[id.xy] = float4(lamps.rgb / lamps.w + opacity * source, opacity);
}
