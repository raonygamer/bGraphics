#include "Lighting.hlsli"

Texture2D<float4> Guide : register(t3);
Texture2D<float4> Light : register(t5);
#ifdef VOLUME
Texture2D<float4> Surface : register(t6);
Texture2D<float2> BeamSpan : register(t7);
#else
// The sun's filtered visibility over its disk at each pixel, when Cells.z is set.
Texture2D<float> SunShadow : register(t6);
Texture2D<float4> Receivers : register(t7);
#endif
#ifdef WORLD_MASK
Texture2D<uint> Stencil : register(t4);
#endif

// The diagnostic modes consume the same buffers as the final composite.
static const uint s_RawShadows = 10;
static const uint s_Shadows = 11;
static const uint s_Local = 12;
static const uint s_Indirect = 13;
static const uint s_Scattering = 14;
static const uint s_Sunlight = 15;

#ifndef VOLUME
#include "Silhouette.hlsli"

#ifdef MULTISAMPLED
float tracedDepth(int2 pixel)
{
    const float stored = storedDepth(clamp(pixel, int2(Viewport.xy), int2(Viewport.xy + Viewport.zw) - 1), 0);
    return isSky(stored) ? 0 : viewDepth(stored);
}
#endif

// The sun ray of the receiver at this pixel and depth.
float pixelSun(float2 pixel, float z)
{
    int2 p = int2(pixel);
#ifdef MULTISAMPLED
    // The trace followed the first sample. Another sample across a
    // silhouette takes the neighbour on its own surface.
    float error = abs(tracedDepth(p) - z);
    const int2 centre = p;
    if (error > .01 + .01 * z)
        for (int i = 0; i < 9; ++i)
        {
            const int2 q = centre + int2(i % 3, i / 3) - 1;
            const float other = abs(tracedDepth(q) - z);
            if (other < error)
            {
                error = other;
                p = q;
            }
        }
#endif
    return 1 - SunShadow.Load(int3(p, 0));
}
#endif

float4 resolveLight(float2 pixel, float z, bool albedo, bool grass)
{
#ifndef VOLUME
    const float3 receiver = viewRay(pixel) * z;
    // A lamp can be a few centimetres below a beam. Its underside and
    // front meet the same plane tolerance but face different directions.
    // Reuse the sun ray's normal unless it hit another surface or the
    // tangents couldn't establish a reliable direction.
    const float4 surface = Cells.z ? Receivers.Load(int3(pixel, 0)) : 0;
    const bool matched = Cells.z && abs(surface.w - z) <= .005 + .001 * z;
    const bool oriented = !grass && matched && dot(surface.xyz, surface.xyz) > .9;
#endif
    float2 uv = latticePosition(pixel);
#ifdef VOLUME
    uv -= VolumeProjection.xy / Grid.z;
#else
    // Visibility rays are centred on the unjittered receiver plane.
    if (Trace.x)
        uv -= Jitter / Grid.z;
#endif
    const int2 base = int2(floor(uv + .5));
    const float2 f = uv - base;
    float4 sum = 0;
    float weight = 0;
#ifdef VOLUME
    const float attenuation = exp(-.5 * Air.y * z * length(viewRay(pixel)));
    if (Air.x <= 0)
        return Options.x == s_Scattering ? 0 : float4(0, 0, 0, attenuation);
    const float opacity = 1 - attenuation * attenuation;
    const float scale = rcp(.035 + .02 * z);
    float4 lamps = 0, complete = 0;
    float agreement = 0;
#else
    float foreground = 0;
    float shadowWeight = 0;
    float incident = 0;
    float incidentWeight = 0;
    float wideIncident = 0;
    const float traced = Cells.z ? pixelSun(pixel, z) : 0;
#endif
    [unroll]
    for (int i = 0; i < 9; ++i)
    {
        const int2 offset = int2(i % 3, i / 3) - 1;
        const int2 cell = clamp(base + offset, 0, int2(Grid.xy) - 1);
        const float4 guide = Guide.Load(int3(cell, 0));
        const float depth = guide.w;
        const float2 displacement = f - offset - sampleShift(cell);
        const float2 kernel = lightKernel(displacement);
        const float4 sample = Light.Load(int3(cell, 0));
#ifdef VOLUME
        // Integrate the sky and sun to the pixel's own endpoint. A finite
        // beam only contributes over the segment shared with the cell ray.
        const float error = (depth - z) / (.05 + .08 * z);
        const float w = kernel.x * kernel.y / (1 + error * error);
        float overlap = 1;
        [branch]
        if (sample.w > z && any(sample.rgb > 0))
        {
            const float start = BeamSpan.Load(int3(cell, 0)).x;
            overlap = saturate((z - start) / max(sample.w - start, .001));
        }
        // Sky radiance is per unit opacity. A lamp can sit behind a
        // ledge even when the two endpoints are close in view depth.
        // Keep that narrower support independent of the sky weights.
        const float gap = max(0, abs(depth - z) * scale - .5);
        const float local = rcp(1 + gap * gap * gap * gap);
        const float area = kernel.x * kernel.y;
        const float4 beam = float4(overlap * sample.rgb, 1);
        lamps += area * local * beam;
        // Spread the same finite beam across distant silhouettes. A
        // second lamp behind a ledge can illuminate only the longer ray,
        // so let taps at the pixel's depth decide whether this is safe.
        const float clear = smoothstep(0, 1, (min(depth, z) - sample.w) * scale);
        complete += area * lerp(local, 1., clear) * beam;
        agreement += area * local * clear;
        sum.rgb += w * (guide.rgb * opacity);
#else
        // Compare the receiver to the guide plane. Depth alone rejects samples
        // on a continuous slope, even when both points lie on the same face.
        const float3 delta = worldDirection(viewRay(samplePixel(cell)) * depth - receiver);
        const float3 normal = unpackNormal(guide.xy);
        const float plane = dot(normal, delta) / (.005 + .002 * z);
        const float range = max(0, abs(depth - z) / (.02 + .05 * z) - 1);
        // A clump consists of crossed blades, not a single horizontal
        // plane. Weight nearby samples within the clump by distance to
        // the blade, otherwise jitter isolates one bright tap at a time.
        const float blade = (depth - z) / (.06 + min(.55, .015 * z));
        const float support = grass ? saturate(normal.y) / (1 + blade * blade) :
                                      rcp(1 + plane * plane + range * range);
        // A nearer surface masks part of the footprint. Its missing
        // area says nothing about the illumination behind it.
        foreground += depth > 0 && depth < z ? kernel.x * kernel.y * saturate(range) : 0;
        const float facing = oriented ? saturate(4 * dot(surface.xyz, normal) - 3) : 1;
        const float w = depth > 0 ? kernel.x * kernel.y * support * support * facing : 0;
        sum.rgb += w * sample.rgb;
        // Occlusion of the sun is independent of the receiver's orientation.
        // A narrow rail can have just one match on the lighting lattice.
        const float d = (depth - z) / (.01 + .007 * z);
        // The solar disk already covers a finite area on the receiver.
        // Interpolate coverage without widening it by another whole cell.
        const float2 tent = saturate(1 - abs(displacement));
        const float area = tent.x * tent.y;
        const float sunlight = depth > 0 ? area * support * support : 0;
        const float shadow = depth > 0 ? max(sunlight, area / (1 + d * d)) : 0;
        // With filtering off the raw range is zero for a clear ray.
        const float rangeToBlocker = Trace.y ? sample.w : guide.z;
        const float blocked = Cells.z ? traced : (Sun.w > 0 ? sample.w : (rangeToBlocker > 0 ? 1 : -rangeToBlocker));
        const float loss = Trace.x ? blocked * Tint.w : 0;
        sum.w += shadow * (Options.x == s_Shadows ? 1 - blocked : 1 - .68 * loss);
        shadowWeight += shadow;
        // Unlit albedo receives the visible fraction of direct sunlight.
        if ((albedo || Options.x == s_Sunlight) && Trace.x)
        {
            const float sun = Tint.w - loss;
            const float irradiance = sun * saturate(dot(normal, Sun.xyz));
            incident += sunlight * irradiance;
            wideIncident += w * irradiance;
            incidentWeight += sunlight;
        }
#endif
        weight += w;
    }
#ifdef VOLUME
    // If a gap in the canopy misses every coarse endpoint, even the
    // closest match has tiny support. Normalize the integral by that
    // support, including light already gathered in front of the leaves.
    const float narrow = rcp(max(lamps.w, 1e-12));
    const float3 beam = lerp(lamps.rgb * narrow, complete.rgb / max(complete.w, 1e-12), smoothstep(.05, .95, agreement * narrow));
    const float3 radiance = max(0, sum.rgb / max(weight, 1e-12) + beam);
    if (Options.x == s_Scattering)
        return float4(sqrt(radiance), 0);
    // Surface shading uses a square-root transfer. Apply extinction in
    // linear light, then blend just the encoded difference so that MSAA
    // retains the destination samples on either side of a silhouette.
    const float3 transmitted = Surface.Load(int3(pixel, 0)).rgb * attenuation;
    return float4(sqrt(transmitted * transmitted + radiance) - transmitted, attenuation);
#else
    // A blade or a strip too narrow to measure both tangents may only
    // reach an outer tap. Use its visible footprint for diffuse light and
    // the sky fallback. A different MSAA surface cannot establish this.
    const bool thin = grass || (matched && !oriented);
    const float minimum = thin ? .055 : max(.055, .375 * (1 - foreground));
    const float3 lighting = sum.rgb / max(weight, minimum);
    // A pixel's own sun ray needs no support from the lattice.
    const float visibility = Cells.z ? 1 - traced * (Options.x == s_Shadows ? 1 : .68 * Tint.w) :
                                       1 - (shadowWeight - sum.w) / max(shadowWeight, .015);
    if (Options.x == s_Shadows)
        return float4(visibility.xxx, 1);
    if (Options.x == s_Local || Options.x == s_Indirect)
        return float4(lighting, 1);
    // At a silhouette only the outer kernel can reach a valid tap on
    // the receiving plane. Fill missing support there without widening
    // the filter on continuous surfaces.
    const float fill = saturate((minimum - incidentWeight) / max(weight, 1e-8));
    const float irradiance = (incident + fill * wideIncident) / max(minimum, incidentWeight + fill * weight);
    if (Options.x == s_Sunlight)
        return float4(Tint.rgb * irradiance, 1);
    // Unmodified game draws already carry their own ambient and direct
    // shading. Only the replacement materials expose the original albedo.
    if (!albedo)
        return diffuseGain(visibility * visibility + lighting);
    // Each side of a two-sided blade scatters half the intercepted flux.
    const float sun = grass ? .5 * irradiance : irradiance;
    // A cosine-weighted bounce already includes diffuse skylight. Use the
    // sky integral only for missing samples. Air extinction is applied separately.
    const float coverage = Trace.y ? saturate(weight / minimum) : 0;
    return diffuseGain(Ambient.rgb * (1 - coverage) + lighting + Tint.rgb * sun);
#endif
}

#ifdef MULTISAMPLED
float4 pixel(float4 position : SV_Position, uint index : SV_SampleIndex) : SV_Target
{
#else
float4 pixel(float4 position : SV_Position) : SV_Target
{
    const uint index = 0;
#endif
    bool albedo = false;
    bool grass = false;
#ifdef WORLD_MASK
    const uint material = Stencil.Load(int3(position.xy, 0));
#ifdef VOLUME
    // A translucent draw does not remove the air between the camera and the depth buffer.
    const uint exclude = 0x20u;
#else
    albedo = (material & 0x08u) != 0;
    grass = (material & 0x50u) == 0x10u;
    const uint exclude = albedo ? 0u : 0xa0u;
#endif
    if (material & exclude)
    {
        if (Options.x >= s_RawShadows)
            return 0;
        discard;
    }
#endif
    float stored = storedDepth(int2(position.xy), index);
#ifdef VOLUME
    return resolveLight(position.xy, min(100, isSky(stored) ? 100 : viewDepth(stored)), false, false);
#else
    if (isSky(stored))
    {
        if (Options.x >= s_RawShadows)
            return float4(0, 0, 0, 1);
        discard;
    }
    if (Options.x == s_RawShadows && Cells.z)
        return float4(SunShadow.Load(int3(position.xy, 0)).xxx, 1);
    if (Options.x == s_RawShadows)
    {
        const int2 cell = int2(position.xy) / Grid.z;
        const float4 guide = Guide.Load(int3(cell, 0));
        const float clear = guide.w <= 0 || guide.z > 0 ? 0 : 1 + guide.z;
        return float4(clear.xxx, 1);
    }
    const float z = viewDepth(stored);
    const float4 light = resolveLight(position.xy, z, albedo, grass);
#ifndef MULTISAMPLED
    int2 neighbour;
    float other;
    const float weight = silhouette(position.xy, z, neighbour, other);
    [branch]
    if (weight > 0)
        return lerp(light, resolveLight(neighbour + .5, other, albedo, grass), weight);
#endif
    return light;
#endif
}
