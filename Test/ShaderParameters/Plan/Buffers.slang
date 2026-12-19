struct Buffers
{
    StructuredBuffer<float> inputs[3];
    RWStructuredBuffer<float> outputs[2];
};
ParameterBlock<Buffers> scene;
[shader("compute")]
[numthreads(1,1,1)]
void testMain()
{
    scene.outputs[0][0] = scene.inputs[0][0] + scene.inputs[1][0];
    scene.outputs[1][0] = scene.inputs[2][0];
}
