// The first pass retains the world depth. The second sees the completed viewmodel.
Texture2D<float> Depth : register(t0);
Texture2D<float> World : register(t1);
RWTexture2D<float2> Velocity : register(u0);
RWTexture2D<float> Stored : register(u1);
cbuffer Motion : register(b0)
{
    row_major float4x4 ViewToWorld;
    row_major float4x4 WorldToPrevious;
    float4 Projection;
    float4 PreviousProjection;
    float4 Lens;
    float2 Jitter;
    uint2 Size;
};

[numthreads(8, 8, 1)]
void keep(uint3 id : SV_DispatchThreadID)
{
    uint2 dimensions;
    Depth.GetDimensions(dimensions.x, dimensions.y);
    if (all(id.xy < dimensions))
        Stored[id.xy] = Depth.Load(int3(id.xy, 0));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= Size))
        return;
    const float depth = Depth.Load(int3(id.xy, 0));
    Stored[id.xy] = depth;
    float2 motion = 0;
    if (depth == World.Load(int3(id.xy, 0)))
    {
        const float2 uv = (id.xy + 0.5 - Jitter) / Size;
        const float2 ndc = uv * float2(2, -2) + float2(-1, 1);
        const float z = Lens.y / (depth - Lens.x);
        const float3 view = float3((ndc - Projection.zw) / Projection.xy, 1) * z;
        const float4 world = mul(float4(view, 1), ViewToWorld);
        const float3 previous = mul(world, WorldToPrevious).xyz;
        if (previous.z > 0.001)
        {
            const float2 projected = previous.xy / previous.z * PreviousProjection.xy + PreviousProjection.zw;
            motion = projected * float2(0.5, -0.5) + 0.5 - uv;
        }
    }
    Velocity[id.xy] = motion;
}
