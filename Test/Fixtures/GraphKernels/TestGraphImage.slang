struct GraphImageParams
{
    RWTexture2D<float4> destination;
};

ParameterBlock<GraphImageParams> imageParams;

[shader("compute")]
[numthreads(1, 1, 1)]
void fillImage(uint3 id : SV_DispatchThreadID)
{
    uint r = (id.x + 17u * id.y) % 256u;
    imageParams.destination[id.xy] = float4(r, 100, 200, 255) / 255.0;
}
