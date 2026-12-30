using System;
using System.Collections.Generic;
using System.Text.RegularExpressions;

namespace Scripting.Managed.Editor;

public enum EditorLogLevel
{
    Info = 0,
    Warning = 1,
    Error = 2,
}

public readonly record struct EditorConsoleEntry(
    long Sequence,
    string Timestamp,
    EditorLogLevel Level,
    string Source,
    string Message);

public readonly record struct EditorConsoleDisplayEntry(
    EditorConsoleEntry Entry,
    int RepeatCount);

/// <summary>
/// Thread-safe, bounded ring buffer for the editor Console panel (ED-09).
/// Short lock only (never invokes UI/Host callbacks inside lock), caps entry count & per-entry text length,
/// and supports version-cached filtered/collapsed display snapshots.
/// </summary>
public sealed class EditorConsoleLog
{
    public const int MaxEntries = 512;
    public const int MaxMessageLength = 2048;

    private static readonly Regex ZeroErrorPattern = new(
        @"(?i)(\b0\s+(?:errors?|warnings?)\b|\b(?:errors?|warnings?|failed)\s*[:=]\s*0\b|0\s*个(?:错误|警告)|(?:错误|警告)\s*[:=]\s*0|命中\s*0\s*处问题)",
        RegexOptions.Compiled);

    private static readonly Regex ErrorPattern = new(
        @"(?i)(\berror\b|\bfailed\b|\bexception\b|失败|异常|错误|拒绝|崩溃|越界)",
        RegexOptions.Compiled);

    private static readonly Regex WarningPattern = new(
        @"(?i)(\bwarn(?:ing)?\b|警告|跳过|注意)",
        RegexOptions.Compiled);

    private readonly object gate = new();
    private readonly Queue<EditorConsoleEntry> entries = new(MaxEntries);
    private long nextSeq;
    private long version;
    private int infoCount;
    private int warningCount;
    private int errorCount;

    // Version-cached display snapshot to keep Console rendering zero-allocation in steady state.
    private long cachedVersion = -1;
    private int cachedMask = -1;
    private bool cachedCollapse;
    private string cachedFilter = string.Empty;
    private IReadOnlyList<EditorConsoleDisplayEntry> cachedSnapshot = Array.Empty<EditorConsoleDisplayEntry>();

    public static EditorConsoleLog Global { get; } = new();

    public long Version { get { lock (gate) return version; } }

    public (int Info, int Warning, int Error, int Total) GetCounts()
    {
        lock (gate) return (infoCount, warningCount, errorCount, entries.Count);
    }

    public static EditorLogLevel ClassifyUnstructured(string message)
    {
        if (string.IsNullOrWhiteSpace(message)) return EditorLogLevel.Info;
        string sanitized = ZeroErrorPattern.Replace(message, string.Empty);
        if (ErrorPattern.IsMatch(sanitized)) return EditorLogLevel.Error;
        if (WarningPattern.IsMatch(sanitized)) return EditorLogLevel.Warning;
        return EditorLogLevel.Info;
    }

    public static string ExtractSourceTag(string message, string fallback = "Editor")
    {
        if (!string.IsNullOrWhiteSpace(message) && message[0] == '[')
        {
            int end = message.IndexOf(']');
            if (end > 1 && end <= 32)
                return message.Substring(1, end - 1).Trim();
        }
        return string.IsNullOrWhiteSpace(fallback) ? "Editor" : fallback;
    }

    public void Record(EditorLogLevel level, string source, string message)
    {
        if (string.IsNullOrWhiteSpace(message)) return;
        string cleanSource = string.IsNullOrWhiteSpace(source) ? "Editor" : source.Trim();
        string cleanMsg = message.TrimEnd();
        if (cleanMsg.Length > MaxMessageLength)
        {
            int cut = MaxMessageLength;
            if (char.IsHighSurrogate(cleanMsg[cut - 1])) --cut;
            cleanMsg = cleanMsg.Substring(0, cut) + " ...[已截断]";
        }
        string ts = DateTime.Now.ToString("HH:mm:ss");

        lock (gate)
        {
            if (entries.Count >= MaxEntries)
            {
                var dropped = entries.Dequeue();
                AdjustCount(dropped.Level, -1);
            }
            entries.Enqueue(new EditorConsoleEntry(++nextSeq, ts, level, cleanSource, cleanMsg));
            AdjustCount(level, +1);
            ++version;
        }
    }

    public void RecordUnstructured(string message, string defaultSource = "Editor")
    {
        if (string.IsNullOrWhiteSpace(message)) return;
        Record(ClassifyUnstructured(message), ExtractSourceTag(message, defaultSource), message);
    }

    public void Clear()
    {
        lock (gate)
        {
            if (entries.Count == 0) return;
            entries.Clear();
            infoCount = warningCount = errorCount = 0;
            ++version;
        }
    }

    public IReadOnlyList<EditorConsoleDisplayEntry> GetDisplaySnapshot(
        bool showInfo,
        bool showWarning,
        bool showError,
        bool collapseAdjacent,
        string filterText)
    {
        int mask = (showInfo ? 1 : 0) | (showWarning ? 2 : 0) | (showError ? 4 : 0);
        string normFilter = string.IsNullOrWhiteSpace(filterText) ? string.Empty : filterText.Trim();

        lock (gate)
        {
            if (version == cachedVersion &&
                mask == cachedMask &&
                collapseAdjacent == cachedCollapse &&
                string.Equals(normFilter, cachedFilter, StringComparison.Ordinal))
            {
                return cachedSnapshot;
            }

            var list = new List<EditorConsoleDisplayEntry>(entries.Count);
            foreach (var entry in entries)
            {
                int bit = 1 << (int)entry.Level;
                if ((mask & bit) == 0) continue;
                if (normFilter.Length > 0 &&
                    entry.Message.IndexOf(normFilter, StringComparison.OrdinalIgnoreCase) < 0 &&
                    entry.Source.IndexOf(normFilter, StringComparison.OrdinalIgnoreCase) < 0)
                {
                    continue;
                }

                if (collapseAdjacent && list.Count > 0)
                {
                    var prev = list[list.Count - 1];
                    if (prev.Entry.Level == entry.Level &&
                        string.Equals(prev.Entry.Source, entry.Source, StringComparison.Ordinal) &&
                        string.Equals(prev.Entry.Message, entry.Message, StringComparison.Ordinal))
                    {
                        list[list.Count - 1] = new EditorConsoleDisplayEntry(entry, prev.RepeatCount + 1);
                        continue;
                    }
                }
                list.Add(new EditorConsoleDisplayEntry(entry, 1));
            }

            cachedVersion = version;
            cachedMask = mask;
            cachedCollapse = collapseAdjacent;
            cachedFilter = normFilter;
            cachedSnapshot = list.AsReadOnly();
            return cachedSnapshot;
        }
    }

    private void AdjustCount(EditorLogLevel level, int delta)
    {
        if (level == EditorLogLevel.Info) infoCount += delta;
        else if (level == EditorLogLevel.Warning) warningCount += delta;
        else errorCount += delta;
    }
}
