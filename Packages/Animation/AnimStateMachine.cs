using System;
using System.Collections.Generic;
using System.Globalization;
using System.Runtime.CompilerServices;
using Scripting.Managed;
using Scripting.Managed.Assets;

namespace Cascaded.Animation;

/// <summary>
/// 单帧 / 短缓冲自动清零的动画状态机触发器（ANIM-03 D1）：
/// - <see cref="Set()"/> 后立即生效；<see cref="BufferSeconds"/> 为 0 时仅当前帧有效；
/// - 配置 <see cref="BufferSeconds"/> &gt; 0 时在缓冲窗口内保持有效；
/// - <see cref="Consume"/> 立即消费并清零，<see cref="Tick"/> 推进时间并在过期后自动清零，
///   杜绝输入延迟误触发。
/// </summary>
public struct AnimTrigger
{
    public float BufferSeconds;
    private float m_timeLeft;
    private bool m_active;

    public bool IsSet => m_active;

    public float RemainingSeconds => m_active ? (m_timeLeft > 0f ? m_timeLeft : 0f) : 0f;

    public void Set()
    {
        m_active = true;
        m_timeLeft = BufferSeconds > 0f ? BufferSeconds : 0f;
    }

    public void Set(float bufferSeconds)
    {
        m_active = true;
        m_timeLeft = bufferSeconds > 0f ? bufferSeconds : 0f;
    }

    public bool Consume()
    {
        if (!m_active) return false;
        m_active = false;
        m_timeLeft = 0f;
        return true;
    }

    /// <summary>每帧推进：未消费的触发器在窗口过期后自动清零（BufferSeconds == 0 时下一非零 dt 即清零）。</summary>
    public void Tick(float deltaSeconds)
    {
        if (!m_active || !(deltaSeconds > 0f) || !float.IsFinite(deltaSeconds)) return;
        m_timeLeft -= deltaSeconds;
        if (m_timeLeft <= 0f)
        {
            m_active = false;
            m_timeLeft = 0f;
        }
    }

    public void Clear()
    {
        m_active = false;
        m_timeLeft = 0f;
    }
}

public enum AnimTransitionKind
{
    Transition = 0,
    AnyTransition = 1,
    ExitTransition = 2,
}

public sealed class AnimStateDefinition<TState> where TState : struct, Enum
{
    public TState State { get; }
    public string Key { get; }
    public string Name { get; }
    public bool Terminal { get; }
    public float Duration { get; }
    public AnimationClip Clip { get; }

    internal AnimStateDefinition(TState state, string key, string name, bool terminal, float duration, AnimationClip clip)
    {
        State = state;
        Key = key ?? string.Empty;
        Name = string.IsNullOrEmpty(name) ? Key : name;
        Terminal = terminal;
        Duration = duration > 0f && float.IsFinite(duration) ? duration : 0f;
        Clip = clip;
    }
}

public sealed class AnimTransitionDefinition<TState> where TState : struct, Enum
{
    public AnimTransitionKind Kind { get; }
    public TState From { get; }
    public TState To { get; }
    public Func<bool> Condition { get; }
    public float BlendSeconds { get; }
    public int Priority { get; }
    public bool CanTransitionToSelf { get; }
    public float ExitNormalizedTime { get; }
    public string ConditionExpr { get; }

    internal AnimTransitionDefinition(
        AnimTransitionKind kind,
        TState from,
        TState to,
        Func<bool> condition,
        float blendSeconds,
        int priority,
        bool canTransitionToSelf,
        float exitNormalizedTime,
        string conditionExpr)
    {
        Kind = kind;
        From = from;
        To = to;
        Condition = condition;
        BlendSeconds = blendSeconds > 0f && float.IsFinite(blendSeconds) ? blendSeconds : 0f;
        Priority = priority;
        CanTransitionToSelf = canTransitionToSelf;
        ExitNormalizedTime = float.IsFinite(exitNormalizedTime) ? Math.Clamp(exitNormalizedTime, 0f, 1f) : 0.9f;
        ConditionExpr = conditionExpr ?? string.Empty;
    }
}

/// <summary>静态拓扑体检结果：不可达状态 + 非终态无出口死胡同。</summary>
public sealed class AnimTopologyValidationResult<TState> where TState : struct, Enum
{
    public TState[] UnreachableStates { get; }
    public TState[] DeadEndStates { get; }
    public string[] Warnings { get; }
    public bool IsValid => UnreachableStates.Length == 0 && DeadEndStates.Length == 0;

    internal AnimTopologyValidationResult(TState[] unreachable, TState[] deadEnds, string[] warnings)
    {
        UnreachableStates = unreachable ?? Array.Empty<TState>();
        DeadEndStates = deadEnds ?? Array.Empty<TState>();
        Warnings = warnings ?? Array.Empty<string>();
    }
}

/// <summary>
/// 不可变声明式动画状态机拓扑定义（ANIM-03 D1）：由 <see cref="AnimStateMachine{TState}"/> 构建，
/// 可被任意数量角色运行时实例共享；热路径查询零字符串查找、零装箱、零 GC 分配。
/// </summary>
public sealed class AnimStateMachineDefinition<TState> where TState : struct, Enum
{
    private static readonly AnimTransitionDefinition<TState>[] s_emptyTransitions = Array.Empty<AnimTransitionDefinition<TState>>();

    public string Name { get; }
    public TState InitialState { get; }
    public AnimStateDefinition<TState>[] States { get; }
    /// <summary>全部转换（显式 Transition / AnyTransition / ExitTransition），按优先级降序排列。</summary>
    public AnimTransitionDefinition<TState>[] Transitions { get; }
    public AnimTransitionDefinition<TState>[] AnyTransitions { get; }
    /// <summary>按状态索引分桶的显式转换（Transition / ExitTransition），桶内按优先级降序。</summary>
    public AnimTransitionDefinition<TState>[][] TransitionsByState { get; }

    internal AnimStateMachineDefinition(
        string name,
        TState initialState,
        AnimStateDefinition<TState>[] states,
        AnimTransitionDefinition<TState>[] transitions,
        AnimTransitionDefinition<TState>[] anyTransitions,
        AnimTransitionDefinition<TState>[][] transitionsByState)
    {
        Name = name ?? string.Empty;
        InitialState = initialState;
        States = states ?? Array.Empty<AnimStateDefinition<TState>>();
        Transitions = transitions ?? s_emptyTransitions;
        AnyTransitions = anyTransitions ?? s_emptyTransitions;
        TransitionsByState = transitionsByState ?? Array.Empty<AnimTransitionDefinition<TState>[]>();
    }

    public int FindStateIndex(TState state)
    {
        var states = States;
        for (int i = 0; i < states.Length; ++i)
        {
            if (EqualityComparer<TState>.Default.Equals(states[i].State, state))
                return i;
        }
        return -1;
    }

    public string GetStateKey(TState state)
    {
        int idx = FindStateIndex(state);
        return idx >= 0 ? States[idx].Key : state.ToString();
    }

    public string GetStateName(TState state)
    {
        int idx = FindStateIndex(state);
        return idx >= 0 ? States[idx].Name : state.ToString();
    }

    public float GetStateDuration(TState state)
    {
        int idx = FindStateIndex(state);
        if (idx < 0) return 0f;
        var def = States[idx];
        if (def.Duration > 0f) return def.Duration;
        return def.Clip != null && def.Clip.Duration > 0f ? def.Clip.Duration : 0f;
    }

    public AnimationClip GetStateClip(TState state)
    {
        int idx = FindStateIndex(state);
        return idx >= 0 ? States[idx].Clip : null;
    }

    /// <summary>
    /// 静态拓扑体检：从初始状态 BFS 报告不可达状态；报告非终态且无任何出边的死胡同状态。
    /// 仅用于编辑期 / 遥测快照构建（非热路径）。
    /// </summary>
    public AnimTopologyValidationResult<TState> ValidateTopology()
    {
        int n = States.Length;
        bool[] reachable = new bool[n];
        bool[] hasOutgoing = new bool[n];
        int initialIdx = FindStateIndex(InitialState);
        if (initialIdx >= 0) reachable[initialIdx] = true;

        bool anyExists = AnyTransitions.Length > 0;
        if (anyExists)
        {
            for (int i = 0; i < AnyTransitions.Length; ++i)
            {
                int ti = FindStateIndex(AnyTransitions[i].To);
                if (ti >= 0) reachable[ti] = true;
                for (int s = 0; s < n; ++s)
                {
                    if (AnyTransitions[i].CanTransitionToSelf || !EqualityComparer<TState>.Default.Equals(States[s].State, AnyTransitions[i].To))
                        hasOutgoing[s] = true;
                }
            }
        }

        bool changed = true;
        while (changed)
        {
            changed = false;
            for (int i = 0; i < Transitions.Length; ++i)
            {
                var t = Transitions[i];
                if (t.Kind == AnimTransitionKind.AnyTransition) continue;
                int fi = FindStateIndex(t.From);
                int ti = FindStateIndex(t.To);
                if (fi >= 0) hasOutgoing[fi] = true;
                if (fi >= 0 && ti >= 0 && reachable[fi] && !reachable[ti])
                {
                    reachable[ti] = true;
                    changed = true;
                }
            }
        }

        var unreachable = new List<TState>();
        var deadEnds = new List<TState>();
        var warnings = new List<string>();
        for (int i = 0; i < n; ++i)
        {
            if (!reachable[i])
            {
                unreachable.Add(States[i].State);
                warnings.Add("Unreachable state: " + States[i].Name + " (" + States[i].Key + ")");
            }
            if (!States[i].Terminal && !hasOutgoing[i])
            {
                deadEnds.Add(States[i].State);
                warnings.Add("Dead-end state (non-terminal without outgoing transition): " + States[i].Name + " (" + States[i].Key + ")");
            }
        }
        return new AnimTopologyValidationResult<TState>(unreachable.ToArray(), deadEnds.ToArray(), warnings.ToArray());
    }
}

/// <summary>
/// 强类型声明式 C# 状态机 Builder（ANIM-03 D1）：
/// <code>
/// var sm = new AnimStateMachine&lt;Locomotion&gt;(Locomotion.Idle)
///     .State(Locomotion.Idle, "Idle")
///     .State(Locomotion.Move, "Move")
///     .Transition(Locomotion.Idle, Locomotion.Move, () =&gt; speed &gt; 0.1f, 0.15f)
///     .AnyTransition(Locomotion.Jump, () =&gt; jumpTrigger.Consume(), 0.1f, priority: 10)
///     .Build();
/// </code>
/// 条件源码文本由 <see cref="CallerArgumentExpressionAttribute"/> 自动捕获，零手写重复标注。
/// </summary>
public sealed class AnimStateMachine<TState> where TState : struct, Enum
{
    public TState InitialState { get; }
    public string Name { get; set; } = string.Empty;

    private sealed class StateBuilder
    {
        public TState State;
        public string Key;
        public string Name;
        public bool Terminal;
        public bool Declared;
        public float Duration;
        public AnimationClip Clip;
    }

    private sealed class TransitionBuilder
    {
        public AnimTransitionKind Kind;
        public TState From;
        public TState To;
        public Func<bool> Condition;
        public float BlendSeconds;
        public int Priority;
        public bool CanTransitionToSelf;
        public float ExitNormalizedTime;
        public string ConditionExpr;
        public int Order;
    }

    private readonly List<StateBuilder> m_states = new();
    private readonly List<TransitionBuilder> m_transitions = new();

    public AnimStateMachine(TState initialState)
    {
        InitialState = initialState;
        EnsureState(initialState);
    }

    private StateBuilder EnsureState(TState state)
    {
        for (int i = 0; i < m_states.Count; ++i)
        {
            if (EqualityComparer<TState>.Default.Equals(m_states[i].State, state))
                return m_states[i];
        }
        var entry = new StateBuilder
        {
            State = state,
            Key = state.ToString(),
            Name = state.ToString(),
            Terminal = false,
            Declared = false,
            Duration = 0f,
            Clip = null,
        };
        m_states.Add(entry);
        return entry;
    }

    public AnimStateMachine<TState> State(
        TState state,
        string name = null,
        bool terminal = false,
        float duration = 0f,
        AnimationClip clip = null)
    {
        var entry = EnsureState(state);
        if (!string.IsNullOrEmpty(name)) entry.Name = name;
        entry.Terminal = terminal;
        entry.Declared = true;
        if (float.IsFinite(duration) && duration > 0f) entry.Duration = duration;
        if (clip != null)
        {
            entry.Clip = clip;
            if (entry.Duration <= 0f && clip.Duration > 0f) entry.Duration = clip.Duration;
        }
        return this;
    }

    public AnimStateMachine<TState> Transition(
        TState from,
        TState to,
        Func<bool> condition,
        float blendSeconds = 0.15f,
        int priority = 0,
        [CallerArgumentExpression(nameof(condition))] string conditionExpr = "")
    {
        EnsureState(from);
        EnsureState(to);
        m_transitions.Add(new TransitionBuilder
        {
            Kind = AnimTransitionKind.Transition,
            From = from,
            To = to,
            Condition = condition,
            BlendSeconds = blendSeconds,
            Priority = priority,
            CanTransitionToSelf = true,
            ExitNormalizedTime = 0f,
            ConditionExpr = conditionExpr ?? string.Empty,
            Order = m_transitions.Count,
        });
        return this;
    }

    public AnimStateMachine<TState> AnyTransition(
        TState to,
        Func<bool> condition,
        float blendSeconds = 0.1f,
        int priority = 10,
        bool canTransitionToSelf = false,
        [CallerArgumentExpression(nameof(condition))] string conditionExpr = "")
    {
        EnsureState(to);
        m_transitions.Add(new TransitionBuilder
        {
            Kind = AnimTransitionKind.AnyTransition,
            From = to,
            To = to,
            Condition = condition,
            BlendSeconds = blendSeconds,
            Priority = priority,
            CanTransitionToSelf = canTransitionToSelf,
            ExitNormalizedTime = 0f,
            ConditionExpr = conditionExpr ?? string.Empty,
            Order = m_transitions.Count,
        });
        return this;
    }

    public AnimStateMachine<TState> ExitTransition(
        TState from,
        TState to,
        float exitNormalizedTime = 0.9f,
        float blendSeconds = 0.15f,
        Func<bool> extraCondition = null,
        int priority = 0,
        [CallerArgumentExpression(nameof(extraCondition))] string conditionExpr = "")
    {
        EnsureState(from);
        EnsureState(to);
        string expr = extraCondition != null
            ? (conditionExpr ?? string.Empty)
            : "normalizedTime >= " + exitNormalizedTime.ToString("0.###", CultureInfo.InvariantCulture);
        m_transitions.Add(new TransitionBuilder
        {
            Kind = AnimTransitionKind.ExitTransition,
            From = from,
            To = to,
            Condition = extraCondition,
            BlendSeconds = blendSeconds,
            Priority = priority,
            CanTransitionToSelf = false,
            ExitNormalizedTime = exitNormalizedTime,
            ConditionExpr = expr,
            Order = m_transitions.Count,
        });
        return this;
    }

    /// <summary>构建不可变定义；未显式声明但被转换引用的状态会自动登记。</summary>
    public AnimStateMachineDefinition<TState> Build()
    {
        int stateCount = m_states.Count;
        var states = new AnimStateDefinition<TState>[stateCount];
        for (int i = 0; i < stateCount; ++i)
        {
            var s = m_states[i];
            states[i] = new AnimStateDefinition<TState>(s.State, s.Key, s.Name, s.Terminal, s.Duration, s.Clip);
        }

        // 稳定优先级降序排序（同优先级保持声明顺序）。
        var sorted = new List<TransitionBuilder>(m_transitions);
        sorted.Sort((a, b) =>
        {
            int cmp = b.Priority.CompareTo(a.Priority);
            return cmp != 0 ? cmp : a.Order.CompareTo(b.Order);
        });

        var transitions = new AnimTransitionDefinition<TState>[sorted.Count];
        var anyList = new List<AnimTransitionDefinition<TState>>();
        var perState = new List<AnimTransitionDefinition<TState>>[stateCount];
        for (int i = 0; i < stateCount; ++i) perState[i] = new List<AnimTransitionDefinition<TState>>();

        for (int i = 0; i < sorted.Count; ++i)
        {
            var t = sorted[i];
            var def = new AnimTransitionDefinition<TState>(
                t.Kind, t.From, t.To, t.Condition, t.BlendSeconds, t.Priority,
                t.CanTransitionToSelf, t.ExitNormalizedTime, t.ConditionExpr);
            transitions[i] = def;
            if (t.Kind == AnimTransitionKind.AnyTransition)
            {
                anyList.Add(def);
            }
            else
            {
                int fromIdx = IndexOfState(states, t.From);
                if (fromIdx >= 0) perState[fromIdx].Add(def);
            }
        }

        var perStateArrays = new AnimTransitionDefinition<TState>[stateCount][];
        for (int i = 0; i < stateCount; ++i) perStateArrays[i] = perState[i].ToArray();

        return new AnimStateMachineDefinition<TState>(
            Name, InitialState, states, transitions, anyList.ToArray(), perStateArrays);
    }

    /// <summary>静态结构体检（不可达状态与无出口死胡同）。</summary>
    public AnimTopologyValidationResult<TState> ValidateTopology() => Build().ValidateTopology();

    private static int IndexOfState(AnimStateDefinition<TState>[] states, TState state)
    {
        for (int i = 0; i < states.Length; ++i)
        {
            if (EqualityComparer<TState>.Default.Equals(states[i].State, state))
                return i;
        }
        return -1;
    }
}

/// <summary>非泛型只读状态机运行态契约（供遥测与姿态管道组合使用）。</summary>
public interface IAnimStateMachineRuntime
{
    string CurrentStateKey { get; }
    string CurrentStateName { get; }
    float CurrentStateNormalizedTime { get; }
    float StateTime { get; }
    string LastFromStateKey { get; }
    string LastFromStateName { get; }
    string LastToStateKey { get; }
    string LastToStateName { get; }
    string LastConditionExpr { get; }
    float LastTransitionTime { get; }
    string LastTransitionKind { get; }
    int TransitionCount { get; }
    void AppendDebugSnapshot(AnimDebugSnapshot snapshot);
}

/// <summary>
/// 每角色可变状态机运行时实例（ANIM-03 D1）：
/// 热路径零字符串查找 / 零装箱 / 零 GC；每帧至多执行 1 次主转换（先按优先级检查 AnyTransition，
/// 再检查当前状态的 Transition / ExitTransition）。实例自身仅轻量记录最近转换，
/// 关闭监视器时永不构建快照对象。
/// </summary>
public sealed class AnimStateMachineInstance<TState> : IAnimStateMachineRuntime where TState : struct, Enum
{
    public const int RecentTransitionCapacity = 8;
    private static readonly Func<bool> s_alwaysTrue = () => true;

    private struct TransitionRecord
    {
        public string FromKey;
        public string FromName;
        public string ToKey;
        public string ToName;
        public string Condition;
        public string Kind;
        public float Time;
    }

    private readonly TransitionRecord[] m_recent = new TransitionRecord[RecentTransitionCapacity];
    private int m_recentCursor;
    private int m_recentCount;
    private int m_stateIndex;

    public AnimStateMachineDefinition<TState> Definition { get; }
    public TState CurrentState { get; private set; }
    public float Speed { get; set; } = 1f;
    public float StateTime { get; private set; }
    public float ElapsedTime { get; private set; }
    public int TransitionCount { get; private set; }

    public string CurrentStateKey => m_stateIndex >= 0 ? Definition.States[m_stateIndex].Key : CurrentState.ToString();
    public string CurrentStateName => m_stateIndex >= 0 ? Definition.States[m_stateIndex].Name : CurrentStateKey;

    public float CurrentStateDuration
    {
        get
        {
            if (m_stateIndex < 0) return 0f;
            var def = Definition.States[m_stateIndex];
            if (def.Duration > 0f) return def.Duration;
            return def.Clip != null && def.Clip.Duration > 0f ? def.Clip.Duration : 0f;
        }
    }

    public float CurrentStateNormalizedTime
    {
        get
        {
            float duration = CurrentStateDuration;
            return duration > 0f ? Math.Clamp(StateTime / duration, 0f, 1f) : 0f;
        }
    }

    public string LastFromStateKey { get; private set; } = string.Empty;
    public string LastFromStateName { get; private set; } = string.Empty;
    public string LastToStateKey { get; private set; } = string.Empty;
    public string LastToStateName { get; private set; } = string.Empty;
    public string LastConditionExpr { get; private set; } = string.Empty;
    public float LastTransitionTime { get; private set; }
    public string LastTransitionKind { get; private set; } = string.Empty;

    public AnimStateMachineInstance(AnimStateMachineDefinition<TState> definition)
    {
        Definition = definition ?? throw new ArgumentNullException(nameof(definition));
        CurrentState = definition.InitialState;
        m_stateIndex = definition.FindStateIndex(CurrentState);
    }

    public bool IsInState(TState state) => EqualityComparer<TState>.Default.Equals(CurrentState, state);

    /// <summary>
    /// 推进一帧并评估转换：每帧至多执行 1 次主转换；返回本帧是否发生转换。
    /// 热路径零分配（无字符串拼接、无装箱、无集合分配）。
    /// </summary>
    public bool Update(float deltaSeconds)
    {
        if (!(deltaSeconds > 0f) || !float.IsFinite(deltaSeconds)) deltaSeconds = 0f;
        ElapsedTime += deltaSeconds;
        StateTime += deltaSeconds * Speed;

        // 1) AnyTransition（按优先级降序，排除不可自转换的当前状态目标）。
        var any = Definition.AnyTransitions;
        for (int i = 0; i < any.Length; ++i)
        {
            AnimTransitionDefinition<TState> t = any[i];
            if (!t.CanTransitionToSelf && Definition.FindStateIndex(t.To) == m_stateIndex)
                continue;
            Func<bool> cond = t.Condition ?? s_alwaysTrue;
            if (cond())
            {
                ApplyTransition(t);
                return true;
            }
        }

        // 2) 当前状态的 Transition / ExitTransition（按优先级降序）。
        if (m_stateIndex >= 0 && m_stateIndex < Definition.TransitionsByState.Length)
        {
            var list = Definition.TransitionsByState[m_stateIndex];
            for (int i = 0; i < list.Length; ++i)
            {
                AnimTransitionDefinition<TState> t = list[i];
                if (t.Kind == AnimTransitionKind.ExitTransition)
                {
                    float duration = CurrentStateDuration;
                    float normalized = duration > 0f ? StateTime / duration : 1f;
                    if (normalized < t.ExitNormalizedTime) continue;
                }
                Func<bool> cond = t.Condition ?? s_alwaysTrue;
                if (cond())
                {
                    ApplyTransition(t);
                    return true;
                }
            }
        }
        return false;
    }

    private void ApplyTransition(in AnimTransitionDefinition<TState> t)
    {
        int fromIdx = m_stateIndex;
        string fromKey = fromIdx >= 0 ? Definition.States[fromIdx].Key : CurrentState.ToString();
        string fromName = fromIdx >= 0 ? Definition.States[fromIdx].Name : fromKey;
        int toIdx = Definition.FindStateIndex(t.To);
        string toKey = toIdx >= 0 ? Definition.States[toIdx].Key : t.To.ToString();
        string toName = toIdx >= 0 ? Definition.States[toIdx].Name : toKey;
        string kind = KindText(t.Kind);

        CurrentState = t.To;
        m_stateIndex = toIdx;
        StateTime = 0f;
        TransitionCount++;
        LastFromStateKey = fromKey;
        LastFromStateName = fromName;
        LastToStateKey = toKey;
        LastToStateName = toName;
        LastConditionExpr = t.ConditionExpr ?? string.Empty;
        LastTransitionTime = ElapsedTime;
        LastTransitionKind = kind;

        m_recent[m_recentCursor] = new TransitionRecord
        {
            FromKey = fromKey,
            FromName = fromName,
            ToKey = toKey,
            ToName = toName,
            Condition = LastConditionExpr,
            Kind = kind,
            Time = ElapsedTime,
        };
        m_recentCursor = (m_recentCursor + 1) % RecentTransitionCapacity;
        if (m_recentCount < RecentTransitionCapacity) m_recentCount++;
    }

    private static string KindText(AnimTransitionKind kind) => kind switch
    {
        AnimTransitionKind.AnyTransition => "any",
        AnimTransitionKind.ExitTransition => "exit",
        _ => "transition",
    };

    /// <summary>按需把拓扑与实时态写入快照（仅在 CLI 查询或监视器打开时调用）。</summary>
    public void AppendDebugSnapshot(AnimDebugSnapshot snapshot)
    {
        if (snapshot == null) return;
        snapshot.MachineName = Definition.Name ?? string.Empty;
        snapshot.InitialState = Definition.GetStateKey(Definition.InitialState);
        snapshot.CurrentState = CurrentStateKey;
        snapshot.CurrentStateName = CurrentStateName;
        snapshot.CurrentProgress = CurrentStateNormalizedTime;
        snapshot.Time = ElapsedTime;
        snapshot.LastFromState = LastFromStateKey;
        snapshot.LastToState = LastToStateKey;
        snapshot.LastConditionExpr = LastConditionExpr;
        snapshot.LastTransitionTime = LastTransitionTime;

        var states = Definition.States;
        for (int i = 0; i < states.Length; ++i)
        {
            bool active = i == m_stateIndex;
            snapshot.Nodes.Add(new AnimDebugNode
            {
                Key = states[i].Key,
                Name = states[i].Name,
                Terminal = states[i].Terminal,
                Active = active,
                Progress = active ? snapshot.CurrentProgress : 0f,
            });
        }

        string lastKind = LastTransitionKind ?? string.Empty;
        bool hasLast = TransitionCount > 0;
        var transitions = Definition.Transitions;
        for (int i = 0; i < transitions.Length; ++i)
        {
            var t = transitions[i];
            string kind = KindText(t.Kind);
            int fromIdx = t.Kind == AnimTransitionKind.AnyTransition ? -1 : Definition.FindStateIndex(t.From);
            int toIdx = Definition.FindStateIndex(t.To);
            string fromKey = t.Kind == AnimTransitionKind.AnyTransition ? "*" : (fromIdx >= 0 ? states[fromIdx].Key : t.From.ToString());
            string fromName = t.Kind == AnimTransitionKind.AnyTransition ? "Any" : (fromIdx >= 0 ? states[fromIdx].Name : fromKey);
            string toKey = toIdx >= 0 ? states[toIdx].Key : t.To.ToString();
            string toName = toIdx >= 0 ? states[toIdx].Name : toKey;
            bool active = hasLast && lastKind == kind && LastToStateKey == toKey &&
                          (t.Kind == AnimTransitionKind.AnyTransition || LastFromStateKey == fromKey);
            snapshot.Edges.Add(new AnimDebugEdge
            {
                From = fromKey,
                FromName = fromName,
                To = toKey,
                ToName = toName,
                Condition = t.ConditionExpr ?? string.Empty,
                Priority = t.Priority,
                BlendSeconds = t.BlendSeconds,
                Kind = kind,
                Active = active,
                ExitNormalizedTime = t.ExitNormalizedTime,
            });
        }

        // 最近转换轨迹（最新在前）。
        for (int i = 0; i < m_recentCount; ++i)
        {
            int idx = (m_recentCursor - 1 - i + RecentTransitionCapacity) % RecentTransitionCapacity;
            var rec = m_recent[idx];
            snapshot.RecentTransitions.Add(new AnimDebugTransitionRecord
            {
                From = rec.FromKey ?? string.Empty,
                FromName = rec.FromName ?? string.Empty,
                To = rec.ToKey ?? string.Empty,
                ToName = rec.ToName ?? string.Empty,
                Condition = rec.Condition ?? string.Empty,
                Kind = rec.Kind ?? string.Empty,
                Time = rec.Time,
            });
        }

        var validation = Definition.ValidateTopology();
        if (validation.Warnings != null)
        {
            for (int i = 0; i < validation.Warnings.Length; ++i)
                snapshot.Warnings.Add(validation.Warnings[i]);
        }
    }
}
