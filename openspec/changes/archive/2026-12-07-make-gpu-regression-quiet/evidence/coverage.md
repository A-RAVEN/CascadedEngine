# 双后端覆盖对照

下表每一行均适用于 Vulkan 和 D3D12。前 22 个名称来自归档网格 change 的常规回归。显式桌面套件保留涉及呈现或窗口绑定的原断言，旧的无套件入口继续保留原序列。

| 用例 | 日常 quiet | 显式 desktop |
| --- | --- | --- |
| TestSimpleTriangle | 顶点流与三角形 | 原窗口绘制及宿主窗口绑定 |
| TestTriangleWithConstantColor | 常量参数、深度附件 | 原交换链路径 |
| TestTriangleWithStructuredBufferColor | 结构化缓冲着色 | 原交换链路径 |
| TestTriangleWithImageBuffer | 纹理采样 | 原交换链路径 |
| TestDoublePass | 中间纹理与第二个 pass | 原交换链路径 |
| TestComputeBuffer | compute 写入后绘制 | 原交换链路径 |
| TestReadback | 离屏读回、多 mip 拒绝 | 呈现与离屏组合 |
| TestIMGUI | | 窗口内 ImGui 绘制 |
| TestScriptHost | 跨界 Tick 状态 | 旧序列中验证已绑定窗口的宿主 |
| TestCSharpWindow | | 建窗、关闭、尺寸、句柄 |
| TestCSharpTriangle | | 原生图上的窗口、呈现与像素 |
| TestGPUTiming | | 窗口图的 GPU 时间查询 |
| TestCSharpConstantColor | | 参数、呈现、精确像素 |
| TestCSharpStructuredBuffer | | 缓冲、呈现、精确像素 |
| TestCSharpTextureSampling | | 采样、呈现、精确像素 |
| TestEditorWindowPanel | | 真 backbuffer、尺寸变化、面板输入 |
| TestIOErrorChannel | 批 I/O 错误通道 | |
| TestCSharpScene | 共享路径另有下行网格覆盖 | 窗口场景生命周期、双 pass、呈现与读回 |
| TestCSharpResourceFactory | 资源工厂回调、生命周期 | |
| TestCSharpImporter | 导入器回调与落盘 | |
| TestCSharpAssets | 注册、索引绘制与读回 | |
| TestCSharpWindowCallbacks | | 原生窗口回调及关闭宿主 |
| TestReferencedSceneMeshes（原独立用例） | 独立宿主，场景重开、双实例五点取样、坏资源恢复 | 原按名观察入口保留 |

桌面常规用例保持原顺序，关闭托管宿主的回调测试最后执行。既有独立编辑器探针继续通过按名入口运行。
