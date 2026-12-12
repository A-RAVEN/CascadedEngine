## MODIFIED Requirements

### Requirement: SceneView 同帧合成工程输出并显式处理零尺寸

有工程输出时，宿主 MUST 确保该视口的生产先于 ImGui 采样；无工程输出时 MUST 显示空视口。rect 宽或高≤0 MUST 显式跳过+日志标记，MUST NOT 静默绑字体纹理。

#### Scenario: 排序正确见真实像素

- **WHEN** C# OnFrame 内渲场景（动态场景当帧颜色）后 SceneView 提交，捕获
- **THEN** SceneView 中心像素 MUST 等于写死的当帧期望 RGBA（动态场景使旧帧≠当帧）

#### Scenario: 零尺寸显式态

- **WHEN** 折叠窗/零尺寸节点使 rect≤0
- **THEN** MUST 有显式跳过日志标记，MUST NOT 静默采样字体纹理

### Requirement: 多个 SceneView 的独立输出可在同一 dock 布局显示

MUST 支持同帧创建≥2 个 SceneView 窗（不同 title/id/外部 GPUTexture），分别显示各自的工程输出；各视口的相机或其他状态由工程按需持有；C++ MUST 按窗口名把多个 SceneView 分配进 dock（同节点页签或拆分子节点），各窗矩形/像素互不串。

#### Scenario: 双 SceneView 独立显示

- **WHEN** C# 同帧调 SceneView 两次（SceneView/SceneView2，两张 GPUTexture、两种当帧色）
- **THEN** 两窗 MUST 均 docked、各自捕获中心=各自当帧色（互异）；**红态：两窗共用一张 RT 则中心同色判红**

## RENAMED Requirements

- FROM: `### Requirement: 多 SceneView 必须各自独立 RT 与相机且可同 dock`
- TO: `### Requirement: 多个 SceneView 的独立输出可在同一 dock 布局显示`

- FROM: `### Requirement: C# 渲染自有 RT 必须同帧先于 ImGui 采样且零尺寸显式`
- TO: `### Requirement: SceneView 同帧合成工程输出并显式处理零尺寸`
