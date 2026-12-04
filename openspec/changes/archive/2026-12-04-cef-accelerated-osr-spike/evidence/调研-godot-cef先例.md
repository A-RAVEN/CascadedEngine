# godot-cef 调研纪要（只读联网调研，2026-12-01）

仓库 = `dsh0416/godot-cef`，**Rust**（不是 C++）+ GDScript 测试。下述路径均相对仓库根。
标注约定：**[码]** = 代码/文档明写；**[推]** = 我的推断。

## 1. 仓库概况

- 260 星、30 fork、12 未关闭 issue、MIT、创建 2025-12-31、最近提交 2026-11-30（`648a0ef5` deps 更新）、最新标签 **v2.2.1（2026-11-26）**。维护**非常活跃**：最近 15 次提交跨 11-19 到 11-30，其中 8 次是依赖/锁文件更新，7 次是真改动（含 Linux 性能与 macOS 修复）。
- 它是 **Godot 4.6+ 的 GDExtension 插件**（`addons/godot_cef/godot_cef.gdextension`），不是引擎补丁：把 CEF 的离屏帧接进 Godot 的 `CefTexture` / `CefTexture2D` 节点。[码]
- 7 个 crate：`gdcef`（GDExtension 本体）、`cef_app`（CEF 应用层/渲染进程 handler）、`gdcef_helper`（CEF 子进程宿主 exe）、`gdcef_bootstrap`、`gdcef_runtime`（CEF 运行时下载安装器）、`software_render`、`gdcef_itest`。[码]
- CEF 版本：`Cargo.toml` 钉 `cef = "158.0.0"` / `cef-dll-sys = "158.0.0"`；代码注释里引用的还是 **154.0.28 / 154.0.32**（`windows/d3d12.rs:341`、`windows/vulkan.rs:181`），`docs/investigations/193-synchronization.md` 记录当时是 152.0.6。[码]
- CEF 编译期 feature 必须开 `accelerated_osr`：`cef = { version = "158.0.0", features = ["sandbox", "accelerated_osr"] }`。[码]

## 2. CEF 帧获取

- 回调链：`webrender.rs:411` 的 `on_accelerated_paint` → `accelerated_osr/mod.rs:272` 的 `AcceleratedRenderHandler::on_accelerated_paint` → `handoff.rs:370` 的 `AcceleratedRenderState::capture` → 平台 `importer.capture(info, target)`。[码]
- `mod.rs:292` 先 `try_lock()`（**不阻塞**），`mod.rs:295` 用 `RepaintAttempt` 记账：抓不到就保留「需要重新要一帧」的位，`mod.rs:289` 置位，之后由主线程反复 `Invalidate` 直到成功（静态页面不会因为丢帧永久空白）。[码，有单测 `mod.rs:318-347`]
- **关键架构（与「先存句柄、之后上屏」完全相反）**：`capture` 在**回调内部**完成全部 GPU 读取并等完成，回调返回时 CEF 的借用已结束。`handoff.rs:369` 注释原文：`CEF UI callback. Never calls Godot/RD and never waits for pool capacity.`[码]
- 完整流程（Windows D3D12）：`OpenSharedHandle` → 校验尺寸/格式/单 mip/单 slice/无 simultaneous-access → 记屏障+`CopyResource` → 提交到**自建 copy 队列** → `Signal`+`SetEventOnCompletion` **CPU 等到完成** → 返回。[码] `windows/d3d12.rs:145-193`
- Vulkan 版同构：`import_source` 每帧重开 → `submit_vulkan_copy_async` → `wait_for_fences` 等到完成 → `drop(source)` 销毁导入对象。[码] `windows/vulkan.rs:157-218`
- 上屏另一半：三个快照槽（`publication.rs:39` `SNAPSHOT_SLOTS = 3`），`RenderingServer.frame_pre_draw` 时选最新 `Ready` 槽，用 Godot `RD.texture_copy(staging, display)` 拷到显示纹理；**完成证明**是从 display 拷 1 像素到哨兵纹理再 `texture_get_data_async`，不信帧数/超时。[码] `docs/api/accelerated-handoff.md:17-37`

## 3. D3D12 路径（PR #129 = commit 6449613，2026-02-06）

- 改法（原文件 `crates/gdcef/src/accelerated_osr/windows/d3d12.rs`，+141/−114）：
  - D3D11On12 设备：`D3D11On12CreateDevice(&device, D3D11_CREATE_DEVICE_BGRA_SUPPORT, None, Some(&[queue.cast::<IUnknown>()]), 0, ...)`，即**复用 Godot 的 ID3D12Device + 它自己的 D3D12 命令队列**，flags 只给 `BGRA_SUPPORT`，再 `cast::<ID3D11On12Device>`。[码]
  - 打开句柄：`ID3D11Device1::OpenSharedResource1::<ID3D11Texture2D>(handle)`（替换 `ID3D12Device::OpenSharedHandle`）。[码]
  - `CreateWrappedResource(dst_resource /* Godot 的 ID3D12Resource */, &D3D11_RESOURCE_FLAGS{BindFlags=D3D11_BIND_SHADER_RESOURCE}, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON, &mut wrapped)`——包的是**目标**（Godot 侧纹理），不是源。[码]
  - 拷贝：`d3d11_context.CopyResource(&wrapped_dst, src_resource)`，源 = CEF 的 `ID3D11Texture2D`，目标 = 包装后的 Godot 纹理；随后 `ReleaseWrappedResources(&[wrapped_dst])` 自动回 COMMON。[码]
  - 同步：删掉 command allocator/list 与手写屏障，只留 `d3d11_context.Flush()` + 复用原 `ID3D12Fence`（`command_queue.Signal` + `SetEventOnCompletion`），`fence_value += 1` 每帧递增。[码]
  - `Cargo.toml` 加 `Win32_Graphics_Direct3D11`、`Win32_Graphics_Direct3D11on12` feature。[码]
- PR 正文自述根因：CEF 的 `shared_texture_handle` 是 **D3D11 共享纹理句柄**（`IDXGIResource1::CreateSharedHandle`），旧代码按 D3D12 句柄用，于是在部分旧 Win10 上 `E_INVALIDARG`（NT Handle 错误）。[码]
- **后续反转（重点）**：2026-10-03 的 #253（`9e64418`）“native snapshot handoff” 把 D3D11On12 **整段删掉**，回到 `ID3D12Device::OpenSharedHandle` 直开 + 手写屏障。现行 `windows/d3d12.rs:145` 就是 `OpenSharedHandle`。原因在 `docs/investigations/193-synchronization.md:87-92`：`D3D11-on-12 wrapping and a private fence do not inform Godot's resource-state tracker`——即**不是为了兼容性回退，而是为了把资源状态交回引擎的跟踪体系**。[码 + 推]
- 现行 D3D12 细节（比 #129 更值得抄）：自建 `capture_queue`（`d3d12.rs:67`），但上屏前 `godot_queue.Wait(&capture_fence, fence_value)`（`:207`）把可见性传给 Godot 队列；源纹理显式 `COMMON→COPY_SOURCE→COMMON`（`:349-364`）；支持 enhanced barriers 时用 `ID3D12GraphicsCommandList7::Barrier` 经 COMMON 桥接两套屏障（`:402-499`，`:83` 有 Godot 源码链接佐证）。
- **每帧开销**：仓库里**没有任何 ms/百分比实测数字**。PR #129 只有一句「this impl also accidentally improves the performance on both d3d12 and vulkan」。唯一的开销决策记录在 `accelerated-handoff.md:63-68`：**故意不加** Godot→capture 的反向 fence，理由是会连 Present 一起等、拖低 VSync 下的浏览器帧率。[码]
- 真实每帧代价（读码得出）：capture 里**同步 CPU 等 fence**（`d3d12.rs:216-256` 循环 + `WaitForSingleObject(100ms)`）。即每帧 CEF UI 线程被阻塞一次完整 GPU 拷贝。[推，代码结构明确]

## 4. Vulkan 路径（Windows，`windows/vulkan.rs` + `vulkan_common.rs`）

- 导入（`vulkan.rs:334-399`，全部在一个函数里）：
  - 格式：`SnapshotFormat::Bgra8 → vk::Format::B8G8R8A8_UNORM`，`Rgba8 → R8G8B8A8_UNORM`（**不是 SRGB**，`:339-342`）。
  - 镜像参数：`TYPE_2D`、extent=CEF `coded_size`、`mip_levels(1)`、`array_layers(1)`、`TYPE_1`、**`OPTIMAL` 平铺**、**`TRANSFER_SRC` 唯一用途**、`EXCLUSIVE`、`initial_layout = UNDEFINED`，并 `push_next(ExternalMemoryImageCreateInfo.handle_types(D3D11_TEXTURE))`。[码]
  - 先校验可导入性：`vkGetPhysicalDeviceImageFormatProperties2` + `PhysicalDeviceExternalImageFormatInfo{D3D11_TEXTURE}`，要求 `IMPORTABLE` 且尺寸不超 `max_extent`（`validate_import_format`，`:401-436`）。[码]
  - 句柄属性：`external_memory.get_memory_win32_handle_properties(D3D11_TEXTURE, handle, &mut MemoryWin32HandlePropertiesKHR)`。[码] `:370-378`
  - 内存类型位：`find_memory_type_index(requirements.memory_type_bits & handle_properties.memory_type_bits)`，实现就是 `type_filter.trailing_zeros()`（`vulkan_common.rs:115-120`）——取交集最低位，**不查 memoryTypes 属性表**。[码]
  - 分配：`ImportMemoryWin32HandleInfoKHR{handle_type=D3D11_TEXTURE, handle}` + **`MemoryDedicatedAllocateInfo{image}`** 同时 push，`allocation_size = requirements.size`。[码] `:383-393`
  - 生命周期：`ImportedVulkanImage` 的 `Drop` 立即 `destroy_image` + `free_memory`（`:480-489`），注释明写 **不关闭 CEF 的 HANDLE**（`:396-397`，NT 句柄导入不取得所有权）。[码]
- 同步（`:189-224` + `vulkan_common.rs:133-335`）：
  - 源布局 **必须 `GENERAL`**（`vulkan_common.rs:177`，注释「Imported producer content must never be discarded with UNDEFINED」），`src/dst_queue_family` 用 `VK_QUEUE_FAMILY_EXTERNAL` 做外部所有权取得；拷完再发一个 `TRANSFER_SRC_OPTIMAL → GENERAL` 的 **release 屏障**回 `QUEUE_FAMILY_EXTERNAL`（`:257-282`），把帧还给 CEF。[码]
  - 队列内同步 = 普通 image barrier；跨队列 = **`VkSemaphore`**（只在使用「保留的私有队列」时建，`vulkan.rs:158-162`、`:237-281`；在 Godot 队列上再压一个空提交等这个 semaphore，`:256-281`）。[码]
  - 完成判定 = `vkWaitForFences(100ms)` 循环（`:442-464`），CPU 等。
  - **没有 keyed mutex**：`docs/investigations/193-synchronization.md:72-74` 明写 CEF 的 Windows paint-info 结构**不提供 keyed mutex**，「给这些句柄加 mutex 等待不是同步协议」。[码]
- 「句柄每帧变」的策略：**每帧重开、不复用**。`vulkan.rs:157` 每次 `capture` 调 `import_source`，`:346-362` 每次新建 `VkImage`，用完 `drop` 销毁。文档 `accelerated-handoff.md:44` 原文 `Reopen external Win32 memory for each callback`，同文件 `:22-25` 明写「Handles, IOSurfaces and DMA-BUF identities are **not** used to cache a borrowed frame」。[码]
  - 反例记录：`193-synchronization.md:68` 指出旧实现「按原始 handle + 尺寸缓存导入」是**资源身份错误**，已被删掉。[码]（Linux 路径后来单独做了 DMA-BUF 复用：#299 `d179f9e`，2026-11-21。）

## 5. 适配器一致性

- 主手段 = **命令行钉 GPU**，不是代码里钉 device：`cef_app/src/browser_process.rs:75-81` 给每个子进程加 `--gpu-vendor-id` / `--gpu-device-id`（十进制字符串，`cef_app/src/app.rs:40-46`）。[码]
- ID 来源：`gdcef/src/cef_init.rs:235-243` → `accelerated_osr::get_godot_gpu_device_ids()`，按后端分派：D3D12 用 `device.GetAdapterLuid()` 遍历 DXGI 适配器比 LUID 取 `VendorId/DeviceId`（`windows/d3d12.rs:653-673`）；Vulkan 用 `vkGetPhysicalDeviceProperties2` 取 `vendor_id/device_id`（`vulkan_common.rs:358-429`，`windows/vulkan.rs:507` 传 `vulkan-1.dll`）；macOS 读 IOKit 的 `vendor-id/device-id`（`macos.rs:234-298`，Apple Silicon 没有这两个键就跳过）。[码]
- 第二手段（**这才是 #117 的真正解药**）：`crates/gdcef_helper/src/main.rs:15,20` 导出 `NvOptimusEnablement = 1` 与 `AmdPowerXpressRequestHighPerformance = 1`，`build.rs` 用 `/EXPORT:...,DATA` 强制进 PE 导出表。[码] 维护者在 #117 里原文：「the issue is related to NVIDIA Optimus, where it overrides the settings of GPU selection… The fix is to expose symbols for NVIDIA Optimus like what Godot also did」（#137 `eb4583b`，2026-02-11）。[码]
- 没有任何「按 LUID 自己建设备」的路径——它始终借用 Godot 的设备（`DriverResource::LOGICAL_DEVICE` + `COMMAND_QUEUE`，`d3d12.rs:58-63`），并用 `GetDevice` + COM 身份比较确认队列属于同一逻辑设备（`d3d12.rs:619-641`）。[码]

## 6. 平台覆盖

| 平台 | 后端 | 机制 | 依据 |
|---|---|---|---|
| Windows | D3D12 | 原生 NT 共享纹理，直开 | `windows/d3d12.rs` |
| Windows | Vulkan | `VK_KHR_external_memory_win32` + **运行时 hook 注入扩展** | `docs/api/vulkan-support.md` |
| Linux | Vulkan | DMA-BUF + `sync_file` 信号量（可选 `VK_EXT_queue_family_foreign`） | `linux/vulkan.rs`、`accelerated-handoff.md:45` |
| macOS | Metal | IOSurface + Godot 自己的 `MTLCommandQueue` | `macos.rs`、`accelerated-handoff.md:46` |
| 其它 | — | `GodotTextureImporter::new()` 直接返回 `Err("Accelerated OSR is unsupported on this platform")` | `accelerated_osr/mod.rs:137-157` |

- Vulkan 加速**只在 x86_64 的 Win/Linux 可用**：扩展注入靠 `retour` 做 `vkCreateDevice` detour，而 `retour` 不支持 ARM64；macOS 的 MoltenVK 被 Godot 静态链接、没有可 hook 的跳板。ARM64 Windows/Linux、macOS Vulkan 一律回退软件渲染。[码] `mod.rs:205-232`、`docs/api/vulkan-support.md:109-135`
- CPU 回退 = 传统 `OnPaint`（`cef_app/src/render_handler.rs` 的 `FrameBuffer`）+ `software_render` crate，回退发生在浏览器创建阶段，触发条件列出在 `docs/api/compatibility-matrix.md:32-43`；加速启动后出错则**保留最后一帧**而不是掉回 CPU。[码]
- 平台矩阵还写死：Windows D3D12 支持 ARM64，Vulkan 只 x86_64；最低 Godot 4.6。[码] `compatibility-matrix.md:23-30`

## 7. 已知问题（高价值 5 条）

1. **#162（closed，24 条评论）`enable_accelerated_osr renders nothing`** — Linux Vulkan 黑屏。维护者查了两个月，结论是**驱动相关、GPU 之间行为不同**：Intel Arc B580/A770 正常；NVIDIA 4090/3070/4060M 自 535 驱动起持续返回 0x0 空纹理；老 Intel 核显（HD 620/630）完全不行。中间还夹了一次「清理代码时误删一段」导致 `memory_type_bits` 交集恒为 0（用户指出 `0x3 & 0x0`）。**最终仍有人在 #162 里报未修好**。[码]
2. **#117（closed，16 条评论）`Unable to use GPU Acceleration`** — Win10 + RTX 2070 Mobile 上 D3D12 报 `OpenSharedHandle failed: 0x80070006 The handle is invalid`、Vulkan 报 `Failed to get memory handle properties: ERROR_INITIALIZATION_FAILED`。串了 #118→#126→#129→#137 四个 PR 才修好，**真因是 NVIDIA Optimus 抢了 GPU 选择**，不是句柄类型。[码]
3. **#4（仍 open）`[Feature] Vulkan support`** — 就是这套 hook 的立项 issue，正文写明「Godot 的 Vulkan 设备启动时没开 `VK_KHR_external_memory_win32`」。至今未关，说明 hook 方案被视为未完成的权宜之计。[码]
4. **#297（open）`Mesh Instance 3D osr doesn't work`** — 2D 正常、贴到 `MeshInstance3D` 的 `PlaneMesh` 上就不显示（Godot 4.7.2）。同族还有 #168、#300（`CefTexture2D` 的公开 RID 必须保持稳定才能给 3D 材质用）。[码，仅标题+摘要]
5. **#140（closed）`bug when viewing the planet in cesiumjs`** — WebGL 重负载页面（CesiumJS 地球）不出图，能看到天空盒。典型「GPU 合成路径在特定内容/驱动上失败」的样本。[码，仅标题+摘要]

## 8. 可移植性评估

- **可以直接搬（与 Godot 解耦）**：
  - `snapshot_pool.rs` 全文（338 行）：文件头就写 `No Godot or graphics API calls belong here`，泛型状态机 + 令牌/代际/序列号，7 个单测（存在面复核纠正，原写 8）。**这是整个仓库最值得抄的一块。** [码]
  - `vulkan_common.rs:115-120 + 133-356` `find_memory_type_index`（115-120）+ `submit_vulkan_copy_async`（133-335）+ `VulkanCopyContext`（339-356）：纯 `ash`，连 CEF 类型都不碰，只差把 `ash::vk` 换成 Vulkan-Hpp/裸 C。（行号区间经存在面复核纠正）[码]
  - `windows/vulkan.rs:334-436` 的 `import_source` / `validate_import_format`：参数组合是实测过的，照抄顺序即可。[码]
  - `windows/d3d12.rs:303-400` `NativeCopyList`（COMMON↔COPY_SOURCE 屏障 + CopyResource + 一次提交）与 `:259-301` `validate_copy_resources`（尺寸/格式/mip/array/sample/simultaneous-access 逐项校验）。[码]
- **不必搬（我们的优势）**：
  - `vulkan_hook/`（`queue_sync.rs` 848 行 + `common.rs` 505 行）：全部存在只为绕开「Godot 不给我们建设备时的扩展与独占队列」。我们自己的 `vkCreateDevice` 直接 enable `VK_KHR_external_memory_win32` + 建专用队列，**这 1353 行整个消失**。[推，依据 `docs/api/vulkan-support.md:23-38`]
  - `publication.rs`（738 行）、`handoff.rs` 的 `Stream`/resize 状态机、`render.rs` 的 `on_render_thread_sync`：全是 Godot RenderingDevice / 渲染线程绑定的胶水，必须按我们自己的渲染图重写。**[推]**
- **搬的时候要注意**：
  1. **借用契约是硬约束**：CEF 回调返回后帧即失效，必须在回调内完成拷贝并确认完成；超时不能「先返回、之后重试」（`193-synchronization.md:261-266` 讲得很清楚：提交后超时不能安全返回，只能完成或走设备丢失路径）。[码]
  2. 别按 handle 缓存导入（旧实现踩过，`193:68`）；但也别盲目每帧 create/destroy——它是每帧建销 `VkImage`+`VkDeviceMemory`，Linux 侧已经改成复用（#299）。我们 spike 要自己测这两条路的 CPU 开销。[码 + 推]
  3. **D3D11On12 不是必需品**：现行代码直开 `OpenSharedHandle`；只有「想借 D3D11 的自动状态转换」时才需要它，代价是绕开自己的资源跟踪（这正是它被删的原因）。[码 + 推]
  4. 同步等待会把 CEF 的 UI 线程按每帧一次 GPU 拷贝的时长卡住；这是它唯一没优化的地方（无上游 release fence API）。[推，依据 `193:268-272`]

## 对我们 spike 的修正建议

1. **删掉「必须 D3D11On12 才能打开 CEF 句柄」这条假设**。D3D11On12 只存在于 #129（2026-02-06）到 #253（2026-10-03）之间；现行主线是 `ID3D12Device::OpenSharedHandle` 直开 + 手写屏障。清单里「D3D11On12 设备创建/`CreateWrappedResource`」可以降为备选方案（仅在需要 D3D11 自动屏障时启用）。
2. **把「适配器一致性」从次要项提到第一优先级**。历史真实故障（#117）的根因是 Optimus/多 GPU 选错，靠导出 `NvOptimusEnablement`/`AmdPowerXpressRequestHighPerformance` + 传 `--gpu-vendor-id/--gpu-device-id` 解决。清单里应加两条可失败验收：① 混合显卡笔记本上 `chrome://gpu` 显示与引擎同一适配器；② 错误适配器时能明确报错而不是出黑图。
3. **降低「Vulkan 导入参数摸索」的优先级**：参数组合已由它验证——`B8G8R8A8_UNORM`/`R8G8B8A8_UNORM` + `OPTIMAL` + 仅 `TRANSFER_SRC` + `EXCLUSIVE` + `DEDICATED` 分配 + 源布局 `GENERAL` + 外部队列族取得/释放。spike 可以直接照抄这组参数，省掉一轮试错。但**保留**一条验证项：`memory_type_bits` 交集取 `trailing_zeros` 在目标 GPU 上拿到的类型是否可用（#162 里就栽在这）。
4. **从清单删掉「Vulkan 扩展注入」与「队列拦截/独占队列调度」两项**。那是为「Godot 不让我们改 `VkDeviceCreateInfo`」付的代价（1353 行 hook）；我们自己建设备，创建时 enable 扩展 + 建专用传输队列即可。
5. **把「每帧同步等待的实测」加为 spike 的必测项**（当前清单里没有）：它的 capture 在 CEF 回调里 CPU 等 fence 完成，仓库里没有任何 ms 数据。我们要量的就是「一次 1920×1080 BGRA8 拷贝 + fence 等待」在目标 GPU 上的时长，以及它如何限制 CEF 的 rAF 上限。
6. **「每帧重开 vs 池化导入」列为对照实验而不是结论项**：Windows 路径每帧建销 `VkImage`，Linux 已改为复用；两条都出现过，说明哪种更快取决于驱动。spike 里各测一次再定。
7. **删掉「keyed mutex 同步」这条设计选项**：CEF 的 Windows paint-info 不提供 keyed mutex，加了也不是同步协议。同步只能靠「回调内完成 + 外部队列族所有权转移 + 必要时跨队列 semaphore」。
8. **加一条负面清单项**：不要依赖「回调外重放句柄」的任何延迟上屏设计（它第一版就是这么写的，被 `193-synchronization.md` 判定为契约违规并整体重写）。我们的上屏链路必须从「回调内已完成的自有快照」出发。
