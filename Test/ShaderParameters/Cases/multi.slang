struct Root { Texture2D<float4> first; Texture2D<float4> tex[3][4]; Texture2D<float4> last; SamplerState samp; };
ParameterBlock<Root> scene;
[shader("fragment")]
float4 frag(float2 uv : TEXCOORD0) : SV_Target {
    return scene.first.Sample(scene.samp,uv) + scene.tex[2][1].Sample(scene.samp,uv)
         + scene.tex[0][3].Sample(scene.samp,uv) + scene.last.Sample(scene.samp,uv);
}
