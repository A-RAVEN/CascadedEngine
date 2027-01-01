using System;
using System.Numerics;
using Scripting.Managed.Assets;

namespace Cascaded.Animation;

/// <summary>Montage 分段定义：剪辑时间轴上的命名区间 [StartTime, EndTime] 与播放速率缩放。</summary>
public sealed class MontageSection
{
    public string Name = string.Empty;
    public float StartTime;
    public float EndTime;
    public float RateScale = 1f;
    /// <summary>可选的段级剪辑覆盖（双写 AssetRef；为空时回退 Montage 顶层 Clip）。</summary>
    public AssetRef<AnimationClip> Clip;
}

/// <summary>
/// 动画蒙太奇资产（ANIM-03 D4）：独立 [AssetType] .montage JSON 资产（支持 AssetRef&lt;AnimationClip&gt; 双写引用，
/// 原生参与 PKG-02 --prune-assets 传递闭包裁剪），亦支持纯代码构造（<see cref="SetCodeClip"/> / <see cref="CreateCodeFirst"/>）。
/// 支持分段 Sections、连招 JumpToSection、自定义 BlendIn/BlendOut 与自动回退底座状态机。
/// </summary>
[AssetType("cascaded.animation.montage", Version = 1, Extension = ".montage")]
public sealed partial class AnimMontage
{
    public string Name = string.Empty;
    public AssetRef<AnimationClip> Clip;
    public MontageSection[] Sections = Array.Empty<MontageSection>();
    public AnimNotifyState[] NotifyStates = Array.Empty<AnimNotifyState>();
    public float BlendIn = 0.1f;
    public float BlendOut = 0.15f;
    public bool Loop = false;

    private AnimationClip m_codeClip;

    public AnimMontage() { }

    /// <summary>纯代码构造时直接绑定运行时剪辑（不参与资产序列化）。</summary>
    public void SetCodeClip(AnimationClip clip) => m_codeClip = clip;

    public AnimationClip GetCodeClip() => m_codeClip;

    /// <summary>纯代码构造一个仅含隐式整段 section 的 Montage。</summary>
    public static AnimMontage CreateCodeFirst(string name, AnimationClip clip, float blendIn = 0.05f, float blendOut = 0.15f)
    {
        var montage = new AnimMontage
        {
            Name = name ?? string.Empty,
            BlendIn = blendIn,
            BlendOut = blendOut,
            Sections = Array.Empty<MontageSection>(),
            NotifyStates = Array.Empty<AnimNotifyState>(),
        };
        montage.SetCodeClip(clip);
        return montage;
    }

    /// <summary>添加命名分段（代码构造，返回自身便于链式调用）。</summary>
    public AnimMontage AddSection(string name, float startTime, float endTime, float rateScale = 1f)
    {
        var next = new MontageSection[(Sections?.Length ?? 0) + 1];
        if (Sections != null) Array.Copy(Sections, next, Sections.Length);
        next[next.Length - 1] = new MontageSection
        {
            Name = name ?? string.Empty,
            StartTime = startTime,
            EndTime = endTime,
            RateScale = float.IsFinite(rateScale) && rateScale > 0f ? rateScale : 1f,
        };
        Sections = next;
        return this;
    }

    /// <summary>添加区间状态通知（代码构造，返回自身便于链式调用）。</summary>
    public AnimMontage AddNotifyState(string name, float startTime, float endTime)
    {
        var next = new AnimNotifyState[(NotifyStates?.Length ?? 0) + 1];
        if (NotifyStates != null) Array.Copy(NotifyStates, next, NotifyStates.Length);
        next[next.Length - 1] = new AnimNotifyState(name, startTime, endTime);
        NotifyStates = next;
        return this;
    }
}

/// <summary>
/// Montage 播放槽（ANIM-03 D4）：播放/打断/分段跳转/停止与播毕自动 BlendOut 归还底座姿态，
/// 并驱动 <see cref="NotifyStateTracker"/> 保证拦截时必补发 End。稳态推进与姿态混合零 GC 分配。
/// </summary>
public sealed class MontageSlot : IDisposable
{
    public const int DefaultNotifyCapacity = 32;

    private readonly AnimationSamplingCursors m_cursors = new();
    private JointLocalPose[] m_clipPose = Array.Empty<JointLocalPose>();
    private AnimationClip m_baseClip;
    private int m_sectionIndex = -1;
    private float m_elapsedSincePlay;
    private float m_blendIn;
    private float m_blendOut;
    private bool m_stopping;
    private float m_stopBlendOutTotal;
    private float m_stopBlendOutElapsed;
    private float m_weightAtStop;
    private bool m_disposed;

    public string SlotName { get; }
    public Skeleton Skeleton { get; private set; }
    public NotifyStateTracker NotifyStates { get; }
    /// <summary>资产模式下按 AssetRef&lt;AnimationClip&gt; 解析运行时剪辑的可选回调（纯代码构造无需设置）。</summary>
    public Func<AssetRef<AnimationClip>, AnimationClip> ClipResolver { get; set; }

    public AnimMontage CurrentMontage { get; private set; }
    public AnimationClip CurrentClip { get; private set; }
    public bool IsPlaying { get; private set; }
    public bool IsStopping => m_stopping;
    public float CurrentTime { get; private set; }
    public float Weight { get; private set; }
    public float Rate { get; private set; } = 1f;

    public MontageSlot(string slotName = "DefaultSlot", int notifyCapacity = DefaultNotifyCapacity)
    {
        SlotName = string.IsNullOrEmpty(slotName) ? "DefaultSlot" : slotName;
        NotifyStates = new NotifyStateTracker(notifyCapacity > 0 ? notifyCapacity : DefaultNotifyCapacity);
    }

    public MontageSlot(string slotName, Skeleton skeleton, int notifyCapacity = DefaultNotifyCapacity)
        : this(slotName, notifyCapacity)
    {
        SetSkeleton(skeleton);
    }

    public void SetSkeleton(Skeleton skeleton)
    {
        Skeleton = skeleton;
        int n = skeleton?.JointCount ?? 0;
        if (m_clipPose.Length < n)
            m_clipPose = new JointLocalPose[n];
    }

    public void SetNotifyCallbacks(Action<string> onBegin, Action<string, float, float> onTick = null, Action<string> onEnd = null) =>
        NotifyStates.SetCallbacks(onBegin, onTick, onEnd);

    public string CurrentSectionName
    {
        get
        {
            var sections = CurrentMontage?.Sections;
            if (sections != null && m_sectionIndex >= 0 && m_sectionIndex < sections.Length)
                return sections[m_sectionIndex]?.Name ?? string.Empty;
            return string.Empty;
        }
    }

    public float CurrentSectionStart
    {
        get
        {
            var sections = CurrentMontage?.Sections;
            if (sections != null && m_sectionIndex >= 0 && m_sectionIndex < sections.Length)
                return sections[m_sectionIndex]?.StartTime ?? 0f;
            return 0f;
        }
    }

    public float CurrentSectionEnd
    {
        get
        {
            var sections = CurrentMontage?.Sections;
            if (sections != null && m_sectionIndex >= 0 && m_sectionIndex < sections.Length)
            {
                var section = sections[m_sectionIndex];
                if (section != null && section.EndTime > section.StartTime) return section.EndTime;
            }
            return CurrentClip?.Duration ?? 0f;
        }
    }

    public float SectionDuration => MathF.Max(0f, CurrentSectionEnd - CurrentSectionStart);

    public float Progress
    {
        get
        {
            float span = SectionDuration;
            if (!(span > 1e-6f)) return 0f;
            return Math.Clamp((CurrentTime - CurrentSectionStart) / span, 0f, 1f);
        }
    }

    public float BlendOutRemaining => m_stopping ? MathF.Max(0f, m_stopBlendOutTotal - m_stopBlendOutElapsed) : 0f;

    public int ActiveNotifyStateCount => NotifyStates.ActiveCount;

    /// <summary>播放 Montage（剪辑来自纯代码绑定 <see cref="AnimMontage.GetCodeClip"/> 或 ClipResolver）。</summary>
    public bool Play(AnimMontage montage, string startSection = null, float rate = 1f)
    {
        if (montage == null)
        {
            Stop(0f);
            return false;
        }
        AnimationClip clip = montage.GetCodeClip();
        if (clip == null && ClipResolver != null)
        {
            clip = ClipResolver(montage.Clip);
        }
        return Play(montage, clip, startSection, rate);
    }

    /// <summary>播放 Montage（显式提供剪辑）。重复调用会打断旧 Montage 并立即为旧活跃 NotifyState 补发 End。</summary>
    public bool Play(AnimMontage montage, AnimationClip clip, string startSection = null, float rate = 1f)
    {
        if (m_disposed) return false;
        if (montage == null || clip == null)
        {
            Stop(0f);
            return false;
        }

        // 必 End 契约：旧 Montage 被新 Montage 顶掉前立即补发全部活跃 NotifyState.End()。
        NotifyStates.FlushInterrupted();

        CurrentMontage = montage;
        m_baseClip = clip;
        CurrentClip = clip;
        m_blendIn = float.IsFinite(montage.BlendIn) && montage.BlendIn > 0f ? montage.BlendIn : 0f;
        m_blendOut = float.IsFinite(montage.BlendOut) && montage.BlendOut > 0f ? montage.BlendOut : 0f;
        Rate = float.IsFinite(rate) && rate > 0f ? rate : 1f;
        m_stopping = false;
        m_stopBlendOutTotal = 0f;
        m_stopBlendOutElapsed = 0f;
        m_elapsedSincePlay = 0f;
        IsPlaying = true;

        var sections = montage.Sections;
        int idx = -1;
        if (sections != null && sections.Length > 0)
        {
            if (!string.IsNullOrEmpty(startSection))
            {
                for (int i = 0; i < sections.Length; ++i)
                {
                    if (sections[i] != null && string.Equals(sections[i].Name, startSection, StringComparison.Ordinal))
                    {
                        idx = i;
                        break;
                    }
                }
            }
            if (idx < 0) idx = 0;
        }
        m_sectionIndex = idx;
        CurrentClip = ResolveSectionClip(idx);
        CurrentTime = CurrentSectionStart;
        NotifyStates.Configure(montage.NotifyStates);
        Weight = m_blendIn > 0f ? 0f : 1f;
        NotifyStates.Update(CurrentTime, 0f);
        return true;
    }

    /// <summary>连招跳转：跳到指定命名 Section 起点；旧区间活跃 NotifyState 立即补发 End（必 End 契约）。</summary>
    public bool JumpToSection(string sectionName)
    {
        if (m_disposed || !IsPlaying || m_stopping || CurrentMontage == null || string.IsNullOrEmpty(sectionName))
            return false;
        var sections = CurrentMontage.Sections;
        if (sections == null || sections.Length == 0) return false;
        int idx = -1;
        for (int i = 0; i < sections.Length; ++i)
        {
            if (sections[i] != null && string.Equals(sections[i].Name, sectionName, StringComparison.Ordinal))
            {
                idx = i;
                break;
            }
        }
        if (idx < 0) return false;

        NotifyStates.FlushInterrupted();
        m_sectionIndex = idx;
        CurrentClip = ResolveSectionClip(idx);
        CurrentTime = CurrentSectionStart;
        NotifyStates.Update(CurrentTime, 0f);
        return true;
    }

    /// <summary>
    /// 停止 Montage：立即补发全部活跃 NotifyState.End()（必 End 契约）。
    /// <paramref name="blendOutSeconds"/> &lt;= 0 立即退出；&gt; 0 在冻结姿态上淡出权重后退出。
    /// </summary>
    public void Stop(float blendOutSeconds = 0f)
    {
        if (m_disposed || !IsPlaying) return;
        NotifyStates.FlushInterrupted();
        if (!(blendOutSeconds > 0f) || !float.IsFinite(blendOutSeconds))
        {
            Finish();
            return;
        }
        m_stopping = true;
        m_stopBlendOutTotal = blendOutSeconds;
        m_stopBlendOutElapsed = 0f;
        m_weightAtStop = Weight;
    }

    /// <summary>推进 Montage 时间与 NotifyState：播至末尾在最后 BlendOut 窗口内权重归零并退出。</summary>
    public void Advance(float deltaSeconds)
    {
        if (!IsPlaying || m_disposed) return;
        if (!(deltaSeconds > 0f) || !float.IsFinite(deltaSeconds)) deltaSeconds = 0f;

        if (m_stopping)
        {
            if (deltaSeconds > 0f)
            {
                m_stopBlendOutElapsed += deltaSeconds;
                if (m_stopBlendOutTotal <= 0f || m_stopBlendOutElapsed >= m_stopBlendOutTotal)
                {
                    Finish();
                }
                else
                {
                    float remain = 1f - Math.Clamp(m_stopBlendOutElapsed / m_stopBlendOutTotal, 0f, 1f);
                    Weight = Math.Clamp(m_weightAtStop * remain, 0f, 1f);
                }
            }
            return;
        }

        m_elapsedSincePlay += deltaSeconds;
        float remainingWall = deltaSeconds * Rate;
        if (remainingWall > 1e-7f)
        {
            int guard = 0;
            while (remainingWall > 1e-7f && IsPlaying && guard++ < 16)
            {
                float sectionRate = CurrentSectionRateScale;
                float sectionEnd = CurrentSectionEnd;
                float toEndClip = MathF.Max(0f, sectionEnd - CurrentTime);
                float advanceClip = remainingWall * sectionRate;
                if (toEndClip > advanceClip)
                {
                    CurrentTime += advanceClip;
                    remainingWall = 0f;
                }
                else
                {
                    remainingWall -= toEndClip / sectionRate;
                    CurrentTime = sectionEnd;
                    var sections = CurrentMontage?.Sections;
                    int sectionCount = sections?.Length ?? 0;
                    if (sectionCount > 0 && m_sectionIndex >= 0 && m_sectionIndex + 1 < sectionCount)
                    {
                        int nextIdx = m_sectionIndex + 1;
                        AnimationClip prevClip = CurrentClip;
                        AnimationClip nextClip = ResolveSectionClip(nextIdx);
                        float nextStart = sections[nextIdx]?.StartTime ?? 0f;
                        bool contiguousSameClip = ReferenceEquals(prevClip, nextClip) &&
                                                  MathF.Abs(nextStart - sectionEnd) <= 1e-4f;
                        if (!contiguousSameClip)
                            NotifyStates.FlushInterrupted();
                        m_sectionIndex = nextIdx;
                        CurrentClip = nextClip;
                        CurrentTime = CurrentSectionStart;
                    }
                    else if (CurrentMontage != null && CurrentMontage.Loop)
                    {
                        NotifyStates.FlushInterrupted();
                        m_sectionIndex = sectionCount > 0 ? 0 : -1;
                        CurrentClip = ResolveSectionClip(m_sectionIndex);
                        CurrentTime = CurrentSectionStart;
                    }
                    else
                    {
                        Finish();
                        return;
                    }
                }
            }
            if (!IsPlaying) return;
            NotifyStates.Update(CurrentTime, deltaSeconds);
        }
        else
        {
            NotifyStates.Update(CurrentTime, 0f);
        }

        float w = 1f;
        if (m_blendIn > 0f)
            w = Math.Min(w, Math.Clamp(m_elapsedSincePlay / m_blendIn, 0f, 1f));
        if (m_blendOut > 0f)
        {
            float remainingToEnd = GetRemainingTimeToEnd();
            if (remainingToEnd < m_blendOut)
                w = Math.Min(w, Math.Clamp(remainingToEnd / m_blendOut, 0f, 1f));
        }
        Weight = Math.Clamp(w, 0f, 1f);
    }

    /// <summary>姿态混合：底座姿态与当前 Montage 剪辑按槽权重混合；未播放/权重 0 时直接透传底座姿态。</summary>
    public void Evaluate(ReadOnlySpan<JointLocalPose> basePose, Span<JointLocalPose> dstPose)
    {
        int n = Math.Min(basePose.Length, dstPose.Length);
        if (n <= 0) return;
        if (!IsPlaying || CurrentClip == null || Weight <= 0f || Skeleton == null || m_clipPose.Length < n)
        {
            for (int i = 0; i < n; ++i) dstPose[i] = basePose[i];
            return;
        }
        Span<JointLocalPose> clipPose = m_clipPose.AsSpan(0, n);
        AnimationSampler.SampleClip(CurrentClip, Skeleton, CurrentTime, clipPose, m_cursors);
        if (Weight >= 1f)
        {
            for (int i = 0; i < n; ++i) dstPose[i] = clipPose[i];
            return;
        }
        AnimationSampler.BlendPoses(basePose, clipPose, Weight, dstPose);
    }

    private float CurrentSectionRateScale
    {
        get
        {
            var sections = CurrentMontage?.Sections;
            if (sections != null && m_sectionIndex >= 0 && m_sectionIndex < sections.Length)
            {
                float rs = sections[m_sectionIndex]?.RateScale ?? 1f;
                if (float.IsFinite(rs) && rs > 1e-4f) return rs;
            }
            return 1f;
        }
    }

    private AnimationClip ResolveSectionClip(int sectionIdx)
    {
        var sections = CurrentMontage?.Sections;
        if (sections != null && sectionIdx >= 0 && sectionIdx < sections.Length)
        {
            var sec = sections[sectionIdx];
            if (sec != null && !sec.Clip.IsEmpty && ClipResolver != null)
            {
                var resolved = ClipResolver(sec.Clip);
                if (resolved != null) return resolved;
            }
        }
        return m_baseClip;
    }

    private float GetRemainingTimeToEnd()
    {
        var montage = CurrentMontage;
        if (montage == null) return 0f;
        if (montage.Loop) return float.PositiveInfinity;
        float remaining = MathF.Max(0f, CurrentSectionEnd - CurrentTime);
        var sections = montage.Sections;
        if (sections != null && sections.Length > 0 && m_sectionIndex >= 0)
        {
            for (int i = m_sectionIndex + 1; i < sections.Length; ++i)
            {
                var s = sections[i];
                if (s != null && s.EndTime > s.StartTime) remaining += s.EndTime - s.StartTime;
            }
        }
        return remaining;
    }

    private void Finish()
    {
        NotifyStates.FlushInterrupted();
        NotifyStates.Clear();
        IsPlaying = false;
        Weight = 0f;
        CurrentTime = 0f;
        CurrentMontage = null;
        CurrentClip = null;
        m_sectionIndex = -1;
        m_stopping = false;
        m_stopBlendOutTotal = 0f;
        m_stopBlendOutElapsed = 0f;
        m_weightAtStop = 0f;
        m_elapsedSincePlay = 0f;
    }

    /// <summary>角色销毁 / 槽释放：确定性补发全部活跃 NotifyState.End() 并清理回调。</summary>
    public void Dispose()
    {
        if (m_disposed) return;
        if (IsPlaying) Stop(0f);
        NotifyStates.FlushInterrupted();
        NotifyStates.Clear();
        NotifyStates.SetCallbacks(null, null, null);
        m_disposed = true;
    }
}
