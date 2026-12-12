struct Source { Texture2D<float4> image; };
ParameterBlock<Source> source;
struct Input { float2 xy : POSITION; };
[shader("vertex")]
float4 vert(Input v) : SV_POSITION { return float4(v.xy, 0, 1); }
[shader("fragment")]
float4 frag(float4 pixel : SV_POSITION) : SV_TARGET0
{
    float4 color = source.image.Load(int3(int2(pixel.xy), 0));
    return color.brga;
}
