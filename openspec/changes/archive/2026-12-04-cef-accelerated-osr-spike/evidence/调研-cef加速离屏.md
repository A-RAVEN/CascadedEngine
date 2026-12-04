# CEF 加速离屏调研纪要（2026-12-01）

方法：本机 GitHub 域名被 FastGithub 劫持，GitHub 内容一律经 PowerShell 抓取，其余站点常规抓取。每条标「文档明写」（有可复核出处）、「实测」（本轮命令真实读数）、「推断」（我的判断，未验证）。

## 一、加速离屏渲染的现状

1. 接口（文档明写）：`virtual void OnAcceleratedPaint(CefRefPtr<CefBrowser> browser, PaintElementType type, const RectList& dirtyRects, const CefAcceleratedPaintInfo& info) {}`
   https://bitbucket.org/chromiumembedded/cef/raw/master/include/cef_render_handler.h
   同头文件写明：句柄「取自句柄池、每帧可能不同、只在回调内有效、不可缓存、必须立刻拷进自有纹理」；`OnPaint` 注释写「仅当 `shared_texture_enabled` 为 false 时才调用」。

2. 共享纹理形态（文档明写 + 源码核对）：
   - `cef_shared_texture_handle_t` 在 Windows 上就是 `HANDLE`：https://bitbucket.org/chromiumembedded/cef/raw/master/include/internal/cef_types_win.h
   - 语义是 D3D11 纹理的 DXGI 共享 NT 句柄，源码直取 DXGI 句柄：`paint_info.shared_texture_handle = gmb_handle.dxgi_handle().buffer_handle();`
     https://bitbucket.org/chromiumembedded/cef/raw/master/libcef/browser/osr/video_consumer_osr.cc
   - 头文件明写「**不带键控互斥体**」（`The shared texture is instantiated without a keyed mutex`）。
   - 头文件明写可用「D3D11 的 `OpenSharedResource1` 或 D3D12 的 `OpenSharedHandle`」打开。

3. 像素格式（源码 + 文档明写）：`cef_color_type_t` 只有 `RGBA_8888`、`BGRA_8888` 两个值（https://bitbucket.org/chromiumembedded/cef/raw/master/include/internal/cef_types_color.h）；映射规则 `PIXEL_FORMAT_ABGR → RGBA_8888`、`PIXEL_FORMAT_ARGB → BGRA_8888`，源码用 CHECK 只放行这两种格式（同上 video_consumer_osr.cc）。→ 必须逐帧读 `info.format`，不能写死。

4. 开关（文档明写）：`CefSettings.windowless_rendering_enabled = 1`（`cef_window_info_t` 注释要求）＋ `CefWindowInfo.windowless_rendering_enabled = 1` ＋ `shared_texture_enabled = 1`；后者注释写「仅 Windows（D3D11）受支持」。不需要额外命令行开关——cefclient 就是这么设两个字段：https://bitbucket.org/chromiumembedded/cef/raw/master/tests/cefclient/browser/browser_window_osr_win.cc 。同一结构体注释写「windowless 为真时强制 Alloy 运行时风格」。

5. 版本（实测 index.json）：最新稳定分支 **158.0.6（Chromium 158.0.8127.89，2026-11-25 发布）**；同时 150.0.25、156.0.32 仍在更新（稳定通道自 M152 起每两个铬里程碑一条）。索引：https://cef-builds.spotifycdn.com/index.json ，下载页 https://cef-builds.spotifycdn.com/index.html 。

6. 文档滞后（实测）：官方总览的离屏章节至今写「离屏渲染目前不支持加速合成，性能可能比窗口模式差」，与头文件里的 `OnAcceleratedPaint` 互相矛盾——那一段讲的是 CPU 路径。https://chromiumembedded.github.io/cef/general_usage 。第三方也明确说该方法「官方文档没有覆盖」。

## 二、CPU 位图与加速两条路的性能差

- 官方：只有「可能更慢」这句定性描述，没有数字（同上 general_usage）。
- 第三方实测（可信但不属 Windows）：Linux/树莓派 5、1080p 页面，CPU 路径下 `OnPaint` 实测只有 **14 帧/秒**；单次 memcpy 平均 **7 毫秒**、最大 10 毫秒；作者据此估 CPU 路线封顶 40–50 帧。同一篇确认「输出不是 ARGB 时加速回调一次都不触发、静默退回 OnPaint」。https://maddevsgroup.uk/writeups/raspberry-pi-5-cef-or-webkit-for-off-screen-rendering/
- 商业产品（文档明写）：Vuplex 称启用加速后「网页内容以明显更高的帧率刷新」，默认目标 60 帧，但同样不给数字。https://support.vuplex.com/articles/standalone-hardware-acceleration
- 我的推断：Windows 桌面级 CPU 上 `OnPaint` 不会只有 14 帧，但只要还是「全帧 CPU 拷贝 + 上传」（1080p 约 8 MB/帧），就不可能与零拷贝共享纹理同量级；差距在 4K、高刷、多面板下放大。Windows 侧没有现成数字，必须自己测（见清单第 4 条）。

## 三、消息循环与多进程模型

- 三种整合方式（文档明写，见 `cef_settings_t` 注释 https://bitbucket.org/chromiumembedded/cef/raw/master/include/internal/cef_types.h ）：`multi_threaded_message_loop=1`（浏览器进程消息循环跑在独立线程，仅 Windows/Linux 支持）；`CefRunMessageLoop()`（独占主线程）；`CefDoMessageLoopWork()` 由宿主每帧调用，可配 `external_message_pump=1` 让 CEF 通过 `OnScheduleMessagePumpWork` 反过来告诉你何时该泵。头文件明确「不建议多数用户开 external_message_pump」。
- 与本项目最契合的是 `CefDoMessageLoopWork()`（推断）：ImGui 主循环每帧调一次即可，不必把主线程交给 CEF；代价是所有 CEF 界面线程回调都在我们主线程上同步发生，而 `OnAcceleratedPaint` 正是界面线程回调——帧拷贝会直接吃主线程时间，这是必须实测的点。
- 多进程（文档明写）：「默认主程序可执行文件被反复拉起当作子进程」，靠命令行参数 + `CefExecuteProcess` 分派；可用 `CefSettings.browser_subprocess_path` 指定独立子进程程序；渲染进程按「每个唯一源（协议 + 域）」一个；另有 GPU 进程负责加速合成。https://chromiumembedded.github.io/cef/general_usage
- 推断：任务管理器里会多出 3–5 个同名进程（浏览器、GPU、若干渲染、网络工具），子进程崩溃不带走主进程，但要处理进程重建与面板状态恢复。

## 四、C#/.NET 接入选项

a) CefSharp（源码核对 + 文档明写）：`CefSharp.OffScreen.ChromiumWebBrowser` 只有 CPU 位图——对外是 `Paint` 事件、内部位图缓冲、`ScreenshotOrNull()`，没有任何共享纹理设置项。绑定层确实暴露了 `IRenderWebBrowser.OnAcceleratedPaint`（WPF 的 `ChromiumWebBrowser` 有 protected virtual 版本，注释写「仅当 `IWindowInfo.SharedTextureEnabled` 为真才调用」），即接口在、默认处理器不用它。
   https://raw.githubusercontent.com/cefsharp/CefSharp/master/CefSharp.OffScreen/ChromiumWebBrowser.cs 、https://raw.githubusercontent.com/cefsharp/CefSharp/master/CefSharp.Wpf/ChromiumWebBrowser.cs
   结论：CefSharp 的离屏**默认路线是 CPU 位图**，直接拿来满足不了「实时 GPU 帧」。

b) 自封装 libcef（推断，结合本仓库能力）：可行，而且 CodeGen 恰好支持需要的两种形状——「不透明句柄（定宽整数 + 代际号）」与「反向接口的一张函数表 + 一个不透明 `void* user`」（`Tools/CodeGen/README.md` 第 991–993 行附近），CEF 的 `CefClient`/`CefRenderHandler` 正是后者。工作量要点：① 先把 libcef 的 C++ 包装层（`libcef_dll_wrapper`）编成静态库，再写一层纯 C 门面；② 线程亲和——CEF 回调在它自己的界面线程，C# 侧要么同线程消费、要么把「句柄 + 帧号」投递到渲染线程；③ 生命周期——`CefRefPtr` 的引用计数不能跨语言裸传，要用句柄表；④ 纹理句柄按帧传、禁止缓存。粗估 3–5 周（推断，不是承诺），不含 Vulkan 互操作。

c) Vuplex（文档明写）：Windows/macOS 用 CEF；v4.11 起在 Direct3D11 下用 `OnAcceleratedPaint()` 让 Chromium 直接渲染到 Unity 的网页纹理；**D3D12 与 macOS 一律退回 `OnPaint()`**。→ 同一路线有商业先例，但先例只覆盖 D3D11。

## 五、共享纹理到 D3D12 / Vulkan 的互操作

前提：CEF 给的是 **D3D11 纹理的 DXGI 共享 NT 句柄、不带键控互斥体**，这决定了下面三条路。

- 到 D3D12，两条：
  1. 直接 `ID3D12Device::OpenSharedHandle(handle, __uuidof(ID3D12Resource))`。微软只说 D3D12 能打开「由 `CreateSharedHandle` 产出的句柄」，没承诺能打开 D3D11 产出的（https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12device-opensharedhandle ）；真实项目踩过坑：把 CEF 句柄当 D3D12 资源打开，在较老 Windows 10 上直接报 NT 句柄错误。
  2. 推荐：建 D3D11On12 设备，用 `ID3D11Device1::OpenSharedResource1` 打开 CEF 纹理，`CreateWrappedResource` 包住自有 D3D12 纹理，`CopyResource` 拷贝，`ReleaseWrappedResources` 交还——状态转换由 D3D11On12 代管，不用手写屏障。开源项目 godot-cef 的这次提交正是这么改的，并且同时修了 Vulkan 路径：https://github.com/dsh0416/godot-cef/commit/6449613931c27cd210f4018e469b17d5ecd478e7
  - 格式不构成障碍：跨 API 共享第 0 档就含 `B8G8R8A8_UNORM` 与 `R8G8B8A8_UNORM`，正好覆盖 CEF 两种格式。https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ne-d3d12-d3d12_shared_resource_compatibility_tier
- 到 Vulkan：`VK_KHR_external_memory_win32`（`VkImportMemoryWin32HandleInfoKHR`，句柄类型必须是 `VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT`）+ 需要时 `VK_KHR_win32_keyed_mutex`。godot-cef 踩的正是「句柄类型写成 D3D12_RESOURCE 导致导入失败」，改成 D3D11_TEXTURE 才对。
  - 本轮没抓到 Vulkan 规范页正文（`registry.khronos.org` 与 `docs.vulkan.org` 的 refpages 对脚本一律 403），所以「导入前要用 `vkGetMemoryWin32HandlePropertiesKHR` 取兼容内存类型位、镜像创建参数（格式/用途/平铺）必须与 D3D11 侧一致、必须同一适配器」这几条按**推断**处理，进真机核对。
- 三个坑（推断为主）：
  1. 没有键控互斥体 ⇒ 无法与 Chromium 的 GPU 进程做真正的跨进程同步；CEF 的契约就是「回调内拷完」，我们只能在回调里做「打开 + 拷一份」，把重活推给自己的队列。
  2. 适配器必须一致：CEF 的 GPU 进程选哪块显卡我们管不着，多显卡机器上与我们的 D3D12/Vulkan 设备不同就会打开失败——要用 `CefSettings` 或命令行把 Chromium 钉在同一适配器。
  3. 句柄出池复用：同一句柄下一帧可能装新内容，「打开一次长期持有」只能当纹理容器用，内容必须每帧重拷。

## 六、libcef 二进制分发

- 直连可用（实测）：`cef-builds.spotifycdn.com` 不受 FastGithub 影响。`index.json` HEAD 返回 200、10,712,556 字节；Windows x64 标准包做分段读取返回 **206**，前 3 字节 `42 5A 68`（bzip2 魔数），说明可直连下载并支持断点续传。
- 体积（实测，取自 index.json）：最新稳定 158.0.6 标准包 370,677,054 字节（**353.5 MB**）、精简包 180,965,986 字节（**172.6 MB**）；150.0.25 标准包 347,147,113 字节（331.1 MB）。解包后通常再涨 2–4 倍（推断）。
- 许可证（文档明写）：BSD 三条款；分发包自带 `LICENSE.txt`，官方要求随产品附带许可证文本（可在「关于」页列出），浏览器内 `about:license` 也能看。https://chromiumembedded.github.io/cef/general_usage
- 动态链接（文档明写）：分发包的 `Release`/`Debug` 目录放的就是 `libcef` 共享库（Windows 上是 `libcef.dll`）+ 导入库；应用链的是 `libcef_dll_wrapper` 静态库。**可以动态链接**；`Resources`、`locales`、`.pak` 必须随包部署。
- 自动化（推断）：无鉴权、文件名规整（`cef_binary_<版本>_windows64.tar.bz2`）、索引带 sha1 与大小，「查索引 → 挑分支 → 校验 sha1 → 解包」脚本可行；建议写死具体版本号，不跟最新。

## 七、风险清单

1. 版本节奏（文档明写）：稳定通道自 M152 起「每两个铬里程碑一条」且只给约 2 周安全修复；扩展通道约 8 周；长期通道约 9 个月。https://chromiumembedded.github.io/cef/branches_and_building → 大约每 8 周就要评估一次升级、安全补丁窗口很短；钉在长期通道上更省事，但要接受滞后。
2. 磁盘/内存（实测 + 推断）：包体 172–353 MB，装完更大；渲染进程按站点一个，内存随面板数线性增长。第三方记录过长期运行内存缓慢增长（一周 8 GB，个案，不作结论）。
3. 前端兼容（推断，高置信）：CEF 就是 Chromium，现有 assets.html/index.html 零改动；但 `--force-color-profile=srgb` 这类现在给 WebView2 的参数要改走 `OnBeforeCommandLineProcessing`，色彩管线需重新校准一次。
4. 平台面（文档明写）：加速离屏只写「Windows（D3D11）」；Vulkan 要靠外部内存导入，无官方支持语句。
5. 输入（推断）：现在走 CDP 合成输入，CEF 有自己的 `SendMouseClickEvent` 一类接口，输入映射与坐标换算要重做一遍。
6. 文档滞后（实测）：官方离屏章节仍写「不支持加速合成」，容易把后来人带偏，以头文件与源码为准。

## 路线可行性结论

- 第一段（Windows + D3D12 拿实时帧）：**有据可依、风险中等**。CEF 明确给 DXGI 共享句柄，D3D11On12 转 D3D12 有开源先例，格式落在跨 API 第 0 档内。
- 第二段（Vulkan 拿实时帧）：**可行但细节无先例可抄**——只有一个开源项目声称跑通（用 `D3D11_TEXTURE` 句柄类型导入），「同适配器、镜像创建参数、同步」三处必须真机试。
- 收益与代价：从「快照」变「真帧」是质变；代价是往进程树里塞一个 Chromium 运行时、包体涨 172 MB 起、每约 8 周跟进一次版本。
- 一句话：**建议立项做 spike，不建议直接立项做产品化**；spike 不通过（Vulkan 导入不通、或主线程拷贝吃不下）就退回 CEF 的 CPU 位图 + 降帧策略。

## 建议的 spike 验证清单（必须真机验证才能立项）

1. 句柄真实性：在 `OnAcceleratedPaint` 里打印 `info.format`、句柄值、`ID3D11Texture2D::GetDesc()` 的格式/尺寸/`MiscFlags`，确认 `MISC_SHARED_NTHANDLE` 是否置位、`QueryInterface(IDXGIKeyedMutex)` 是否为空 → 决定后面全部同步策略。
2. D3D12 两条路各跑一遍：直接 `OpenSharedHandle` 在目标 Windows 版本上是否稳定失败；D3D11On12 的 `CreateWrappedResource` + `CopyResource` 能否每帧跑完不报错。
3. 适配器一致性：双显卡机器上确认 CEF 的 GPU 进程与我们设备是否同适配器；不同则验证「钉适配器」的参数是否生效。
4. 帧率与主线程开销：同一页面分别测 CPU 位图与加速两条路的帧率、单帧拷贝耗时、主线程占用；目标把每帧主线程阻塞压到 1 毫秒级。
5. Vulkan 导入：`VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT` + `vkGetMemoryWin32HandlePropertiesKHR` 能否成功；镜像创建参数与 CEF 纹理不匹配时的报错形态。
6. 生命周期：面板反复开关、页面崩溃、渲染进程被杀三种情况下的句柄泄漏与进程残留。
7. 前端回归：现有 assets.html/index.html 在新宿主里逐像素比对（颜色、字体、滚动条），确认零改动。
8. 打包与许可证：把 `libcef.dll` + 资源目录塞进现有安装布局，验证「关于」页许可证与首次启动缓存目录落点。
