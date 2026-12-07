# 场景编辑验收

`TestEditorAgentControl` 在两个后端各自的全新项目中创建空的 v1 场景，实际导入两面 OBJ，通过 CEF 的资产行将同一个网格放入两次。Inspector 使用鼠标和键盘选中同名实体并输入 Position。保存的两个文档都升级为 v2，每份含两个不同 UUID 的实体，引用同一个 `Models/Diamond.mesh`。下表哈希同时对应本次运行的内容源和资源根产物。截图取自遮挡编辑器窗口期间返回的实际整窗 PNG。

| 后端 | 源与产物 SHA-256 | 持久化场景 | 重开后的 SceneView |
| --- | --- | --- | --- |
| vulkan | 1879e36a2481bfbf4b1c0ea5cba370ea915a96be8e05c514914baa4d15440beb | [vulkan.scene](vulkan.scene) | [vulkan.png](vulkan.png) |
| d3d12 | 1996eeaa757a080ab410ee588560d9a111ecd0dd8b68f91b258f69827d6c66a3 | [d3d12.scene](d3d12.scene) | [d3d12.png](d3d12.png) |

[逐阶段的双纹理像素记录](scene-pixels.tsv) 包含每个后端每阶段六个样点，取自场景纹理和最终合成视图。首次放入时中心为白、两侧为蓝；向右移动第二个实体后右侧变白；向左移动第一个后中心变蓝。关闭时六点全蓝，重开及零尺寸恢复后再现保存时的结果。

测试同时注入过期命令、缺 CAMH、非有限 Position、锁住资源产物的保存失败，以及损坏的场景源。未保存提示覆盖留在文档及放弃后重开。截图负控用错误纹理触发蓝色和白色两类样点均为零的判据。

## 构建与回归

| 检查 | Vulkan | D3D12 |
| --- | --- | --- |
| 默认 quiet 套件 | 13/13，0 个可见窗口、0 次前台激活 | 13/13，0 个可见窗口、0 次前台激活 |
| 显式 desktop 套件（含 WebView2 编辑器） | 18/18 | 18/18 |
| TestEditorImGuiShell 与 TestEditorAgentControl | 2/2 | 2/2 |
| TestGeneratedAssetCodecs 与 TestDockDropRetarget | 2/2 | 2/2 |

CEF 的场景动作由资产详情按钮的 DOM 点击触发；选择实体与修改坐标走 ImGui 鼠标、键盘事件。独立壳用例还用 CEF 原生鼠标折叠 Shaders，验证输入转发。保存失败覆盖源和产物各自被锁住的情况，失败后可继续使用上一个注册快照。全量 SaveAll 后再按键保存验证写句柄已释放。

Debug 构建包含原生引擎、托管脚本、绑定和 EditorWeb。绑定审计核对 18 个接口、155 个方法；233 个生成产物通过 SHA-256 基线核对。[绑定差异](binding-diff.md) · [复跑方式](../../../../../docs/testing.md)
