struct PooledRecord
{
    uint words[20];
};

struct PooledDualWriteParams
{
    RWStructuredBuffer<PooledRecord> first;
    RWStructuredBuffer<PooledRecord> second;
};

ParameterBlock<PooledDualWriteParams> dualWriteParams;

[shader("compute")]
[numthreads(1, 1, 1)]
void writeTwoPooledWitnesses()
{
    PooledRecord first;
    PooledRecord second;
    for (uint i = 0; i < 20; ++i)
    {
        first.words[i] = 3000 + i;
        second.words[i] = 4000 + i;
    }
    dualWriteParams.first[0] = first;
    dualWriteParams.second[0] = second;
}
