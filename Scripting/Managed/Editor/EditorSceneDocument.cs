using System;
using System.Collections.Generic;
using System.IO;
using Scripting.Generated.Bindings.ImguiDisplay;
using Scripting.Managed.Assets;
using Scripting.Managed.Assets.Importers;
using Scripting.Managed.Scene;
using SceneModel = Scripting.Managed.Scene.Scene;

namespace Scripting.Managed.Editor;

/// <summary>Optional project policy for the editor's Add Mesh action.</summary>
public interface IMeshAuthoring
{
    MeshRenderer CreateMesh(string assetKey);
}

internal sealed class EditorSceneDocument
{
    private enum PendingActionKind { None, New, Open, Close }

    // ImGuiWindowFlags_NoCollapse (32) | ImGuiWindowFlags_AlwaysAutoResize (64) | ImGuiWindowFlags_NoDocking (1024)
    private const int FloatingDialogFlags = 32 | 64 | 1024;

    private string root, key, selection, error, nextRoot, nextKey;
    private bool dirty, pending;
    private PendingActionKind pendingKind = PendingActionKind.None;
    private bool saveAsOpen;
    private bool pendingAfterSaveAs;
    private string saveAsDraft = "Scenes/NewScene.scene";
    private bool saveSubSceneOpen;
    private string saveSubSceneDraft = "Prefabs/SubScene.scene";
    private string saveSubSceneEntityId;
    private List<SceneSyncDiagnostic> syncDiagnostics = new();
    private string previewEditEntityId;
    private Scripting.Generated.Bindings.GraphicsBackend.float3 preEditPosition, preEditRotation, preEditScale;
    private string[] preEditOverrides;
    private bool preEditDirty;
    private readonly ComponentInspector componentInspector = new();
    private readonly ScriptInspector scriptInspector = new();
    private readonly UndoHistory history = new();

    internal EditorSceneDocument(SceneModel initialScene = null)
    {
        Instance = initialScene;
        history.Reset(atSavedBaseline: initialScene != null);
    }

    internal SceneModel Instance { get; private set; }
    internal UndoHistory History => history;
    internal int UndoCount => history.UndoCount;
    internal int RedoCount => history.RedoCount;
    internal string NextUndoLabel => history.NextUndoLabel;
    internal string NextRedoLabel => history.NextRedoLabel;
    internal string Key => key ?? (Instance != null ? "Untitled.scene" : "-");
    internal bool HasSavedKey => !string.IsNullOrEmpty(key);
    internal string Root => root;
    internal string Selection => selection ?? "-";
    internal bool Dirty => dirty;
    internal bool PendingConfirm => pending;
    internal bool SaveAsOpen => saveAsOpen;
    internal bool SaveSubSceneOpen => saveSubSceneOpen;
    internal string Error => error ?? "-";
    internal ItemRect? ConfirmSaveRect { get; private set; }
    internal ItemRect? ConfirmDiscardRect { get; private set; }
    internal ItemRect? ConfirmCancelRect { get; private set; }
    internal ItemRect? EmptyNewSceneRect { get; private set; }
    internal ItemRect? EmptyOpenDefaultRect { get; private set; }
    internal int Generation { get; private set; }
    internal EditorScenePlay Play { get; } = new();

    internal string Apply(int generation, string action, string contentRoot, string path)
    {
        if (Play.Busy) throw new InvalidOperationException("请先停止试玩");
        if (generation != Generation || pending)
            throw new InvalidOperationException("场景已切换或正在等待确认");
        string source = AssetDatabase.ContentPath(contentRoot, path);
        if (!File.Exists(source)) throw new FileNotFoundException("找不到源文件", source);
        if (action == "open" && path.EndsWith(".scene", StringComparison.OrdinalIgnoreCase))
        {
            CancelActivePreviewEditIfAny();
            Request(PendingActionKind.Open, contentRoot, path);
            return pending ? "请确认未保存的修改" : "已打开场景";
        }
        if (action == "instantiate-scene" && path.EndsWith(".scene", StringComparison.OrdinalIgnoreCase))
        {
            if (Instance == null) throw new InvalidOperationException("请先打开场景");
            CancelActivePreviewEditIfAny();
            string beforeSel = selection;
            int startIndex = Instance.Entities.Count;
            var sourceScene = SceneCodec.Load(source);
            var created = SceneInstancing.Instantiate(
                Instance,
                sourceScene,
                path,
                rootOffset: null,
                contentRoot: contentRoot,
                index: null,
                targetScenePath: key);
            if (created.Count > 0)
            {
                var ops = new List<IUndoOperation>(created.Count);
                for (int i = 0; i < created.Count; ++i)
                {
                    var e = created[i];
                    ops.Add(new EntityLifecycleOp(GetScene, OnHistoryMutationApplied, e.Id, startIndex + i, null, SceneCodec.EncodeEntity(e)));
                }
                selection = created[0].Id;
                RecordTransaction("实例化子场景", ops, beforeSel);
            }
            error = null;
            return $"已实例化子场景：{path}（{created.Count} 个实体）";
        }
        if (action != "add-mesh" || !path.EndsWith(".obj", StringComparison.OrdinalIgnoreCase))
            throw new ArgumentException("动作与源文件类型不匹配");
        if (Instance == null) throw new InvalidOperationException("请先打开场景");
        CancelActivePreviewEditIfAny();
        string beforeMeshSel = selection;
        string mesh = SourceImporterEnvironment.MirrorPath(path, ".obj", ".mesh");
        AssetDatabase.Current.ReadMeshTriangles(mesh);
        var renderer = GameAssembly.CreateEditorMesh(mesh);
        int meshIdx = Instance.Entities.Count;
        Entity entity = Instance.AddEntity(Path.GetFileNameWithoutExtension(path));
        entity.MeshRenderer = renderer;
        selection = entity.Id;
        RecordTransaction("添加网格", new IUndoOperation[]
        {
            new EntityLifecycleOp(GetScene, OnHistoryMutationApplied, entity.Id, meshIdx, null, SceneCodec.EncodeEntity(entity))
        }, beforeMeshSel);
        return "已添加网格";
    }

    internal void RequestNew(string contentRoot)
    {
        if (Play.Busy || pending) return;
        error = null;
        Request(PendingActionKind.New, contentRoot, null);
    }

    internal void RequestOpen(string contentRoot, string path)
    {
        if (Play.Busy || pending || string.IsNullOrWhiteSpace(contentRoot) || string.IsNullOrWhiteSpace(path)) return;
        error = null;
        try
        {
            string source = AssetDatabase.ContentPath(contentRoot, path);
            if (!File.Exists(source)) throw new FileNotFoundException("找不到源文件", source);
            Request(PendingActionKind.Open, contentRoot, path);
        }
        catch (Exception ex) { error = ex.Message; }
    }

    internal void RequestClose()
    {
        if (Play.Busy || pending || Instance == null) return;
        error = null;
        Request(PendingActionKind.Close, null, null);
    }

    internal void RequestSave(string fallbackContentRoot)
    {
        if (Play.Busy || Instance == null) return;
        error = null;
        try
        {
            if (HasSavedKey)
            {
                SaveCurrent(fallbackContentRoot);
            }
            else
            {
                OpenSaveAsDialog(fallbackContentRoot, completePendingAfter: false);
            }
        }
        catch (Exception ex) { error = ex.Message; }
    }

    internal void OpenSaveAsDialog(string fallbackContentRoot, bool completePendingAfter = false)
    {
        if (Play.Busy || Instance == null) return;
        if (string.IsNullOrWhiteSpace(root) && !string.IsNullOrWhiteSpace(fallbackContentRoot))
            root = fallbackContentRoot;
        saveAsDraft = HasSavedKey ? key : "Scenes/NewScene.scene";
        saveAsOpen = true;
        pendingAfterSaveAs = completePendingAfter;
        error = null;
    }

    internal void StartPlay()
    {
        if (Play.Busy || Instance == null || pending || saveAsOpen) return;
        CancelActivePreviewEditIfAny();
        componentInspector.Reset();
        scriptInspector.Reset();
        Play.Request(Instance, Key);
    }

    private void Request(PendingActionKind kind, string newRoot, string newKey)
    {
        CancelActivePreviewEditIfAny();
        if (dirty && Instance != null)
        {
            pendingKind = kind;
            nextRoot = newRoot;
            nextKey = newKey;
            pending = true;
        }
        else ExecuteSwitch(kind, newRoot, newKey);
    }

    private void ExecuteSwitch(PendingActionKind kind, string newRoot, string newKey)
    {
        componentInspector.Reset();
        scriptInspector.Reset();
        if (kind == PendingActionKind.New)
        {
            var fresh = new SceneModel();
            fresh.ContentRoot = newRoot;
            Instance = fresh;
            root = newRoot;
            key = null;
            selection = error = previewEditEntityId = null;
            preEditOverrides = null;
            dirty = true;
            pending = preEditDirty = saveAsOpen = pendingAfterSaveAs = saveSubSceneOpen = false;
            saveSubSceneEntityId = null;
            syncDiagnostics.Clear();
            pendingKind = PendingActionKind.None;
            history.Reset(atSavedBaseline: false);
            Generation++;
            return;
        }
        var instance = kind == PendingActionKind.Open && newKey != null
            ? AssetDatabase.Current.OpenScene(newRoot, newKey).Instantiate()
            : null;
        syncDiagnostics.Clear();
        if (instance != null)
        {
            instance.ContentRoot = newRoot;
            if (!string.IsNullOrWhiteSpace(newRoot) && instance.Entities.Exists(e => e?.SceneInstance != null))
            {
                var sync = SceneInstancing.SyncScene(instance, newRoot, index: null, currentScenePath: newKey);
                syncDiagnostics.AddRange(sync.Diagnostics);
            }
        }
        Instance = instance;
        root = kind == PendingActionKind.Open ? newRoot : null;
        key = kind == PendingActionKind.Open ? newKey : null;
        selection = error = previewEditEntityId = null;
        preEditOverrides = null;
        dirty = pending = preEditDirty = saveAsOpen = pendingAfterSaveAs = saveSubSceneOpen = false;
        saveSubSceneEntityId = null;
        pendingKind = PendingActionKind.None;
        history.Reset(atSavedBaseline: kind == PendingActionKind.Open);
        Generation++;
    }

    internal void ConfirmSwitch(bool save, string fallbackContentRoot)
    {
        try
        {
            if (save)
            {
                if (!HasSavedKey)
                {
                    OpenSaveAsDialog(fallbackContentRoot, completePendingAfter: true);
                    return;
                }
                SaveCurrent(fallbackContentRoot);
            }
            var kind = pendingKind;
            var targetRoot = nextRoot;
            var targetKey = nextKey;
            pending = false;
            pendingKind = PendingActionKind.None;
            ExecuteSwitch(kind, targetRoot, targetKey);
        }
        catch (Exception ex)
        {
            error = ex.Message;
            pending = false;
            pendingKind = PendingActionKind.None;
        }
    }

    private void CancelActivePreviewEditIfAny()
    {
        if (previewEditEntityId == null) return;
        var entity = Instance?.FindEntity(previewEditEntityId);
        if (entity?.Transform != null)
        {
            entity.Transform.Position = preEditPosition;
            entity.Transform.Rotation = preEditRotation;
            entity.Transform.Scale = preEditScale;
            SceneUndoHelpers.RestoreOverrides(entity, preEditOverrides);
        }
        dirty = preEditDirty;
        previewEditEntityId = null;
        preEditOverrides = null;
    }

    internal SceneModel GetScene() => Instance;

    internal void OnHistoryMutationApplied()
    {
        if (Instance != null) ++Instance.ReferenceRevision;
        componentInspector.Reset();
        scriptInspector.Reset();
        ImGuiEditorShell.References.Invalidate();
    }

    internal void RecordTransaction(
        string label,
        IReadOnlyList<IUndoOperation> operations,
        string beforeSelection = null,
        string mergeKey = null,
        long? ownerInstanceOverride = null)
    {
        if (operations == null || operations.Count == 0) return;
        history.Record(label, operations, beforeSelection ?? selection, selection, mergeKey, ownerInstanceOverride);
        dirty = !history.IsAtSavedBaseline;
        if (Instance != null) ++Instance.ReferenceRevision;
        error = null;
    }

    internal bool Undo()
    {
        if (Instance == null || Play.Busy || pending || saveAsOpen || saveSubSceneOpen)
            return false;
        CancelActivePreviewEditIfAny();
        if (!history.TryUndo(out var step))
            return false;
        selection = step.BeforeSelection != null && Instance.FindEntity(step.BeforeSelection) != null
            ? step.BeforeSelection
            : null;
        dirty = !history.IsAtSavedBaseline;
        error = null;
        return true;
    }

    internal bool Redo()
    {
        if (Instance == null || Play.Busy || pending || saveAsOpen || saveSubSceneOpen)
            return false;
        CancelActivePreviewEditIfAny();
        if (!history.TryRedo(out var step))
            return false;
        selection = step.AfterSelection != null && Instance.FindEntity(step.AfterSelection) != null
            ? step.AfterSelection
            : null;
        dirty = !history.IsAtSavedBaseline;
        error = null;
        return true;
    }

    internal void ClearUndoForOwner(long ownerInstance)
    {
        if (history.ClearForOwner(ownerInstance) > 0 && Instance != null)
            dirty = !history.IsAtSavedBaseline;
    }

    internal void MarkSavedBaselineForTesting()
    {
        history.MarkSaved();
        dirty = false;
    }

    private string GenerateUniqueEntityName(string baseName)
    {
        string clean = string.IsNullOrWhiteSpace(baseName) ? "Entity" : baseName.Trim();
        var existing = new HashSet<string>(StringComparer.Ordinal);
        if (Instance != null)
        {
            foreach (var e in Instance.Entities)
                if (!string.IsNullOrEmpty(e?.Name)) existing.Add(e.Name);
        }
        if (!existing.Contains(clean)) return clean;
        for (int n = 2; n < 1000000; ++n)
        {
            string cand = $"{clean} ({n})";
            if (!existing.Contains(cand)) return cand;
        }
        return clean + "_" + Guid.NewGuid().ToString("N")[..6];
    }

    internal Entity CreateEmptyEntity(string preferredName = "Entity")
    {
        if (Instance == null || Play.Busy || pending || saveAsOpen || saveSubSceneOpen)
            return null;
        CancelActivePreviewEditIfAny();
        string beforeSel = selection;
        string name = GenerateUniqueEntityName(preferredName);
        int idx = Instance.Entities.Count;
        var entity = Instance.AddEntity(name);
        selection = entity.Id;
        componentInspector.Reset();
        scriptInspector.Reset();
        RecordTransaction("新建空实体", new IUndoOperation[]
        {
            new EntityLifecycleOp(GetScene, OnHistoryMutationApplied, entity.Id, idx, null, SceneCodec.EncodeEntity(entity))
        }, beforeSel);
        return entity;
    }

    internal Entity DuplicateSelectedEntity()
    {
        if (Instance == null || Play.Busy || pending || saveAsOpen || saveSubSceneOpen || string.IsNullOrEmpty(selection))
            return null;
        int srcIdx = Instance.FindEntityIndex(selection);
        if (srcIdx < 0) return null;
        CancelActivePreviewEditIfAny();
        var src = Instance.Entities[srcIdx];
        string beforeSel = selection;

        var clone = SceneCodec.DecodeEntity(SceneCodec.EncodeEntity(src), src.Id);
        clone.Id = Guid.NewGuid().ToString("D");
        clone.Name = GenerateUniqueEntityName((string.IsNullOrWhiteSpace(src.Name) ? "Entity" : src.Name) + " Copy");
        clone.SceneInstance = null;

        int insertIdx = srcIdx + 1;
        Instance.InsertEntityAt(insertIdx, clone);
        selection = clone.Id;
        componentInspector.Reset();
        scriptInspector.Reset();
        RecordTransaction("复制实体", new IUndoOperation[]
        {
            new EntityLifecycleOp(GetScene, OnHistoryMutationApplied, clone.Id, insertIdx, null, SceneCodec.EncodeEntity(clone))
        }, beforeSel);
        return clone;
    }

    internal bool DeleteSelectedEntity()
    {
        if (Instance == null || Play.Busy || pending || saveAsOpen || saveSubSceneOpen || string.IsNullOrEmpty(selection))
            return false;
        int targetIdx = Instance.FindEntityIndex(selection);
        if (targetIdx < 0) return false;
        CancelActivePreviewEditIfAny();
        var target = Instance.Entities[targetIdx];
        string targetId = target.Id;
        string beforeSel = selection;
        byte[] beforeTargetBytes = SceneCodec.EncodeEntity(target);

        var ops = new List<IUndoOperation>();
        // Clean dangling transform.parent references on children pointing to the deleted entity inside the SAME atomic transaction.
        foreach (var candidate in Instance.Entities)
        {
            if (candidate == null || string.Equals(candidate.Id, targetId, StringComparison.Ordinal))
                continue;
            var parentComp = candidate.FindComponent("transform.parent");
            if (parentComp == null) continue;
            if (parentComp.Data.TryGetProperty("parentEntityId", out var pidEl) &&
                pidEl.ValueKind == System.Text.Json.JsonValueKind.String &&
                string.Equals(pidEl.GetString(), targetId, StringComparison.OrdinalIgnoreCase))
            {
                string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(candidate);
                candidate.SetRawComponent("transform.parent", null);
                SceneInstancing.MarkOverride(candidate, SceneInstanceOverrides.ComponentRemoved("transform.parent"));
                string[] afterOv = SceneUndoHelpers.SnapshotOverrides(candidate);
                ops.Add(new ComponentDeltaOp(GetScene, OnHistoryMutationApplied, candidate.Id, "transform.parent", parentComp, beforeOv, null, afterOv));
            }
        }

        Instance.RemoveEntityById(targetId, out int removedIdx, out _);
        ops.Add(new EntityLifecycleOp(GetScene, OnHistoryMutationApplied, targetId, removedIdx, beforeTargetBytes, null));

        selection = Instance.Entities.Count == 0
            ? null
            : Instance.Entities[Math.Min(removedIdx, Instance.Entities.Count - 1)]?.Id;
        componentInspector.Reset();
        scriptInspector.Reset();
        RecordTransaction("删除实体", ops, beforeSel);
        return true;
    }

    internal bool RenameSelectedEntity(string newName)
    {
        if (Instance == null || Play.Busy || pending || saveAsOpen || saveSubSceneOpen || string.IsNullOrEmpty(selection))
            return false;
        var entity = Instance.FindEntity(selection);
        if (entity == null) return false;
        string trimmed = (newName ?? string.Empty).Trim();
        if (trimmed.Length == 0)
        {
            error = "实体名称不能为空";
            return false;
        }
        foreach (char c in trimmed)
        {
            if (char.IsControl(c))
            {
                error = "实体名称不能包含控制字符";
                return false;
            }
        }
        if (string.Equals(entity.Name, trimmed, StringComparison.Ordinal))
            return false;
        CancelActivePreviewEditIfAny();
        string beforeName = entity.Name;
        string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(entity);
        entity.Name = trimmed;
        SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.Name);
        string[] afterOv = SceneUndoHelpers.SnapshotOverrides(entity);
        RecordTransaction("重命名实体", new IUndoOperation[]
        {
            new EntityNameDeltaOp(GetScene, OnHistoryMutationApplied, entity.Id, beforeName, beforeOv, trimmed, afterOv)
        });
        return true;
    }

    private void SaveCurrent(string fallbackContentRoot)
    {
        CancelActivePreviewEditIfAny();
        string targetRoot = !string.IsNullOrWhiteSpace(root) ? root : fallbackContentRoot;
        AssetDatabase.Current.SaveScene(key, Instance, targetRoot);
        root = targetRoot;
        if (Instance != null) Instance.ContentRoot = targetRoot;
        ImGuiEditorShell.References.Invalidate();
        history.MarkSaved();
        dirty = false;
        error = null;
    }

    internal bool TrySaveAs(string contentRoot, string rawRelativePath)
    {
        if (Play.Busy || Instance == null) return false;
        try
        {
            string targetRoot = !string.IsNullOrWhiteSpace(contentRoot) ? contentRoot : root;
            if (string.IsNullOrWhiteSpace(targetRoot))
                throw new InvalidOperationException("当前工程缺少 CAResources 内容根");
            string normalized = (rawRelativePath ?? string.Empty).Trim().Replace('\\', '/');
            if (string.IsNullOrWhiteSpace(normalized) || !normalized.EndsWith(".scene", StringComparison.OrdinalIgnoreCase))
                throw new ArgumentException("场景路径必须以 .scene 结尾");
            // Validate strictly stays inside contentRoot (rejects .., rooted paths, etc.)
            _ = AssetDatabase.ContentPath(targetRoot, normalized);
            CancelActivePreviewEditIfAny();
            AssetDatabase.Current.SaveScene(normalized, Instance, targetRoot);
            root = targetRoot;
            key = normalized;
            Instance.ContentRoot = targetRoot;
            ImGuiEditorShell.References.Invalidate();
            history.MarkSaved();
            dirty = false;
            saveAsOpen = false;
            error = null;
            if (pendingAfterSaveAs && pending)
            {
                pendingAfterSaveAs = false;
                var kind = pendingKind;
                var nr = nextRoot;
                var nk = nextKey;
                pending = false;
                pendingKind = PendingActionKind.None;
                ExecuteSwitch(kind, nr, nk);
            }
            return true;
        }
        catch (Exception ex)
        {
            error = ex.Message;
            return false;
        }
    }

    internal static List<string> ListProjectScenes(string contentRoot)
    {
        var results = new List<string>();
        if (string.IsNullOrWhiteSpace(contentRoot) || !Directory.Exists(contentRoot))
            return results;
        try
        {
            foreach (string file in Directory.EnumerateFiles(contentRoot, "*.scene", SearchOption.AllDirectories))
            {
                string rel = Path.GetRelativePath(contentRoot, file).Replace('\\', '/');
                if (!string.IsNullOrWhiteSpace(rel)) results.Add(rel);
            }
            results.Sort(StringComparer.OrdinalIgnoreCase);
        }
        catch (Exception) { }
        return results;
    }

    internal bool SelectFromPreview(string entityId, Action onSelected)
    {
        if (Instance == null || Play.Busy || pending) return false;
        CancelActivePreviewEditIfAny();
        history.BreakMergeChain();
        if (string.IsNullOrWhiteSpace(entityId))
        {
            selection = null;
            return true;
        }
        var entity = Instance.FindEntity(entityId);
        if (entity == null) return false;
        selection = entity.Id;
        onSelected?.Invoke();
        return true;
    }

    internal bool ApplyPreviewTransformEdit(
        string entityId,
        TransformEditPhase phase,
        Scripting.Generated.Bindings.GraphicsBackend.float3 position,
        Scripting.Generated.Bindings.GraphicsBackend.float3 rotation,
        Scripting.Generated.Bindings.GraphicsBackend.float3 scale)
    {
        if (Instance == null || Play.Busy || pending || string.IsNullOrWhiteSpace(entityId))
            return false;
        var entity = Instance.FindEntity(entityId);
        if (entity == null) return false;

        static bool Finite(Scripting.Generated.Bindings.GraphicsBackend.float3 v) =>
            float.IsFinite(v.x) && float.IsFinite(v.y) && float.IsFinite(v.z);

        var t = entity.Transform ?? (entity.Transform = Transform.Identity());
        if (phase == TransformEditPhase.Cancel)
        {
            if (previewEditEntityId == entityId)
            {
                t.Position = preEditPosition;
                t.Rotation = preEditRotation;
                t.Scale = preEditScale;
                SceneUndoHelpers.RestoreOverrides(entity, preEditOverrides);
                dirty = preEditDirty;
                previewEditEntityId = null;
                preEditOverrides = null;
                return true;
            }
            return false;
        }

        if (!Finite(position) || !Finite(rotation) || !Finite(scale))
            return false;

        if (phase == TransformEditPhase.Preview)
        {
            if (previewEditEntityId != null && previewEditEntityId != entityId)
                CancelActivePreviewEditIfAny();
            if (previewEditEntityId != entityId)
            {
                previewEditEntityId = entityId;
                preEditPosition = t.Position;
                preEditRotation = t.Rotation;
                preEditScale = t.Scale;
                preEditOverrides = SceneUndoHelpers.SnapshotOverrides(entity);
                preEditDirty = dirty;
            }
            t.Position = position;
            t.Rotation = rotation;
            t.Scale = scale;
            dirty = preEditDirty;
            error = null;
            return true;
        }

        // Commit: cancel any unrelated stale preview first, then coalesce matching Gizmo drag into 1 TransformDeltaOp
        if (previewEditEntityId != null && previewEditEntityId != entityId)
            CancelActivePreviewEditIfAny();
        bool hadMatchingPreview = previewEditEntityId == entityId;
        var beforePos = hadMatchingPreview ? preEditPosition : t.Position;
        var beforeRot = hadMatchingPreview ? preEditRotation : t.Rotation;
        var beforeScl = hadMatchingPreview ? preEditScale : t.Scale;
        var beforeOv = hadMatchingPreview ? (preEditOverrides ?? Array.Empty<string>()) : SceneUndoHelpers.SnapshotOverrides(entity);
        bool posChanged = beforePos.x != position.x || beforePos.y != position.y || beforePos.z != position.z;
        bool rotChanged = beforeRot.x != rotation.x || beforeRot.y != rotation.y || beforeRot.z != rotation.z;
        bool sclChanged = beforeScl.x != scale.x || beforeScl.y != scale.y || beforeScl.z != scale.z;
        t.Position = position;
        t.Rotation = rotation;
        t.Scale = scale;
        previewEditEntityId = null;
        preEditOverrides = null;
        if (!posChanged && !rotChanged && !sclChanged)
        {
            if (hadMatchingPreview) dirty = preEditDirty;
            error = null;
            return true;
        }
        if (entity.SceneInstance != null)
        {
            if (posChanged) SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.TransformPosition);
            if (rotChanged) SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.TransformRotation);
            if (sclChanged) SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.TransformScale);
        }
        string[] afterOv = SceneUndoHelpers.SnapshotOverrides(entity);
        RecordTransaction("变换实体", new IUndoOperation[]
        {
            new TransformDeltaOp(GetScene, OnHistoryMutationApplied, entity.Id,
                beforePos, beforeRot, beforeScl, beforeOv,
                position, rotation, scale, afterOv)
        });
        return true;
    }

    internal void DrawGlobalDialogs(IImGui ui, string fallbackContentRoot)
    {
        ConfirmSaveRect = null;
        ConfirmDiscardRect = null;
        ConfirmCancelRect = null;

        if (pending && !saveAsOpen)
        {
            if (ui.Begin("未保存的修改##SceneConfirm", FloatingDialogFlags))
            {
                ui.Text("当前场景有未保存的修改：" + Key);
                bool doSave = ui.Button("保存并继续");
                ConfirmSaveRect = ui.LastItemRect();
                ui.SameLine();
                bool doDiscard = ui.Button("放弃修改");
                ConfirmDiscardRect = ui.LastItemRect();
                ui.SameLine();
                bool doCancel = ui.Button("留在当前场景");
                ConfirmCancelRect = ui.LastItemRect();

                if (doSave) ConfirmSwitch(true, fallbackContentRoot);
                else if (doDiscard) ConfirmSwitch(false, fallbackContentRoot);
                else if (doCancel)
                {
                    pending = false;
                    pendingKind = PendingActionKind.None;
                }
            }
            ui.End();
        }

        if (saveAsOpen)
        {
            if (ui.Begin("另存场景##SceneSaveAs", FloatingDialogFlags))
            {
                ui.Text("输入相对于 CAResources 的 .scene 路径后点击保存：");
                if (ui.InputText("路径##SceneSaveAsPath", saveAsDraft))
                {
                    saveAsDraft = ui.AcceptedText();
                }
                if (ui.Button("保存##SceneSaveAsSubmit"))
                {
                    TrySaveAs(fallbackContentRoot, saveAsDraft);
                }
                ui.SameLine();
                if (ui.Button("取消##SceneSaveAsCancel"))
                {
                    saveAsOpen = false;
                    pendingAfterSaveAs = false;
                }
                if (error != null) ui.Text(error);
            }
            ui.End();
        }

        if (saveSubSceneOpen && !Play.Busy && Instance != null)
        {
            if (ui.Begin("保存为子场景 (.scene)##SubSceneSave", FloatingDialogFlags))
            {
                ui.Text("将选中实体及子树保存为可复用 .scene：");
                if (ui.InputText("路径##SubSceneSavePath", saveSubSceneDraft))
                {
                    saveSubSceneDraft = ui.AcceptedText();
                }
                if (ui.Button("保存并关联##SubSceneSaveSubmit"))
                {
                    TrySaveSubScene(fallbackContentRoot, saveSubSceneEntityId, saveSubSceneDraft);
                }
                ui.SameLine();
                if (ui.Button("取消##SubSceneSaveCancel"))
                {
                    saveSubSceneOpen = false;
                    saveSubSceneEntityId = null;
                }
                if (error != null) ui.Text(error);
            }
            ui.End();
        }
    }

    private bool TrySaveSubScene(string fallbackContentRoot, string entityId, string rawRelativePath)
    {
        if (Play.Busy || Instance == null || string.IsNullOrWhiteSpace(entityId)) return false;
        try
        {
            string targetRoot = !string.IsNullOrWhiteSpace(root) ? root : fallbackContentRoot;
            if (string.IsNullOrWhiteSpace(targetRoot))
                throw new InvalidOperationException("当前工程缺少 CAResources 内容根");
            string normalized = (rawRelativePath ?? string.Empty).Trim().Replace('\\', '/');
            if (string.IsNullOrWhiteSpace(normalized) || !normalized.EndsWith(".scene", StringComparison.OrdinalIgnoreCase))
                throw new ArgumentException("子场景路径必须以 .scene 结尾");
            if (HasSavedKey && string.Equals(normalized, key.Replace('\\', '/'), StringComparison.OrdinalIgnoreCase))
                throw new InvalidOperationException("不能将子场景覆盖保存到当前已打开的场景自身（会形成自嵌套）。");
            string fullPath = AssetDatabase.ContentPath(targetRoot, normalized);
            CancelActivePreviewEditIfAny();
            var beforeSnapshots = SnapshotSubtreeForUndo(entityId);
            var extracted = SceneInstancing.ExtractSubScene(
                Instance,
                new[] { entityId },
                sceneName: Path.GetFileNameWithoutExtension(normalized),
                linkSourceEntities: true,
                savedRelativePath: normalized);
            string dir = Path.GetDirectoryName(fullPath);
            if (!string.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
            AssetMeta.WriteBytesAtomic(fullPath, SceneCodec.Encode(extracted));
            ImGuiEditorShell.References.Invalidate();
            RecordChangedEntitiesTransaction("保存为子场景", beforeSnapshots);
            saveSubSceneOpen = false;
            saveSubSceneEntityId = null;
            error = null;
            return true;
        }
        catch (Exception ex)
        {
            error = ex.Message;
            return false;
        }
    }

    internal void DrawHierarchy(IImGui ui, Action selected, string contentRoot, string defaultScene)
    {
        EmptyNewSceneRect = null;
        EmptyOpenDefaultRect = null;
        if (Instance == null)
        {
            ui.Text("当前未打开场景");
            ui.BeginDisabled(Play.Busy || pending);
            if (!string.IsNullOrWhiteSpace(contentRoot))
            {
                bool clickNew = ui.Button("新建场景##HierarchyNew");
                EmptyNewSceneRect = ui.LastItemRect();
                if (clickNew) RequestNew(contentRoot);
            }
            if (!string.IsNullOrWhiteSpace(contentRoot) && !string.IsNullOrWhiteSpace(defaultScene))
            {
                ui.SameLine();
                bool clickOpen = ui.Button("打开默认场景##HierarchyOpenDefault");
                EmptyOpenDefaultRect = ui.LastItemRect();
                if (clickOpen) RequestOpen(contentRoot, defaultScene);
            }
            ui.EndDisabled();
            ui.TextWrapped("也可通过顶部「文件 → 打开场景」或在底部资产浏览器双击 .scene 打开。");
            return;
        }
        ui.SeparatorText($"对象  ·  {Instance.Entities.Count}");
        foreach (var entity in Instance.Entities)
        {
            if (ui.Selectable(entity.Name + "##" + entity.Id, entity.Id == selection) && !pending && !Play.Busy)
            {
                CancelActivePreviewEditIfAny();
                history.BreakMergeChain();
                selection = entity.Id;
                selected();
            }
        }
        // Compact entity actions placed BELOW the entity list to keep existing C++ pixel-offset tests 100% compatible.
        ui.Separator();
        bool locked = Play.Busy || pending || saveAsOpen || saveSubSceneOpen;
        bool hasSelection = !string.IsNullOrEmpty(selection) && Instance.FindEntity(selection) != null;
        ui.BeginDisabled(locked);
        if (ui.Button("+ 空实体##HierarchyCreate"))
        {
            CreateEmptyEntity();
            selected();
        }
        ui.EndDisabled();
        ui.SameLine();
        ui.BeginDisabled(locked || !hasSelection);
        if (ui.Button("复制##HierarchyDup"))
        {
            DuplicateSelectedEntity();
            selected();
        }
        ui.SameLine();
        if (ui.Button("删除##HierarchyDel"))
        {
            DeleteSelectedEntity();
            selected();
        }
        ui.EndDisabled();
    }

    internal void DrawInspector(IImGui ui)
    {
        try
        {
            if (Instance == null)
            {
                ui.TextWrapped("当前未打开场景。请通过顶部「文件」菜单或双击资产浏览器中的 .scene 打开。");
                if (error != null) ui.Text(error);
                return;
            }
            ui.Text(Key + (dirty ? " *" : ""));
            if (Play.Busy)
            {
                var playEntity = Instance.FindEntity(selection);
                ComponentInspector.DrawReadOnly(ui, playEntity);
                ScriptInspector.DrawReadOnly(ui, playEntity);
                return;
            }
            var selected = Instance.FindEntity(selection);
            if (selected == null) ui.Text("在 Hierarchy 或 SceneView 选择对象");
            else
            {
                ui.SeparatorText(selected.Name + " · 位置");
                var pos = selected.Transform.Position;
                float x = ui.InputFloat("X##" + selected.Id, pos.x);
                float y = ui.InputFloat("Y##" + selected.Id, pos.y);
                float z = ui.InputFloat("Z##" + selected.Id, pos.z);
                if (!float.IsFinite(x) || !float.IsFinite(y) || !float.IsFinite(z))
                    error = "Position 必须是有限数值";
                else if (x != pos.x || y != pos.y || z != pos.z)
                {
                    var beforePos = pos;
                    var rotSnap = selected.Transform.Rotation;
                    var sclSnap = selected.Transform.Scale;
                    string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(selected);
                    var nextPos = SceneValues.Vec(x, y, z);
                    selected.Transform.Position = nextPos;
                    SceneInstancing.MarkOverride(selected, SceneInstanceOverrides.TransformPosition);
                    string[] afterOv = SceneUndoHelpers.SnapshotOverrides(selected);
                    RecordTransaction("修改位置", new IUndoOperation[]
                    {
                        new TransformDeltaOp(GetScene, OnHistoryMutationApplied, selected.Id,
                            beforePos, rotSnap, sclSnap, beforeOv,
                            nextPos, rotSnap, sclSnap, afterOv)
                    }, mergeKey: $"transform:{selected.Id}:pos");
                }
                componentInspector.Draw(
                    ui, selected, Generation, root, ref dirty,
                    getScene: GetScene,
                    onUndoApplied: OnHistoryMutationApplied,
                    recordTransaction: (lbl, ops) => RecordTransaction(lbl, ops));
                ui.SeparatorText("旋转 / 缩放");
                var rot = selected.Transform.Rotation;
                float rx = ui.InputFloat("RX##" + selected.Id, rot.x);
                float ry = ui.InputFloat("RY##" + selected.Id, rot.y);
                float rz = ui.InputFloat("RZ##" + selected.Id, rot.z);
                if (!float.IsFinite(rx) || !float.IsFinite(ry) || !float.IsFinite(rz))
                    error = "Rotation 必须是有限数值";
                else if (rx != rot.x || ry != rot.y || rz != rot.z)
                {
                    var posSnap = selected.Transform.Position;
                    var beforeRot = rot;
                    var sclSnap = selected.Transform.Scale;
                    string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(selected);
                    var nextRot = SceneValues.Vec(rx, ry, rz);
                    selected.Transform.Rotation = nextRot;
                    SceneInstancing.MarkOverride(selected, SceneInstanceOverrides.TransformRotation);
                    string[] afterOv = SceneUndoHelpers.SnapshotOverrides(selected);
                    RecordTransaction("修改旋转", new IUndoOperation[]
                    {
                        new TransformDeltaOp(GetScene, OnHistoryMutationApplied, selected.Id,
                            posSnap, beforeRot, sclSnap, beforeOv,
                            posSnap, nextRot, sclSnap, afterOv)
                    }, mergeKey: $"transform:{selected.Id}:rot");
                }
                var scl = selected.Transform.Scale;
                float sx = ui.InputFloat("SX##" + selected.Id, scl.x);
                float sy = ui.InputFloat("SY##" + selected.Id, scl.y);
                float sz = ui.InputFloat("SZ##" + selected.Id, scl.z);
                if (!float.IsFinite(sx) || !float.IsFinite(sy) || !float.IsFinite(sz))
                    error = "Scale 必须是有限数值";
                else if (sx != scl.x || sy != scl.y || sz != scl.z)
                {
                    var posSnap = selected.Transform.Position;
                    var rotSnap = selected.Transform.Rotation;
                    var beforeScl = scl;
                    string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(selected);
                    var nextScl = SceneValues.Vec(sx, sy, sz);
                    selected.Transform.Scale = nextScl;
                    SceneInstancing.MarkOverride(selected, SceneInstanceOverrides.TransformScale);
                    string[] afterOv = SceneUndoHelpers.SnapshotOverrides(selected);
                    RecordTransaction("修改缩放", new IUndoOperation[]
                    {
                        new TransformDeltaOp(GetScene, OnHistoryMutationApplied, selected.Id,
                            posSnap, rotSnap, beforeScl, beforeOv,
                            posSnap, rotSnap, nextScl, afterOv)
                    }, mergeKey: $"transform:{selected.Id}:scl");
                }
                // Entity rename placed BELOW 旋转 / 缩放 so existing pixel-offset Inspector tests remain untouched.
                ui.SeparatorText("实体名称");
                if (ui.InputTextOnEnter("名称##Rename_" + selected.Id, selected.Name ?? string.Empty))
                    RenameSelectedEntity(ui.AcceptedText());
                scriptInspector.Draw(
                    ui, selected, Generation, ref dirty,
                    getScene: GetScene,
                    onUndoApplied: OnHistoryMutationApplied,
                    recordTransaction: (lbl, ops) => RecordTransaction(lbl, ops));
                DrawSceneInstanceSection(ui, selected);
            }
        }
        catch (Exception ex) { error = ex.Message; }
        if (error != null) ui.Text(error);
        if (Play.Error != null) ui.Text(Play.Error);
    }

    private List<(string Id, int Index, byte[] Bytes)> SnapshotInstanceEntitiesForUndo(string instanceId)
    {
        var list = new List<(string, int, byte[])>();
        if (Instance == null || string.IsNullOrEmpty(instanceId)) return list;
        for (int i = 0; i < Instance.Entities.Count; ++i)
        {
            var e = Instance.Entities[i];
            if (e?.SceneInstance != null && string.Equals(e.SceneInstance.InstanceId, instanceId, StringComparison.Ordinal))
                list.Add((e.Id, i, SceneCodec.EncodeEntity(e)));
        }
        return list;
    }

    private List<(string Id, int Index, byte[] Bytes)> SnapshotSubtreeForUndo(string rootEntityId)
    {
        var list = new List<(string, int, byte[])>();
        if (Instance == null || string.IsNullOrEmpty(rootEntityId)) return list;
        var visited = new HashSet<string>(StringComparer.Ordinal) { rootEntityId };
        bool added = true;
        while (added)
        {
            added = false;
            foreach (var e in Instance.Entities)
            {
                if (e == null || visited.Contains(e.Id)) continue;
                var p = e.FindComponent("transform.parent");
                if (p != null &&
                    p.Data.TryGetProperty("parentEntityId", out var el) &&
                    el.ValueKind == System.Text.Json.JsonValueKind.String &&
                    visited.Contains(el.GetString() ?? string.Empty))
                {
                    visited.Add(e.Id);
                    added = true;
                }
            }
        }
        for (int i = 0; i < Instance.Entities.Count; ++i)
        {
            var e = Instance.Entities[i];
            if (e != null && visited.Contains(e.Id))
                list.Add((e.Id, i, SceneCodec.EncodeEntity(e)));
        }
        return list;
    }

    private void RecordChangedEntitiesTransaction(string label, List<(string Id, int Index, byte[] Bytes)> beforeSnapshots)
    {
        if (Instance == null || beforeSnapshots == null || beforeSnapshots.Count == 0) return;
        var ops = new List<IUndoOperation>();
        foreach (var (id, beforeIdx, beforeBytes) in beforeSnapshots)
        {
            var afterEntity = Instance.FindEntity(id);
            byte[] afterBytes = afterEntity != null ? SceneCodec.EncodeEntity(afterEntity) : null;
            if (afterBytes != null && beforeBytes.AsSpan().SequenceEqual(afterBytes))
                continue;
            ops.Add(new EntityLifecycleOp(GetScene, OnHistoryMutationApplied, id, beforeIdx, beforeBytes, afterBytes));
        }
        if (ops.Count > 0) RecordTransaction(label, ops);
    }

    private void DrawSceneInstanceSection(IImGui ui, Entity selected)
    {
        ui.SeparatorText("子场景实例 (.scene)");
        var link = selected.SceneInstance;
        if (link == null)
        {
            if (ui.Button("保存为子场景 (.scene)##SaveSub_" + selected.Id))
            {
                string safeName = string.IsNullOrWhiteSpace(selected.Name) ? "SubScene" : selected.Name.Trim();
                foreach (char bad in Path.GetInvalidFileNameChars()) safeName = safeName.Replace(bad, '_');
                saveSubSceneDraft = $"Prefabs/{safeName}.scene";
                saveSubSceneEntityId = selected.Id;
                saveSubSceneOpen = true;
                error = null;
            }
            return;
        }
        ui.TextWrapped("来源：" + (link.SourceScenePath ?? "-"));
        ui.Text($"覆盖字段：{link.Overrides?.Count ?? 0}");
        foreach (var diag in syncDiagnostics)
        {
            if (string.Equals(diag.InstanceId, link.InstanceId, StringComparison.Ordinal))
                ui.TextWrapped("⚠ " + diag.Message);
        }
        string targetRoot = !string.IsNullOrWhiteSpace(root) ? root : EditorService.ContentRootCache;
        if (ui.Button("同步源场景##SyncSub_" + selected.Id) && !string.IsNullOrWhiteSpace(targetRoot))
        {
            var before = SnapshotInstanceEntitiesForUndo(link.InstanceId);
            var res = SceneInstancing.SyncScene(Instance, targetRoot, index: null, currentScenePath: key);
            syncDiagnostics = new List<SceneSyncDiagnostic>(res.Diagnostics);
            if (res.UpdatedEntities > 0) RecordChangedEntitiesTransaction("同步源场景", before);
            error = null;
        }
        ui.SameLine();
        if (ui.Button("应用到源场景##ApplySub_" + selected.Id) && !string.IsNullOrWhiteSpace(targetRoot))
        {
            var before = SnapshotInstanceEntitiesForUndo(link.InstanceId);
            var res = SceneInstancing.ApplyToSourceScene(Instance, link.InstanceId, targetRoot, index: null, applyRootPosition: false, currentScenePath: key);
            syncDiagnostics = new List<SceneSyncDiagnostic>(res.Diagnostics);
            RecordChangedEntitiesTransaction("应用覆盖到源场景", before);
            error = null;
        }
        if (ui.Button("还原覆盖##RevertSub_" + selected.Id) && !string.IsNullOrWhiteSpace(targetRoot))
        {
            var before = SnapshotInstanceEntitiesForUndo(link.InstanceId);
            var res = SceneInstancing.RevertAllOverrides(Instance, link.InstanceId, targetRoot, index: null, keepRootPosition: true, currentScenePath: key);
            syncDiagnostics = new List<SceneSyncDiagnostic>(res.Diagnostics);
            RecordChangedEntitiesTransaction("还原覆盖", before);
            error = null;
        }
        ui.SameLine();
        if (ui.Button("解包##UnpackSub_" + selected.Id))
        {
            var before = SnapshotInstanceEntitiesForUndo(link.InstanceId);
            SceneInstancing.UnpackInstance(Instance, link.InstanceId);
            RecordChangedEntitiesTransaction("解包子场景", before);
            error = null;
        }
    }
}
