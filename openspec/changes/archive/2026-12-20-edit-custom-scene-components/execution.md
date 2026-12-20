# 执行记录

基线 cff979a，目标 12-21 02:00（北京时间）。本地证据目录 out/mat/12/。

d4plan、d4criteria 独立前审。采纳公开场景操作、通用按 Enter 提交输入、同值语义、代际身份、工程和包合计五类、同名字段和双实体、草稿跨目标、补恢复后失败顺序与脚本三个不同值，修订 design 与 tasks。既有 TestEditorAgentControl、面板截图、GameInputTests 友元、两组无管线夹具可在本机使用。区分登记表缺失、版本差异和同版本载荷非法。控件不要求作者手写面板。

两位复核同意定稿，严格校验通过。已核对 CodeGen 字符串返回的取长与复制会分两次调用。采用一次绘制的布尔提交和无副作用的文本读取，避免同帧重复绘制。

IImGui 追加 InputTextOnEnter、AcceptedText，方法锁只增加 136、144、152。首次审计漏改旧汇总 179，补至 181 后 Tools/CodeGen/check_bindable_audit.py 通过（audit2）。build.bat --update-methods 及 --with-tracy --offline-fetch --no-configure --render-fixtures 通过（methods、bindings 和 build1）。已实现按类型判等、按版本隔离输入及文档组件增删改。托管 GameInputTests 在 input.log 验证精确整数、同值、版本拒绝与原子性。

首轮真实测试 python -B Tools/check_game_modules.py --backend vulkan --build-dir out/build/x64-relWithDebugInfo --component-inspector 通过（host1，tmp/game-modules-editor-vulkan-87pyp0jc）。查看缺包和版本不符、912 草稿、整数错误、向量错误、重开截图与三个场景快照。原位置测试 GPUBackendTester --test TestEditorAgentControl --backend vulkan --headless 10 --report report.json 通过，见 position。Tools/check_project_viewports.py 同参数跑 empty、empty WebView、2d 通过，报告保留在 views 下。

同样的 headless 参数下 TestImGuiBinding 首次在 E_IMGUI_ORACLE_POS 失败，期望按钮右沿 115 实得 106，复选框期望 130 实得 121。原测试查得 simhei.ttf，实际日志是 msyh.ttc。核对校准提交 1b16b27c 的首选黑体及 da555fae 对编辑器字体优先级的更改。将测试预检查所得字体显式传给现有字体门控，保留原生独立 oracle、目标坐标、±2px 及所有交互断言。未修改产品字体。增加试玩时原文档的组件值只读展示，并以各字段类型化相等替代规范化字节判等。input2 包含正负零反例并通过。

build2 成功，imgui2 读到 simhei.ttf，按钮和复选框右沿分别为 115 和 130。Tools/check_scene_components.py 复跑通过（generator）。

host2（tmp/game-modules-editor-vulkan-cas0arpe）116078 ms 通过。project/test_output 下保留 defaults、edited、removed 三份场景和 component-*.png；脚本日志中组件由 8 未保存改成 16777217，试玩读 16777217 后写 -64，同一实体的包 Layer 仍为 84。读回场景及另一个 UUID 全字段对照通过。缺包恢复后可改，拒绝下一候选后重新编辑和试玩读 87。主审截图确认试玩时显示的是文档的只读值，输入草稿和错误可见。实际操作走窗口事件和现有截图接口，未使用物理点击或外部设备。

d4post 复审四项意见均核实采纳。原 clickRow 和试玩按钮沿用 ImGui 私有窗口结构，改由 IMGUIContext.GetWindowRect 与公开样式定位，覆盖同一测试内所有 Inspector 坐标。展开和移除增加独立标识，移除在字段下单独一行。新增 component-preserved 读取失败回退后内存的 86，随后才改 87，并为第二次失败候选使用单独的回收请求。

最终复跑 build4、position4、host4、views4、imgui4 均通过。host4 在 tmp/game-modules-editor-vulkan-brmz2ikf（110588 ms），project/test_output 下 17 张 component-*.png 和三份 .scene。主审确认 component-rejected 显示 86，脚本日志先读 86 后读 87，切换公开矩形后移除操作、字幕、只读值及原始位置操作均正常，第二候选确实回收。原始失败保留在 imgui。

d4post 复核四处修订及最终操作证据，同意归档。主审补核 views4 的三份报告及 imgui4 报告均 pass。
