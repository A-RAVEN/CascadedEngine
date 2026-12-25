struct PooledRecord
{
    uint words[20];
};

struct PooledReadParams
{
    StructuredBuffer<PooledRecord> source;
    RWStructuredBuffer<PooledRecord> target;
    uint destination;
    uint bias;
};

ParameterBlock<PooledReadParams> readParams;

[shader("compute")]
[numthreads(1, 1, 1)]
void readPooledRecord()
{
    PooledRecord value = readParams.source[0];
    for (uint i = 0; i < 20; ++i)
        value.words[i] += readParams.bias;
    readParams.target[readParams.destination] = value;
}
