// Procedural sky dome + sun disk fullscreen background pass (RENDER-03 D2).
// Rendered into the HDR RGBA16F target at z = 1.0 with ECompareOp.eLEqual and depthWriteEnable = false
// so only background pixels not covered by opaque/skinned geometry are shaded.
#include "PbrCommon.hslang"

struct SkyParameters
{
    StructuredBuffer<PbrSceneLight> sceneLight;
};
ParameterBlock<SkyParameters> skyParams;

struct SkyVertexInput
{
    float2 ndc : POSITION;
    float2 uv : TEXCOORD0;
};

struct SkyVertexOutput
{
    float4 position : SV_POSITION;
    float2 ndc : TEXCOORD0;
};

[shader("vertex")]
SkyVertexOutput vert(SkyVertexInput v)
{
    SkyVertexOutput o;
    o.position = float4(v.ndc, 1.0, 1.0);
    o.ndc = v.ndc;
    return o;
}

[shader("fragment")]
float4 frag(SkyVertexOutput v) : SV_TARGET0
{
    PbrSceneLight light = skyParams.sceneLight[0];
    float4 nearWorld = mul(light.invViewProj, float4(v.ndc, 0.0, 1.0));
    float4 farWorld = mul(light.invViewProj, float4(v.ndc, 1.0, 1.0));
    float3 nearPos = nearWorld.xyz / (abs(nearWorld.w) > 1e-6 ? nearWorld.w : 1.0);
    float3 farPos = farWorld.xyz / (abs(farWorld.w) > 1e-6 ? farWorld.w : 1.0);
    float3 rayDir = normalize(farPos - nearPos);
    float3 sky = PbrEvaluateSkyColor(rayDir, light, 1.0);
    return float4(sky, 1.0);
}
