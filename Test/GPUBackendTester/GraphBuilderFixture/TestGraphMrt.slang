struct VertexInput
{
    float3 position : POSITION;
};

[shader("vertex")]
float4 vert(VertexInput input) : SV_POSITION
{
    return float4(input.position, 1);
}

struct Targets
{
    float4 first : SV_TARGET0;
    float4 second : SV_TARGET1;
};

[shader("fragment")]
Targets frag(float4 position : SV_POSITION)
{
    Targets result;
    result.first = float4(1, 0, 0, 1);
    result.second = float4(0, 1, 0, 1);
    return result;
}
