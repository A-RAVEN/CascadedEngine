struct MixedData
{
    bool enabled;
    int3 delta;
    uint mask;
    float2x3 frames[2][3];
    column_major float2x3 basis;
};

struct MixedParameters { StructuredBuffer<MixedData> items; };
ParameterBlock<MixedParameters> scene;

[shader("fragment")]
float4 frag(float2 uv : TEXCOORD0) : SV_Target
{
    MixedData item = scene.items[uint(uv.x > 0.5)];
    float3 v = float3(item.delta);
    float2 a = mul(item.frames[uint(uv.y > 0.5)][2], v);
    return float4(a + mul(item.basis, v), float(item.mask), item.enabled ? 1.0 : 0.0);
}
