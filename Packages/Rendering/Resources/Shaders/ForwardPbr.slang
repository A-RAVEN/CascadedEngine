// Forward PBR shading pass (RENDER-01): Cook-Torrance GGX + Lambert diffuse, sRGB base color,
// tangent-space normal map (safe vertex-normal fallback when tangent.w == 0 / degenerate / no map),
// metallic-roughness (G=Roughness, B=Metallic), 3x3 PCF main directional shadow, hemisphere ambient,
// ACES filmic tone mapping, sRGB output and consistent AlphaTest clipping.
#include "PbrCommon.hslang"

struct PbrParameters
{
    StructuredBuffer<PbrSceneLight> sceneLight;
    StructuredBuffer<PbrObjectData> objects;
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
    PbrSceneLight light = pbrParams.sceneLight[0];

    float4 baseTexel = pbrParams.baseColorTex.SampleLevel(pbrParams.texSampler, v.uv0, 0.0);
    float alpha = baseTexel.a * v.baseColorFactor.a;
    float alphaCutoff = v.materialParams.z;
    if (alphaCutoff > 0.0 && alpha < alphaCutoff)
        discard;

    float3 albedo = PbrSrgbToLinear(baseTexel.rgb) * v.baseColorFactor.rgb;
    float metallicFactor = v.materialParams.x;
    float roughnessFactor = v.materialParams.y;
    uint flags = (uint)(v.materialParams.w + 0.5);
    bool useNormalMap = (flags & 1u) != 0u;
    bool receiveShadows = (flags & 2u) != 0u;

    float3 geomN = normalize(v.worldNormal);
    if (!isFrontFace)
        geomN = -geomN;
    float3 n = geomN;
    float3 tangentWorld = v.worldTangent.xyz;
    float tangentLenSq = dot(tangentWorld, tangentWorld);
    if (useNormalMap && abs(v.worldTangent.w) > 0.5 && tangentLenSq > 1e-8)
    {
        float3 t = tangentWorld - geomN * dot(geomN, tangentWorld);
        float tLenSq = dot(t, t);
        if (tLenSq > 1e-8)
        {
            t = t / sqrt(tLenSq);
            float3 b = cross(geomN, t) * (v.worldTangent.w < 0.0 ? -1.0 : 1.0);
            float3 nTS = pbrParams.normalTex.SampleLevel(pbrParams.texSampler, v.uv0, 0.0).xyz * 2.0 - 1.0;
            float3 mapped = t * nTS.x + b * nTS.y + geomN * nTS.z;
            float mappedLenSq = dot(mapped, mapped);
            if (mappedLenSq > 1e-8)
                n = mapped / sqrt(mappedLenSq);
        }
    }

    float4 mrTexel = pbrParams.metallicRoughnessTex.SampleLevel(pbrParams.texSampler, v.uv0, 0.0);
    float metallic = saturate(mrTexel.b * metallicFactor);
    float roughness = clamp(mrTexel.g * roughnessFactor, PBR_MIN_ROUGHNESS, 1.0);

    float3 viewDir = light.cameraPosAmbientIntensity.xyz - v.worldPos;
    float3 lightDir = -light.lightDirIntensity.xyz;
    float3 direct = PbrDirectRadiance(albedo, metallic, roughness, n, viewDir, lightDir,
        light.lightColorShadowTexel.rgb, light.lightDirIntensity.w);

    float shadow = 1.0;
    if (receiveShadows)
    {
        float shadowsEnabled = light.shadowParams.z;
        shadow = PbrShadowPcf(
            pbrParams.shadowTex,
            pbrParams.shadowSampler,
            light.lightVP,
            v.worldPos,
            geomN,
            light.shadowParams.x,
            light.ambientColorShadowDepthBias.w,
            light.lightColorShadowTexel.w,
            shadowsEnabled);
    }

    float hemi = n.y * 0.5 + 0.5;
    float3 ambientColor = light.ambientColorShadowDepthBias.rgb * light.cameraPosAmbientIntensity.w;
    float3 ambient = ambientColor * lerp(0.65, 1.0, hemi) * albedo * (1.0 - metallic * 0.5);

    float3 color = ambient + direct * shadow;
    color = PbrAcesFilm(color);
    color = PbrLinearToSrgb(color);
    return float4(saturate(color), 1.0);
}