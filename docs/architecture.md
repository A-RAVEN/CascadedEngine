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
| TimerSystem | 库 | 通用 | 已启用 | 计时器系统接口 |
| TimerSystem_Impl | 库 | 通用 | 已启用 | 计时器系统实现 |
| GeneralResources | 库 | 通用 | 已启用 | 通用资源系统（注册表 + 导入管线） |
| ExternalLib | 库 | 通用 | 已启用 | 外部库集成 |

### 渲染接口层 (Render Interface)

| 子项目 | 类型 | 后端域 | 状态 | 描述 |
|--------|------|--------|------|------|
| RenderInterface | 库 | 通用 | 已启用 | 跨后端渲染抽象：CRenderBackend、GPUGraph、GPUFrame |
| ShaderCompiler | 库 | 通用 | 已启用 | 着色器编译接口 |
| ShaderCompilerSlang | 库 | 通用 | 已启用 | Slang 着色器编译器（SPIR-V/DXIL 输出） |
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
| Samples/Ecs/Movement | 示例玩法包 | 通用 | 原型 | 移动系统、按 UUID 关联的场景副本、场景任务分块对照。由示例工程组合，宿主不引用此包 |
| Scripting/Game | 库 | 通用 | 已启用 | 游戏 C# 程序集（GameScripts，编 CAResources 用户 .cs） |
| EditorWeb | 前端 | 通用 | 已启用 | 编辑器网页前端（纯 TS+Vite）。详见 [`EditorWeb/README.md`](../EditorWeb/README.md) |
| CefWebView | 库 | 通用 | 已启用 | CEF 实时网页面板宿主（CEF 158.0.6 加速离屏 + 后端 pooled 纹理 + CEF 原生鼠标输入）；`ICefPanel` / `ICefPanelCallback` 绑定门面。运行时落 `<bin>/cef`（排除 `vulkan-1.dll` / `d3dcompiler_47.dll`），libcef delay-load |

### D3D12 后端 (D3D12 Backend)

| 子项目 | 类型 | 后端域 | 状态 | 描述 |
|--------|------|--------|------|------|
| D3D12RenderBackend | 库 | D3D12 | 已启用 | D3D12 渲染后端（参考实现） |

### Vulkan 后端 (Vulkan Backend)

| 子项目 | 类型 | 后端域 | 状态 | 描述 |
|--------|------|--------|------|------|
| VulkanRenderBackend | 库 | Vulkan | 未启用 | 旧版 Vulkan 后端（已废弃） |
| VulkanRenderBackendNew | 库 | Vulkan | 开发中 | 新版 Vulkan 后端（正在开发） |

### 测试项目 (Test Projects)

| 子项目 | 类型 | 后端域 | 状态 | 描述 |
|--------|------|--------|------|------|
| CoreTests | 可执行程序 | 通用 | 已启用 | 核心功能测试 |
| GPUBackendTester | 可执行程序 | 通用 | 已启用 | 后端/集成测试（--list/--test/--headless） |
| D3D12RenderBackendTester | 可执行程序 | D3D12 | 已启用 | D3D12 后端测试 |
| VulkanRendererBackendTester | 可执行程序 | Vulkan | 未启用 | Vulkan 后端测试 |

### 实验性项目 (Experimental)

| 子项目 | 类型 | 后端域 | 状态 | 描述 |
|--------|------|--------|------|------|
| DotNetHost | 可执行程序 | 通用 | 未启用 | .NET 宿主实验 |
| ShaderProcessor | 可执行程序 | 通用 | 未启用 | 着色器处理器工具 |

## 模块对外文档索引

与代码同目录的 README（对外能力/参数/退出码/示例）：

| 文档 | 内容 |
|------|------|
| [`Tools/CodeGen/README.md`](../Tools/CodeGen/README.md) | 绑定生成器能力边界、参数、退出码、示例 |
| [`CSharpHost/README.md`](../CSharpHost/README.md) | 接口编号表、环境变量表 |
| [`EditorWeb/README.md`](../EditorWeb/README.md) | 编辑器前端构建与协议 |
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
├── docs/                       # 项目文档（架构/方向/测试/调试/台账）
├── TODO/                       # 设计笔记（001…008，不构成要求）
├── Interface/                  # 接口模块（RenderInterface/ShaderCompiler/IOManager/TimerSystem）
├── Test/                       # 测试项目（CoreTests/GPUBackendTester/各后端 Tester）
├── CACore/                     # 核心模块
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
│              ThreadManager / TimerSystem / IO               │
└─────────────────────────────────────────────────────────────┘
```

## 编码规范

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
