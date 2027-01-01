// Premultiplied-alpha 2D overlay shader for Packages/RuntimeUI (RmlUi 6.0).
// Top-left pixel coordinates (0, 0) map to NDC (-1, +1) on BOTH Vulkan (negative viewport) and D3D12.

struct UiDrawData
{
    float4 screenInvAndTranslate; // (1/W, 1/H, translateX, translateY)
    float4 flags;                 // (hasTransform, 0, 0, 0)
    float4 col0;
    float4 col1;
    float4 col2;
    float4 col3;
};

struct UiParameters
{
    StructuredBuffer<UiDrawData> drawData;
    Texture2D<float4> uiTex;
    SamplerState uiSamp;
};
ParameterBlock<UiParameters> uiParams;

struct VertexInput
{
    float2 position : POSITION;
    float4 color : COLOR;
    float2 uv : TEXCOORD0;
    uint drawIndex : TEXCOORD1;
};

struct UiVertex
{
    float4 position : SV_POSITION;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
};

[shader("vertex")]
UiVertex vert(VertexInput v)
{
    UiDrawData d = uiParams.drawData[v.drawIndex];
    float2 p = v.position + d.screenInvAndTranslate.zw;
    float4 tp = float4(p.x, p.y, 0.0, 1.0);
    if (d.flags.x > 0.5)
    {
        tp = d.col0 * p.x + d.col1 * p.y + d.col3;
    }
    float w = abs(tp.w) > 1e-6 ? tp.w : 1.0;
    float px = tp.x / w;
    float py = tp.y / w;
    float ndcX = px * d.screenInvAndTranslate.x * 2.0 - 1.0;
    float ndcY = 1.0 - py * d.screenInvAndTranslate.y * 2.0;

    UiVertex o;
    o.position = float4(ndcX, ndcY, 0.0, 1.0);
    o.color = v.color;
    o.uv = v.uv;
    return o;
}

[shader("fragment")]
float4 frag(UiVertex v) : SV_TARGET0
{
    float4 texel = uiParams.uiTex.Sample(uiParams.uiSamp, v.uv);
    // Both vertex color and texture (FreeType glyph atlas / premultiplied STB image) are premultiplied RGBA.
    return texel * v.color;
}
