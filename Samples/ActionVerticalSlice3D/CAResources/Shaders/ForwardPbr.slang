// Forward PBR shading pass (RENDER-01): Cook-Torrance GGX + Lambert diffuse, sRGB base color,
// tangent-space normal map (safe vertex-normal fallback when tangent.w == 0 / degenerate / no map),
// metallic-roughness (G=Roughness, B=Metallic), 3x3 PCF main directional shadow, hemisphere ambient,
// ACES filmic tone mapping, sRGB output and consistent AlphaTest clipping.
// RENDER-02 D2: the surface shading body lives in PbrCommon.hslang (PbrShadeSurface) and is shared
// verbatim with ForwardPbrSkinned.slang so static and skinned draws stay pixel-identical.
#include "PbrCommon.hslang"

struct PbrParameters
{
    StructuredBuffer<PbrSceneLight> sceneLight;
    StructuredBuffer<PbrObjectData> objects;
    StructuredBuffer<PbrLocalLight> localLights;
    Texture2D<float4> baseColorTex;
    Texture2D<float4> normalTex;
    Texture2D<float4> metallicRoughnessTex;
    Texture2D<float> shadowTex;
    SamplerState texSampler;
    SamplerState shadowSampler;
};
ParameterBlock<PbrParameters> pbrParams;

struct ForwardVertexInput
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv0 : TEXCOORD0;
    float4 tangent : TANGENT;
    uint instanceIndex : TEXCOORD1;
};

struct ForwardVertexOutput
{
    float4 position : SV_POSITION;
    float3 worldPos : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float2 uv0 : TEXCOORD2;
    float4 worldTangent : TEXCOORD3;
    float4 baseColorFactor : TEXCOORD4;
    float4 materialParams : TEXCOORD5;
};

[shader("vertex")]
ForwardVertexOutput vert(ForwardVertexInput v)
{
    PbrObjectData obj = pbrParams.objects[v.instanceIndex];
    PbrSceneLight light = pbrParams.sceneLight[0];
    float4 worldPos = mul(obj.model, float4(v.position, 1.0));
    float3 worldNormal = mul((float3x3)obj.normalMatrix, v.normal);
    float3 worldTangent = mul((float3x3)obj.model, v.tangent.xyz);

    ForwardVertexOutput o;
    o.position = mul(light.viewProj, worldPos);
    o.worldPos = worldPos.xyz;
    o.worldNormal = worldNormal;
    o.uv0 = v.uv0;
    o.worldTangent = float4(worldTangent, v.tangent.w);
    o.baseColorFactor = obj.baseColorFactor;
    o.materialParams = obj.materialParams;
    return o;
}

[shader("fragment")]
float4 frag(ForwardVertexOutput v, bool isFrontFace : SV_IsFrontFace) : SV_TARGET0
{
    return PbrShadeSurface(
        pbrParams.sceneLight,
        pbrParams.localLights,
        pbrParams.baseColorTex,
        pbrParams.normalTex,
        pbrParams.metallicRoughnessTex,
        pbrParams.shadowTex,
        pbrParams.texSampler,
        pbrParams.shadowSampler,
        v.worldPos,
        v.worldNormal,
        v.uv0,
        v.worldTangent,
        v.baseColorFactor,
        v.materialParams,
        isFrontFace);
}
