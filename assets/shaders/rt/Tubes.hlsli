#pragma once

// The two tubes have equal emitting area. Integrate each segment in its
// own transverse plane. A bare cylinder presents its diameter from every
// side. A backed strip presents the projected width of its open face.
struct Tube
{
    float3 axis;
    float3 radial;
    float distance;
    float2 ends;
    float weight;
};

Tube tubeAt(float3 origin, float3 normal, Emitter source, float side)
{
    Tube segment = (Tube)0;
    const float h = length(source.tubes.xyz);
    segment.axis = source.tubes.xyz / h;
    const float3 across = normalize(cross(source.cone.xyz, segment.axis));
    const float3 delta = source.position.xyz - origin + across * (side * source.tubes.w);
    const float along = dot(delta, segment.axis);
    const float3 radial = delta - along * segment.axis;
    const float r2 = dot(radial, radial);
    const float inv = rsqrt(max(1e-10, r2));
    segment.radial = radial * inv;
    segment.distance = r2 * inv;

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

    // v = x / sqrt(r²+x²) maps the whole span to projected solid
    // angle. dv/r = r dx/(r²+x²)^(3/2). The finite tube radius limits
    // the near field, including scattering sites right up to the glass.
    const float d2 = max(1e-10, r2 + source.radius * source.radius);
    segment.ends = x * rsqrt(d2 + x * x);
    const float width = source.cone.w < 0 ? 1 : pow(saturate(-dot(segment.radial, source.cone.xyz)), source.shape.w);
    segment.weight = max(0, segment.ends.y - segment.ends.x) * width * rsqrt(d2) / (4 * h * 3.14159265);
    return segment;
}

// Map the same solid angle sample back to its actual point on the
// fitting. Stop at the visible shell when the axis is inside the mesh.
float tubeRay(Tube segment, Emitter source, float u, out float3 ray)
{
    const float v = lerp(segment.ends.x, segment.ends.y, u);
    const float x = v * sqrt((segment.distance * segment.distance + source.radius * source.radius) / max(1e-10, 1 - v * v));
    const float r = source.cone.w < 0 ? max(0, segment.distance - source.radius) : segment.distance;
    const float3 offset = segment.radial * r + segment.axis * x;
    const float distance = max(.0001, length(offset));
    ray = offset / distance;
    return distance;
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
