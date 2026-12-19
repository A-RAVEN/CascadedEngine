struct Child { float scale; Texture2D<float4> tex; SamplerState samp; };
struct Root { float lead; Child value; ConstantBuffer<Child> cb; ParameterBlock<Child> nested; float end; };
ParameterBlock<Root> scene;
[shader("fragment")]
float4 frag(float2 uv : TEXCOORD0) : SV_Target {
    return scene.value.tex.Sample(scene.value.samp,uv) * scene.value.scale
         + scene.cb.tex.Sample(scene.cb.samp,uv) * scene.cb.scale
         + scene.nested.tex.Sample(scene.nested.samp,uv) * scene.nested.scale
         + scene.lead + scene.end;
}
