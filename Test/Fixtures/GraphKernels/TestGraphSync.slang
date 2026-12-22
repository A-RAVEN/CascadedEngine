struct GraphSyncParams
{
    StructuredBuffer<uint> inputValues;
    RWStructuredBuffer<uint> outputValues;
    uint increment;
};

ParameterBlock<GraphSyncParams> syncParams;

[shader("compute")]
[numthreads(1, 1, 1)]
void syncKernel(uint3 id : SV_DispatchThreadID)
{
    syncParams.outputValues[id.x] = syncParams.inputValues[id.x] + syncParams.increment;
}

[shader("compute")]
[numthreads(1, 1, 1)]
void syncAccumulate(uint3 id : SV_DispatchThreadID)
{
    syncParams.outputValues[id.x] += syncParams.increment;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void syncAliasKernel(uint3 id : SV_DispatchThreadID)
{
    syncParams.outputValues[id.x] = syncParams.inputValues[id.x] + syncParams.increment;
}
