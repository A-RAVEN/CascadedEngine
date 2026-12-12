# 工程绘制管线验收

2026-12-12，Windows x64 Debug，Vulkan 与 D3D12。命令与参数见 [GPU 回归说明](../../../../../docs/testing.md#工程视口管线)，管线入口见 [工程 API](../../../../../docs/project-rendering.md)。

| 用例 | 核对方式 | 双后端退出码 |
| --- | --- | --- |
| check_project_viewports.py | 无工程 shader 的 ImGui 与 WebView2 视口均读回不透明黑色，面板可操作。ImGui 的 2D 输出由蓝色切换为红色，试玩期间保留旧版，重复登记保留已工作的颜色，成功移除注册后视口变黑。 | 0 / 0 |
| TestProjectRenderPipelines | 独立游戏和离屏输出均读回蓝色中心。离屏绿色背景证明第二遍读到了第一遍纹理。主动跳过、提交后抛错时窗口中心为不透明黑色，下一次成功绘制恢复为蓝色。零尺寸不推进绘制，恢复后拒绝旧图。 | 0 / 0 |
| TestEditorWindowPanel | 真实 WebView2 面板加载并响应。交换链在呈现前读回红色三角形，失败及跳过后读回不透明黑色。 | 0 / 0 |
| TestReferencedSceneMeshes | 用相机绘制两组索引网格，交换绘制顺序后重叠区仍为红色，未遮挡的远景为绿色，背景蓝色。调整宽高比及暂停、恢复后再次核对像素。 | 0 / 0 |
| TestCSharpScene | 保存、重新加载旧格式场景，前后离屏目标均为蓝色背景、红色中心。无效 shader 报告对应实体与路径。 | 0 / 0 |
| TestEditorAgentControl | 从真实编辑器打开、操作相机、修改、保存、重开、运行和停止。分别检查场景纹理与最终合成。Vulkan 另以 CASCADED_RELOAD_ACCEPTANCE=1 验证连续重载、保留观察相机及旧上下文回收。 | 0 / 0 |
| check_shader_editor.py | 每个后端分别验证未安装、编译失败、红色、保留上次成功产物、产物损坏、修复为绿色、有效与无效引用混合、第三方库八个场景，逐一核对持久化数据。 | 0 / 0 |
| run_gpu_regression.py | 两个后端的 quiet 套件各 15 项，记录到的可见窗口和前台激活均为零。 | 0 / 0 |
| run_gpu_regression.py --suite desktop | 两个后端各 18 项，覆盖真实窗口、场景呈现、托管窗口及回调。 | 0 / 0 |

三个示例分别用自己的 Cascaded.Game.csproj 构建。Empty 的 shader 输入为空，TwoPass2D 只有 Fill 与 Composite。检查三个 GameScripts.dll 和 Scripting.Managed.dll，只有 Mesh3D 的程序集含有 SceneRenderer。CoreTests 和 GameInputTests 均以 0 退出。

常规 Debug 构建及显式增加测试工程的 Debug 构建均输出 BUILD SUCCESSFUL。

另以 Vulkan 打开 Empty 工程的常规交互式编辑器。真实窗口运行 50 帧，SceneView 可见且工程绘制次数为零，关闭窗口后进程退出码为 0。
