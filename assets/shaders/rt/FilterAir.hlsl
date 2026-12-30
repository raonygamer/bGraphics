// Reconstruct the line integral without feeding spatially filtered
// values back into the visibility samples.
#include "AirHistory.hlsli"

Texture2D<float4> Guide : register(t3);
Texture2D<float4> Signal : register(t5);
Texture2D<float2> BeamSpan : register(t7);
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
// and the lamp endpoints the workgroup uses 16,208 bytes.
groupshared uint2 s_Sky[32 * 32];
groupshared float4 s_Rows[32 * 8];
groupshared float4 s_Lamps[14 * 14];
groupshared float s_Ends[14 * 14];

static const float s_Hemisphere[13] = { 1, 0.98361, 0.93602, 0.86178, 0.76762, 0.66151, 0.55154, 0.44489, 0.3472, 0.26215, 0.1915, 0.13534, 0.09254 };
static const float s_Sun[6] = { 1, 0.90981, 0.68518, 0.42713, 0.22041, 0.09414 };
// A four-cell box convolved with itself. Every 4x4 stratum has equal
// weight on a continuous segment, with no phase left on the grid.
static const float s_Source[4] = { 4, 3, 2, 1 };
static const float3 s_Luminance = float3(.2126, .7152, .0722); ///< Linear RGB luminance weights.

float4 loadSky(uint index)
{
    const uint2 packed = s_Sky[index];
    return float4(f16tof32(packed & 65535u), f16tof32(packed >> 16));
}

/// A cell on a ledge can alternate between the receiver and a bright
/// aperture behind it. Estimate the near side's brightness from the
/// continuation of its surface, looking past a one-cell gap if necessary.
float lampReference(int middle, int lamp, float depth)
{
    const float scale = rcp(.25 + depth);
    const float centre = dot(s_Lamps[lamp].rgb, s_Luminance);
    float reference = centre;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        const int direction = (i & 1) == 0 ? 1 : -1;
        const int side = direction * (i < 2 ? 1 : 32);
        const float outer = loadSky(middle + side).w;
        const float inner = loadSky(middle - side).w;
        const float next = loadSky(middle - 2 * side).w;
        const bool second = abs(inner - depth) > .03 * depth && abs(next - depth) < abs(inner - depth);
        const float boundary = smoothstep(.025, .06, (outer - depth) * scale);
        const float match = 1 - smoothstep(.015, .06, abs((second ? next : inner) - depth) * scale);
        const int offset = direction * (i < 2 ? 1 : 14) * (second ? 2 : 1);
        const float inside = dot(s_Lamps[lamp - offset].rgb, s_Luminance);
        // At a corner one axis can still see the opening. Test each
        // axis independently. Only the range weights use this reference.
        reference = min(reference, lerp(centre, inside, boundary * match));
    }
    return reference;
}

/// Use depth and brightness together. Two paths ending on the same
/// wall can pass on different sides of a lamp's housing.
float3 filterLamps(int middle, int lamp, float depth, out bool changed)
{
    // A changed lamp (negative count) or a new ray has only one
    // visibility sample. Comparing that sample to its neighbours would
    // turn the sixteen interleaved visibility tests into sixteen edges.
    const bool accumulated = s_Lamps[lamp].w >= 2;
    const float end = s_Ends[lamp];
    const float reserve = rcp(.05 + .025 * depth);
    const float centre = dot(s_Lamps[lamp].rgb, s_Luminance);
    const float reference = lerp(lampReference(middle, lamp, depth), centre, saturate((depth - end) * reserve));
    const float scale = rcp(.05 + .06 * depth);
    float4 lamps = 0;
    changed = false;
    [unroll]
    for (int y = -3; y <= 3; ++y)
    {
        [unroll]
        for (int x = -3; x <= 3; ++x)
        {
            const int index = lamp + y * 14 + x;
            const float other = loadSky(middle + y * 32 + x).w;
            const float4 tap = s_Lamps[index];
            const float strength = dot(tap.rgb, s_Luminance);
            const float contrast = (strength - reference) / (.001 + .28 * (strength + reference));
            const float kernel = accumulated && tap.w >= 2 ? rcp(1 + contrast * contrast * contrast * contrast) : 1;
            // A leaf and the sky behind it see the same beam when both
            // segments end beyond the light. Keep all sixteen strata in
            // that case, even when only one endpoint has a long history.
            const float clear = saturate((min(depth, other) - max(end, s_Ends[index])) * reserve);
            const float error = (other - depth) * scale;
            const float w = s_Source[abs(x)] * s_Source[abs(y)] * lerp(kernel / (1 + error * error), 1., clear);
            lamps += w * float4(tap.rgb, 1);
            changed = changed || tap.w < 0;
        }
    }
    return lamps.rgb / lamps.w;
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
        s_Lamps[i] = Signal.Load(int3(cell, 0));
        s_Ends[i] = BeamSpan.Load(int3(cell, 0)).y;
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
    const int lamp = (local.y + 3) * 14 + local.x + 3;
    bool changed;
    float3 localBeam = filterLamps(middle, lamp, depth, changed);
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
    float3 source = (dome + disk) * (Air.x / max(Air.y, 1e-8));
    reprojectAir(ray, depth, opacity, abs(s_Lamps[lamp].w), changed, source, localBeam);
    Distant[id.xy] = float4(source, depth);
    // Preserve lamp radiance directly. Subtracting the sky from a rounded
    // half-float total would feed its rounding error back on every turn.
    // The resolve can identify complete segments without another texture
    // read. It needs the start of the beam only where geometry cuts it.
    Result[id.xy] = float4(localBeam, s_Ends[lamp]);
}
