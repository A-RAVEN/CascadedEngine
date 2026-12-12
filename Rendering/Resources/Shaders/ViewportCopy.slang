struct ViewportSource { Texture2D<float4> image; };
ParameterBlock<ViewportSource> source;

[shader("vertex")]
float4 vert(float2 xy : POSITION) : SV_POSITION { return float4(xy, 0, 1); }

[shader("fragment")]
float4 frag(float4 pixel : SV_POSITION) : SV_TARGET0
{
    return source.image.Load(int3(int2(pixel.xy), 0));
}
