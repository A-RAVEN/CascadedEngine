# CascadedEngine 架构与模块索引

首次阅读可从 [引擎设计手册](design.html) 了解一帧的执行路径、会话所有权和可选包边界。早期原生构建与渲染关系见 [2026 年 9 月架构图](architecture/cascaded-engine-architecture.html)。

> 本文件是项目架构参考与子项目索引（原 `docs/project-baseline.md`，2026-11-28 归并至此并去掉 spec-kit 基线壳）。
> 人类入口见根 [`README.md`](../README.md)；阶段方向见 [`ROADMAP.md`](ROADMAP.md)；生效规范见 `openspec/specs/`。
> 过期判据：下表模块目录都能 `Test-Path`；模块文档索引里的 README 路径都存在。

## 概述

CascadedEngine 是一个多后端渲染引擎，采用可插拔的图形后端架构。引擎使用 Render Graph (GPUGraph) 架构进行帧编排，支持 D3D12 和 Vulkan 两种渲染后端。C# 脚本/编辑器坐在原生直绑表面之上，**所有 C# 绑定由 CodeGen 生成**（见下「核心基础设施」）。

工程通过可选的 C# 接口分别注册预览和游戏管线。宿主管理视口输出与窗口呈现，网格绘制、深度和观察相机由独立的 Mesh3D 示例实现。[工程管线 API 与示例](project-rendering.md)

工程也可以通过 `IProjectModules` 登记托管能力。脚本版本持有创建计划，游戏会话持有实例，`GameUpdateContext.Modules` 提供只读查询。宿主按依赖顺序创建实例，在会话结束时逆序释放。详见[托管模块接入示例](game-modules.md)。

## 子项目索引

### 核心基础设施 (Core Infrastructure)

| 子项目 | 类型 | 后端域 | 状态 | 描述 |
|--------|------|--------|------|------|
| CACore | 库 | 通用 | 已启用 | 引擎核心：模块管理、反射、序列化、哈希、日志 |
| **Tools/CodeGen** | 构建期工具 | 通用 | 已启用 | **C# 绑定唯一来源**：`CA_BIND` 接口 → C ABI 函数表 + C# `[LibraryImport]` 包装；反射/序列化/哈希同源（libclang parser → 类型表 → 多发射器）。详见 [`Tools/CodeGen/README.md`](../Tools/CodeGen/README.md) |
| CSharpHost | 库 | 通用 | 已启用 | C# 宿主：hostfxr 拉起 .NET、函数表双向调用、登记表路由。详见 [`CSharpHost/README.md`](../CSharpHost/README.md) |
| ThreadManager | 库 | 通用 | 已启用 | 线程管理接口 |
| Profiler (`Interface/Profiler`) | 接口库 | 通用 | 已启用 | 原生插桩宏、采样点、运行时和采集后端契约 |
| ProfilerRuntime | 原生模块 | 通用 | 可选 | 宿主创建，集中管理后端选择、采样点注册与停止排空 |
| Profiler_Tracy | 原生静态模块 | CPU 采集 | 默认关闭 | Tracy v0.12.2 按需客户端，宿主按名称选择 `Tracy` |
| GeneralResources | 库 | 通用 | 已启用 | 通用资源系统（注册表 + 导入管线） |
| ExternalLib | 库 | 通用 | 已启用 | 外部库集成 |

### 渲染接口层 (Render Interface)

| 子项目 | 类型 | 后端域 | 状态 | 描述 |
|--------|------|--------|------|------|
| RenderInterface | 库 | 通用 | 已启用 | 跨后端渲染抽象：CRenderBackend、GPUGraph、GPUFrame |
| Rendering | 共享资源 | 通用 | 已启用 | 宿主呈现共享着色器（`ViewportCopy.slang`）与渲染公共资产 |
| ShaderCompiler | 库 | 通用 | 已启用 | 着色器编译接口 |
| ShaderCompilerSlang | 库 | 通用 | 已启用 | Slang 着色器编译器（SPIR-V/DXIL 输出与目标布局反射） |
| ShaderBuild | 库 | 通用 | 已启用 | 统一着色器模块收集、编译、缓存与增量依赖管理 |
| ShaderLibraryCompiler | 可执行程序 | 通用 | 已启用 | 构建期着色器库编译器（输出各后端 `.shLib` 与清单） |
| IOManager | 库 | 通用 | 已启用 | I/O 管理接口 |
| IOManager_FS | 库 | 通用 | 已启用 | 文件系统 I/O 实现 |

### 窗口与输入 (Window & Input)

| 子项目 | 类型 | 后端域 | 状态 | 描述 |
|--------|------|--------|------|------|
| WindowSystem | 库 | 通用 | 已启用 | 窗口系统（GLFW 实现） |
| IMGUIContext | 库 | 通用 | 已启用 | Dear ImGui 集成：ImDrawData → renderBackend/GPUGraph 渲染（零裸 API），多视口平台回调走 IWindowSystem |

### 脚本与编辑器 (Scripting & Editor)

| 子项目 | 类型 | 后端域 | 状态 | 描述 |
|--------|------|--------|------|------|
| Scripting/Managed | 库 | 通用 | 已启用 | 引擎 C# 程序集（含 UserScript 探针、场景框架、编辑器服务、CEF 面板宿主 `CefPanelHost` + 迷你 CDP 客户端） |
| Packages/Ecs | 可选 C# 库 | 通用 | 原型 | [World、带代数的实体句柄、稀疏集和双组件查询](../Packages/Ecs/README.md)，无引擎程序集依赖 |
| Packages/Jolt | 可选原生+C#包 | 通用 | 原型 | Jolt 物理世界与刚体模拟，原生模块经 C ABI 复用引擎 worker |
| Samples/Ecs/Movement | 示例玩法包 | 通用 | 原型 | 移动系统、按 UUID 关联的场景副本、场景任务分块对照。由示例工程组合，宿主不引用此包 |
| Scripting/Game | 库 | 通用 | 已启用 | 游戏 C# 程序集（GameScripts，编 CAResources 用户 .cs） |
| sdk/msbuild | MSBuild SDK | 通用 | 已启用 | 外部独立游戏工程统一 MSBuild 规则（`Cascaded.Game.{props,targets}`），按 `<CascadedPackages>` 解析只读 Engine SDK 托管与原生可选包 |
| Templates | 工程模板 | 通用 | 已启用 | `Empty`、`2D`、`3D` 三套外部独立工程模板（配合 `Tools/stage_engine_sdk.py` 与 `Tools/cascaded_project.py` 使用） |
| EditorWeb | 前端 | 通用 | 已启用 | 编辑器网页前端（纯 TS+Vite）。详见 [`EditorWeb/README.md`](../EditorWeb/README.md) |
| CefWebView | 库 | 通用 | 已启用 | CEF 实时网页面板宿主（CEF 158.0.6 加速离屏 + 后端 pooled 纹理 + CEF 原生鼠标输入）；`ICefPanel` / `ICefPanelCallback` 绑定门面。运行时落 `<bin>/cef`（排除 `vulkan-1.dll` / `d3dcompiler_47.dll`），libcef delay-load |

### D3D12 后端 (D3D12 Backend)

| 子项目 | 类型 | 后端域 | 状态 | 描述 |
|--------|------|--------|------|------|
| D3D12RenderBackend | 库 | D3D12 | 已启用 | D3D12 渲染后端（参考实现） |

### Vulkan 后端 (Vulkan Backend)

| 子项目 | 类型 | 后端域 | 状态 | 描述 |
|--------|------|--------|------|------|
| VulkanRenderBackendNew | 库 | Vulkan | 已启用 | 新版 Vulkan 渲染后端（与 D3D12 双后端并行） |

### 测试项目 (Test Projects)

| 子项目 | 类型 | 后端域 | 状态 | 描述 |
|--------|------|--------|------|------|
| Test/CoreTests | 可执行程序 | 通用 | 已启用 | 核心纯逻辑测试（序列化/哈希/反射/绑定形状/模块生命周期） |
| Test/GPUBackendTester | 可执行程序 | 通用 | 已启用 | 双后端与集成测试（--list/--test/--headless/--suite） |
| Test/ModuleLifecycle | 可执行程序 | 通用 | 已启用 | 跨 DLL 模块初始化中断与逆序卸载独立宿主测试 |
| Test/TaskSchedulerTests | 可执行程序 | 通用 | 已启用 | 原生任务调度、队列唤醒与同步 I/O 独立测试 |
| Test/ProfilerTests | 可执行程序 | 通用 | 已启用 | 跨模块性能插桩、重启排空与 Tracy 轨迹测试 |
| Test/AsyncMesh | 可执行程序 | 通用 | 已启用 | 异步网格加载与执行调度原型测试 |
| Test/RenderProbes | 内部探针头 | 通用 | 按需启用 | 渲染后端测试专用依赖追踪、同步轨迹与受控预算探针头，仅在 `CA_SHADER_LIFETIME_PROBES=ON` 时作为私有 include 目录注入 |

## 模块对外文档索引

与代码同目录的 README（对外能力/参数/退出码/示例）：

| 文档 | 内容 |
|------|------|
| [`Tools/CodeGen/README.md`](../Tools/CodeGen/README.md) | 绑定生成器能力边界、参数、退出码、示例 |
| [`CSharpHost/README.md`](../CSharpHost/README.md) | 接口编号表、环境变量表 |
| [`EditorWeb/README.md`](../EditorWeb/README.md) | 编辑器前端构建与协议 |
| [`ProfilerRuntime/README.md`](../ProfilerRuntime/README.md) | 原生插桩、后端接入和宿主停止顺序 |
| [`Profiler_Tracy/README.md`](../Profiler_Tracy/README.md) | 可选构建、连接本地采集器和导出轨迹 |
| [`Scripting/Managed/Editor/PROTOCOL.md`](../Scripting/Managed/Editor/PROTOCOL.md) | 编辑器服务协议（C#/TS 两侧唯一事实源） |
| [`docs/vulkan-api-docs/README.md`](vulkan-api-docs/README.md) | Vulkan API 参考 |

## 核心架构

### 1. 模块系统 (Module System)

**入口**: `CACore/CAModuleManager`

- 动态加载模块 DLL
- 工厂注册与实例创建
- 依赖注入与链接
- 统一生命周期管理（逆序 teardown）

**模块导出宏**: `CA_MODULE_INSTANCE(interface_type, implementation_type, instance_name)`

#### 原生性能采集

业务模块链接 `Profiler` 接口库。原生宿主用 `CA_ADD_MODULE(registry, ProfilerRuntime)` 登记唯一运行时，从模块管理器取得 `caprof::IRuntime`，并传入后端候选集合及所选名称。宿主和参与采集的 DLL 各自在本模块内绑定同一运行时。模块内指针只借用实例，运行时与后端都由宿主保持存活。

采样点按完整来源描述去重，运行时复制文本并分配带代际的 ID。同步作用域在原线程按后进先出结束，跨线程活动走独立的可选异步令牌。后端负责时间戳，帧标记只提供分组信息。应用可以通过编译定义裁剪插桩，也可以省略运行时、保留模块未绑定状态，或使用空的后端选择停用采集。指定的后端不存在或出现多个同名候选时，启动失败并给出诊断。

线程调度器通过同一接口分别记录任务执行、任务完成等待和工作线程队列等待。D3D12 与 Vulkan 的图执行阶段通过 `graph_probe` 转发 CPU 区间，既有提交探针和 Vulkan NVTX 注释可独立启停。这些路径共用阶段边界和既有图执行顺序。

带 `--with-tracy` 构建才会引入 `Profiler_Tracy`。支持该后端的宿主读取 `CASCADED_PROFILER=Tracy` 后启动本机按需客户端。清除此变量即可恢复停采，省略构建参数即可回到无 Tracy 依赖的构建。

C# 通过 CodeGen 生成的 IProfilerApi 使用同一运行时。宿主接收代际和能力通知，关闭时新采样不跨界。脚本版本独立持有简写缓存，静态 ProfilerMarker 只在首次启用或切换代际时注册文本。同步 ProfilerScope 采用 ref struct，跨线程活动使用单独的可选 ID。

关停先停止接纳，随后完成已接纳的工作、加入调用线程并确认排空，再清除模块绑定和按注册逆序销毁。所得排空计数非零时，宿主保留运行时、后端与相关模块，待活动结束后重试。Tracy 进程客户端在模块销毁后关闭，采样点元数据保留到客户端完全停止。

### 2. 渲染图架构 (Render Graph Architecture)

**入口**: `RenderInterface/GPUGraph`

```
GPUFrame
├── GPUGraph m_RenderGraph
│   ├── RenderPass[]      // 光栅化渲染通道
│   ├── ComputeBatch[]    // 计算批次
│   ├── GPUDataTransfers  // 数据上传
│   └── FinalizePass      // 呈现准备
└── ImageHandle[] m_PresentWindows  // 待呈现窗口
```

**数据流**: 上层构建 GPUFrame → GPUGraph 声明资源和 Pass → `CRenderBackend::ExecuteGraph()` 执行 → 后端翻译为 GPU 命令并提交。

### 3. 后端抽象 (Backend Abstraction)

**入口**: `RenderInterface/CRenderBackend`

核心接口方法：`ExecuteGraph()` / `CreateGPUBuffer()` / `CreateGPUTexture()` / `CreateShaderStruct()` / `GetWindowHandle()` / `AnyWindowRunning()`。

**这是愿意暴露给 C# 的抽象面**——不暴露裸 Vulkan/D3D12；C# 绑定经 CodeGen 投影这些接口。

### 4. 资源管理 (Resource Management)

- **长期资源**: 引用计数 (shared_ptr)
- **Graph 临时资源**: Graph 作用域生命周期
- **内存别名**: 非重叠生命周期的资源共享内存
- **GPU 资源句柄**: `ResourceHandleKeyData { name + uniqueID + threadID }`

## 目录结构

```
CascadedEngine/
├── CMakeLists.txt              # 顶层构建配置
├── README.md                   # 人类入口
├── CLAUDE.md                   # agent 规则 + 文档地图
├── openspec/                   # 规范与变更（specs / changes / archive）
├── docs/                       # 项目文档（架构/方向/测试/调试/台账/设计笔记 notes/）
├── Interface/                  # 接口模块（RenderInterface/ShaderCompiler/IOManager/Profiler）
├── Test/                       # 测试项目（CoreTests/GPUBackendTester/各后端 Tester）
├── CACore/                     # 核心模块
├── ProfilerRuntime/            # 可选的原生采集运行时
├── Profiler_Tracy/             # 默认关闭的 Tracy CPU 采集适配器
├── Tools/CodeGen/              # 绑定生成器（构建期 sidecar）
├── CSharpHost/                 # C# 宿主
├── CefWebView/                 # CEF 实时网页面板宿主（CEF 158.0.6 加速离屏）
├── Scripting/                  # C# 引擎/游戏程序集 + 编辑器服务
├── EditorWeb/                  # 编辑器网页前端
├── D3D12RenderBackend/         # D3D12 后端
├── VulkanRenderBackendNew/     # Vulkan 后端（新）
├── WindowSystem/               # 窗口系统
├── ShaderCompilerSlang/        # Slang 编译器
├── IMGUIContext/               # ImGui 集成
└── CAResources/                # 统一内容根（shader/图/模型/用户脚本混放）
```

## 技术栈版本

| 组件 | 版本 | 来源 |
|------|------|------|
| CMake | 3.12+ | 构建系统 |
| C++ | C++20 | 语言标准 |
| MSVC | VS2022（工具集 pin 14.44） | 编译器 |
| .NET | net8.0 | C# 脚本/编辑器 |
| Vulkan SDK | 1.2 | 图形 API |
| VulkanMemoryAllocator | v3.1.0 | GPU 内存管理 |
| D3D12MemoryAllocator | master | GPU 内存管理 (D3D12) |
| GLFW | 3.4 | 窗口管理 |
| Slang | - | 着色器编译 |
| fmt | 11.1.3 | 格式化库 |
| mimalloc | v3.0.8 | 内存分配器 |
| magic_enum | 0.9.7 | 枚举反射 |
| DirectXTex | mar2025 | 纹理处理 |
| WebView2 | 1.0.4370.26 | 编辑器网页控件 |

## 模块依赖关系

```
┌─────────────────────────────────────────────────────────────┐
│                      Application                            │
├─────────────────────────────────────────────────────────────┤
│                    D3D12RenderBackend                       │
│                    VulkanRenderBackendNew                   │
├──────────────────┬──────────────────┬──────────────────────┤
│  RenderInterface │  ShaderCompiler  │     WindowSystem     │
│                  │     Slang        │                      │
├──────────────────┴──────────────────┴──────────────────────┤
│                         CACore                              │
│  (ModuleManager, Reflection, Serialization, Logging)        │
├─────────────────────────────────────────────────────────────┤
│              ThreadManager / Profiler / IO                  │
└─────────────────────────────────────────────────────────────┘
```

## 编码规范

### 严禁破坏接口封装

**破坏接口封装是阻断项。** 在设计、实现或验收中发现越界，必须退回修正。功能可用、性能达标、测试通过或已有类似代码，都不能作为放行理由。

- 跨模块调用只能依赖公开契约。禁止通过私有头文件、向下转型到具体实现、跨模块 `friend` 或裸指针绕过契约，读写其他模块的内部状态。
- 通用接口只表达所属模块的能力。调用方的业务类型、第三方 SDK 约定、测试探针和故障注入开关不得进入通用契约。把专用接口放进公共目录，或改成动态查找，仍须遵守这一条。
- 资源的所有权、同步和状态记录由负责这些职责的模块统一管理。禁止为单个调用方另建提交路径，再手动修改既有系统的追踪记录。
- 公开接口不足时，先在职责所属模块补齐可复用的契约，说明资源归属、有效期、完成条件与失败行为，再实现接入。评审时核对依赖方向、状态写入者和受影响实现的验证结果。

例如，CEF 负责解释浏览器回调和共享句柄的有效期。通用渲染层应表达外部纹理导入、复制与完成条件，后端负责原生 API 互操作。不得向 `RenderInterface` 添加 CEF 专用类型，或让专用适配器绕过 `GPUGraph` 自行提交并清空资源依赖。

### 资源管理
- 使用 RAII 模式管理资源生命周期
- GPU 资源使用 VMA (Vulkan) 或 D3D12MA (D3D12) 分配
- 长期资源使用 `shared_ptr` 引用计数

### 日志与调试
- 使用 CACore 日志系统 (`DebugUtils.h`)
- 关键操作记录日志用于调试
- Vulkan 验证层在 Debug 模式启用

### 命名约定
- 接口类以 `I` 前缀 (如 `IWindowSystem`)
- 实现类无前缀 (如 `WindowSystem`)
- Vulkan 封装类以 `Vulkan` 前缀 (如 `VulkanGPUBuffer`)
- D3D12 封装类无特殊前缀

## 参考文档

- Vulkan Graphics Pipeline Library: https://docs.vulkan.org/samples/latest/samples/extensions/graphics_pipeline_library/
- VulkanMemoryAllocator: https://gpuopen-librariesandsdks.github.io/VulkanMemoryAllocator/html/
- D3D12RenderBackend: 作为 RenderInterface 实现参考
- VulkanRenderBackend: 作为 Vulkan API 使用参考
