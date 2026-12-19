struct Leaf { float a; float3 b; };
struct Node { float head; Leaf leaves[2]; float2x3 basis; float tail; };
struct Tree { float prefix; Node nodes[3]; float end; };
struct Root { StructuredBuffer<Tree> items; ConstantBuffer<Tree> constants; };
ParameterBlock<Root> scene;
float4 readNode(Tree t, int i, int j) {
    Node n = t.nodes[i]; Leaf l = n.leaves[j];
    return float4(l.b + n.basis[0] + n.basis[1], l.a + t.prefix + n.head + n.tail + t.end);
}
[shader("fragment")]
float4 frag(float2 uv : TEXCOORD0) : SV_Target {
    int i = int(uv.x > 0.5) + 1, j = int(uv.y > 0.5);
    return readNode(scene.items[j],i,j) + readNode(scene.constants,i,j);
}
