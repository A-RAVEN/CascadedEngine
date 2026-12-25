struct Mixed40 { uint values[10]; };
struct Mixed48 { uint values[12]; };
struct Mixed64 { uint values[16]; };
struct Mixed80 { uint values[20]; };

struct MixedPageParams
{
    StructuredBuffer<Mixed40> a40;
    StructuredBuffer<Mixed80> a80;
    StructuredBuffer<Mixed48> a48;
    StructuredBuffer<Mixed64> a64;
    StructuredBuffer<Mixed64> b64;
    RWStructuredBuffer<uint> target;
};
ParameterBlock<MixedPageParams> mixed;

[shader("compute")]
[numthreads(1, 1, 1)]
void readMixedPages()
{
    mixed.target[0] = mixed.a40[0].values[0];
    mixed.target[1] = mixed.a40[2].values[9];
    mixed.target[2] = mixed.a80[0].values[0];
    mixed.target[3] = mixed.a80[1].values[19];
    mixed.target[4] = mixed.a48[0].values[0];
    mixed.target[5] = mixed.a48[2].values[11];
    mixed.target[6] = mixed.a64[0].values[0];
    mixed.target[7] = mixed.a64[0].values[15];
    mixed.target[8] = mixed.b64[0].values[0];
    mixed.target[9] = mixed.b64[2].values[15];
}
