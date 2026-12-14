struct Transform
{
    float4 rows[3];
};

[[vk::push_constant]] Transform light;

float4 Project(float3 position : POSITION) : SV_Position
{
    float4 vertex = float4(position, 1);
    return float4(dot(light.rows[0], vertex), -dot(light.rows[1], vertex), dot(light.rows[2], vertex), 1);
}
