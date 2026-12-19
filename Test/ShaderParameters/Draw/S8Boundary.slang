struct S8BoundaryChild { float scale; Texture2D<float4> tex; SamplerState samp; };
struct S8BoundaryRoot
{
    float lead;
    S8BoundaryChild value;
    ConstantBuffer<S8BoundaryChild> cb;
    ParameterBlock<S8BoundaryChild> nested;
    float end;
};
ParameterBlock<S8BoundaryRoot> scene;

[shader("vertex")]
float4 vert(uint id : SV_VertexID) : SV_Position
{
    return float4(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0, 0.5, 1.0);
}

[shader("fragment")]
float4 frag(float4 pos : SV_Position) : SV_Target
{
    uint x = uint(pos.x);
    float2 uv = float2(1.375, 0.5);
    if (x == 0) return float4(scene.lead, 0, 0, 1);
    if (x == 1) return float4(scene.value.scale, 0, 0, 1);
    if (x == 2) return scene.value.tex.SampleLevel(scene.value.samp, uv, 0);
    if (x == 3) return float4(scene.cb.scale, 0, 0, 1);
    if (x == 4) return scene.cb.tex.SampleLevel(scene.cb.samp, uv, 0);
    if (x == 5) return float4(scene.nested.scale, 0, 0, 1);
    if (x == 6) return scene.nested.tex.SampleLevel(scene.nested.samp, uv, 0);
    return float4(scene.end, 0, 0, 1);
}
