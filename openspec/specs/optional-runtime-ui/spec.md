# optional-runtime-ui Specification

## Purpose
定义独立可选运行时 GUI 包 `Packages/RuntimeUI`（基于 MIT 协议 `RmlUi 6.0` + `FreeType`）的包隔离边界、保留模式渲染命令导出与 `GPUGraph` 后端无关叠层绘制、中文排版、无重入 MVVM 双向数据绑定、视口输入捕获与玩法输入隔离、资产模板与热重载，以及离线原生与双后端 GPU 像素一致性验收标准。

## Requirements

### Requirement: 独立可选包隔离与零默认构建耦合
`Packages/RuntimeUI` MUST 作为完全独立的可选包存在（独立 `Packages/RuntimeUI/CMakeLists.txt` 与 `Packages/RuntimeUI/Cascaded.RuntimeUI.csproj`），通过 CMake `FetchContent` 拉取 MIT 协议 `RmlUi` 与 `FreeType` 并静态合并为单一原生库 `CascadedRuntimeUiNative.dll`。引擎默认构建、根 `CMakeLists.txt`、`Interface/`、Vulkan/D3D12 图形后端、`Samples/TwoPass2D`、`Samples/Empty`、`Packages/Jolt` 与 `Packages/Audio` MUST 对 `Packages/RuntimeUI` 保持零依赖，且仓库内 MUST NOT 提交第三方库源码或编译产物。

#### Scenario: 默认引擎构建不包含任何运行时 UI 产物
- **WHEN** 通过默认项目脚本构建引擎（`RelWithDebInfo` 与 `Debug`）
- **THEN** `out/build/*/bin/` 目录下不存在 `CascadedRuntimeUiNative.dll`、`Cascaded.RuntimeUI.dll`、`rmlui*.dll` 或 `freetype*.dll`，且 `TwoPass2D` 与 `Empty` 示例无需加载运行时 UI 即可正常运行

#### Scenario: 项目按需接入并离线可重复构建
- **WHEN** 示例工程构建脚本（如 `Samples/PhysicsSandbox3D/build.py`）启用 `Packages/RuntimeUI` 且本地 `out/runtimeui/_deps/` 已缓存依赖源码
- **THEN** 构建脚本成功产出 `CascadedRuntimeUiNative.dll` 与 `Cascaded.RuntimeUI.dll`（零编译错误），且不修改默认引擎构建输出目录

---

### Requirement: 保留模式 RmlUi 渲染命令导出与增量缓存
原生层 `CascadedRmlRenderInterface` MUST 实现 `Rml::RenderInterface` 的编译几何缓存（`CompileGeometry` / `RenderGeometry` / `ReleaseGeometry`）、纹理加载/生成（预乘 Alpha 统一处理）、裁剪矩形（`Scissor`）与 CSS 2D/4x4 `Transform`，并在每次渲染时导出与图形后端无关的 POD 绘制命令列表及增量资源上传/释放清单；所有跨 `extern "C"` 边界的入口 MUST 拦截全部 C++ 异常并以显式错误码返回。

#### Scenario: 静态界面复用已编译几何且不重复全量上传
- **WHEN** 同一 `.rml` 文档在尺寸与数据均未变化的情况下连续渲染多帧
- **THEN** 除首帧外后续帧的新增/脏几何上传数为 0，同时仍输出完整有效的绘制命令列表

#### Scenario: 裁剪矩形越界与零面积绘制被安全过滤
- **WHEN** UI 元素包含 `overflow: hidden` 滚动/裁切区域或位于视口之外
- **THEN** 导出的每条 `Scissor` 矩形均被严格钳制在 `[0, viewportWidth] × [0, viewportHeight]` 范围内，且零宽或零高的无效绘制命令不会输出到 GPU 渲染层

#### Scenario: 路径穿越与非法资源输入被拦截并报告可读诊断
- **WHEN** `.rml` 文档尝试加载包含 `../` 越出内容根目录的样式表/图片，或包含非法 CSS 属性/缺失标签
- **THEN** `CascadedRmlFileInterface` 拒绝越界访问并返回失败，且 `Rml::SystemInterface::LogMessage` 捕获的可读诊断消息可通过原生/托管诊断接口查询，进程不崩溃

---

### Requirement: 图形后端无关的 GPUGraph 叠层绘制与双后端像素一致
托管层 `RuntimeUiGpuRenderer` MUST 仅通过公开的 `ViewportFrame.Graph`、`ViewportFrame.Color` 与 `ViewportFrame.Device` 契约将 UI 绘制命令录制为叠层 `RenderPass`（预乘 Alpha 混合、禁用深度写入与背面剔除、支持逐条 `DrawCall.Scissor`），不得侵入任何原生图形后端代码；在 Vulkan 与 D3D12 双后端上对同一 UI 文档进行离屏渲染时 MUST 产出坐标方向与颜色一致的像素结果，且 `Dispose()` 后所有托管持有的 GPU 缓冲与纹理均干净释放。

#### Scenario: Vulkan 与 D3D12 双后端离屏像素读回一致
- **WHEN** 在 Vulkan 与 D3D12 离屏测试中将包含已知色块、九宫格/圆角面板、半透明叠加、裁剪区与文字的 `.rml` 文档叠加绘制到已知底色 `frame.Color` 上并读回像素
- **THEN** 双后端在左上角/右下角锚点区域、半透明混合区域、裁剪区内外与文字区域均命中预期颜色且无上下翻转差异，校验层零错误

#### Scenario: 动态几何与纹理释放不泄漏 GPU 资源
- **WHEN** 运行期间多次加载、热重载、卸载 `.rml` 文档并最终调用 `RuntimeUiGpuRenderer.Dispose()` 与 `RuntimeUiContext.Dispose()`
- **THEN** 已释放的原生 `geometry_id` / `texture_id` 对应 GPU 缓冲与纹理被及时回收，重复 `Dispose()` 幂等且不崩溃

---

### Requirement: 字体排版、MVVM 双向数据绑定与无重入事件路由
`Packages/RuntimeUI` MUST 支持加载项目自定义字体（`.ttf`/`.otf`/`.ttc`）及可选系统 CJK 字体回退以正确渲染中文与 ASCII 文本；MUST 提供强类型 MVVM 数据模型（支持 `float` / `int` / `bool` / `string` 与双向控件绑定如 `<input type="range">`）及基于轮询队列的事件派发（`data-event-*` 动作与变量变更事件），确保交互回调不会跨原生/托管 ABI 产生重入风险。

#### Scenario: MVVM 数据更新驱动 UI 重绘且控件交互反向写回数据模型
- **WHEN** C# 更新数据模型变量（如速度文本或暂停布尔态）后执行 `Update` 与 `Render`，或向绑定的滑块/按钮派发指针点击与拖拽输入
- **THEN** UI 几何按新数据更新，按钮点击通过事件队列触发对应的 C# 动作处理器，滑块拖拽将新数值写回数据模型并通知 C# 变更监听

#### Scenario: 加载中文字体后中文文本产生非空字形绘制批次
- **WHEN** 加载有效中文字体（项目字体或 Windows 系统回退字体）并渲染含中文字符的 `.rml` 文档
- **THEN** FreeType 字体引擎生成非空字形图集纹理并输出带纹理引用的文字绘制命令

---

### Requirement: Game 视口输入透传、焦点捕获与玩法输入隔离
编辑器托管层 MUST 将内嵌 `Game` 视口的 `SceneViewRect`（按实际渲染目标分辨率等比换算后的指针坐标、点击/拖拽/滚轮、`Hovered`/`Focused` 与 `CancelPressed`）透传至 `ViewportPurpose.Game` 的 `ViewportFrame.Navigation`，且不破坏既有 2D/无 UI 工程行为；`RuntimeUiContext` MUST 准确报告指针是否命中可交互 UI 元素及模态菜单开启状态，使玩法系统在 UI 捕获输入或模态暂停期间不触发角色移动、跳跃或相机操作。

#### Scenario: 点击 HUD 按钮或打开 Esc 暂停菜单时隔离玩法输入
- **WHEN** 玩家在 `Game` 视口按下 `Esc` 打开暂停菜单或点击/拖拽菜单内的按钮与滑块
- **THEN** `RuntimeUiContext` 消费该指针/按键事件并将模态或指针捕获标志置真，角色控制器与相机不响应本次输入；关闭菜单后玩法输入立即恢复正常

#### Scenario: 非 UI 区域点击与悬浮不阻断正常玩法
- **WHEN** 鼠标停留在透明全屏 HUD 根容器的空白区域且暂停菜单处于关闭状态
- **THEN** `IsPointerOverInteractive` 为 `false`，玩法输入与相机控制不受影响

---

### Requirement: 资产浏览器模板创建、场景组件与样式热重载
`Packages/RuntimeUI` MUST 提供 `[SceneComponent("ui.document")]`（`UiDocumentComponent`）以便场景声明式挂载 UI 文档，并向引擎资产创建能力注册 `UI / RML Document`（`.rml`）与 `UI / RCSS Stylesheet`（`.rcss`）模板；当 `.rml` 或 `.rcss` 文件在磁盘上被修改时，运行时热重载检测器 MUST 在无需重编 C# 的前提下自动重新加载受影响文档（加载损坏文件时保留可读诊断而不崩溃）。

#### Scenario: 资产浏览器右键可创建 `.rml` 与 `.rcss` 模板文件
- **WHEN** 工程引用 `Packages/RuntimeUI` 后在资产浏览器请求创建 `UI / RML Document` 或 `UI / RCSS Stylesheet`
- **THEN** 在目标目录生成合法可解析的 `.rml` 或 `.rcss` 起始模板文件

#### Scenario: 修改 `.rcss` 后触发热重载并更新渲染结果
- **WHEN** 已加载 `.rml` 文档引用的 `.rcss` 样式文件在磁盘上改变颜色或布局并调用热重载轮询
- **THEN** 文档自动刷新并反映新样式；若写入损坏语法，诊断列表记录清晰错误且宿主不崩溃

---

### Requirement: 3D 物理沙盒按需实装与双门禁验收
`Samples/PhysicsSandbox3D` MUST 按需接入 `Packages/RuntimeUI`，提供项目侧 `Shaders/RuntimeUi.slang`、游戏内实时 HUD（速度、接地状态、键位提示）与 `Esc` 暂停设置菜单（继续/重置按钮及直接联动 `Packages/Audio` 总线的 Master/SFX/BGM 实时音量滑块）；在试玩结束停止后 MUST 干净释放 UI 运行时与 GPU 资源且绝不修改编辑器源场景文档，所有既有静默与真桌面 `--interactive` 门禁 MUST 保持零回归。

#### Scenario: 沙盒试玩叠加 HUD 并可通过暂停菜单调节音量且停止后零泄漏
- **WHEN** 在 `Samples/PhysicsSandbox3D` 进入试玩态并打开暂停菜单调整音量滑块或点击继续，随后停止试玩
- **THEN** HUD 与暂停菜单在 Vulkan 与 D3D12 双后端正常叠加渲染，滑块数值实时同步至 `AudioEngineRuntime` 总线增益，停止试玩后所有 UI 资源释放且源 `.scene` 文件字节零改动
