# CEF OSR spike 探针（cef-accelerated-osr-spike）

独立的 CEF 加速离屏宿主，只验证「CEF 实时帧能不能进 D3D12 / Vulkan 的 API 通路」。
产品代码、测试、绑定面一行不改；探针产物全部落 `out/cef-spike/`，与产品 bin 隔离。

## 1. 准备 CEF 运行时

```powershell
pwsh -NoProfile -ExecutionPolicy Bypass -File Test/CefOsrSpike/fetch-cef.ps1
```

- 写死 CEF `158.0.6`（Chromium 158.0.8127.89）标准包；
- 下载 370,677,054 字节，按索引 sha1 `d26c98395260cec5748237018f141dbf79502b5c` 校验；
- 解到 `out/cef/cef158/`（含 `include/`、`libcef_dll/`、`cmake/`、`Release/`、`Resources/`、`LICENSE.txt`）。

## 2. 构建探针

根 `CMakeLists.txt` 有 `option(CEF_OSR_SPIKE "构建 CEF OSR spike 探针" OFF)`，默认 OFF；
`build.py` 没有 `-D` 透传通道，所以用环境变量开启：

```powershell
$env:CEF_OSR_SPIKE='ON'
.\build.bat --offline-fetch --with-tracy --render-fixtures --configure CefOsrSpike
```

RA-13 在本机使用 RelWithDebInfo，探针链接 CEF Release 库并复制对应运行时。若切换为 Debug，则需让目标和落位运行时都使用 Debug。

产物：

- `out/cef-spike/bin/CefOsrSpike.exe`（探针）
- `out/cef-spike/libcef.dll`、`Resources/`、`LICENSE.txt` 等 CEF 运行时（构建后由 `stage-cef-runtime.ps1` 落位）
- `out/cef-spike/resources/test-page.html`、`assets-static.html`

关闭并恢复默认构建：

```powershell
$env:CEF_OSR_SPIKE='OFF'
.\build.bat --offline-fetch --with-tracy --render-fixtures --configure
```

探针的 exe 在 `bin/` 子目录、CEF 运行时在父目录：exe 静态导入的 `vulkan-1.dll` 先解析到
system32，`libcef.dll` 用 delay-load + `AddDllDirectory` 从父目录加载；启动日志会打印两个模块的真实路径。

## 3. 运行模式

### RA-13 如何读证据

只运行本地页。独立探针的动态模式在原有条纹和动画之外，记录页面发布、运行标识和交付票号。READY 之前和封存之后的回调逐次写在 OUTSIDE。FRAME 表中 src 来自本次回调的原图，raw 来自待测后端。reference 与 checked 是交给同一判据的观测副本。冒号分隔的字段依次为运行号、发布号、票号、标记是否合法、低 16 位条纹、五点是否通过、五个 RGB 值、带区判定、非蓝区首列和末列。scan 的两值分别表示原始和观察副本的水平截面与源图是否逐像素相等。

在连续 rAF 中，从原共享纹理经单独 D3D11 读回取得标识，再关联独立发布。只有本次交付和目标相符才算一致。可能有合成跳号或重送，不保证源已追上 JS 最新状态。此前仅按相邻条纹推断的逐帧结论已撤回。CPU 路由原缓冲核对。普通页面不启用这些观测。

每个回调的 copy 沿用原复制器打开、拷贝、等待计时。observe 包含额外源读和比对。total 记录消费者整体用时。三列均为毫秒，-1 表示无该读数。N 次回调按 N−1 个相邻间隔计算实际节奏。采样错误不能排除计时。若窗口未满、超时、身份无法关联或有任何错误，不得用剩余帧宣称逐帧通过。

运行时给每组独立的日志和输出目录。以下命令使用已有构建。

```powershell
out\cef-spike\bin\CefOsrSpike.exe --backend d3d12 --controlled --frames 15 --log out\control.txt
out\cef-spike\bin\CefOsrSpike.exe --backend vulkan --frames 121 --fault corner --log out\corner.txt --out-dir out\corner
```

受控模式收到 15 张不同票才结束，同一票重送也逐次计数，不重复确认。每份发布保持五张票，末票不再请求下一步。受控结果不能替代连续性能。第二条命令应因首个角错误退出 1；检查 121 份记录中 120 份正确、1 份错误。另有 stale、band、missing 分别用于短时旧图、可见色带内部变化和关联标识缺失。负控先留存真实观测，再只改副本。缓存自检单列，一致性必须失败才可能检出。首次检测到图像异常时原图和校验副本输出为 original.png 和 checked.png。

所有模式都支持 `--log <文件>`（UTF-8 读数同时写文件）、`--cef-root`（默认 exe 父目录）。

### 3.1 加速帧通路（1.1 / 3.1 / 4.1 / 5.1）

```powershell
# D3D12 直开
out\cef-spike\bin\CefOsrSpike.exe --backend d3d12 --frames 120 --log out\3.1-d3d12.txt

# Vulkan：每帧重开
out\cef-spike\bin\CefOsrSpike.exe --backend vulkan --vulkan-strategy reopen --frames 120 --log out\4.1-vulkan-reopen.txt

# Vulkan：池化目标镜像（源导入仍每帧重开；Vulkan 不允许把新 HANDLE 重导入已有 VkDeviceMemory）
out\cef-spike\bin\CefOsrSpike.exe --backend vulkan --vulkan-strategy pooled --frames 120 --log out\4.1-vulkan-pooled.txt

# 只记录句柄形态（1.1）
out\cef-spike\bin\CefOsrSpike.exe --backend info --frames 120 --log out\1.1-下载与骨架.txt
```

判据（design D5 / spec）：

- 回调数 ≥ 120；加速回调间隔 p95 ≤ 2×16.667 ms；回调内「打开+拷贝+等待」p95 ≤ 16.667 ms；
- 五点、帧标记、条纹和色带位置须与本次交付对应，色带 y=280 整行 RGB 一致，交付序列不得回退，连续动画须有实际推进。
- D3D12 每帧 `OpenSharedHandle` + 校验 + 屏障 + `CopyResource` + fence CPU 等全部在回调内完成；
- Vulkan 每帧导入 `VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT`，`memory_type_bits` 交集非 0，源布局 `GENERAL`，`VK_QUEUE_FAMILY_EXTERNAL` 取得/释放。

### 3.2 自检门控（1.2 / 2.1 / 3.1）

```powershell
# 缓存首帧内容：必须检出帧计数器停滞（预期红态）
out\cef-spike\bin\CefOsrSpike.exe --gate cache-handle --frames 120 --log out\1.2-cache-handle.txt

# 多 mip 非共享纹理的真实描述：必须在校验处拒绝并点名 MipLevels
out\cef-spike\bin\CefOsrSpike.exe --gate multi-mip-texture --log out\3.1-multi-mip.txt

# 故意传错 device id：必须在启动期报两侧 ID 不等
out\cef-spike\bin\CefOsrSpike.exe --gate wrong-gpu-id --log out\2.1-wrong-gpu.txt

# 关闭 shared texture：必须只收到 OnPaint 且记录 CPU 路径
out\cef-spike\bin\CefOsrSpike.exe --gate no-shared-texture --frames 120 --log out\5.1-cpu.txt
```

门控命中预期错误时退出码为 0，未命中时为 1。wrong-gpu-id 通过原 RunProbe 更改 CEF 的启动参数。GPU_CHILD 记录 CEF 在启动 GPU 子进程前提交的参数，GPU_OWNER 来自首张共享纹理的 DXGI 归属查询，DEVICE 为后端核验的设备。仅在真实资源和引擎一致、子进程设备参数被共用判断明确拒绝、TARGET attempts 为 0 时才算命中。这项测试没有切换物理显卡。探针要求能核实设备 LUID，同型号的设备不能仅凭厂商和型号区分。

### 3.3 生命周期（6.1）

```powershell
out\cef-spike\bin\CefOsrSpike.exe --mode lifecycle --lifecycle-create-destroy 20 --lifecycle-kill-renderer 3 --lifecycle-crash 1 --log out\6.1-生命周期.txt
```

基线 = CEF 初始化并完成一次预热创建和销毁后、正式轮次前的同类子进程数与主进程句柄数；结束后进程数不得高于基线、
`GetProcessHandleCount` 不得净增长；渲染进程按命令行 `--type=renderer` 识别。

### 3.4 前端回归（6.2）

```powershell
out\cef-spike\bin\CefOsrSpike.exe --mode compare --page test --out-dir <evidence目录> --log out\6.2-test.txt
out\cef-spike\bin\CefOsrSpike.exe --mode compare --page assets --out-dir <evidence目录> --log out\6.2-assets.txt
```

每页会写：

- `6.2-<page>-cef.png`（CEF 静态帧）
- `6.2-<page>-webview2.png`（本机 WebView2 现渲基准，记录当天运行时版本）
- `6.2-<page>-diff.png`（差异热区）
- `6.2-<page>-compare.txt`（5 个纯色采样点逐点结果、差异像素比例、文本/抗锯齿区比例与裁定理由）

## 4. 已知工程取值（不是性能判据）

- `windowless_frame_rate = 60`（帧间隔预算 = 16.667 ms；判据见上）
- 最小样本 120 帧（60fps × 2 秒）
- 探针超时默认 `max(30 秒, 帧数/60×10 秒)`，可用 `--timeout-seconds` 覆盖
- CEF 每帧 fence 等待上限 10 秒、Vulkan fence 等待上限 10 秒（只在失败路径触发，不参与性能判据）

