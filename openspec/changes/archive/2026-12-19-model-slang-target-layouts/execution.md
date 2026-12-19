# S6 实施检查点

基线 f245054，当前 PC，时区 UTC+8。首项实施目标时间为 2026-12-19 18:45。远端已核对。仅记录 S6，后续按 S7、S8、S8.5、S9、S10、S11、S12、S13 顺序逐项复审。运行文件位于 out/s6，归档前保留可复查摘要与证据。

两位独立审查员已复核并通过 r1，随后开始采集。dumpbin 确认 ShaderCompilerSlang.dll 依赖 slang-compiler.dll，SDK 与运行目录该 DLL 摘要一致。基线见 out/s6/baseline.log，独立探针原始数据见 out/s6/logs。七例十四次反射成功。multi、mixed 的 Vulkan 静态校验失败符合已有范围限制，未将其计为运行时通过。

## 前审与判据 r1

输入审查员先独立阅读八份源码。对称求和不能识别交换，常量下标不能证明任意访问，矩阵装饰和源主序可能不同。验收审查员核对 SDK、真实导入、旧库、摘要、负例与报告，指出共用构造会造成同错、只改载荷会止于摘要校验。采纳两份意见，执行前按以下判据复核。

1. 在修改写入器前固定 f245054、Slang 2026.24.2、glsl_450 直出 SPIR-V 与 sm_6_3 DXIL、标准调试、无优化、行主序、PreserveParameters=0。保存输入和 SDK 摘要。分别从 CAResources 的完整 15 模块、Mesh3D 产出双端 v2 及清单。保留此前 SDK 的固定摘要，不能把 SDK 差异归于格式。使用现有 shader-editor 的真实双端 v1 ExamplePackage，库目录与同级清单配套。旧库通过正式挂载和公开查询核对 v1 两个缓冲且键未知、v2 键匹配及错误键拒绝、缺少新描述需重导入。
2. 六例和 Boundary 保留独立根与同名隔离。用独立 Slang SDK 探针（out/slang-audit/new/probe.cpp）从本次输入重取链接反射并反汇编。保留旧 JSON 和 LayoutProbe 校验。导出与独立解析的实际库各自核对下列锚点，不能仅比较两份共用实现的结果。multi、mixed 在两目标检查原始反射和维度映射，不以 v2 能否导入或其 GPU 行为判分，不发布已知无效的 Vulkan 程序。
3. data 的 SPIR-V 两容器、DXIL 结构化、DXIL 常量依次为大小/步长 416/416、200/200、260/272，nodes 步长 128、64、80，nodes[2].leaves[1].b 偏移 336、156、212，basis 逻辑行距 16、12、16。以产物寻址和实际布局为证，不能把 SPIR-V ColMajor 直接当作 Slang 列主序。Boundary 三条 scale 分别在父+16、独立+0、子+0。Vulkan 为 set 0 的 0/1/2、3/4/5 和 set 1 的 0/1/2。DXIL 为 space 0 的 b0/t0/s0、b1/t1/s1 和 space 1 的 b0/t0/s0。cb 覆盖三段。resources 的三个纹理与三个采样器分别成范围，single 含值、四纹理、一采样器。区分 flat[12]、multi[3][4] 和 mixed 祖先 3 × 内层 4，核对邻接资源与 mixed.end 的 112/100。
4. 独立解析 v3 边界、全量新增描述并重算清单。对相同 SDK、相同输入的旧四表及程序字节与 v2 逐字节比较。新增记录不完整、相同位置矛盾和损坏时重算摘要以到达结构校验。通过正式模块接口验证，禁止跨模块直接读取私有对象。新摘要须有独立重建和布局核验支持，不能从待验宿主抄录。
5. 覆盖兼容重排、FieldDrift 同名不同模块、同位置矛盾、已知 A / 未知 / 已知 B 冲突、失败不覆盖库或清单。字段调序是逻辑变化。跨变体主序差异允许保存，旧代码用于错误布局必须拒绝。两个后端串行执行 TestCSharpImporter，独立报告均须退出 0、指定单项 pass、七反例和后续重扫结束日志。同步核对挂载测试版本与历史读取，运行两份离线回归及 build.bat。

## 数据来源与复跑

- 本轮编译器基线为 f245054。旧 SDK 2025.10 的完整工程 v2 固定摘要为 Vulkan `b4e9423c8704fa454d31aec7d0251c14d4894e3b1a8f6a7a2f43274bb1f29329`、D3D12 `44c2c2654b08522638cd565f290b57f202ad7837a583685437eeaf2f27ce2a56`。升级后先用 v2 写入器固定完整 15 模块和 Mesh3D 2 模块产物，再捕获反射并独立编码新增段。核对同一 SDK 下程序与四表未变。基线含编译器调试路径，完整字节对拍沿用本次工程根 `E:\Projects\CascadedEngine`。布局描述不含本机绝对路径。
- `Test/ShaderParameters/Legacy` 中 v1 来自历史 `tmp/shader-editor-vulkan-33ntckno/ExamplePackage` 与 `tmp/shader-editor-d3d12-2n9089e8/ExamplePackage`。v2 与 v2mesh 为本次写入器升级前生成。各目录保留原库与同级清单，摘要固定在独立的 Python 检查器中。S13 使用 `--legacy-dir Test/ShaderParameters/Legacy/v1/assets --v2-dir Test/ShaderParameters/Legacy/v2mesh/assets`。
- v3 在旧四表与程序后追加模块描述，随后写入该段字节数（小端 uint64，不含结尾的 16 字节）和 ASCII `CALT0001`。布局段与旧表各自使用 uint64 模块数。资产模块只在旧表范围提取源键，并核对两侧模块数。挂载与发布则完整解码和验证结构。
- 独立探针分别用 `spirv-dis`、`spirv-val --target-env vulkan1.3` 与 `dxc -dumpbin` 检查。multi 与 mixed 的 Vulkan 产物均报 UniformConstant 04655。两例只验双端原始反射，不作为能发布或运行的证据，修复归 S12。

在仓库根依次运行，Windows 上构建期间不能并发启动同一输出目录的编译器。

```powershell
./build.bat --with-tracy --offline-fetch --no-configure --render-fixtures
$bin = "out/build/x64-relWithDebugInfo/bin"
python -B Tools/shader_target_layouts.py --prepare
$env:CASCADED_LAYOUT_FIXTURES = (Resolve-Path out/s6).Path
foreach ($test in 'TestShaderLibraryMounts','TestCSharpImporter') {
    foreach ($api in 'vulkan','d3d12') {
        & "$bin/GPUBackendTester.exe" --backend $api --test $test --headless 10 --report "out/s6/$test-$api.json"
        Copy-Item "test_output/$test.log" "out/s6/$test-$api.log"
    }
}
foreach ($api in 'vulkan','d3d12') {
    python -B Tools/check_shader_editor.py --backend $api --bin $bin --legacy-dir out/s6/v1/assets --v2-dir out/s6/v2mesh/assets
}
python -B Tools/check_shader_compatibility.py
python -B Tools/check_shader_layouts.py
python -B Tools/check_shader_parameters.py
python -B Tools/check_project_shader_parameters.py
```

## 首次失败与修复

- r1 构建与离线回归同时占用编译器，Windows 报 LNK1168 和加载错误 32。改用串行执行。r3 补入口阶段检查后缺少枚举声明，补上 Common.h 直接依赖。
- r4 双端编辑器 red 在 40 秒内没有资产树条目。原始读数为“内容根不可用”。库头声明两个文件，分别从 34322、44029 字节处开始的扩展段又贡献两个带后缀的路径，旧扫描按四条报错。将源表读取移到托管资产层，按公开格式限制范围，保留数量校验、超时与像素断言。
- 独立实现复审核对了运行记录与两端实际库。按意见修订公开结构表覆盖范围，补按值嵌套同名异构反例，验证缺失的公开布局、冲突字节坐标、矩阵向量重叠、字段范围重叠和描述符槽位冲突。每次损坏重新计算摘要，防止只走校验和失败路径。
- r6 复审指出一个描述符可能被多段重复引用，另一个无人引用。r7 加入去重和集合比对。验收复核还发现父描述符单独移到空闲槽、子对象相对索引单独变化会产生矛盾。r8 新增字段投影交叉检查和对应的两例重签名测试。子对象分支核对相对索引，未穷举空间号和多处协调篡改。
- r6、r7 的真实 v2 正向绘制与独立错键单测不足以证明 v2 错键整链行为。按验收审查意见，r8 另用两目标列主序反射生成并编译独立 Mesh3D 游戏程序集，装载相同的真实 v2 行主序库。核对两个键、诊断、停止错误绘制和 RT/UI 黑帧。

## 最终验证 r8

使用前述命令及同一构建目录，完整构建成功。全部命令退出 0。原始构建、离线、挂载、导入、编辑器串行运行记录在 out/s6/logs 的 r8 文件，编辑器逐项原件在 tmp/shader-editor-vulkan-0thiv2vy 与 tmp/shader-editor-d3d12-viaxb_ki。归档保留以下可独立核对的摘录。

| 证据 | 结果 |
|---|---|
| evidence/baseline.txt、linked-probe.txt、matrix-addressing.txt | SDK 与运行时摘要一致。14 份独立链接反射和矩阵寻址依据。SPIR-V 的 MatrixStride 为 16，DXIL 结构化缓冲中第二向量地址增加 12，常量缓冲中相邻向量用不同的 16 字节寄存器。 |
| evidence/offline.txt | 4 份完整库重建一致。5 个离线脚本通过。五个样例逐目标比对导出和实际库，另两例只验反射。已知、未知、已知三方冲突及公开嵌套结构冲突均保留原产物。 |
| evidence/gpu.txt | 两端分别通过挂载与导入单项。每端拒绝 13 份重算摘要的坏库，保留旧库。导入器原七项与 v2 版本反例通过，完成第二次扫描、回读和释放。 |
| evidence/editor-before.txt、editor-after.txt | 保留 r4 失败读数与 r8 双端各 13 项结果。v2 绿帧，错键、主序漂移、v1 均拒绝错误绘制。 |
| 网页手册 | 双端按示例导出 Mesh3D，objectData 的 elementStride 均为 80。复查只新增网页间链接。 |

独立实现与验收审查员分别复核了 r8 的代码和证据，均支持按 S6 范围归档。未发现验收降级或新增跨模块私有访问。

本次不验证 S7 以后的运行时寻址、同进程双实例、完整嵌套绑定和新版 C++/C# 生成接口。S6 的不同布局已经分开保存。旧按名查询无法唯一确定物理变体时不再提供可误用的首个布局键。
