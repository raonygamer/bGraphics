// Camera and atmospheric parameters use view-space metres.
cbuffer Scene : register(b0)
{
    float4 proj;
    float4 zp;
    float4 vp;
    float4 opt;
    float4 fog;
    float4 fogcolor;
    float4 fxlight;
    float4 fxcolor;
    float4 fxsettings;
    float4 fxstrength;
    float4 shadowrows[6];
    float4 shadowconfig;
    float4 shadowtuning;
    float4 effectquality;
    float4 bouncedirections[16];
    float4 local_settings;
    float4 local_position[8];
    float4 local_color[8];
    float4 local_direction[8];
    float4 local_shape[8];
    float4 volume_size;
};

Texture2D<float> depth : register(t0);
#ifdef CLASSIFIED
Texture2D<uint> stencil : register(t2);
uint SceneMask(int2 p) { return stencil.Load(int3(p, 0)); }
#else
uint SceneMask(int2 p) { return 0; }
#endif
float SceneDepth(int2 p) { return depth.Load(int3(p, 0)); }
float Raw(int2 p) { return (SceneMask(p) & 0x80u) ? 1 : SceneDepth(p); }

// view space position of a pixel. proj: 1 / scale xy, centre xy; zp: z = x / (depth - y); vp: viewport in pixels
float3 View(float2 px) {
    int2 p = clamp(int2(px), int2(vp.xy), int2(vp.xy + vp.zw) - 1);
    float z = zp.x / (Raw(p) - zp.y);
    float2 ndc = (p + 0.5 - vp.xy - zp.zw) / vp.zw * float2(2, -2) + float2(-1, 1);
    return float3((ndc - proj.zw) * proj.xy * z, z);
}
// normal from the nearer neighbour each way: no bend over depth edges
float3 Normal(float2 pos, float3 c) {
    float3 l = View(pos - float2(1, 0));
    float3 r = View(pos + float2(1, 0));
    float3 u = View(pos - float2(0, 1));
    float3 d = View(pos + float2(0, 1));
    float3 dx = abs(r.z - c.z) < abs(c.z - l.z) ? r - c : c - l;
    float3 dy = abs(d.z - c.z) < abs(c.z - u.z) ? d - c : c - u;
    return normalize(cross(dx, dy));
}
