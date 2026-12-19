struct S8ResourcesMat { Texture2D<float4> tex; SamplerState samp; };
struct S8ResourcesRoot { Texture2D<float4> first; S8ResourcesMat mats[3]; Texture2D<float4> last; };
ParameterBlock<S8ResourcesRoot> scene;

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
    if (x == 0) return scene.first.SampleLevel(scene.mats[1].samp, uv, 0);
    if (x == 1) return scene.mats[0].tex.SampleLevel(scene.mats[0].samp, uv, 0);
    if (x == 2) return scene.mats[1].tex.SampleLevel(scene.mats[1].samp, uv, 0);
    if (x == 3) return scene.mats[2].tex.SampleLevel(scene.mats[2].samp, uv, 0);
    return scene.last.SampleLevel(scene.mats[1].samp, uv, 0);
}
