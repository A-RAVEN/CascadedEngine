struct BlockReadParams
{
    StructuredBuffer<uint4> source;
    RWStructuredBuffer<uint4> result;
};
ParameterBlock<BlockReadParams> blockRead;

[shader("compute")]
[numthreads(1, 1, 1)]
void readBlockSamples(uint3 id : SV_DispatchThreadID)
{
    // Locate the two adjacent uint4s straddling each byte boundary.
    const uint boundary = (id.x + 1u) / 2u * (256u << 20u);
    uint index = id.x == 5u ? (513u << 20u) / 16u : boundary / 16u - (id.x & 1u);
    blockRead.result[id.x] = blockRead.source[index];
}
