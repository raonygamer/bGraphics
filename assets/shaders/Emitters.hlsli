#pragma once

struct Emitter
{
    float4 position;
    float4 colour;
    float4 cone;
    float4 shape;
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
        return true;
    }
    return false;
}
