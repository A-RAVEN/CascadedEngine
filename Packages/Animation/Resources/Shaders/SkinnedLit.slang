struct SkinnedCameraData
{
    float4x4 viewProj;

    float4 WorldToClip(float3 worldPos)
    {
        return mul(viewProj, float4(worldPos, 1.0));
    }
};

struct SkinnedInstanceData
{
    float4x4 model;
    float4 tint;
    uint skinMatrixOffset;
    uint jointCount;
    uint pad0;
    uint pad1;
};

struct SkinnedParameters
{
    StructuredBuffer<SkinnedCameraData> camera;
    StructuredBuffer<SkinnedInstanceData> instances;
    StructuredBuffer<float4x4> skinMatrices;
};
ParameterBlock<SkinnedParameters> skinnedParams;

struct VertexInput
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv0 : TEXCOORD0;
    float4 tangent : TANGENT;
    // 24B SkinStream: 4 x ushort joint indices packed as two eR32_UInt attributes + float4 weights.
    uint jointsPacked0 : BLENDINDICES0;
    uint jointsPacked1 : BLENDINDICES1;
    float4 weights : BLENDWEIGHT0;
    uint instanceIndex : TEXCOORD1;
};

struct SkinnedVertexOutput
{
    float4 position : SV_POSITION;
    float3 worldNormal : TEXCOORD0;
    float2 uv0 : TEXCOORD1;
    float4 tint : TEXCOORD2;
};

[shader("vertex")]
SkinnedVertexOutput vert(VertexInput v)
{
    SkinnedInstanceData inst = skinnedParams.instances[v.instanceIndex];
    uint4 joint = uint4(
        v.jointsPacked0 & 0xFFFFu,
        v.jointsPacked0 >> 16u,
        v.jointsPacked1 & 0xFFFFu,
        v.jointsPacked1 >> 16u);
    uint maxIdx = inst.jointCount > 0u ? (inst.jointCount - 1u) : 0u;
    joint = min(joint, uint4(maxIdx, maxIdx, maxIdx, maxIdx));

    float wSum = v.weights.x + v.weights.y + v.weights.z + v.weights.w;
    float4x4 skinM;
    if (wSum > 1e-5 && inst.jointCount > 0u)
    {
        float4 w = v.weights / wSum;
        skinM =
            w.x * skinnedParams.skinMatrices[inst.skinMatrixOffset + joint.x] +
            w.y * skinnedParams.skinMatrices[inst.skinMatrixOffset + joint.y] +
            w.z * skinnedParams.skinMatrices[inst.skinMatrixOffset + joint.z] +
            w.w * skinnedParams.skinMatrices[inst.skinMatrixOffset + joint.w];
    }
    else
    {
        skinM = float4x4(
            1.0, 0.0, 0.0, 0.0,
            0.0, 1.0, 0.0, 0.0,
            0.0, 0.0, 1.0, 0.0,
            0.0, 0.0, 0.0, 1.0);
    }

    float4 skinnedPos = mul(skinM, float4(v.position, 1.0));
    float4 worldPos = mul(inst.model, skinnedPos);

    float3 skinnedNormal = mul((float3x3)skinM, v.normal);
    float3 worldNormal = mul((float3x3)inst.model, skinnedNormal);
    float nLenSq = dot(worldNormal, worldNormal);

    SkinnedVertexOutput outV;
    outV.position = skinnedParams.camera[0].WorldToClip(worldPos.xyz);
    outV.worldNormal = nLenSq > 1e-8 ? normalize(worldNormal) : float3(0.0, 1.0, 0.0);
    outV.uv0 = v.uv0;
    outV.tint = inst.tint;
    return outV;
}

[shader("fragment")]
float4 frag(SkinnedVertexOutput v) : SV_TARGET0
{
    float3 n = normalize(v.worldNormal);
    float3 sunDir = normalize(float3(0.55, 0.85, 0.45));
    float ndotl = max(dot(n, sunDir), 0.0);
    float hemi = n.y * 0.5 + 0.5;
    float3 ambient = lerp(float3(0.22, 0.23, 0.26), float3(0.45, 0.50, 0.58), hemi);
    float3 lit = v.tint.rgb * (ambient + float3(0.75, 0.72, 0.68) * ndotl);
    return float4(saturate(lit), v.tint.a);
}
