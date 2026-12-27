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
    float3 normal : NORMAL;
    float3 color : COLOR;
};

struct LitVertex
{
    float4 position : SV_POSITION;
    float3 worldNormal : TEXCOORD0;
    float3 baseColor : TEXCOORD1;
    float unlit : TEXCOORD2;
};

[shader("vertex")]
LitVertex vert(VertexInput vertex)
{
    SceneObject object = sceneParams.objectData[0];
    LitVertex result;
    float4 worldPos = mul(object.model, float4(vertex.position, 1.0));
    result.position = sceneParams.camera[0].WorldToClip(worldPos.xyz);
    float nLenSq = dot(vertex.normal, vertex.normal);
    if (nLenSq < 0.001)
    {
        result.worldNormal = float3(0.0, 1.0, 0.0);
        result.unlit = 1.0;
    }
    else
    {
        float3x3 m3 = float3x3(object.model[0].xyz, object.model[1].xyz, object.model[2].xyz);
        result.worldNormal = normalize(mul(m3, vertex.normal));
        result.unlit = 0.0;
    }
    result.baseColor = vertex.color * object.tint.rgb;
    return result;
}

[shader("fragment")]
float4 frag(LitVertex v) : SV_TARGET0
{
    if (v.unlit > 0.5)
    {
        return float4(v.baseColor, 1.0);
    }
    float3 n = normalize(v.worldNormal);
    float3 sunDir = normalize(float3(0.55, 0.85, 0.45));
    float ndotl = max(dot(n, sunDir), 0.0);
    float hemi = n.y * 0.5 + 0.5;
    float3 ambient = lerp(float3(0.20, 0.21, 0.23), float3(0.42, 0.48, 0.56), hemi);
    float3 lit = v.baseColor * (ambient + float3(0.78, 0.75, 0.70) * ndotl);
    return float4(saturate(lit), 1.0);
}
