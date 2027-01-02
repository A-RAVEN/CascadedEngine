// Skinned forward PBR shading pass (RENDER-02 D2).
// Consumes the existing 24B Mesh.SkinStream (two packed eR32_UInt joint words + float4 weights) and a
// single transposed StructuredBuffer<float4x4> skin matrix slice. Surface shading is delegated to
// PbrCommon.hslang's PbrShadeSurface so static (ForwardPbr.slang) and skinned draws share identical
// BaseColor/Normal/MetallicRoughness sampling, AlphaTest clipping, DoubleSided back-face normal flip,
// Cook-Torrance GGX lighting, 3x3 PCF main directional shadow, hemisphere ambient and ACES tone mapping.
#include "PbrCommon.hslang"

struct PbrSkinnedParameters
{
    StructuredBuffer<PbrSceneLight> sceneLight;
    StructuredBuffer<PbrSkinnedObjectData> objects;
    StructuredBuffer<float4x4> skinMatrices;
    StructuredBuffer<PbrLocalLight> localLights;
    Texture2D<float4> baseColorTex;
    Texture2D<float4> normalTex;
    Texture2D<float4> metallicRoughnessTex;
    Texture2D<float> shadowTex;
    SamplerState texSampler;
    SamplerState shadowSampler;
};
ParameterBlock<PbrSkinnedParameters> pbrSkinnedParams;

struct SkinnedForwardVertexInput
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv0 : TEXCOORD0;
    float4 tangent : TANGENT;
    uint jointsPacked0 : BLENDINDICES0;
    uint jointsPacked1 : BLENDINDICES1;
    float4 weights : BLENDWEIGHT0;
    uint instanceIndex : TEXCOORD1;
};

struct SkinnedForwardVertexOutput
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
SkinnedForwardVertexOutput vert(SkinnedForwardVertexInput v)
{
    PbrSkinnedObjectData obj = pbrSkinnedParams.objects[v.instanceIndex];
    PbrSceneLight light = pbrSkinnedParams.sceneLight[0];
    float4x4 skinM = PbrEvaluateSkinMatrix(
        pbrSkinnedParams.skinMatrices,
        obj.skinInfo.x,
        obj.skinInfo.y,
        v.jointsPacked0,
        v.jointsPacked1,
        v.weights);

    float4 skinnedPos = mul(skinM, float4(v.position, 1.0));
    float4 worldPos = mul(obj.model, skinnedPos);
    // Signed Cofactor3x3(skinM) transforms normals correctly under non-uniform and mirrored bone scaling;
    // normalize before model normalMatrix so varying per-vertex bone scales do not skew interpolation.
    float3 skinnedNormal = mul(PbrCofactor3x3((float3x3)skinM), v.normal);
    float skinnedNormalLenSq = dot(skinnedNormal, skinnedNormal);
    if (skinnedNormalLenSq > 1e-12)
        skinnedNormal *= rsqrt(skinnedNormalLenSq);
    float3 worldNormal = mul((float3x3)obj.normalMatrix, skinnedNormal);
    float3 skinnedTangent = mul((float3x3)skinM, v.tangent.xyz);
    float3 worldTangent = mul((float3x3)obj.model, skinnedTangent);

    SkinnedForwardVertexOutput o;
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
float4 frag(SkinnedForwardVertexOutput v, bool isFrontFace : SV_IsFrontFace) : SV_TARGET0
{
    return PbrShadeSurface(
        pbrSkinnedParams.sceneLight,
        pbrSkinnedParams.localLights,
        pbrSkinnedParams.baseColorTex,
        pbrSkinnedParams.normalTex,
        pbrSkinnedParams.metallicRoughnessTex,
        pbrSkinnedParams.shadowTex,
        pbrSkinnedParams.texSampler,
        pbrSkinnedParams.shadowSampler,
        v.worldPos,
        v.worldNormal,
        v.uv0,
        v.worldTangent,
        v.baseColorFactor,
        v.materialParams,
        isFrontFace);
}
