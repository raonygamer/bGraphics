Texture2D<float4> Picture : register(t0);
float4 main(float4 position : SV_Position) : SV_Target
{
    return float4(Picture.Load(int3(position.xy, 0)).rgb, 1);
}
