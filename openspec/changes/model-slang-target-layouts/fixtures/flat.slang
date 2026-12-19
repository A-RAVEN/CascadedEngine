struct Root { Texture2D<float4> first; Texture2D<float4> tex[12]; Texture2D<float4> last; SamplerState samp; };
ParameterBlock<Root> scene;
[shader("fragment")]
float4 frag(float2 uv : TEXCOORD0) : SV_Target {
    return scene.first.Sample(scene.samp,uv) + scene.tex[9].Sample(scene.samp,uv)
         + scene.tex[3].Sample(scene.samp,uv) + scene.last.Sample(scene.samp,uv);
}
