struct PooledRecord
{
    uint words[20];
};

struct PooledDualReadParams
{
    StructuredBuffer<PooledRecord> left;
    StructuredBuffer<PooledRecord> right;
    RWStructuredBuffer<PooledRecord> target;
};

ParameterBlock<PooledDualReadParams> dualReadParams;

[shader("compute")]
[numthreads(1, 1, 1)]
void readTwoPooledRecords()
{
    PooledRecord left = dualReadParams.left[0];
    PooledRecord right = dualReadParams.right[0];
    for (uint i = 0; i < 20; ++i)
        left.words[i] += right.words[i];
    dualReadParams.target[0] = left;
}
