## MODIFIED Requirements

### Requirement: 场景必须每帧翻译为渲染图并提交且有像素证据

注册活动场景后，场景运行时 MUST 每帧将 MeshRenderer 按实体的 Position/Scale 翻译为 GPUGraph 三角形 pass，沿用 ScriptRenderBackend/ScriptRenderGraph、SubmitGraph 和 WaitIdle。窗口模式 MUST 可呈现并生成同尺寸的离屏捕获；宿主仅提供离屏目标时 MUST 向该目标绘制，无需创建窗口或提交呈现。两种模式 MUST 共用场景翻译逻辑并保留精确像素读回验收。无活动场景时 MUST 不建图、不渲染、不打场景日志。Rotation 继续序列化，首切片未施加其渲染效果的限制 MUST 在文档中登记。

#### Scenario: 场景渲染中心像素红
- **WHEN** 注册一个含红色三角形 MeshRenderer 的场景并跑过至少一帧，C++ 侧 Readback 离屏捕获中心像素
- **THEN** 中心像素 MUST 为精确红色（按格式色序），证明场景真驱动了渲染

#### Scenario: 无活动场景零行为
- **WHEN** 不注册任何场景跑现有全部 tester 用例
- **THEN** MUST NOT 出现场景渲染、场景日志或额外图提交，现有用例 name/status MUST 与改前基线一致

#### Scenario: 加载后的场景仍能渲染
- **WHEN** 保存场景→清空内存→Load 回来→注册并跑帧
- **THEN** 离屏捕获中心像素 MUST 仍为精确红色（加载还原的场景驱动渲染与保存前一致）

#### Scenario: 导入网格的各个面按引用与变换绘制
- **WHEN** 将含共享顶点的双三角形 OBJ 经真实导入管线落盘，保存引用该产物的场景，关闭后加载并绘制
- **THEN** Vulkan 和 D3D12 MUST 都按 uint32 索引顺序绘制两个面，沿用实体 Position/Scale，顶点色按分量乘以实体颜色；离屏读回 MUST 命中变换后两个面各自的内部颜色，轮廓外的对照点仍为背景色

#### Scenario: 离屏宿主绘制已保存的引用网格

- **WHEN** 宿主提供离屏目标，加载含两个网格实例的场景并推进一帧
- **THEN** 两个后端均 MUST 在该目标读回两实例及背景的预期像素，场景路径的窗口创建数、呈现数均为零
