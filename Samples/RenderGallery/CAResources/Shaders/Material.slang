struct Surface
{
    float4 colorAndGloss;
    float4 scaleAndOffset;
};
struct SurfaceResources { StructuredBuffer<Surface> data; };
ParameterBlock<SurfaceResources> surface;
struct Input { float2 position : POSITION; };
struct Vertex { float4 position : SV_POSITION; float2 local : TEXCOORD0; };

[shader("vertex")]
Vertex vert(Input input)
{
    float4 place = surface.data[0].scaleAndOffset;
    Vertex v;
    v.position = float4(input.position * place.xy + place.zw, 0, 1);
    v.local = input.position;
    return v;
}

[shader("fragment")]
float4 frag(Vertex v) : SV_TARGET0
{
    // Shade a sphere analytically inside a quad. Both draws use this shader.
    float z2 = 1 - dot(v.local, v.local);
    if (z2 < 0) discard;
    float3 n = float3(v.local, sqrt(max(z2, 0)));
    float3 light = normalize(float3(-0.65, 0.8, 0.85));
    float3 halfVector = normalize(light + float3(0, 0, 1));
    float4 material = surface.data[0].colorAndGloss;
    float diffuse = saturate(dot(n, light));
    float highlight = pow(saturate(dot(n, halfVector)), lerp(8, 150, material.w));
    float rim = pow(1 - n.z, 3);
    float3 color = material.rgb * (0.12 + 0.88 * diffuse);
    color += lerp(0.05, 1.0, material.w) * highlight;
    color += float3(0.25, 0.42, 0.60) * rim;
    return float4(saturate(color), 1);
}
