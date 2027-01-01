"""Binding source ownership shared by the builder and the independent package audit."""

CODEGEN_BINDINGS = [
    # (头文件, 日志标签, 必须出现的产物前缀)。夹具那份也要生成 —— CoreTests 的三个绑定用例直接
    # `#include` 它们，构建时不生成就会 C1083（实测过一次：只生成 IWindow，夹具产物被我删掉后构建红）。
    # 产物前缀 = 限定名线形（本批 D6：`<ns>__<短名>`），与磁盘文件名一致。
    ("WindowSystem/header/CAWindow/WindowSystem.h", "IWindow",
     ["cawindow__IWindow", "cawindow__IWindowSystem"]),
    ("Tools/CodeGen/BindableShapes.h", "夹具 BindableShapes",
     ["ca_bind_fixture__IBindRow01", "ca_bind_fixture__IBindRow02", "ca_bind_fixture__IBindRow09"]),
    # render-interface-merge 任务 1.1：登记表夹具（编号 8/9，夹具专用号段）。它同时是
    # `CODEGEN_REGISTRIES` 的登记输入 —— 见下面的常量。
    ("Tools/CodeGen/BindableShapes.RenderRegistry.h", "夹具 RenderRegistry",
     ["ca_bind_fixture__IBindRegistry8", "ca_bind_fixture__IBindRegistry9"]),
    # csharp-render-binding-foundations 任务 1.1：渲染基础形状夹具（记录 / 枚举 / 标志位 /
    # 包装值 / 字节 / 混合参数）。共享值类型 `RenderDesc` 等由同一次生成按类型另发
    # `<线形>.Bindings.cs`，它们没有接口产物，所以不列在这里（期望前缀只查接口产物）。
    ("Tools/CodeGen/BindableShapes.RenderFoundation.h", "夹具 RenderFoundation",
     ["ca_bind_fixture__IBindFoundation"]),
    # csharp-render-binding-foundations 任务 1.2：资源接口与发行接口分两个头生成。
    # 发行头 include 资源头，所以资源接口在发行运行里只是"被包含头里的 CA_BIND"——
    # 完整限定名清单（任务 3.1）必须把两边聚合起来，不能只看主头。
    ("Tools/CodeGen/BindableShapes.RenderResource.h", "夹具 RenderResource",
     ["ca_bind_fixture__IBindRenderResource", "ca_bind_fixture__IBindRenderResourceAlt"]),
    ("Tools/CodeGen/BindableShapes.RenderOwner.h", "夹具 RenderOwner",
     ["ca_bind_fixture__IBindRenderOwner"]),
    # codegen-native-binding-prereqs 任务 2.1：原生形态夹具（非纯虚 / 非虚 / 自返回链式 / 静态工厂 /
    # 默认构造 / 重载 / 模板拒绝）。它同时是 2.2–2.4 与 3.x 的红绿载体。
    ("Tools/CodeGen/BindableShapes.NativeShapes.h", "夹具 NativeShapes",
     ["ca_bind_fixture__IBindNativeShape", "ca_bind_fixture__BindNativeObject"]),
    # csharp-native-direct-binding 任务 2.2：原生四类直接进绑定面（design D1）。四个头各自一次
    # `--emit-binding`；`ImageHandle`/`BufferHandle` 的 `CA_BIND_VALUE` 在它们的定义头里，靠包含闭包扫描认。
    ("Interface/RenderInterface/header/CRenderBackend.h", "原生 CRenderBackend",
     ["graphics_backend__CRenderBackend"]),
    ("Interface/RenderInterface/header/GPUGraph.h", "原生 GPUGraph",
     ["graphics_backend__GPUGraph"]),
    ("Interface/RenderInterface/header/ShaderStruct.h", "原生 ShaderStruct",
     ["graphics_backend__ShaderStruct"]),
    ("Interface/RenderInterface/header/GPUTexture.h", "原生 GPUTexture",
     ["graphics_backend__GPUTexture"]),
    # csharp-native-direct-binding 2.4（design D12）：窗口句柄进表（第五个原生接口）。
    ("Interface/RenderInterface/header/WindowHandle.h", "原生 WindowHandle",
     ["graphics_backend__WindowHandle"]),
    # csharp-bindings-namespace-alignment 7.1（用户 2026-11-10 裁定）：缓冲对象直绑（第六原生接口）。
    ("Interface/RenderInterface/header/GPUBuffer.h", "原生 GPUBuffer",
     ["graphics_backend__GPUBuffer"]),
    # csharp-bindings-namespace-alignment 1.1/1.3（design D1/D6）：跨命名空间同短名共存夹具。
    # A/B 两个头分开放同短名接口，旧判据在清单聚合处非零拒绝；改造后必须各自成面。
    ("Tools/CodeGen/BindableShapes.NamespaceCoexistA.h", "夹具 NamespaceCoexistA",
     ["ns1__Device", "a_b__Widget"]),
    ("Tools/CodeGen/BindableShapes.NamespaceCoexistB.h", "夹具 NamespaceCoexistB",
     ["ns2__Device", "a__b__Widget"]),
    # csharp-reverse-interface-binding 1.1/3.1：反向投影夹具（C# 实现 C++）。产物是抽象基类 .cs +
    # 代理 .cpp 两件套（类别标记 CODEGEN-REVERSE-BINDING）；CoreTests 的 BindingsReverseTest 直接
    # include 它的 .Bindings.cpp。
    ("Tools/CodeGen/BindableShapes.Reverse.h", "夹具 Reverse",
     ["ca_bind_fixture__IBindReverseShape"]),
    # csharp-reverse-interface-binding 7.1：两个真实反向接口。它们**必须**在这里 —— 登记分片只在
    # CODEGEN_BINDINGS 的循环里写；缺了它，`--emit-registry` 会报"登记输入没有产出分片"，反向基类
    # 也不生成。两个头各跑一次（IResourceFactory.h include IResource.h，但 CA_BIND_REVERSE 只认主头）。
    ("GeneralResources/header/CAResource/IResourceFactory.h", "原生 IResourceFactory",
     ["resource_management__IResourceFactory"]),
    ("GeneralResources/header/CAResource/IResource.h", "原生 IResource",
     ["resource_management__IResource"]),
    # resource-importer-refactor 3.1（design D6）：导入器**双反向**接口（C# 实现 C++），一个头里两个
    # 接口，一次 `--emit-binding` 出两套产物。形状全落在现有四种里（标量返 / string 返无参 /
    # 返回另一个反向接口的裸指针），所以生成器一行没改。
    ("GeneralResources/header/CAResource/ResourceImporter.h", "原生 ResourceImporter",
     ["resource_management__ResourceImporter", "resource_management__ResourceImporterProductions"]),
    # csharp-resource-asset-foundation 1.2（design D7）：宿主层门面接口（C# 调 C++ 的注册表窄面）。
    # 正向两件套 + 宿主登记分片；编号由 `--update-ids` 发（host 段 13，既有序号不动）。
    ("Interface/ScriptHost/header/ScriptHost/IResourceRegistry.h", "C# 资源注册表门面",
     ["cs_script__IResourceRegistry"]),
    # imgui-editor-framework 1.1（design D2）：首批最小绑定切片 —— IImGui 5 方法（Begin/End/Button/
    # Text/Checkbox）正向绑定。头在 IMGUIContext 模块；产物按限定名线形 `imgui_display__IImGui` 落主产物
    # 目录。形状全部落在生成器现有投影矩阵（string 入参 / bool 返回 / int32）里，本批不改生成器。
    # 编号由 `python build.py --config Debug --update-ids` 发（host 段 14，既有行不动）。
    ("IMGUIContext/header/IMGUIContext/IImGui.h", "IImGui 绑定门面",
     ["imgui_display__IImGui"]),
    # imgui-docking-sceneview 2.1（design D1）：反向帧回调接口 —— C# 实现、C++ 每帧在 dockspace
    # 之后 Render 之前调一次（单一 `OnFrame`）。反向产物是「公开抽象基类 .cs + C++ 代理 .cpp」两件套；
    # 编号由 `python build.py --config Debug --update-ids` 发（host 段 15，既有行不动）。
    ("IMGUIContext/header/IMGUIContext/IImGuiUI.h", "IImGuiUI 反向帧回调",
     ["imgui_display__IImGuiUI"]),
    # cef-realtime-web-panel 3.1（design D3）：CEF 面板门面（正向：引擎实现、C# 调）+ 事件回调
    # （CA_BIND_REVERSE：C# 实现、引擎调）。一个头里两个接口，一次 `--emit-binding` 出两套产物；
    # 编号由 `python build.py --config Debug --update-ids` 发（host 段 16/17，既有行不动）。
    ("CefWebView/header/CefWebView/ICefPanel.h", "CEF 面板门面",
     ["cef_webview__ICefPanel", "cef_webview__ICefPanelCallback"]),
    ("Interface/ScriptHost/header/ScriptHost/IProfilerApi.h", "C# 性能采集门面",
     ["cs_script__IProfilerApi"]),
    ("Interface/ScriptHost/header/ScriptHost/IProfilerControl.h", "编辑器性能采集控制门面",
     ["cs_script__IProfilerControl"]),
    ("Interface/ScriptHost/header/ScriptHost/ICommandBus.h", "引擎通用命令与CVar总线门面",
     ["cs_script__ICommandBus"]),
]


# 逐接口绑定的期望产物形状（failure-visibility-hygiene 0.1② 清点：23 个 stem 全部两件套）。
# 存在性检查按这些**精确文件名**逐个 `is_file()`；不再用前缀通配 —— `<stem>.Bindings.*` 会放行
# `<stem>.Bindings.cs.redbak` 这类改名件，闸门会恒绿（2026-11-21 红态实测）。
CODEGEN_BINDING_PRODUCT_SUFFIXES = (".Bindings.cs", ".Bindings.cpp")


# 登记表发射输入（render-interface-merge 任务 1.1 / 1.3）：每个输入头在 `--emit-binding` 时额外
# 写一份 `<标签>.registry.part` 分片，全部输入跑完后由 `--emit-registry` 汇总成三份跨接口产物：
#   BindingRegistry.Bindings.h / .cpp、EngineApi.Bindings.cs
# 每项 = (产物子目录（相对 codegen/bindings，空串 = 主目录）, 编号锁段名, [(头文件, 分片标签), ...])。
# 主目录的产物被 CSharpHost 与 Scripting.Managed 编译；`fixture` 子目录只做编号 / 拒绝 / 确定性
# 与编号对账的夹具（design D2：夹具头不进真实宿主登记表的执行口径 —— 它的头不在宿主 include
# 路径上，编译进宿主会找不到头文件）。
# 编号锁（codegen-native-binding-prereqs 任务 1.2）：段的号空间独立，宿主段从 1、夹具段从 8。
CODEGEN_REGISTRIES = [
    # 主登记表（真实宿主与托管侧编译它）：窗口两个接口 + 原生五类，5.1 起编号 1–7。
    ("", "host", [
        ("WindowSystem/header/CAWindow/WindowSystem.h", "window"),
        # csharp-native-direct-binding 5.1 段 B（design D10）：桥 3–7 行已删，五个原生接口\r
        # 重编号 3–7（本批唯一一次受控手工锁编辑）；追加顺序=这里的顺序（`--update-ids` 按登记输入顺序发号）。
        # 分片标签必须**一头一个**：同名标签共用一个分片文件，后写的会覆盖先写的（实测五个都写
        # `native.registry.part`，聚合时只剩 WindowHandle，报"锁里有 CRenderBackend 但没写出"）。
        ("Interface/RenderInterface/header/CRenderBackend.h", "native-render-backend"),
        ("Interface/RenderInterface/header/GPUGraph.h", "native-graph"),
        ("Interface/RenderInterface/header/ShaderStruct.h", "native-shader-struct"),
        ("Interface/RenderInterface/header/GPUTexture.h", "native-texture"),
        ("Interface/RenderInterface/header/WindowHandle.h", "native-window-handle"),
        # 7.1：第六原生接口（后端直建缓冲）。
        ("Interface/RenderInterface/header/GPUBuffer.h", "native-gpu-buffer"),
        # csharp-reverse-interface-binding 7.1（design D8）：反向接口进宿主登记表，C# 才经
        # get_interface_api 取得到反向函数表（编号 9/10，由 --update-ids 发；既有序号不动）。
        # 顺序 = 发号顺序：IResourceFactory 先发 9，IResource 后发 10。
        ("GeneralResources/header/CAResource/IResourceFactory.h", "reverse-resource-factory"),
        ("GeneralResources/header/CAResource/IResource.h", "reverse-resource"),
        # resource-importer-refactor 3.2（design D6）：导入器双反向接口进宿主登记表 —— C# 侧经
        # get_interface_api 取得到它们的反向函数表（编号由 --update-ids 发；既有序号不动）。
        # 两个接口在同一个头里，一份分片写两行。
        ("GeneralResources/header/CAResource/ResourceImporter.h", "reverse-resource-importer"),
        # csharp-resource-asset-foundation 1.2（design D7）：宿主层门面进主登记表 —— C# 侧经
        # get_interface_api 取得到它的正向函数表（编号由 --update-ids 发；既有序号不动）。
        ("Interface/ScriptHost/header/ScriptHost/IResourceRegistry.h", "cs-script-resource-registry"),
        # imgui-editor-framework 1.1（design D1/D3）：ImGui 绑定门面进主登记表 —— C# 侧经
        # get_interface_api 取得到 `imgui_display__IImGui` 函数表（编号由 --update-ids 发；既有序号不动）。
        ("IMGUIContext/header/IMGUIContext/IImGui.h", "imgui-display"),
        # imgui-docking-sceneview 2.1（design D1）：反向帧回调进主登记表 —— C# 侧经 get_interface_api
        # 取得到它的反向函数表（CreateImpl / ResolveImpl），C++ 侧用 ResolveImpl(句柄) 取代理指针。
        # 编号由 --update-ids 发（host 段 15，既有行不动）。
        ("IMGUIContext/header/IMGUIContext/IImGuiUI.h", "imgui-display-ui"),
        # cef-realtime-web-panel 3.1（design D3）：CEF 面板（正向，默认实例由 CefWebView 模块登记）与
        # 事件回调（反向，C# 实现）都进主登记表。编号由 --update-ids 发（host 段 16/17，既有行不动）。
        ("CefWebView/header/CefWebView/ICefPanel.h", "cef-webview"),
        ("Interface/ScriptHost/header/ScriptHost/IProfilerApi.h", "cs-script-profiler-api"),
        ("Interface/ScriptHost/header/ScriptHost/IProfilerControl.h", "cs-script-profiler-control"),
        ("Interface/ScriptHost/header/ScriptHost/ICommandBus.h", "cs-script-command-bus"),
    ]),
    # 夹具登记表（只做编号 / 拒绝 / 确定性与编号对账）：夹具专用号段 8/9。
    ("fixture", "fixture", [
        ("Tools/CodeGen/BindableShapes.RenderRegistry.h", "fixture"),
        # csharp-bindings-namespace-alignment 1.3：两个同短名接口各自发号、登记表两行各自在案。
        ("Tools/CodeGen/BindableShapes.NamespaceCoexistA.h", "fixture-namespace-a"),
        ("Tools/CodeGen/BindableShapes.NamespaceCoexistB.h", "fixture-namespace-b"),
        # csharp-reverse-interface-binding 3.1：反向夹具进夹具号段（**不进宿主路由**）。
        ("Tools/CodeGen/BindableShapes.Reverse.h", "fixture-reverse"),
    ]),
]

# These conformance inputs generate products without publishing an interface number.
# Every other binding input must belong to exactly one registry.
UNNUMBERED_FIXTURES = {
    "Tools/CodeGen/BindableShapes.h",
    "Tools/CodeGen/BindableShapes.RenderFoundation.h",
    "Tools/CodeGen/BindableShapes.RenderResource.h",
    "Tools/CodeGen/BindableShapes.RenderOwner.h",
    "Tools/CodeGen/BindableShapes.NativeShapes.h",
}
