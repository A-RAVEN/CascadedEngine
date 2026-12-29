struct CameraData
{
    float4x4 viewProj;
};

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
};

[shader("vertex")]
LitVertex vert(VertexInput v)
{
    SceneObject obj = sceneParams.objectData[0];
    LitVertex o;
    float4 worldPos = mul(obj.model, float4(v.position, 1.0));
    o.position = mul(sceneParams.camera[0].viewProj, worldPos);
    float3x3 rotScale = float3x3(obj.model[0].xyz, obj.model[1].xyz, obj.model[2].xyz);
    float3 wn = mul(rotScale, v.normal);
    o.worldNormal = dot(wn, wn) > 1e-6 ? normalize(wn) : float3(0.0, 1.0, 0.0);
    o.baseColor = v.color * obj.tint.rgb;
    return o;
}

[shader("fragment")]
float4 frag(LitVertex v) : SV_TARGET0
{
    float3 n = normalize(v.worldNormal);
    float3 sunDir = normalize(float3(0.55, 0.85, 0.45));
    float ndotl = max(dot(n, sunDir), 0.0);
    float hemi = n.y * 0.5 + 0.5;
    float3 ambient = lerp(float3(0.20, 0.22, 0.26), float3(0.45, 0.52, 0.62), hemi);
    float3 lit = v.baseColor * (ambient + float3(0.80, 0.76, 0.70) * ndotl);
    return float4(saturate(lit), 1.0);
}
