struct Part { float scale; Texture2D<float4> tex[3]; SamplerState samp[2]; };
struct Sheet
{
    float scale; Texture2D<float4> tex[3]; SamplerState samp[2];
    ParameterBlock<Part> section;
};
ParameterBlock<Sheet> page;
StructuredBuffer<float> extra;

[shader("vertex")]
float4 shape(uint id : SV_VertexID) : SV_Position
{
    float4 v = page.tex[2].SampleLevel(page.samp[1], float2(0.3,0.7), 0);
    return float4(v.x * page.scale, float(id), 0, 1);
}

[shader("fragment")]
float4 shade(float4 pos : SV_Position) : SV_Target
{
    float4 v = page.section.tex[2].SampleLevel(page.section.samp[1], float2(0.6,0.2), 0);
    return v * page.section.scale + extra[uint(pos.x)];
}
