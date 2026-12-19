struct S8WriteRoot { RWTexture2D<float4> outputTex; };
ParameterBlock<S8WriteRoot> scene;

[shader("compute")]
[numthreads(1, 1, 1)]
void writeKernel(uint3 id : SV_DispatchThreadID)
{
    scene.outputTex[id.xy] = float4(31 + 48 * id.x, 207 - 32 * id.x, 83, 255) / 255.0;
}
