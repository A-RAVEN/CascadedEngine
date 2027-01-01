using System;
using System.Collections.Generic;
using System.Numerics;
using Scripting.Managed.Assets;

namespace Cascaded.Animation;

/// <summary>步态相位同步标记（ANIM-03 D2）：按名称匹配并以其在剪辑内的秒级时间作为相位锚点。</summary>
public readonly record struct SyncMarker(string Name, float Time);

public enum EventFilterMode
{
    /// <summary>所有非零权重剪辑都派发事件。</summary>
    All = 0,
    /// <summary>默认：仅主权重（权重 &gt;= 0.5）剪辑派发事件，防止过渡期间双倍脚步声。</summary>
    DominantOnly = 1,
}

/// <summary>预分配 JointLocalPose 工作缓冲（ANIM-03 D2）：稳态求值零 GC 分配。</summary>
public sealed class PoseBuffer
{
    private JointLocalPose[] m_buffer;

    public PoseBuffer(int capacity = 0)
    {
        m_buffer = capacity > 0 ? new JointLocalPose[capacity] : Array.Empty<JointLocalPose>();
    }

    public int Capacity => m_buffer.Length;

    public void EnsureCapacity(int count)
    {
        if (count > m_buffer.Length)
            Array.Resize(ref m_buffer, count);
    }

    public Span<JointLocalPose> Slice(int count)
    {
        EnsureCapacity(count);
        return m_buffer.AsSpan(0, count);
    }

    public Span<JointLocalPose> Slice(int offset, int count)
    {
        EnsureCapacity(offset + count);
        return m_buffer.AsSpan(offset, count);
    }
}

/// <summary>
/// 1D 混合空间（ANIM-03 D2）：
/// - 按标量参数在升序采样点间线性混合相邻剪辑；
/// - 若 Leader/Follower 剪辑标注了同名 <see cref="SyncMarker"/>，以 Leader 当前标记区间的归一化进度驱动
///   Follower 的采样时间，对齐不同周期的 Walk/Run 左右脚相位；
/// - 事件派发默认 <see cref="EventFilterMode.DominantOnly"/>，仅权重 &gt;= 0.5 的主剪辑触发，避免双倍脚步声。
/// </summary>
public sealed class BlendSpace1D
{
    public readonly struct SampleEntry
    {
        public float Position { get; }
        public AnimationClip Clip { get; }
        public float RateScale { get; }
        public SyncMarker[] Markers { get; }

        public SampleEntry(float position, AnimationClip clip, float rateScale = 1f, SyncMarker[] markers = null)
        {
            Position = float.IsFinite(position) ? position : 0f;
            Clip = clip;
            RateScale = float.IsFinite(rateScale) && rateScale > 0f ? rateScale : 1f;
            Markers = markers;
        }
    }

    private readonly SampleEntry[] m_entries;

    public IReadOnlyList<SampleEntry> Entries => m_entries;
    public EventFilterMode EventFilterMode { get; set; } = EventFilterMode.DominantOnly;
    public int Count => m_entries.Length;

    public BlendSpace1D(params SampleEntry[] entries)
    {
        entries ??= Array.Empty<SampleEntry>();
        // 按 Position 升序稳定排序（插入排序，保持同位置声明顺序）。
        var sorted = new SampleEntry[entries.Length];
        int count = 0;
        for (int i = 0; i < entries.Length; ++i)
        {
            var item = entries[i];
            int j = count - 1;
            while (j >= 0 && sorted[j].Position > item.Position)
            {
                sorted[j + 1] = sorted[j];
                --j;
            }
            sorted[j + 1] = item;
            ++count;
        }
        m_entries = sorted;
    }

    private void LocateBracket(float parameter, out int low, out int high, out float alpha)
    {
        int count = m_entries.Length;
        if (count <= 1)
        {
            low = high = 0;
            alpha = 0f;
            return;
        }
        float p = float.IsFinite(parameter) ? parameter : m_entries[0].Position;
        if (p < m_entries[0].Position)
        {
            low = high = 0;
            alpha = 0f;
            return;
        }
        if (p >= m_entries[count - 1].Position)
        {
            low = high = count - 1;
            alpha = 0f;
            return;
        }
        for (int i = 0; i < count - 1; ++i)
        {
            float a = m_entries[i].Position;
            if (p == a)
            {
                low = high = i;
                alpha = 0f;
                return;
            }
            float b = m_entries[i + 1].Position;
            if (p > a && p < b)
            {
                float span = b - a;
                low = i;
                high = i + 1;
                alpha = span > 1e-8f ? Math.Clamp((p - a) / span, 0f, 1f) : 0f;
                return;
            }
        }
        low = high = count - 1;
        alpha = 0f;
    }

    private static float Wrap01(float normalizedTime)
    {
        if (!float.IsFinite(normalizedTime)) return 0f;
        float f = normalizedTime - MathF.Floor(normalizedTime);
        return f < 0f ? f + 1f : f;
    }

    private static float SampleTime(in SampleEntry entry, float normalizedTime)
    {
        AnimationClip clip = entry.Clip;
        float duration = clip?.Duration ?? 0f;
        if (duration <= 0f) return 0f;
        return Wrap01(normalizedTime) * duration;
    }

    private static int IndexOfMarkerName(SyncMarker[] markers, string name)
    {
        if (markers == null) return -1;
        for (int i = 0; i < markers.Length; ++i)
        {
            if (string.Equals(markers[i].Name, name, StringComparison.Ordinal))
                return i;
        }
        return -1;
    }

    /// <summary>计算时间 t 在指定同名标记区间内的归一化相位 [0,1] 及 0-based 区间序数（环形处理多处/单处重复同名标记，零 GC）。</summary>
    private static float ComputeMarkerPhase(SyncMarker[] markers, string name, float t, float duration, out int intervalIndex)
    {
        intervalIndex = 0;
        if (markers == null || duration <= 0f) return 0f;
        float first = float.PositiveInfinity;
        float last = float.NegativeInfinity;
        float prev = float.NegativeInfinity;
        float next = float.PositiveInfinity;
        int count = 0;
        for (int i = 0; i < markers.Length; ++i)
        {
            if (!string.Equals(markers[i].Name, name, StringComparison.Ordinal)) continue;
            float mt = markers[i].Time;
            if (!float.IsFinite(mt)) continue;
            count++;
            if (mt < first) first = mt;
            if (mt > last) last = mt;
            if (mt <= t && mt > prev) prev = mt;
            if (mt > t && mt < next) next = mt;
        }
        if (count == 0) return 0f;
        if (prev == float.NegativeInfinity)
        {
            prev = last - duration;
            next = first;
            intervalIndex = count - 1;
        }
        else
        {
            int rank = 0;
            for (int i = 0; i < markers.Length; ++i)
            {
                if (!string.Equals(markers[i].Name, name, StringComparison.Ordinal)) continue;
                float mt = markers[i].Time;
                if (float.IsFinite(mt) && mt < prev) rank++;
            }
            intervalIndex = rank;
            if (next == float.PositiveInfinity)
                next = first + duration;
        }
        float span = next - prev;
        if (!(span > 1e-8f)) return 0f;
        return Math.Clamp((t - prev) / span, 0f, 1f);
    }

    private static void FindFollowerInterval(SyncMarker[] markers, string name, float duration, int intervalIndex, out float start, out float end)
    {
        start = 0f;
        end = duration;
        if (markers == null || duration <= 0f) return;

        int count = 0;
        float minTime = float.PositiveInfinity;
        for (int i = 0; i < markers.Length; ++i)
        {
            if (!string.Equals(markers[i].Name, name, StringComparison.Ordinal)) continue;
            float mt = markers[i].Time;
            if (!float.IsFinite(mt)) continue;
            count++;
            if (mt < minTime) minTime = mt;
        }
        if (count == 0 || !float.IsFinite(minTime)) return;

        int targetRank = ((intervalIndex % count) + count) % count;
        // 零 GC 选择第 targetRank 小的同名标记时间及其后继标记时间。
        float lowerBound = float.NegativeInfinity;
        float chosen = minTime;
        for (int step = 0; step <= targetRank; ++step)
        {
            float best = float.PositiveInfinity;
            for (int i = 0; i < markers.Length; ++i)
            {
                if (!string.Equals(markers[i].Name, name, StringComparison.Ordinal)) continue;
                float mt = markers[i].Time;
                if (float.IsFinite(mt) && mt > lowerBound && mt < best)
                    best = mt;
            }
            if (!float.IsFinite(best)) break;
            chosen = best;
            lowerBound = best;
        }

        float next = float.PositiveInfinity;
        for (int i = 0; i < markers.Length; ++i)
        {
            if (!string.Equals(markers[i].Name, name, StringComparison.Ordinal)) continue;
            float mt = markers[i].Time;
            if (float.IsFinite(mt) && mt > chosen && mt < next)
                next = mt;
        }
        start = chosen;
        end = float.IsFinite(next) ? next : minTime + duration;
    }

    /// <summary>按 Leader 的同步标记相位与区间序数计算 Follower 的采样秒时间；无共享标记时按归一化时间线性映射。</summary>
    private static float ComputeFollowerTime(in SampleEntry leader, in SampleEntry follower, float leaderTime, float normalizedTime)
    {
        float fDuration = follower.Clip?.Duration ?? 0f;
        if (fDuration <= 0f) return 0f;
        float lDuration = leader.Clip?.Duration ?? 0f;
        if (lDuration <= 0f) return Wrap01(normalizedTime) * fDuration;

        var lm = leader.Markers;
        var fm = follower.Markers;
        if (lm != null && fm != null)
        {
            for (int i = 0; i < lm.Length; ++i)
            {
                string name = lm[i].Name;
                if (string.IsNullOrEmpty(name)) continue;
                if (IndexOfMarkerName(fm, name) < 0) continue;
                float phase = ComputeMarkerPhase(lm, name, leaderTime, lDuration, out int intervalIndex);
                FindFollowerInterval(fm, name, fDuration, intervalIndex, out float fStart, out float fEnd);
                float ft = fStart + phase * (fEnd - fStart);
                ft %= fDuration;
                if (ft < 0f) ft += fDuration;
                return ft;
            }
        }
        return Wrap01(normalizedTime) * fDuration;
    }

    /// <summary>把归一化推进区间单调展开为 Follower 剪辑秒区间（避免跨 Marker 时间倒流或跨循环虚增整周期）。</summary>
    private static void ComputeFollowerEventSpan(
        in SampleEntry leader, in SampleEntry follower,
        float prevNormalized, float currentNormalized,
        out float prevTime, out float currTime)
    {
        float fDuration = follower.Clip?.Duration ?? 0f;
        if (fDuration <= 0f || !float.IsFinite(prevNormalized) || !float.IsFinite(currentNormalized) || !(currentNormalized > prevNormalized))
        {
            prevTime = 0f;
            currTime = 0f;
            return;
        }
        float deltaNorm = currentNormalized - prevNormalized;
        float fullLoops = MathF.Floor(deltaNorm);
        float prevLeaderT = SampleTime(leader, prevNormalized);
        float currLeaderT = SampleTime(leader, currentNormalized);
        float prevMod = ComputeFollowerTime(leader, follower, prevLeaderT, prevNormalized);
        float currMod = ComputeFollowerTime(leader, follower, currLeaderT, currentNormalized);
        float forwardDelta = currMod - prevMod;
        if (forwardDelta < -1e-6f) forwardDelta += fDuration;
        if (forwardDelta < 0f) forwardDelta = 0f;
        prevTime = prevMod;
        currTime = prevMod + fullLoops * fDuration + forwardDelta;
    }

    /// <summary>
    /// 求值混合姿态（零 GC）：<paramref name="scratch"/> 需预分配至少 2 * JointCount 容量。
    /// </summary>
    public void Evaluate(Skeleton skeleton, float parameter, float normalizedTime, Span<JointLocalPose> dstPose, PoseBuffer scratch)
    {
        ArgumentNullException.ThrowIfNull(skeleton);
        if (scratch == null)
            throw new ArgumentNullException(nameof(scratch), "BlendSpace1D.Evaluate 需要预分配 PoseBuffer（稳态 0 B GC 热路径）");
        int n = skeleton.JointCount;
        if (m_entries.Length == 0)
        {
            AnimationSampler.FillBindPose(skeleton, dstPose);
            return;
        }

        LocateBracket(parameter, out int lo, out int hi, out float alpha);
        if (lo == hi)
        {
            SampleEntry single = m_entries[lo];
            AnimationSampler.SampleClip(single.Clip, skeleton, SampleTime(single, normalizedTime), dstPose);
            return;
        }

        bool highIsLeader = alpha >= 0.5f;
        int leaderIdx = highIsLeader ? hi : lo;
        int followerIdx = highIsLeader ? lo : hi;
        SampleEntry leader = m_entries[leaderIdx];
        SampleEntry follower = m_entries[followerIdx];
        float leaderTime = SampleTime(leader, normalizedTime);
        float followerTime = ComputeFollowerTime(leader, follower, leaderTime, normalizedTime);

        Span<JointLocalPose> poseLo = scratch.Slice(0, n);
        Span<JointLocalPose> poseHi = scratch.Slice(n, n);
        if (highIsLeader)
        {
            AnimationSampler.SampleClip(m_entries[lo].Clip, skeleton, followerTime, poseLo);
            AnimationSampler.SampleClip(m_entries[hi].Clip, skeleton, leaderTime, poseHi);
        }
        else
        {
            AnimationSampler.SampleClip(m_entries[lo].Clip, skeleton, leaderTime, poseLo);
            AnimationSampler.SampleClip(m_entries[hi].Clip, skeleton, followerTime, poseHi);
        }
        AnimationSampler.BlendPoses(poseLo, poseHi, alpha, dstPose);
    }

    /// <summary>
    /// 收集 (prevNormalizedTime, currentNormalizedTime] 区间内的事件：
    /// - <see cref="EventFilterMode.DominantOnly"/>：仅主权重（&gt;= 0.5）剪辑派发；
    /// - <see cref="EventFilterMode.All"/>：两侧非零权重剪辑都派发（Follower 时间经同步标记映射）。
    /// 稳态零 GC 分配（仅写入调用方预分配的 events 列表）。
    /// </summary>
    public void CollectEvents(float parameter, float prevNormalizedTime, float currentNormalizedTime, List<AnimationEvent> outEvents)
    {
        if (outEvents == null || m_entries.Length == 0) return;
        if (!(currentNormalizedTime > prevNormalizedTime) ||
            !float.IsFinite(prevNormalizedTime) || !float.IsFinite(currentNormalizedTime))
            return;

        LocateBracket(parameter, out int lo, out int hi, out float alpha);
        if (lo == hi)
        {
            EmitSampleEvents(m_entries[lo], m_entries[lo], true, prevNormalizedTime, currentNormalizedTime, outEvents);
            return;
        }

        bool highIsLeader = alpha >= 0.5f;
        int leaderIdx = highIsLeader ? hi : lo;
        int followerIdx = highIsLeader ? lo : hi;
        EmitSampleEvents(m_entries[leaderIdx], m_entries[leaderIdx], true, prevNormalizedTime, currentNormalizedTime, outEvents);
        if (EventFilterMode == EventFilterMode.All)
        {
            float followerWeight = followerIdx == lo ? 1f - alpha : alpha;
            if (followerWeight > 0f)
                EmitSampleEvents(m_entries[followerIdx], m_entries[leaderIdx], false, prevNormalizedTime, currentNormalizedTime, outEvents);
        }
    }

    private static void EmitSampleEvents(
        in SampleEntry sample,
        in SampleEntry leader,
        bool isLeader,
        float prevNormalized,
        float currentNormalized,
        List<AnimationEvent> output)
    {
        AnimationClip clip = sample.Clip;
        if (clip == null || clip.Events == null || clip.Events.Length == 0) return;
        float duration = clip.Duration;
        if (duration <= 0f) return;
        float prevTime;
        float currTime;
        if (isLeader)
        {
            prevTime = prevNormalized * duration;
            currTime = currentNormalized * duration;
        }
        else if (ReferenceEquals(sample.Clip, leader.Clip))
        {
            prevTime = prevNormalized * duration;
            currTime = currentNormalized * duration;
        }
        else
        {
            ComputeFollowerEventSpan(leader, sample, prevNormalized, currentNormalized, out prevTime, out currTime);
        }
        EmitClipEvents(clip, prevTime, currTime, output);
    }

    private static void EmitClipEvents(AnimationClip clip, float prevTime, float currTime, List<AnimationEvent> output)
    {
        var events = clip.Events;
        if (events == null || events.Length == 0) return;
        float duration = clip.Duration;
        if (!(duration > 0f) || !(currTime > prevTime) || !float.IsFinite(prevTime) || !float.IsFinite(currTime)) return;
        float span = currTime - prevTime;
        const float MaxSpanSeconds = 60f;
        if (span > MaxSpanSeconds)
        {
            prevTime = currTime - MaxSpanSeconds;
            span = MaxSpanSeconds;
        }

        float covered = 0f;
        int guard = 0;
        while (covered < span - 1e-7f && guard++ < 512)
        {
            float windowStart = prevTime + covered;
            double cycle = Math.Floor(windowStart / duration);
            float cycleStart = (float)(cycle * duration);
            float cycleEnd = cycleStart + duration;
            float windowEnd = MathF.Min(prevTime + span, cycleEnd);
            if (windowEnd <= windowStart) windowEnd = MathF.Min(prevTime + span, windowStart + duration);
            int startIdx = output.Count;
            for (int i = 0; i < events.Length; ++i)
            {
                float evTime = cycleStart + events[i].Time;
                if (evTime >= windowStart && evTime < windowEnd)
                    output.Add(events[i]);
            }
            SortSlice(output, startIdx);
            float advance = windowEnd - windowStart;
            if (!(advance > 1e-7f)) break;
            covered += advance;
        }
    }

    private static void SortSlice(List<AnimationEvent> list, int startIndex)
    {
        for (int i = startIndex + 1; i < list.Count; ++i)
        {
            AnimationEvent key = list[i];
            int j = i - 1;
            while (j >= startIndex && list[j].Time > key.Time)
            {
                list[j + 1] = list[j];
                --j;
            }
            list[j + 1] = key;
        }
    }
}
