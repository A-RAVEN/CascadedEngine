struct GraphKernelParams
{
    RWStructuredBuffer<float> outputVertices;
    float shift;
};

ParameterBlock<GraphKernelParams> kernelParams;

void writeVertex(uint i, float center)
{
    const float2 offsets[] = {
        float2(-0.25, -0.25), float2(0.25, -0.25), float2(0.0, 0.25)
    };
    kernelParams.outputVertices[i * 3]     = center + kernelParams.shift + offsets[i].x;
    kernelParams.outputVertices[i * 3 + 1] = offsets[i].y;
    kernelParams.outputVertices[i * 3 + 2] = 0.5;
}

[shader("compute")]
[numthreads(1, 1, 1)]
void leftKernel(uint3 id : SV_DispatchThreadID)
{
    writeVertex(id.x, -0.25);
}

[shader("compute")]
[numthreads(1, 1, 1)]
void rightKernel(uint3 id : SV_DispatchThreadID)
{
    writeVertex(id.x, 0.25);
}
