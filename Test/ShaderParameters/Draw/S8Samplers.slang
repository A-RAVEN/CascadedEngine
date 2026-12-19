struct S8SamplersChild { Texture2D<float4> tex; SamplerState samp[3]; };
struct S8SamplersRoot
{
    Texture2D<float4> tex;
    SamplerState samp[3];
    ParameterBlock<S8SamplersChild> nested;
};
ParameterBlock<S8SamplersRoot> scene;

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
    if (x == 0) return scene.tex.SampleLevel(scene.samp[0], uv, 0);
    if (x == 1) return scene.tex.SampleLevel(scene.samp[1], uv, 0);
    if (x == 2) return scene.tex.SampleLevel(scene.samp[2], uv, 0);
    if (x == 3) return scene.nested.tex.SampleLevel(scene.nested.samp[0], uv, 0);
    if (x == 4) return scene.nested.tex.SampleLevel(scene.nested.samp[1], uv, 0);
    return scene.nested.tex.SampleLevel(scene.nested.samp[2], uv, 0);
}
