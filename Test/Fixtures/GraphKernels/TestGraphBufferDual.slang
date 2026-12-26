struct GraphBufferDual
{
    StructuredBuffer<uint> left;
    StructuredBuffer<uint> right;
    RWStructuredBuffer<uint> firstOutput;
    RWStructuredBuffer<uint> secondOutput;
};
ParameterBlock<GraphBufferDual> dualBlocks;

[shader("compute")]
[numthreads(1, 1, 1)]
void readAndWriteTwo(uint3 id : SV_DispatchThreadID)
{
    dualBlocks.firstOutput[id.x] = dualBlocks.left[id.x] + 101u;
    dualBlocks.secondOutput[id.x] = dualBlocks.right[id.x] + 103u;
}
