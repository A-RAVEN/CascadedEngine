struct PooledRecord
{
    uint words[20];
};

// Keep the gated Compute queue independent of Direct's transient
// constant buffer allocations. Both inputs and outputs are persistent.
struct PooledAsyncParams
{
    StructuredBuffer<PooledRecord> source;
    RWStructuredBuffer<PooledRecord> target;
};

ParameterBlock<PooledAsyncParams> asyncParams;

void copyAsyncRecord(uint bias)
{
    PooledRecord value = asyncParams.source[0];
    for (uint i = 0; i < 20; ++i)
        value.words[i] += bias;
    asyncParams.target[0] = value;
}

[shader("compute")]
[numthreads(1, 1, 1)]
void gatedReader()
{
    copyAsyncRecord(3000);
}

[shader("compute")]
[numthreads(1, 1, 1)]
void tailReader()
{
    copyAsyncRecord(6000);
}
