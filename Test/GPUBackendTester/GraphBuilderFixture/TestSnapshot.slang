struct ManagedTint
{
    uint color;
    StructuredBuffer<uint> green;
};

struct ManagedInput { ManagedTint tint; };
struct ManagedOutput { RWStructuredBuffer<uint> result; };
ParameterBlock<ManagedInput> source;
ParameterBlock<ManagedOutput> destination;

[shader("compute")]
[numthreads(1, 1, 1)]
void computeMain()
{
    destination.result[0] = 0xff000000u | source.tint.color | (source.tint.green[0] << 8);
}
