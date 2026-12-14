float4 vertex(uint id : SV_VertexID) : SV_Position
{
    return float4(((id << 1) & 2) * 2.0 - 1, 1 - (id & 2) * 2.0, 0, 1);
}
