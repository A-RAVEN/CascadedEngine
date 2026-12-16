// A small data contract spanning a nested struct, array padding and non-square matrices.
struct SamplePair
{
    float2 uv;
    float weight;
};

struct ProbeData
{
    float4x4 transform;
    float4 tint;
    float2 samples[3];
    float2x3 axes;
    SamplePair pair;
};

struct ProbeParameters
{
    StructuredBuffer<ProbeData> objects;
    Texture2D<float4> albedo;
    SamplerState linearSampler;
};

ParameterBlock<ProbeParameters> probe;

[shader("fragment")]
float4 frag(float2 uv : TEXCOORD0) : SV_Target0
{
    ProbeData data = probe.objects[0];
    float2 coord = data.samples[1] + data.pair.uv + mul(data.axes, float3(uv, 1.0));
    return probe.albedo.Sample(probe.linearSampler, coord) * data.tint * data.pair.weight;
}
