using System;
using System.Collections.Generic;
using System.Text;
using System.Text.Json;
using Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Managed.Scene;
using SceneModel = Scripting.Managed.Scene.Scene;

namespace Scripting.Managed.Editor;

internal static class SceneUndoHelpers
{
    internal static string[] SnapshotOverrides(Entity entity)
    {
        var list = entity?.SceneInstance?.Overrides;
        if (list == null || list.Count == 0) return Array.Empty<string>();
        var copy = new string[list.Count];
        for (int i = 0; i < list.Count; ++i) copy[i] = list[i];
        return copy;
    }

    internal static void RestoreOverrides(Entity entity, string[] snapshot)
    {
        if (entity?.SceneInstance == null) return;
        entity.SceneInstance.Overrides.Clear();
        if (snapshot == null) return;
        for (int i = 0; i < snapshot.Length; ++i)
        {
            if (!string.IsNullOrEmpty(snapshot[i]))
                entity.SceneInstance.Overrides.Add(snapshot[i]);
        }
    }

    internal static byte[] EncodeComponent(SceneComponentData record)
    {
        if (record == null) return null;
        return Encoding.UTF8.GetBytes(record.Data.GetRawText());
    }

    internal static SceneComponentData DecodeComponent(string id, int version, byte[] dataBytes)
    {
        if (dataBytes == null) return null;
        using var doc = JsonDocument.Parse(dataBytes);
        return new SceneComponentData(id, version, doc.RootElement);
    }

    internal static int EstimateOverridesBytes(string[] a, string[] b)
    {
        int sum = 0;
        if (a != null) foreach (string s in a) sum += (s?.Length ?? 0) * 2;
        if (b != null) foreach (string s in b) sum += (s?.Length ?? 0) * 2;
        return sum;
    }
}

/// <summary>零 JSON、约 ~96–160 B 的单实体 Transform 增量操作，支持连续编辑合并。</summary>
internal sealed class TransformDeltaOp : IUndoOperation
{
    private readonly Func<SceneModel> m_getScene;
    private readonly Action m_onApplied;
    private readonly string m_entityId;
    private readonly float3 m_beforePos, m_beforeRot, m_beforeScale;
    private float3 m_afterPos, m_afterRot, m_afterScale;
    private readonly string[] m_beforeOverrides;
    private string[] m_afterOverrides;

    internal TransformDeltaOp(
        Func<SceneModel> getScene,
        Action onApplied,
        string entityId,
        float3 beforePos, float3 beforeRot, float3 beforeScale, string[] beforeOverrides,
        float3 afterPos, float3 afterRot, float3 afterScale, string[] afterOverrides)
    {
        m_getScene = getScene;
        m_onApplied = onApplied;
        m_entityId = entityId;
        m_beforePos = beforePos;
        m_beforeRot = beforeRot;
        m_beforeScale = beforeScale;
        m_beforeOverrides = beforeOverrides ?? Array.Empty<string>();
        m_afterPos = afterPos;
        m_afterRot = afterRot;
        m_afterScale = afterScale;
        m_afterOverrides = afterOverrides ?? Array.Empty<string>();
    }

    public int EstimatedBytes =>
        96 + (m_entityId?.Length ?? 0) * 2 + SceneUndoHelpers.EstimateOverridesBytes(m_beforeOverrides, m_afterOverrides);

    public bool TryMergeWith(IUndoOperation next)
    {
        if (next is not TransformDeltaOp other || !string.Equals(m_entityId, other.m_entityId, StringComparison.Ordinal))
            return false;
        m_afterPos = other.m_afterPos;
        m_afterRot = other.m_afterRot;
        m_afterScale = other.m_afterScale;
        m_afterOverrides = other.m_afterOverrides;
        return true;
    }

    public void ApplyUndo() => Apply(m_beforePos, m_beforeRot, m_beforeScale, m_beforeOverrides);
    public void ApplyRedo() => Apply(m_afterPos, m_afterRot, m_afterScale, m_afterOverrides);

    private void Apply(float3 pos, float3 rot, float3 scale, string[] overrides)
    {
        var entity = m_getScene()?.FindEntity(m_entityId);
        if (entity == null) return;
        entity.Transform ??= Transform.Identity();
        entity.Transform.Position = pos;
        entity.Transform.Rotation = rot;
        entity.Transform.Scale = scale;
        SceneUndoHelpers.RestoreOverrides(entity, overrides);
        m_onApplied?.Invoke();
    }
}

/// <summary>单实体名称增量操作。</summary>
internal sealed class EntityNameDeltaOp : IUndoOperation
{
    private readonly Func<SceneModel> m_getScene;
    private readonly Action m_onApplied;
    private readonly string m_entityId;
    private readonly string m_beforeName;
    private string m_afterName;
    private readonly string[] m_beforeOverrides;
    private string[] m_afterOverrides;

    internal EntityNameDeltaOp(
        Func<SceneModel> getScene,
        Action onApplied,
        string entityId,
        string beforeName, string[] beforeOverrides,
        string afterName, string[] afterOverrides)
    {
        m_getScene = getScene;
        m_onApplied = onApplied;
        m_entityId = entityId;
        m_beforeName = beforeName ?? string.Empty;
        m_beforeOverrides = beforeOverrides ?? Array.Empty<string>();
        m_afterName = afterName ?? string.Empty;
        m_afterOverrides = afterOverrides ?? Array.Empty<string>();
    }

    public int EstimatedBytes =>
        64 + ((m_entityId?.Length ?? 0) + m_beforeName.Length + m_afterName.Length) * 2
        + SceneUndoHelpers.EstimateOverridesBytes(m_beforeOverrides, m_afterOverrides);

    public void ApplyUndo() => Apply(m_beforeName, m_beforeOverrides);
    public void ApplyRedo() => Apply(m_afterName, m_afterOverrides);

    private void Apply(string name, string[] overrides)
    {
        var entity = m_getScene()?.FindEntity(m_entityId);
        if (entity == null) return;
        entity.Name = name;
        SceneUndoHelpers.RestoreOverrides(entity, overrides);
        m_onApplied?.Invoke();
    }
}

/// <summary>单组件增量操作：仅保存被改动的 1 个 SceneComponentData 字节，任意新增 [SceneComponent] 零代码自动支持。</summary>
internal sealed class ComponentDeltaOp : IUndoOperation
{
    private readonly Func<SceneModel> m_getScene;
    private readonly Action m_onApplied;
    private readonly string m_entityId;
    private readonly string m_componentId;
    private readonly int m_beforeVersion;
    private readonly byte[] m_beforeBytes;
    private readonly int m_afterVersion;
    private readonly byte[] m_afterBytes;
    private readonly string[] m_beforeOverrides;
    private readonly string[] m_afterOverrides;

    internal ComponentDeltaOp(
        Func<SceneModel> getScene,
        Action onApplied,
        string entityId,
        string componentId,
        SceneComponentData before,
        string[] beforeOverrides,
        SceneComponentData after,
        string[] afterOverrides)
    {
        m_getScene = getScene;
        m_onApplied = onApplied;
        m_entityId = entityId;
        m_componentId = componentId;
        m_beforeVersion = before?.Version ?? 0;
        m_beforeBytes = SceneUndoHelpers.EncodeComponent(before);
        m_afterVersion = after?.Version ?? 0;
        m_afterBytes = SceneUndoHelpers.EncodeComponent(after);
        m_beforeOverrides = beforeOverrides ?? Array.Empty<string>();
        m_afterOverrides = afterOverrides ?? Array.Empty<string>();
    }

    public int EstimatedBytes =>
        96 + ((m_entityId?.Length ?? 0) + (m_componentId?.Length ?? 0)) * 2
        + (m_beforeBytes?.Length ?? 0) + (m_afterBytes?.Length ?? 0)
        + SceneUndoHelpers.EstimateOverridesBytes(m_beforeOverrides, m_afterOverrides);

    public void ApplyUndo() => Apply(m_beforeVersion, m_beforeBytes, m_beforeOverrides);
    public void ApplyRedo() => Apply(m_afterVersion, m_afterBytes, m_afterOverrides);

    private void Apply(int version, byte[] bytes, string[] overrides)
    {
        var entity = m_getScene()?.FindEntity(m_entityId);
        if (entity == null) return;
        var record = bytes == null ? null : SceneUndoHelpers.DecodeComponent(m_componentId, version, bytes);
        entity.SetRawComponent(m_componentId, record);
        SceneUndoHelpers.RestoreOverrides(entity, overrides);
        m_onApplied?.Invoke();
    }
}

/// <summary>单脚本纯数据增量操作（SCRIPT-01）：仅保存单个 EntityScriptData JSON 字节与覆盖键，大场景 O(1) 且零 ALC 引用。</summary>
internal sealed class ScriptDeltaOp : IUndoOperation
{
    private readonly Func<SceneModel> m_getScene;
    private readonly Action m_onApplied;
    private readonly string m_entityId;
    private readonly string m_scriptId;
    private readonly bool m_beforeEnabled;
    private readonly byte[] m_beforeFieldsBytes;
    private readonly bool m_afterEnabled;
    private readonly byte[] m_afterFieldsBytes;
    private readonly string[] m_beforeOverrides;
    private readonly string[] m_afterOverrides;

    internal ScriptDeltaOp(
        Func<SceneModel> getScene,
        Action onApplied,
        string entityId,
        string scriptId,
        EntityScriptData before,
        string[] beforeOverrides,
        EntityScriptData after,
        string[] afterOverrides)
    {
        m_getScene = getScene;
        m_onApplied = onApplied;
        m_entityId = entityId;
        m_scriptId = scriptId;
        m_beforeEnabled = before?.Enabled ?? false;
        m_beforeFieldsBytes = before?.EncodeFieldsUtf8();
        m_afterEnabled = after?.Enabled ?? false;
        m_afterFieldsBytes = after?.EncodeFieldsUtf8();
        m_beforeOverrides = beforeOverrides ?? Array.Empty<string>();
        m_afterOverrides = afterOverrides ?? Array.Empty<string>();
    }

    public int EstimatedBytes =>
        96 + ((m_entityId?.Length ?? 0) + (m_scriptId?.Length ?? 0)) * 2
        + (m_beforeFieldsBytes?.Length ?? 0) + (m_afterFieldsBytes?.Length ?? 0)
        + SceneUndoHelpers.EstimateOverridesBytes(m_beforeOverrides, m_afterOverrides);

    public void ApplyUndo() => Apply(m_beforeEnabled, m_beforeFieldsBytes, m_beforeOverrides);
    public void ApplyRedo() => Apply(m_afterEnabled, m_afterFieldsBytes, m_afterOverrides);

    private void Apply(bool enabled, byte[] fieldsBytes, string[] overrides)
    {
        var entity = m_getScene()?.FindEntity(m_entityId);
        if (entity == null) return;
        var record = fieldsBytes == null ? null : EntityScriptData.FromFieldsUtf8(m_scriptId, enabled, fieldsBytes);
        entity.SetRawScript(m_scriptId, record);
        SceneUndoHelpers.RestoreOverrides(entity, overrides);
        m_onApplied?.Invoke();
    }
}

/// <summary>单实体增/删/结构替换增量操作（仅编解码这 1 个实体，零整场景序列化）。</summary>
internal sealed class EntityLifecycleOp : IUndoOperation
{
    private readonly Func<SceneModel> m_getScene;
    private readonly Action m_onApplied;
    private readonly string m_entityId;
    private readonly int m_index;
    private readonly byte[] m_beforeEntityBytes;
    private readonly byte[] m_afterEntityBytes;

    internal EntityLifecycleOp(
        Func<SceneModel> getScene,
        Action onApplied,
        string entityId,
        int index,
        byte[] beforeEntityBytes,
        byte[] afterEntityBytes)
    {
        m_getScene = getScene;
        m_onApplied = onApplied;
        m_entityId = entityId;
        m_index = index;
        m_beforeEntityBytes = beforeEntityBytes;
        m_afterEntityBytes = afterEntityBytes;
    }

    public int EstimatedBytes =>
        80 + (m_entityId?.Length ?? 0) * 2
        + (m_beforeEntityBytes?.Length ?? 0) + (m_afterEntityBytes?.Length ?? 0);

    public void ApplyUndo() => Apply(m_beforeEntityBytes);
    public void ApplyRedo() => Apply(m_afterEntityBytes);

    private void Apply(byte[] targetBytes)
    {
        var scene = m_getScene();
        if (scene == null) return;
        if (targetBytes == null)
        {
            scene.RemoveEntityById(m_entityId, out _, out _);
        }
        else
        {
            var decoded = SceneCodec.DecodeEntity(targetBytes, m_entityId ?? "<entity>");
            if (!scene.ReplaceEntityById(m_entityId, decoded))
                scene.InsertEntityAt(m_index, decoded);
        }
        m_onApplied?.Invoke();
    }
}

/// <summary>单步原子改父子增量操作（ED-09）：统一保存前后 transform.parent、本地 TRS 与统一 Overrides，防止复合事务互相覆盖。</summary>
internal sealed class ReparentDeltaOp : IUndoOperation
{
    private readonly Func<SceneModel> m_getScene;
    private readonly Action m_onApplied;
    private readonly string m_entityId;
    private readonly int m_beforeVersion;
    private readonly byte[] m_beforeParentBytes;
    private readonly int m_afterVersion;
    private readonly byte[] m_afterParentBytes;
    private readonly float3 m_beforePos, m_beforeRot, m_beforeScale;
    private readonly float3 m_afterPos, m_afterRot, m_afterScale;
    private readonly string[] m_beforeOverrides;
    private readonly string[] m_afterOverrides;

    internal ReparentDeltaOp(
        Func<SceneModel> getScene,
        Action onApplied,
        string entityId,
        SceneComponentData beforeParent,
        float3 beforePos, float3 beforeRot, float3 beforeScale,
        string[] beforeOverrides,
        SceneComponentData afterParent,
        float3 afterPos, float3 afterRot, float3 afterScale,
        string[] afterOverrides)
    {
        m_getScene = getScene;
        m_onApplied = onApplied;
        m_entityId = entityId;
        m_beforeVersion = beforeParent?.Version ?? 0;
        m_beforeParentBytes = SceneUndoHelpers.EncodeComponent(beforeParent);
        m_afterVersion = afterParent?.Version ?? 0;
        m_afterParentBytes = SceneUndoHelpers.EncodeComponent(afterParent);
        m_beforePos = beforePos;
        m_beforeRot = beforeRot;
        m_beforeScale = beforeScale;
        m_afterPos = afterPos;
        m_afterRot = afterRot;
        m_afterScale = afterScale;
        m_beforeOverrides = beforeOverrides ?? Array.Empty<string>();
        m_afterOverrides = afterOverrides ?? Array.Empty<string>();
    }

    public int EstimatedBytes =>
        144 + (m_entityId?.Length ?? 0) * 2
        + (m_beforeParentBytes?.Length ?? 0) + (m_afterParentBytes?.Length ?? 0)
        + SceneUndoHelpers.EstimateOverridesBytes(m_beforeOverrides, m_afterOverrides);

    public void ApplyUndo() => Apply(m_beforeVersion, m_beforeParentBytes, m_beforePos, m_beforeRot, m_beforeScale, m_beforeOverrides);
    public void ApplyRedo() => Apply(m_afterVersion, m_afterParentBytes, m_afterPos, m_afterRot, m_afterScale, m_afterOverrides);

    private void Apply(int version, byte[] parentBytes, float3 pos, float3 rot, float3 scale, string[] overrides)
    {
        var entity = m_getScene()?.FindEntity(m_entityId);
        if (entity == null) return;
        var rec = parentBytes == null ? null : SceneUndoHelpers.DecodeComponent(SceneParentLinks.ComponentId, version, parentBytes);
        entity.SetRawComponent(SceneParentLinks.ComponentId, rec);
        entity.Transform ??= Transform.Identity();
        entity.Transform.Position = pos;
        entity.Transform.Rotation = rot;
        entity.Transform.Scale = scale;
        SceneUndoHelpers.RestoreOverrides(entity, overrides);
        m_onApplied?.Invoke();
    }
}

/// <summary>纯数据 Entity.Camera 增量撤销操作（ED-09），支持连续编辑合并与覆盖还原。</summary>
internal sealed class CameraDeltaOp : IUndoOperation
{
    private readonly Func<SceneModel> m_getScene;
    private readonly Action m_onApplied;
    private readonly string m_entityId;
    private readonly Camera m_before;
    private Camera m_after;
    private readonly string[] m_beforeOverrides;
    private string[] m_afterOverrides;

    internal CameraDeltaOp(
        Func<SceneModel> getScene,
        Action onApplied,
        string entityId,
        Camera before,
        string[] beforeOverrides,
        Camera after,
        string[] afterOverrides)
    {
        m_getScene = getScene;
        m_onApplied = onApplied;
        m_entityId = entityId;
        m_before = before?.Snapshot();
        m_beforeOverrides = beforeOverrides ?? Array.Empty<string>();
        m_after = after?.Snapshot();
        m_afterOverrides = afterOverrides ?? Array.Empty<string>();
    }

    public int EstimatedBytes =>
        96 + (m_entityId?.Length ?? 0) * 2
        + SceneUndoHelpers.EstimateOverridesBytes(m_beforeOverrides, m_afterOverrides);

    public bool TryMergeWith(IUndoOperation next)
    {
        if (next is not CameraDeltaOp other || !string.Equals(m_entityId, other.m_entityId, StringComparison.Ordinal))
            return false;
        m_after = other.m_after?.Snapshot();
        m_afterOverrides = other.m_afterOverrides;
        return true;
    }

    public void ApplyUndo() => Apply(m_before, m_beforeOverrides);
    public void ApplyRedo() => Apply(m_after, m_afterOverrides);

    private void Apply(Camera target, string[] overrides)
    {
        var entity = m_getScene()?.FindEntity(m_entityId);
        if (entity == null) return;
        entity.Camera = target?.Snapshot();
        SceneUndoHelpers.RestoreOverrides(entity, overrides);
        m_onApplied?.Invoke();
    }
}

/// <summary>纯数据 Entity.MeshRenderer 增量撤销操作（ED-09），支持连续取色编辑合并与覆盖还原。</summary>
internal sealed class MeshRendererDeltaOp : IUndoOperation
{
    private readonly Func<SceneModel> m_getScene;
    private readonly Action m_onApplied;
    private readonly string m_entityId;
    private readonly MeshRenderer m_before;
    private MeshRenderer m_after;
    private readonly string[] m_beforeOverrides;
    private string[] m_afterOverrides;

    internal MeshRendererDeltaOp(
        Func<SceneModel> getScene,
        Action onApplied,
        string entityId,
        MeshRenderer before,
        string[] beforeOverrides,
        MeshRenderer after,
        string[] afterOverrides)
    {
        m_getScene = getScene;
        m_onApplied = onApplied;
        m_entityId = entityId;
        m_before = before?.Snapshot();
        m_beforeOverrides = beforeOverrides ?? Array.Empty<string>();
        m_after = after?.Snapshot();
        m_afterOverrides = afterOverrides ?? Array.Empty<string>();
    }

    private static int EstimateMeshBytes(MeshRenderer r)
    {
        if (r == null) return 0;
        return 64
            + ((r.ShaderPath?.Length ?? 0) + (r.ShaderGuid?.Length ?? 0) + (r.MeshPath?.Length ?? 0) + (r.MeshGuid?.Length ?? 0)) * 2
            + (r.Vertices?.Length ?? 0) * sizeof(float);
    }

    public int EstimatedBytes =>
        96 + (m_entityId?.Length ?? 0) * 2
        + EstimateMeshBytes(m_before) + EstimateMeshBytes(m_after)
        + SceneUndoHelpers.EstimateOverridesBytes(m_beforeOverrides, m_afterOverrides);

    public bool TryMergeWith(IUndoOperation next)
    {
        if (next is not MeshRendererDeltaOp other || !string.Equals(m_entityId, other.m_entityId, StringComparison.Ordinal))
            return false;
        m_after = other.m_after?.Snapshot();
        m_afterOverrides = other.m_afterOverrides;
        return true;
    }

    public void ApplyUndo() => Apply(m_before, m_beforeOverrides);
    public void ApplyRedo() => Apply(m_after, m_afterOverrides);

    private void Apply(MeshRenderer target, string[] overrides)
    {
        var entity = m_getScene()?.FindEntity(m_entityId);
        if (entity == null) return;
        entity.MeshRenderer = target?.Snapshot();
        SceneUndoHelpers.RestoreOverrides(entity, overrides);
        m_onApplied?.Invoke();
    }
}
