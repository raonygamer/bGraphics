// Retail skinning reads four offset triplets from the same affine palette.
struct Pose
{
    float4 clip[4];
    float4 bones[129];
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

float4 Project(Vertex v, Pose pose)
{
    const float4 p = float4(v.position, 1);
    float4 skinned = float4(0,0,0,1);
    [unroll] for (int row=0;row<3;++row)
    {
        float4 matrixRow = 0;
        [unroll] for (int i=0;i<4;++i)
            matrixRow += pose.bones[v.rows[i]+row] * v.weights[i];
        skinned[row] = dot(matrixRow,p);
    }
    return float4(dot(skinned,pose.clip[0]),dot(skinned,pose.clip[1]),dot(skinned,pose.clip[2]),dot(skinned,pose.clip[3]));
}

Projection Animate(Vertex v)
{
    Projection result;
    result.prior = Project(v, previous);
    result.position = Project(v, current);
    result.position.y *= -1;
    result.position.xy += jitter * reciprocal * 2 * result.position.w;
    return result;
}

Texture2D<float> Depth : register(t0);

float2 Motion(Projection v) : SV_Target
{
    float z = Depth.Load(int3(v.position.xy, 0));
    if (v.prior.w <= 0.001 || abs(z - v.position.z) > max(5.e-7, .5*fwidth(v.position.z)))
        discard;
    float2 uv = (v.position.xy - jitter) * reciprocal;
    return v.prior.xy/v.prior.w * float2(.5,-.5) + .5 - uv;
}
