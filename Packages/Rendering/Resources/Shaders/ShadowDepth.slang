// Main directional light shadow depth pass (RENDER-01).
// Opaque casters only consume the 12B CAMH v2 PositionStream (TEXCOORD0 is aliased to the same
// 12B buffer so the single Slang module covers both paths; the fragment never samples when
// alphaCutoff <= 0). AlphaTest casters (AlphaCutoff > 0) additionally consume the UV attribute
// stream and BaseColorTexture and clip with the exact same alpha test as ForwardPbr.slang.
#include "PbrCommon.hslang"

struct ShadowParameters
{
    StructuredBuffer<PbrSceneLight> sceneLight;
    StructuredBuffer<PbrObjectData> objects;
    Texture2D<float4> baseColorTex;
    SamplerState texSampler;
};
ParameterBlock<ShadowParameters> shadowParams;

struct ShadowVertexInput
{
    float3 position : POSITION;
    float2 uv0 : TEXCOORD0;
    uint instanceIndex : TEXCOORD1;
};

struct ShadowVertexOutput
{
    float4 position : SV_POSITION;
    float2 uv0 : TEXCOORD0;
    float4 baseColorFactor : TEXCOORD1;
    float alphaCutoff : TEXCOORD2;
};

[shader("vertex")]
ShadowVertexOutput vert(ShadowVertexInput v)
{
    PbrObjectData obj = shadowParams.objects[v.instanceIndex];
    float4 worldPos = mul(obj.model, float4(v.position, 1.0));
    ShadowVertexOutput o;
    o.position = mul(shadowParams.sceneLight[0].lightVP, worldPos);
    o.uv0 = v.uv0;
    o.baseColorFactor = obj.baseColorFactor;
    o.alphaCutoff = obj.materialParams.z;
    return o;
}

[shader("fragment")]
float4 frag(ShadowVertexOutput v) : SV_TARGET0
{
    if (v.alphaCutoff > 0.0)
    {
        float4 texel = shadowParams.baseColorTex.SampleLevel(shadowParams.texSampler, v.uv0, 0.0);
        float alpha = texel.a * v.baseColorFactor.a;
        if (alpha < v.alphaCutoff)
            discard;
    }
    // Minimal single-channel E_R32_SFLOAT linear depth (NDC z in [0,1]) fallback attachment; the
    // forward pass still samples the real E_D32_SFLOAT depth attachment (see ForwardPbrRenderer pass 1).
    // v.position is SV_POSITION, so in the fragment stage its .z is the [0,1] depth used for depth tests.
    return float4(v.position.z, 0.0, 0.0, 0.0);
}