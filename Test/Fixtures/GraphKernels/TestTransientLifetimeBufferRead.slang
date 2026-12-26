struct LifetimeBufferRead
{
    StructuredBuffer<uint> localBuffer;
    RWStructuredBuffer<uint> token;
    RWStructuredBuffer<uint> result;
    uint words;
    uint ordinal;
    uint terminal;
};
ParameterBlock<LifetimeBufferRead> bufferRead;

[shader("compute")]
[numthreads(64, 1, 1)]
void consume(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= bufferRead.words) return;
    uint value = bufferRead.localBuffer[id.x];
    bufferRead.result[bufferRead.ordinal * bufferRead.words + id.x] = value;
    if (id.x == 0) bufferRead.token[0] = value - bufferRead.ordinal + bufferRead.terminal;
}
