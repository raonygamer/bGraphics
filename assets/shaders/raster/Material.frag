#version 450
layout(set=1, binding=1, std140) uniform Surface
{
    vec4 lens;
    vec4 depth;
    vec4 reflection;
    vec4 fog;
    vec4 world[3];
    vec4 waves;
    vec4 sun;
    vec4 sunlight;
    vec4 smoke;
    vec4 material;
    vec4 channels;
};
layout(set=0, binding=5) uniform sampler2D sceneDepth;
layout(location=0) out vec4 result;

#ifndef WATER
layout(location=0) in vec4 diffuse;
layout(location=4) in vec4 uv;
layout(set=0, binding=2) uniform sampler2D original;
#endif

float distanceAt(float raw)
{
    return depth.x / (raw - depth.y);
}

#ifdef TINT
void main()
{
    if (round(diffuse.a * 255.) < smoke.z) discard;
    // Amber and blue glazing get much of their tint from the sphere map.
    // Use a direction-independent colour even on the single-mip retail maps.
    vec3 tint = .25 * (textureLod(original, vec2(.25,.25), 8.).rgb +
                       textureLod(original, vec2(.75,.25), 8.).rgb +
                       textureLod(original, vec2(.25,.75), 8.).rgb +
                       textureLod(original, vec2(.75,.75), 8.).rgb);
    // Filter transmitted light without adding the luminance of the old map.
    vec3 hue = tint / max(max(tint.r, tint.g), max(tint.b, .001));
    vec3 transmission = mix(diffuse.rgb, vec3(1), tint) * hue;
    // Combine the front and back of a single-sided glazed pane. Retain
    // the authored tint and leave uncovered pixels completely clear.
    float opacity = diffuse.a * (2. - diffuse.a);
    result = vec4(.72 * transmission * opacity, opacity);
}
#elif defined(CUTOUT)
layout(location=8) in vec4 haze;
void main()
{
    vec4 base = texture(original, uv.xy / uv.w);
    float alpha = material.x != 0. ? base.a * diffuse.a : base.a;
    // Match the title's rounded byte comparison. Greater excludes the
    // reference itself, greater-or-equal includes it.
    if ((material.z != 0. && base.a == 0.) || round(alpha * 255.) < smoke.z + material.y)
        discard;
    result = vec4(mix(fog.rgb, base.rgb, clamp(haze.x + smoke.w,0.,1.)), alpha);
}
#elif defined(MODEL) || defined(SCENERY)
// Opaque BLACK material classes 0/4/7 use a vertex tint and optionally
// a sphere map. Classes 1/8 use a subtractive atlas and a separate gain.
// Preserve the fog interpolator and texture coordinates from the title.
layout(location=5) in vec4 secondary;
layout(location=8) in vec4 haze;
layout(set=0, binding=3) uniform sampler2D layer;
#ifdef SCENERY
layout(location=6) in vec4 tertiary;
layout(set=0, binding=4) uniform sampler2D environment;
#else
// Unlit sets: tangent normal in RG (green up), roughness in B, authored in A.
layout(set=0, binding=4) uniform sampler2D channelMap;
layout(location=1) out vec4 surface;

// Octahedral encoding of a unit vector, as the ray stages unpack it.
vec2 packNormal(vec3 n)
{
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    vec2 folded = (1. - abs(n.yx)) * vec2(n.x >= 0. ? 1. : -1., n.y >= 0. ? 1. : -1.);
    return n.z >= 0. ? n.xy : folded;
}

void writeChannels(vec2 coordinate, float reflectivity)
{
    float z = distanceAt(gl_FragCoord.z);
    vec2 ndc = gl_FragCoord.xy / depth.zw * vec2(2,-2) + vec2(-1,1);
    vec3 point = vec3((ndc-lens.zw)*lens.xy*z,z);
    vec3 dp1 = dFdx(point), dp2 = dFdy(point);
    vec2 du1 = dFdx(coordinate), du2 = dFdy(coordinate);
    vec3 normal = normalize(cross(dp1, dp2));
    if (dot(normal, point) > 0.) normal = -normal;
    // Cotangent frame from the screen derivatives of position and texture.
    vec3 c2 = cross(dp2, normal), c1 = cross(normal, dp1);
    vec3 tangent = c2 * du1.x + c1 * du2.x;
    vec3 bitangent = c2 * du1.y + c1 * du2.y;
    float scale = inversesqrt(max(max(dot(tangent,tangent), dot(bitangent,bitangent)), 1e-20));
    vec4 m = texture(channelMap, coordinate);
    // Prepared BC3 model maps store the two tangent axes independently in
    // alpha and green. Both layouts use blue for perceptual roughness.
    // Prepared maps reserve the high end of the reflection mask for
    // polished metal. Keep zero for missing maps and one for ordinary
    // authored surfaces. The transition follows filtered mask edges.
    float metal = 0.;
    if (channels.y != 0.)
    {
        metal = material.w != 0. ? smoothstep(.65, .85, reflectivity) : 0.;
        m = vec4(m.agb, 1. - .5 * metal);
    }
    vec2 t = m.xy * 2. - 1.;
    // Polished and painted finishes can share the same grain. Scale its
    // slope by the polished finish's squared perceptual roughness.
    t *= mix(1., m.z * m.z, metal);
    // Texture v grows downwards while the map's green points up.
    vec3 mapped = normalize(tangent * scale * t.x - bitangent * scale * t.y + normal * sqrt(max(1. - dot(t,t), 0.)));
    if (dot(mapped, point) > 0.) mapped = normal;
    surface = vec4(packNormal(mapped) * .5 + .5, m.z, m.w);
}
#endif
void main()
{
    vec4 base = texture(original, uv.xy / uv.w);
    vec3 colour = base.rgb;
#ifdef SCENERY
    // Class 8 modulates the environment twice, by vertex and texture alpha.
    float mask = diffuse.a * base.a;
    if (material.x == 0.)
    {
        vec4 atlas = texture(layer, secondary.xy / secondary.w);
        colour = max(colour - atlas.rgb, vec3(0)) * atlas.a;
    }
    if (material.y != 0.)
        colour += texture(environment, tertiary.xy / tertiary.w).rgb * mask;
#else
    float mask = base.a;
    // The shared sphere map uses base alpha as reflectivity. Some models
    // repeat the painted highlights and shadows in both colour and alpha.
    // Compress only their common contrast. Leave matte texels and independent
    // colour detail alone, without sampling across UV seams.
    if (reflection.w > 0.)
    {
        float value = dot(base.rgb, vec3(.25,.5,.25));
        float low = min(value,mask);
        float high = max(value,mask);
        float exposure = clamp(.55,low,high) - .55;
        float strength = reflection.w * smoothstep(.03,.24,low);
        colour /= 1. + strength * max(exposure,-.25);
    }
    if (material.x == 0.)
        colour *= diffuse.rgb;
    if (material.y != 0.)
        colour += texture(layer, secondary.xy / secondary.w).rgb * base.a;
#endif
    float alpha = material.z != 0. ? base.a : 1.;
    result = vec4(mix(fog.rgb, clamp(colour,0.,1.), clamp(haze.x + smoke.w,0.,1.)), material.w != 0. ? mask : alpha);
#ifndef SCENERY
    if (channels.x != 0.)
        writeChannels(uv.xy / uv.w, mask);
    else
        surface = vec4(.5, .5, 0, 0);
#endif
}
#elif defined(PARTICLE)
void main()
{
    vec4 sprite = texture(original, uv.xy / uv.w) * diffuse;
    if (round(sprite.a * 255.) <= smoke.z)
        discard;
    float coverage = smoke.y;
    if (smoke.x > 0.)
    {
        float background = distanceAt(texelFetch(sceneDepth, ivec2(gl_FragCoord.xy), 0).x);
        float gap = background - distanceAt(gl_FragCoord.z);
        if (!isnan(gap) && !isinf(gap))
            coverage *= clamp(gap / smoke.x, 0., 1.);
    }
    result = vec4(sprite.rgb, sprite.a * coverage);
}
#else
layout(set=0, binding=4) uniform sampler2D sceneColour;
#ifdef WATER
layout(location=8) in vec4 haze;

// Smooth value noise on an integer hash, exact far from the origin.
float waveNoise(vec2 p)
{
    vec2 cell = floor(p), f = p - cell;
    uvec2 q = uvec2(ivec2(cell));
    vec4 corner;
    for (int i = 0; i < 4; ++i)
    {
        uvec2 k = (q + uvec2(i & 1, i >> 1)) * uvec2(1597334673u, 3812015801u);
        corner[i] = float(((k.x ^ k.y) * 1597334673u) >> 8) * (1. / 16777216.);
    }
    vec2 u = f * f * (3. - 2. * f);
    return mix(mix(corner.x, corner.y, u.x), mix(corner.z, corner.w, u.x), u.y);
}

vec3 waveNormal(vec3 point)
{
    if (waves.y <= 0.) return vec3(0,1,0);
    vec4 eye = vec4(point,1);
    vec2 p = vec2(dot(world[0], eye), dot(world[2], eye)) / waves.z;
    vec2 dx = dFdx(p), dy = dFdy(p);
    // A slow warp, calm and rough patches and drifting headings keep the
    // sum of wave trains from repeating across the surface or in time.
    p += (vec2(waveNoise(p * .045 + vec2(0, waves.x * .004)), waveNoise(p * .045 + vec2(31.7, -waves.x * .003))) - .5) * 9.;
    float gust = .45 + .55 * waveNoise(p * .021 + vec2(waves.x * .006, 7.1));
    vec2 gradient = vec2(0);
    for (int i=0; i<8; ++i)
    {
        float angle = i * 2.39996323 + .31 + .7 * (waveNoise(vec2(i * 3.1, waves.x * .002)) - .5);
        vec2 heading = vec2(cos(angle),sin(angle));
        float frequency = .65 * pow(1.65, float(i));
        float phase = dot(p, heading) * frequency;
        float warp = sin(dot(p, vec2(-heading.y, heading.x)) * .19 + waves.x * .13 + i * 1.7);
        float footprint = frequency * max(abs(dot(dx, heading)), abs(dot(dy, heading)));
        float resolved = 1. - smoothstep(.7, 2.5, footprint);
        float amplitude = .022 * pow(.79, float(i)) * mix(1., gust, .4 + .08 * float(i));
        gradient += heading * cos(phase + warp * .9 + waves.x * sqrt(frequency) * .65 + i * 2.1) * amplitude * resolved;
    }
    gradient *= waves.y;
    return normalize(vec3(-gradient.x, 1, -gradient.y));
}
#endif

vec3 reflectScene(vec3 base, vec3 origin, vec3 direction, float strength)
{
    float stepLength = reflection.z / reflection.y;
    if (strength <= 0.) return base;
    for (int i=1; i<=int(reflection.y); ++i)
    {
        float t = float(i)*stepLength;
        vec3 q = origin + direction*t;
        if (q.z <= .01) break;
        vec2 ndc = q.xy / (lens.xy*q.z) + lens.zw;
        vec2 screen = ndc * vec2(.5,-.5) + .5;
        if (any(lessThanEqual(screen,vec2(0))) || any(greaterThanEqual(screen,vec2(1)))) break;
        ivec2 pixel = ivec2(screen * depth.zw);
        float raw = texelFetch(sceneDepth, pixel, 0).r;
        float gap = q.z - distanceAt(raw);
        if (raw < .999999 && gap > 0. && gap < max(.15, abs(direction.z)*stepLength*1.5))
        {
            vec2 edge = min(screen, 1.-screen);
            float fade = clamp(min(edge.x,edge.y)*16.,0.,1.) * (1.-t/reflection.z);
            return mix(base,texelFetch(sceneColour, pixel, 0).rgb,clamp(fade*strength,0.,1.));
        }
    }
    return base;
}

void main()
{
    float z = distanceAt(gl_FragCoord.z);
    vec2 ndc = gl_FragCoord.xy / depth.zw * vec2(2,-2) + vec2(-1,1);
    vec3 point = vec3((ndc-lens.zw)*lens.xy*z,z);
    vec3 view = normalize(point);
#ifdef WATER
    vec3 n = waveNormal(point);
    vec3 normal = normalize(world[0].xyz*n.x + world[1].xyz*n.y + world[2].xyz*n.z);
    if (dot(normal,point)>0.) normal = -normal;
    float fresnel = .02 + .98 * pow(1.-clamp(dot(-view,normal),0.,1.),5.);
    float sky = dot(fog.rgb, vec3(.2126,.7152,.0722));
    vec3 deep = vec3(.012,.028,.032)*(.35+sky*2.) + fog.rgb*.08;
    vec3 base = mix(deep, fog.rgb*(.7+.3*n.y), fresnel);
    float highlight = pow(max(0.,dot(normal,normalize(sun.xyz-view))),128.);
    float visible = clamp(haze.x,0.,1.);
    if (material.x > .5)
    {
        // The ray pass blends the reflection in by Fresnel and the visibility in alpha.
        // What remains here is the light returned from below and the sun's glint.
        vec3 below = deep + sunlight.rgb * highlight * sunlight.w * fresnel;
        result = vec4(mix(fog.rgb,below,visible),visible);
        return;
    }
    base += sunlight.rgb * highlight * sunlight.w * fresnel;
    vec3 colour = reflectScene(base, point+normal*.025, reflect(view,normal), waves.w*fresnel);
    result = vec4(mix(fog.rgb,colour,visible),1);
#else
    vec3 normal = normalize(cross(dFdx(point),dFdy(point)));
    vec3 env = texture(original,uv.xy/uv.w).rgb;
    if (round(diffuse.a * 255.) < smoke.z) discard;
    if (dot(normal,point)>0.) normal = -normal;
    vec3 base = env+diffuse.rgb*(1.-env);
    result = vec4(reflectScene(base, point+normal*.025, reflect(view,normal), reflection.x),diffuse.a);
#endif
}
#endif
