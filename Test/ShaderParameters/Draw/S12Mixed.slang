struct S12MixedMat { float4 tint; float rough; Texture2D<float4> tex[4]; SamplerState samp; };
struct S12MixedRoot { float lead; S12MixedMat mats[3]; float end; };
ParameterBlock<S12MixedRoot> scene;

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
    if (x == 1) return scene.mats[0].tint;
    if (x == 2) return float4(scene.mats[0].rough, 0, 0, 1);
    if (x == 3) return scene.mats[0].tex[0].SampleLevel(scene.mats[0].samp, uv, 0);
    if (x == 4) return scene.mats[0].tex[1].SampleLevel(scene.mats[0].samp, uv, 0);
    if (x == 5) return scene.mats[0].tex[2].SampleLevel(scene.mats[0].samp, uv, 0);
    if (x == 6) return scene.mats[0].tex[3].SampleLevel(scene.mats[0].samp, uv, 0);
    if (x == 7) return scene.mats[1].tint;
    if (x == 8) return float4(scene.mats[1].rough, 0, 0, 1);
    if (x == 9) return scene.mats[1].tex[0].SampleLevel(scene.mats[1].samp, uv, 0);
    if (x == 10) return scene.mats[1].tex[1].SampleLevel(scene.mats[1].samp, uv, 0);
    if (x == 11) return scene.mats[1].tex[2].SampleLevel(scene.mats[1].samp, uv, 0);
    if (x == 12) return scene.mats[1].tex[3].SampleLevel(scene.mats[1].samp, uv, 0);
    if (x == 13) return scene.mats[2].tint;
    if (x == 14) return float4(scene.mats[2].rough, 0, 0, 1);
    if (x == 15) return scene.mats[2].tex[0].SampleLevel(scene.mats[2].samp, uv, 0);
    if (x == 16) return scene.mats[2].tex[1].SampleLevel(scene.mats[2].samp, uv, 0);
    if (x == 17) return scene.mats[2].tex[2].SampleLevel(scene.mats[2].samp, uv, 0);
    if (x == 18) return scene.mats[2].tex[3].SampleLevel(scene.mats[2].samp, uv, 0);
    return float4(scene.end, 0, 0, 1);
}
