struct TypedMaterial { Texture2D<float4> albedo; };
struct TypedLight { float gain; };
struct TypedScene
{
    TypedMaterial materials[3];
    TypedLight light;
    StructuredBuffer<uint> weights;
};
ParameterBlock<TypedScene> scene;

[shader("vertex")]
float4 vert(uint id : SV_VertexID) : SV_Position
{
    return float4(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0, 0.5, 1.0);
}

[shader("fragment")]
float4 frag(float4 pos : SV_Position) : SV_Target
{
    int3 origin = int3(0, 0, 0);
    uint i = uint(pos.x);
    if (i == 0) return scene.materials[0].albedo.Load(origin);
    if (i == 1) return scene.materials[1].albedo.Load(origin);
    if (i == 2) return scene.materials[2].albedo.Load(origin);
    return float4(scene.light.gain, float(scene.weights[0]) / 255.0, 0, 1);
}
