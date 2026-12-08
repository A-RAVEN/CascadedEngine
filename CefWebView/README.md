# CefWebView：CEF 实时网页面板宿主

`CefWebView` 把 CEF（Chromium Embedded Framework）的**加速离屏**帧接进引擎的 ImGui 面板：CEF 在自己的
GPU 进程里渲染网页，通过共享纹理把一帧交给本模块，本模块再交给**当前渲染后端**在引擎设备上拷进一张
pooled 纹理（`GPUTexture`），由 `IImGui.SceneView` 采样显示。编辑器根据窗口来源、内容区命中、焦点及捕获状态，经 `ICefWindowInput` 投递鼠标、编辑键、字符与 IME 组合。
Windows 系统候选窗使用所属平台窗口的客户区坐标。测试通过 CDP 读取页面状态。

依据与实测结论见 `openspec/changes/cef-accelerated-osr-spike/`（完整探针 + 性能/生命周期实测）与
`openspec/changes/cef-realtime-web-panel/`（产品化设计 D1–D7、规格增量与任务）。

## 组成

| 文件 | 职责 |
|---|---|
| `header/CefWebView/ICefPanel.h` | 绑定门面：`ICefPanel`（C++ 实现、C# 调）+ `ICefPanelCallback`（C# 实现、引擎调）。编号 17 / 16（`Tools/CodeGen/interface-ids.lock` host 段） |
| `private/CefHost.*` | CEF 进程宿主：`CefInitialize`/`CefShutdown`、浏览器创建、窗口无、帧回调、加载/console 事件 |
| `private/FrameConsumer.*` | 用 D3D11 打开 CEF 共享句柄读真实描述（格式/尺寸/misc/适配器）、校验、交给后端 sink、统计 p95 |
| `private/CefPanel.*` | `ICefPanel` 实现：懒初始化、每帧 `Pump`、事件分派、键鼠及 Windows IME 适配、读数 |
| `private/CefCommon.*` | 路径 / DLL 搜索序列 / 门控 |
| `Interface/RenderInterface/header/CefWebView/ICefFrameSink.h` | **非绑定面**后端接口：各后端在自己的设备上 `OpenSharedHandle`/导入并拷贝 |
| `stage-cef-runtime.ps1` | 构建后把 CEF 运行时落 `<bin>/cef`（排除两个会劫持产品加载器的 DLL） |
| `fetch-cef.ps1` | 下载并解包 CEF 158.0.6 标准分发包（sha1 校验） |

后端侧实现：`D3D12RenderBackend/private/CefWebView/D3D12CefFrameSink.*`（以及 Vulkan 对应的
`VulkanRenderBackendNew/private/CefWebView/VulkanCefFrameSink.*`，见该目录注释）。它们按实例名
`CefFrameSink` 登记，CefWebView 经模块管理器按名取。

## 运行时落位

```
<产品 bin>/cef/
├── libcef.dll、chrome_elf.dll 等运行库 DLL     # **不含** vulkan-1.dll / d3dcompiler_47.dll
├── Resources/（含 locales/、icudtl.dat、*.pak）
├── locales/
├── *.pak、icudtl.dat、v8_context_snapshot.bin
└── LICENSE.txt
```

**为什么要排除 `vulkan-1.dll` 与 `d3dcompiler_47.dll`**（design D5）：CEF 标准包自带这两个
（实测 985,600 / 4,753,864 字节）。落进 `bin/cef` 后，`AddDllDirectory(bin/cef)` 会把它们加进全进程
DLL 搜索路径；产品 Vulkan 后端按裸名加载 `vulkan-1.dll` 时可能装到 CEF 那份。验收里两条 `Test-Path`
必须为**否**，并且要记录产品后端实际加载的 `vulkan-1.dll` 路径 ≠ `bin/cef`。

**libcef 走 delay-load**：exe 的静态导入表不含 libcef；加载序列固定为
`SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)` → `AddDllDirectory(bin/cef)` → delay-load
（少了第一步 libcef 加载不到）。`bin/cef` 未落位时模块仍可加载，只有 CEF 面板不可用并显式报错，
其它用例不受影响。

## 版本升级流程（当前钉死 158.0.6）

1. **选版本**：在 `https://cef-builds.spotifycdn.com/index.json` 里挑 Windows x64 **standard** 包
   （minimal 包不带 `libcef_dll_wrapper` 源码，产品必须用标准包现场编 wrapper）。CEF 的扩展通道节奏
   约每 8 周一个版本（design D7 的风险表按这个窗口评估升级成本），升级前先看该版本的 CEF 发行说明。
2. **改钉死值**：`CefWebView/fetch-cef.ps1` 顶部四个常量（`version`、`archiveName`、`expectedSha1`、
   `expectedSize`）——四个必须同一版本、同一索引条目。sha1 不允许"先下载再看"地跳过校验。
3. **重新下载**：删掉 `out/cef/cef158`（或改目录名）后跑
   `pwsh -NoProfile -ExecutionPolicy Bypass -File CefWebView/fetch-cef.ps1`。
4. **重配 + 重编**：`python build.py --config Debug --configure`。`CefWebView/CMakeLists.txt` 的
   `CEF_ROOT` 指向 `out/cef/cef158`；分发包结构变化时先改这里。
5. **验收**（缺一条就不算升级完成）：
   - `TestCefWebPanel` 两后端各跑一次（`--backend d3d12` / `--backend vulkan`）；
   - `TestEditorImGuiShell` 两后端各跑一次（资产面板断言走 CEF 等价物）；
   - run-all 两后端 + `CoreTests` 零回归；
   - `bin/cef` 六项落位检查 + 两条排除检查（`stage-cef-runtime.ps1` 自带，构建后自动跑）；
   - 版本读数：`ICefPanel::CefVersion()` 必须等于新版本串（`TestCefWebPanel` 断言）。
6. **同步文档**：本 README 的版本号与 `CefWebView/header/CefWebView/ICefPanel.h` 注释、
   `openspec/changes/cef-realtime-web-panel/` 的 design D5/风险表在同一提交里更新。

**回滚**：把 `out/cef/cef158` 换回旧版本目录、`fetch-cef.ps1` 常量回退、重跑第 4/5 步。

## 许可

CEF 以 BSD 许可分发；分发包的 `LICENSE.txt` 随运行库落到 `bin/cef/LICENSE.txt`（`stage-cef-runtime.ps1`
的六项检查之一）。发布包必须保留它。

## 体积（实测口径）

在 `out/cef/cef158` 上实测（`Get-ChildItem -Recurse | Measure-Object -Sum Length`）：

| 组成 | 大小 |
|---|---|
| `Release/`（11 个文件，libcef.dll 287.9 MB） | 334.9 MB |
| `Debug/`（11 个文件，libcef.dll 424.0 MB） | 474.9 MB |
| `Resources/`（224 个文件） | 87.4 MB |

- **Release-only 落位 ≈ 422 MB**（334.9 + 87.4）。
- **Debug 配置落位 ≈ 562 MB**（Debug 运行库 474.9 + 资源 87.4）。
- **同时保留 Release 与 Debug 两套运行库 ≈ 846 MB**（334.9 + 424.0 + 87.4）—— 这就是发布时
  「含 Debug ≈846MB」的口径；发布只带 Release。
