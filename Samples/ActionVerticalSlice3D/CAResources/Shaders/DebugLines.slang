// Lightweight 3D wireframe line shader for DebugDraw3D (ED-12).
// Consumes 28-byte DebugLineVertex (POSITION0 float3 + COLOR0 float4) with ETopology::eLineList.
struct DebugLineCamera
{
    float4x4 viewProj;
};

struct DebugLineParameters
{
    StructuredBuffer<DebugLineCamera> camera;
};
ParameterBlock<DebugLineParameters> lineParams;

struct DebugLineVertexInput
{
    float3 position : POSITION0;
    float4 color : COLOR0;
};

struct DebugLineVertexOutput
{
    float4 position : SV_POSITION;
    float4 color : COLOR0;
};

[shader("vertex")]
DebugLineVertexOutput vert(DebugLineVertexInput v)
{
    DebugLineVertexOutput o;
    o.position = mul(lineParams.camera[0].viewProj, float4(v.position, 1.0));
    o.color = v.color;
    return o;
}

[shader("fragment")]
float4 frag(DebugLineVertexOutput v) : SV_TARGET0
{
    return v.color;
}
