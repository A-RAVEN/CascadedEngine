struct S8SingleMat { float4 tint; float rough; Texture2D<float4> tex[4]; SamplerState samp; };
struct S8SingleRoot { float lead; S8SingleMat item; float end; };
ParameterBlock<S8SingleRoot> scene;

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
    if (x == 1) return scene.item.tint;
    if (x == 2) return float4(scene.item.rough, 0, 0, 1);
    if (x == 3) return scene.item.tex[0].SampleLevel(scene.item.samp, uv, 0);
    if (x == 4) return scene.item.tex[1].SampleLevel(scene.item.samp, uv, 0);
    if (x == 5) return scene.item.tex[2].SampleLevel(scene.item.samp, uv, 0);
    if (x == 6) return scene.item.tex[3].SampleLevel(scene.item.samp, uv, 0);
    return float4(scene.end, 0, 0, 1);
}
