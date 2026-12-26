# CSharpHost：把托管运行时（C#）接进引擎的宿主模块

**它做什么**：在一个普通引擎模块的初始化阶段，把 .NET 运行时（CoreCLR）拉进本进程、加载 `Scripting.Managed.dll`、拿到托管侧 `Boot` / `Tick` 两个入口，并每帧调一次 `Tick`；同时把一张函数表交给托管侧，让它能回调引擎的日志、`echo`，以及按"接口编号 + 实例名"取引擎接口的函数表。

游戏程序集可以实现 `IProjectRendering`，为编辑预览和游戏窗口分别注册绘制代码。宿主拥有输出纹理和窗口呈现，工程可通过 `CASCADED_GAME_ASSEMBLY` 选择游戏程序集。[管线接口与三个独立工程示例](../docs/project-rendering.md)

函数表（`EngineApi`）当前是 **v13**、80 字节（12 字段）。新增字段只能追加。

| 字段 | 从哪一版起 | 作用 |
|---|---|---|
| `abi_version` / `size` | v1 | 两侧握手：版本与大小都必须相等 |
| `log` / `echo` | v1 | 引擎回调（日志、echo 自检） |
| `get_interface_api` | v2（v4 加实例名参数） | 按 (接口编号, 实例名) 取该接口的函数表与实例；`size == 0` 是"只问大小"的探针调用 |
| `window_interface_id` / `window_system_interface_id` | v3 | 接口编号由引擎侧单向下发，托管侧不手抄 |
| `get_binding_layout_type` / `get_binding_layout_field` | v5 | 布局清单的引擎侧读数（真实 `sizeof` / `offsetof`）：托管 `Host.Boot` 逐项比对后才允许绑定 |
| `binding_fingerprint` | v13 | 生成的整体绑定指纹 |
| `fingerprint_entries` | v13 | 静态只读诊断表地址，逐项记录限定名和指纹 |
| `fingerprint_count` | v13 | 诊断表条目数 |

**v13** 在原有布局末尾追加 64 位 `binding_fingerprint`。托管启动先读版本和大小，再检查两端的非零指纹。指纹覆盖所有绑定表、调用签名和布局。只有通过这些检查才能使用回调。失败时宿主从 GetLastError 获取诊断并以 3 退出，版本、大小和指纹不符的 Boot 返回值分别为 1、2 和 7。升级和回退时请成套更换原生宿主与托管程序集。

**v12（csharp-bindings-namespace-alignment 7.1）**：补 `GPUBuffer` 直绑（第六原生接口、编号 8），
`CreateGPUBuffer` 解 SKIP；函数表布局不变（仍 9 字段 / 56 字节），版本号 11 → 12。

**v11（csharp-bindings-namespace-alignment 4.1）**：接口身份链改完整限定名（生成的编号常量
`kBindingInterfaceId<线形>` / C# `GraphicsBackend__GPUGraphInterfaceId` 等），函数表布局不变
（仍 9 字段 / 56 字节），版本号 10 → 11；宿主与托管侧都只读生成常量。

**v10（csharp-native-direct-binding 6.2）**：桥五类的五个编号字段随退役删除，布局从 14 字段 / 80 字节重建为 **9 字段 / 56 字节**；
版本升级是因为这张表改由绑定生成器从 `Tools/CodeGen/interface-ids.lock` 取编号后发射 —— C++ 侧的
`struct EngineApi` 与其装配代码在生成的 `BindingRegistry.Bindings.h/.cpp` 里，托管侧的逐字段
镜像与编号常量在生成的 `EngineApi.Bindings.cs` 里；两侧手写镜像已退役。宿主只保留按固定名字
暴露的几项实现（`log` / `echo` / 实例查找 / 错误出口 / 默认实例工厂 / 角色登记）。

`sizeof(EngineApi)` 由**生成的** `BindingRegistry.Bindings.h` 里的
`static_assert(sizeof(EngineApi) == 80u)` 由编译器核对。v13 末尾增加 24 字节。v10 的正文 = 4 + 4 + 8×5 + 4 + 4 = 56 字节，8 字节对齐没有尾部填充；
旧版 v8 追加一个 `uint32_t` 后正文 76 字节、按 8 字节对齐补到 **80 字节**
（不是 72）；v9 布局不变，v10 因删字段缩到 56 字节，v13 增加指纹及诊断后恢复到 80 字节。

接口编号表（编号**在 `Tools/CodeGen/interface-ids.lock` 里，构建时核对；发号经 `--update-ids`**，由生成器发射成
`kBindingInterfaceId*` 常量与 `EngineApi.Bindings.cs` 的编号常量；这里只是给它一个可读的名字）：

| 编号 | 接口 | 实例名（本仓库现有的那份） |
|---|---|---|
| 1 | `cawindow::IWindow` | `Window` |
| 2 | `cawindow::IWindowSystem` | `WindowSystem_GLFW` |
| 3 | `graphics_backend::CRenderBackend` | 空（默认实例；宿主在模块 link 阶段把引擎里那**一个**真实后端登记进来，托管侧取的函数表就是它） |
| 4 | `graphics_backend::GPUGraph` | **目标类型表**：没有默认实例；图对象由 `GPUGraph.Create` 产出、按目标句柄解析 |
| 5 | `graphics_backend::ShaderStruct` | **目标类型表**：同上（参数结构，`CreateShaderStruct` 产出） |
| 6 | `graphics_backend::GPUTexture` | **目标类型表**：同上（后端纹理对象，`CreateGPUTexture` 产出） |
| 7 | `graphics_backend::WindowHandle` | **目标类型表**：同上（窗口后台缓冲句柄，`GetWindowHandle` 产出） |
| 8 | `graphics_backend::GPUBuffer` | **目标类型表**：同上（后端直建缓冲，`CreateGPUBuffer` 产出；生命周期跟随后端，跨图复用） |
| 9 | `resource_management::IResourceFactory` | **目标类型表（反向）**：C# 实现 `ResourceFactoryBase`，经 `IResourceFactoryBindings.Create` 拿强句柄交给资源系统的工厂注册表；C++ 原生工厂走同一个注册表，不进这张编号表 |
| 10 | `resource_management::IResource` | **目标类型表（反向）**：C# 实现 `ResourceBase`，由反向工厂的 `Create` 在托管桥里包成原生 `IResourceProxy`；`Deserialize` 本批排除 |
| 11 | `resource_management::ResourceImporter` | **目标类型表（反向）**：C# 实现 `ResourceImporterBase`（`GetTags` / `GetSourceDirectory` / `GetDestDirectory` / `Produce`），经 `ResourceImporterBindings.Create` 拿强句柄，原生侧 `ResolveImpl` 后交给 `ResourceImportingSystem::AddImporter`；C++ 原生导入器（两个着色器导入器）走同一个导入器列表、不进这张编号表 |
| 12 | `resource_management::ResourceImporterProductions` | **目标类型表（反向）**：C# 实现 `ResourceImporterProductionsBase`（`HasNext` / `NextPath` / `NextResource`），由 `Produce` 的托管桥用 `CreateProxy` 包成原生代理；迭代器归资源管线所有（扫描结束即析构） |
| 13 | `cs_script::IResourceRegistry` | 空（默认实例；宿主在模块 link 阶段 `new` 门面实现并登记，**无渲染后端时也要登记**；实现委托 `ResourceManagingSystem`，注册表仍是资源对象单一强所有者） |
| 14 | `imgui_display::IImGui` | 空（默认实例；`IMGUIContext` 在模块 link 阶段把 `ImGuiBinding` 登记进来，实现逐方法转发 `ImGui::`；共 7 个方法：`Begin` / `End` / `Button` / `Text` / `Checkbox` / `SceneView` / `InputFloat`） |
| 15 | `imgui_display::IImGuiUI` | **目标类型表（反向）**：C# 实现 `ImGuiUIBase`（`void OnFrame()`），经 `IImGuiUIBindings.Create` 拿强句柄；C++ 门控新帧路径用反向表的 `ResolveImpl` 取代理后经 `IMGUIContext::SetFrameCallback` 注入（主线程、dockspace 之后 Render 之前每帧调一次） |
| 16 | `cef_webview::ICefPanelCallback` | **目标类型表（反向）**：C# 实现 `ICefPanelCallbackBase`（`OnFrameReady` / `OnLoadEnd` / `OnConsoleMessage`），经 `ICefPanelCallbackBindings.Create` 拿强句柄交给 `ICefPanel::SetCallback`；CefWebView 模块在每帧 `Pump` 末尾经宿主 `IScriptHost::ResolveReverseInterface` 解出代理回调（主线程） |
| 17 | `cef_webview::ICefPanel` | 空（默认实例；`CefWebView` 模块在 link 阶段把 `CefPanel` 登记进来：CEF 宿主 + 后端 pooled 纹理 + CEF 原生鼠标输入；`LatestTexture` 返回的纹理由后端持有，C# 只借用） |

同一个接口可以登记多份实现，靠实例名区分；实例名传 `nullptr` = 该接口**默认那一份**（最先登记的）。登记与查找都走 `IScriptHost::SetInterfaceInstance` / `GetInterfaceInstance`，两边必须用同一对 (编号, 实例名)。

**它不做什么**：

- **不生成任何绑定**：绑定产物由 `Tools/CodeGen`（`--emit-binding` / `--emit-registry`）生成；宿主只 `#include` 生成的 `BindingRegistry.Bindings.cpp`，由它在同一个翻译单元里再包含各接口产物。哪个引擎接口能调、用什么形状过界，属于 `openspec/specs/csharp-bindable-surface/spec.md` 的规矩。
- **不做 AOT**：现在是 framework-dependent 的 JIT 形态（`runtimeconfig.json` 指向 `Microsoft.NETCore.App`）。
- **不建线程、不做热重载、不支持多脚本程序集**：`Boot` / `Tick` 都在引擎主线程上被调用。**例外（编辑器门控）**：`CASCADED_EDITOR=1` 时服务额外开**一个监听线程**（HttpListener + WebSocket），网络线程只解析/入队，命令仍在引擎主线程的下一次 `Tick` 执行（见下文编辑器面板服务）。

## 脚本层：`Scripting/Managed/UserScript.cs`

- **写在哪**：`Scripting/Managed/UserScript.cs`（与宿主同程序集，编译期一起编进去）。使用者改这个文件、重新构建即生效，**不必碰 `Host.cs`**。
- **入口签名**：`public static void OnEngineReady(Scripting.Generated.Bindings.Cawindow.IWindowSystem windows)` —— 一个静态类、一个静态方法。
- **什么时候被调**：宿主 `EnsureBound()` 把**编号 1、2 两张函数表都绑定成功之后**调一次；**整个进程生命周期内只调一次**（重绑不会再调，所以脚本不会越建越多窗口）。
- **怎么判"调了几次"**：脚本里 `internal static int CalledCount` 自增，宿主把它打进日志 `[脚本] OnEngineReady 调用 #N`。
- **边界**：传进来的 `windows` 在引擎换默认实例之前一直有效，**不要存进静态字段跨重绑使用**；建出来的窗口是弱持有，不 `CloseWindow()` 就一直活到进程退出（`Dispose` 只释放句柄）。
- **失败**：脚本抛异常由宿主 `Tick` 的 `catch` 转成非零返回码 + `LastError`（带异常类型与消息），不会静默。

## 脚本渲染直绑面 + C# 糖层（csharp-native-direct-binding 4.1）

渲染侧不再有专门的适配桥：`CRenderBackend` / `GPUGraph` / `ShaderStruct` / `GPUTexture` / `WindowHandle`
五类原生接口**直接进绑定面**（编号见上表），生成的函数表由 `CSharpHost` 编进同一个翻译单元。脚本侧的
便利形状全部在托管层 `Scripting/Managed/NativeRenderSugar.cs`：窗口 / 捕获目标对象、图计划与提交前置
校验（D6）、参数结构元数据校验、字节上传糖 `ScheduleData(handle, byte[])`、`PassCount` 读
`GetPassIndices().Length`（D13）。原生接口签名零改动。

- **入口**：`UserScript.OnRenderProbe(IWindowSystem windows, ScriptRenderBackend backend)`，与一次性 `OnEngineReady` **互不消耗**。`Host` 只在 `CASCADED_CSHARP_RENDER_PROBE=1` 且后端 + 五张目标类型表都绑定成功时调用一次；开关由测试在**自己的 Tick 之前**设置、之后清理。
- **脚本做的事**：`NewWindow` 建窗 → `GetWindowTarget`（`GetWindowHandle` + `GetSizeSafe` + `ImageHandle.FromWindowHandle`，`isBackbuffer=true`）+ 同尺寸 `CreateCaptureTarget`（`CreateGPUTexture` + `ImageHandle.FromGPUTexture`，托管记尺寸）→ `CreateGraph` → 写 72 字节顶点（三个顶点 × 24 字节步长，位置偏移 0、颜色偏移 12）→ `AddBuffer`（内部 `AllocBuffer` + 上传糖）/ `SetPositionColorStream` / 两次同逻辑 `AddTrianglePass`（窗口 + 离屏）→ `Present` → `SubmitGraph`（糖层先把计划落成原生 pass，再跑完整性校验，最后 `ExecuteGraph`）→ `WaitIdle`，并把图与两个目标保留到 `Shutdown` 再释放。
- **依赖**：宿主在模块 link 阶段从模块管理器取 `CRenderBackend` 与 `CThreadManager`，把**原生后端**登记为编号 3；缺任何一个时编号 3 **不登记**并留下明确错误，未启用探针的窗口路径保持原行为。`ExecuteGraph` 的调度器仍由引擎注入（`CAInject_CRenderBackend_ExecuteGraph_scheduler`）。
- **Debug 自检开关**（只在 Debug 生效，供 `TestCSharpTriangle` 构造负向证据）：`CASCADED_CSHARP_RENDER_SELFTEST=skip-draw`（在调用层省略窗口与离屏目标的两次 `AddTrianglePass`，图 pass 数为 0；托管前置校验拒绝空图提交，原生测试与正常模式的 2 个 pass 对比后用 `E_TRIANGLE_DRAW` 判红）、`bad-vertex`（一个顶点改蓝：中心不再是纯红）、`skip-present`（省略呈现）、`skip-wait`（省略 `WaitIdle`）。生产脚本不依赖它们。
- **关闭顺序**：托管 `Shutdown` 按 **参数结构 → 纹理 → 图 → 离屏目标 → 后端表面** 逐项释放，每一步都往宿主日志与 stderr 打一行 `[托管侧 关闭顺序] N/4 …`；原生后端由引擎模块生命周期持有，宿主不再 new 适配器。
- **阻塞语义**：渲染探针里的 `WaitIdle` 会在引擎主线程上等到 GPU 空闲；这是本切片的同步提交语义，不是后台异步。

## 常量色（着色器参数）探针（csharp-render-shader-constants）

- **入口**：`UserScript.OnConstantColorProbe(IWindowSystem windows, ScriptRenderBackend backend)`，与 `OnRenderProbe` **互不消耗**：独立开关 `CASCADED_CSHARP_CONSTCOLOR_PROBE=1`、独立调用标记，由 `TestCSharpConstantColor` 在**自己的 Tick 之前**设置、之后清理。
- **脚本做的事**：`NewWindow` → `GetWindowTarget` + 同尺寸 `CreateCaptureTarget` → `CreateGraph` → 36 字节顶点（三个顶点 × 12 字节步长，只有 `POSITION`）→ `AddBuffer` / `SetPositionStream` → `CreateShaderStruct("ConstantColor")` + 3 个 `CreateShaderStruct("ColorSubStruct")`（各 `SetFloat3("color", …)`、`SetStruct("colorStruct", sub, i)`）→ 窗口与离屏各一个 `AddTrianglePass`（`Shaders/Test/TestTriangleWithConstantColor`，清除色 `(0,0,1,1)`）→ 两次 `SetPassParam(passIndex, "constantColorBlock", params)` → `Present` → `SubmitGraph` → `WaitIdle`。
- **参数句柄生命周期**：正常模式在**提交并等待之后**释放参数结构表面对象，旧表面再调用会抛 `ObjectDisposedException`（已提交的图由原生侧继续持有绑定的 `ShaderStruct` 直到等待完成）。
- **Debug 自检开关**（`CASCADED_CSHARP_CONSTCOLOR_SELFTEST`，供 `TestCSharpConstantColor` 构造负向证据）：`bad-struct-colors`（三槽改成红/绿/蓝：中心不再是纯红，以 `E_CONSTCOLOR_PIXEL` 判红）、`skip-param`（完全不调 `SetPassParam`：`SubmitGraph` 在进入后端执行前拒绝并点名 `constantColorBlock`，以 `E_CONSTCOLOR_PARAM` 判红，不读像素）。生产脚本不依赖它们。

## 结构化缓冲探针（csharp-render-structured-buffer）

- **入口**：`UserScript.OnStructuredBufferProbe(IWindowSystem windows, ScriptRenderBackend backend)`，与 `OnRenderProbe` / `OnConstantColorProbe` **互不消耗**：独立开关 `CASCADED_CSHARP_SB_PROBE=1`、独立调用标记，由 `TestCSharpStructuredBuffer` 在**自己的 Tick 之前**设置、之后清理。
- **脚本做的事**：`NewWindow` → `GetWindowTarget` + 同尺寸 `CreateCaptureTarget` → `CreateGraph` → 36 字节顶点（三个顶点 × 12 字节步长，只有 `POSITION`）→ `AddBuffer("sbColors", 1 元素 × 12 字节, magenta)` → `SetPositionStream` → `CreateShaderStruct("StructuredColor")` → `SetBuffer("colorStructuredBuffer", "sbColors")` → 窗口与离屏各一个 `AddTrianglePass`（`Shaders/Test/TestTriangleWithStructuredBufferColor`，清除色 `(0,1,0,1)`）→ 两次 `SetPassParam(passIndex, "structuredColorBlock", params)` → `Present` → `SubmitGraph` → `WaitIdle`。缓冲名按"先绑后建"在 `SubmitGraph` 时按**本图**缓冲登记表解析（`SetBuffer` 当场只校验字段级元数据）。
- **Debug 自检开关**（`CASCADED_CSHARP_SB_SELFTEST`，供 `TestCSharpStructuredBuffer` 构造负向证据）：`bad-buffer-color`（缓冲元素写 `(0,0,1)`：中心精确变成 `(0,0,255,255)`，以 `E_SB_PIXEL` 判红）、`unbound-field`（跳过 `SetBuffer`：`SubmitGraph` 在进入后端执行前拒绝并点名 `colorStructuredBuffer`，以 `E_SB_BIND` 判红，不读像素）、`bad-buffer-name`（绑未登记的 `sbColorsMissing`：同样在提交前拒绝并点名缓冲名，`E_SB_BIND`）。生产脚本不依赖它们。

## 纹理采样探针（csharp-render-texture-sampling）

- **入口**：`UserScript.OnTextureProbe(IWindowSystem windows, ScriptRenderBackend backend)`，与另外三个渲染探针 **互不消耗**：独立开关 `CASCADED_CSHARP_TEX_PROBE=1`、独立调用标记，由 `TestCSharpTextureSampling` 在**自己的 Tick 之前**设置、之后清理。
- **脚本做的事**：`NewWindow` → `GetWindowTarget` + 同尺寸 `CreateCaptureTarget` → `CreateGraph` → `CreateTexture("texYellow2x2", 2, 2, 16 字节)`（**一次调用完成创建 + 上传 + 转采样态 + 同步等待**）→ 60 字节顶点（三个顶点 × 20 字节步长：位置偏移 0、UV 偏移 12）→ `AddBuffer` / `SetPositionTextureStream` → `CreateShaderStruct("TextureSampleBlock")` → `SetImage("testTexture", tex)` + `SetSampler("testSampler", LinearClamp)` → 窗口与离屏各一个 `AddTrianglePass`（`Shaders/Test/TestCSharpTextureSampling`，清除色 `(0,0,1,1)`）→ 两次 `SetPassParam(passIndex, "textureBlock", params)` → `Present` → `SubmitGraph` → `WaitIdle`。
- **释放后使用**：探针末尾先 `tex.Dispose()`，再用同一个表面对象调 `SetImage` —— 糖层在进入原生实现之前抛 `ObjectDisposedException`（原生调用 0），这一行写进摘要 `disposed=ObjectDisposedException 原生 SetImage 调用 0`，`TestCSharpTextureSampling` 从本次运行的日志里读它。
- **Debug 自检开关**（`CASCADED_CSHARP_TEX_SELFTEST`，供 `TestCSharpTextureSampling` 构造负向证据）：`bad-texture-color`（四纹素改青 `(0,255,255,255)`：中心精确变成它，以 `E_TEX_PIXEL` 判红）、`unbound-image`（跳过 `SetImage`：`SubmitGraph` 在进入后端执行前拒绝并点名 `testTexture`，以 `E_TEX_BIND` 判红，不读像素）、`unbound-sampler`（跳过 `SetSampler`：同样点名 `testSampler`，`E_TEX_BIND`）。生产脚本不依赖它们。
- **计数语义**：纹理上传的执行与等待走**后端直连**（`ExecuteGraph` + `WaitIdle`），单列糖层的 `TextureUploadExecuteCount`；`ExecuteGraphCount` / `WaitIdleCount` 只反映脚本提交。一切"本次提交执行增量 0"的判据只看后者（C++ 用例从托管读数行 `[托管 读数]` 里读这些增量）。
- **已知限制**：本批**不提供纹理显式销毁**（`GPUTexture` 只有描述符/名称读取，销毁由引擎资源生命周期决定）；托管 `ScriptTexture.Dispose()` 只把表面标成失效（释放后使用在托管层拒绝），原生纹理对象由绑定对象表与图内参数结构保活到进程末。显式释放的语义（谁最后持引用、飞行中提交）留给后续批。

## 编辑器面板服务（editor-window-panel）

**门控与入口**：`CASCADED_EDITOR=1` 时 `Host.Tick` 每帧调 `Editor.EditorService.Tick`；`Host.Shutdown` 先停服务（`Stop("Host.Shutdown")`：停监听、断客户端、join 监听线程、关 WebView2 控制器与窗口）再关运行时。**脚本路径不建线程；门控开启时额外一个监听线程**（HttpListener 静态文件 + `/ws` 升级），网络线程只做协议解析与入队，命令统一在引擎主线程的下一次 `Tick` 执行，`result` 在命令执行完成之后才发出。

**配置（九项，默认值与可配范围）**：

| 变量 | 作用 | 默认 | 可配范围 |
|---|---|---|---|
| `CASCADED_EDITOR_PORT` | 监听端口（只绑本机 localhost） | `18390` | `1`-`65535`（非法值明确禁用） |
| `CASCADED_TMP_DIR` | 统一临时根（C++ `cacore::CascadedTemp` 与 C# `Scripting.Managed.CascadedTemp` 共用；下表的 WebView2 用户数据目录、探针读数文件都落在这个根下） | 不设时从程序集/模块位置向上找同时含 `CMakeLists.txt` 与 `.git` 的仓库根，取 `<仓库根>\tmp`；找不到显式报错 | 任意可写绝对路径 |
| `CASCADED_EDITOR_WEBVIEW2_DATA` | WebView2 用户数据目录 | `<统一临时根>\cascaded-editor-webview2` | 任意可写目录 |
| `CASCADED_EDITOR_PANEL_WIDTH` | 右侧对象检查器面板宽（像素） | `320` | `1`..`客户区宽-1`（越界明确禁用并点名范围） |
| `CASCADED_EDITOR_DOCK_HEIGHT` | 底部资产浏览器 dock 高（像素） | `240` | `1`..`客户区高-1`（越界明确禁用并点名范围；运行期固定，无拖拽） |
| `CASCADED_EDITOR_ASSET_ROOT` | 覆盖资产浏览器的资源根（只影响资产浏览；导入器仍按默认根扫描） | 仓库根 `CAAssets` | 任意已存在目录（供视觉验收的空根构造，不动用户文件） |
| `CASCADED_EDITOR_PROJECT_ROOT` | 资产浏览器里**源条目**的路径基准（工程根） | 资源根的上级目录 | 任意已存在目录（测试/视觉验收传临时工程根） |
| `CASCADED_EDITOR_SOURCE_DISPLAY` | 代码型资产「隐程序集显源」开关（off 时不做源显示注册，shLib/dll 落默认提供者仍显） | `on` | `on` / `off`（只有 `off` 关闭，不区分大小写） |
| `CASCADED_EDITOR_UI` | 编辑器界面载体：`imgui` = C++ 帧宿主 + C# ImGui 壳（SceneView / 资产浏览器 / Hierarchy / Console），并**强制仅后端**（不建 WebView2 壳窗）；不设或 `webview` = 既有 WebView2 三分区壳（零回归） | 不设（webview） | `webview` / `imgui`（其它值明确禁用） |
| `CASCADED_CEF_GATE` | CEF 面板红态门控：`no-cef-init`（跳过 CefInitialize → 面板显式错误态）、`no-vulkan-ext`（Vulkan 后端不请求 `VK_KHR_external_memory_win32`）、`snapshot-fallback`（强制退回 WebView2 快照纹理）、`no-view-follow`（视图不跟随面板内容区 → 尺寸判据判红） | 不设（正常） | 上述四个值之一（其它值按未设处理） |
| `CASCADED_CEF_PANEL_URL` | CEF 面板加载的 URL（测试用它切 D1a 动态页 / assets.html） | 不设时 `http://localhost:<CASCADED_EDITOR_PORT>/assets.html` | 任意合法 URL |
| `CASCADED_CEF_CDP_PORT` | CEF 的 `--remote-debugging-port`（oracle 的 CDP 端点） | `18395` | `1`-`65535`（非法值退回默认） |
| `CASCADED_CEF_PANEL_MOUSE` / `_MOUSE_BUTTON` / `_MOUSE_WHEEL` | headless 合成鼠标注入（主视口相对坐标 `x,y` / `0|1` / 像素增量），供 `TestCefWebPanel` 直调 CEF 原生输入 | 不设（退到真实窗口鼠标） | `x,y` + 整数 |
| `CASCADED_EDITOR_AGENT` | agent 控制命令门控（editor-agent-control）：`ui-screenshot` / `ui-action` / `ui-query` 三条命令是否可用 | **不设（默认关）** | `1` = 开；空串或 `0` = 关（关时三命令都回 `E_AGENT_DISABLED`，`message` 点名门控名，零原生调用） |
| `CASCADED_AGENT_REQUEST_ID` / `CASCADED_AGENT_READY` / `CASCADED_AGENT_TICK` | agent 三命令的**进程内通道**变量（C# `AgentChannel` ↔ C++ `IMGUIContext` 共用）：待处理请求旗标 / C++ agent 侧就绪 / 本 tick 壳帧号 | 不设 | 由两侧自己写；测试的用例环境清理守卫会清掉，**不是给用户配的** |

**agent 三命令的错误码（editor-agent-control）**：`E_AGENT_DISABLED` —— 门控未开（默认关）、或该进程没有 ImGui 门控帧宿主（C++ agent 侧未就绪）、或请求超时没有应答，`message` 点名是哪一种；`E_AGENT_MINIMIZED` —— `ui-screenshot` 时目标窗口最小化（帧循环照跑但 ImGui 视口 `IsMinimized` 使绘制跳过、捕获 pass 无内容），不会回空图或旧图。协议字段见 `Scripting/Managed/Editor/PROTOCOL.md` 2.8；`ui-screenshot` 的 PNG 落 `<统一临时根>\agent-shots\`。

其余开关：`CASCADED_EDITOR_SELFTEST=no-runtime`（**仅 Debug**：模拟 WebView2 运行时缺失 → 明确禁用、不崩）、`CASCADED_EDITOR_SELFTEST=no-dock-controller`（运行时正常、第一控制器建成，只让**底部 dock 的第二控制器**创建失败 → 明确禁用；no-runtime 在 NewWindow 前返回，覆盖不到这条分支）、`CASCADED_EDITOR_SELFTEST=no-facade`（跳过资源注册表门面绑定 → `list-assets` 必回 `E_ASSET_ROOT`，供资产浏览失败面用；**不限 Debug**）、`CASCADED_EDITOR_SELFTEST=capture-dock=<png 路径>`（dock 控制器就绪后每约 0.5 秒把 dock 当前渲染内容用 `CapturePreviewAsync` 覆盖落盘；供视觉验收抓窗，**不置前、不最小化、不移动用户窗口**）、`CASCADED_EDITOR_STOP=1`（主动停服务，测试收尾用）、`CASCADED_EDITOR_READINGS_FILE`（读数行同时追加到该文件，测试用）、`CASCADED_EDITOR_DISPLAY_PROOF=1`（可选屏幕捕获诊断）、`CASCADED_READBACK_FORCE_NO_BB_TRANSFER=1`（仅 Debug，模拟窗口呈现前读回的条件不满足，详见开关表）。

**ImGui 壳的自检构造器（editor-imgui-shell，test 侧）**：`CASCADED_EDITOR_SHELL_SELFTEST=no-ui` —— 负控：不设 `CASCADED_EDITOR_UI`、显式 `CASCADED_EDITOR_SHELL=off` 起仅后端服务并跑门控帧，断言 **ImGui 壳没有被创建**（读数里没有 `shell_ui_handle` / `shell_onframe`、窗口计数不增）；`CASCADED_EDITOR_SHELL_SELFTEST=no-frame-host` —— 红态：`CASCADED_EDITOR_UI=imgui` 但 C++ 帧宿主**不注入 `IImGuiUI` 回调**（等价于"没有帧宿主"），用例必须失败并点名 `E_EDITORSHELL_NO_ONFRAME`（OnFrame 不被调 ⇒ 四窗不存在）。两个值只由 `TestEditorImGuiShell` 读，生产不设。

**渲染原型门控（editor-web-render-spike）**：`CASCADED_EDITOR_SPIKE=web-render` 时服务起**一个全客户区单
WebView2 控制器**加载 `spike.html`（原型窗），而不是三分区的 index.html + assets.html；帧与对账数据走同一条
`/ws`（`spike-hello` / `spike-frame` / `spike-report`，形状见 `Scripting/Managed/Editor/PROTOCOL.md` §7），
只有该门控开启时才识别这三类消息。**双后端**：D3D12 与 Vulkan 各有一份非绑定面原生助手（同一
`IWebRenderSpikeProvider` 接口、模块实例名都是 `WebRenderSpike`，按加载的后端模块二选一），托管侧与网页侧完全相同；
两者都走 `path=cpu-readback`（零拷贝只研究、不实现）。控制器关闭同样先于 `hostfxr_close`（`Host.Shutdown` 第一步 →
`EditorService.Shutdown` → `SpikeWindow.Close`）；默认端口 **18393**、默认 WebView2 数据目录
`<统一临时根>\cascaded-editor-webview2-spike`（独立，避开 18390/18391/18392 与默认目录）。**默认关**：不设时既有
三分区编辑器与两个控制器行为不变。C++ 用例 `TestWebRenderSpike` 只起进程/读回断言，不建控制器（建控制器
只有托管侧能做），两个后端各跑一次。

**资产浏览器（editor-asset-browser）**：底部通栏**独立资产浏览器 dock**（第二个 WebView2 控制器加载
`assets.html`，与右侧对象检查器分离），对应命令 `list-assets`（非对象作用域，无 `objectId`）：主线程
命令执行内用门面 `IResourceRegistry::GetResourceRootPath` 取资源根、`Directory.EnumerateFiles` 递归枚举、
扩展名定种类（`.shLib` / `.tex` / `.mesh` / `.res` / 其它 → `file`）。条目**只有 path + kind 两个字段**
（2026-11-25 用户裁定：不加强制固定元数据），dock 渲染**两列（路径 / 种类）**；条目形状与失败码见
`Scripting/Managed/Editor/PROTOCOL.md` 第 2.6 / 3 节。
每次成功枚举与上一次快照比对，有增删就广播 `assets-changed`（`fields: { added, removed }`，无
`objectId`），客户端收到后重发 `list-assets`。目录存在但无文件 = `ok=true` 空数组；门面未绑 / 根空串 /
根目录不存在 / 枚举 IO 错误 / 门面底层抛错一律 `E_ASSET_ROOT`（处理内捕获，**不穿出到 `Host.Tick`
外层 catch** —— 那会让客户端收不到 result 而静默挂起）。门面表（编号 13）在门控开时按需绑定一次，
门控关时零行为。

**代码型源显示（editor-code-source-display）**：代码型资产**隐程序集、显源文件**。显示提供者按
`(种类, 路径)` 注册（精确绑定 → 种类默认 → 默认提供者），生产注册点钉死
`(shader-library, VulkanShaderLibrary.shLib)` / `(shader-library, D3D12ShaderLibrary.shLib)` /
注册显示资源 `(csharp-script, Scripting.Managed.dll)`；路径不同的探针 shLib（如
`ShaderLibraries/Browser.shLib`）落默认提供者仍显。shader 侧的源映射**从 shLib 字节读**：
`m_ShaderFiles` 是 ShaderLibrary 的第一个字段（开头 uint64 条数，键按「uint64 长度 + ASCII」序列化，
`m_ShaderFiles` 键与 `ShaderFileInfo.path` 都写源路径串），主线程按字节取出实际编译进库的源路径、
映射 `CAResources/<路径>.slang`；C# 侧扫工程根下 `Scripting/` 的手写 `*.cs`（排除 `obj/`、`bin/`）。
源条目 `kind` = `shader-source` / `csharp-source`，`path` = **相对工程根**（数据型仍是相对资源根）；
缺源文件的历史路径仍产条目（`kind` = `shader-source-missing`），128 个生成绑定源
（`out/build/<preset>/codegen/bindings`）本批不显示但有 `source-omitted` 标记条目给出取回目录。
C# 源根不存在 / 不可读时 `list-assets` 回 `E_ASSET_ROOT` 点名原因（不静默空列表）。IO 全在主线程
（读 shLib 字节 / 扫源 / 查源路径存在性），提供者纯投影。
条目形状与路径基准见 `Scripting/Managed/Editor/PROTOCOL.md` 第 2.6 / 5 节；红态与验收见
`Test/GPUBackendTester` 的 `TestCodeSourceDisplay`（独立进程；`CASCADED_EDITOR_SOURCE_DISPLAY=off` 时
程序集落默认提供者仍显）。

**源显示的视觉验收抓窗钩子（test 侧）**：`CASCADED_EDITOR_SOURCE_DISPLAY_CAPTURE=<png 路径>` —— 设了时
`TestCodeSourceDisplay` 把它映射到编辑器既有的 `CASCADED_EDITOR_SELFTEST=capture-dock=<png>`（dock 控制器
就绪后每约 0.5 秒用 `CapturePreviewAsync` 覆盖落盘，**不置前、不最小化、不移动用户窗口**）。抓窗前该用例会先
**制造一次数据型增删**（临时写一个 `CaptureRefreshProbe.res` 再删掉）→ 两次 `assets-changed` 让 dock 重拉，
把画面从红态（③ 源根非法留下的错误 banner）拉回「8 条源列表」这个正控状态；随后再推约 3 秒帧让 dock 画完，
最后断言 PNG 非空（画面内容由视觉验收用 read_image 核对）。路径按 Wide 读写（中文文件名如
`evidence/3.2-截图.png` 不被 ACP 转换弄坏）。该开关只由测试读，生产脚本不设。

**单窗口三分区**：`NewWindow(1280, 720, "Cascaded 编辑器")` 建**一个**窗口（GetWindowCount 增量仍 1，
MUST NOT 第二壳窗口）；`GetNativeWindowHandle` 返回 `HWND*`，解引用一次拿到父 HWND 贴两个 WebView2
子控制器。三分区：① 场景视口（左上）宽 = 客户区宽 − 面板宽、高 = 客户区高 − dock 高；② 对象检查器
（右上）`controller.Bounds = (ViewportWidth, 0, PanelWidth, ClientHeight − DockHeight)`；③ 资产浏览器
dock（底部通栏）第二控制器 `Bounds = (0, ClientHeight − DockHeight, ClientWidth, DockHeight)`。窗口
尺寸变化同步两个子 HWND 布局、两个控制器 Bounds 与视口区域，并按新视口（高 = ClientHeight −
DockHeight）重建捕获目标与图。左侧视口由 scene view 渲染（`Shaders/Test/TestSimpleTriangle`，72 字节
顶点、绿底红三角），每帧复用同一张图 `SubmitGraph` + `WaitIdle` 并 `Present`。`set-size` 要求宽
**> 面板宽**且高 **> dock 高**，否则 `E_INVALID_ARG`（杜绝视口宽 ≤ 0 或视口高 ≤ 0）。

**ImGui 壳模式（editor-imgui-shell）**：`CASCADED_EDITOR_UI=imgui` 时编辑器换成「仅后端供数 + C++ 帧宿主 + C# ImGui 壳」：**强制**仅后端（即使设了 `CASCADED_EDITOR_SHELL=on` 也不建 WebView2 壳窗，读数 `shell=off` 自证），服务照常走 HTTP/WS 供数与 `list-assets`。C++ 侧载体（`Test/GPUBackendTester` 的 `TestEditorImGuiShell`）初始化 `IMGUIContext` 并同时开 `CASCADED_IMGUI_DOCKING_FRAME=1`，每帧跑门控 docking 帧（`UpdateSystem → 宿主 Tick → UpdateIMGUI → PrepareDrawData → Draw → Present → ExecuteGraph`），读到托管侧写出的 `shell_ui_handle` 后用反向表 `ResolveImpl` 取代理、`SetFrameCallback` 注入 —— 这一步就是"帧宿主"，没有它 `OnFrame` 永不被调。C# 壳（`ImGuiEditorShell`，实现 `IImGuiUI`）在 `OnFrame` 里画四个窗：`SceneView`（scene id=0，外部 `GPUTexture`，三红顶点三角 + 着色器 `Shaders/Test/TestSimpleTriangle` + 清屏 `(0,0.5,0,1)`，读回背景 `(0,128,0)`、三角 `(255,0,0)`，纹理按 SceneView 返回的内容区 1:1 重建）、`资产浏览器`（scene id=1，**CEF 实时帧**（cef-realtime-web-panel 3.2：`CefPanelHost`：ICefPanel 每帧 `Pump` 推进 CEF、把后端 pooled 纹理交给 `SceneView`；输入经 CEF 原生 `SendMouse*`；oracle 由 C# 迷你 CDP 客户端 `CefCdpClient` 读 DOM；旧的 WebView2 快照链不再参与生产壳）、`Hierarchy` / `Console` 占位窗（窗名全部沿用 IMGUIContext DockBuilder 名单的现有英文名，不新增名单项、不用中文「检查器」——检查器面板与命令协议是后续批）。资产面板是 **CEF 实时帧**（`CefPanelHost`）：每帧 `ICefPanel::Pump()` 泵 CEF 消息循环，`OnAcceleratedPaint` 在回调内把共享句柄拷进后端 pooled 纹理并写 `cef_frame_count`，没有捕获间隔、没有补捕、不保留旧帧（失败帧写 `cef_error` 并在下一次回调重试）；输入（鼠标释放）打戳 `cef_input_inject_frame`，oracle 首次读到 `details.open` 变化时记 `cef_input_reflect_frame`，两者差 ≤ 2 个回调帧。**真实滚轮**：资产探针初始化时注册 `IWindowSystem.SetScrollCallback`（10 类窗口回调之一；`IMGUIContext` 原来注册的 GLFW→ImGui 转发被 supersede，ImGui 壳不需要 io 滚轮），累积**事件窗口**（停靠态=主窗，拖出态=平台视口窗；本引擎的平台视口窗由 `ImGui_Impl_CreateWindow` 经 `IWindowSystem::NewWindow` 创建，所以同一个全局回调对浮窗也生效）的纵向滚动量，并把事件窗口的局部鼠标**换算到主视口相对坐标**（补上「事件窗口客户区原点 − 主窗客户区原点」，与 SceneView 返回的内容区矩形同一坐标系）；悬停资产面板内容区时经 CEF 原生 `SendMouseWheelEvent` 转发（一格 120 像素 = Win32 `WHEEL_DELTA`；GLFW yoffset 正=上、CEF deltaY 正=下，取负），非悬停滚轮丢弃、关停注销；诊断读数 `cef_wheel_events` / `cef_wheel_last` 记回调收到的事件数与最后一次换算坐标。**拖出态拖回**：`IMGUIContext::UpdateDockingFrame` 记下「被 ImGui 拖动的窗口是否浮在平台视口里、是不是资产浏览器」，松手时若它仍浮着且鼠标落在主窗内，就重建默认 docking 布局把它重新停靠（原生跨视口停靠成功时不会重复重建）；拖动期间帧宿主写 `shell_drag_moving` / `shell_drag_payload` / `shell_drag_clickoffset` / `shell_drag_mouse` / `shell_drag_hovered` 诊断读数。**SceneView / 资产浏览器 / 占位窗一律 `ImGuiWindowFlags_NoScrollbar`**（内容就是 1:1 的纹理，避免与网页纹理里烤进去的滚动条并存）。网页自身滚动条的**拖动**不响应（合成事件到不了合成器滚动条，平台限制），可用路径是滚轮。壳的读数写进 `CASCADED_EDITOR_READINGS_FILE`：C# 侧 `shell_*`（`shell_onframe` / 四窗标记 / `shell_rect_*` / `shell_cef_frame_count` / `shell_asset_display` / `shell_cef_input_inject_frame` / `shell_cef_input_reflect_frame` / `shell_shutdown` / `shell_udf_cleanup` …），C++ 侧补 `shell_frame` / `shell_pump` / `shell_platform_viewports` / `shell_hung` / `shell_dock_root` / `shell_winrect_*` / `shell_windocked_*`（ImGui 平台视口与 Win32 消息泵是 C++ 概念）。CEF 面板自己的读数（`cef_frame_count` / `cef_onframe_ready` / `cef_tree_*` / `cef_forward_*` / `cef_input_inject_frame` / `cef_input_reflect_frame` / `cef_closed` …）由 `CefPanelHost` 每帧写进同一份读数文件。关停：`CASCADED_EDITOR_STOP=1` → `EditorService.Shutdown` → `ImGuiEditorShell.Shutdown` → 资产面板控制器 `Close` + UDF 残留检查（`shell_udf_cleanup` 如实记 `removed` / `absent` / `partial:N`——Edge 子进程锁文件是既有平台行为，不判失败）+ 场景纹理释放。不设 `CASCADED_EDITOR_UI` 时既有 WebView2 三分区壳逐字不变（`TestEditorWindowPanel` 零差异）。

**WebView2 依赖与缺失行为**：NuGet `Microsoft.Web.WebView2`（版本见 `Scripting/Managed/Scripting.Managed.csproj`，`build.py` 从 NuGet 缓存显式拷 `WebView2Loader.dll`）；运行期需要 WebView2 Runtime。运行时缺失/创建失败 → 日志 `[编辑器] 禁用：…运行时缺失…` 并走关闭路径（不静默、不崩）。**导航判据分两级**：对象检查器沿用 `NavigationCompleted.IsSuccess` 或 `HttpStatusCode >= 100`（HTTP 错误页也算导航成功，只有网络失败才禁用）；**资产浏览器 dock 的 4xx/5xx 一律当失败**（拿到"页面未构建"说明错误页说明 dock 不可用 → 明确禁用）。两个控制器各有独立的错误/导航通道（`EditorWindow.DockError`），窗口关闭处置两个控制器。**静态资源根**是 `bin/editor-web/`：解析顺序为 `AppContext.BaseDirectory`（非空时）→ 程序集所在目录（hostfxr 下 `Assembly.Location` = `bin/Scripting.Managed.dll`）→ 进程可执行文件目录，结果必须是绝对路径；启动后第一次请求时日志打印 `[编辑器] 面板静态根：<绝对路径>`（同一条也写进 `CASCADED_EDITOR_READINGS_FILE` 指定的读数文件 —— `TestEditorWindowPanel` 的静态页判据按这个**服务实际用的绝对路径**判资源在不在，不再自己按 CWD 另算一遍）。`index.html` 或 `assets.html` 缺失都返回**说明原因的错误页（503）并写日志**，`assets.html` 单独缺失也一样（不是 404 纯文本）；hostfxr 下 `AppContext.BaseDirectory` 实测为空字符串，早期实现因此退化成相对 CWD 的 `editor-web`，导致面板永远 503，已由 tasks 1.11 修复）。

**两层像素证据**：① 离屏捕获目标 Readback 中心精确 `(255,0,0,255)`；② 窗口**真实 swapchain backbuffer 呈现前读回**视口中心精确红：`Readback(窗口 backbuffer)` 登记"下一帧 Present 前捕获" → 跑一帧含 Present 的图 → `token->Wait()`；Vulkan 走 `TRANSFER_SRC` 能力位（不含则明确拒绝返回 null token），D3D12 走 `COPY_SOURCE` 状态转换，色序按格式（Vulkan 常为 BGRA，D3D12 常为 RGBA）。屏幕捕获（WGC/BitBlt/DXGI）在本机虚拟显示适配器环境中抓不到硬件 flip 内容（原生 C++ 正控也白），已降为 `CASCADED_EDITOR_DISPLAY_PROOF=1` 的可选诊断，不参与断言。

**读数行**：`[编辑器 读数] probe=editor tick=… state=… mode=main-thread port=… objects=1 invalidated=… windowSelf=… client=… panel=… viewport=… dock=… controller=… nav=… navHttp=… dockController=… dockNav=… dockNavHttp=… exec=… capture=… graphSelf=… captureSelf=… wtarget=… passes=2 presents=1 nativeCalls=… cmdRequest=… cmdCalls=…`；C++ 用例（`TestEditorWindowPanel`）据此断言三分区（面板 / 视口 / dock 三矩形铺满客户区、视口高 = 客户区高 − dock 高）、两控制器就绪、视图渲染与命令计数。**渲染原型门控开着时**这一行在末尾追加：`spikeController=… spikeNav=… spikeNavHttp=… path=<实际路径，本批 cpu-readback> webview2Version=<浏览器版本> spike=1 spikePage=… spikeWebgpu=… spikeFrames=… spikeMatched=… spikePath=<同上> spikeError=<失败码或 ->`——`TestWebRenderSpike` 据此断言原型页握手、逐帧同源对账数、路径与 WebView2 版本；`path=cpu-readback` 同时是"实现不是零拷贝"的运行期读数。

## 场景框架（csharp-scene-foundation：阶段 5 首切片）

`Scripting/Managed/Scene/` 七个文件，全部是 C# 层：场景数据模型、带版本 JSON 编解码、脚本生命周期钩子、
场景运行时、场景→图翻译，以及用例驱动 `SceneProbe`。**引擎 / 后端接口与绑定面零改动**（codegen 产物逐字节不变）。

### 数据模型（`Scene/Scene.cs`）

| 类型 | 内容 | 约束 |
|---|---|---|
| `Scene` | `Name` + `Entities`（`List<Entity>`） | 首切片无父子层级、无场景设置、无相机 |
| `Entity` | `Id` + `Name` + `Transform`（必有）+ `MeshRenderer`（可选） | `Id` = `Guid.NewGuid().ToString("D")`，**持久 uuid 字符串**；创建时生成、保存再加载逐字不变。**不复用编辑器运行期整数编号**（`EditorService.s_nextObjectId` 服务重启就变） |
| `Transform` | `Position` / `Rotation` / `Scale`，各一个 `float3`（生成的 `GraphicsBackend.float3`，字段 `x/y/z`） | `Rotation` 是欧拉角；**序列化保留、渲染暂不施加**（见下文限制） |
| `MeshRenderer` | `ShaderPath`、`Color` 和一种几何来源 | `Create` 创建内联三角形，`FromMesh` 引用 OBJ 导入产物的资源根相对路径。 |

### 导入网格与场景文件

假设内容里的 `Models/B.obj` 已由 OBJ 导入器生成 `Models/B.mesh`，游戏脚本可使用现有场景入口保存并注册它。

```csharp
var scene = Scene.Create("展示");
var model = scene.AddEntity("模型");
model.MeshRenderer = MeshRenderer.FromMesh("Shaders/Test/TestSimpleTriangle",
    SceneValues.Vec(1, 1, 1), "Models/B.mesh");
SceneCodec.Save(scene, "display.scene.json");
SceneRuntime.Register(SceneCodec.Load("display.scene.json"));
```

含引用的文件写为 v2，每个渲染组件恰好包含 `meshPath` 或 `vertices`。场景加载时校验文件结构，渲染时读取 CAMH v1 并复用同次激活的几何。索引决定组面顺序，实体颜色乘以网格顶点色，位置应用实体缩放和平移。错误诊断包含实体 UUID、资源键和原因。仅含内联几何的场景继续使用下面的 v1 格式。

`SceneCodec.Save(scene, path)` / `SceneCodec.Load(path)`，UTF-8 JSON、缩进可读：

```json
{
  "formatVersion": 1,
  "scene": {
    "name": "场景甲",
    "entities": [
      {
        "id": "50500213-3831-4c7b-8d39-ee17303fb376",
        "name": "主三角",
        "transform": {
          "position": [0.25, 0, 0],
          "rotation": [0, 0, 1.5707964],
          "scale": [2, 2, 2]
        },
        "meshRenderer": {
          "shaderPath": "Shaders/Test/TestSimpleTriangle",
          "color": [1, 0, 0],
          "vertices": [-0.25, -0.25, 0, 0.25, -0.25, 0, 0, 0.5, 0]
        }
      },
      { "id": "…", "name": "没有渲染成分", "transform": { … }, "meshRenderer": null }
    ]
  }
}
```

- **编解码是手写的**（`Utf8JsonWriter` 写 / `JsonDocument` 读，逐字段显式读写与校验）。**不用** CodeGen 给 C# 发射的 codec（只覆盖跨 ABI 的 C++ 记录、`internal`、块头是类型 / 布局哈希而非文件版本、反序列化单向）；**也不用** `JsonSerializer.Serialize(生成镜像)`（生成镜像是 public **字段**，STJ 默认不序列化字段，会得到空对象）。
- **文件里只有名字 / 字符串，没有句柄数值**：句柄是进程内 `(代际<<48)|序号` 值，不可持久化。v1 内联夹具往返文件里出现的字段名恰好 13 个（`formatVersion` / `scene` / `name` / `entities` / `id` / `transform` / `position` / `rotation` / `scale` / `meshRenderer` / `shaderPath` / `color` / `vertices`），多一个都算红。
- **失败通道（显式报错，不静默）**：

| 情形 | 抛什么 | 消息点名 | 实测原文（节选） |
|---|---|---|---|
| JSON 解析失败 / 文件截断 | `SceneFormatException` | 文件路径 + 「解析失败」 | `场景文件解析失败：test_output/scene_probe_truncated.json（JSON 不完整或格式错：… LineNumber: 55）` |
| `formatVersion` 缺失 | `SceneFormatException` | 缺哪个字段 | `缺少必填字段 顶层.formatVersion：…` |
| `formatVersion` 不支持（如 999） | `SceneFormatException` | 文件里是几、只支持几 | `formatVersion 不支持：文件是 999，本程序支持 1 至 2（…）` |
| 必填字段缺失（id / transform / …） | `SceneFormatException` | `entities[N].字段` | `缺少必填字段 entities[0].id：…` |
| 字段类型错（如 position 不是三元数组） | `SceneFormatException` | 哪个字段、期望什么形状 | `字段 entities[0].transform.position 不是数组：…` |
| 读不到 / 写不进文件 | `IOException` | 完整路径 | `保存场景失败：…\不存在目录\scene_probe_io.json（DirectoryNotFoundException: …）` |

  一律**不返回半个场景、不静默补默认值**。**`Load` 只做格式 / 结构校验，不查资源存在性** —— Load 是纯文件操作，没有后端入口；着色器路径是否登记由**渲染期**校验（见下）。

### 脚本生命周期钩子（MODIFIED `csharp-script`，additive）

| 钩子 | 什么时候被调 | 默认实现 |
|---|---|---|
| `UserScript.OnEngineReady(IWindowSystem)` | 既有入口，两张表都绑好之后**整个进程只调一次**（判据逐字不变） | 建一个保持可见的窗口（既有行为） |
| `UserScript.OnStart(Scene)` | `SceneRuntime.Register(scene)` 时一次；**重复注册同一个场景对象不重复调** | 只累加 `StartCount` 并记下场景名（不做事） |
| `UserScript.OnUpdate(Scene, GameUpdateContext update)` | 活动场景每次模拟更新调用一次，和本次游戏脚本共享 `DeltaSeconds` 与动作快照 | 累加 `UpdateCount` 并记录时间步长与场景名 |

- 激活方式只有一条：脚本 / 测试显式 `SceneRuntime.Register(scene)`；想停掉就 `SceneRuntime.Unregister()`。
- **默认无活动场景 = 零行为**：跳过场景钩子、建图、提交与场景日志；游戏会话继续分发更新（既有 18 条 tester 用例的 name / status 与改前基线一致，见 `docs/testing.md` 的最小集合）。
- 绑定挂在 `Host.Tick` 里、`EditorService.Tick` **之后**：`SceneProbe`（仅开关打开时）→ `SceneRuntime.Attach(后端, 游戏窗口, 可选离屏目标)` → `SceneRuntime.Tick(update)`。`Shutdown` 与窗口重绑都会先释放场景的表面与场景窗口。

### 场景→图翻译（每帧）

- 窗口模式下，场景运行时按**宿主绑定窗口的尺寸**自己 `IWindowSystem.NewWindow(width, height, "C# 场景窗口", visible:true, …)` 建场景窗口（表面带真实句柄；宿主手上那个 `IWindow` 只有实例指针、句柄为 0，拿去做 `GetWindowHandle` 会被判失效），再建一张**同尺寸离屏捕获目标**；窗口 + 离屏各一个同逻辑 pass，最后一帧 `SubmitGraph` + `WaitIdle`。
- 离屏宿主通过同一 `Attach` 入口提供捕获目标，场景按原有实体与着色器分组为该目标建图。调用方持有目标，渲染器重建图时仅释放自己的引用。网格回归在两个后端的实际读数为 `size=320x240 pass=1 present=0`，关闭后为 `graph=0 capture=0`。复跑命令见[测试入口](../docs/testing.md)。
- 顶点：内联顶点先乘 `Transform.Scale`、再加 `Transform.Position`；顶点色取该实体的 `MeshRenderer.Color`。实测第一个顶点 `(-0.25,-0.5,0)` = 局部 `(-0.25,-0.25,0)` × `Scale(2,2,2)` + `Position(0.25,0,0)`（`v0xMicros=-250000 v0yMicros=-500000 v0zMicros=0`）。
- **按 `ShaderPath` 分组**：同一份着色器的所有三角形并进**同一个 pass**（一张顶点缓冲里串多个三角形，顶点色逐顶点给）。原因：糖层的 `AddTrianglePass` 每个 pass 的附件都是 `eAttachmentLoadOp.eClear`，同一目标上第二个 pass 会把前一个 pass 的画清掉。
- **已知限制（醒目，首切片诚实登记）**：
  - **`Rotation` 序列化保留，但渲染暂不施加** —— 只施加 `Position` / `Scale`（用例里主三角的 `Rotation` 是 `(0,0,π/2)`，而顶点读数仍是未旋转值，这条被断言钉住）；
  - 一个场景里出现**两种以上 `ShaderPath`** 时，后一个分组的 pass 会清掉前一个分组的绘制（要正确合成得给糖层加「不清屏」的 additive 重载，留后续切片）；
  - 每个实体可绘制内联三角形或导入的 CAMH 网格，视口固定为整张目标；
  - 场景窗口只建一次、**不关**（与脚本建的窗口同一弱持有约定：不 `CloseWindow()` 就活到进程退出；`Host.Shutdown` / 窗口重绑时才关）。
- **资源存在性在渲染期校验**：建图前用后端元数据查询 `FindRootStructData(shaderPath)`，未命中就抛 `SceneRenderException` 并点名该路径（宿主转成非零返回码 `4`），**不静默跳过该实体、不假成功**。实测：引用 `Shaders/Test/csharp_scene_missing_shader` 的场景 → `Tick` 回值 `4`，错误文本点名该路径；同一份文件**能正常加载**（`Load` 不查资源，`badResLoad=ok`）。

### 读数行与环境变量

```
[托管 读数] probe=scene-idle   tick=… active=0 onStart=0 onUpdate=0 renderFrames=0 …     ← 注册之前的零行为
[托管 读数] probe=scene-format rtChecked=54 rtMismatch=0 file1Bytes=… diffBytes=… reloadDeltaMicros=500000
                               trunc=… version=… missingId=… badType=… missingVersion=… saveIo=IOException
                               badResLoad=ok badResEntities=1 keysTotal=13 keysUnknown=0
[托管 读数] probe=scene-state  tick=… active=… onStart=… onUpdate=… lastDtMicros=… startScene=… renderFrames=…
                               entities=… rendered=… vertices=… shaderGroups=… firstEntityId=…
                               graph=… graphSelf=… capture=… captureSelf=… size=WxH pass=… present=…
                               v0xMicros=… v0yMicros=… v0zMicros=…
```

| 变量 | 作用 | 默认 |
|---|---|---|
| `CASCADED_CSHARP_SCENE_PROBE=1` | 启用场景用例驱动（只有 `TestCSharpScene` 在自己的 Tick 之前设置、之后清理；生产脚本不设，注册场景走 `SceneRuntime.Register`） | 不设 |
| `CASCADED_CSHARP_SCENE_SELFTEST` | **仅 Debug**：`skip-onupdate`（Tick 故意不调 `OnUpdate` → 用例必须 `E_SCENE_DT` 判红）/ `bad-color`（顶点色换蓝 → 中心不再是纯红 → `E_SCENE_PIXEL` 判红）；写错模式名时 `Tick` 明确报错，不静默空转 | 空串 |

## 构建

```powershell
python build.py --config Debug
```

托管侧由 `build.py` 的托管段编译，产物（`Scripting.Managed.dll`、`Scripting.Managed.runtimeconfig.json`、`Scripting.Managed.deps.json`）拷到 `out/build/x64-debug/bin/`，与 `CSharpHost.dll` 同目录 —— `hostfxr` 按路径找程序集，同目录最省事。

- **缺 .NET SDK 时构建失败**（不静默跳过）：报 `托管侧构建失败：缺少 .NET SDK：PATH 里找不到 dotnet 命令…`。
- 要走"明知没有托管侧"的路，加 `--without-managed`：构建成功，并打印 `已跳过托管侧，C# 不可用（--without-managed）：产物目录里不会有 Scripting.Managed.dll`。

`nethost` 由 CMake 在 `%ProgramFiles%\dotnet\packs\Microsoft.NETCore.App.Host.win-x64\*\runtimes\win-x64\native` 里**取最新的一份**（不写死版本）。找不到时引擎照样能编出来，运行期会报错并列出找过的路径。

## 反向接口：C# 实现引擎接口（`ResourceFactoryBase` / `ResourceBase`）

绑定面第一次出现"实现方在托管侧"的接口（csharp-reverse-interface-binding）：`resource_management::IResourceFactory`
与 `resource_management::IResource` 用 `CA_BIND_REVERSE()` 标注，生成器产出**公开抽象基类**
`ResourceFactoryBase` / `ResourceBase`（在 `Scripting.Generated.Bindings.ResourceManagement` 命名空间里，
与接口同镜像命名空间），C# 继承它们写自己的工厂与资源。原生细节（函数指针槽、`GCHandle`、句柄）全部在
`internal` 的 `IResourceFactoryBindings` / `IResourceBindings` 里，公开签名只有托管类型。

**C# 工厂（两种语言对称）**：

```csharp
using Scripting.Generated.Bindings.ResourceManagement;

internal sealed class MyResource : ResourceBase
{
    public override byte[] Serialize() => new byte[] { 0xDE, 0xAD, 0xBE, 0xEF };
}

internal sealed class MyFactory : ResourceFactoryBase
{
    public override string GetResourceType() => "MyResource";
    public override ResourceBase Create() => new MyResource();
}

// 注册（C++ 侧）：句柄 + 借用指针 + 释放回调，三样一起交给资源系统的工厂注册表
//   RegisterFactory("MyResource", handle,
//                   static_cast<IResourceFactory*>(factoryTable->ResolveImpl(handle)),
//                   factoryTable->ReleaseImpl);
ulong handle = IResourceFactoryBindings.Create(new MyFactory());
```

C++ 原生工厂**原生继承** `resource_management::IResourceFactory`（`GetResourceType()` / `Create()`），
走同一张工厂注册表；`Create()` 不收 `ResourceManagingSystem` 参数 —— 工厂只构造对象，注册由系统负责。
两种语言工厂的对照判据写死期望表（类型名 / 字节 / 失败都抛异常），不用"行为一致"这种散文。

**所有权与寿命（单一强所有者，C# 句柄是借用令牌）**：反向工厂用 `IResourceFactoryBindings.Create` 拿到
**强句柄**（kind 1 —— 句柄表持代理的 `shared_ptr`，这就是它唯一的强所有者）；反向资源用
`IResourceBindings.CreateProxy` 拿到**借用句柄**（kind 4 —— 句柄表不持强引用，资源注册表里那份
`shared_ptr` 才是唯一强所有者，代理析构时自己把借用项退役）。两种句柄上的 `Dispose`（内部调
`ReleaseImpl`）都只释放"调用方这一份"：**之后同一句柄报 1001，但注册表仍持有对象**（`GetResource(路径)`
仍是同一个实例、`ReverseKeepAliveCount` 仍是 1）。注册表释放/替换时：反向工厂调 `release(handle)`
（`__ReleaseImpl` → 掉强引用 → 代理析构 → `releaseUser` → 托管桥 `GCHandle.Free`，**唯一一次 Free 在
托管侧**）→ 保活计数归零；反向资源由注册表那份 `shared_ptr` 析构触发同一条链。重复 `Dispose` 幂等返回
1001，不崩。C# 不要自己持有原生指针或试图释放它。

**跨模块注意**：句柄表是生成在头里的 `inline` 函数 + 函数级 `static`，EXE 与 DLL 各一份 —— 句柄只能在
**创建它的模块**（这里是 `CSharpHost.dll`）里解析。C++ 调用方 MUST 用反向函数表的 `ResolveImpl(handle)`
拿借用指针、用 `ReleaseImpl(handle)` 释放，MUST NOT 调自己模块里那份 `<线形>__*` 函数（会查错表）。

**失败契约**：C# 覆写抛的异常在托管桥里被捕获（不穿过 C ABI），长度槽返回 `UINT64_MAX` 哨兵；代理中止
（写路径**不写、不提交**）并把错误落槽，**下一次注册线程调用**抛
`cascaded_reverse::ReverseBindingError`（`Code()` = 1012，消息含反向标识与原始异常文本）。非注册线程调用
被代理拒绝（1005，C# 覆写不会执行）。工厂 `Create` 失败按**异常**：C# 抛异常或返回 `null` 都让 C++
侧的 `CreateResource` 抛 `resource_management::resource_creation_error`，系统不注册空资源
（`HasResource(路径)` 为 false，下一次调用会重新调 `Create`）。

**`Deserialize` 不支持（本批）**：`IResource::Deserialize` 用
`CA_BIND_SKIP(Deserialize, "本批不支持反向读，另立批")` 排除，`ResourceBase` 里**只有 `Serialize` 一个
抽象方法**。代理的 `Deserialize` 存在但抛 `ReverseBindingError(1013)`。读回路径仍走 `TResource`。

### 导入器也是反向接口（拉取式，`resource-importer-refactor`）

`resource_management::ResourceImporter` 与 `resource_management::ResourceImporterProductions` 同样用
`CA_BIND_REVERSE()` 标注，C# 侧继承 `ResourceImporterBase` / `ResourceImporterProductionsBase` 写自己的
目录级导入器。**产出是拉取式的**：原生管线调 `Produce()` 拿到迭代器，再逐条
`HasNext()` → `NextPath()` + `NextResource()`；导入器**只产对象、不注册**，注册 / 替换 / 落盘全由
`ResourceImportingSystem::ScanSourceDirectory` 做（先 `ReleaseResource(路径)` 再 `RegisterResource`，
所以重扫会换掉旧对象）。

```csharp
using Scripting.Generated.Bindings.ResourceManagement;

internal sealed class MyRes : ResourceBase
{
    public override byte[] Serialize() => new byte[] { 0xC5, 0x01 };
}

internal sealed class MyProductions : ResourceImporterProductionsBase
{
    private readonly string[] m_Paths = { "My/A.res", "My/B.res" };
    private int m_Index;
    public override bool HasNext() => m_Index < m_Paths.Length;
    public override string NextPath() => m_Paths[m_Index];
    public override ResourceBase NextResource()
    {
        ResourceBase resource = new MyRes();   // 一条产出换一个对象
        ++m_Index;                             // 取走一条即推进
        return resource;
    }
}

internal sealed class MyImporter : ResourceImporterBase
{
    public override string GetTags() => "MyImporter";
    // C# 反向实现读不到管线传入的扫描根，目录 MUST 自己声明（空 = 跟随，但托管侧看不到那个值）。
    public override string GetSourceDirectory() => "C:/assets/src";
    public override string GetDestDirectory() => string.Empty;
    public override ResourceImporterProductionsBase Produce() => new MyProductions();
}

// 注册（C++ 侧）：强句柄 + ResolveImpl 借用指针 → ResourceImportingSystem::AddImporter
ulong handle = ResourceImporterBindings.Create(new MyImporter());
```

**所有权**：`Produce()` 返回的迭代器由管线持有的 `shared_ptr` 管（C# 侧用 `CreateProxy` 造原生代理），
每次 `NextResource()` 交出的资源同样由管线包 `shared_ptr(ptr, delete)` 后注册 —— 与
`CreateResource` 同构，注册表是唯一强所有者；`ReleaseResource` 之后代理析构 → `releaseUser` →
`GCHandle.Free`，`ReverseKeepAliveCount` 从 1 归 0，旧句柄重复释放报 1001。**MUST NOT 用
`ResolveImpl` 处理新对象**（新对象还没有代理/借用句柄，必须 `CreateProxy`）。

### 源导入器（PNG 贴图 / OBJ 网格，`source-importers-png-obj`）

`Scripting/Managed/Assets/Importers/` 下有两个真实的 `ResourceImporterBase` 实现：`PngTextureImporter`
（`.png` → RGBA8 `Texture2D`，纯 C# 解码：全部 IDAT 拼一条 zlib 流 + 逐块 CRC32 + adler32 尾校验 +
五种滤波重建，不支持的位深/颜色类型/隔行明确拒绝）与 `ObjMeshImporter`（`.obj` → `Mesh`：位置 float3 +
写死白色 float3 的 stride 24 布局，四边面扇形三角化）。两者都**直接 new 资产交迭代器、不调注册表、
不经工厂 / AssetDatabase**；② 路径是源相对路径镜像 + 扩展名替换（`Images/A/Test.png` →
`Images/A/Test.tex`、`Models/B.obj` → `Models/B.mesh`），注册 / 落盘由管线
`ResourceImportingSystem::ScanSourceDirectory` 做。

**接入仍是测试驱动**（C# 侧没有 `AddImporter` / `ScanSourceDirectory` 绑定，与上面的导入器探针同一条
路）：门控 `CASCADED_SOURCE_IMPORTERS=1` 时 `Host.Tick` 调 `SourceImporterDriver` 绑三张反向表，再用
`ResourceImporterBindings.Create` 造两个导入器的强句柄写进读数文件；`TestSourceImporters`（**独立
进程**用例，不进全量顺序跑）读句柄 → `ResolveImpl` → `ResourceImportingSystem::AddImporter` →
`ScanSourceDirectory`。源根由 `CASCADED_SOURCE_IMPORTERS_DIR` 声明（默认工程内 `CAResources/`，测试传
临时绝对路径隔离）。默认关：不绑表、不建导入器、不写读数、不落盘。

**视觉验收抓窗（3.2）**：`TestSourceImporters` 还读一个**仅测试用**的开关
`CASCADED_SOURCE_IMPORTERS_CAPTURE=<png 路径>` —— 设了就把路径映射到编辑器既有的 dock 抓窗钩子
（`CASCADED_EDITOR_SELFTEST=capture-dock=<png 路径>`：dock 控制器就绪后每 30 帧用
`CapturePreviewAsync` 覆盖落盘，不置前、不最小化、不移动用户窗口），并在 list-assets 断言之后再推
约 3 秒的帧让 dock 把条目画出来，最后断言 PNG 非空。不设时行为与不带抓窗的用例完全相同。

## 环境变量

| 变量 | 作用 | 默认 |
|---|---|---|
| `CASCADED_CSHARP_RUNTIMECONFIG` | 指定托管侧的 `runtimeconfig.json` 路径 | `<bin>\Scripting.Managed.runtimeconfig.json` |
| `CASCADED_GRAPH_PROBE=1` | 启用独立 GraphBuilders 游戏程序集的录制对照，供 TestGeneratedGraph 读取 | 不设 |
| `CASCADED_GRAPH_BENCHMARK` | 录制成本测试的 JSON 输出路径，首次 Tick 运行 | 不设 |
| `CASCADED_GRAPH_COLD_SIZE` | 指定首次测量的 Draw 数，支持 1、100、1000、10000，0 运行稳态测试 | 0 |
| `CASCADED_GRAPH_ROTATION` | 轮换四条测量路径的起始顺序，范围 0 到 3 | 0 |
| `CASCADED_PIPELINE_PROBE=1` | 输出 project-output，包含视口用途、工程图执行次数、窗口呈现次数和保留的借用图数量 | 不设 |
| `CASCADED_TEST_VIEWPORT_PURPOSE=preview` | 配合管线探针选择预览工厂。设为 game 选择游戏工厂。测试可在无场景、无注册时检查空背景 | 不设 |
| `CASCADED_VIEWPORT_RELOAD=1` | 编辑器夹具跨版本保留颜色别名并核对过期拒绝和旧图释放 | 不设 |
| `CASCADED_REJECTED_PROJECT_SHADER_PATH` | 宿主已报告拒绝的工程着色器库路径，编辑器跳过该产物的加载 | 不设 |
| `CASCADED_SCENE_MESH_PHASE` | 引用网格测试阶段，非空时记录 referenced-mesh 状态 | 不设 |
| `CASCADED_SCOPED_TASK_TEST=1` | 启用脚本任务测试并记录 script-task-scene 状态 | 不设 |
| `CASCADED_TEST_OFFSCREEN=1` | 使用离屏测试路径 | 不设 |
| `CASCADED_TEST_SCENE_SIZE` | 测试场景尺寸，格式为宽x高，例如 480x240 | 不设 |
| `CASCADED_CSHARP_SELFTEST=size-mismatch` | 仅 Debug，模拟短表且指纹为零，必须先报告大小错误 | 不设 |
| `CASCADED_CSHARP_SELFTEST=fingerprint-missing` | 仅 Debug，模拟缺失指纹 | 不设 |
| `CASCADED_CSHARP_SELFTEST=fingerprint-mismatch` | 仅 Debug，注入同大小异签名的指纹 | 不设 |
| `CASCADED_CSHARP_SELFTEST=abi-mismatch` | **仅 Debug**：引擎侧故意把 `abi_version` 加一，用来构造"ABI 不符"失败路径 | 不设 |
| `CASCADED_CSHARP_SELFTEST=throw` | **仅 Debug**：托管侧第一次 `Tick` 抛一个异常，用来构造"托管抛异常"失败路径 | 不设 |
| `CASCADED_CSHARP_SELFTEST=layout-mismatch` | **仅 Debug**：引擎侧把布局清单第一条字段的偏移加 8，模拟"引擎与托管清单不同源"；`Host.Boot` 必须拒绝启动并点名字段 | 不设 |
| `CASCADED_CSHARP_SELFTEST=monitor-mismatch` | **仅 Debug**：托管侧打印 `GetMonitor` 读数时把 `m_MonitorRect.width` 加 1，用来证明 `Tools/check_window_system_bindings.py` 会报字段错配 | 不设 |
| `CASCADED_CSHARP_SELFTEST=monitor-skip-invalid` | **仅 Debug**：托管侧跳过两次无效显示器编号调用，用来证明脚本会因"放过无效编号"变红 | 不设 |
| `CASCADED_CSHARP_CALLBACK_PROBE=1` | 启用 10 类窗口回调探针（只有 `TestCSharpWindowCallbacks` 设置） | 不设 |
| `CASCADED_CSHARP_CALLBACK_PHASE` | 回调探针阶段机（`verify-all` / `verify-replace` / `verify-exception` / `verify-thread` / `verify-rebind` / `verify-rebind-done`），由测试在两次 `Tick` 之间设置 | 空串 |
| `CASCADED_CSHARP_RENDER_PROBE=1` | 启用脚本渲染探针；只有 `TestCSharpTriangle` 在自己的 Tick 之前设置、之后清理 | 不设 |
| `CASCADED_CSHARP_RENDER_SELFTEST` | **仅 Debug**：`skip-draw` / `bad-vertex` / `skip-present` / `skip-wait` 四个负向模式；C++ 侧 `TestCSharpTriangle` 读同一份值来核对错误码 | 空串 |
| `CASCADED_CSHARP_CONSTCOLOR_PROBE=1` | 启用常量色（着色器参数）探针；只有 `TestCSharpConstantColor` 在自己的 Tick 之前设置、之后清理 | 不设 |
| `CASCADED_CSHARP_CONSTCOLOR_SELFTEST` | **仅 Debug**：`bad-struct-colors` / `skip-param` 两个负向模式；C++ 侧 `TestCSharpConstantColor` 读同一份值来核对错误码 | 空串 |
| `CASCADED_CSHARP_SB_PROBE=1` | 启用结构化缓冲探针；只有 `TestCSharpStructuredBuffer` 在自己的 Tick 之前设置、之后清理 | 不设 |
| `CASCADED_CSHARP_SB_SELFTEST` | **仅 Debug**：`bad-buffer-color` / `unbound-field` / `bad-buffer-name` 三个负向模式；C++ 侧 `TestCSharpStructuredBuffer` 读同一份值来核对错误码 | 空串 |
| `CASCADED_CSHARP_BUFFER_FALLBACK=1` | **仅 Debug 演练**：7.1 的"回退到图内 `AllocBuffer`"红样开关；设置后结构化缓冲探针走按名分配、第二张图提交必败（`E_SB_CREATEBUFFER`）。生产脚本不设 | 不设 |
| `CASCADED_CSHARP_TEX_PROBE=1` | 启用纹理采样探针；只有 `TestCSharpTextureSampling` 在自己的 Tick 之前设置、之后清理 | 不设 |
| `CASCADED_CSHARP_TEX_SELFTEST` | **仅 Debug**：`bad-texture-color` / `unbound-image` / `unbound-sampler` 三个负向模式；C++ 侧 `TestCSharpTextureSampling` 读同一份值来核对错误码 | 空串 |
| `CASCADED_CSHARP_SCENE_PROBE=1` | 启用场景用例驱动（场景注册 / 切场景 / 读数行）；只有 `TestCSharpScene` 在自己的 Tick 之前设置、之后清理 | 不设 |
| `CASCADED_CSHARP_SCENE_SELFTEST` | **仅 Debug**：`skip-onupdate` / `bad-color` 两个负向模式（场景用例的红态构造）；模式名写错时 `Tick` 明确报错 | 空串 |
| `CASCADED_CSHARP_RESOURCE_PROBE=1` | 启用反向接口探针（C# 实现 `ResourceFactoryBase` / `ResourceBase`）；只有 `TestCSharpResourceFactory` 在自己的 Tick 之前设置、之后清理 | 不设 |
| `CASCADED_CSHARP_RESOURCE_PHASE` | 反向接口探针阶段机（`create-factory` / `create-failing-factories` / `after-create` / `make-serialize-throw` / `after-throw` / `dispose-resource` / `dispose-factory` / `report-counters` / `report-resource-keepalive`），由测试在两次 `Tick` 之间设置 | 空串 |
| `CASCADED_CSHARP_RESOURCE_READINGS` | 反向接口探针把读数（句柄 / 错误码 / 计数）追加到这个文件，测试读同一份；不设时探针不写任何东西 | 不设 |
| `CASCADED_CSHARP_IMPORTER_PROBE=1` | 启用**导入器**反向探针（C# 实现 `ResourceImporterBase` / `ResourceImporterProductionsBase`，拉取式产两条资源）；只有 `TestCSharpImporter` 在自己的 Tick 之前设置、之后清理 | 不设 |
| `CASCADED_CSHARP_IMPORTER_PHASE` | 导入器探针阶段机（`create-importer` / `after-first-scan` / `after-second-scan` / `report-serialize`），由测试在两次 `Tick` 之间设置 | 空串 |
| `CASCADED_CSHARP_IMPORTER_READINGS` | 导入器探针把读数（句柄 / 保活计数 / Produce 次数 / 序列化计数）追加到这个文件，测试读同一份 | 不设 |
| `CASCADED_CSHARP_IMPORTER_SOURCE` | 导入器探针把 `GetSourceDirectory()` 声明成这个目录（C# 反向实现读不到管线传入的扫描根，必须自己声明） | 空串 |
| `CASCADED_SOURCE_IMPORTERS=1` | 启用**源导入器**（PNG 贴图 / OBJ 网格：`PngTextureImporter` / `ObjMeshImporter`）；只有 `TestSourceImporters` 在自己的 Tick 之前设置、之后清理；默认关零行为（不绑表、不建导入器、不写读数、不落盘） | 不设 |
| `CASCADED_SOURCE_IMPORTERS_PHASE` | 源导入器阶段机（`create-importers` / `report-round-1` … `report-round-4`），由测试在两次 `Tick` 之间设置 | 空串 |
| `CASCADED_SOURCE_IMPORTERS_READINGS` | 源导入器把读数（导入器句柄 / 标签 / 源目录 / Produce 次数 / 每轮产出的路径与借用句柄 / 红态 `AssetFormatException` 的类型、消息、源路径）追加到这个文件，测试读同一份 | 不设 |
| `CASCADED_SOURCE_IMPORTERS_DIR` | 源导入器声明的源根（C# 反向实现读不到管线传入的扫描根，必须自己声明）；测试传临时绝对路径，生产默认工程内 `CAResources/` | `CAResources` |
| `CASCADED_EDITOR` | `1` 时启用编辑器面板服务（单窗口三分区 + 两个 WebView2 + WebSocket 命令服务）；不设时零行为（不监听、不建线程） | 不设 |
| `CASCADED_EDITOR_PORT` | 编辑器服务监听端口（只绑 localhost） | `18390`（`1`-`65535`） |
| `CASCADED_EDITOR_WEBVIEW2_DATA` | WebView2 用户数据目录 | `<统一临时根>\cascaded-editor-webview2` |
| `CASCADED_EDITOR_PANEL_WIDTH` | 右侧对象检查器面板宽（像素） | `320`（`1`..`客户区宽-1`） |
| `CASCADED_EDITOR_DOCK_HEIGHT` | 底部资产浏览器 dock 高（像素） | `240`（`1`..`客户区高-1`；运行期固定） |
| `CASCADED_EDITOR_ASSET_ROOT` | 覆盖资产浏览器的资源根（默认仓库根 `CAAssets`；只影响资产浏览枚举，不动用户文件） | 仓库根 `CAAssets` |
| `CASCADED_EDITOR_PROJECT_ROOT` | 工程根（测试/视觉验收传临时工程根）：资产浏览器枚举的是**内容根 = 工程根/CAResources**（unified-content-resource-model D2/D5），条目 path 一律相对内容根 | 资源根的上级目录 |
| `CASCADED_EDITOR_SOURCE_DISPLAY` | 代码型资产「隐程序集显源」开关：`off` 时**不做源显示注册**（不读 shLib、不产 `shader-source-missing` 与 `source-omitted` 标记；内容根里的源文件叶子照旧按扩展名枚举，产物仍按 kind 隐藏） | `on` |
| `CASCADED_EDITOR_UI` | 编辑器界面载体（editor-imgui-shell）：`imgui` = C++ 帧宿主 + C# ImGui 壳（SceneView/资产浏览器/Hierarchy/Console）并强制仅后端（不建 WebView2 壳窗）；不设 / `webview` = 既有 WebView2 三分区壳 | 不设（webview） |
| `CASCADED_CEF_GATE` | CEF 面板红态门控（**test 侧**）：`no-cef-init` = 跳过 CefInitialize（面板显式错误态）、`no-vulkan-ext` = Vulkan 后端不请求 `VK_KHR_external_memory_win32`、`snapshot-fallback` = 强制退回 WebView2 快照纹理、`no-view-follow` = 视图不跟随面板内容区（尺寸判据判红） | 不设（正常） |
| `CASCADED_CEF_PANEL_URL` | CEF 面板加载的 URL（测试切 D1a 动态页 / assets.html） | 不设时 `http://localhost:<CASCADED_EDITOR_PORT>/assets.html` |
| `CASCADED_CEF_CDP_PORT` | CEF 的 `--remote-debugging-port`（oracle 的 CDP 端点） | `18395` |
| `CASCADED_CEF_PANEL_MOUSE` / `_MOUSE_BUTTON` / `_MOUSE_WHEEL` | headless 合成鼠标注入（主视口相对坐标 `x,y` / `0|1` / 像素增量），供 `TestCefWebPanel` 直调 CEF 原生输入 | 不设（退到真实窗口鼠标） |
| `CASCADED_EDITOR_SOURCE_DISPLAY_CAPTURE` | 源显示视觉验收的抓窗钩子（**test 侧**，`TestCodeSourceDisplay` 读）：设了就映射到 `capture-dock=<png>`，list-assets 断言后再推约 3 秒帧把 dock 画面落盘到该 PNG 并断言非空 | 不设 |
| `CASCADED_EDITOR_SELFTEST=no-runtime` | **仅 Debug**：模拟 WebView2 运行时缺失，验证"明确禁用、不崩"路径 | 不设 |
| `CASCADED_EDITOR_SELFTEST=no-dock-controller` | 运行时正常、第一控制器建成，只让底部 dock 的第二控制器创建失败（no-runtime 覆盖不到这条分支）；编辑器明确禁用 | 不设 |
| `CASCADED_EDITOR_SELFTEST=no-facade` | 资产浏览的门面未绑红态：托管侧**跳过**资源注册表门面（编号 13）绑定，`list-assets` 必回 `E_ASSET_ROOT`（`TestEditorAssetBrowser` 用；**不限 Debug** —— 回归在两个配置下都要能跑这条失败面） | 不设 |
| `CASCADED_EDITOR_SELFTEST=capture-dock=<png 路径>` | dock 控制器就绪后每约 0.5 秒把 dock 当前渲染内容用 `CapturePreviewAsync` 覆盖落盘（视觉验收抓窗；不置前/不最小化/不移动用户窗口） | 不设 |
| `CASCADED_EDITOR_SHELL_SELFTEST=no-ui` | `TestEditorImGuiShell` 负控（editor-imgui-shell 1.1）：不设 `CASCADED_EDITOR_UI` 起仅后端服务并跑门控帧 ⇒ ImGui 壳 MUST NOT 被创建（无 `shell_*` 读数、窗口计数不增） | 不设 |
| `CASCADED_EDITOR_SHELL_SELFTEST=no-frame-host` | `TestEditorImGuiShell` 红态（editor-imgui-shell 1.1）：UI=imgui 但帧宿主不注入 `IImGuiUI` 回调 ⇒ 用例必须失败并点名 `E_EDITORSHELL_NO_ONFRAME`（OnFrame 不调、四窗不存在） | 不设 |
| `CASCADED_EDITOR_STOP=1` | 主动停服务（测试收尾隔离后续用例；`EditorService.Stop` 的入口） | 不设 |
| `CASCADED_EDITOR_READINGS_FILE` | 把 `[编辑器 读数]` 与服务标记行同时追加到该文件（测试读，不依赖 stdout 重定向） | 不设 |
| `CASCADED_GAME_HOOKS_READINGS` | 游戏程序集（`GameScripts.dll`）的钩子读数文件：加载后写入程序集绝对路径 / 类型数 / `IGameScript` 实现数 / 游戏程序集里引擎命名空间类型数 / 引擎 dll 是否含 `UserScript` / `OnEngineReady`·`OnStart`·`OnUpdate` 调用计数 / 游戏侧经 `EngineLog` 写的日志原文（`TestUnifiedContentModel` 读；不设 = 不写文件、零行为） | 不设 |
| `CASCADED_GAME_SCRIPT_IMPORTER=1` | 脚本导入器（`ScriptImporter`）测试驱动门控：C# 造导入器强句柄并把读数写进 `CASCADED_GAME_SCRIPT_READINGS`，`AddImporter` / `ScanSourceDirectory` 仍由 C++ 测试侧调用（默认关 = 不绑表、不建导入器、不写读数、零行为） | 不设 |
| `CASCADED_GAME_SCRIPT_IMPORTER_PHASE` | 脚本导入器阶段机：`create-importer`（造强句柄并写读数）/ `report`（写 `Produce` 次数与最近一轮产出路径） | 空串 |
| `CASCADED_GAME_SCRIPT_READINGS` | 脚本导入器的读数文件（句柄 / 类型 / 标签 / 反向基类名 / 保活计数 / 内容根 / 程序集绝对路径 / `Produce` 次数与产出路径） | 不设 |
| `CASCADED_GAME_CONTENT_DIR` | 脚本导入器声明的内容根（`GetSourceDirectory` 读数用；实际程序集字节来自 exe 目录） | `CAResources` |
| `CASCADED_EDITOR_SPIKE` | `web-render` 时启用**渲染原型**（editor-web-render-spike）：全客户区单 WebView2 控制器加载 `spike.html`；不设走既有三分区编辑器（默认关，零影响）。开启时端口默认改 **18393**、WebView2 数据目录默认 `<统一临时根>\cascaded-editor-webview2-spike`（避开 18390/18391/18392 与默认目录），除非显式设了 `CASCADED_EDITOR_PORT` / `CASCADED_EDITOR_WEBVIEW2_DATA` | 不设 |
| `CASCADED_EDITOR_SPIKE_SELFTEST` | 渲染原型的红态开关（只为构造可失败证据）：`skip-native-render`（不启原生渲染 → 原生侧正控红 `E_SPIKE_PATTERN`）/ `hide-canvas`（画布 `display:none` → `E_WEBCANVAS_DISPLAY`）/ `local-red`（网页本地画红 → `E_WEBCANVAS_MISMATCH`）/ `no-line`（回传断链 → `E_WEBCANVAS_NOLINE`）；写错模式名用例明确报错 | 不设 |
| `CASCADED_EDITOR_SPIKE_CAPTURE` | 渲染原型的抓窗钩子：导航完成后每约 0.5 秒用 `CapturePreviewAsync` 把控制器当前内容覆盖落盘到该 PNG 路径；**帧到达 / 同源对账推进时另主动补抓一张**（延迟约 3 帧，确保抓到的是含特征图案的画面而不是导航后的空 canvas）。视觉验收用；**不置前、不最小化、不移动用户窗口** | 不设 |
| `CASCADED_EDITOR_DISPLAY_PROOF=1` | 可选屏幕捕获诊断（WGC/BitBlt/DXGI，只打印不断言；本机虚拟显示抓不到硬件 flip 内容） | 不设 |
| `CASCADED_READBACK_FORCE_NO_BB_TRANSFER` | 仅 Debug 在登记窗口读回时采样，精确 `1` 启用。Vulkan 模拟所选用法缺少 `TRANSFER_SRC`，D3D12 模拟格式没有紧凑读回布局。日志中 `source=simulation` 指模拟。未设、`0`、其他值及非调试构建均按实际条件处理。自建图像不受影响 | 不设 |

## 失败语义（五条，全部实测过）

初始化失败时 `CSharpHost` 打印一行错误并**让进程以退出码 3 退出** —— 引擎里没有错误回传通道，带着"没有 C# 支持"继续跑正是规范里 MUST NOT 的静默降级。

| 情形 | 实测输出（节选） |
|---|---|
| 托管程序集缺失 | `CSharpHost 初始化失败（退出码 3）：解析托管入口 Boot 失败，返回 -2146233079（程序集 …\bin\Scripting.Managed.dll）；找过的路径：…\hostfxr.dll、…\Scripting.Managed.runtimeconfig.json` |
| 配置路径不存在 | `CSharpHost 初始化失败（退出码 3）：找不到托管侧的 runtimeconfig.json：…\bad.runtimeconfig.json；找过的路径：C:\Program Files\dotnet\host\fxr\10.0.2\hostfxr.dll、…\bad.runtimeconfig.json` |
| 配置要的运行时版本本机没有 | `hostfxr_initialize_for_runtime_config 返回 -2147450730（…；配置里要的框架版本：7.0.0；本机已装的运行时版本：10.0.2、8.0.23、8.0.6、9.0.12）` |
| 函数表 ABI 版本不符 | `ABI 版本不符：引擎 14，托管侧期望 13` |
| 托管方法抛异常 | `[托管侧] Tick 抛异常：InvalidOperationException: …` + 引擎侧收到错误码 **4**；进程**不崩**。当前测试操作算失败，`GPUBackendTester` 按既有约定返回 **1**（不是无条件 0）；`Tools/check_csharp_host_failures.py` 按此断言 |

## 关闭

`hostfxr_close` 在 `CSharpHost` 实例析构时调用（早于模块卸载），并打印 `[CSharpHost] 运行时已关闭（hostfxr_close 已调用）`。**不 `FreeLibrary(hostfxr)`**：卸载它会让仍在运行的托管代码崩（实测 `0xC0000005`，两次）；`hostfxr` 的生命周期就是进程的生命周期，退出时由系统回收。模块的 `TryRelease` 导出会再调一次关闭，是幂等空转。

## 可直接复制运行的检查

跑一次测试宿主（`--headless 2` 表示跑 2 帧后退出），看托管侧启动与引擎侧读数：

```powershell
& 'out\build\x64-debug\bin\GPUBackendTester.exe' --backend vulkan --headless 2 2> $env:TEMP\csharp.err *> $env:TEMP\csharp.out
Select-String -LiteralPath $env:TEMP\csharp.out -Pattern '托管侧|IScriptHost|CSharpHost|Tick #'
```

实测输出（节选）：

```
[托管侧] 托管侧已启动：ABI 版本 13、函数表 80 字节
[托管侧] 回调引擎 Echo(42) 得到 43
CSharpHost：托管运行时已就绪（加载耗时 = 43 ms；函数表 80 字节，ABI v13）
IScriptHost 已取到：IsAvailable = true
```

跑一次场景用例，看场景读数行与像素证据（两个后端各跑一次；`test_output\TestCSharpScene_<后端>_fresh.png` /
`_loaded.png` 是离屏捕获的 PNG，可以直接打开对照）：

```powershell
& 'out\build\x64-debug\bin\GPUBackendTester.exe' --backend vulkan --test TestCSharpScene --headless 10 --report $env:TEMP\scene_vulkan.json
Select-String -LiteralPath 'test_output\TestCSharpScene.log' -Pattern '\[托管 读数\]|\[场景 断言\]|TestCSharpScene'
```

当前场景资源错误由视口报告，Tick 正常递增，LastError 保持原值。用本帧 Game viewport 诊断定位资源，用 [viewport-submit] 和 [scene-native] 对照实际场景图、清屏和呈现。坏着色器后还检查重新加载的场景像素。只有逃出视口的异常才进入宿主异常通道。

以下保留 Vulkan 的历史输出（见 `openspec/changes/csharp-scene-foundation/evidence/3.2-读数-vulkan.log`）。其中 Tick 返回 4 是旧探针额外重抛造成的，不能代表普通运行。成功绘制计数单独也不能证明失败帧无提交。

```
[托管 读数] probe=scene-idle tick=1 phase=0 active=0 onStart=0 onUpdate=0 lastDtMicros=0 … renderFrames=0 entities=0 …
[场景 断言] 截断文件 → SceneFormatException：场景文件解析失败：test_output/scene_probe_truncated.json（JSON 不完整或格式错：…）
[场景 断言] 版本999 → SceneFormatException：formatVersion 不支持：文件是 999，本程序只支持 1（…）
[场景 断言] 缺id → SceneFormatException：缺少必填字段 entities[0].id：…
[场景 断言] 保存到不存在的目录 → IOException：保存场景失败：test_output/不存在目录/scene_probe_io.json（DirectoryNotFoundException: …）
[托管 读数] probe=scene-format rtChecked=54 rtMismatch=0 file1Bytes=1734 file2Bytes=1734 diffBytes=1
             reloadDeltaMicros=500000 trunc=SceneFormatException version=SceneFormatException
             missingId=SceneFormatException badType=SceneFormatException missingVersion=SceneFormatException
             saveIo=IOException badResLoad=ok badResEntities=1 keysTotal=13 keysUnknown=0
[场景 断言] 重复注册同一场景的 OnStart 增量：0（期望 0）
[托管 读数] probe=scene-state tick=1 phase=1 active=1 onStart=1 onUpdate=1 lastDtMicros=125000 startScene=场景甲
             updateScene=场景甲 repeatDelta=0 renderFrames=1 entities=3 rendered=2 vertices=6 shaderGroups=1
             firstEntityId=50500213-3831-4c7b-8d39-ee17303fb376 graph=4 graphSelf=… capture=3 captureSelf=…
             size=320x240 pass=2 present=1 v0xMicros=-250000 v0yMicros=-500000 v0zMicros=0
TestCSharpScene 像素：tag=fresh size=320x240 bg=(0,0,255,255) center=(255,0,0,255) png=test_output/TestCSharpScene_vulkan_fresh.png
[托管 读数] probe=scene-state tick=2 phase=2 active=1 onStart=2 onUpdate=2 lastDtMicros=250000 …（加载回来的场景）
TestCSharpScene 像素：tag=loaded size=320x240 bg=(0,0,255,255) center=(255,0,0,255) png=…_loaded.png
TestCSharpScene：坏资源名在渲染期被明确拒绝（Tick 回值 4，错误文本点名 Shaders/Test/csharp_scene_missing_shader）
[托管 读数] probe=scene-state tick=4 phase=4 active=0 onStart=3 onUpdate=3 … renderFrames=2 entities=0 … pass=0 present=0
TestCSharpScene 通过：vulkan 后端序列化往返 / 失败通道 / 生命周期 / 场景渲染像素 / 坏资源名报错 / 注销零行为 全部满足
```

红态（Debug 自检开关，跑完不设即恢复）：

```powershell
$env:CASCADED_CSHARP_SCENE_SELFTEST='skip-onupdate'   # 期望 status=fail，error 含 E_SCENE_DT
& 'out\build\x64-debug\bin\GPUBackendTester.exe' --backend vulkan --test TestCSharpScene --headless 10 --report $env:TEMP\scene_red_skip_onupdate.json
$env:CASCADED_CSHARP_SCENE_SELFTEST='bad-color'       # 期望 status=fail，error 含 E_SCENE_PIXEL
& 'out\build\x64-debug\bin\GPUBackendTester.exe' --backend vulkan --test TestCSharpScene --headless 10 --report $env:TEMP\scene_red_bad_color.json
Remove-Item Env:\CASCADED_CSHARP_SCENE_SELFTEST
```

**已知限制（醒目）**：

- 托管侧只认每个接口的**默认实例**（`get_interface_api` 的实例名传 `nullptr`）；按名寻址目前只有引擎与测试在用 —— 同一个接口的多份实现要能被脚本分别拿到，还得等托管表面的那一轮（`csharp-window-creation` 任务 5.6）。**例外**：编号 4 / 5 / 6 / 7 是目标类型表，本来就没有默认实例，取表时 `instanceOut` 允许为空。
- 阻塞调用（`WaitIdle`、回读的 `Wait`）会卡住引擎主线程：渲染探针的 `WaitIdle` 就是这样同步提交的；窗口路径不碰这些。
- 托管侧只在主线程被调用；线程拓扑、多脚本、热重载都不在本 change 的范围。
- `nethost` 找不到时构建不失败、运行期报错 —— 这是有意的（让缺 .NET 的机器也能编引擎），但意味着"构建成功"不等于"C# 可用"。

## C# 性能插桩

应用只需要引用 `Scripting.Managed`。声明 `static readonly ProfilerMarker Tick = new("AI.Tick");`，在同步方法里写 `using var sample = Tick.Auto();`。零散调用可写 `using var sample = Profiler.Scope("Visibility");`、`Profiler.Mark("Ready");` 和 `Profiler.Counter("Visible", count);`。同名不同位置在注册时区分，热路径用静态字段复用 ID。名称保持稳定，动态值走计数器。

同步区间必须在原线程按逆序结束。不能把 `ProfilerScope` 保留到 await 之后。异步场景用 `ulong id = Tick.BeginAsync();`，在 finally 中对非零 ID 调用 `Profiler.EndAsync(id);`。停采后仍要结束已开启的区间。无服务、未启用或后端不支持时返回 0。当前 Tracy 适配器未提供跨线程活动。

宿主先发布 IProfilerApi 的默认实例。Boot 验证生成表和布局后绑定，随后由常驻宿主接收代际和能力快照。未加载运行时时快照保持关闭。手写 API 仅负责缓存、状态快照和作用域，实际操作和错误查询经过 CodeGen 表。脚本版本退役会清除简写缓存。宿主关闭时先解除状态观察，排空业务调用后再解绑。
