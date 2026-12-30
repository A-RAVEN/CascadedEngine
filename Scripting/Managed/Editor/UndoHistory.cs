using System;
using System.Collections.Generic;
using System.Linq;

namespace Scripting.Managed.Editor;

/// <summary>
/// 领域无关的通用撤销/重做操作契约：
/// 内置场景 Delta、可选包与未来自定义编辑器工具（地形、样条、脚本等）均实现此接口接入统一事务栈。
/// </summary>
public interface IUndoOperation
{
    void ApplyUndo();
    void ApplyRedo();
    int EstimatedBytes { get; }
    bool TryMergeWith(IUndoOperation next) => false;
}

/// <summary>一条原子撤销/重做事务步（可包含 1..N 条有序的 IUndoOperation）。</summary>
public sealed class UndoStep
{
    internal UndoStep(
        string label,
        IReadOnlyList<IUndoOperation> operations,
        string beforeSelection,
        string afterSelection,
        long ownerInstance,
        string mergeKey)
    {
        Label = string.IsNullOrWhiteSpace(label) ? "编辑" : label;
        Operations = operations ?? throw new ArgumentNullException(nameof(operations));
        BeforeSelection = beforeSelection;
        AfterSelection = afterSelection;
        OwnerInstance = ownerInstance;
        MergeKey = mergeKey;
        int total = 64;
        for (int i = 0; i < operations.Count; ++i)
            total += Math.Max(0, operations[i].EstimatedBytes);
        EstimatedBytes = total;
    }

    public string Label { get; }
    public IReadOnlyList<IUndoOperation> Operations { get; }
    public string BeforeSelection { get; }
    public string AfterSelection { get; }
    internal long OwnerInstance { get; }
    internal string MergeKey { get; }
    public int EstimatedBytes { get; internal set; }

    internal void RecalculateBytes()
    {
        int total = 64;
        for (int i = 0; i < Operations.Count; ++i)
            total += Math.Max(0, Operations[i].EstimatedBytes);
        EstimatedBytes = total;
    }
}

/// <summary>
/// 双维预算（步数 + 估算字节）与保存基线联动的通用事务撤销/重做栈。
/// 内置纯数据操作 OwnerInstance=0，在 C# 脚本热重载后完整保留；
/// 来自可回收游戏/扩展程序集的自定义 IUndoOperation 自动标记 OwnerInstance 并在换代时清理，杜绝 ALC 泄漏。
/// </summary>
public sealed class UndoHistory
{
    public const int DefaultMaxSteps = 100;
    public const long DefaultMaxEstimatedBytes = 16L * 1024L * 1024L;

    private readonly List<UndoStep> m_steps = new();
    private readonly int m_maxSteps;
    private readonly long m_maxBytes;
    private int m_cursor;
    private int m_savedCursor;
    private long m_totalBytes;
    private bool m_allowMerge;

    public UndoHistory(int maxSteps = DefaultMaxSteps, long maxEstimatedBytes = DefaultMaxEstimatedBytes)
    {
        m_maxSteps = Math.Max(1, maxSteps);
        m_maxBytes = Math.Max(1024, maxEstimatedBytes);
        m_savedCursor = 0;
    }

    public int UndoCount => m_cursor;
    public int RedoCount => m_steps.Count - m_cursor;
    public long TotalEstimatedBytes => m_totalBytes;
    public bool IsAtSavedBaseline => m_savedCursor >= 0 && m_cursor == m_savedCursor;
    public string NextUndoLabel => m_cursor > 0 ? m_steps[m_cursor - 1].Label : null;
    public string NextRedoLabel => m_cursor < m_steps.Count ? m_steps[m_cursor].Label : null;
    public UndoStep LastUndoStep => m_cursor > 0 ? m_steps[m_cursor - 1] : null;

    public void BreakMergeChain() => m_allowMerge = false;

    public void Reset(bool atSavedBaseline)
    {
        m_steps.Clear();
        m_cursor = 0;
        m_totalBytes = 0;
        m_savedCursor = atSavedBaseline ? 0 : -1;
        m_allowMerge = false;
    }

    public void MarkSaved()
    {
        m_savedCursor = m_cursor;
        m_allowMerge = false;
    }

    public void Record(
        string label,
        IReadOnlyList<IUndoOperation> operations,
        string beforeSelection = null,
        string afterSelection = null,
        string mergeKey = null,
        long? ownerInstanceOverride = null)
    {
        if (operations == null || operations.Count == 0)
            return;

        long owner = ownerInstanceOverride ?? DetectOwnerInstance(operations);

        // Continuous edit coalescing (only when at top of undo stack, merge allowed, matching non-null mergeKey,
        // single op on both sides, matching owner, and not straddling saved baseline).
        if (m_allowMerge &&
            !string.IsNullOrEmpty(mergeKey) &&
            m_cursor > 0 &&
            m_cursor == m_steps.Count &&
            m_savedCursor != m_cursor &&
            operations.Count == 1)
        {
            var prev = m_steps[m_cursor - 1];
            if (prev.Operations.Count == 1 &&
                prev.OwnerInstance == owner &&
                string.Equals(prev.MergeKey, mergeKey, StringComparison.Ordinal) &&
                prev.Operations[0].TryMergeWith(operations[0]))
            {
                int oldBytes = prev.EstimatedBytes;
                prev.RecalculateBytes();
                m_totalBytes += prev.EstimatedBytes - oldBytes;
                m_steps[m_cursor - 1] = new UndoStep(
                    prev.Label,
                    prev.Operations,
                    prev.BeforeSelection,
                    afterSelection ?? prev.AfterSelection,
                    prev.OwnerInstance,
                    prev.MergeKey);
                EnforceBudgets();
                return;
            }
        }

        // Truncate redo branch when recording a new edit in the middle of history.
        if (m_cursor < m_steps.Count)
        {
            for (int i = m_cursor; i < m_steps.Count; ++i)
                m_totalBytes -= m_steps[i].EstimatedBytes;
            m_steps.RemoveRange(m_cursor, m_steps.Count - m_cursor);
            if (m_savedCursor > m_cursor)
                m_savedCursor = -1;
        }

        var step = new UndoStep(label, operations, beforeSelection, afterSelection, owner, mergeKey);
        m_steps.Add(step);
        m_cursor = m_steps.Count;
        m_totalBytes += step.EstimatedBytes;
        m_allowMerge = !string.IsNullOrEmpty(mergeKey);
        EnforceBudgets();
    }

    public void Record(
        string label,
        IUndoOperation operation,
        string beforeSelection = null,
        string afterSelection = null,
        string mergeKey = null,
        long? ownerInstanceOverride = null)
    {
        if (operation == null) return;
        Record(label, new[] { operation }, beforeSelection, afterSelection, mergeKey, ownerInstanceOverride);
    }

    public bool TryUndo(out UndoStep undoneStep)
    {
        m_allowMerge = false;
        if (m_cursor <= 0)
        {
            undoneStep = null;
            return false;
        }
        var step = m_steps[m_cursor - 1];
        for (int i = step.Operations.Count - 1; i >= 0; --i)
            step.Operations[i].ApplyUndo();
        --m_cursor;
        undoneStep = step;
        return true;
    }

    public bool TryRedo(out UndoStep redoneStep)
    {
        m_allowMerge = false;
        if (m_cursor >= m_steps.Count)
        {
            redoneStep = null;
            return false;
        }
        var step = m_steps[m_cursor];
        for (int i = 0; i < step.Operations.Count; ++i)
            step.Operations[i].ApplyRedo();
        ++m_cursor;
        redoneStep = step;
        return true;
    }

    /// <summary>
    /// 脚本热重载时按属主清理来自外部可回收 ALC 的自定义操作，避免旧程序集被历史栈钉死。
    /// 内置纯数据场景操作（OwnerInstance == 0）完全保留。
    /// </summary>
    public int ClearForOwner(long ownerInstance)
    {
        if (ownerInstance <= 0 || m_steps.Count == 0) return 0;
        int removed = 0;
        bool touchedSaved = false;
        for (int i = m_steps.Count - 1; i >= 0; --i)
        {
            if (m_steps[i].OwnerInstance != ownerInstance) continue;
            if (m_savedCursor >= 0 &&
                ((i >= m_cursor && i < m_savedCursor) || (i >= m_savedCursor && i < m_cursor)))
            {
                touchedSaved = true;
            }
            m_totalBytes -= m_steps[i].EstimatedBytes;
            m_steps.RemoveAt(i);
            ++removed;
            if (i < m_cursor) --m_cursor;
            if (m_savedCursor > i) --m_savedCursor;
        }
        if (touchedSaved)
            m_savedCursor = -1;
        if (removed > 0)
            m_allowMerge = false;
        if (m_totalBytes < 0)
            m_totalBytes = m_steps.Sum(s => (long)s.EstimatedBytes);
        return removed;
    }

    private void EnforceBudgets()
    {
        while (m_steps.Count > 1 && (m_steps.Count > m_maxSteps || m_totalBytes > m_maxBytes))
        {
            m_totalBytes -= m_steps[0].EstimatedBytes;
            m_steps.RemoveAt(0);
            if (m_cursor > 0) --m_cursor;
            if (m_savedCursor == 0)
                m_savedCursor = -1;
            else if (m_savedCursor > 0)
                --m_savedCursor;
        }
        if (m_totalBytes < 0)
            m_totalBytes = m_steps.Sum(s => (long)s.EstimatedBytes);
    }

    private static long DetectOwnerInstance(IReadOnlyList<IUndoOperation> operations)
    {
        var engineAsm = typeof(UndoHistory).Assembly;
        for (int i = 0; i < operations.Count; ++i)
        {
            if (operations[i].GetType().Assembly != engineAsm)
                return GameAssembly.AssetAccessInstance;
        }
        return 0;
    }
}
