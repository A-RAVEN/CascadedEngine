# 执行记录

基线 c25b247，目标 12-21 00:00（北京时间）。本地证据目录 out/mat/10/。

初审 d2plan 和 d2criteria 指出私有状态、枚举别名、默认构造和生成器自洽的误判风险。已补足说明与独立取证，包括非连续枚举、各轴互异、负例逐个定位、未知/越界错误、旧值与未改字段。纯托管 Instantiate 不证明 ReloadCore，在现有双包原生编辑器流程增设单独冲突，不合并原有模块失败，修复后验证新默认值并回收旧版及两个失败候选。OpenSpec 严格校验通过。

两位前审均支持修订版定稿。以下新增脚本与 --components 由本项实现。

Tools/check_scene_components.py 在 tmp/scene-codecs-0_6vj0ij 生成两个独立包和游戏。codec.log 显示十项 CASC001 行级负例、手写乱序值与独立 JsonDocument 遍历、自定义无参构造、禁反射序列化、枚举名、字段副本与失败保真均通过。生成文件明确绑定直接访问，脚本类型发现仍沿用原有路径。assets.log 的 python -B Tools/check_asset_codecs.py 通过。

.\build.bat --with-tracy --offline-fetch --no-configure --render-fixtures 为 BUILD SUCCESSFUL（build.log）。python -B Tools/check_game_modules.py --backend vulkan --build-dir out/build/x64-relWithDebugInfo --components 通过（host.log），原始工作目录 tmp/game-modules-editor-vulkan-ylor5mk3。先触发模块依赖拒绝，再令版本 3 的 Sampler/BoxCollider 与版本 2 的 Counter/BoxCollider 同 ID。检查诊断双方，重读 A,47,11,13,17,91，修正后 B,57,11,13,17,91。原有五次试玩及模块工厂恢复均通过，旧 A、缺模块候选、B 的存活为 False,False,True，组件冲突候选 False。

d2post 发现显式布局重叠写与内联数组漏字段。新增 FieldOffset、InlineArray 的 CASC001 拒绝及两项单独编译夹具，运行时登记也校验 ID 和版本。codec2.log 第 5、6 行定位两个反例，assets2 通过，build2 为 BUILD SUCCESSFUL。host2 的 tmp/game-modules-editor-vulkan-50r8w4l4 保留五次试玩与 A、冲突、B 证据，后审复核通过。另采纳避免同名类型遮蔽的建议，使用全限定引擎类型，在独立游戏放入三个全局同名类型。

最终 codec3（tmp/scene-codecs-1guo5rxe）和 assets3 通过。build3 为 BUILD SUCCESSFUL。host3（tmp/game-modules-editor-vulkan-2wqitagm）实机 TestEditorAgentControl 用时 62880 ms，保留同一组冲突、修复与回收读数。

后审 d2post 复核三份清单、12 个编译反例和最终 host3 原始证据，支持归档。
