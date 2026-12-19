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

[shader("vertex")]
float4 vert(uint id : SV_VertexID) : SV_Position
{
    return float4(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0, 0.5, 1.0);
}

[shader("fragment")]
float4 frag(float4 pos : SV_Position) : SV_Target
{
    uint x = uint(pos.x);
    ProbeData v = probe.objects[x < 2 ? 0 : 1];
    if ((x & 1) == 0)
        return float4(v.axes[0][2], v.axes[1][0], v.pair.weight, 1);
    return float4(v.pair.uv, v.tint.z, probe.albedo.SampleLevel(probe.linearSampler, float2(.5, .5), 0).r);
}
