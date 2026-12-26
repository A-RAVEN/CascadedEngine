struct ScalingImageParams
{
    Texture2D<float4> source;
    RWStructuredBuffer<uint> result;
    uint width;
    uint height;
    uint destination;
};

ParameterBlock<ScalingImageParams> scalingImage;

[shader("compute")]
[numthreads(16, 16, 1)]
void readImage(uint3 id : SV_DispatchThreadID)
{
    uint2 sourcePixel = (id.xy * 2u + 1u) * uint2(scalingImage.width, scalingImage.height) / 32u;
    uint4 pixel = uint4(round(saturate(scalingImage.source.Load(int3(sourcePixel, 0))) * 255.0));
    scalingImage.result[scalingImage.destination + id.y * 16u + id.x] =
        pixel.r | (pixel.g << 8) | (pixel.b << 16) | (pixel.a << 24);
}
