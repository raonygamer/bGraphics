// Retail skinning reads four offset triplets from the same affine palette.
struct Pose
{
    float4 clip[4];
    float4 palette[132];
    float4 wind;
    float4 bend;
};

cbuffer Animation : register(b0)
{
    Pose current;
    Pose previous;
    float2 jitter;
    float2 reciprocal;
};

struct Vertex
{
    float3 position : POSITION;
    float4 weights : BLENDWEIGHT;
    int4 rows : BLENDINDICES;
};

struct Projection
{
    float4 position : SV_Position;
    float4 prior : TEXCOORD0;
};

Projection Rasterize(float4 now, float4 prior)
{
    Projection result;
    result.prior = prior;
    result.position = now;
    result.position.y *= -1;
    result.position.xy += jitter * reciprocal * 2 * now.w;
    return result;
}

float4 Project(Vertex v, Pose pose)
{
    const float4 p = float4(v.position, 1);
    float4 skinned = float4(0,0,0,1);
    [unroll] for (int row=0;row<3;++row)
    {
        float4 matrixRow = 0;
        [unroll] for (int i=0;i<4;++i)
            matrixRow += pose.palette[v.rows[i]+row] * v.weights[i];
        skinned[row] = dot(matrixRow,p);
    }
    return float4(dot(skinned,pose.clip[0]),dot(skinned,pose.clip[1]),dot(skinned,pose.clip[2]),dot(skinned,pose.clip[3]));
}

Projection Animate(Vertex v)
{
    return Rasterize(Project(v, current), Project(v, previous));
}

struct Blade
{
    float3 position : POSITION;
    int2 clump : BLENDINDICES;
    float4 colour : COLOR;
};

float4 Sway(Blade v, Pose pose)
{
    float3 p = v.position + pose.palette[v.clump.x].xyz;
    float phase = dot(p, pose.wind.xyz) + pose.wind.w;
    float4 world = float4(p + phase * (pose.bend.w - v.colour.w) * pose.bend.xyz, 1);
    return float4(dot(world,pose.clip[0]),dot(world,pose.clip[1]),dot(world,pose.clip[2]),dot(world,pose.clip[3]));
}

Projection Grass(Blade v)
{
    return Rasterize(Sway(v, current), Sway(v, previous));
}

float4 ItemPosition(float3 p, Pose pose)
{
    float4 v = float4(p,1);
    return float4(dot(v,pose.clip[0]),dot(v,pose.clip[1]),dot(v,pose.clip[2]),dot(v,pose.clip[3]));
}

Projection Rigid(float3 position : POSITION)
{
    return Rasterize(ItemPosition(position, current), ItemPosition(position, previous));
}

Texture2D<float> Depth : register(t0);

float2 Motion(Projection v) : SV_Target
{
    float z = Depth.Load(int3(v.position.xy, 0));
    // Sights can cross the near plane. Compare against the depth that
    // reached the attachment, including its clamp before storage.
    float projected = saturate(v.position.z);
    if (v.prior.w <= 0.001 || abs(z - projected) > max(5.e-7, .5*fwidth(projected)))
        discard;
    float2 uv = (v.position.xy - jitter) * reciprocal;
    return v.prior.xy/v.prior.w * float2(.5,-.5) + .5 - uv;
}
