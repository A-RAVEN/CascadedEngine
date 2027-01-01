using System;
using System.Diagnostics;
using System.Globalization;
using System.Text;
using System.Text.Json;
using Scripting.Generated.Bindings.CsScript;
using Scripting.Generated.Bindings.ImguiDisplay;
using Scripting.Managed.Scene;

namespace Scripting.Managed.Editor;

/// <summary>
/// Editor-side engine-semantic real-time performance monitor (P6).
/// Focuses on engine-domain metrics Tracy cannot infer (stage breakdown, EntityBehavior/Entity attribution
/// with click-to-select Inspector, throttled gpu_memory::Provider snapshot, and asset/scene counters)
/// with zero external browser launches and zero coupling into Scripting.Managed or CascadedPlayer.
/// </summary>
internal sealed class EngineStatsMonitor
{
    internal const int RingCapacity = 300;
    internal const int MaxBehaviorsPerFrame = 16;
    private const int AccumulatorCapacity = 64;
    internal const string WindowTitle = "性能监视器##EngineStatsMonitor";

    internal struct BehaviorTimingEntry
    {
        public string ScriptId;
        public string EntityId;
        public string EntityName;
        public double DurationMs;
        public int CallCount;
    }

    internal sealed class FrameSample
    {
        public ulong FrameIndex;
        public double WindowPumpMs;
        public double MainPumpMs;
        public double ScriptTickMs;
        public double ImGuiMs;
        public double GpuExecuteMs;
        public double TotalMs;

        public string GpuMemoryStatus = "disabled";
        public ulong GpuAllocatedBytes;
        public ulong GpuCapacityBytes;
        public ulong GpuUsageBytes;
        public ulong GpuBudgetBytes;
        public ulong GpuTransientBytes;
        public ulong GpuObjectCount;
        public bool GpuBufferPooling;
        public ulong GpuPersistentPages;
        public bool TracyCompiled;

        public int EntityCount;
        public int MeshEntityCount;
        public int ScriptAttachmentCount;
        public int BehaviorCount;
        public readonly BehaviorTimingEntry[] Behaviors = new BehaviorTimingEntry[MaxBehaviorsPerFrame];
    }

    internal struct MonitorSummary
    {
        public int SampleCount;
        public double LatestMs;
        public double AvgMs;
        public double P95Ms;
        public double MaxMs;
        public double Fps;
    }

    private readonly FrameSample[] _ring = new FrameSample[RingCapacity];
    private readonly double[] _p95Scratch = new double[RingCapacity];
    private BehaviorTimingEntry[] _frameAccum = new BehaviorTimingEntry[AccumulatorCapacity];
    private const int MaxAccumulatorCapacity = 4096;
    private readonly StringBuilder _chartSeriesSb = new(8192);
    private int _frameAccumCount;

    private int _writeCursor;
    private int _count;
    private bool _open;
    private bool _needsFocus;
    private bool _paused;
    private int _selectedOffset = -1; // 0 = oldest in ring, _count - 1 = newest; -1 = follow latest
    private int _activeTab;           // 0=脚本与实体, 1=阶段拆解, 2=显存与资产, 3=离线录制/Tracy
    private ulong _lastRecordedHostFrame;
    private double _lastDrawCpuMs;
    private ItemRect? _lastChartRect;
    private ItemRect? _lastFirstBehaviorRowRect;

    private Action<string> _selectEntityAction;

    internal EngineStatsMonitor()
    {
        for (int i = 0; i < RingCapacity; ++i)
            _ring[i] = new FrameSample();
    }

    internal bool IsOpen => _open;
    internal bool IsPaused => _paused;
    internal int SampleCount => _count;
    internal int SelectedIndex => ResolveSelectedOffset();
    internal double LastDrawCpuMs => _lastDrawCpuMs;
    internal ItemRect? LastChartRect => _lastChartRect;
    internal ItemRect? LastFirstBehaviorRowRect => _lastFirstBehaviorRowRect;
    internal string LatestGpuMemoryStatus => GetSelectedSample()?.GpuMemoryStatus ?? "disabled";

    internal void Open()
    {
        _open = true;
        _needsFocus = true;
        UpdateBehaviorTimingSink();
    }

    internal void Close()
    {
        _open = false;
        _needsFocus = false;
        UpdateBehaviorTimingSink();
    }

    internal void SetOpen(bool open)
    {
        if (open) Open();
        else Close();
    }

    internal void Pause()
    {
        _paused = true;
        if (_count > 0 && _selectedOffset < 0)
            _selectedOffset = _count - 1;
    }

    internal void Resume()
    {
        _paused = false;
        _selectedOffset = -1;
    }

    internal bool SelectFrame(int index)
    {
        if (_count <= 0) return false;
        int clamped = Math.Clamp(index, 0, _count - 1);
        _selectedOffset = clamped;
        _paused = true;
        return true;
    }

    internal void StepSelected(int delta)
    {
        if (_count <= 0) return;
        int cur = ResolveSelectedOffset();
        int next = Math.Clamp(cur + delta, 0, _count - 1);
        _selectedOffset = next;
        _paused = true;
    }

    internal void Clear()
    {
        _writeCursor = 0;
        _count = 0;
        _selectedOffset = -1;
        _frameAccumCount = 0;
    }

    internal void Shutdown()
    {
        _open = false;
        _paused = false;
        _selectEntityAction = null;
        EntityBehaviorHost.SetTimingSink(null);
        EngineCommands.UnregisterOwner("editor.monitor");
        Clear();
    }

    private void UpdateBehaviorTimingSink()
    {
        if (_open)
            EntityBehaviorHost.SetTimingSink(RecordBehaviorTiming);
        else
            EntityBehaviorHost.SetTimingSink(null);
    }

    internal void RecordBehaviorTiming(string scriptId, string entityId, string entityName, double durationMs, bool isFixedUpdate)
    {
        if (_paused) return;
        if (string.IsNullOrEmpty(scriptId) && string.IsNullOrEmpty(entityId)) return;
        double safeMs = double.IsFinite(durationMs) && durationMs >= 0.0 ? durationMs : 0.0;

        for (int i = 0; i < _frameAccumCount; ++i)
        {
            ref var slot = ref _frameAccum[i];
            if (string.Equals(slot.ScriptId, scriptId, StringComparison.Ordinal) &&
                string.Equals(slot.EntityId, entityId, StringComparison.Ordinal))
            {
                slot.DurationMs += safeMs;
                slot.CallCount += 1;
                return;
            }
        }
        if (_frameAccumCount == _frameAccum.Length && _frameAccum.Length < MaxAccumulatorCapacity)
        {
            Array.Resize(ref _frameAccum, Math.Min(_frameAccum.Length * 2, MaxAccumulatorCapacity));
        }
        if (_frameAccumCount < _frameAccum.Length)
        {
            ref var dst = ref _frameAccum[_frameAccumCount++];
            dst.ScriptId = scriptId ?? string.Empty;
            dst.EntityId = entityId ?? string.Empty;
            dst.EntityName = string.IsNullOrEmpty(entityName) ? (entityId ?? string.Empty) : entityName;
            dst.DurationMs = safeMs;
            dst.CallCount = 1;
        }
    }

    internal void RecordSample(
        ulong frameIndex,
        double windowPumpMs,
        double mainPumpMs,
        double scriptTickMs,
        double imguiMs,
        double gpuExecuteMs,
        double totalMs,
        string gpuMemoryStatus,
        ulong gpuAllocatedBytes,
        ulong gpuCapacityBytes,
        ulong gpuUsageBytes,
        ulong gpuBudgetBytes,
        ulong gpuTransientBytes,
        ulong gpuObjectCount,
        bool gpuBufferPooling,
        ulong gpuPersistentPages,
        bool tracyCompiled,
        int entityCount,
        int meshEntityCount,
        int scriptAttachmentCount)
    {
        if (_paused)
        {
            _frameAccumCount = 0;
            return;
        }

        var slot = _ring[_writeCursor];
        slot.FrameIndex = frameIndex;
        slot.WindowPumpMs = SanitizeMs(windowPumpMs);
        slot.MainPumpMs = SanitizeMs(mainPumpMs);
        slot.ScriptTickMs = SanitizeMs(scriptTickMs);
        slot.ImGuiMs = SanitizeMs(imguiMs);
        slot.GpuExecuteMs = SanitizeMs(gpuExecuteMs);
        slot.TotalMs = SanitizeMs(totalMs);
        slot.GpuMemoryStatus = string.IsNullOrEmpty(gpuMemoryStatus) ? "disabled" : gpuMemoryStatus;
        slot.GpuAllocatedBytes = gpuAllocatedBytes;
        slot.GpuCapacityBytes = gpuCapacityBytes;
        slot.GpuUsageBytes = gpuUsageBytes;
        slot.GpuBudgetBytes = gpuBudgetBytes;
        slot.GpuTransientBytes = gpuTransientBytes;
        slot.GpuObjectCount = gpuObjectCount;
        slot.GpuBufferPooling = gpuBufferPooling;
        slot.GpuPersistentPages = gpuPersistentPages;
        slot.TracyCompiled = tracyCompiled;
        slot.EntityCount = entityCount;
        slot.MeshEntityCount = meshEntityCount;
        slot.ScriptAttachmentCount = scriptAttachmentCount;

        // Insertion-sort accumulated per-instance behavior timings descending and copy top 16 (zero heap alloc).
        for (int i = 1; i < _frameAccumCount; ++i)
        {
            var key = _frameAccum[i];
            int j = i - 1;
            while (j >= 0 && _frameAccum[j].DurationMs < key.DurationMs)
            {
                _frameAccum[j + 1] = _frameAccum[j];
                --j;
            }
            _frameAccum[j + 1] = key;
        }
        int copyCount = Math.Min(_frameAccumCount, MaxBehaviorsPerFrame);
        slot.BehaviorCount = copyCount;
        for (int i = 0; i < copyCount; ++i)
            slot.Behaviors[i] = _frameAccum[i];
        _frameAccumCount = 0;

        _writeCursor = (_writeCursor + 1) % RingCapacity;
        if (_count < RingCapacity)
            ++_count;
        else if (_selectedOffset > 0)
            --_selectedOffset;
    }

    internal FrameSample GetSampleAt(int chronologicalIndex)
    {
        if (_count <= 0 || chronologicalIndex < 0 || chronologicalIndex >= _count)
            return null;
        int start = _count < RingCapacity ? 0 : _writeCursor;
        int idx = (start + chronologicalIndex) % RingCapacity;
        return _ring[idx];
    }

    internal FrameSample GetSelectedSample()
    {
        int idx = ResolveSelectedOffset();
        return idx >= 0 ? GetSampleAt(idx) : null;
    }

    internal MonitorSummary ComputeSummary()
    {
        MonitorSummary sum = default;
        if (_count <= 0) return sum;
        sum.SampleCount = _count;
        double acc = 0.0;
        double maxV = 0.0;
        for (int i = 0; i < _count; ++i)
        {
            double v = GetSampleAt(i).TotalMs;
            _p95Scratch[i] = v;
            acc += v;
            if (v > maxV) maxV = v;
        }
        Array.Sort(_p95Scratch, 0, _count);
        int p95Idx = Math.Clamp((int)Math.Ceiling(_count * 0.95) - 1, 0, _count - 1);
        sum.LatestMs = GetSampleAt(_count - 1).TotalMs;
        sum.AvgMs = acc / _count;
        sum.P95Ms = _p95Scratch[p95Idx];
        sum.MaxMs = maxV;
        sum.Fps = sum.AvgMs > 0.001 ? (1000.0 / sum.AvgMs) : 0.0;
        return sum;
    }

    internal void RegisterCommands(Action<string> selectEntityAction)
    {
        _selectEntityAction = selectEntityAction;
        const string owner = "editor.monitor";
        EngineCommands.UnregisterOwner(owner);

        EngineCommands.Register(
            "monitor.open",
            "Open and focus the real-time Engine Stats Monitor panel.",
            _ =>
            {
                Open();
                return EngineCommandResult.SuccessObject(new { open = true, paused = _paused, sampleCount = _count });
            },
            EngineCommandFlags.Mutating | EngineCommandFlags.EditorOnly,
            null,
            owner);

        EngineCommands.Register(
            "monitor.close",
            "Close the real-time Engine Stats Monitor panel.",
            _ =>
            {
                Close();
                return EngineCommandResult.SuccessObject(new { open = false });
            },
            EngineCommandFlags.Mutating | EngineCommandFlags.EditorOnly,
            null,
            owner);

        EngineCommands.Register(
            "monitor.pause",
            "Pause real-time frame capture and freeze the selected frame for inspection.",
            _ =>
            {
                Pause();
                return EngineCommandResult.SuccessObject(new { paused = true, selectedIndex = SelectedIndex, sampleCount = _count });
            },
            EngineCommandFlags.Mutating | EngineCommandFlags.EditorOnly,
            null,
            owner);

        EngineCommands.Register(
            "monitor.resume",
            "Resume real-time frame capture in the Engine Stats Monitor.",
            _ =>
            {
                Resume();
                return EngineCommandResult.SuccessObject(new { paused = false, sampleCount = _count });
            },
            EngineCommandFlags.Mutating | EngineCommandFlags.EditorOnly,
            null,
            owner);

        EngineCommands.Register(
            "monitor.select_frame",
            "Freeze the monitor on a specific chronological frame index in the 300-frame ring.",
            args =>
            {
                if (!args.TryGetProperty("index", out var el) || !el.TryGetInt32(out int idx))
                    return EngineCommandResult.Error("E_CMD_INVALID_ARGS", "Parameter 'index' (int64) is required");
                if (!SelectFrame(idx))
                    return EngineCommandResult.Error("E_MONITOR_EMPTY", "No frame samples captured yet");
                return EngineCommandResult.SuccessObject(new { paused = true, selectedIndex = SelectedIndex, sampleCount = _count });
            },
            EngineCommandFlags.Mutating | EngineCommandFlags.EditorOnly,
            new[]
            {
                new EngineCommandParam { Name = "index", Type = "int64", Required = true, Description = "Frame index in [0, sampleCount-1]." },
            },
            owner);

        EngineCommands.Register(
            "monitor.snapshot",
            "Return a structured JSON snapshot of the selected frame's engine-semantic performance telemetry.",
            _ => EngineCommandResult.Success(BuildSnapshotJson()),
            EngineCommandFlags.ReadOnly | EngineCommandFlags.EditorOnly,
            null,
            owner);
    }

    internal void SampleFromHost(IProfilerControl profilerControl, EditorSceneDocument document)
    {
        if (!_open) return;
        UpdateBehaviorTimingSink();

        int entityCount = 0;
        int meshEntityCount = 0;
        int scriptAttachmentCount = 0;
        if (document != null)
        {
            lock (document)
            {
                var scene = document.Instance;
                if (scene != null && scene.Entities != null)
                {
                    entityCount = scene.Entities.Count;
                    for (int i = 0; i < entityCount; ++i)
                    {
                        var e = scene.Entities[i];
                        if (e == null) continue;
                        if (e.MeshRenderer != null)
                        {
                            ++meshEntityCount;
                        }
                        if (e.Scripts != null) scriptAttachmentCount += e.Scripts.Count;
                    }
                }
            }
        }

        ulong hostFrame = _lastRecordedHostFrame + 1;
        double windowPumpMs = 0, mainPumpMs = 0, scriptTickMs = 0, imguiMs = 0, gpuExecuteMs = 0, totalMs = 0;
        string gpuMemStatus = "disabled";
        ulong gpuAlloc = 0, gpuCap = 0, gpuUsage = 0, gpuBudget = 0, gpuTransient = 0, gpuObj = 0, gpuPages = 0;
        bool gpuPool = false, tracyCompiled = false;

        if (profilerControl != null)
        {
            try
            {
                string raw = profilerControl.TelemetryJson();
                if (!string.IsNullOrWhiteSpace(raw))
                {
                    using var doc = JsonDocument.Parse(raw);
                    var r = doc.RootElement;
                    if (r.TryGetProperty("frameIndex", out var el) && el.TryGetUInt64(out ulong fi)) hostFrame = fi;
                    if (r.TryGetProperty("windowPumpMs", out el) && el.TryGetDouble(out double wp)) windowPumpMs = wp;
                    if (r.TryGetProperty("mainPumpMs", out el) && el.TryGetDouble(out double mp)) mainPumpMs = mp;
                    if (r.TryGetProperty("scriptTickMs", out el) && el.TryGetDouble(out double st)) scriptTickMs = st;
                    if (r.TryGetProperty("imguiMs", out el) && el.TryGetDouble(out double im)) imguiMs = im;
                    if (r.TryGetProperty("gpuExecuteMs", out el) && el.TryGetDouble(out double gp)) gpuExecuteMs = gp;
                    if (r.TryGetProperty("totalMs", out el) && el.TryGetDouble(out double tt)) totalMs = tt;
                    if (r.TryGetProperty("gpuMemoryStatus", out el) && el.ValueKind == JsonValueKind.String)
                        gpuMemStatus = el.GetString() ?? "disabled";
                    if (r.TryGetProperty("gpuAllocatedBytes", out el) && el.TryGetUInt64(out ulong ga)) gpuAlloc = ga;
                    if (r.TryGetProperty("gpuCapacityBytes", out el) && el.TryGetUInt64(out ulong gc)) gpuCap = gc;
                    if (r.TryGetProperty("gpuUsageBytes", out el) && el.TryGetUInt64(out ulong gu)) gpuUsage = gu;
                    if (r.TryGetProperty("gpuBudgetBytes", out el) && el.TryGetUInt64(out ulong gb)) gpuBudget = gb;
                    if (r.TryGetProperty("gpuTransientBytes", out el) && el.TryGetUInt64(out ulong gt)) gpuTransient = gt;
                    if (r.TryGetProperty("gpuObjectCount", out el) && el.TryGetUInt64(out ulong go)) gpuObj = go;
                    if (r.TryGetProperty("gpuBufferPooling", out el) && el.ValueKind == JsonValueKind.True) gpuPool = true;
                    if (r.TryGetProperty("gpuPersistentPages", out el) && el.TryGetUInt64(out ulong gpg)) gpuPages = gpg;
                    if (r.TryGetProperty("tracyCompiled", out el) && el.ValueKind == JsonValueKind.True) tracyCompiled = true;
                }
            }
            catch (Exception) { }
        }

        if (hostFrame != _lastRecordedHostFrame || _count == 0)
        {
            _lastRecordedHostFrame = hostFrame;
            RecordSample(
                hostFrame, windowPumpMs, mainPumpMs, scriptTickMs, imguiMs, gpuExecuteMs, totalMs,
                gpuMemStatus, gpuAlloc, gpuCap, gpuUsage, gpuBudget, gpuTransient, gpuObj, gpuPool, gpuPages,
                tracyCompiled, entityCount, meshEntityCount, scriptAttachmentCount);
        }
    }

    internal string BuildSeriesCsv()
    {
        _chartSeriesSb.Clear();
        for (int i = 0; i < _count; ++i)
        {
            if (i > 0) _chartSeriesSb.Append(';');
            var s = GetSampleAt(i);
            double other = Math.Max(0.0, s.WindowPumpMs + s.MainPumpMs);
            AppendFloat2(_chartSeriesSb, s.ScriptTickMs);
            _chartSeriesSb.Append(',');
            AppendFloat2(_chartSeriesSb, s.GpuExecuteMs);
            _chartSeriesSb.Append(',');
            AppendFloat2(_chartSeriesSb, s.ImGuiMs);
            _chartSeriesSb.Append(',');
            AppendFloat2(_chartSeriesSb, other);
        }
        return _chartSeriesSb.ToString();
    }

    internal void Draw(
        IImGui imgui,
        IProfilerControl profilerControl,
        EditorSceneDocument document,
        Action<string> selectEntityAndFocusInspector)
    {
        _lastChartRect = null;
        _lastFirstBehaviorRowRect = null;
        if (!_open || imgui == null) return;

        long drawStart = Stopwatch.GetTimestamp();
        SampleFromHost(profilerControl, document);

        imgui.SetNextWindowInitialSize(880.0f, 560.0f);
        if (_needsFocus)
        {
            imgui.FocusWindow(WindowTitle);
            _needsFocus = false;
        }

        // Dockable real-time monitor window (flags=0 allows docking or floating cleanly).
        if (!imgui.Begin(WindowTitle, 0))
        {
            imgui.End();
            return;
        }

        // Keyboard left/right stepping ONLY when the monitor window is focused and not typing text.
        if (imgui.IsWindowFocused() && !imgui.WantTextInput() && _count > 0)
        {
            const int KeyRight = 262;
            const int KeyLeft = 263;
            if (imgui.KeyChordPressed(KeyLeft, false, false, false)) StepSelected(-1);
            if (imgui.KeyChordPressed(KeyRight, false, false, false)) StepSelected(+1);
        }

        var summary = ComputeSummary();
        var selected = GetSelectedSample();
        int selIdx = ResolveSelectedOffset();

        // Top control & KPI strip
        if (imgui.Button(_paused ? "恢复实时##MonResume" : "暂停采样##MonPause"))
        {
            if (_paused) Resume();
            else Pause();
        }
        imgui.SameLine();
        if (imgui.Button("上一帧##MonPrev") && _count > 0) StepSelected(-1);
        imgui.SameLine();
        if (imgui.Button("下一帧##MonNext") && _count > 0) StepSelected(+1);
        imgui.SameLine();
        if (imgui.Button("清空##MonClear")) Clear();
        imgui.SameLine();
        if (imgui.Button("关闭##MonClose")) Close();

        string vramBadge = selected == null
            ? "未采集"
            : selected.GpuMemoryStatus == "ok"
                ? $"{FormatMiB(selected.GpuUsageBytes > 0 ? selected.GpuUsageBytes : selected.GpuAllocatedBytes)} / {FormatMiB(selected.GpuBudgetBytes > 0 ? selected.GpuBudgetBytes : selected.GpuCapacityBytes)}"
                : (selected.GpuMemoryStatus == "disabled" ? "未开启" : "不支持");

        imgui.Text(string.Format(
            CultureInfo.InvariantCulture,
            "FPS: {0:F1} | 帧耗: {1:F2} ms (均 {2:F2} / P95 {3:F2} / 峰 {4:F2}) | 显存: {5} | 实体: {6} | 脚本: {7} | 采样: {8}/{9} | 自耗: {10:F2} ms",
            summary.Fps,
            selected?.TotalMs ?? 0.0,
            summary.AvgMs,
            summary.P95Ms,
            summary.MaxMs,
            vramBadge,
            selected?.EntityCount ?? 0,
            selected?.ScriptAttachmentCount ?? 0,
            _count,
            RingCapacity,
            _lastDrawCpuMs));

        // Stacked 300-frame bar chart
        string seriesCsv = BuildSeriesCsv();
        float chartMax = Math.Max(36.0f, (float)(summary.MaxMs * 1.15));
        int clickedBar = imgui.StackedBarChart("##MonFrameBars", 150.0f, chartMax, 16.67f, 33.33f, selIdx, seriesCsv);
        _lastChartRect = imgui.LastItemRect();
        if (clickedBar >= 0 && clickedBar < _count)
        {
            SelectFrame(clickedBar);
            selected = GetSelectedSample();
            selIdx = ResolveSelectedOffset();
        }
        imgui.Text("图例: [蓝]脚本Tick  [绿]GPU提交  [紫]ImGui  [灰]窗口/泵  (点击柱条定格该帧，左右键步进)");

        imgui.Separator();

        // 4 tabs
        if (imgui.Button((_activeTab == 0 ? "[脚本与实体]" : "脚本与实体") + "##MonTab0")) _activeTab = 0;
        imgui.SameLine();
        if (imgui.Button((_activeTab == 1 ? "[阶段拆解]" : "阶段拆解") + "##MonTab1")) _activeTab = 1;
        imgui.SameLine();
        if (imgui.Button((_activeTab == 2 ? "[显存与资产]" : "显存与资产") + "##MonTab2")) _activeTab = 2;
        imgui.SameLine();
        if (imgui.Button((_activeTab == 3 ? "[离线录制/Tracy]" : "离线录制/Tracy") + "##MonTab3")) _activeTab = 3;

        imgui.Separator();

        if (_activeTab == 0)
            DrawBehaviorsTab(imgui, selected, selectEntityAndFocusInspector);
        else if (_activeTab == 1)
            DrawStagesTab(imgui, selected);
        else if (_activeTab == 2)
            DrawMemoryAndAssetsTab(imgui, selected);
        else
            DrawCaptureAndTracyTab(imgui, profilerControl, selected);

        imgui.End();

        _lastDrawCpuMs = (Stopwatch.GetTimestamp() - drawStart) * (1000.0 / Stopwatch.Frequency);
    }

    private void DrawBehaviorsTab(IImGui imgui, FrameSample sample, Action<string> selectEntityAndFocusInspector)
    {
        if (sample == null || sample.BehaviorCount == 0)
        {
            imgui.TextWrapped("当前帧无活跃 EntityBehavior 计时记录（试玩模式 Play 运行挂载脚本的实体后将实时显示逐实例耗时，点击行可直接定位至 Inspector）。");
            return;
        }
        double denom = Math.Max(0.001, sample.ScriptTickMs > 0.001 ? sample.ScriptTickMs : sample.TotalMs);
        if (imgui.BeginTable("##MonBehaviorsTable", 5))
        {
            imgui.TableNextRow();
            imgui.TableNextColumn(); imgui.Text("Behavior 类型");
            imgui.TableNextColumn(); imgui.Text("实体名称");
            imgui.TableNextColumn(); imgui.Text("耗时 (ms)");
            imgui.TableNextColumn(); imgui.Text("占比");
            imgui.TableNextColumn(); imgui.Text("操作");

            for (int i = 0; i < sample.BehaviorCount; ++i)
            {
                ref readonly var b = ref sample.Behaviors[i];
                double ratio = Math.Clamp(b.DurationMs / denom, 0.0, 1.0);
                imgui.TableNextRow();
                imgui.TableNextColumn();
                bool rowClicked = imgui.Selectable($"{b.ScriptId}##MonBehRow{i}", false);
                if (i == 0) _lastFirstBehaviorRowRect = imgui.LastItemRect();
                imgui.TableNextColumn();
                imgui.Text(b.EntityName ?? b.EntityId ?? "-");
                imgui.TableNextColumn();
                imgui.Text(string.Format(CultureInfo.InvariantCulture, "{0:F3} ({1}x)", b.DurationMs, b.CallCount));
                imgui.TableNextColumn();
                imgui.ProgressBar((float)ratio, string.Format(CultureInfo.InvariantCulture, "{0:F1}%", ratio * 100.0));
                imgui.TableNextColumn();
                bool btnClicked = imgui.Button($"定位##MonLoc{i}");
                if ((rowClicked || btnClicked) && !string.IsNullOrEmpty(b.EntityId))
                {
                    selectEntityAndFocusInspector?.Invoke(b.EntityId);
                }
            }
            imgui.EndTable();
        }
    }

    private static void DrawStagesTab(IImGui imgui, FrameSample sample)
    {
        if (sample == null)
        {
            imgui.Text("等待帧遥测采样...");
            return;
        }
        double total = Math.Max(0.001, sample.TotalMs);
        if (imgui.BeginTable("##MonStagesTable", 3))
        {
            DrawStageRow(imgui, "脚本 Tick (C# 宿主/场景/玩法)", sample.ScriptTickMs, total);
            DrawStageRow(imgui, "GPU 渲染图提交 (GPUExecute)", sample.GpuExecuteMs, total);
            DrawStageRow(imgui, "编辑器 UI (ImGui)", sample.ImGuiMs, total);
            DrawStageRow(imgui, "窗口消息泵 (WindowPump)", sample.WindowPumpMs, total);
            DrawStageRow(imgui, "主线程任务泵 (MainPump)", sample.MainPumpMs, total);
            DrawStageRow(imgui, "帧总耗时 (Total)", sample.TotalMs, total);
            imgui.EndTable();
        }
    }

    private static void DrawStageRow(IImGui imgui, string label, double ms, double totalMs)
    {
        double ratio = Math.Clamp(ms / totalMs, 0.0, 1.0);
        imgui.TableNextRow();
        imgui.TableNextColumn(); imgui.Text(label);
        imgui.TableNextColumn(); imgui.Text(string.Format(CultureInfo.InvariantCulture, "{0:F3} ms", ms));
        imgui.TableNextColumn(); imgui.ProgressBar((float)ratio, string.Format(CultureInfo.InvariantCulture, "{0:F1}%", ratio * 100.0));
    }

    private static void DrawMemoryAndAssetsTab(IImGui imgui, FrameSample sample)
    {
        if (sample == null)
        {
            imgui.Text("等待帧遥测采样...");
            return;
        }
        imgui.SeparatorText("GPU 显存与瞬态池（公开 gpu_memory::Provider 节流快照）");
        if (string.Equals(sample.GpuMemoryStatus, "ok", StringComparison.Ordinal))
        {
            ulong used = sample.GpuUsageBytes > 0 ? sample.GpuUsageBytes : sample.GpuAllocatedBytes;
            ulong cap = sample.GpuBudgetBytes > 0 ? sample.GpuBudgetBytes : sample.GpuCapacityBytes;
            float frac = cap > 0 ? (float)Math.Clamp((double)used / cap, 0.0, 1.0) : 0.0f;
            imgui.ProgressBar(frac, $"{FormatMiB(used)} / {FormatMiB(cap)}");
            imgui.Text($"已分配: {FormatMiB(sample.GpuAllocatedBytes)} | 容量: {FormatMiB(sample.GpuCapacityBytes)} | 瞬态缓冲: {FormatMiB(sample.GpuTransientBytes)}");
            imgui.Text($"追踪对象数: {sample.GpuObjectCount} | 缓冲池化: {(sample.GpuBufferPooling ? "开启" : "关闭")} | 持久页: {sample.GpuPersistentPages}");
        }
        else if (string.Equals(sample.GpuMemoryStatus, "disabled", StringComparison.Ordinal))
        {
            imgui.TextWrapped("显存统计未启用（遵循默认零开销规范；启动编辑器时设置环境变量 CASCADED_GPU_MEMORY_STATS=1 即可开启完整显存与瞬态池统计）。");
        }
        else
        {
            imgui.TextWrapped("当前渲染后端未报告可用显存统计快照。");
        }

        imgui.SeparatorText("当前场景实体与组件统计");
        imgui.Text($"活实体总数: {sample.EntityCount} | 含 MeshRenderer 实体: {sample.MeshEntityCount} | 挂载脚本数: {sample.ScriptAttachmentCount} | 本帧活跃 Behavior: {sample.BehaviorCount}");
    }

    private static void DrawCaptureAndTracyTab(IImGui imgui, IProfilerControl ctrl, FrameSample sample)
    {
        imgui.SeparatorText("内置离线轨迹录制 (Profiler_Builtin.dll)");
        bool available = ctrl != null && ctrl.IsAvailable();
        if (!available)
        {
            imgui.TextWrapped("未安装 Profiler_Builtin 模块（独立可装卸模块缺失，已优雅降级，不影响实时性能监视器使用）。");
        }
        else
        {
            string statusText = ctrl.StatusJson();
            string state = "idle";
            string capfPath = string.Empty;
            string lastErr = string.Empty;
            long zones = 0, drops = 0, usedBytes = 0, maxBytes = 0;
            try
            {
                using var doc = JsonDocument.Parse(statusText);
                var r = doc.RootElement;
                if (r.TryGetProperty("state", out var el) && el.ValueKind == JsonValueKind.String) state = el.GetString() ?? "idle";
                if (r.TryGetProperty("capfPath", out el) && el.ValueKind == JsonValueKind.String) capfPath = el.GetString() ?? string.Empty;
                if (r.TryGetProperty("lastError", out el) && el.ValueKind == JsonValueKind.String) lastErr = el.GetString() ?? string.Empty;
                if (r.TryGetProperty("zoneCount", out el) && el.TryGetInt64(out long z)) zones = z;
                if (r.TryGetProperty("totalDrops", out el) && el.TryGetInt64(out long d)) drops = d;
                if (r.TryGetProperty("usedBytes", out el) && el.TryGetInt64(out long u)) usedBytes = u;
                if (r.TryGetProperty("maxBytes", out el) && el.TryGetInt64(out long m)) maxBytes = m;
            }
            catch (Exception) { }

            bool recording = string.Equals(state, "recording", StringComparison.Ordinal);
            bool draining = string.Equals(state, "draining", StringComparison.Ordinal);
            imgui.Text($"状态: {state} | 区间: {zones} | 丢弃: {drops} | 缓冲: {usedBytes / 1024} / {maxBytes / 1024} KB");

            imgui.BeginDisabled(recording || draining);
            if (imgui.Button("开始录制 CAPF##MonProfStart"))
            {
                if (!ctrl.StartCapture(string.Empty, 0))
                    Host.LogFromEditor("[性能监视器] 启动离线录制失败：" + ctrl.StatusJson());
            }
            imgui.EndDisabled();
            imgui.SameLine();
            imgui.BeginDisabled(!recording);
            if (imgui.Button("停止并落盘##MonProfStop"))
            {
                ctrl.StopCapture(3000);
            }
            imgui.EndDisabled();

            if (!string.IsNullOrEmpty(capfPath))
            {
                imgui.TextWrapped("CAPF 落盘路径: " + capfPath);
                imgui.TextWrapped("CLI 复算命令: cascaded profiler summary \"" + capfPath + "\"");
            }
            if (!string.IsNullOrEmpty(lastErr))
                imgui.TextWrapped("诊断: " + lastErr);
        }

        imgui.SeparatorText("深度微剖析 (Profiler_Tracy)");
        bool tracyOn = sample != null && sample.TracyCompiled;
        imgui.TextWrapped(tracyOn
            ? "当前构建已编译 Profiler_Tracy：可使用外部 Tracy Profiler 客户端直连本机进行百万级 Zone、锁争用与调用栈采样分析。"
            : "当前构建未启用 CA_WITH_TRACY：如需百万级 CPU Zone 与调用栈微剖析，请使用开启 CA_WITH_TRACY 的构建连接 Tracy 客户端。");
    }

    internal string BuildSnapshotJson()
    {
        var summary = ComputeSummary();
        var s = GetSelectedSample();
        var behaviors = new object[s?.BehaviorCount ?? 0];
        if (s != null)
        {
            for (int i = 0; i < s.BehaviorCount; ++i)
            {
                ref readonly var b = ref s.Behaviors[i];
                behaviors[i] = new
                {
                    scriptId = b.ScriptId,
                    entityId = b.EntityId,
                    entityName = b.EntityName,
                    durationMs = b.DurationMs,
                    callCount = b.CallCount,
                };
            }
        }

        return JsonSerializer.Serialize(new
        {
            open = _open,
            paused = _paused,
            sampleCount = _count,
            selectedIndex = ResolveSelectedOffset(),
            fps = summary.Fps,
            avgMs = summary.AvgMs,
            p95Ms = summary.P95Ms,
            maxMs = summary.MaxMs,
            lastDrawCpuMs = _lastDrawCpuMs,
            frame = s == null ? null : new
            {
                frameIndex = s.FrameIndex,
                windowPumpMs = s.WindowPumpMs,
                mainPumpMs = s.MainPumpMs,
                scriptTickMs = s.ScriptTickMs,
                imguiMs = s.ImGuiMs,
                gpuExecuteMs = s.GpuExecuteMs,
                totalMs = s.TotalMs,
            },
            gpuMemoryStatus = s?.GpuMemoryStatus ?? "disabled",
            gpuMemory = s == null ? null : new
            {
                allocatedBytes = s.GpuAllocatedBytes,
                capacityBytes = s.GpuCapacityBytes,
                usageBytes = s.GpuUsageBytes,
                budgetBytes = s.GpuBudgetBytes,
                transientBytes = s.GpuTransientBytes,
                objectCount = s.GpuObjectCount,
                bufferPooling = s.GpuBufferPooling,
                persistentPages = s.GpuPersistentPages,
            },
            scene = s == null ? null : new
            {
                entityCount = s.EntityCount,
                meshEntityCount = s.MeshEntityCount,
                scriptAttachmentCount = s.ScriptAttachmentCount,
            },
            behaviors,
        });
    }

    private int ResolveSelectedOffset()
    {
        if (_count <= 0) return -1;
        if (_selectedOffset < 0 || _selectedOffset >= _count)
            return _count - 1;
        return _selectedOffset;
    }

    private static double SanitizeMs(double v) => double.IsFinite(v) && v >= 0.0 ? v : 0.0;

    private static string FormatMiB(ulong bytes) =>
        string.Format(CultureInfo.InvariantCulture, "{0:F1} MiB", bytes / (1024.0 * 1024.0));

    private static void AppendFloat2(StringBuilder sb, double v)
    {
        if (!double.IsFinite(v) || v < 0.0) v = 0.0;
        if (v > 1e12) v = 1e12;
        long hundredths = (long)Math.Round(v * 100.0);
        sb.Append(hundredths / 100L);
        sb.Append('.');
        long frac = hundredths % 100L;
        if (frac < 10L) sb.Append('0');
        sb.Append(frac);
    }
}
