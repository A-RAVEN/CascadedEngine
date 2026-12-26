struct LifetimeImageRead
{
    Texture2D<float4> localImage;
    RWStructuredBuffer<uint> token;
    RWStructuredBuffer<uint> result;
    uint width;
    uint height;
    uint ordinal;
    uint terminal;
};
ParameterBlock<LifetimeImageRead> imageRead;

[shader("compute")]
[numthreads(8, 8, 1)]
void consume(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= imageRead.width || id.y >= imageRead.height) return;
    uint index = id.y * imageRead.width + id.x;
    float4 value = imageRead.localImage.Load(int3(id.xy, 0));
    uint base = uint(value.x);
    uint word = (base + index) & 0x00ffffffu;
    bool valid = all(value == float4(base, id.x, id.y, word));
    imageRead.result[imageRead.ordinal * imageRead.width * imageRead.height + index] =
        valid ? uint(value.w) : 0xffffffffu;
    if (index == 0) imageRead.token[0] = base - imageRead.ordinal + imageRead.terminal;
}
