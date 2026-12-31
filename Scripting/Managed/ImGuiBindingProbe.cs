using System;
using System.Globalization;
using System.IO;
using System.Text;
using Scripting.Generated.Bindings.ImguiDisplay;

namespace Scripting.Managed
{
    /// <summary>
    /// IImGui 绑定探针（imgui-editor-framework 2.1 / design D4）。
    ///
    /// 它只在设了读数文件环境变量时做事（默认零行为）：每个 <see cref="Host.Tick"/> 里经**生成的托管表面**
    /// 调 `IImGui.Begin / Button / Checkbox / End` 画一个窗口，并把返回值写进读数文件；C++ 侧
    /// `TestImGuiBinding` 在帧循环里逐帧读同一份文件做断言（跨边界只有 Tick 的 int 回值，装不下这些读数）。
    ///
    /// 两个环境变量：
    ///   * `CASCADED_IMGUI_BINDING_READINGS` = 读数文件路径（不设 = 探针完全不执行）；
    ///   * `CASCADED_IMGUI_BINDING_ITEM` = 本帧画哪一项：`button`（只画按钮）/ `checkbox`（只画复选框）/
    ///     其它（两项都画，给截图用）。测试逐帧切换它，好让"被测的那一项"总是本帧最后画的 item ——
    ///     C++ 侧用 `ImGui::GetItemRectMin/Max` 取矩形（独立 oracle，不经过绑定）。
    ///
    /// 标签是**写死值**（与 C++ 测试、2.2 截图核对用的值逐字一致）：窗口标题「绑定测试窗」、
    /// 按钮「点击我」、复选框「勾选我」。改这里必须同时改 `TestImGuiBinding` 与截图判据。
    /// </summary>
    internal static unsafe class ImGuiBindingProbe
    {
        internal const string ReadingsVariable = "CASCADED_IMGUI_BINDING_READINGS";
        internal const string ItemVariable = "CASCADED_IMGUI_BINDING_ITEM";
        // 分相：`full`（默认：Begin + 画 + End 一次做完）/ `layout`（只 Begin + 画，**不 End**，
        // 让 C++ 在窗口还开着时用 ImGui::GetItemRectMin/Max 读矩形）/ `end`（下一半 Tick 只调 End）。
        internal const string PhaseVariable = "CASCADED_IMGUI_BINDING_PHASE";

        internal const string WindowTitle = "绑定测试窗";
        internal const string ButtonLabel = "点击我";
        internal const string CheckboxLabel = "勾选我";
        internal const string TextContent = "绑定测试文本";

        // Pure modifier bitmask has only Ctrl(1) | Shift(2) | Alt(4) defined; anything else is an FFI boundary defect.
        internal static bool IsKeyModifiersInRange(uint value) => value <= 7u;

        private static IImGui s_imgui;
        private static bool s_bindFailed;
        private static string s_bindError = string.Empty;
        private static ulong s_instance;
        private static int s_tick;
        private static bool s_checkboxValue;
        private static bool s_windowOpen;

        /// <summary>宿主每帧调用一次；读数文件没设时立即返回（生产路径零行为）。</summary>
        internal static void Tick(EngineApiMirror* api)
        {
            string path = Environment.GetEnvironmentVariable(ReadingsVariable);
            if (string.IsNullOrEmpty(path))
            {
                return;
            }
            ++s_tick;
            if (s_imgui == null && !s_bindFailed)
            {
                Bind(api);
            }

            string phase = Environment.GetEnvironmentVariable(PhaseVariable) ?? "full";
            if (s_imgui != null && phase == "end")
            {
                // 分相的收尾一半：只把 layout 相留下的窗口关掉。不重写读数文件 —— 前半那一帧的读数
                // 才是 C++ 要读的（含 Button/Checkbox 返回值）。
                if (s_windowOpen)
                {
                    s_imgui.End();
                    s_windowOpen = false;
                }
                return;
            }

            string line;
            if (s_imgui == null)
            {
                line = $"tick={s_tick} bound=0 begin=0 button=0 checkbox=0 checkboxValue={(s_checkboxValue ? 1 : 0)}" +
                       $" instance=0 keyModifiers=0 keyModifiersValid=1 error={Sanitize(s_bindError)}";
            }
            else
            {
                uint keyModifiers = s_imgui.KeyModifiers();
                bool keyModifiersValid = IsKeyModifiersInRange(keyModifiers);
                string item = Environment.GetEnvironmentVariable(ItemVariable) ?? string.Empty;
                bool begin = s_imgui.Begin(WindowTitle, 0);
                bool button = false;
                bool checkbox = false;
                string dragExtra = string.Empty;
                if (begin)
                {
                    if (item == "button")
                    {
                        button = s_imgui.Button(ButtonLabel);
                    }
                    else if (item == "checkbox")
                    {
                        s_checkboxValue = s_imgui.Checkbox(CheckboxLabel, s_checkboxValue);
                        checkbox = s_checkboxValue;
                    }
                    else if (item == "dragdrop" || item == "dragdrop_empty")
                    {
                        bool isEmpty = item == "dragdrop_empty";
                        string payload = isEmpty ? string.Empty : "中文载荷_UTF8";
                        bool invalidRejected = true;
                        s_imgui.Button("拖拽源##DragSrc");
                        var srcRect = s_imgui.LastItemRect();
                        if (s_imgui.BeginDragDropTextSource(string.Empty, "x", "x")) invalidRejected = false;
                        if (s_imgui.BeginDragDropTextSource("_INTERNAL", "x", "x")) invalidRejected = false;
                        if (s_imgui.BeginDragDropTextSource(new string('A', 32), "x", "x")) invalidRejected = false;
                        if (s_imgui.BeginDragDropTextSource("AB\0CD", "x", "x")) invalidRejected = false;
                        bool srcActive = s_imgui.BeginDragDropTextSource("CASCADED_PROBE", payload, "预览");

                        s_imgui.Indent(0.0f);
                        s_imgui.Indent(float.NaN);
                        s_imgui.Indent(12.0f);
                        s_imgui.Button("投放目标##DragDst");
                        var dstRect = s_imgui.LastItemRect();
                        if (s_imgui.AcceptDragDropTextTarget(string.Empty)) invalidRejected = false;
                        if (s_imgui.AcceptDragDropTextTarget("_INTERNAL")) invalidRejected = false;
                        if (s_imgui.AcceptDragDropTextTarget(new string('B', 32))) invalidRejected = false;
                        if (s_imgui.AcceptDragDropTextTarget("EF\0GH")) invalidRejected = false;
                        bool delivered = s_imgui.AcceptDragDropTextTarget("CASCADED_PROBE");
                        string accepted = delivered ? s_imgui.AcceptedText() : string.Empty;
                        s_imgui.Unindent(12.0f);
                        s_imgui.Unindent(0.0f);
                        s_imgui.Unindent(float.NaN);

                        dragExtra = string.Format(
                            CultureInfo.InvariantCulture,
                            " dragSourceActive={0} dragDelivered={1} dragInvalidRejected={2} dragAccepted={3}" +
                            " srcMinX={4:F2} srcMinY={5:F2} srcMaxX={6:F2} srcMaxY={7:F2}" +
                            " dstMinX={8:F2} dstMinY={9:F2} dstMaxX={10:F2} dstMaxY={11:F2}",
                            srcActive ? 1 : 0,
                            delivered ? 1 : 0,
                            invalidRejected ? 1 : 0,
                            Sanitize(accepted),
                            srcRect.x, srcRect.y, srcRect.x + srcRect.width, srcRect.y + srcRect.height,
                            dstRect.x, dstRect.y, dstRect.x + dstRect.width, dstRect.y + dstRect.height);
                    }
                    else
                    {
                        // 两项都画的截图模式（2.2）：Button 必须是窗口内容的第一项 —— 截图核对要求
                        // Button 的矩形与 2.1 的写死期望（相对客户区 (68,87) 起）一致；Checkbox 紧随其后，
                        // Text 放最后当说明行。交互/测量帧永远走上面两个单一项模式。
                        button = s_imgui.Button(ButtonLabel);
                        s_checkboxValue = s_imgui.Checkbox(CheckboxLabel, s_checkboxValue);
                        checkbox = s_checkboxValue;
                        s_imgui.Text(TextContent);
                    }
                }
                if (phase == "layout")
                {
                    // 窗口故意留着不 End：C++ 在本次 Tick 返回后立刻读 GetItemRectMin/Max，
                    // 再由下一半 Tick（phase=end）调 End。一个 ImGui 帧里把它补平。
                    s_windowOpen = true;
                }
                else
                {
                    s_imgui.End();
                }
                line = $"tick={s_tick} bound=1 begin={(begin ? 1 : 0)} button={(button ? 1 : 0)}" +
                       $" checkbox={(checkbox ? 1 : 0)} checkboxValue={(s_checkboxValue ? 1 : 0)}" +
                       $" instance={(long)s_instance:X} keyModifiers={keyModifiers} keyModifiersValid={(keyModifiersValid ? 1 : 0)} item={item}{dragExtra}";
            }

            try
            {
                // 每帧整份重写：C++ 侧总是在一帧收尾之后读，看到的就是这一帧的读数。
                File.WriteAllText(path, line + "\n", new UTF8Encoding(false));
            }
            catch (Exception)
            {
                // 读数文件写不进去不影响引擎行为；C++ 侧读不到会自己报"没有读数"。
            }
        }

        /// <summary>
        /// 经 `get_interface_api` 取表 + 取实例（**不**走 GetInterfaceInstance 直取）：这正是验收要测的
        /// 那条路径 —— 缺 `kBindingPolicies` 行时返回 0，缺默认实例时同样返回 0。
        /// </summary>
        private static void Bind(EngineApiMirror* api)
        {
            if (api == null)
            {
                s_bindFailed = true;
                s_bindError = "引擎函数表还没绑定（Boot 未完成）";
                return;
            }
            uint interfaceId = EngineApiBindings.ImguiDisplay__ImGuiInterfaceId;
            uint tableSize = api->GetInterfaceApi(interfaceId, null, EngineApiBindings.TableVersion, 0, null, null);
            if (tableSize == 0)
            {
                s_bindFailed = true;
                s_bindError = $"get_interface_api 返回 0（编号 {interfaceId}：kBindingPolicies 缺行或默认实例未登记）";
                return;
            }
            byte* table = stackalloc byte[(int)tableSize];
            void* instance = null;
            uint written = api->GetInterfaceApi(interfaceId, null, EngineApiBindings.TableVersion, tableSize, table,
                &instance);
            if (written != tableSize || instance == null)
            {
                s_bindFailed = true;
                s_bindError = $"取表失败：写入 {written} / {tableSize} 字节，实例 {(long)instance}";
                return;
            }
            IImGuiBindings.Bind(table);
            s_instance = (ulong)instance;
            s_imgui = new IImGui(new IImGuiLease { Self = instance });
        }

        /// <summary>读数行是 `key=value` 空格分隔；错误文本里的空白换成下划线，避免把行拆坏。</summary>
        private static string Sanitize(string text)
        {
            if (string.IsNullOrEmpty(text))
            {
                return "-";
            }
            return text.Replace(' ', '_').Replace('\n', '_').Replace('\r', '_');
        }
    }
}
