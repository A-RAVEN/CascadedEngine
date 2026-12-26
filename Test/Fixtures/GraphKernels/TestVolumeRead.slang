struct VolumeReadData
{
    Texture3D<float> source;
    RWStructuredBuffer<uint> result;
    uint width;
    uint height;
    uint depth;
    uint lod;
    uint offset;
};

ParameterBlock<VolumeReadData> volumeRead;

[shader("compute")]
[numthreads(4, 4, 2)]
void readVolume(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= volumeRead.width || id.y >= volumeRead.height || id.z >= volumeRead.depth) return;
    uint pos = (id.z * volumeRead.height + id.y) * volumeRead.width + id.x;
    volumeRead.result[volumeRead.offset + pos] = uint(volumeRead.source.Load(int4(id, volumeRead.lod)));
}
