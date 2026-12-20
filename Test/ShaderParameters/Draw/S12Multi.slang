struct S12MultiRoot { Texture2D<float4> first; Texture2D<float4> tex[3][4]; Texture2D<float4> last; SamplerState samp; };
ParameterBlock<S12MultiRoot> scene;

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
    if (x == 0) return scene.first.SampleLevel(scene.samp, uv, 0);
    if (x == 1) return scene.tex[0][0].SampleLevel(scene.samp, uv, 0);
    if (x == 2) return scene.tex[0][1].SampleLevel(scene.samp, uv, 0);
    if (x == 3) return scene.tex[0][2].SampleLevel(scene.samp, uv, 0);
    if (x == 4) return scene.tex[0][3].SampleLevel(scene.samp, uv, 0);
    if (x == 5) return scene.tex[1][0].SampleLevel(scene.samp, uv, 0);
    if (x == 6) return scene.tex[1][1].SampleLevel(scene.samp, uv, 0);
    if (x == 7) return scene.tex[1][2].SampleLevel(scene.samp, uv, 0);
    if (x == 8) return scene.tex[1][3].SampleLevel(scene.samp, uv, 0);
    if (x == 9) return scene.tex[2][0].SampleLevel(scene.samp, uv, 0);
    if (x == 10) return scene.tex[2][1].SampleLevel(scene.samp, uv, 0);
    if (x == 11) return scene.tex[2][2].SampleLevel(scene.samp, uv, 0);
    if (x == 12) return scene.tex[2][3].SampleLevel(scene.samp, uv, 0);
    return scene.last.SampleLevel(scene.samp, uv, 0);
}
