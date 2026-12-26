struct VolumeWriteData
{
    RWTexture3D<float> destination;
    uint width;
    uint height;
    uint slices;
    uint first;
    uint seed;
};

ParameterBlock<VolumeWriteData> volumeWrite;

[shader("compute")]
[numthreads(4, 4, 2)]
void fillVolume(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= volumeWrite.width || id.y >= volumeWrite.height || id.z >= volumeWrite.slices) return;
    uint value = volumeWrite.seed + id.x + 257u * id.y + 65537u * (id.z + volumeWrite.first);
    volumeWrite.destination[id] = float(value);
}
