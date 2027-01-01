using System;

namespace Cascaded.Animation;

/// <summary>
/// 区间状态通知定义（ANIM-03 D4）：在剪辑时间轴 [StartTime, EndTime) 内激活。
/// 命名与用途示例：HitboxActive（攻击判定框）、Invulnerable（无敌帧）。
/// 既作为 <see cref="AnimMontage.NotifyStates"/> 的资产数据，也可纯代码构造。
/// </summary>
public sealed class AnimNotifyState
{
    public string Name = string.Empty;
    public float StartTime;
    public float EndTime;

    public AnimNotifyState() { }

    public AnimNotifyState(string name, float startTime, float endTime)
    {
        Name = name ?? string.Empty;
        StartTime = startTime;
        EndTime = endTime;
    }
}

/// <summary>
/// 区间状态通知生命周期跟踪器（ANIM-03 D4）：预分配固定数组管理活跃区间，0 GC。
/// 生命周期：新进入区间发 Begin，驻留发 Tick(dt, normalizedProgress)，离开区间发 End；
/// <see cref="FlushInterrupted"/> 保证：无论 Montage 被新 Montage 顶掉、Stop()、跨 Section 跳出区间
/// 还是角色销毁，都按确定性顺序（槽位索引升序）补发 End，确保 Hitbox / 无敌帧永不泄漏。
/// </summary>
public sealed class NotifyStateTracker
{
    private struct Slot
    {
        public string Name;
        public float StartTime;
        public float EndTime;
        public bool Active;
    }

    private Slot[] m_slots;
    private int m_count;
    private int m_activeCount;
    private Action<string> m_onBegin;
    private Action<string, float, float> m_onTick;
    private Action<string> m_onEnd;

    public int Capacity => m_slots.Length;
    public int StateCount => m_count;
    public int ActiveCount => m_activeCount;

    public NotifyStateTracker(int capacity = 16)
    {
        m_slots = new Slot[capacity > 0 ? capacity : 1];
    }

    public void SetCallbacks(Action<string> onBegin, Action<string, float, float> onTick = null, Action<string> onEnd = null)
    {
        m_onBegin = onBegin;
        m_onTick = onTick;
        m_onEnd = onEnd;
    }

    /// <summary>装载通知区间表（预分配容量内零 GC；超出容量仅在重配置时按 2 倍扩容）。</summary>
    public void Configure(AnimNotifyState[] states)
    {
        int n = states?.Length ?? 0;
        if (n > m_slots.Length)
            Array.Resize(ref m_slots, n);
        m_count = n;
        m_activeCount = 0;
        for (int i = 0; i < n; ++i)
        {
            var def = states[i];
            ref Slot slot = ref m_slots[i];
            slot.Name = def?.Name ?? string.Empty;
            slot.StartTime = def != null ? def.StartTime : 0f;
            slot.EndTime = def != null ? def.EndTime : 0f;
            slot.Active = false;
        }
    }

    public void Clear()
    {
        m_count = 0;
        m_activeCount = 0;
    }

    /// <summary>
    /// 以当前剪辑时间推进通知区间判定：进入区间 Begin（随后同帧 Tick），驻留 Tick，离开区间 End。
    /// 半开区间 [StartTime, EndTime)；EndTime &lt;= StartTime 视为永不激活。
    /// </summary>
    public void Update(float time, float deltaSeconds)
    {
        for (int i = 0; i < m_count; ++i)
        {
            ref Slot slot = ref m_slots[i];
            bool nowActive = time >= slot.StartTime && time < slot.EndTime;
            if (nowActive && !slot.Active)
            {
                slot.Active = true;
                m_activeCount++;
                m_onBegin?.Invoke(slot.Name);
            }
            if (nowActive)
            {
                float span = slot.EndTime - slot.StartTime;
                float progress = span > 1e-6f ? Math.Clamp((time - slot.StartTime) / span, 0f, 1f) : 1f;
                m_onTick?.Invoke(slot.Name, deltaSeconds, progress);
            }
            else if (slot.Active)
            {
                slot.Active = false;
                m_activeCount--;
                m_onEnd?.Invoke(slot.Name);
            }
        }
    }

    /// <summary>
    /// 必 End 收尾：对所有当前活跃区间按槽位索引升序补发 End 并清零活跃计数。
    /// 可重复调用（幂等）。
    /// </summary>
    public void FlushInterrupted()
    {
        for (int i = 0; i < m_count; ++i)
        {
            ref Slot slot = ref m_slots[i];
            if (!slot.Active) continue;
            slot.Active = false;
            m_activeCount--;
            m_onEnd?.Invoke(slot.Name);
        }
        m_activeCount = 0;
    }

    public bool IsActive(int index) => index >= 0 && index < m_count && m_slots[index].Active;

    public string GetName(int index) => index >= 0 && index < m_count ? m_slots[index].Name : string.Empty;
}
