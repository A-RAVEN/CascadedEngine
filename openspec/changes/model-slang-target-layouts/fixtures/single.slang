struct Mat { float4 tint; float rough; Texture2D<float4> tex[4]; SamplerState samp; };
struct Root { float lead; Mat item; float end; };
ParameterBlock<Root> scene;
[shader("fragment")]
float4 frag(float2 uv : TEXCOORD0) : SV_Target {
    return scene.item.tex[1].Sample(scene.item.samp,uv) * scene.item.tint
         + scene.item.tex[3].Sample(scene.item.samp,uv) * scene.item.rough + scene.lead + scene.end;
}
