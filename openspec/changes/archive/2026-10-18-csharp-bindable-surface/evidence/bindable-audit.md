# 可绑定面审计表

**口径（csharp-native-direct-binding 任务 2.1 换面）**：审计面 = **进入绑定面的公开方法**——`CA_BIND` 接口里的公开成员函数（含非纯虚 virtual 与非虚公开方法；构造 / 析构 / 运算符不算），逐条取类体按访问标号切段后**只数 public 段**；模板方法只在同文件写了 `CA_BIND_INSTANTIATE(方法名, …)` 时计一次（生成器按声明展开具体槽，审计按方法名一行）。`CA_BIND_SKIP` 的方法仍要有行（结论写"不可绑 + 本轮未实现/理由"）。解析实现见 `Tools/CodeGen/check_bindable_audit.py` 的 `header_methods`。

**范围（imgui-docking-sceneview 之后；cef-realtime-web-panel 3.1 加 CEF 面板两个接口）**：**18** 个接口 = 原生六类（`graphics_backend::CRenderBackend` / `graphics_backend::GPUGraph` / `graphics_backend::ShaderStruct` / `graphics_backend::GPUTexture` / `graphics_backend::WindowHandle` / `graphics_backend::GPUBuffer`）+ `graphics_backend::IReadbackToken` + 窗口两个（`cawindow::IWindow` / `cawindow::IWindowSystem`）+ 四个**反向接口**（`resource_management::IResource` / `resource_management::IResourceFactory` / `resource_management::ResourceImporter` / `resource_management::ResourceImporterProductions`，C# 实现 C++）+ 宿主层门面 `cs_script::IResourceRegistry`（C++ 宿主实现、C# 调）+ ImGui 绑定门面 `imgui_display::IImGui`（C++ 实现、C# 调）+ **反向帧回调** `imgui_display::IImGuiUI`（托管侧 C# 实现、C++ 每帧调）+ **CEF 面板门面** `cef_webview::ICefPanel`（C++ 实现、C# 调）+ **反向事件回调** `cef_webview::ICefPanelCallback`（C# 实现、CefWebView 模块调），合计 **191** 条公开方法。正反向的差别只在"谁实现"（见下面那张表），审计口径（进入绑定面的公开方法逐条一行）不变。过渡期桥五个接口的 28 条方法随 5.1 退役移出审计面（行同时删除，不是"放过"）。旧表的 `IShaderCompilerManager` / `IOManager` / `IResource` 三块随换面移出（它们不是本批绑定面的接口，行同时删除；不是"放过"）—— 其中 `IResource` 在 csharp-reverse-interface-binding 里作为**反向接口**重新进审计面，行按新形状重写。

| 接口 | 方法条数 | 所在头文件 |
|---|---|---|
| `graphics_backend::CRenderBackend` | 21 | `Interface/RenderInterface/header/CRenderBackend.h` |
| `graphics_backend::IReadbackToken` | 3 | `Interface/RenderInterface/header/CRenderBackend.h` |
| `graphics_backend::GPUGraph` | 25 | `Interface/RenderInterface/header/GPUGraph.h` |
| `graphics_backend::ShaderStruct` | 15 | `Interface/RenderInterface/header/ShaderStruct.h` |
| `graphics_backend::GPUTexture` | 3 | `Interface/RenderInterface/header/GPUTexture.h` |
| `graphics_backend::WindowHandle` | 3 | `Interface/RenderInterface/header/WindowHandle.h` |
| `graphics_backend::GPUBuffer` | 4 | `Interface/RenderInterface/header/GPUBuffer.h` |
| `cawindow::IWindow` | 24 | `WindowSystem/header/CAWindow/WindowSystem.h` |
| `cawindow::IWindowSystem` | 16 | `WindowSystem/header/CAWindow/WindowSystem.h` |
| `resource_management::IResource` | 2 | `GeneralResources/header/CAResource/IResource.h` |
| `resource_management::IResourceFactory` | 2 | `GeneralResources/header/CAResource/IResourceFactory.h` |
| `resource_management::ResourceImporter` | 4 | `GeneralResources/header/CAResource/ResourceImporter.h` |
| `resource_management::ResourceImporterProductions` | 3 | `GeneralResources/header/CAResource/ResourceImporter.h` |
| `cs_script::IResourceRegistry` | 13 | `Interface/ScriptHost/header/ScriptHost/IResourceRegistry.h` |
| `imgui_display::IImGui` | 52 | `IMGUIContext/header/IMGUIContext/IImGui.h` |
| `imgui_display::IImGuiUI` | 1 | `IMGUIContext/header/IMGUIContext/IImGuiUI.h` |
| `cef_webview::ICefPanel` | 30 | `CefWebView/header/CefWebView/ICefPanel.h` |
| `cef_webview::ICefPanelCallback` | 3 | `CefWebView/header/CefWebView/ICefPanel.h` |
| `cs_script::IProfilerControl` | 5 | `Interface/ScriptHost/header/ScriptHost/IProfilerControl.h` |
| `cs_script::ICommandBus` | 10 | `Interface/ScriptHost/header/ScriptHost/ICommandBus.h` |
| **合计** | **239** | |

**谁实现（csharp-reverse-interface-binding 2.3）**：绑定面第一次出现"实现方在托管侧"的接口。主表 105 行**逐行加一列会让既有行的固定列号（`可绑性` / `理由或建议`）全部移位**，判据（`check_bindable_audit.py` 按固定下标读这两列）与人工核对都会更容易读错；所以"谁实现"按接口单列一张表，行级结论仍在主表。**这一列就是本批要求的"谁实现"列**，每个接口恰好一行。

| 接口 | 谁实现 | 反向产物 | 说明 |
|---|---|---|---|
| `graphics_backend::CRenderBackend` / `GPUGraph` / `ShaderStruct` / `GPUTexture` / `WindowHandle` / `GPUBuffer` / `IReadbackToken` / `cawindow::IWindow` / `cawindow::IWindowSystem` | 引擎（C++） | 正向：`IDisposable` 表面类 + `<线形>Api_v2` 函数表 | C# 只调，不实现 |
| `resource_management::IResource` | **托管侧（C#）** | 反向：`ResourceBase` 抽象基类 + `<线形>Proxy` 代理 + 注册 glue | C# 覆写 `byte[] Serialize()`；`Deserialize` 本批排除（见主表该行） |
| `resource_management::IResourceFactory` | **托管侧（C#）**（C++ 原生也可继承 `IResourceFactory`） | 反向：`ResourceFactoryBase` 抽象基类 + `<线形>Proxy` 代理 + 注册 glue | C# 覆写 `GetResourceType()` / `ResourceBase Create()`；C++ 原生工厂走同一张工厂注册表 |
| `resource_management::ResourceImporter` | **托管侧（C#）**（C++ 原生导入器也实现它：两个着色器导入器） | 反向：`ResourceImporterBase` 抽象基类 + `<线形>Proxy` 代理 + 注册 glue | C# 覆写 `GetTags()` / `GetSourceDirectory()` / `GetDestDirectory()` / `Produce()`；拉取式：导入器只产对象、不注册（注册在管线） |
| `resource_management::ResourceImporterProductions` | **托管侧（C#）**（C++ 导入器用 `SingleResourceProductions`） | 反向：`ResourceImporterProductionsBase` 抽象基类 + `<线形>Proxy` 代理 + 注册 glue | C# 覆写 `HasNext()` / `NextPath()` / `NextResource()`；`NextResource` 交出的对象由管线包 `shared_ptr` 注册（单一强所有者） |
| `cs_script::IResourceRegistry` | **引擎（C++ 宿主）** | 正向：`IDisposable` 表面类 + `cs_script__IResourceRegistryApi_v2` 函数表 | C# 只调、不实现；实现委托 `ResourceManagingSystem`（注册表仍是资源对象单一强所有者，门面不持第二份强引用） |
| `imgui_display::IImGui` | **引擎（C++）** | 正向：`IDisposable` 表面类 + `imgui_display__IImGuiApi_v2` 函数表 | C# 只调、不实现；`ImGuiBinding` 在 IMGUIContext 模块里逐方法转发 `ImGui::`，实例经 `SetInterfaceInstance` 登记给 CSharpHost |
| `imgui_display::IImGuiUI` | **托管侧（C#）** | 反向：`ImGuiUIBase` 抽象基类 + `imgui_display__IImGuiUIProxy` 代理 + 注册 glue | C# 覆写 `void OnFrame()`；C++ 门控新帧路径每帧调一次（主线程，dockspace 之后 Render 之前），C++ 用反向函数表的 `ResolveImpl(句柄)` 取代理后经 `IMGUIContext::SetFrameCallback` 注入 |
| `cef_webview::ICefPanel` | **引擎（C++）** | 正向：`IDisposable` 表面类 + `cef_webview__ICefPanelApi_v2` 函数表 | C# 只调、不实现；`CefPanel` 在 CefWebView 模块里实现（CEF 宿主 + 后端帧落点 + 原生鼠标输入），link 阶段经 `SetInterfaceInstance` 登记成默认实例（编号 17） |
| `cef_webview::ICefPanelCallback` | **托管侧（C#）** | 反向：`ICefPanelCallbackBase` 抽象基类 + `cef_webview__ICefPanelCallbackProxy` 代理 + 注册 glue | C# 覆写 `OnFrameReady` / `OnLoadEnd` / `OnConsoleMessage`；C# 用生成的 `Create` 拿强句柄交给 `ICefPanel::SetCallback`（编号 16），CefWebView 每帧 `Pump` 末尾经宿主 `ResolveReverseInterface` 解出代理再回调（主线程） |
| `cs_script::IProfilerControl` | **引擎（C++ 编辑器宿主）** | 正向：`IDisposable` 表面类 + `cs_script__IProfilerControlApi_v2` 函数表 | C# 仅在 `Scripting.Editor.dll` 中调用，不进入纯运行时 `Scripting.Managed.dll`；`Editor/Main.cpp` 实现并在帧外执行排空/落盘/卸载 |
| `cs_script::ICommandBus` | **引擎（C++ 宿主）** | 正向：`IDisposable` 表面类 + `cs_script__ICommandBusApi_v2` 函数表 | 进入纯运行时 `Scripting.Managed.dll`，供编辑器与游戏脚本统一注册命令/CVar、只读查看待执行主线程请求及执行引擎命令；所有字符串返回方法均纯只读 |


**列定义**：`拷贝` = 该调用是否需要一次额外的内存拷贝（视图与按值不算）；`谁分配` = 过界内存的分配方（调用方给缓冲区 / 投影层分配 + 配对释放 / 引擎持有 + 只读视图 / `—` 表示不过界内存）；`可绑性` = `可绑` / `需快路` / `不可绑`；`不可绑` 必须在"理由或建议"列给出理由与建议。

| 接口::方法 | C++ 形状 | 投影形状 | 拷贝 | 谁分配 | 可绑性 | 理由或建议 | 失败上报方式 |
|---|---|---|---|---|---|---|---|
| `graphics_backend::CRenderBackend::ExecuteGraph` | `TaskScheduler*` + `castl::shared_ptr<GPUGraph> const&` | scheduler 经 `CA_BIND_INJECT(…, scheduler)` 由宿主钩子提供（不进 C ABI / 托管表面）；`shared_ptr` 参数 ⇒ 图对象句柄 | 无 | 投影层句柄 | 可绑（注入） | ② 的参数位置开的两条唯一通道之一；钩子名 `CAInject_CRenderBackend_ExecuteGraph_scheduler` | 错误码（句柄失效 / 空图） |
| `graphics_backend::CRenderBackend::ExecuteGraphWithResult` | `TaskScheduler*` + `castl::shared_ptr<GPUGraph> const&` → `GraphExecutionOutcome` | 调度器由宿主注入，图以句柄传递 | 值记录 | 生成镜像 | 可绑（注入） | 仅执行一次并返回状态、错误和已接纳提交数（MAT-07B） |
| `graphics_backend::CRenderBackend::GetTimingCapabilities` | `EGPUQueueType` → `GPUTimingCapabilities`（单 bool 纯标量记录） | 枚举按 `int32_t`，记录按值镜像 `<T>C` | 无 | — | 可绑 | 纯标量记录走镜像快速路径 | 不失败 |
| `graphics_backend::CRenderBackend::ExecuteGraphTimed` | `TaskScheduler*` + `shared_ptr<GPUGraph>` → `std::unique_ptr<IGPUGraphTiming>` | `—（不暴露）` | — | — | **不可绑** | 本轮未实现：返回位置是 `unique_ptr<IGPUGraphTiming>`，要让这条进表必须把第五个接口 `IGPUGraphTiming` 一并放进绑定面（连带它的容器返回）；脚本四个渲染用例不用计时。`CA_BIND_SKIP` 记本轮未实现 | 不暴露（无入口） |
| `graphics_backend::CRenderBackend::GetBackendIdentity` | `const` → `GPUBackendIdentity`（含 `castl::string`） | `—（不暴露）` | — | — | **不可绑** | P5 内置分析器 GPU 关联诊断身份查询，仅原生收集器使用，不进托管绑定面。`CA_BIND_SKIP` | 不暴露（无入口） |
| `graphics_backend::CRenderBackend::SampleClockCalibration` | `EGPUQueueType` → `GPUClockCalibrationSample`（含 `castl::string`） | `—（不暴露）` | — | — | **不可绑** | P5 内置分析器 GPU 时钟校准采样，仅原生收集器使用，不进托管绑定面。`CA_BIND_SKIP` | 不暴露（无入口） |
| `graphics_backend::CRenderBackend::Release` | 无参 | `—（不暴露）` | — | — | **不可绑** | ④ 语义越界：后端销毁由引擎模块生命周期决定；脚本侧释放走托管 `Dispose` 防线。`CA_BIND_SKIP` | 不暴露（无入口） |
| `graphics_backend::CRenderBackend::CreateGPUBuffer` | `GPUBufferDescriptor const&`（两个 `uint64_t` 公开记录）+ `EBufferUsageFlags` | 描述符按 blittable 指针传；返回 `GPUBuffer` 表面对象（已绑定接口按对象登记，句柄给目标类型表） | 无 | 投影层句柄 | 可绑 | 7.1（用户 2026-11-10 裁定）：`GPUBuffer` 已进绑定面；返回 `shared_ptr<GPUBuffer>` 走"已绑定接口按对象登记"，托管侧 `Dispose` 只放托管引用，原生对象由 `shared_ptr` 保活——生命周期跟随后端、跨图复用不需要重分配 | 返回 0 + 错误码 |
| `graphics_backend::CRenderBackend::CreateGPUBuffer` | `EBufferUsageFlags, uint64_t, uint64_t`（非纯虚便利重载） | 同上（同名重载第 2 槽 `_2`） | 无 | 投影层句柄 | 可绑 | 7.1：同上，重载两条各占一行 | 返回 0 + 错误码 |
| `graphics_backend::CRenderBackend::CreateGPUTexture` | `GPUTextureDescriptor const&` + `ETextureAccessTypeFlags` | 描述符按 blittable 指针传；返回句柄 | 无 | 投影层句柄 | 可绑 | 同 CreateGPUBuffer | 返回 0 + 错误码 |
| `graphics_backend::CRenderBackend::CreateRecordingGraph` | 无参数 → `castl::shared_ptr<GPUGraph>` | 目标实例的录制上下文，返回登记对象 | — | — | 可绑 | 追加时固定程序版本 | 错误码（原生异常） |
| `graphics_backend::CRenderBackend::CreateDeclaredShaderStruct` | 三个 NameHash 与声明内存窗 | 限定类型、模块、使用位置和逻辑字段契约 | UTF-8 及调用期间固定的字节 | 投影层句柄 | 可绑 | 由目标实例选择版本并完整校验 | 错误码（原生异常 1016） |
| `graphics_backend::CRenderBackend::CreateShaderBuffer` | ShaderStruct、字段路径及元素数 | 在指定实例上分配带版本和元素布局的缓冲 | 调用范围 | — | 可绑 | 强类型批量上传 | 1016 |
| `graphics_backend::CRenderBackend::CreateShaderStruct` | `cacore::NameHash const&` → `castl::shared_ptr<ShaderStruct>` | 名称走 UTF-8 两段；返回 `ShaderStruct` 句柄（目标类型表） | 一次（名称） | 投影层句柄 | 可绑 | 按名创建时原生端检查歧义，失败时保留诊断 | 返回 0 + 错误码（原生异常 1016） |
| `graphics_backend::CRenderBackend::FindShaderStructData` | `cacore::NameHash const&` → `ShaderCompilerSlang::ShaderStructData const*` | 记录两段式：`uint64 <M>Len(...)` + `Copy<M>(...)`，托管得序列化只读副本；空命中 `null` | 一次（整记录序列化） | 调用方给缓冲区 | 可绑 | ② 的返回位置**唯一例外**（design D8）；原 ② 结论按两段式通道重新归类 | 错误码（块头/载荷不符） |
| `graphics_backend::CRenderBackend::FindShaderRootStructData` | `cacore::PathHash const&` → 同上 | 同 `FindShaderStructData` | 一次 | 调用方给缓冲区 | 可绑 | 同上（按着色器路径查根结构） | 错误码 |
| `graphics_backend::CRenderBackend::GetWindowHandle` | `castl::shared_ptr<cawindow::IWindow>` → `castl::shared_ptr<WindowHandle>` | 入参是已绑定接口 ⇒ 窗口对象句柄；返回 `WindowHandle` 是已绑定接口 ⇒ 按对象登记发句柄 | 无 | 投影层句柄 | 可绑 | 2.4（D12）改判：`WindowHandle` 进表后两条 `shared_ptr` 都走既有机制（参数按句柄、返回按对象登记），解 SKIP | 返回 0 + 错误码 |
| `graphics_backend::CRenderBackend::AnyWindowRunning` | 返回 `bool` | `int32` | 无 | — | 可绑 | 布尔用 `int32` | 不失败 |
| `graphics_backend::CRenderBackend::WaitIdle` | 无参，阻塞 | `void` | 无 | — | 可绑 | 阻塞语义写进契约：会卡住调用线程 | 不失败 |
| `graphics_backend::CRenderBackend::Readback` | `ImageHandle const&` + `std::span<uint8_t>` → `std::unique_ptr<IReadbackToken>` | `—（不暴露）` | — | — | **不可绑** | 本轮未实现：`std::span` 是 design Non-Goals 点名的 GPU 查询批形状（另立批）。`CA_BIND_SKIP` 记本轮未实现 | 不暴露（无入口） |
| `graphics_backend::CRenderBackend::Readback` | `BufferHandle const&` + `std::span<uint8_t>` → 同上 | `—（不暴露）` | — | — | **不可绑** | 同上（重载两条各占一行） | 不暴露（无入口） |
| `graphics_backend::IReadbackToken::Wait` | 无参，阻塞直到 GPU 写完 | `void crb_token_wait(uint64)` | 无 | — | 可绑 | 阻塞语义：文档必须写明"会卡住调用线程" | 错误码（超时 / 令牌失效） |
| `graphics_backend::IReadbackToken::IsReady` | `const`，返回 `bool` | `int32` | 无 | — | 可绑 | 布尔用 `int32` | 不失败 |
| `graphics_backend::IReadbackToken::Reset` | 无参（幂等释放） | `void crb_token_reset(uint64)` | 无 | — | 可绑 | 幂等语义写进契约（重复调不报错） | 不失败 |
| `graphics_backend::GPUGraph::AddPass` | `RenderPass const&`（记录：私有成员 + `vector<ImageHandle>` 值类容器、`ShaderStructDic` 映射、`vector<DrawCallBatch>`） → 链式自返回 | 记录走序列化块（D11 三类元素）；C ABI 是 `uint8_t const* + len`；托管表面返回同一图对象（链式） | 一次（整记录序列化） | 调用方给缓冲区 | 可绑 | D11：`AddPass(RenderPass const&)` 是四个渲染用例的**唯一建图入口**，SKIP 即功能回退；记录需要 `CA_CODEGEN_FRIEND(RenderPass)`（2.2 加，不改签名） | 错误码（块头/载荷/对象句柄） |
| `graphics_backend::GPUGraph::ReserveShaderUpload` | GPUBuffer、元素数与首项 | 仅托管程序集内部接收临时写区指针，脚本使用受限 Span | 调用范围 | — | 可绑 | 强类型批量上传 | 1010 |
| `graphics_backend::GPUGraph::FinishShaderUpload` | bool commit | 仅在托管桥内发布或回滚 | 调用范围 | — | 可绑 | 强类型批量上传 | 1010 |
| `graphics_backend::GPUGraph::PendingUploadBytes` | 无参 | 查询未提交上传实际大小 | 调用范围 | — | 可绑 | 强类型批量上传 | 1010 |
| `graphics_backend::GPUGraph::Rast` | 同 `AddPass(RenderPass const&)` | 同左 | 一次 | 调用方给缓冲区 | 可绑 | 同左（同一入口的别名） | 错误码 |
| `graphics_backend::GPUGraph::AddPass` | `ComputeBatch const&`（记录：ShaderInfo + string + 三个 uint32 + vector<ComputeDispatch> + bool） → 链式自返回 | 记录走序列化块；托管返回同一图对象 | 一次 | 调用方给缓冲区 | 可绑 | 计算 pass 入口；记录字段若在生成期被判超界，本条改判并留修订记录（不在验收轮偷偷改） | 错误码 |
| `graphics_backend::GPUGraph::Comp` | 同 `AddPass(ComputeBatch const&)` | 同左 | 一次 | 调用方给缓冲区 | 可绑 | 同左 | 错误码 |
| `graphics_backend::GPUGraph::ScheduleData` | `ImageHandle const&, const void*, uint64_t, uint64_t, bool` → 链式自返回 | 内存窗投影（D2）：`uint8_t const* + uint64 长度`，托管收 `byte[]`；其余参数原样 | 无（同步拷贝） | 引擎图内上传持有区 | 可绑 | D2：桥的字节上传通道在原生面的等价形态 | 错误码 |
| `graphics_backend::GPUGraph::ScheduleData` | `BufferHandle const&` 版本同上 | 同左 | 无 | 同左 | 可绑 | 同左 | 错误码 |
| `graphics_backend::GPUGraph::AllocImage` | `ImageHandle const&, GPUTextureDescriptor const&` → 链式自返回 | 值类句柄 + 描述符镜像指针 | 无 | — | 可绑 | 图内图像分配 | 错误码 |
| `graphics_backend::GPUGraph::AllocBuffer` | `BufferHandle const&, GPUBufferDescriptor const&` → 链式自返回 | 值类句柄 + 描述符镜像指针 | 无 | — | 可绑 | 图内缓冲分配 | 错误码 |
| `graphics_backend::GPUGraph::Present` | `ImageHandle const&` → 链式自返回 | 值类句柄 | 无 | — | 可绑 | 呈现入口 | 错误码 |
| `graphics_backend::GPUGraph::Finalize` | `ImageHandle const&, ETextureAccessType` → 链式自返回 | 值类句柄 + 枚举 `int32_t` | 无 | — | 可绑 | 纹理用途转换 | 错误码 |
| `graphics_backend::GPUGraph::GetGraphStages` | 返回 `castl::vector<EGraphStageType> const&` | `—（不暴露）` | — | — | **不可绑** | 本轮未实现：返回位置容器的**托管**两段式读取（C ABI 侧有 `Len`/`Copy` 伴生，但托管表面没有对应通道；脚本渲染用例不需要它）。`CA_BIND_SKIP` 记本轮未实现 | 不暴露（无入口） |
| `graphics_backend::GPUGraph::GetRenderPasses` | 返回 `castl::deque<RenderPass> const&` | `—（不暴露）` | — | — | **不可绑** | 本轮未实现：返回位置的记录容器（D11 只定义记录**输入**方向；C++ 写路径对值类容器/映射不产出，硬发会让托管拿到缺字段的字节）。`CA_BIND_SKIP` 记本轮未实现 | 不暴露（无入口） |
| `graphics_backend::GPUGraph::GetRenderPassForWrite` | 返回 `RenderPass&`（非 const 引用 = 出参方向） | `—（不暴露）` | — | — | **不可绑** | 本轮未实现：出参方向的记录（本批只定义记录输入方向）；且"写穿原生对象"的语义未定义。`CA_BIND_SKIP` | 不暴露（无入口） |
| `graphics_backend::GPUGraph::GetComputePasses` | 返回 `castl::deque<ComputeBatch> const&` | `—（不暴露）` | — | — | **不可绑** | 本轮未实现：同 `GetRenderPasses`（返回位置记录容器） | 不暴露（无入口） |
| `graphics_backend::GPUGraph::GetDataTransfers` | 返回 `castl::vector<GPUDataTransfers> const&` | `—（不暴露）` | — | — | **不可绑** | 本轮未实现：元素记录 `GPUDataTransfers` 的形状（含 `DataReference` 搬运记录）不在本批序列化批登记范围 | 不暴露（无入口） |
| `graphics_backend::GPUGraph::StoresExternalColor` | `ImageHandle const&` → bool | 值类句柄，布尔返回 | 无 | — | 可绑 | 核对外部颜色附件是否写入并保留 | 错误码 |
| `graphics_backend::GPUGraph::HasPresentation` | 无参数 → bool | 布尔返回 | 无 | — | 可绑 | 核对是否登记呈现 | 错误码 |
| `graphics_backend::GPUGraph::GetPassIndices` | 返回 `castl::vector<uint32_t> const&` | 标量容器两段式（D13，1.6）：`Count` 查条数 + `Copy` 按定长缓冲逐字节拷；托管得 `uint[]`，空容器返回空数组 | 一次 | 调用方给缓冲区 | 可绑 | 1.6/2.4 改判：D13 开标量容器通道；3.1 的 `GetPassCount` 消费点由托管糖层 `GetPassIndices().Length` 承接 | 错误码（空容器不解引用） |
| `graphics_backend::GPUGraph::GetUploadDataHolder` | 返回 `UploadDataHolder const&` | `—（不暴露）` | — | — | **不可绑** | 本轮未实现：记录含 `void const*` 成员（不可序列化）。`CA_BIND_SKIP` | 不暴露（无入口） |
| `graphics_backend::GPUGraph::GetImageManager` | 返回 `GraphResourceManager<GPUTextureDescriptor> const&` | `—（不暴露）` | — | — | **不可绑** | 本轮未实现：模板化的内部资源管理器记录，无绑定形状。`CA_BIND_SKIP` | 不暴露（无入口） |
| `graphics_backend::GPUGraph::GetBufferManager` | 返回 `GraphResourceManager<GPUBufferDescriptor> const&` | `—（不暴露）` | — | — | **不可绑** | 同 `GetImageManager` | 不暴露（无入口） |
| `graphics_backend::GPUGraph::GetFinalizePass` | 返回 `FinalizePass const&` | `—（不暴露）` | — | — | **不可绑** | 本轮未实现：记录含 `map<ImageHandle, ETextureAccessType>`（键非 NameHash，D11 的 MUST NOT）。`CA_BIND_SKIP` | 不暴露（无入口） |
| `graphics_backend::ShaderStruct::SetValue` | `template<typename T> SetValue(NameHash const&, T const&, uint32_t)` | 显式实例化 `SetValue_float3` / `SetValue_float` / `SetValue_uint32_t`，托管出同名重载 | 一次（名称） | — | 可绑（实例化声明） | `CA_BIND_INSTANTIATE(SetValue, float3, float, uint32_t)` 保留数值语义，原生端按字段类型验证 | 错误码（原生异常 1015） |
| `graphics_backend::ShaderStruct::ValidateComplete` | 无参 | 检查使用位置必填元素 | 无 | — | 可绑 | 提交前定位缺失元素 | 错误码（原生异常 1015） |
| `graphics_backend::ShaderStruct::WriteLogical` | NameHash 路径、标量名及内存窗 | 紧密逻辑值 | 同步复制 | — | 可绑 | 校验坐标、类型、大小 | 错误码（原生异常 1015） |
| `graphics_backend::ShaderStruct::MatchesBufferLayout` | 字段路径和物理契约内存窗 | 核对所属实例的结构化缓冲元素布局 | 调用范围 | — | 可绑 | 强类型批量上传 | 1015 |
| `graphics_backend::ShaderStruct::ReadLogical` | NameHash 路径、标量名及分量序号 | 返回 uint64_t 位模式 | UTF-8 | — | 可绑 | 检查类型与下标 | 错误码（原生异常 1015） |
| `graphics_backend::ShaderStruct::ReadFloat` | `NameHash const&, uint32_t` → `float` | 名称两段 + 索引，返回浮点标量 | 一次（名称） | — | 可绑 | 原生端验证字段类型和索引 | 错误码（原生异常 1015） |
| `graphics_backend::ShaderStruct::Snapshot` | 无参数 → `castl::shared_ptr<ShaderStruct>` | 独立不可变版本，返回登记对象 | 一次（可达参数） | — | 可绑 | 托管录制时固定数据和资源 | 错误码（原生异常） |
| `graphics_backend::ShaderStruct::GetLayoutGeneration` | 返回 `uint64_t` | 无符号标量 | 无 | — | 可绑 | 同实例同库下识别本块目标布局的代际 | 无目标布局返回 0 |
| `graphics_backend::ShaderStruct::GetBufferStride` | `NameHash const&` → `uint32_t` | 名称两段，返回无符号标量 | 一次（名称） | — | 可绑 | 读取结构化缓冲字段的元素步长 | 错误码（原生异常 1015） |
| `graphics_backend::ShaderStruct::SetImage` | `NameHash const&, ImageHandle const&, GPUTextureView const&, uint32_t` → 链式自返回 | 名称两段 + 值类句柄 + 视图记录（纯标量）+ `uint32` | 一次（名称） | — | 可绑 | 纹理字段绑定 | 错误码 |
| `graphics_backend::ShaderStruct::SetImage` | `NameHash const&, castl::shared_ptr<GPUTexture> const&, uint32_t`（便利重载） | 名称两段 + 纹理对象句柄 + `uint32` | 一次 | 投影层句柄 | 可绑 | 指向已绑定接口 `GPUTexture` 的智能指针 ⇒ 句柄 | 错误码 |
| `graphics_backend::ShaderStruct::SetBuffer` | `NameHash const&, BufferHandle const&, uint32_t` → 链式自返回 | 名称两段 + 值类句柄 + `uint32` | 一次 | — | 可绑 | 缓冲字段绑定 | 错误码 |
| `graphics_backend::ShaderStruct::SetSampler` | `NameHash const&, TextureSamplerDescriptor const&, uint32_t` → 链式自返回 | 名称两段 + 采样器记录镜像指针 + `uint32` | 一次 | — | 可绑 | 采样器字段绑定（记录是 8 字段公开记录） | 错误码 |
| `graphics_backend::ShaderStruct::SetStruct` | `NameHash const&, castl::shared_ptr<ShaderStruct> const&, uint32_t` → 链式自返回 | 名称两段 + 子结构句柄 + `uint32` | 一次 | 投影层句柄 | 可绑 | 子结构按目标类型解析（同一接口的句柄） | 错误码 |
| `graphics_backend::ShaderStruct::GetStructTypeName` | 返回 `cacore::NameHash const&` | `—（不暴露）` | — | — | **不可绑** | 本轮未实现：返回位置的包装值（`NameHash const&`）——本批只定义包装值的入参方向；这条是诊断用，脚本不需要。`CA_BIND_SKIP` | 不暴露（无入口） |
| `graphics_backend::GPUTexture::GetDescriptor` | 返回 `GPUTextureDescriptor const&` | 记录镜像按值返回（`<T>C`） | 无 | — | 可绑 | 描述符是纯标量记录 | 不失败 |
| `graphics_backend::GPUTexture::SetName` | `castl::string const&` | `char const* + uint64 len`（UTF-8） | 一次 | 调用方 | 可绑 | 文本入参 | 错误码 |
| `graphics_backend::GPUTexture::GetName` | 返回 `castl::string const&` | 两段式（`Len` + `Copy`） | 一次 | 调用方给缓冲区 | 可绑 | 文本返回不许把内部指针交给 C# | 不失败 |
| `graphics_backend::WindowHandle::GetSizeSafe` | 返回 `uint2`（两个 `uint32_t` 的公开记录） | 记录镜像按值返回（`uint2C`） | 无 | — | 可绑 | 2.4（D12）：窗口尺寸从纯标量记录读，无句柄无容器 | 不失败 |
| `graphics_backend::WindowHandle::GetBackbufferDescriptor` | 返回 `GPUTextureDescriptor const&` | 序列化只读副本（`Len` + `Copy`，与 D8 同族；`const&` 即非拥有别名） | 一次（整记录序列化） | 调用方给缓冲区 | 可绑 | 2.4（D12）：后台缓冲描述符，托管拿到副本 | 错误码（块头/载荷不符） |
| `graphics_backend::WindowHandle::IsValid` | 非纯虚，返回 `bool` | `int32` | 无 | — | 可绑 | 2.4（D12）：非纯虚公开方法，批 A 既有形态 | 不失败 |
| `graphics_backend::GPUBuffer::ShaderStride` | 无参 | 返回当前强类型缓冲的 uint32_t 步长，普通缓冲返回零 | 调用范围 | — | 可绑 | 强类型批量上传 | 无 |
| `graphics_backend::GPUBuffer::GetDescriptor` | 返回 `GPUBufferDescriptor const&`（两个 `uint64_t` 公开记录） | 记录镜像按值返回（`GPUBufferDescriptorC`） | 无 | — | 可绑 | 7.1：缓冲描述符是非拥有只读别名，按公开记录镜像 | 不失败 |
| `graphics_backend::GPUBuffer::SetName` | `castl::string const&` | 名称走 UTF-8 两段 | 一次（名称） | 调用方给缓冲区 | 可绑 | 7.1：与 GPUTexture 同名方法同形 | 错误码（空名/长度） |
| `graphics_backend::GPUBuffer::GetName` | 返回 `castl::string const&` | 两段式 `<M>Len` + `Copy<M>` | 一次（名称） | 调用方给缓冲区 | 可绑 | 7.1：与 GPUTexture 同名方法同形 | 错误码 |
| `cawindow::IWindow::CloseWindow` | 无参 | `void` | 无 | — | 可绑 | 无形状问题 | 不失败 |
| `cawindow::IWindow::WindowShouldClose` | `const`，返回 `bool` | `int32` | 无 | — | 可绑 | 布尔用 `int32` | 不失败 |
| `cawindow::IWindow::ShowWindow` | 无参 | `void` | 无 | — | 可绑 | 无形状问题 | 不失败 |
| `cawindow::IWindow::SetWindowPos` | 两个 `int` | `int32, int32` | 无 | — | 可绑 | `int` 必须钉成 `int32_t` | 不失败 |
| `cawindow::IWindow::GetWindowPos` | `const`，两个 `int&` 出参 | `int32* outX, int32* outY` | 无 | 调用方 | 可绑 | 出参引用 ⇒ 指针 | 不失败 |
| `cawindow::IWindow::SetWindowSize` | 两个 `int` | `int32, int32` | 无 | — | 可绑 | 同 `SetWindowPos` | 不失败 |
| `cawindow::IWindow::GetWindowSize` | `const`，两个 `int&` 出参 | `int32* outX, int32* outY` | 无 | 调用方 | 可绑 | 同 `GetWindowPos` | 不失败 |
| `cawindow::IWindow::Focus` | 无参 | `void` | 无 | — | 可绑 | 无形状问题 | 不失败 |
| `cawindow::IWindow::GetWindowFocus` | `const`，返回 `bool` | `int32` | 无 | — | 可绑 | 布尔用 `int32` | 不失败 |
| `cawindow::IWindow::GetWindowMinimized` | `const`，返回 `bool` | `int32` | 无 | — | 可绑 | 布尔用 `int32` | 不失败 |
| `cawindow::IWindow::SetWindowName` | `castl::string const&` | `char const* + uint64 len`（UTF-8，不要求 NUL 结尾） | 一次 | 调用方 | 可绑 | 字符串走 UTF-8 + 长度 | 错误码（空指针 / 长度不合理） |
| `cawindow::IWindow::GetWindowName` | `const`，返回 `castl::string_view`（指向实现内部） | 两段式：`uint64 get_name_len()` + `copy_name(uint8_t* dst, uint64 cap)` | 一次 | 调用方给缓冲区 | 可绑 | `string_view` 的生命周期不受调用方控制 ⇒ **不许**把裸指针直接交给 C#；用两段式拷出 | 错误码 |
| `cawindow::IWindow::SetWindowAlpha` | `float` | `float` | 无 | — | 可绑 | 浮点按值 | 不失败 |
| `cawindow::IWindow::GetDpiScale` | `const`，返回 `float` | `float` | 无 | — | 可绑 | 浮点按值 | 不失败 |
| `cawindow::IWindow::GetNativeWindowHandle` | 返回 `void*` | `uint64`（不透明令牌） | 无 | — | 可绑 | 语义是"借出的窗口句柄"，C# 只能当不透明数、不得解引用 | 不失败 |
| `cawindow::IWindow::GetWindowSystem` | 返回 `IWindowSystem*`（裸指针，自引用/工厂语义不明） | `uint64`（**借用句柄**） | 无 | — | 可绑 | 2026-10-25 改判：返回的是**已 `CA_BIND` 接口**的裸指针，所有权在模块、本质是借用 ⇒ 投成借用句柄（kind 4），释放只清槽不销毁。见 `csharp-window-creation` 任务 5.3 / design D9 | 解出的指针不可用时报 1001 |
| `cawindow::IWindow::GetKeyState` | `int` + `int` → `bool` | `int32, int32` → `int32` | 无 | — | 可绑 | 布尔用 `int32` | 不失败 |
| `cawindow::IWindow::GetMouseX` | `const`，返回 `float` | `float` | 无 | — | 可绑 | 浮点按值 | 不失败 |
| `cawindow::IWindow::GetMouseY` | `const`，返回 `float` | `float` | 无 | — | 可绑 | 浮点按值 | 不失败 |
| `cawindow::IWindow::IsKeyDown` | `int` → `bool` | `int32` → `int32` | 无 | — | 可绑 | 布尔用 `int32` | 不失败 |
| `cawindow::IWindow::IsKeyTriggered` | `int` → `bool` | `int32` → `int32` | 无 | — | 可绑 | 布尔用 `int32` | 不失败 |
| `cawindow::IWindow::IsMouseDown` | `int` → `bool` | `int32` → `int32` | 无 | — | 可绑 | 布尔用 `int32` | 不失败 |
| `cawindow::IWindow::IsMouseUp` | `int` → `bool` | `int32` → `int32` | 无 | — | 可绑 | 布尔用 `int32` | 不失败 |
| `cawindow::IWindow::GetKeyTransitionCount` | `int, int` → `uint32_t` | int32, int32 → uint32 | 无 | 调用方 | 可绑 | 按来源与物理键读取转换计数 | 不失败 |
| `cawindow::IWindowSystem::NewWindow` | `castl::weak_ptr<IWindow>` 返回 | `uint64`（**弱句柄**：句柄表存弱引用，不抬高 `use_count`；对象析构后旧句柄按 1001 判失效） | 无 | 投影层持弱引用 | 可绑 | 原判 ② 有误：② 的定义是所有权不明的**裸指针**，`weak_ptr` 不是裸指针；弱引用语义可以由代际号 + `lock()` 表达（`csharp-window-creation` 1.4 已实现并在夹具上验过） | 错误码（1002 空指针 / 1001 句柄失效） |
| `cawindow::IWindowSystem::GetWindowCount` | `const`，返回 `int` | `int32` | 无 | — | 可绑 | `int` 钉成 `int32_t` | 不失败 |
| `cawindow::IWindowSystem::GetMonitorCount` | `const`，返回 `int` | `int32` | 无 | — | 可绑 | 同上 | 不失败 |
| `cawindow::IWindowSystem::GetMonitor` | `const`，`int` → `MonitorInfo`（实测：两个 `FloatRect` + 一个 `float`，递归纯标量记录） | `int32` → `MonitorInfoC`（递归镜像 + 嵌套字段路径的布局自检 + 按值返回） | 无 | — | 可绑 | 两个矩形与 DPI 逐字段生成（`FloatRect` / `MonitorInfo` 公开记录）；绑定层在调用原生实现**之前**用 `GetMonitorCount` 校验编号，负数/越界走错误码 1006，不许进原生 `clamp` | 错误码（无效 id，1006） |
| `cawindow::IWindowSystem::UpdateSystem` | 无参 | `void` | 无 | — | 可绑 | 每帧调一次的事件泵，由引擎调；脚本调也不破坏语义（幂等） | 不失败 |
| `cawindow::IWindowSystem::SetWindowFocusCallback` | `castl::function<void(IWindow*, bool)>` 回调 | 函数指针 + `void* user` + 内部注册号 + 注销伴生；回调首参是回调期间借用的 `IWindow` | 无 | 投影层保活表（GCHandle）+ 原生注册表 | 可绑 | 替换先装后销、置空/释放同时清原生注册与保活；回调期间 `IWindow` 可调用、返回即失效；重入与跨线程拒绝；异常下次主线程上报 | 统一错误通道（1003 异常 / 1004 重入 / 1005 跨线程） |
| `cawindow::IWindowSystem::SetCursorEnterCallback` | `castl::function<void(IWindow*, bool)>` | 函数指针 + `void* user` + 内部注册号 + 注销伴生；回调首参是回调期间借用的 `IWindow`，`bool` 按值 | 无 | 投影层保活表（GCHandle）+ 原生注册表 | 可绑 | 替换先装后销、置空/释放同时清原生注册与保活；回调期间 `IWindow` 可调用、返回即失效；重入与跨线程拒绝；异常下次主线程上报 | 统一错误通道（1003 / 1004 / 1005） |
| `cawindow::IWindowSystem::SetCursorPosCallback` | `castl::function<void(IWindow*, float, float)>` | 函数指针 + `void* user` + 内部注册号 + 注销伴生；回调首参是回调期间借用的 `IWindow`，两个 `float` 按值 | 无 | 投影层保活表（GCHandle）+ 原生注册表 | 可绑 | 替换先装后销、置空/释放同时清原生注册与保活；回调期间 `IWindow` 可调用、返回即失效；重入与跨线程拒绝；异常下次主线程上报 | 统一错误通道（1003 / 1004 / 1005） |
| `cawindow::IWindowSystem::SetMouseButtonCallback` | `castl::function<void(IWindow*, int, int, int)>` | 函数指针 + `void* user` + 内部注册号 + 注销伴生；回调首参是回调期间借用的 `IWindow`，三个 `int32` 按值 | 无 | 投影层保活表（GCHandle）+ 原生注册表 | 可绑 | 替换先装后销、置空/释放同时清原生注册与保活；回调期间 `IWindow` 可调用、返回即失效；重入与跨线程拒绝；异常下次主线程上报 | 统一错误通道（1003 / 1004 / 1005） |
| `cawindow::IWindowSystem::SetScrollCallback` | `castl::function<void(IWindow*, float, float)>` | 函数指针 + `void* user` + 内部注册号 + 注销伴生；回调首参是回调期间借用的 `IWindow`，两个 `float` 按值 | 无 | 投影层保活表（GCHandle）+ 原生注册表 | 可绑 | 替换先装后销、置空/释放同时清原生注册与保活；回调期间 `IWindow` 可调用、返回即失效；重入与跨线程拒绝；异常下次主线程上报 | 统一错误通道（1003 / 1004 / 1005） |
| `cawindow::IWindowSystem::SetWindowCloseCallback` | `castl::function<void(IWindow*)>` | 函数指针 + `void* user` + 内部注册号 + 注销伴生；回调首参是回调期间借用的 `IWindow`，只有一个借用窗口参数 | 无 | 投影层保活表（GCHandle）+ 原生注册表 | 可绑 | 替换先装后销、置空/释放同时清原生注册与保活；回调期间 `IWindow` 可调用、返回即失效；重入与跨线程拒绝；异常下次主线程上报 | 统一错误通道（1003 / 1004 / 1005） |
| `cawindow::IWindowSystem::SetWindowPosCallback` | `castl::function<void(IWindow*, float, float)>` | 函数指针 + `void* user` + 内部注册号 + 注销伴生；回调首参是回调期间借用的 `IWindow`，两个 `float` 按值 | 无 | 投影层保活表（GCHandle）+ 原生注册表 | 可绑 | 替换先装后销、置空/释放同时清原生注册与保活；回调期间 `IWindow` 可调用、返回即失效；重入与跨线程拒绝；异常下次主线程上报 | 统一错误通道（1003 / 1004 / 1005） |
| `cawindow::IWindowSystem::SetWindowSizeCallback` | `castl::function<void(IWindow*, float, float)>` | 函数指针 + `void* user` + 内部注册号 + 注销伴生；回调首参是回调期间借用的 `IWindow`，两个 `float` 按值 | 无 | 投影层保活表（GCHandle）+ 原生注册表 | 可绑 | 替换先装后销、置空/释放同时清原生注册与保活；回调期间 `IWindow` 可调用、返回即失效；重入与跨线程拒绝；异常下次主线程上报 | 统一错误通道（1003 / 1004 / 1005） |
| `cawindow::IWindowSystem::SetKeyCallback` | `castl::function<void(IWindow*, int, int, int, int)>` | 函数指针 + `void* user` + 内部注册号 + 注销伴生；回调首参是回调期间借用的 `IWindow`，四个 `int32` 按值 | 无 | 投影层保活表（GCHandle）+ 原生注册表 | 可绑 | 替换先装后销、置空/释放同时清原生注册与保活；回调期间 `IWindow` 可调用、返回即失效；重入与跨线程拒绝；异常下次主线程上报 | 统一错误通道（1003 / 1004 / 1005） |
| `cawindow::IWindowSystem::SetCharCallback` | `castl::function<void(IWindow*, uint32_t)>` | 函数指针 + `void* user` + 内部注册号 + 注销伴生；回调首参是回调期间借用的 `IWindow`，`uint32` 按值 | 无 | 投影层保活表（GCHandle）+ 原生注册表 | 可绑 | 替换先装后销、置空/释放同时清原生注册与保活；回调期间 `IWindow` 可调用、返回即失效；重入与跨线程拒绝；异常下次主线程上报 | 统一错误通道（1003 / 1004 / 1005） |
| `cawindow::IWindowSystem::GetSystemNativeHandle` | 返回 `void*` | `uint64`（不透明令牌） | 无 | — | 可绑 | 借出的系统句柄，C# 只能当不透明数 | 不失败 |
| `resource_management::IResource::Serialize` | `ca_io::WBatch*` 入参、`void` 返回（**反向**：C# 实现 `byte[] Serialize()`） | 函数表 + `void* user`：两段式 `SerializeLen(user)` + `SerializeCopy(user, dst, cap)`；代理分配缓冲 → `Write(实际写入数)` → `SubmitAndWait`（与 `TResource` 同构，批不跨界） | 一次（托管字节 → 原生缓冲） | 代理分配 + 批提交 | 可绑（反向） | csharp-reverse-interface-binding D6：C# 返回的 `{0xDE,0xAD,0xBE,0xEF}` 逐字节写进批；失败（C# 抛异常 / 非注册线程）→ 长度哨兵 `UINT64_MAX` → 代理中止且**不写**，错误落槽、下一次注册线程调用抛出 | 错误码（1012 反向实现异常 / 1005 非注册线程）；下一次调用抛 `cascaded_reverse::ReverseBindingError` |
| `resource_management::IResource::Deserialize` | `ca_io::IOBatch*` 入参 | `—（不暴露）` | — | — | **不可绑** | 本轮未实现：`IOBatch` 问不到剩余长度（`IResource.h` 逐字"IOBatch 问不到剩余长度"），反向读要先加长度查询（改接口 + 两实现 + 两测试桩）。`CA_BIND_SKIP(Deserialize, "本批不支持反向读，另立批")`；代理的 `Deserialize` 抛 1013 | 不暴露（无入口）；代理抛 `ReverseBindingError(1013)` |
| `resource_management::IResourceFactory::GetResourceType` | 返回 `castl::string`（**反向**） | 两段式 `<方法>Len(user)` + `Copy<方法>(user, dst, cap)`（UTF-8）；C# 公开方法返回 `string` | 一次（托管字符串 → 原生缓冲） | 代理分配（按长度问两次） | 可绑（反向） | 类型名由 C# 工厂给定；工厂注册表按这个字符串登记与查找 | 错误码（1012）；下一次调用抛 `ReverseBindingError` |
| `resource_management::IResourceFactory::Create` | 返回 `IResource*` 无参（**反向**） | 函数表槽返回 `void*`（C# 桥里先把 `ResourceBase` 包成原生 `IResourceProxy`，再把裸指针交回）；C# 公开方法返回 `ResourceBase` | 无 | 资源注册表（`shared_ptr` 单一所有者） | 可绑（反向） | 反向工厂只构造对象，注册由系统负责；Create 失败 MUST 抛异常（C# 返回 null 也转成异常），系统在包 `shared_ptr` / `RegisterResource` 前检查空指针，MUST NOT 注册空资源 | Create 抛 `resource_management::resource_creation_error`（含反向标识与原始文本）；Tester 用 `HasResource` 读数验"没注册空" |
| `resource_management::ResourceImporter::GetTags` | `const`，返回 `castl::string`（**反向**） | 两段式 `<方法>Len(user)` + `Copy<方法>(user, dst, cap)`（UTF-8）；C# 公开方法返回 `string` | 一次（托管字符串 → 原生缓冲） | 代理分配（按长度问两次） | 可绑（反向） | resource-importer-refactor D2/D6：标签只给管线日志与诊断用（"Vulkan;Slang" 这类），C# 导入器自己给出 | 错误码（1012）；下一次注册线程调用抛 `cascaded_reverse::ReverseBindingError` |
| `resource_management::ResourceImporter::GetSourceDirectory` | `const`，返回 `castl::string`（**反向**） | 两段式（同上） | 一次 | 代理分配 | 可绑（反向） | 声明导入器自己的源根；**空 = 跟随 `ScanSourceDirectory` 传入的根**（原生导入器从管线写的扫描上下文读，C# 实现读不到 ⇒ C# 导入器 MUST 自己声明目录） | 错误码（1012）；下一次调用抛 `ReverseBindingError` |
| `resource_management::ResourceImporter::GetDestDirectory` | `const`，返回 `castl::string`（**反向**） | 两段式（同上） | 一次 | 代理分配 | 可绑（反向） | 声明导入器自己的目标根；空 = 跟随资源系统的资源根（同上：C# 实现 MUST 自己声明） | 错误码（1012）；下一次调用抛 `ReverseBindingError` |
| `resource_management::ResourceImporter::Produce` | 无参，返回 `ResourceImporterProductions*`（**反向**） | 函数表槽返回 `void*`：C# 桥先把 `ResourceImporterProductionsBase` 用 `CreateProxy` 包成原生代理再交回；C++ 导入器直接 `new SingleResourceProductions` | 无 | 管线（`shared_ptr(ptr, delete)`，扫描结束即析构 → 代理析构 → `releaseUser` → GCHandle.Free） | 可绑（反向） | 拉取式入口：导入器只产对象、不注册；迭代器归管线所有；返回空迭代器（HasNext 恒假）表示本轮没有产出 | 错误码（1012 / 1005）；下一次注册线程调用抛 `ReverseBindingError` |
| `resource_management::ResourceImporterProductions::HasNext` | 无参，返回 `bool`（**反向**） | `int32`（布尔用 `int32`） | 无 | — | 可绑（反向） | 先问 `HasNext`，为真才取一条（`NextPath`/`NextResource`）；`HasNext` 为假之后 MUST NOT 再调那两个 | 错误码（1012）；下一次调用抛 `ReverseBindingError` |
| `resource_management::ResourceImporterProductions::NextPath` | 无参，返回 `castl::string`（**反向**） | 两段式（同上） | 一次 | 代理分配 | 可绑（反向） | 资源路径 = 注册键 = 落盘路径（相对资源根，例如 `VulkanShaderLibrary.shLib`）；只在 `HasNext` 为真时调用 | 错误码（1012）；下一次调用抛 `ReverseBindingError` |
| `resource_management::ResourceImporterProductions::NextResource` | 无参，返回 `IResource*`（**反向**） | 函数表槽返回 `void*`：C# 桥用 `CreateProxy` 把新 C# 资源包成原生代理（与 `IResourceFactory::Create` 同构），所有权交给管线 | 无 | 注册表（管线包 `shared_ptr(ptr, delete)` 后注册，单一强所有者） | 可绑（反向） | 逐条交出产出；管线对每条**先 `ReleaseResource(path)` 再 `RegisterResource`**（重导入替换，不 `get_or_create` 静默留旧）。`CreateProxy` 之后 `ReverseKeepAliveCount`==1、`ReleaseResource` 之后归 0；MUST NOT 用 `ResolveImpl`（新对象还没有代理/借用句柄） | 错误码（1012）；返回空指针时管线抛 `resource_creation_error`（MUST NOT 注册空资源） |
| `cs_script::IResourceRegistry::SetAutomaticSerialization` | 路径、uint64、bool | UTF-8 和登记代次与 int32 → int32 | 一次 | 调用方 | 可绑 | 按登记代次设置批量序列化，失效返回 false | 宿主异常 1014 |
| `cs_script::IResourceRegistry::RegisterFactory` | `castl::string const& typeName, uint64_t factoryHandle` | 类型名两段（`char const* + uint64`）+ `uint64` 句柄；宿主用生成登记表的 `ResolveImpl` 解析成借用指针后委托注册表既有句柄入口 | 一次（名称） | 调用方 | 可绑 | design D3：反向表缺失 / 句柄解析为空经错误通道点名；注册成功后强句柄处置权归注册表（注销 / 替换经 `release(handle)`，C# 不得在注册期间再释放同一句柄） | 错误通道（实现 catch 写 LastErrorCode/LastErrorText）：表缺失 → 1014；句柄解析空 → 1001 |
| `cs_script::IResourceRegistry::HasFactory` | `castl::string const& typeName`，`const`，返回 `bool` | 类型名两段；布尔投影 `int32` | 一次（名称） | 调用方 | 可绑 | 与注册表 `HasFactory` 读数一致 | 不失败 |
| `cs_script::IResourceRegistry::UnregisterFactory` | `castl::string const& typeName`，返回 `bool` | 类型名两段；布尔投影 `int32` | 一次（名称） | 调用方 | 可绑 | 注销时 `release(handle)` 放掉创建模块的强引用（反向代理析构）；无该类型返回 false | 不失败（无该类型返回 false） |
| `cs_script::IResourceRegistry::CreateResource` | `castl::string const& typeName, castl::string const& path` | 两个名称两段（类型名 + 路径） | 两次（名称） | 调用方 | 可绑 | design D2 同路径守卫：已有条目先经 1014 拒绝（点名「路径已存在，先释放再新建」）；委托注册表 `CreateResource`（查工厂 → Create → 注册），MUST NOT 调 Deserialize | 错误通道：未注册类型 / Create 失败 / 同路径 → 1014 |
| `cs_script::IResourceRegistry::HasResource` | `castl::string const& path`，`const`，返回 `bool` | 路径两段；布尔投影 `int32` | 一次（名称） | 调用方 | 可绑 | 与注册表读数一致 | 不失败 |
| `cs_script::IResourceRegistry::ReleaseResource` | `castl::string const& path`，返回 `bool` | 路径两段；布尔投影 `int32` | 一次（名称） | 调用方 | 可绑 | 放掉注册表唯一强引用（反向代理析构 → `releaseUser` → GCHandle.Free）；无该路径返回 false | 不失败（无该路径返回 false） |
| `cs_script::IResourceRegistry::SerializeAll` | 无参，返回 `void` | `void` | 无 | — | 可绑 | 无条件全量落盘（导入器批规矩）；反向 `Serialize` 抛异常时首次该资源落盘缺席、错误落代理槽，下一次经该代理的调用抛出 | 错误通道：反向 Serialize 异常（1012 标识 + 原始文本）在第二次调用被门面转 1014 |
| `cs_script::IResourceRegistry::GetResourceRootPath` | `const`，返回 `castl::string` | 返回两段式（`Len` + `Copy`），文本返回不许把内部指针交给 C# | 一次 | 调用方给缓冲区 | 可绑 | 与 C++ 直调 `ResourceManagingSystem` 逐字相同 | 不失败 |
| `cs_script::IResourceRegistry::GetResourceFullPath` | `const`，`castl::string const& path` → `castl::string` | 路径入参两段 + 返回两段式（`Len` + `Copy`） | 两次（路径入参 + 返回缓冲） | 调用方给缓冲区 | 可绑 | 与 C++ 直调 `GetResourceFullPath` 逐字相同 | 不失败 |
| `cs_script::IResourceRegistry::BeginScriptReload` | 无参，返回 `void` | 无参数 | 无 | 宿主 | 可绑 | 暂存游戏版本初始化期间改动的工厂和资源 | 嵌套切换经错误通道报告 1014 |
| `cs_script::IResourceRegistry::EndScriptReload` | `bool commit`，返回 `void` | 布尔参数 | 无 | 宿主 | 可绑 | 提交登记或恢复原工厂、句柄及资源 | 无活动切换经错误通道报告 1014 |
| `cs_script::IResourceRegistry::ResourceRegistration` | `castl::string const& path, uint64_t resourceHandle` → `uint64_t` | 路径 UTF-8 两段和借用编号 | 一次 | 宿主借用 | 可绑 | 返回与代理匹配的路径登记代次，失效或不匹配返回零 | 登记表不可用经错误通道报告 1014 |
| `imgui_display::IImGui::SliderFloat` | 标签与三个 float | UTF-8 与三个 float → float | 一次 | 调用方 | 可绑 | 浮点滑块 | 不失败 |
| `imgui_display::IImGui::SliderInt` | 标签与三个 int32 | UTF-8 与三个 int32 → int32 | 一次 | 调用方 | 可绑 | 整数滑块 | 不失败 |
| `imgui_display::IImGui::ColorEdit` | 标签、ColorValue、bool | UTF-8 和四分量记录与 int32 → 四分量记录 | 一次 | 调用方 | 可绑 | 颜色选择 | 不失败 |
| `imgui_display::IImGui::Begin` | `castl::string const&` + `int32_t flags` → `bool` | 标题 UTF-8 两段（`char const* + uint64`）+ `int32` → `int32` | 一次（标题） | 调用方 | 可绑 | imgui-editor-framework 首批：ImGui 窗口入口；`flags` 原样交给 `ImGui::Begin`（0 = 默认），返回是否展开 | 不失败 |
| `imgui_display::IImGui::End` | 无参 | `void` | 无 | — | 可绑 | 与 `Begin` 配对的收窗；`Begin` 返回 false 时也必须调 | 不失败 |
| `imgui_display::IImGui::Button` | `castl::string const&` → `bool` | 标签 UTF-8 两段 → `int32` | 一次（标签） | 调用方 | 可绑 | 转发 `ImGui::Button`；返回本帧是否点击（按下并在按钮内释放） | 不失败 |
| `imgui_display::IImGui::TextWrapped` | 文本 | UTF-8 地址与长度 | 一次 | 调用方 | 可绑 | 按面板剩余宽度换行，显示原始文本 | 不失败 |
| `imgui_display::IImGui::EmbeddedPress` | 输入 | int64 | 一次 | 无 | 可绑 | 嵌入视图按压编号，释放帧取负，取消为零 | 不失败 |
| `imgui_display::IImGui::ItemHovered` | 输入 | bool | 一次 | 无 | 可绑 | 上一控件的鼠标悬停命中 | 不失败 |
| `imgui_display::IImGui::ItemActive` | 输入 | bool | 一次 | 无 | 可绑 | 最近控件是否仍处于交互中 | 不失败 |
| `imgui_display::IImGui::InteractionCancelled` | 输入 | bool | 一次 | 无 | 可绑 | 本帧失焦或取消 | 不失败 |
| `imgui_display::IImGui::PrimaryDown` | 输入 | bool | 一次 | 无 | 可绑 | 主键按下状态 | 不失败 |
| `imgui_display::IImGui::Text` | `castl::string const&` | 文本 UTF-8 两段 | 一次（文本） | 调用方 | 可绑 | 转发未格式化文本（`TextUnformatted`），标签里的 `%` 不当格式串 | 不失败 |
| `imgui_display::IImGui::Checkbox` | `castl::string const&` + `bool`（C++ 侧 `bool*` 出参改成按值入、按新值返回） | 标签 UTF-8 两段 + `int32` 布尔 → `int32` 新值 | 一次（标签） | 调用方 | 可绑 | design D2 的出参→返回约定：托管表面是 `bool Checkbox(string label, bool value)`，返回值是勾选后的值 | 不失败 |
| `imgui_display::IImGui::SceneView` | `castl::string const&` + `int32_t` + `castl::shared_ptr<GPUTexture> const&` → `imgui_display::SceneViewRect`（四 float 纯标量记录） | 标题 UTF-8 两段 + `int32` + 纹理对象句柄 → 返回 `SceneViewRectC`（16 字节镜像 + 逐字段布局自检） | 一次（标题） | 调用方 | 可绑 | imgui-docking-sceneview D3：外部纹理按对象句柄过界；返回纯标量记录（裸接口 `GPUTexture const&` 与 typedef `cawindow::FloatRect` 返回都被生成器拒绝，见 evidence/4.1-生成器探针.txt）；零尺寸显式跳过、不静默绑字体纹理 | 不失败 |
| `imgui_display::IImGui::InputFloat` | `castl::string const&` + `float` → `float` | UTF-8 标签 + 单精度值 → 单精度值 | 一次（标签） | 调用方 | 可绑 | 编辑器 Inspector 的 Position 分量 | 不失败 |
| `imgui_display::IImGui::Selectable` | `castl::string const&` + `bool` → `bool` | UTF-8 标签 + 当前选中态 → 是否点击 | 一次（标签） | 调用方 | 可绑 | Hierarchy 实体行 | 不失败 |
| `imgui_display::IImGui::SameLine` | 无参、`void` 返回 | 无参 → void | 无 | 无 | 可绑 | 同行排列操作 | 不失败 |
| `imgui_display::IImGui::SeparatorText` | `castl::string const&` → `void` | UTF-8 标签 → void | 一次（标签） | 调用方 | 可绑 | 面板分组标题 | 不失败 |
| `imgui_display::IImGui::InputTextOnEnter` | 两个 `castl::string const&` → bool | 两对 UTF-8 地址与长度 → int32 | 每个参数一次 | 调用方 | 可绑 | 单行输入，Enter 确认 | 不失败 |
| `imgui_display::IImGui::InputText` | 两个 `castl::string const&` → bool | 两对 UTF-8 地址与长度 → int32 | 每个参数一次 | 调用方 | 可绑 | 单行实时输入，每次编辑返回 true 并通过 `AcceptedText` 读取 | 不失败 |
| `imgui_display::IImGui::AcceptedText` | 无参 → `castl::string` | UTF-8 取长与复制 | 两次 | 显示侧 | 可绑 | 无副作用地读取上一输入控件确认的文本 | 不失败 |
| `imgui_display::IImGui::LastItemRect` | 无参 → `imgui_display::ItemRect`（四 float 纯标量记录） | 无参 → `ItemRectC`（16 字节镜像 + 逐字段布局自检） | 无 | 调用方 | 可绑 | 返回上一个 ImGui 控件相对主视口的布局矩形（`GetItemRectMin/Size`），供编辑器工具栏/状态观测零硬编码读取 | 不失败 |
| `imgui_display::IImGui::BeginMainMenuBar` | 无参 → `bool` | 无参 → `int32` | 无 | 调用方 | 可绑 | 转发 `ImGui::BeginMainMenuBar`，开启主视口顶部主菜单栏 | 不失败 |
| `imgui_display::IImGui::EndMainMenuBar` | 无参 → `void` | 无参 → `void` | 无 | 无 | 可绑 | 转发 `ImGui::EndMainMenuBar`（仅 `BeginMainMenuBar` 为真时配对调用） | 不失败 |
| `imgui_display::IImGui::BeginMenu` | `castl::string const&` + `bool` → `bool` | 标签 UTF-8 两段 + `int32` → `int32` | 一次（标签） | 调用方 | 可绑 | 转发 `ImGui::BeginMenu` | 不失败 |
| `imgui_display::IImGui::EndMenu` | 无参 → `void` | 无参 → `void` | 无 | 无 | 可绑 | 转发 `ImGui::EndMenu` | 不失败 |
| `imgui_display::IImGui::MenuItem` | `castl::string const&` + `bool` + `bool` → `bool` | 标签 UTF-8 两段 + 两个 `int32` → `int32` | 一次（标签） | 调用方 | 可绑 | 转发 `ImGui::MenuItem` | 不失败 |
| `imgui_display::IImGui::Separator` | 无参 → `void` | 无参 → `void` | 无 | 无 | 可绑 | 转发 `ImGui::Separator` | 不失败 |
| `imgui_display::IImGui::BeginDisabled` | `bool` → `void` | `int32` → `void` | 无 | 无 | 可绑 | 转发 `ImGui::BeginDisabled` | 不失败 |
| `imgui_display::IImGui::EndDisabled` | 无参 → `void` | 无参 → `void` | 无 | 无 | 可绑 | 转发 `ImGui::EndDisabled` | 不失败 |
| `imgui_display::IImGui::BeginTopBar` | `castl::string const&` + `float` → `bool` | ID UTF-8 两段 + `float` → `int32` | 一次（ID） | 调用方 | 可绑 | 经 `ImGui::BeginViewportSideBar` 预留顶部工具栏区域，不暴露 viewport 或 dockspace | 不失败 |
| `imgui_display::IImGui::EndTopBar` | 无参 → `void` | 无参 → `void` | 无 | 无 | 可绑 | 与 `BeginTopBar` 配对结束顶部工具栏 | 不失败 |
| `imgui_display::IImGui::SetCursorPosX` | `float` → `void` | `float` → `void` | 无 | 无 | 可绑 | 转发 `ImGui::SetCursorPosX`，供工具栏居中排布 | 不失败 |
| `imgui_display::IImGui::ContentRegionWidth` | 无参 → `float` | 无参 → `float` | 无 | 无 | 可绑 | 返回 `ImGui::GetContentRegionAvail().x` | 不失败 |
| `imgui_display::IImGui::FocusWindow` | `castl::string const&` → `void` | 窗口名 UTF-8 两段 → `void` | 一次（窗口名） | 调用方 | 可绑 | 转发 `ImGui::SetWindowFocus`，按窗口标题置前/聚焦 | 不失败 |
| `imgui_display::IImGui::RequestResetDockLayout` | 无参 → `void` | 无参 → `void` | 无 | 无 | 可绑 | 请求 C++ `IMGUIContext` 下一帧按默认规则重建 dock 布局，不向 C# 泄露任何 dock 节点 ID | 不失败 |
| `imgui_display::IImGui::WantTextInput` | 无参 → `bool` | 无参 → `int32` | 无 | 无 | 可绑 | 转发 `ImGui::GetIO().WantTextInput`，供托管侧在输入框编辑期间隔离快捷键 | 不失败 |
| `imgui_display::IImGui::KeyChordPressed` | `int32_t, bool, bool, bool` → `bool` | `int32` + 三个 `int32` → `int32` | 无 | 无 | 可绑 | 通用组合键查询（GLFW 键码 + 精确 Ctrl/Shift/Alt 修饰键判定，`!superDown`），不耦合具体编辑器命令 | 不失败 |
| `imgui_display::IImGui::BeginDragDropTextSource` | `castl::string const&, castl::string const&, castl::string const&` → `bool` | 三个 UTF-8 两段 → `int32` | 三次（类型/载荷/预览） | 调用方 | 可绑 | 通用 Dear ImGui 文本拖放源（一次性配对 `BeginDragDropSource`/`SetDragDropPayload`/`EndDragDropSource`，空载荷传 `nullptr,0`，拒绝空/下划线开头/超 31 字节类型名） | 不失败（非法类型返回 false） |
| `imgui_display::IImGui::AcceptDragDropTextTarget` | `castl::string const&` → `bool` | 类型名 UTF-8 两段 → `int32` | 一次（类型） | 调用方 | 可绑 | 通用 Dear ImGui 文本拖放目标（一次性配对 `BeginDragDropTarget`/`AcceptDragDropPayload`/`EndDragDropTarget`，投递载荷在 End 前存入 `m_AcceptedText` 由 `AcceptedText()` 读取） | 不失败（未投递或非法类型返回 false） |
| `imgui_display::IImGui::Indent` | `float` → `void` | `float` → `void` | 无 | 无 | 可绑 | 转发 `ImGui::Indent(width)`（非正或非有限宽度安全忽略，避免 Dear ImGui 零宽默认缩进错配） | 不失败 |
| `imgui_display::IImGui::Unindent` | `float` → `void` | `float` → `void` | 无 | 无 | 可绑 | 转发 `ImGui::Unindent(width)`（非正或非有限宽度安全忽略） | 不失败 |
| `imgui_display::IImGui::KeyModifiers` | 无参 → `uint32_t` | 无参 → `uint32` | 无 | 无 | 可绑 | 返回当前 Dear ImGui 修饰键位掩码（`Ctrl=1`、`Shift=2`、`Alt=4`），纯 IO 状态转发、零编辑器业务耦合 | 不失败 |
| `imgui_display::IImGui::SetNextWindowInitialSize` | `float, float` → `void` | `float, float` → `void` | 无 | 无 | 可绑 | 转发 `ImGui::SetNextWindowSize(..., ImGuiCond_FirstUseEver)`，通用窗口初始尺寸原语 | 不失败 |
| `imgui_display::IImGui::IsWindowFocused` | 无参 → `bool` | 无参 → `int32` | 无 | 无 | 可绑 | 转发 `ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)`，通用窗口焦点查询原语 | 不失败 |
| `imgui_display::IImGui::ProgressBar` | `float` + `castl::string const&` → `void` | `float` + UTF-8 → `void` | 一次 | 调用方 | 可绑 | 转发 `ImGui::ProgressBar`，通用进度条原语 | 不失败 |
| `imgui_display::IImGui::BeginTable` | `castl::string const&` + `int32_t` → `bool` | UTF-8 + `int32` → `int32` | 一次 | 调用方 | 可绑 | 转发 `ImGui::BeginTable`，通用多列表格原语 | 不失败 |
| `imgui_display::IImGui::TableNextRow` | 无参 → `void` | 无参 → `void` | 无 | 无 | 可绑 | 转发 `ImGui::TableNextRow`，通用表格行原语 | 不失败 |
| `imgui_display::IImGui::TableNextColumn` | 无参 → `bool` | 无参 → `int32` | 无 | 无 | 可绑 | 转发 `ImGui::TableNextColumn`，通用表格列原语 | 不失败 |
| `imgui_display::IImGui::EndTable` | 无参 → `void` | 无参 → `void` | 无 | 无 | 可绑 | 转发 `ImGui::EndTable`，配对结束表格 | 不失败 |
| `imgui_display::IImGui::StackedBarChart` | `string, float, float, float, float, int32_t, string` → `int32_t` | UTF-8 + 标量 → `int32` | 一次 | 调用方 | 可绑 | 通用多序列堆叠柱状图 `ImDrawList` 控件，返回点击柱索引或 -1，零业务耦合 | 不失败 |
| `imgui_display::IImGuiUI::OnFrame` | 无参、`void` 返回（**反向**：C# 实现 `OnFrame()`） | 函数表槽 `void (*OnFrame)(void* user)` + 一个不透明 `user`（第五类形状：一张函数表 + 一个 user） | 无 | 代理分配保活（`GCHandle`，代理析构时 `releaseUser` 释放） | 可绑（反向） | imgui-docking-sceneview D1：C# 实现、C++ 门控新帧路径每帧调一次（主线程，dockspace 之后 Render 之前）；C# 抛异常落代理错误槽，下一次注册线程调用抛 `ReverseBindingError` | 错误码（1012 反向实现异常 / 1005 非注册线程）；下一次调用抛 `cascaded_reverse::ReverseBindingError` |
| `cef_webview::ICefPanel::Create` | `int32_t, int32_t, castl::string const&` → `bool` | 宽高 `int32` + URL 两段 → `int32` 布尔 | 一次（URL） | 调用方 | 可绑 | cef-realtime-web-panel 3.1/3.3：懒初始化 CEF 并建浏览器（宽高是**首帧前的初始视图尺寸**，随后由 `Resize` 跟随面板内容区）；失败必须返回 false 且 `LastError()` 点名原因，面板显示显式错误态（spec MUST，不许黑图） | 返回 false + `LastError()` 文本 |
| `cef_webview::ICefPanel::Destroy` | 无参 | `void` | 无 | — | 可绑 | 关浏览器（幂等）；CEF 进程级关闭挂模块 Release（生命周期挂在引擎 Shutdown 上） | 不失败 |
| `cef_webview::ICefPanel::Resize` | `int32_t, int32_t` | 两个 `int32` | 无 | — | 可绑 | cef-realtime-web-panel 3.3：视图尺寸跟随面板内容区（物理像素），内部 `CefBrowserHost::WasResized()`；尺寸未变零行为；建浏览器之前调用只改初始尺寸 | 不失败（非正尺寸忽略） |
| `cef_webview::ICefPanel::ViewWidth` | 返回 `int32_t` | `int32` | 无 | — | 可绑 | 3.3：当前 CEF 视图宽（物理像素）；输入映射与测试判据按它换算，不写死 1280×720 | 不失败 |
| `cef_webview::ICefPanel::ViewHeight` | 返回 `int32_t` | `int32` | 无 | — | 可绑 | 3.3：当前 CEF 视图高（物理像素）；与 `ViewWidth` 同义 | 不失败 |
| `cef_webview::ICefPanel::Navigate` | `castl::string const&` | URL 两段 | 一次（URL） | 调用方 | 可绑 | 测试与壳的页面切换（D1a 动态页 ↔ assets.html）；空串忽略 | 不失败（空主框架时写日志） |
| `cef_webview::ICefPanel::Pump` | 无参 | `void` | 无 | — | 可绑 | spec MUST：`CefDoMessageLoopWork` 并入引擎主循环每帧调用；事件回调在返回前分派完（主线程） | 不失败 |
| `cef_webview::ICefPanel::LatestTexture` | 返回 `castl::shared_ptr<GPUTexture>` | 返回已绑定接口 ⇒ 按对象登记发句柄（托管侧 `GPUTexture` 表面对象） | 无 | 投影层句柄 | 可绑 | design D2：pooled 目标纹理由后端持有，C# 只借用；未就绪返回空（面板画等待/错误态） | 返回空句柄 |
| `cef_webview::ICefPanel::SetCallback` | `uint64_t callbackHandle` | `uint64` 句柄 | 无 | 调用方 | 可绑 | 反向事件回调的强句柄（C# 经 `ICefPanelCallbackBindings.Create` 拿）；C++ 经宿主 `ResolveReverseInterface` 解代理；0 = 清空 | 不失败（句柄失效时事件丢弃并写日志） |
| `cef_webview::ICefPanel::SendMouseMove` | `float, float` | 两个 `float` | 无 | — | 可绑 | 视图坐标（0..宽/0..高），主视口相对坐标由 C# 换算；CEF 原生 `SendMouseMoveEvent` | 不失败 |
| `cef_webview::ICefPanel::SendMouseClick` | `float, float, int32_t, bool` | 两个 `float` + `int32` 按钮 + `int32` 布尔 | 无 | — | 可绑 | 按钮 0=左/1=右/2=中；CEF 原生 `SendMouseClickEvent`（键盘/IME 不在本期） | 不失败 |
| `cef_webview::ICefPanel::SendMouseWheel` | `float, float, int32_t` | 两个 `float` + `int32` | 无 | — | 可绑 | CEF 原生 `SendMouseWheelEvent`；deltaY 以像素计（一格 120 = WHEEL_DELTA） | 不失败 |
| `cef_webview::ICefPanel::FrameCount` | 返回 `int32_t` | `int32` | 无 | — | 可绑 | 成功拷进后端纹理的帧数（实时性/输入帧号判据的读数） | 不失败 |
| `cef_webview::ICefPanel::CallbackCount` | 返回 `int32_t` | `int32` | 无 | — | 可绑 | `OnAcceleratedPaint` 回调总数（含失败；与 FrameCount 的差即失败帧） | 不失败 |
| `cef_webview::ICefPanel::CpuPaintCount` | 返回 `int32_t` | `int32` | 无 | — | 可绑 | CPU OnPaint 计数；加速通路正常时应为 0（读数，不做门控） | 不失败 |
| `cef_webview::ICefPanel::CallbackP95Microseconds` | 返回 `int32_t` | `int32` | 无 | — | 可绑 | 回调内"打开+拷贝+等完成"的 p95（微秒）；性能判据 p95 ≤ 16.667ms 由调用方换算。**不许用 `uint64_t` 返回**：生成器的 uint64 返回按"句柄"判（`check_bindings.py` 实测拒绝），微秒值在 int32 范围内 | 不失败 |
| `cef_webview::ICefPanel::WindowlessFrameRate` | 返回 `int32_t` | `int32` | 无 | — | 可绑 | 显式设置的 `windowless_frame_rate`（60；CEF 默认 30，spec MUST 显式设） | 不失败 |
| `cef_webview::ICefPanel::TextureWidth` | 返回 `int32_t` | `int32` | 无 | — | 可绑 | 最近一帧纹理宽 = 当前 CEF 视图宽（跟随面板内容区，3.3） | 不失败 |
| `cef_webview::ICefPanel::TextureHeight` | 返回 `int32_t` | `int32` | 无 | — | 可绑 | 最近一帧纹理高 = 当前 CEF 视图高（跟随面板内容区，3.3） | 不失败 |
| `cef_webview::ICefPanel::Loaded` | 返回 `bool` | `int32` | 无 | — | 可绑 | 主框架是否加载结束（导航会重置） | 不失败 |
| `cef_webview::ICefPanel::LastHttpStatus` | 返回 `int32_t` | `int32` | 无 | — | 可绑 | 最近一次 OnLoadEnd 的 HTTP 状态（file:// 为 0；未加载为 -1） | 不失败 |
| `cef_webview::ICefPanel::AdapterVendorId` | 返回 `uint32_t` | `uint32` | 无 | — | 可绑 | 后端设备适配器 vendor id（与 CEF 收到的那对 id 相等，spec 场景） | 不失败 |
| `cef_webview::ICefPanel::AdapterDeviceId` | 返回 `uint32_t` | `uint32` | 无 | — | 可绑 | 同上（device id） | 不失败 |
| `cef_webview::ICefPanel::TextureAdapterVendorId` | 返回 `uint32_t` | `uint32` | 无 | — | 可绑 | CEF 纹理**实际**落的那张适配器的 vendor（D3D11 打开共享句柄读出）；与 `AdapterVendorId` 相等是 spec 场景"两侧 id 相等"的判据 | 不失败（未收到帧时为 0） |
| `cef_webview::ICefPanel::TextureAdapterDeviceId` | 返回 `uint32_t` | `uint32` | 无 | — | 可绑 | 同上（device id） | 不失败（未收到帧时为 0） |
| `cef_webview::ICefPanel::HasExternalMemorySupport` | 返回 `bool` | `int32` | 无 | — | 可绑 | 后端是否支持外部内存导入（Vulkan 看 `VK_KHR_external_memory_win32` 探测结果；D3D12 恒真） | 不失败 |
| `cef_webview::ICefPanel::BrowserClosed` | 返回 `bool` | `int32` | 无 | — | 可绑 | 关停读数（4.2/4.4 的 `closed→CefPanelHost 关闭读数`） | 不失败 |
| `cef_webview::ICefPanel::CefVersion` | 返回 `castl::string` | 两段式（`Len` + `Copy`） | 一次 | 调用方给缓冲区 | 可绑 | 编译期 `CEF_VERSION_MAJOR/MINOR/PATCH` 拼出的版本串（158.0.6） | 不失败 |
| `cef_webview::ICefPanel::LastError` | 返回 `castl::string` | 两段式（`Len` + `Copy`） | 一次 | 调用方给缓冲区 | 可绑 | 最近一次失败的点名原因（未失败为空串）；面板显式错误态的数据源 | 不失败 |
| `cef_webview::ICefPanel::LastConsoleMessage` | 返回 `castl::string` | 两段式（`Len` + `Copy`） | 一次 | 调用方给缓冲区 | 可绑 | 反向回调的参数位置**不收** `castl::string const&`（生成器明确拒绝，见 3.1 实测），所以 console 文本走正向 getter：`OnConsoleMessage()` 只做通知，文本从这里读 | 不失败 |
| `cef_webview::ICefPanelCallback::OnFrameReady` | `int32_t frameIndex`（**反向**：C# 实现） | 函数表槽 `void (*)(void* user, int32 frameIndex)` + 一个不透明 `user` | 无 | 代理分配保活（`GCHandle`） | 可绑（反向） | design D3：一帧被成功拷进后端纹理时回调（主线程、`Pump` 内）；C# 异常落代理错误槽 | 错误码（1012 / 1005） |
| `cef_webview::ICefPanelCallback::OnLoadEnd` | `int32_t httpStatus`（**反向**） | 同上（`int32` 参数） | 无 | 代理分配保活 | 可绑（反向） | 主框架加载结束（file:// 为 0） | 错误码（1012 / 1005） |
| `cef_webview::ICefPanelCallback::OnConsoleMessage` | 无参（**反向**） | 函数表槽 `void (*)(void* user)` | 无 | 代理分配保活 | 可绑（反向） | 页面 console 消息到达的通知；文本走 `ICefPanel::LastConsoleMessage()`（反向参数位置不收字符串，见 3.1 实测） | 错误码（1012 / 1005） |
| `cs_script::IProfilerControl::IsAvailable` | 返回 `bool` | `int32` | 无 | — | 可绑 | 探测 `Profiler_Builtin.dll` 是否存在并可装载 | 不失败 |
| `cs_script::IProfilerControl::StartCapture` | `castl::string const&` + `uint64_t` → `bool` | UTF-8 字符串视图 + `uint64` → `int32` | 无 | — | 可绑 | 动态装载 `Profiler_Builtin.dll` 并开启内置性能采集会话 | 返回 false（状态 JSON 记录原因） |
| `cs_script::IProfilerControl::StopCapture` | `uint32_t` → `bool` | `uint32` → `int32` | 无 | — | 可绑 | 仅关闭准入并入队帧外停采请求，避免 `Editor.OnFrame` 自锁 | 返回 false（状态 JSON 记录原因） |
| `cs_script::IProfilerControl::StatusJson` | 返回 `castl::string` | 两段式（`Len` + `Copy`） | 一次 | 调用方给缓冲区 | 可绑 | 返回当前采集状态、输出路径、丢失计数与诊断 JSON | 不失败 |
| `cs_script::IProfilerControl::TelemetryJson` | 返回 `castl::string` | 两段式（`Len` + `Copy`） | 一次 | 调用方给缓冲区 | 可绑 | 纯只读返回宿主最新帧 5 段耗时与节流显存统计（含默认关闭态）JSON | 不失败 |
| `cs_script::ICommandBus::IsAvailable` | 返回 `bool` | `int32` | 无 | — | 可绑 | 查询宿主命令总线是否就绪 | 不失败 |
| `cs_script::ICommandBus::RegisterCommand` | `castl::string const&` × 2 + `uint32_t` + `castl::string const&` → `uint64_t` | UTF-8 字符串视图 + `uint32` → `uint64` | 一次 | 调用方 | 可绑 | 按属主标签注册托管命令与参数 Schema，返回句柄（失败返回 0） | 返回 0 |
| `cs_script::ICommandBus::RegisterCVar` | `castl::string const&` × 2 + `uint32_t` + `castl::string const&` → `uint64_t` | UTF-8 字符串视图 + `uint32` → `uint64` | 一次 | 调用方 | 可绑 | 按属主标签注册托管 CVar 与类型默认值，返回句柄（失败返回 0） | 返回 0 |
| `cs_script::ICommandBus::UnregisterHandle` | `uint64_t` → `bool` | `uint64` → `int32` | 无 | — | 可绑 | 按句柄注销单条命令或 CVar | 不失败 |
| `cs_script::ICommandBus::UnregisterOwner` | `castl::string const&` → `uint32_t` | UTF-8 字符串视图 → `uint32` | 一次 | 调用方 | 可绑 | 按属主标签批量注销命令与 CVar（用于程序集热重载与卸载清理） | 不失败 |
| `cs_script::ICommandBus::PeekPendingCallJson` | 返回 `castl::string` | 两段式（`Len` + `Copy`） | 一次 | 调用方给缓冲区 | 可绑 | 纯只读查看队首待执行托管调用 JSON（直到 `CompleteCall` 才出队，规避双调用副作用） | 不失败 |
| `cs_script::ICommandBus::CompleteCall` | `uint64_t` + `bool` + `castl::string const&` × 2 → `bool` | `uint64` + `int32` + UTF-8 字符串视图 → `int32` | 一次 | 调用方 | 可绑 | 完成并出队指定 `callId` 的托管命令调用，唤醒等待方 | 不失败 |
| `cs_script::ICommandBus::ExecuteCommand` | `castl::string const&` × 2 → `uint64_t` | UTF-8 字符串视图 → `uint64` | 一次 | 调用方 | 可绑 | 单次执行引擎命令并把结果存入 64 槽环形结果表，返回标量 `resultId`（规避字符串双调用重入） | 返回 0 |
| `cs_script::ICommandBus::GetExecuteResultJson` | `uint64_t` → `castl::string` | `uint64` + 两段式（`Len` + `Copy`） | 一次 | 调用方给缓冲区 | 可绑 | 纯只读读取指定 `resultId` 的执行结果 JSON | 不失败 |
| `cs_script::ICommandBus::ListCommandsJson` | `castl::string const&` → `castl::string` | UTF-8 字符串视图 + 两段式（`Len` + `Copy`） | 一次 | 调用方给缓冲区 | 可绑 | 纯只读列举匹配前缀的已注册命令清单 JSON | 不失败 |

## 汇总：不可绑清单（RA-11 移除测试专用空钩）

| 接口::方法 | 属于哪一类不可投影 | 处置建议 | 归属哪个后续 change |
|---|---|---|---|
| `resource_management::IResource::Deserialize` | 本轮未实现（`IOBatch` 问不到剩余长度，反向读要先加长度查询） | 代理抛 1013；读回仍走 `TResource` | 资源读路径批（加 `IOBatch` 长度查询） |
| `graphics_backend::CRenderBackend::Release` | ④ 语义越界 | 不暴露；脚本侧释放走托管 `Dispose` | 无（规则即结论） |
| `graphics_backend::CRenderBackend::ExecuteGraphTimed` | 本轮未实现（返回 `unique_ptr<IGPUGraphTiming>` 要连带第五接口一起放门） | 不暴露；计时批另立时连 `IGPUGraphTiming` 一起进表 | 计时/查询批 |
| `graphics_backend::CRenderBackend::Readback`（图像重载） | 本轮未实现（`std::span` 是 Non-Goal 点名的 GPU 查询批形状） | 不暴露 | GPU 查询批 |
| `graphics_backend::CRenderBackend::Readback`（缓冲重载） | 同上 | 不暴露 | GPU 查询批 |
| `graphics_backend::GPUGraph::GetRenderPasses` | 本轮未实现（返回位置的记录容器；D11 只定义输入方向） | 不暴露；需要读回时另立出参批 | 出参/查询批 |
| `graphics_backend::GPUGraph::GetRenderPassForWrite` | 本轮未实现（出参方向记录） | 不暴露 | 出参批 |
| `graphics_backend::GPUGraph::GetComputePasses` | 本轮未实现（返回位置的记录容器） | 不暴露 | 出参/查询批 |
| `graphics_backend::GPUGraph::GetDataTransfers` | 本轮未实现（元素记录形状未登记） | 不暴露 | 出参/查询批 |
| `graphics_backend::GPUGraph::GetUploadDataHolder` | 本轮未实现（记录含 `void const*` 成员） | 不暴露 | —— |
| `graphics_backend::GPUGraph::GetImageManager` / `GetBufferManager` | 本轮未实现（模板化内部资源管理器无绑定形状） | 不暴露 | —— |
| `graphics_backend::GPUGraph::GetFinalizePass` | 本轮未实现（记录含键非 NameHash 的映射，D11 的 MUST NOT） | 不暴露 | 映射键扩展批 |
| ~~`graphics_backend::CRenderBackend::ExecuteGraph`~~ | **已移出不可绑清单**（本批 2.2） | 参数位置裸指针经 `CA_BIND_INJECT` 合法化，见主表那一行 | csharp-native-direct-binding |
| ~~`graphics_backend::CRenderBackend::FindShaderStructData`~~ | **已移出不可绑清单**（本批 1.2） | 返回位置裸指针经"记录两段式"唯一例外合法化 | csharp-native-direct-binding |
| ~~`graphics_backend::CRenderBackend::FindShaderRootStructData`~~ | **已移出不可绑清单**（本批 1.2） | 同上 | csharp-native-direct-binding |
| ~~`graphics_backend::CRenderBackend::GetWindowHandle`~~ | **已移出不可绑清单**（本批 2.2） | `IWindow` 已是绑定面接口 ⇒ 参数可解析为窗口句柄 | csharp-native-direct-binding |
| ~~`cawindow::IWindow::GetWindowSystem`~~ | **已移出不可绑清单**（2026-10-25） | 改判为可绑的借用句柄，见主表那一行 | `csharp-window-creation` |
| ~~`cawindow::IWindowSystem::NewWindow`~~ | **已移出不可绑清单**（2026-10-20） | 改判为可绑的弱句柄，见主表那一行 | `csharp-window-creation` |
| ~~`IShaderCompilerManager::*` / `IOManager::*` / `IResource::*`~~ | **随换面移出审计范围**（本批 2.1） | 三个接口不在本批绑定面（主表行同时删除，不是"放过"）；需要时另立审计面 | —— |

**四类不可投影分别落到谁身上（换面后）**：① 模板方法 / 泛型接口 —— `graphics_backend::ShaderStruct::SetValue` 走 `CA_BIND_INSTANTIATE` 通道合法化（2.2 声明形态），`GPUGraph` 的三个模板维持排除（`ScheduleData` 声明单形态、`AllocAndUploadBuffer` 排除）；② 所有权不明的裸指针 —— 参数位置由 `CA_BIND_INJECT`（`ExecuteGraph`）与内存窗配对（`ScheduleData` 系）两条通道合法化，返回位置由"记录两段式"（两个 `Find*`）开唯一例外，其余维持不可绑；③ 依赖隐式转换的重载 —— 本批**暂无实例**（`Readback` 两条的参数类型 `ImageHandle` / `BufferHandle` 无隐式互转；规则保留）；④ 语义越界 —— 1 条（`Release`）。

## 汇总：需快路清单（0 条）

这 8 个接口里**没有**"每帧多次调用且参数是容器"的方法，因此"需快路"为空。这不是规则失效，而是**审计范围不含热路径所在的位置**：

- 每帧的容器密集调用实际发生在 `GPUGraph`（提交 pass / binding）与 `IMGUIContext`（每帧编辑树）上，这两个不在本次审计范围（见 design 的 Open Questions）。
- 已观察到的容器参数（`cawindow::IWindow::SetWindowName` / 已退役的桥的 `AddBuffer(byte[])`）都是低频结构化调用，走"一次拷贝"那档即可；11 个 `Set*Callback` 是**回调注册**（每帧不走注册），走"函数指针 + 保活表"那档 ✓。

结论：快路规则保留，但**本 change 找不到真实消费者**；第一批消费者要在审计范围扩到 `GPUGraph` / `IMGUIContext` 时才出现。
