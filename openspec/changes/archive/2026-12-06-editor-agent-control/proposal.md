# editor-agent-control：编辑器 agent 友好控制面（查询/驱动/截图三命令）

## 为什么

用户 2026-12-05 方向（原话）：「我觉得得开始给编辑器加上agent友好的接口，方便你以后做交互验收，以及直接截图给我验收」。痛点全部有实测案底（2026-12-03～05 三批验收）：

1. **截图难**：GPU 交换链窗口被遮挡拍不到（PrintWindow 实测无效）、无头浏览器只能拍网页层、全编辑器合照必须抢前台（用户三次投诉：挡桌面/置前/看不清）；
2. **驱动难**：SendInput 盲点——DPI 不感知坐标被放大 1.25 倍、页签位置目测估偏、隐形窗口（Edge 预取）吃点击、首击被窗口激活吞掉，每轮验收都要写一次性脚本反复校准；
3. **状态构造难**：把编辑器置于「选中 X/切页签 Y/展开 Z」靠一次性 CDP 脚本，没有声明式通道。

## 做什么

在既有 EditorService 协议（默认端口 18390，命令通道惯例成熟）上加一组 agent 命令，门控 `CASCADED_EDITOR_AGENT=1`（默认关，生产编辑器不被本机任意进程驱动；测试/验收场景显式开；关时三命令回 `E_AGENT_DISABLED`）：

1. **`ui-screenshot`（最痛先行）**：`{target: window|panel:<窗口名>}` → ImGui 绘制数据重放到镜像捕获纹理（**沿用既有先例**：交换链 backbuffer 无 TransferSrc 不可直接 Readback，Main.cpp 呈现证明用「同绘制喂 captureRT 再读回」）→ 读回 → C# 极简 PNG 编码（DeflateStream+CRC，零新依赖）→ 落盘 `tmp\agent-shots\` 回 `{path, width, height}`。**被遮挡/非前台状态下截图与前台一致**是本命令的核心判据。
2. **`ui-action`**：语义操作，两路分发——ImGui 层（`select-tab{window}` 页签点击）走 **io 事件注入**（`AddMousePosEvent/AddMouseButtonEvent`，DPI/焦点/遮挡免疫，不碰 OS 输入）；页面层（`page-eval{expression}`）走既有 CefCdpClient。
3. **`ui-query`**：语义状态聚合查询——窗口矩形/页签选中/面板可见性/节点 ID（C++ 访问器）+ 壳状态（C#）+ 页面 DOM 摘要（CDP）。

## 不做什么

- 不取代 SendInput 真实输入链验收（OS 链——DPI/焦点/激活——仍需少数真实输入用例，两轨并存写进规范）。
- 不做远程访问/鉴权体系（loopback + 门控够用；非本机暴露是另一个话题）。
- 不做 WGC 抓窗工具（镜像捕获已覆盖需求；WGC 留 backlog）。
- 不改既有七条命令语义（纯加法，命令集 7→10）。

## 验收总纲

- **遮挡一致性**（核心）：编辑器被其它窗口完全遮挡时 `ui-screenshot` 的 PNG 与置前状态截图采样一致（同状态两拍对比）——这条过了，「不挡用户桌面」与「可截图」从此兼得。
- **驱动闭环**：仅用 `ui-action`+`ui-query`（零 OS 输入）完成「选中资产→切 Console 页签→切回」序列，读数逐步对账。
- **自证（dogfood）**：用 `ui-screenshot` 拍全编辑器 Unity 布局图 present 给用户——本 change 的验收截图就由新接口自己产出。
- 门控红态：不开 `CASCADED_EDITOR_AGENT` 时三命令显式拒绝（错误码点名）。
