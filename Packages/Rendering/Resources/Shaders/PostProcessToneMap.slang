// Fullscreen HDR -> LDR post-process tonemap pass (RENDER-03 D3).
// Applies exposure + optional Bloom + ACES filmic tonemap + linear->sRGB to shaded pixels (hdr.a > 0.5),
// while preserving exact legacy ClearColor (when clearMode > 0.5) or pre-existing frame.Color content
// (when ClearColorTarget == false / clearMode <= 0.5).
#include "PbrCommon.hslang"

struct ToneMapConfig
{
    float4 exposureBloomClear; // x: exposure, y: bloomIntensity, z: clearMode (1 = output clearColor on bg, 0 = discard bg), w: reserved
    float4 clearColor;         // rgb: legacy sRGB/display ClearColor, w: reserved
};

struct PostProcessParameters
{
    StructuredBuffer<ToneMapConfig> config;
    Texture2D<float4> hdrTex;
    Texture2D<float4> bloomTex;
    SamplerState linearSampler;
};
ParameterBlock<PostProcessParameters> postParams;

struct FullscreenVertexInput
{
    float2 ndc : POSITION;
    float2 uv : TEXCOORD0;
};

struct FullscreenVertexOutput
{
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};

[shader("vertex")]
FullscreenVertexOutput vert(FullscreenVertexInput v)
{
    FullscreenVertexOutput o;
    o.position = float4(v.ndc, 0.0, 1.0);
    o.uv = v.uv;
    return o;
}

[shader("fragment")]
float4 frag(FullscreenVertexOutput v) : SV_TARGET0
{
    ToneMapConfig cfg = postParams.config[0];
    float exposure = max(cfg.exposureBloomClear.x, 0.0);
    float bloomIntensity = max(cfg.exposureBloomClear.y, 0.0);
    float clearMode = cfg.exposureBloomClear.z;

    float4 hdr = postParams.hdrTex.SampleLevel(postParams.linearSampler, v.uv, 0.0);
    float3 bloom = bloomIntensity > 0.0
        ? postParams.bloomTex.SampleLevel(postParams.linearSampler, v.uv, 0.0).rgb * bloomIntensity
        : float3(0.0, 0.0, 0.0);

    if (hdr.a > 0.5)
    {
        float3 linearColor = max((hdr.rgb + bloom) * exposure, float3(0.0, 0.0, 0.0));
        float3 mapped = PbrLinearToSrgb(PbrAcesFilm(linearColor));
        return float4(saturate(mapped), 1.0);
    }

    if (clearMode <= 0.5)
    {
        // ClearColorTarget == false uses an unblended load pass: always discard untouched background pixels
        // so pre-existing frame.Color content is never overwritten with an opaque dark halo.
        discard;
    }

    float3 bg = cfg.clearColor.rgb;
    if (dot(bloom, float3(1.0, 1.0, 1.0)) > 1e-5)
    {
        float3 glow = PbrLinearToSrgb(PbrAcesFilm(bloom * exposure));
        bg = saturate(bg + glow);
    }
    return float4(saturate(bg), 1.0);
}
