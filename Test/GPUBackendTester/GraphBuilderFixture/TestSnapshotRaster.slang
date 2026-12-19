// Shared input layout with TestSnapshot.slang.
struct ManagedTint
{
    uint color;
    StructuredBuffer<uint> green;
};

struct ManagedInput { ManagedTint tint; };
ParameterBlock<ManagedInput> source;

[shader("vertex")]
float4 vert(uint id : SV_VertexID) : SV_POSITION
{
    return float4(id == 1 ? 3 : -1, id == 2 ? 3 : -1, 0.25, 1);
}

[shader("fragment")]
float4 frag() : SV_TARGET0
{
    uint color = source.tint.color;
    return float4(color & 255u, source.tint.green[0] & 255u, (color >> 16) & 255u, 255u) / 255.0;
}
