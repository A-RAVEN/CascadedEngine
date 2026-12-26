# B1 验收记录：`fix-vulkan-3d-and-subresource-views`

- **基线 commit**：`092cdf4b`
- **硬件/驱动环境**：NVIDIA GeForce RTX 4070 Laptop GPU（Vulkan 1.4.357，`VK_EXT_image_sliced_view_of_3d` rev 1，`imageSlicedViewOf3D = true`），Vulkan SDK 1.4.350.0
- **构建配置**：
  - Debug（含 Vulkan 验证层）：`python build.py --config Debug --no-configure --offline-fetch --with-tracy` → `BUILD SUCCESSFUL`（修复了未改动 `RenderBackend_Vulkan.cpp` 在 Debug 下的 MSVC `C1128`，于 `VulkanRenderBackendNew/CMakeLists.txt` 添加 `/bigobj`）
  - RelWithDebInfo：`.\build.bat --offline-fetch --with-tracy --render-fixtures` → `BUILD SUCCESSFUL`（166.3s）

## 1. 改前红态基线（Debug，未改 Vulkan 后端）

- `d3d12 TestGraphVolumeViews`：`exit=0`（9 组全通，参照基线成立）
- `d3d12 TestTextureSubresourceViews`：`exit=0`（`array_views=PASS words=120`，`internal_swizzle=PASS pixels=16`，`volume_upload=PASS voxels=60`，`oob_rejection=PASS count=4`）
- `vulkan TestGraphVolumeViews`：`exit=1` —— `Shader binding: volumeWrite->.destination: resource 'cube': invalid texture view shape`（`status=2 error=8 submissions=0`）
- `vulkan TestTextureSubresourceViews`：`exit=1` —— `sub-mip mismatch at idx=0 got=221000 expected=11000`（旧 UAV 绑定丢弃 `GPUTextureView` + 旧 identity swizzle 短路返回全范围 `m_ImageView`）

## 2. 改后双后端验证结果

### Debug（Vulkan 验证层开启）
- `d3d12 TestGraphVolumeViews`：`exit=0`，`validation.log = 0 B`
- `vulkan TestGraphVolumeViews`：`exit=0`，`validation.log = 0 B`（9 组正反例全通，5 份 `.u32` 读回与 D3D12 **逐字节全同**）
- `d3d12 TestTextureSubresourceViews`：`exit=0`，`validation.log = 0 B`
- `vulkan TestTextureSubresourceViews`：`exit=0`，`validation.log = 0 B`（`array_views=PASS words=120`、`internal_swizzle=PASS pixels=16`、`volume_upload=PASS voxels=60`、`oob_rejection=PASS count=4`）
- `out\build\x64-debug\bin\CoreTests.exe`：`exit=0`
- `python Tools/run_gpu_regression.py`：`quiet/vulkan: pass (16 tests), 0 visible windows / 0 foreground activations`；`quiet/d3d12: pass (16 tests), 0 visible windows / 0 foreground activations`

### RelWithDebInfo
- `python -B -O Tools/check_graph_volume_views.py --backend d3d12 --results tmp/b1-rel/d3d12` → `verified [d3d12] 9 graph calls, 5 full readbacks, one immediate external rejection`
- `python -B -O Tools/check_graph_volume_views.py --backend vulkan --results tmp/b1-rel/vulkan` → `verified [vulkan] 9 graph calls, 5 full readbacks, one immediate external rejection`
- `d3d12 / vulkan TestTextureSubresourceViews`、`vulkan TestVulkanPlacement`、`CoreTests.exe`：全部 `exit=0`

## 3. 已知边界

- 本机 GPU 原生支持 `VK_EXT_image_sliced_view_of_3d`；无该扩展的 Vulkan 设备路径由 `NormalizeView` 按 `!supportsSliced3D` 显式拒绝部分 W 切片（未在无该扩展的物理硬件上实测）。
