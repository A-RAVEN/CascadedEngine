struct ArrayWriteData
{
    RWTexture2DArray<float> destination;
    uint width;
    uint height;
    uint seed;
};

ParameterBlock<ArrayWriteData> arrayWrite;

[shader("compute")]
[numthreads(4, 4, 1)]
void fillArray(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= arrayWrite.width || id.y >= arrayWrite.height) return;
    uint value = arrayWrite.seed + id.x + 257u * id.y;
    arrayWrite.destination[uint3(id.x, id.y, 0u)] = float(value);
}
