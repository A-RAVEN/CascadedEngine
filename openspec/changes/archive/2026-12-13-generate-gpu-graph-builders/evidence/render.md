# C++ 与生成的 C# 图录制对照

2026-12-13，Windows x64 Debug。Vulkan、D3D12 各运行一次独立原生基准和一次 C++ / C# 同进程对照，四份 `TestGeneratedGraph` 报告全部通过，退出码均为 0。两个后端各自读回三张 64 × 64 RGBA8 图，每张的 16,384 字节在 C++ 与 C# 之间完全一致。

## 复跑

在仓库根目录运行，构建会同时产出测试程序和独立的 GraphBuilders 游戏程序集。

```powershell
.\build.bat --config Debug --render-fixtures
python -X utf8 Tools/check_generated_graph.py --native-only
python -X utf8 Tools/check_generated_graph.py
```

可加 `--backend vulkan` 或 `--backend d3d12` 单独定位。默认输出在 `tmp/graph-c-results`，文件名前缀为 `native-` 或 `combined-`，后接后端名。`.json` 保存运行状态，`.log` 保存标准输出及测试日志。脚本默认要求托管对照成功标记 `verified snapshot and three byte-identical images`，避免只跑了原生基准也误判通过。

## 核对内容

- 双三角形图先上传两组顶点，再录制一个光栅 Pass、一个 Batch、两个 Draw。蓝色清屏一次，左侧 (16,32) 为红、右侧 (48,32) 为绿，中间 (32,32) 和背景 (2,2) 为蓝。记录检查覆盖两个缓冲的名字、布局、上传顺序和大小、清屏及存储配置、绘制参数。
- 扩展图先上传索引，再由计算着色器通过参数块写出四个顶点。C# 已在执行前释放参数包装对象。一个光栅 Pass 包含两批索引绘制，起始索引分别为 1 和 4。两个颜色附件的 (22,32) 与 (42,32) 分别应为红色和绿色，背景分别为蓝和黑。检查 D32 深度附件的绑定、尺寸、格式与清值，默认深度测试关闭，未验证遮挡。
- 第三张图只检查记录。首次追加 Draw 后改绑顶点缓冲并改用索引绘制，追加 Batch 后继续修改它。图内仍为一批两次绘制，首个 Draw 保留原缓冲，第二个保留索引缓冲 4 字节偏移、起始索引 1、顶点偏移 2、实例数 2 和首实例 3。失效缓冲和截断数据必须报错且已有 Pass 索引保持不变。

| 读回内容 | Vulkan 与 D3D12 均得到的 rgba_hash |
| --- | ---: |
| 双三角形 | 14061280222994987139 |
| 扩展图附件 0 | 15508103095635496795 |
| 扩展图附件 1 | 6562281195290104066 |

## 单次 GPU 等待观测

以下为同进程对照日志中 `ExecuteGraph` 返回后调用 `WaitIdle` 的墙钟耗时，单位为微秒。计时不含录制、提交和读回。先执行 C++ 再执行 C#，缓存和调度条件不同，单次等待值仅用来分离 GPU 等待与 CPU 录制成本。

| 后端 | C++ 双三角形 | C# 双三角形 | C++ 扩展 | C# 扩展 |
| --- | ---: | ---: | ---: | ---: |
| Vulkan | 225.8 | 232.8 | 247.1 | 281.0 |
| D3D12 | 5.7 | 105.2 | 54.7 | 5.1 |

## 失败定位

结构不符时搜索 `Generated graph:` 后的具体字段。像素不符时查看录制来源、附件号、采样坐标和实际 RGBA。托管失败先看 `Generated graph fixture Tick failed` 及异常信息，确认使用的是构建目录内的 `render-fixtures/GraphBuilders/GameScripts.dll`。本次未发现 VUID、Validation Error 或 D3D12 ERROR。Vulkan 加载器提示去重本机的 `VK_LAYER_EOS_Overlay`，不影响验证结果。
