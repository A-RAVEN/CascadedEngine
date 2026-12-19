struct Mat { Texture2D<float4> tex; SamplerState samp; };
struct Root { Texture2D<float4> first; Mat mats[3]; Texture2D<float4> last; };
ParameterBlock<Root> scene;
[shader("fragment")]
float4 frag(float2 uv : TEXCOORD0) : SV_Target {
    return scene.first.Sample(scene.mats[1].samp,uv) + scene.mats[2].tex.Sample(scene.mats[2].samp,uv)
         + scene.mats[0].tex.Sample(scene.mats[0].samp,uv) + scene.last.Sample(scene.mats[1].samp,uv);
}
