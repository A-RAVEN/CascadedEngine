using System;
using System.Collections.Generic;
using System.Threading;

namespace Scripting.Managed;

/// <summary>
/// ANIM-03 D7：零依赖纯数据动画遥测契约（仅 BCL，绝不引用 Cascaded.Animation / Rendering）。
/// Packages/Animation 仅以按需拉取提供者回调把实时运行态映射为本快照；
/// Scripting.Managed.Editor 与 CLI anim.inspect 只读消费，保持 PKG-03 零反向依赖。
/// </summary>
public sealed class AnimDebugNode
{
    public string Key { get; set; } = string.Empty;
    public string Name { get; set; } = string.Empty;
    public bool Terminal { get; set; }
    public bool Active { get; set; }
    public float Progress { get; set; }
}

public sealed class AnimDebugEdge
{
    /// <summary>源状态键；AnyTransition 为 "*"。</summary>
    public string From { get; set; } = string.Empty;
    public string FromName { get; set; } = string.Empty;
    public string To { get; set; } = string.Empty;
    public string ToName { get; set; } = string.Empty;
    public string Condition { get; set; } = string.Empty;
    public int Priority { get; set; }
    public float BlendSeconds { get; set; }
    /// <summary>transition | any | exit</summary>
    public string Kind { get; set; } = "transition";
    public bool Active { get; set; }
    public float ExitNormalizedTime { get; set; }
}

public sealed class AnimDebugTransitionRecord
{
    public string From { get; set; } = string.Empty;
    public string FromName { get; set; } = string.Empty;
    public string To { get; set; } = string.Empty;
    public string ToName { get; set; } = string.Empty;
    public string Condition { get; set; } = string.Empty;
    public string Kind { get; set; } = "transition";
    public float Time { get; set; }
}

public sealed class AnimDebugMontageSlot
{
    public string Slot { get; set; } = string.Empty;
    public string Montage { get; set; } = string.Empty;
    public string Section { get; set; } = string.Empty;
    public bool Active { get; set; }
    public bool BlendingOut { get; set; }
    public float Weight { get; set; }
    public float Time { get; set; }
    public float Duration { get; set; }
    public float Progress { get; set; }
    public float BlendOutRemaining { get; set; }
    public int ActiveNotifyStates { get; set; }
}

public sealed class AnimDebugLayer
{
    public string Name { get; set; } = string.Empty;
    public float Weight { get; set; }
}

public sealed class AnimDebugInertializer
{
    public bool Active { get; set; }
    public float Duration { get; set; }
    public float Remaining { get; set; }
    public float Progress { get; set; }
}

/// <summary>按需构建的动画拓扑 + 实时运行态只读快照。</summary>
public sealed class AnimDebugSnapshot
{
    public string EntityId { get; set; } = string.Empty;
    public string MachineName { get; set; } = string.Empty;
    public string InitialState { get; set; } = string.Empty;
    public string CurrentState { get; set; } = string.Empty;
    public string CurrentStateName { get; set; } = string.Empty;
    public float CurrentProgress { get; set; }
    public float Time { get; set; }
    public string LastFromState { get; set; } = string.Empty;
    public string LastToState { get; set; } = string.Empty;
    public string LastConditionExpr { get; set; } = string.Empty;
    public float LastTransitionTime { get; set; }
    public List<AnimDebugNode> Nodes { get; set; } = new();
    public List<AnimDebugEdge> Edges { get; set; } = new();
    /// <summary>最近转换轨迹（最新在前）。</summary>
    public List<AnimDebugTransitionRecord> RecentTransitions { get; set; } = new();
    public List<AnimDebugMontageSlot> MontageSlots { get; set; } = new();
    public List<AnimDebugLayer> Layers { get; set; } = new();
    public AnimDebugInertializer Inertializer { get; set; } = new();
    public List<string> Warnings { get; set; } = new();
}

/// <summary>
/// 零耦合只读遥测注册表：动画运行实例在创建时注册按需快照提供者（Func&lt;AnimDebugSnapshot&gt;），
/// 未查询且监视器关闭时永不构建快照对象（热路径 0 分配）；
/// 首次 CLI 查询 / 打开监视器时按需调用提供者即时构建当前状态。
/// </summary>
public static class AnimDebugRegistry
{
    private static readonly object s_gate = new();
    private static readonly Dictionary<string, Func<AnimDebugSnapshot>> s_providers = new(StringComparer.Ordinal);
    private static int s_snapshotBuildCount;
    private static int s_providerInvokeCount;

    /// <summary>累计成功构建快照次数（测试据此断言查询前零构建）。</summary>
    public static int SnapshotBuildCount => Volatile.Read(ref s_snapshotBuildCount);

    /// <summary>累计调用提供者回调次数（含返回 null 的防御分支）。</summary>
    public static int ProviderInvokeCount => Volatile.Read(ref s_providerInvokeCount);

    public static int ProviderCount
    {
        get { lock (s_gate) return s_providers.Count; }
    }

    public static void RegisterProvider(string entityId, Func<AnimDebugSnapshot> provider)
    {
        if (string.IsNullOrEmpty(entityId) || provider == null) return;
        lock (s_gate)
        {
            s_providers[entityId] = provider;
        }
    }

    public static bool UnregisterProvider(string entityId)
    {
        if (string.IsNullOrEmpty(entityId)) return false;
        lock (s_gate)
        {
            return s_providers.Remove(entityId);
        }
    }

    /// <summary>仅当当前已注册提供者与 <paramref name="expectedProvider"/> 引用一致时移除，防止旧实例延迟 Dispose 误删同名新实例。</summary>
    public static bool UnregisterProvider(string entityId, Func<AnimDebugSnapshot> expectedProvider)
    {
        if (string.IsNullOrEmpty(entityId) || expectedProvider == null) return false;
        lock (s_gate)
        {
            if (s_providers.TryGetValue(entityId, out var current) && ReferenceEquals(current, expectedProvider))
                return s_providers.Remove(entityId);
            return false;
        }
    }

    public static void Clear()
    {
        lock (s_gate)
        {
            s_providers.Clear();
        }
    }

    public static string[] GetEntityIds()
    {
        lock (s_gate)
        {
            if (s_providers.Count == 0) return Array.Empty<string>();
            var ids = new string[s_providers.Count];
            s_providers.Keys.CopyTo(ids, 0);
            Array.Sort(ids, StringComparer.Ordinal);
            return ids;
        }
    }

    public static bool TryGetSnapshot(string entityId, out AnimDebugSnapshot snapshot)
    {
        snapshot = null;
        if (string.IsNullOrEmpty(entityId)) return false;
        Func<AnimDebugSnapshot> provider;
        lock (s_gate)
        {
            if (!s_providers.TryGetValue(entityId, out provider) || provider == null) return false;
        }
        Interlocked.Increment(ref s_providerInvokeCount);
        try
        {
            snapshot = provider();
        }
        catch (Exception)
        {
            snapshot = null;
            return false;
        }
        if (snapshot == null) return false;
        if (string.IsNullOrEmpty(snapshot.EntityId)) snapshot.EntityId = entityId;
        Interlocked.Increment(ref s_snapshotBuildCount);
        return true;
    }

    /// <summary>按需构建全部已注册实体的快照（按 entityId 序数排序，保证确定性）。</summary>
    public static AnimDebugSnapshot[] GetAllSnapshots()
    {
        string[] ids = GetEntityIds();
        if (ids.Length == 0) return Array.Empty<AnimDebugSnapshot>();
        var result = new List<AnimDebugSnapshot>(ids.Length);
        for (int i = 0; i < ids.Length; ++i)
        {
            if (TryGetSnapshot(ids[i], out AnimDebugSnapshot snapshot))
                result.Add(snapshot);
        }
        return result.ToArray();
    }

    /// <summary>仅测试/诊断用：清零计数。</summary>
    public static void ResetCounters()
    {
        Interlocked.Exchange(ref s_snapshotBuildCount, 0);
        Interlocked.Exchange(ref s_providerInvokeCount, 0);
    }
}
