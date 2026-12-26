struct BlockWriteParams
{
    RWStructuredBuffer<uint4> destination;
};
ParameterBlock<BlockWriteParams> blockWrite;

[shader("compute")]
[numthreads(1, 1, 1)]
void writeBlockSamples(uint3 id : SV_DispatchThreadID)
{
    const uint perMiB = 1024u * 1024u / 16u;
    const uint offsets[] = {0u, 256u * perMiB - 1u, 256u * perMiB,
                            512u * perMiB - 1u, 512u * perMiB, 513u * perMiB};
    uint index = offsets[id.x];
    blockWrite.destination[index] = uint4(index, ~index, index ^ 0x93c5f701u, 0x51200001u + id.x);
}
