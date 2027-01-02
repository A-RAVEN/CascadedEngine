// Lightweight half-resolution bloom extract + separable 9-tap Gaussian blur (RENDER-03 D3).
// mode: 0 = soft-knee bright extract (ignores hdr.a <= 0.5 untouched background),
//       1 = horizontal blur, 2 = vertical blur.
struct BloomConfig
{
    float4 params;     // x: threshold, y: softKnee, z: mode (0/1/2), w: reserved
    float4 texelSize;  // x: 1/width, y: 1/height, z/w: reserved
};

struct BloomParameters
{
    StructuredBuffer<BloomConfig> config;
    Texture2D<float4> srcTex;
    SamplerState linearSampler;
};
ParameterBlock<BloomParameters> bloomParams;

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
    BloomConfig cfg = bloomParams.config[0];
    float mode = cfg.params.z;

    if (mode < 0.5)
    {
        // Bright extract with 4-tap box downsample to prevent single-pixel sparkle.
        float2 halfTexel = cfg.texelSize.xy * 0.5;
        float4 s0 = bloomParams.srcTex.SampleLevel(bloomParams.linearSampler, v.uv + float2(-halfTexel.x, -halfTexel.y), 0.0);
        float4 s1 = bloomParams.srcTex.SampleLevel(bloomParams.linearSampler, v.uv + float2( halfTexel.x, -halfTexel.y), 0.0);
        float4 s2 = bloomParams.srcTex.SampleLevel(bloomParams.linearSampler, v.uv + float2(-halfTexel.x,  halfTexel.y), 0.0);
        float4 s3 = bloomParams.srcTex.SampleLevel(bloomParams.linearSampler, v.uv + float2( halfTexel.x,  halfTexel.y), 0.0);

        float3 c0 = s0.a > 0.5 ? s0.rgb : float3(0.0, 0.0, 0.0);
        float3 c1 = s1.a > 0.5 ? s1.rgb : float3(0.0, 0.0, 0.0);
        float3 c2 = s2.a > 0.5 ? s2.rgb : float3(0.0, 0.0, 0.0);
        float3 c3 = s3.a > 0.5 ? s3.rgb : float3(0.0, 0.0, 0.0);
        float3 color = (c0 + c1 + c2 + c3) * 0.25;

        float brightness = max(color.r, max(color.g, color.b));
        float threshold = max(cfg.params.x, 0.0);
        float knee = max(cfg.params.y, 1e-4);
        float soft = clamp(brightness - threshold + knee, 0.0, 2.0 * knee);
        soft = (soft * soft) / (4.0 * knee + 1e-5);
        float contrib = max(soft, brightness - threshold) / max(brightness, 1e-5);
        return float4(max(color * max(contrib, 0.0), float3(0.0, 0.0, 0.0)), 1.0);
    }

    float2 dir = mode < 1.5 ? float2(cfg.texelSize.x, 0.0) : float2(0.0, cfg.texelSize.y);
    const float w0 = 0.227027;
    const float w1 = 0.1945946;
    const float w2 = 0.1216216;
    const float w3 = 0.054054;
    const float w4 = 0.016216;

    // 1.5-texel step at half resolution yields a smooth 12-pixel full-res bloom halo via bilinear filtering.
    float3 sum = bloomParams.srcTex.SampleLevel(bloomParams.linearSampler, v.uv, 0.0).rgb * w0;
    sum += bloomParams.srcTex.SampleLevel(bloomParams.linearSampler, v.uv + dir * 1.5, 0.0).rgb * w1;
    sum += bloomParams.srcTex.SampleLevel(bloomParams.linearSampler, v.uv - dir * 1.5, 0.0).rgb * w1;
    sum += bloomParams.srcTex.SampleLevel(bloomParams.linearSampler, v.uv + dir * 3.0, 0.0).rgb * w2;
    sum += bloomParams.srcTex.SampleLevel(bloomParams.linearSampler, v.uv - dir * 3.0, 0.0).rgb * w2;
    sum += bloomParams.srcTex.SampleLevel(bloomParams.linearSampler, v.uv + dir * 4.5, 0.0).rgb * w3;
    sum += bloomParams.srcTex.SampleLevel(bloomParams.linearSampler, v.uv - dir * 4.5, 0.0).rgb * w3;
    sum += bloomParams.srcTex.SampleLevel(bloomParams.linearSampler, v.uv + dir * 6.0, 0.0).rgb * w4;
    sum += bloomParams.srcTex.SampleLevel(bloomParams.linearSampler, v.uv - dir * 6.0, 0.0).rgb * w4;
    return float4(max(sum, float3(0.0, 0.0, 0.0)), 1.0);
}
