#pragma once

// One of the two tubes as seen by a receiver. The ends are the visible part
// of the span, clipped to the receiving hemisphere and the housing's opening,
// in v = x / sqrt(r²+x²). Equal steps in v subtend equal projected angles.
struct Tube
{
    float3 axis;
    float3 radial;
    float distance;
    float2 ends;
    float2 span;
    float gain;
    float weight;
    float outside;
    bool inside;
};

// Project the opening from the receiver onto the tube. The rim clips the
// span at both ends. Across the tube it covers a part of the diameter,
// which gives the penumbra of the long edges without any rays. The bars
// of a louvre hide the same share of the tube from everywhere in the room.
float opening(Emitter source, float2 receiver, float centre, float along, inout float2 x)
{
    const float outside = receiver.y - source.rim;
    if (source.rim <= 0 || outside <= 0)
        return 1;
    const float2 ends = (float2(-source.edges.z, source.edges.w) + along) * (receiver.y / outside);
    x = float2(max(x.x, ends.x), min(x.y, ends.y));
    const float2 edge = float2(-source.edges.x, source.edges.y) - receiver.x;
    const float2 gap = float2(1, -1) * ((centre - receiver.x) * outside - receiver.y * edge) * rsqrt(edge * edge + outside * outside);
    const float2 part = saturate(.5 + gap / (2 * source.radius));
    return source.open * saturate(part.x + part.y - 1);
}

Tube tubeAt(float3 origin, float3 normal, Emitter source, float side)
{
    Tube segment = (Tube)0;
    const float h = source.axis.w;
    segment.axis = source.axis.xyz;
    const float3 across = source.across;
    const float3 centre = source.position.xyz - origin;
    const float3 delta = centre + across * (side * source.tubes.w);
    const float along = dot(delta, segment.axis);
    const float3 radial = delta - along * segment.axis;
    const float inv = rsqrt(max(1e-10, dot(radial, radial)));
    segment.radial = radial * inv;
    segment.distance = max(source.radius, dot(radial, segment.radial));

    // Clip the emitting interval to the receiving hemisphere, including
    // the case where the middle is behind the receiver but an end is lit.
    float2 x = along + float2(-h, h);
    const float a = dot(normal, radial);
    const float b = dot(normal, segment.axis);
    if (a + along * b < -h * abs(b))
        return segment;
    if (b > 0)
        x.x = max(x.x, -a / b);
    if (b < 0)
        x.y = min(x.y, -a / b);

    const float2 receiver = -float2(dot(centre, across), dot(centre, source.cone.xyz));
    segment.outside = receiver.y - source.rim;
    // Only the sockets separate the lining of a housing from its tubes. A
    // single ray past them would leave lit specks centimetres from the glass.
    segment.inside = source.rim > 0 && segment.outside <= 0 && receiver.y > -source.rim - 2 * source.radius &&
        all(float4(receiver.x, -receiver.x, -dot(centre, segment.axis), dot(centre, segment.axis)) > -source.edges);
    // The housing is closed behind its rim. Anything else on that side,
    // the ceiling around it included, sees no part of either tube.
    if (source.rim > 0 && segment.outside <= 0 && !segment.inside)
        return segment;
    float width = opening(source, receiver, side * source.tubes.w, along, x);
    // A bare cylinder presents its diameter to every side. A strip without
    // a measured housing presents the projected width of its open face.
    if (source.rim <= 0 && source.cone.w >= 0)
        width = pow(saturate(-dot(segment.radial, source.cone.xyz)), source.shape.w);
    if (x.y <= x.x || width <= 0)
        return segment;
    // dv/r = r dx/(r²+x²)^(3/2) integrates the projected length over distance².
    segment.span = x;
    segment.ends = x * rsqrt(segment.distance * segment.distance + x * x);
    segment.gain = width / (segment.distance * 4 * h * 3.14159265);
    segment.weight = segment.gain * (segment.ends.y - segment.ends.x);
    return segment;
}

// Map a quantile of the span back to the facing side of the glass. Return
// the length of the visibility ray. It ends at the rim of a measured housing,
// since the opening already accounts for everything behind it.
float tubeRay(Tube segment, Emitter source, float u, out float3 ray)
{
    const float v = lerp(segment.ends.x, segment.ends.y, u);
    const float x = v * segment.distance * rsqrt(max(1e-10, 1 - v * v));
    const bool cylinder = source.rim > 0 || source.cone.w < 0;
    const float3 offset = segment.radial * (cylinder ? segment.distance - source.radius : segment.distance) + segment.axis * x;
    const float distance = max(.0001, length(offset));
    ray = offset / distance;
    if (source.rim > 0 && segment.outside > 0)
        return min(distance, segment.outside / max(1e-4, -dot(ray, source.cone.xyz))) - .002;
    return distance - .002;
}

// Irradiance of the visible span on a surface, with the cosine at the
// receiver integrated in closed form. Units match Tube::weight.
float tubeCosine(Tube segment, float3 normal)
{
    const float2 c = sqrt(saturate(1 - segment.ends * segment.ends));
    const float2 angle = atan2(segment.ends, c) + segment.ends * c;
    const float2 square = segment.ends * segment.ends;
    return max(0, .5 * segment.gain * (dot(normal, segment.radial) * (angle.y - angle.x) + dot(normal, segment.axis) * (square.y - square.x)));
}

float tubeRange(float3 origin, Emitter source)
{
    return 1 - smoothstep(.55, 1, length(source.position.xyz - origin) / source.position.w);
}

// Choose the shorter integration intervals near the observer's closest
// approach to the actual strip, which can be at either end of the lamp.
float tubeFocus(float3 direction, float3 perpendicular, Emitter source, inout float along)
{
    const float projection = dot(direction, source.tubes.xyz);
    const float3 span = source.tubes.xyz - projection * direction;
    const float x = clamp(-dot(perpendicular, span) / max(.000001, dot(span, span)), -1., 1.);
    along += x * projection;
    const float3 gap = perpendicular + span * x;
    return dot(gap, gap) + source.tubes.w * source.tubes.w;
}
