struct PersistentRecord
{
    uint words[20];
};

struct PersistentVerifyParams
{
    StructuredBuffer<PersistentRecord> records;
    RWStructuredBuffer<uint> outputWords;
    uint sourceBase;
    uint destinationBase;
    uint step;
    uint recordCount;
};

ParameterBlock<PersistentVerifyParams> verifyParams;

[shader("compute")]
[numthreads(32, 1, 1)]
void verifyPersistentRecords(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= verifyParams.recordCount) return;
    uint source = verifyParams.sourceBase + id.x * verifyParams.step;
    uint destination = (verifyParams.destinationBase + id.x * verifyParams.step) * 20;
    for (uint j = 0; j < 20; ++j)
        verifyParams.outputWords[destination + j] = verifyParams.records[source].words[j];
}
