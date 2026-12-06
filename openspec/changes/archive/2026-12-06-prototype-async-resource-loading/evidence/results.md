# 异步网格加载原型验收

## 选型结论

本轮资源加载建议沿用 ThreadManager。两种实现都能在同一组引擎 worker 上独立于帧循环完成加载，调用者可显式决定消费位置。对这一条读文件、解码、交付的链路，基线直接检查协作停止并交付结果，接入成本更低。可以先用该完成语义设计 C# 接口。出现多资源依赖汇合、跨执行器组合或成组取消的实际用例时，再评估 stdexec 的组合收益。

| 项目 | ThreadManager 基线 | stdexec 候选 |
| --- | --- | --- |
| 调度与线程 | 读取队列由两个 worker 共享。定向消费有两个各含一个 worker 的队列 | 在相同队列上增加 Schedule sender，零新增线程 |
| 读取与解码 | 顺序调用，异常映射为带阶段与路径的错误 | then 组合读取和解码，upon_error 将错误映射到同一观察者 |
| 协作取消 | 在读取前、读取后及解码后检查令牌 | 入队适配器与 WhileRunning 将令牌映射为 set_stopped，经 upon_stopped 传递给观察者 |
| 寿命与关停 | 闭包拥有输入，工作队列在宿主关停时 join | detached operation 管理 sender 状态，同样必须等引擎队列收尾 |
| 场景写入 | 两者共用局部网格槽的互斥和弱引用 | sender 完成通道并未替代这部分数据同步 |
| 构建 | 既有引擎工具链和库 | 另需固定头文件版本及目标私有的 MSVC 编译选项 |

原型运行在 Windows、VS 2022 MSVC 14.44.35207、C++20 Debug。候选为 NVIDIA stdexec v0.11.0，提交 `fc5937a544db908edbde37c9aa67b8d308e6a788`。本实验比较接入成本与行为；没有测量吞吐量、帧耗时、C# 调度或 GPU 上传。

## 运行记录

- 现有 Vulkan `TestCSharpAssets` 单例通过。夹具取自托管序列化的 116 字节 CAMH 三角形；同步 `AssetDatabase.Load` 读回 3 个顶点、3 个索引、72 字节顶点数据和 12 字节索引数据。样本 SHA-256 为 `54ec195b9be2805f7fc429463dd5533356d4504a15622f61199e792a32cf93a7`。
- 两个后端各运行 12 个独立进程。每个进程使用同一组样本和闸门并正常退出，单个进程的外部限时为 15 秒。线程 ID 以下列首次运行的实测值为例。

| 用例 | ThreadManager | stdexec |
| --- | --- | --- |
| 有效文件，无帧推进 | 调用 36364，读取和解码 23516，内容逐字节通过 | 调用 69912，读取和解码 66008，内容逐字节通过 |
| 指定消费位置 | worker 1 为 23516，worker 2 为 57544 | worker 1 为 55160，worker 2 为 66008 |
| 缺失文件 | Read，missing.mesh，cannot open mesh file | 同一阶段、路径和原因 |
| 有效头部、截短一个载荷字节 | Decode，truncated.mesh，长度不符；已有网格可读 | 同一阶段、路径和原因；已有网格可读 |
| 场景拥有的请求在读取中关闭 | stopped 一次、解码次数 0、操作持有的观察者引用已释放 | 相同 |
| 独立加载成功、场景先于消费关闭 | 消费 stopped，写入 0 次，独立网格可读 | 相同 |
| 消费先于关闭 | 消费成功，写入 1 次，独立网格可读 | 相同 |

每个后端的 12 轮中，读取与解码有 9 轮由 worker 1 完成、3 轮由 worker 2 完成。这个分布仅验证了实际执行位置。

修改临时副本的同步对照数据，将一处顶点字节由 BE 改为 BF，保留输入 CAMH。两个可执行文件均以退出码 1 报告 `FAIL managed mesh mismatch`。既有 `Tools/check_task_scheduler.py` 的 11 个 CPU 用例全部通过。

## 复跑

从仓库根目录运行。常规 CPU 验收直接使用已检入的夹具。需要重新生成时，先完成已有引擎构建，再执行以下命令。

```powershell
python Test/AsyncMesh/generate_fixture.py
```

首次准备候选依赖及运行对照：

```powershell
git clone --depth 1 --branch v0.11.0 https://github.com/NVIDIA/stdexec.git out/stdexec-mesh
$env:CASCADED_MESH_STDEXEC_SOURCE = (Resolve-Path out/stdexec-mesh).Path
.\build.bat --config Debug --configure --offline-fetch AsyncMeshStdexecTests
.\build.bat --config Debug --no-configure AsyncMeshTests
python Test/AsyncMesh/check.py --repeat 12
python Tools/check_task_scheduler.py
Remove-Item Env:CASCADED_MESH_STDEXEC_SOURCE
.\build.bat --config Debug --configure --offline-fetch
```

默认配置仅登记基线目标。候选显式启用时才检查本地 Git 版本，候选目标用 EXCLUDE_FROM_ALL 排除在常规全量构建外。

清除候选环境变量并离线重新配置后，已核对 Ninja 构建图仅含 AsyncMeshTests。最终全量 Debug 构建返回 0，输出 BUILD SUCCESSFUL。
