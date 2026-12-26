struct SwizzleReadData
{
    Texture2D<float4> source;
    SamplerState linearSampler;
    RWStructuredBuffer<uint> result;
    uint width;
    uint height;
};

ParameterBlock<SwizzleReadData> swizzleRead;

[shader("compute")]
[numthreads(4, 4, 1)]
void sampleSwizzle(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= swizzleRead.width || id.y >= swizzleRead.height) return;
    float2 uv = (float2(id.xy) + 0.5) / float2(swizzleRead.width, swizzleRead.height);
    float4 c = swizzleRead.source.SampleLevel(swizzleRead.linearSampler, uv, 0.0);
    uint packed = (uint(round(saturate(c.r) * 255.0)) & 0xFFu)
                | ((uint(round(saturate(c.g) * 255.0)) & 0xFFu) << 8)
                | ((uint(round(saturate(c.b) * 255.0)) & 0xFFu) << 16)
                | ((uint(round(saturate(c.a) * 255.0)) & 0xFFu) << 24);
    swizzleRead.result[id.y * swizzleRead.width + id.x] = packed;
}
