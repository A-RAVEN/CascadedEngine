struct ProbeNested
{
    column_major float4x4 basis;
    float4 tint;
};

struct ProbeData
{
    float4 samples[3];
    ProbeNested nested;
};

struct ProbeParameters
{
    StructuredBuffer<ProbeData> objects;
    Texture2D<float4> albedo;
    SamplerState linearSampler;
};

ParameterBlock<ProbeParameters> probe;

[shader("fragment")]
float4 frag(float2 uv : TEXCOORD0) : SV_TARGET0
{
    ProbeData data = probe.objects[0];
    float4 input = data.samples[0] + data.samples[1] + data.samples[2] + float4(uv, 0, 1);
    float2 coord = mul(data.nested.basis, input).xy;
    return probe.albedo.Sample(probe.linearSampler, coord) * data.nested.tint;
}
