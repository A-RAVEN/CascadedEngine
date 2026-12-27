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
        // Use the cofactor matrix (proportional to inverse-transpose) so non-uniformly scaled meshes keep accurate normals.
        float3 r0 = object.model[0].xyz;
        float3 r1 = object.model[1].xyz;
        float3 r2 = object.model[2].xyz;
        float3 c0 = cross(r1, r2);
        float3 c1 = cross(r2, r0);
        float3 c2 = cross(r0, r1);
        float det = dot(r0, c0);
        float3x3 normalMat = abs(det) > 1e-6 ? float3x3(c0, c1, c2) : float3x3(r0, r1, r2);
        float3 wn = mul(normalMat, vertex.normal);
        result.worldNormal = dot(wn, wn) > 1e-8 ? normalize(wn * (det < 0.0 ? -1.0 : 1.0)) : float3(0.0, 1.0, 0.0);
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
