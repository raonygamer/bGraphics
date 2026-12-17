#pragma once

struct Emitter
{
    float4 position;
    float4 colour;
    float4 cone;
    float4 shape;
#ifdef LIGHTING
    float4 tubes;
    float4 axis;   // Unit tube axis and half length.
    float3 across; // From one tube towards the other.
    float4 edges; // Opening of a covered pair: across and along, either way from its centre.
    float radius;
    float rim;  // Tube axes to the opening, or zero.
    float open; // Share of the tube between the bars.
#endif
};

// Unfold the octahedron written by scene::Cover::Pack.
float3 unpackAxis(uint packed)
{
    const float2 p = float2(packed & 0xffff, packed >> 16) / 16000 - 1;
    float3 axis = float3(p, 1 - abs(p.x) - abs(p.y));
    const float fold = max(0, -axis.z);
    axis.xy -= fold * (step(0, p) * 2 - 1);
    return normalize(axis);
}

#ifdef LIGHTING
ByteAddressBuffer emitters : register(t14);
#else
ByteAddressBuffer emitters : register(t4);
#endif

// A branch stores its world bounds and a negative record count. Skip the
// entire subtree on a miss. Live sources follow the tree as ordinary leaves.
bool nextEmitter(inout uint cursor, uint count, float3 low, float3 high, out Emitter source)
{
    source = (Emitter)0;
    while (cursor < count)
    {
        uint offset = cursor * 64;
        float4 position = asfloat(emitters.Load4(offset));
        float4 colour = asfloat(emitters.Load4(offset + 16));
        if (position.w < 0)
        {
            bool skip = any(low > colour.xyz) || any(high < position.xyz);
            cursor += skip ? uint(-position.w) : 1;
            continue;
        }
        ++cursor;
        float3 delta = clamp(position.xyz, low, high) - position.xyz;
        if (dot(delta, delta) >= position.w * position.w)
            continue;
        source.position = position;
        source.colour = colour;
        const uint4 cone = emitters.Load4(offset + 32);
        source.cone = asfloat(cone);
        const bool covered = colour.w < 0 && (cone.w >> 31);
        if (covered)
            source.cone = float4(unpackAxis(cone.x), ((cone.w >> 24) & 0x7f) / 126.);
        source.shape = asfloat(emitters.Load4(offset + 48));
#ifdef LIGHTING
        source.tubes = source.edges = source.axis = 0;
        source.across = 0;
        source.rim = 0;
        source.open = 1;
        source.radius = source.cone.w <= -1 ? colour.w : 0;
#endif
        if (colour.w < 0 && source.cone.w > -1)
        {
            // A measured pair stores projected area in bulb units. Older
            // authored pairs without a radius already carry point intensity.
            if (source.shape.w < 0)
            {
#ifdef LIGHTING
                const float area = -source.shape.w * (3.14159265 * .08 * .08);
                source.radius = area / (8 * length(source.shape.xyz));
                source.colour.rgb *= -source.shape.w;
#endif
                source.shape.w = source.cone.w;
#ifndef LIGHTING
                source.cone.w = source.shape.w == 0 ? -1 : min(.36, source.cone.w);
#endif
            }
#ifdef LIGHTING
            // Transverse half-power angle of the reflector. Bare tubes
            // have no backing and can illuminate both sides of the frame.
            source.cone.w = source.shape.w == 0 ? -1 : 0;
            source.shape.w = -1 / log2(clamp(source.shape.w, .5, .999));
            source.tubes = float4(source.shape.xyz, -colour.w);
            source.axis.w = length(source.shape.xyz);
            source.axis.xyz = source.shape.xyz / source.axis.w;
            source.across = normalize(cross(source.cone.xyz, source.axis.xyz));
            if (covered)
            {
                // Measure from the tube axes instead of the front of the glass.
                source.position.xyz -= source.cone.xyz * (source.radius + .002);
                source.edges = float4(cone.y & 0xffff, cone.y >> 16, cone.z & 0xffff, cone.z >> 16) / 8192;
                source.rim = (cone.w & 0xffff) / 8192.;
                source.open = 1 - ((cone.w >> 16) & 0xff) / 510.;
            }
#endif
            source.shape.xyz = float3(1, 0, 5 / (position.w * position.w));
            source.colour.w = 1;
        }
        else if (source.shape.y < 0 && source.cone.w > -1)
        {
            // A measured directed lens shares the same 64-byte leaf as
            // analytic lamps. A live light never has negative attenuation.
#ifdef LIGHTING
            source.radius = -source.shape.y;
            source.colour.rgb *= source.shape.z;
            source.colour.w = source.shape.x;
            source.cone.w = 0;
            source.shape.w = 1;
#else
            source.shape.xyz = float3(1, 0, 5 / (position.w * position.w));
#endif
        }
#ifdef LIGHTING
        // The tree contains inferred and edited fixtures. Convert intensity
        // to irradiance divided by pi using inverse square falloff. Range
        // limits the query independently of power. Live lights carry their
        // own attenuation coefficients in the title's diffuse units.
        if (cursor <= Options.w)
            source.shape.xyz = float3(0, 0, 3.14159265);
#endif
        return true;
    }
    return false;
}
