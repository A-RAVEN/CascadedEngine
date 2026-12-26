struct GraphBufferMixed
{
    StructuredBuffer<uint3> firstTriples;
    StructuredBuffer<uint3> secondTriples;
    StructuredBuffer<uint4> firstQuads;
    StructuredBuffer<uint4> secondQuads;
    RWStructuredBuffer<uint> result;
};
ParameterBlock<GraphBufferMixed> inputBlocks;

[shader("compute")]
[numthreads(1, 1, 1)]
void readMixedInputs(uint3 id : SV_DispatchThreadID)
{
    uint count, stride;
    inputBlocks.firstTriples.GetDimensions(count, stride);
    uint i = id.x;
    for (uint j = 0; j < 3; ++j)
    {
        inputBlocks.result[3*i + j] = inputBlocks.firstTriples[i][j];
        inputBlocks.result[3*count + 3*i + j] = inputBlocks.secondTriples[i][j];
    }
    for (uint k = 0; k < 4; ++k)
    {
        inputBlocks.result[6*count + 4*i + k] = inputBlocks.firstQuads[i][k];
        inputBlocks.result[10*count + 4*i + k] = inputBlocks.secondQuads[i][k];
    }
}
