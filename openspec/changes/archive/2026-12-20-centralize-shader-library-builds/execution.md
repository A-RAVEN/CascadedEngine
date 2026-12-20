
# S15 执行记录

基线 bf0ff82，北京时间 16:45 截止。A 指出逆序挂载不能证明构建顺序、无入口及跨根误判、候选隔离和历史挂载条件。B 指出陈旧输出、计数位置、等长重复入口及候选失败无法验证安装回滚。已核对两端 Produce、ShaderLibraryArtifact、ShaderLibraryMount、CMake 和现有测试。按设计 r1 收紧用例，混合无入口先记录实测，避免按推断强制通过。证据放在 out/s15。

r1 A、B 复核通过。原生 python out/s12/regress.py 15 before TestCSharpImporter 双端通过。python -B out/s15/base.py before 对照旧 CLI，logs/before.log 和 before/ 记录 CAResources 的完整 15 模块、双端库和宿主库。与原生文件和清单逐字节相同，Vulkan 357bd3c6304383272af44534fef83f2f2dabd23e5166de8804496d54e74669f5，D3D12 9573ddd2300b673503c2eb3ba58b6e86b8554a4bd7b59640ca72696df4833b57。空目录、纯无入口、混合无入口、语法错误旧命令均为 1 且未覆盖原件，混合无入口必须整组失败。Editor 与 Presentation 实测各 2 和 1 模块。

ShaderBuild 静态库分开 Compile 与 Publish，收集、校验和编译共用公开契约。Vulkan 与 D3D12 将只读结果组装成自己的库，保留旧 DLL/资源管线入口及独立注册，移除无调用的硬编码 Test() 旧编译路径。--reflect 仅需公共层。候选锁和备份以清单为单位，后端准备及读回后整组安装，安装失败逆序撤回。

out/s15/logs/configure-r1.log、ninja-r1.log 显示显式构建两端、ShaderBuildProbe、ShaderLibraryCompiler、ShaderSpirvProbe 及 Editor、Presentation 四套宿主产物。ShaderBuildProbe.exe Test/ShaderParameters/Typed out/s15/probe-<模式>-r1 <模式> 分别以 vulkan、d3d12、both 独立执行，见 probe-*-r1.log。核对实际链接、布局、入口、装载范围、有效宏、正逆序和异根，移开临时源后仍能装配。先有 Vulkan 成功候选，再将第二端来源、宏、目标、布局和入口分别改坏均拒绝。两次真实清单锁均在 installed=3 后失败，确认旧四件/旧两件完全恢复，解锁重试与独立 B 全部相同。

python -B Tools/shader_target_layouts.py --prepare --root out/s15/fixtures 首次借用 vcvars 后 D3D12 固定字节不符，失败日志 fixtures-r1.log。where.exe dxcompiler.dll 在 vcvars 下首选 Windows SDK 1.9.2602.17，原终端首选 Vulkan SDK 1.9.0.5347，文件版本和摘要见 dxc.log。回到改动前采样环境，未更改任何锚，fixtures-normal.log 四组 v2 前缀和 v3 重构全相同。此环境差异需纳入 S17 工具链标识。

python out/s15/regress.py 15 r1 TestCSharpImporter TestShaderLibraryMounts 指定 CASCADED_LAYOUT_FIXTURES=out/s15/fixtures 的绝对路径。results-r1.json 和 detail 双端 4 份通过，含实际 MeshV1/V2/V3。python -B out/s15/base.py r1 比对本轮原生、CLI 及改动前完整文件和宿主库，python -B out/s15/evidence.py r1 核对实际编译记录各 15 次逐项一致、历史挂载和两次失败顺序。见 compare-r1.log、evidence-r1.log。Tools/check_shader_compatibility.py 和 check_nested_resources.py（--invalid out/s12/raw/multi.spirv），均以 --bin out/build/x64-relWithDebugInfo/bin 执行，通过声明冲突、不同矩阵、真实程序变异及保留原件，见 shader_compatibility-r1.log、nested-r1.log。

复审建议区分环境搜索顺序与真实加载证据。补存 logs/dxc-order.log 的两次 where.exe dxcompiler.dll 结果。上述差异为可见的搜索顺序，尚未证明特定进程最终载入的 DLL 是字节差异的唯一原因。验收仍以同基线环境和固定摘要为准。

build.bat --with-tracy --offline-fetch --no-configure 通过，logs/build-r1.log 记录绑定反向检查及整机 BUILD SUCCESSFUL。

交付复审独立核对模块边界、真实产物、两类回滚与构建，支持归档。整机构建完成后另以相同参数复跑三模式探针、原生及历史挂载、CLI 和编译日志对照，见 logs/probe-*-r2.log、results-r2.json、compare-r2.log、evidence-r2.log，均通过。
