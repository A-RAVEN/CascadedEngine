struct IMGUITextureBinding
{
    Texture2D<float4> IMGUITexture;
};
ConstantBuffer<IMGUITextureBinding> imguiTextureBinding;
struct ImguiContext
{
    float4 IMGUIScale_Pos;
    SamplerState IMGUITextureSampler;

    // 采样**完整 RGBA**，不是只取 alpha（imgui-docking-sceneview 5.1 / design D3）。
    //
    // 为什么对文字不回归：字体图集是 RGBA32，`GetTexDataAsRGBA32` 写的是
    // `IM_COL32(255, 255, 255, coverage)` —— RGB 恒 255、A 是覆盖率。所以文字输出仍是
    // `顶点色 × (1,1,1,coverage)`：颜色照旧、覆盖率照旧。
    // 为什么必须改：SceneView 采样的是 C# 渲染的外部场景纹理，原来的 `.aaaa` 会把整张场景显示成
    // 一片白色（场景 alpha 恒 1），看不到 RGB 场景内容。
    float4 SampleImguiTexture(in float2 uv)
    {
        return imguiTextureBinding.IMGUITexture.SampleLevel(IMGUITextureSampler, uv, 0);
    }

    float2 TransformIMGUIVertex(in float2 inVert)
    {
        return (inVert - IMGUIScale_Pos.zw) * IMGUIScale_Pos.xy - 1.0f;
    }
};
ParameterBlock<ImguiContext> imguiCommon;
struct VSInput
{
    float2 Pos : POSITION0;
    float2 UV : TEXCOORD0;
    float4 Color : COLOR0;
};

struct VSOutput
{
    float4 Pos : SV_POSITION;
    float2 UV : TEXCOORD0;
    float4 Color : COLOR0;
};

[shader("vertex")]
VSOutput vert(VSInput input)
{
	VSOutput output = (VSOutput)0;
	output.UV = input.UV;
	output.Color = input.Color;
    output.Pos = float4(imguiCommon.TransformIMGUIVertex(input.Pos) + imguiCommon.IMGUIScale_Pos.xy, 0.0, 1.0);
    output.Pos.y = -output.Pos.y;
	return output;
}

[shader("fragment")]
float4 frag(VSOutput input) : SV_TARGET
{
    //return float4(input.UV, 0.0, 1.0);
	 return input.Color * imguiCommon.SampleImguiTexture(input.UV);
}