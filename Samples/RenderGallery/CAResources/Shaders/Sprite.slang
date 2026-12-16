struct SpriteResources { Texture2D<float4> image; };
ParameterBlock<SpriteResources> sprite;
struct Input { float2 position : POSITION; float2 uv : TEXCOORD0; };
struct Vertex { float4 position : SV_POSITION; float2 uv : TEXCOORD0; };

[shader("vertex")]
Vertex vert(Input input)
{
    Vertex v;
    v.position = float4(input.position, 0, 1);
    v.uv = input.uv;
    return v;
}

[shader("fragment")]
float4 frag(Vertex v) : SV_TARGET0
{
    // UV is supplied in local quad coordinates by the vertex stage.
    int2 texel = clamp(int2(v.uv * 16), int2(0), int2(15));
    return sprite.image.Load(int3(texel, 0));
}
