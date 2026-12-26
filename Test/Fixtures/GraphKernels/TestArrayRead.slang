struct ArrayReadData
{
    Texture2DArray<float> source;
    RWStructuredBuffer<uint> result;
    uint width;
    uint height;
    uint layers;
    uint lod;
    uint offset;
};

ParameterBlock<ArrayReadData> arrayRead;

[shader("compute")]
[numthreads(4, 4, 1)]
void readArray(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= arrayRead.width || id.y >= arrayRead.height || id.z >= arrayRead.layers) return;
    uint pos = (id.z * arrayRead.height + id.y) * arrayRead.width + id.x;
    arrayRead.result[arrayRead.offset + pos] = uint(arrayRead.source.Load(int4(id.x, id.y, id.z, arrayRead.lod)));
}
