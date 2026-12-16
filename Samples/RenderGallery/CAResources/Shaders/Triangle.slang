struct Input { float2 position : POSITION; float3 color : COLOR; };
struct Vertex { float4 position : SV_POSITION; float3 color : TEXCOORD0; };

[shader("vertex")]
Vertex vert(Input input)
{
    Vertex v;
    v.position = float4(input.position, 0, 1);
    v.color = input.color;
    return v;
}

[shader("fragment")]
float4 frag(Vertex v) : SV_TARGET0 { return float4(v.color, 1); }
