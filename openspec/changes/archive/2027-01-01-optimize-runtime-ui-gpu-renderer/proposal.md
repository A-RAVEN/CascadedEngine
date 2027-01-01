# Proposal: Optimize RuntimeUI GPU Renderer Bridge (`UI-PERF`)

## Why

对 `Packages/RuntimeUI/RuntimeUiGpuRenderer.cs` 的逐行审计确认，当前 RmlUi 与引擎 `GPUGraph` 之间的渲染桥仅停留在“可跑通轻 HUD”的初版实现，在中等/复杂动态 UI（数十至数百个控件、动画、滚动列表或高频数值更新）下存在 5 处明显性能瓶颈：
1. **逐条 DrawCall 独立建 96B `GPUBuffer` + 每帧重建 `ShaderStruct` + 逐条独立 `DrawCallBatch`**：100 条 UI 命令每帧触发 100 次 `CreateShaderStruct`/`SetBuffer`/`SetImage`/`Dispose`、100 个碎片 Uniform Buffer、100 个 `byte[96]` 托管堆垃圾数组与 100 次重复管线状态/Shader 批次提交；
2. **任何动态变化都额外同步提交一次独立上传图**：一旦有动画、文字或 Uniform 变动，就在主渲染图之外同步调用 `frame.Device.ExecuteGraphWithResult(upload)`，制造不必要的 CPU-GPU 同步停顿；
3. **每帧重复跨界查询着色器反射**：每帧执行 `FindShaderRootStructData(shaderPath)` 整块序列化与 LINQ 查找；
4. **小几何体碎片化分配 + 多余托管数组分配**：每个小几何上传都在托管堆重新 `new byte[]` 拷贝顶点与索引数据。

## What Changes

在不改变 `RuntimeUiContext` / `RuntimeUiGpuRenderer` 公开调用方式、不修改引擎 `interface-ids.lock` / `binding-methods.lock` 的前提下，重构 `Packages/RuntimeUI` 的 GPU 渲染桥与配套着色器：

1. **同帧合并上传（零额外同步 `ExecuteGraphWithResult`）**：
   - 将纹理/几何/统一 Uniform 表的 `ScheduleData` 与 `Finalize` 直接录制到当帧 `frame.Graph` 渲染 Pass 之前，消除每帧额外的独立上传图与同步等待；
2. **单一统一 `StructuredBuffer<UiDrawData>` + 按纹理合批 + `ShaderStruct` 缓存复用**：
   - 将整帧全部 UI 绘制命令的变换/屏幕参数打包进**单个可按需增长的 `GPUBuffer`**，使用复用托管暂存缓冲一次 `ScheduleData` 上传（稳态零每帧 `byte[96]` 分配）；
   - 更新 `Packages/RuntimeUI/Resources/Shaders/RuntimeUi.slang` 并同步更新样例项目副本 `Samples/PhysicsSandbox3D/CAResources/Shaders/RuntimeUi.slang`（避免样例旧着色器固定读 `drawData[0]` 引发 HUD 像素回归），按 `drawIndex`（经双后端实测对齐的 `firstInstance` / 实例索引机制）索引 `uiParams.drawData[drawIndex]`；
   - 按 `textureId` 缓存并复用 `ShaderStruct`（仅在纹理新增/释放或统一 Uniform Buffer 扩容重建时更新），并将连续共享同一纹理的多个 `DrawCall`（各自保留显式 `Scissor`）合并到**同一个 `DrawCallBatch`**；
3. **缓存着色器反射与暂存缓冲复用**：
   - 将解析后的参数块结构名绑定到当前渲染器实例与 `shaderPath` 缓存（在 `shaderPath` 变更或渲染器重置/`Dispose` 时失效），消除每帧 `FindShaderRootStructData` 序列化与 LINQ；
   - 利用 `GPUGraph.ScheduleData` 既有的 `ReadOnlySpan<byte>` 精确切片重载复用上传暂存缓冲，降低托管 GC 分配，并基于真实生产计数暴露只读统计属性（`LastBatchCount`、`LastDrawCallCount`、`LastExtraUploadSubmissions`、`LastShaderStructAllocations`）供自动化回归卡口断言；
4. **双后端像素一致性与量化压测门禁**：
   - 新增 200+ 动态元素压力场景，在 Vulkan 与 D3D12 双后端实证稳态额外上传提交为 `0`、稳态每帧 `CreateShaderStruct` 为 `0`、批次显著合并，且既有 `TestRuntimeUiGpu`、`PhysicsSandbox3D` 与 `check_external_project.py`（SDK 外部项目）100% 像素与交互零回归。

## Capabilities

### New Capabilities
- `runtime-ui-gpu-batching`: `RuntimeUiGpuRenderer` 同帧上传合并、统一 `UiDrawData` 缓冲索引、按纹理合批与 `ShaderStruct`/反射缓存复用及双后端压测回归契约。

### Modified Capabilities
- `optional-runtime-ui`: 保持全部既有 RML/RCSS/输入/字形/离屏与叠层渲染契约不变，强化复杂动态 UI 的渲染桥效率与零额外同步提交保证。

## Impact

- **修改文件**：`Packages/RuntimeUI/Resources/Shaders/RuntimeUi.slang`、`Samples/PhysicsSandbox3D/CAResources/Shaders/RuntimeUi.slang`（及其编译产物）、`Packages/RuntimeUI/RuntimeUiGpuRenderer.cs`、可选轻微扩展 `Packages/RuntimeUI/RuntimeUiContext.cs`（仅只读指标/缓存协作）、`Test/GPUBackendTester/`（`TestRuntimeUiGpu` 补充 200+ 动态控件合批与像素一致性验证）及 `Tools/stage_engine_sdk.py`（自动随 SDK 同步更新后的 `RuntimeUi.slang` 与 `Cascaded.RuntimeUI.dll`）。
- **零侵入边界**：`Tools/CodeGen/interface-ids.lock`、`binding-methods.lock`、`bindable-audit.md` 与 `CRenderBackend` 公开接口 **0 变更**。
