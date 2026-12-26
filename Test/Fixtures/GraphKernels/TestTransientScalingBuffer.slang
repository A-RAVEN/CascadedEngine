struct ScalingBufferParams
{
    StructuredBuffer<uint> source;
    RWStructuredBuffer<uint> result;
    uint words;
    uint destination;
    uint increment;
    uint rowWidth;
};

ParameterBlock<ScalingBufferParams> scalingBuffer;

[shader("compute")]
[numthreads(64, 1, 1)]
void consume(uint3 id : SV_DispatchThreadID)
{
    uint word = id.x + scalingBuffer.rowWidth * id.y;
    if (word < scalingBuffer.words)
        scalingBuffer.result[scalingBuffer.destination + word] =
            scalingBuffer.source[word] + scalingBuffer.increment;
}
