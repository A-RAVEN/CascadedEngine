struct PreparedTint
{
    float gain;
};
ParameterBlock<PreparedTint> tint;

struct VertexInput
{
    float3 position : POSITION;
    float3 color : COLOR;
};

struct Interpolants
{
    float4 position : SV_POSITION;
    float3 color : TEXCOORD0;
};

[shader("vertex")]
Interpolants vert(VertexInput input)
{
    Interpolants output;
    output.position = float4(input.position, 1);
    output.color = input.color;
    return output;
}

[shader("fragment")]
float4 frag(Interpolants input) : SV_TARGET0
{
    return float4(input.color * tint.gain, 0.5);
}
