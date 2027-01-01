// Skinned main directional light shadow depth pass (RENDER-02 D2).
// Mirrors ShadowDepth.slang semantics for skinned casters:
//   * Opaque casters use 3 vertex streams: PositionStream (TEXCOORD0 aliased onto the same 12B
//     buffer), 24B SkinStream and DrawIndex;
//   * AlphaTest casters (AlphaCutoff > 0) use 4 vertex streams: PositionStream, ShadowUvStream,
//     24B SkinStream and DrawIndex, clipping with the exact same alpha test as PbrShadeSurface.
// A single Slang module covers both paths (the fragment never samples when alphaCutoff <= 0).
#include "PbrCommon.hslang"

struct ShadowSkinnedParameters
{
    StructuredBuffer<PbrSceneLight> sceneLight;
    StructuredBuffer<PbrSkinnedObjectData> objects;
    StructuredBuffer<float4x4> skinMatrices;
    Texture2D<float4> baseColorTex;
    SamplerState texSampler;
};
ParameterBlock<ShadowSkinnedParameters> shadowSkinnedParams;

struct ShadowSkinnedVertexInput
{
    float3 position : POSITION;
    float2 uv0 : TEXCOORD0;
    uint jointsPacked0 : BLENDINDICES0;
    uint jointsPacked1 : BLENDINDICES1;
    float4 weights : BLENDWEIGHT0;
    uint instanceIndex : TEXCOORD1;
};

struct ShadowSkinnedVertexOutput
{
    float4 position : SV_POSITION;
    float2 uv0 : TEXCOORD0;
    float4 baseColorFactor : TEXCOORD1;
    float alphaCutoff : TEXCOORD2;
};

[shader("vertex")]
ShadowSkinnedVertexOutput vert(ShadowSkinnedVertexInput v)
{
    PbrSkinnedObjectData obj = shadowSkinnedParams.objects[v.instanceIndex];
    float4x4 skinM = PbrEvaluateSkinMatrix(
        shadowSkinnedParams.skinMatrices,
        obj.skinInfo.x,
        obj.skinInfo.y,
        v.jointsPacked0,
        v.jointsPacked1,
        v.weights);
    float4 skinnedPos = mul(skinM, float4(v.position, 1.0));
    float4 worldPos = mul(obj.model, skinnedPos);

    ShadowSkinnedVertexOutput o;
    o.position = mul(shadowSkinnedParams.sceneLight[0].lightVP, worldPos);
    o.uv0 = v.uv0;
    o.baseColorFactor = obj.baseColorFactor;
    o.alphaCutoff = obj.materialParams.z;
    return o;
}

[shader("fragment")]
float4 frag(ShadowSkinnedVertexOutput v) : SV_TARGET0
{
    if (v.alphaCutoff > 0.0)
    {
        float4 texel = shadowSkinnedParams.baseColorTex.SampleLevel(shadowSkinnedParams.texSampler, v.uv0, 0.0);
        float alpha = texel.a * v.baseColorFactor.a;
        if (alpha < v.alphaCutoff)
            discard;
    }
    // Minimal single-channel E_R32_SFLOAT linear depth (NDC z in [0,1]) fallback attachment; the
    // forward pass samples the real E_D32_SFLOAT depth attachment (see ForwardPbrRenderer pass 1).
    return float4(v.position.z, 0.0, 0.0, 0.0);
}
