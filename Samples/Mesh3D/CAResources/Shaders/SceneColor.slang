#include "CameraData.hslang"

struct SceneObject
{
    float4x4 model;
    float4 tint;
};

struct SceneParameters
{
    StructuredBuffer<CameraData> camera;
    StructuredBuffer<SceneObject> objectData;
};
ParameterBlock<SceneParameters> sceneParams;

struct VertexInput
{
    float3 position : POSITION;
    float3 color : COLOR;
};

struct ColoredVertex
{
    float4 position : SV_POSITION;
    float3 color : TEXCOORD0;
};

[shader("vertex")]
ColoredVertex vert(VertexInput vertex)
{
    SceneObject object = sceneParams.objectData[0];
    ColoredVertex result;
    result.position = sceneParams.camera[0].WorldToClip(mul(object.model, float4(vertex.position, 1)).xyz);
    result.color = vertex.color * object.tint.rgb;
    return result;
}

[shader("fragment")]
float4 frag(ColoredVertex vertex) : SV_TARGET0
{
    return float4(vertex.color, 1);
}
