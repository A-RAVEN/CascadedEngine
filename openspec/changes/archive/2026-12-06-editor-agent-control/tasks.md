# tasks：编辑器 agent 控制面

## 1. 协议与截图（最痛先行）

- [x] 1.1 协议加法：PROTOCOL.md 先改——三命令 `ui-screenshot`/`ui-action`/`ui-query`（字段表：args 扩 `target`/`expression`，响应按 design D2/D4）、错误码 `E_AGENT_DISABLED`+`E_AGENT_MINIMIZED`、门控 `CASCADED_EDITOR_AGENT`（默认关、进环境清理守卫）；镜像 protocol.ts 与 EditorProtocol.cs。验收：**字段表逐字比对**（三侧命令/字段/错误码清单比对记录入证据，不用 grep 计数）；门控关时三命令各回 `E_AGENT_DISABLED`（断言）（evidence/1.1-*.txt）。
- [x] 1.2 `ui-screenshot`（design D2，全 C++ 侧）：IMGUIContext 按需镜像捕获（既有 `Draw(GPUGraph*, ImageHandle captureTarget)` 镜像入口 + captureRT，无请求帧零开销）→ C++ Readback（present 证明同款同步）→ WIC PNG 编码（Test/CefOsrSpike png_wic 先例产品化，定点入证据）→ 落盘 `tmp\agent-shots\`；C# 只回 `{path,width,height}`；`panel:<窗口名>` 裁剪（±1px，waitForSizeNear 同口径）；最小化回 `E_AGENT_MINIMIZED`。验收：PNG 可解码、尺寸==目标矩形；**遮挡态内容自证**（SceneView 绿底 (0,128,0)/红三角 (255,0,0) 采样命中 + 面板区非纯色；红态 `selftest=wrong-src` 判红；最小化用例断言错误码）（evidence/1.2-*.txt/png）。

## 2. 驱动与查询

- [x] 2.1 `ui-action`（design D3）：`select-tab`（UpdateDockingFrame NewFrame 前注入点 + AddMousePosEvent/AddMouseButtonEvent）+ `page-eval`（CefCdpClient 既有链）；无 click-window（对 CEF 面板空操作，design D3）；禁 OS 输入合成（grep 判据：实现文件无 SendInput/mouse_event）。验收：零 OS 输入完成「page-eval 选中资产→select-tab Console→select-tab 切回」序列、每步 ui-query 对账（红态 `selftest=no-inject` 判红）（evidence/2.1-*.txt）。
- [x] 2.2 `ui-query`（design D4）：分组 JSON（tick/cpp/shell/page，各组保留来源命名）。验收：响应 cpp/shell 组与响应 tick 对应读数块同名键一致（红态 `selftest=stale-query` 判红）（evidence/2.2-*.txt）。

## 3. 用例、验收与文档

- [x] 3.1 `TestEditorAgentControl`（独立进程用例，注册 --list/--test/testing.md 独立用例清单三处，不进全量顺序跑）：三命令全断言 + 红态集（门控关/wrong-src/no-inject/stale-query/最小化，红态参数经请求 args `selftest` 字段）。验收：两后端 exit 0、各红态逐一判红（evidence/3.1-*.txt）。
- [x] 3.2 回归：全量两后端与基线一致 + 既有独立用例单列 + CoreTests（evidence/3.2-*.txt）。
- [x] 3.3 截图视觉（主循环，dogfood）：**用 `ui-screenshot` 自产**全编辑器 Unity 布局 + 资产面板特写两张 present 给用户——拍摄时编辑器可被遮挡（零前台零挡桌面）（evidence/3.3-*.png）。
- [x] 3.4 文档：docs/testing.md、CSharpHost/README（门控表加 CASCADED_EDITOR_AGENT + 两错误码）、ROADMAP 阶段 6 本 change 段（归档时）（evidence/3.4-*.txt）。
- [x] 3.5 最终构建：exit 0 且逐字 BUILD SUCCESSFUL；3.1/3.2 复跑一致（evidence/3.5-*.txt）。

## 修订记录

1. 初版（2026-12-05）：依据用户方向「给编辑器加上agent友好的接口，方便你以后做交互验收，以及直接截图给我验收」立项（explore 后出件）；默认值三个：门控 env 开门、截图落盘回路径、一个 change 三命令。
2. 对抗验证一轮修订（两面 8 条，全部处置）：
   - 存在-002/验收-002（blocking）：**C# 绑定面无 Readback**（CA_BIND_SKIP 显式跳过、「读像素只在 C++」）——「Readback 回 C# 编码」不成立；改全 C++ 侧（既有 Draw 镜像入口 + Readback + WIC 编码落盘，C# 只回路径），绑定面零扩展。
   - 存在-003/验收-003（blocking）：端口 18491→**18390**（18491 只是壳测试 env 覆盖）；「约 60 行」删（无出处）；±1px 补先例（waitForSizeNear 同口径）；行号引用全部改逐字引文/符号锚点；PngDecoder 出处更正（source-importers-png-obj 批，非 spike）；E_AGENT_DISABLED 补进 proposal；target=window 四件统一。
   - 存在-003（blocking）：MODIFIED 的路径基准句修复为**单基准**（一律相对内容根，unified-content-resource-model D6）——原 delta 照抄了 asset-browser-v2 的旧双基准措辞，而 PROTOCOL.md 早已单基准；此为 asset-browser-v2 归档时引入的规范回退，本 delta 一并纠正（场景二改「单一口径」）。
   - 验收-001（blocking）：遮挡一致性判据改**内容自证**（特征采样对写死色，壳内容静态无需参考图）——原「两拍对比」对恒错源恒真、且置前参考图撞用户禁令；wrong-src 红态改为对特征断言判红。
   - 验收-002（blocking）：三红态全部请求级参数化（args `selftest` 字段：wrong-src/no-inject/stale-query），落点逐一点名；最小化行为定义（`E_AGENT_MINIMIZED`，存在-004：最小化时 m_Draw=false 捕获 pass 不跑）。
   - 验收-004（blocking）：click-window 删除（对 CEF 面板空操作）；串扰边界文档化（注入不改 OS 键态、PumpInput 读 OS 真值；混合场景未定义）；ui-query 改分组 JSON + 同 tick 对账（三套来源格式不强行同名，「同帧」定义为响应 tick 对应读数块）。
   - 验收-003（blocking）：协议验收从 grep 计数改**字段表逐字比对**；args 形状扩展（target/expression）入协议三侧。
