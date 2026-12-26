struct LifetimeImageWrite
{
    StructuredBuffer<uint> token;
    uint width;
    uint ordinal;
};
ParameterBlock<LifetimeImageWrite> imageWrite;

struct LifetimeVertex
{
    float3 position : POSITION;
};

[shader("vertex")]
float4 vert(LifetimeVertex vertex) : SV_POSITION
{
    return float4(vertex.position, 1);
}

[shader("fragment")]
float4 frag(float4 position : SV_POSITION) : SV_TARGET0
{
    uint2 id = uint2(position.xy);
    uint base = imageWrite.token[0] + imageWrite.ordinal;
    uint word = (base + id.y * imageWrite.width + id.x) & 0x00ffffffu;
    return float4(base, id.x, id.y, word);
}
