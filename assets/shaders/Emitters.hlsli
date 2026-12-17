#pragma once

struct Emitter
{
    float4 position;
    float4 colour;
    float4 cone;
    float4 shape;
#ifdef LIGHTING
    float4 tubes;
    float radius;
#endif
};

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
        source.cone = asfloat(emitters.Load4(offset + 32));
        source.shape = asfloat(emitters.Load4(offset + 48));
#ifdef LIGHTING
        source.tubes = 0;
        source.radius = source.cone.w <= -1 ? colour.w : 0;
#endif
        if (colour.w < 0 && source.cone.w > -1)
        {
            // A measured pair stores projected area in bulb units. Older
            // authored pairs without a radius already carry point intensity.
            if (source.shape.w < 0)
            {
#ifdef LIGHTING
                // An exposed pair is measured along the cylinder axes. Recover
                // its radius from the projected area in 8 cm bulb units.
                // Enclosed pairs already lie on their emitting plane.
                if (source.cone.w == 0)
                {
                    const float area = -source.shape.w * (3.14159265 * .08 * .08);
                    source.radius = area / (8 * length(source.shape.xyz));
                }
                source.colour.rgb *= -source.shape.w;
#endif
                source.shape.w = source.cone.w;
                // Without a reflector either side of the tube may face
                // the receiver. Keep its frame to sample the two axes.
                source.cone.w = source.shape.w == 0 ? -1 : min(.36, source.cone.w);
            }
#ifdef LIGHTING
            source.tubes = float4(source.shape.xyz, -colour.w);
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
