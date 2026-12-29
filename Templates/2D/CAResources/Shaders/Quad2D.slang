struct VertexInput
{
    float2 position : POSITION;
    float3 color : COLOR;
};

struct VertexOutput
{
    float4 position : SV_POSITION;
    float3 color : COLOR0;
};

[shader("vertex")]
VertexOutput vert(VertexInput v)
{
    VertexOutput o;
    o.position = float4(v.position, 0.0, 1.0);
    o.color = v.color;
    return o;
}

[shader("fragment")]
float4 frag(VertexOutput v) : SV_TARGET0
{
    return float4(v.color, 1.0);
}
