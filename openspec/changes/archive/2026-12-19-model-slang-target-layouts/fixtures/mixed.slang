struct Mat { float4 tint; float rough; Texture2D<float4> tex[4]; SamplerState samp; };
struct Root { float lead; Mat mats[3]; float end; };
ParameterBlock<Root> scene;
[shader("fragment")]
float4 frag(float2 uv : TEXCOORD0) : SV_Target {
    return scene.mats[2].tex[1].Sample(scene.mats[2].samp, uv) * scene.mats[2].tint
        + scene.mats[0].tex[3].Sample(scene.mats[0].samp, uv) * scene.mats[0].rough
        + scene.lead + scene.end;
}
