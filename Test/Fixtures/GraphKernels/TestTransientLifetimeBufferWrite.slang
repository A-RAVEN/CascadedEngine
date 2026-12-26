struct LifetimeBufferWrite
{
    StructuredBuffer<uint> token;
    RWStructuredBuffer<uint> localBuffer;
    uint words;
    uint ordinal;
};
ParameterBlock<LifetimeBufferWrite> bufferWrite;

[shader("compute")]
[numthreads(64, 1, 1)]
void produce(uint3 id : SV_DispatchThreadID)
{
    if (id.x < bufferWrite.words)
        bufferWrite.localBuffer[id.x] = bufferWrite.token[0] + bufferWrite.ordinal + id.x;
}
