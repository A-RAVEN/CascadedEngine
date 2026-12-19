struct S8ReadRoot { Texture2D<float4> tex; SamplerState samp; };
ParameterBlock<S8ReadRoot> scene;

[shader("vertex")]
float4 vert(uint id : SV_VertexID) : SV_Position
{
    return float4(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0, 0.5, 1.0);
}

[shader("fragment")]
float4 frag(float4 pos : SV_Position) : SV_Target
{
    return scene.tex.SampleLevel(scene.samp, float2(pos.x * 0.25, 0.5), 0);
}
