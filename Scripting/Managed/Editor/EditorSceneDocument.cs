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
    private readonly HashSet<string> collapsedHierarchyIds = new(StringComparer.Ordinal);
    private readonly Dictionary<string, float[]> cachedInlineVertices = new(StringComparer.Ordinal);
    private string hierarchyFilter = string.Empty;
    private bool keepWorldOnReparent = true;
    private bool choosingParent;
    private bool addingMeshRenderer;
    private string meshDraftEntityId;
    private string meshShaderDraft = string.Empty;
    private string meshPathDraft = string.Empty;
    private string lastLoggedError = string.Empty;

    private void ReportError(string message)
    {
        error = message;
        if (!string.IsNullOrWhiteSpace(message) && !string.Equals(lastLoggedError, message, StringComparison.Ordinal))
        {
            lastLoggedError = message;
            EditorConsoleLog.Global.Record(EditorLogLevel.Error, "Scene", message);
        }
    }

    private void ClearError()
    {
        error = null;
        lastLoggedError = string.Empty;
    }

    private static float[] DefaultInlineTriangle() =>
        new[] { -0.5f, -0.5f, 0.0f, 0.5f, -0.5f, 0.0f, 0.0f, 0.5f, 0.0f };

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
    internal ItemRect? FirstHierarchyFoldRect { get; private set; }
    internal bool FirstHierarchyFoldCollapsed { get; private set; }
    internal ItemRect? InspectorKeepWorldRect { get; private set; }
    internal bool KeepWorldOnReparent => keepWorldOnReparent;
    internal string HierarchyFilter { get => hierarchyFilter; set => hierarchyFilter = value ?? string.Empty; }
    internal bool IsHierarchyCollapsed(string entityId) => !string.IsNullOrEmpty(entityId) && collapsedHierarchyIds.Contains(entityId);
    internal void SetHierarchyCollapsed(string entityId, bool collapsed)
    {
        if (string.IsNullOrEmpty(entityId)) return;
        if (collapsed) collapsedHierarchyIds.Add(entityId);
        else collapsedHierarchyIds.Remove(entityId);
    }

    internal List<(Entity Entity, int Depth)> ComputeHierarchyDisplayRows()
    {
        var rows = new List<(Entity, int)>();
        if (Instance == null) return rows;
        var tree = SceneParentLinks.BuildHierarchySnapshot(Instance);
        string filter = hierarchyFilter.Trim();
        bool hasFilter = filter.Length > 0;
        HashSet<string> filterVisible = null;
        if (hasFilter)
        {
            filterVisible = new HashSet<string>(StringComparer.Ordinal);
            foreach (var e in Instance.Entities)
            {
                if (e == null) continue;
                if ((e.Name ?? string.Empty).IndexOf(filter, StringComparison.OrdinalIgnoreCase) >= 0)
                {
                    string walk = e.Id;
                    while (!string.IsNullOrEmpty(walk) && filterVisible.Add(walk))
                    {
                        if (!tree.EffectiveParentByChild.TryGetValue(walk, out walk))
                            break;
                    }
                }
            }
        }
        var stack = new Stack<(Entity Entity, int Depth)>();
        for (int i = tree.Roots.Count - 1; i >= 0; --i)
            stack.Push((tree.Roots[i], 0));
        while (stack.Count > 0)
        {
            var (entity, depth) = stack.Pop();
            if (hasFilter && !filterVisible.Contains(entity.Id))
                continue;
            rows.Add((entity, depth));
            bool hasChildren = tree.ChildrenByParent.TryGetValue(entity.Id, out var children) && children.Count > 0;
            bool collapsed = !hasFilter && hasChildren && collapsedHierarchyIds.Contains(entity.Id);
            if (hasChildren && !collapsed)
            {
                for (int c = children.Count - 1; c >= 0; --c)
                    stack.Push((children[c], depth + 1));
            }
        }
        return rows;
    }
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
        if (action != "add-mesh")
            throw new ArgumentException("动作与源文件类型不匹配");
        bool isObjSource = path.EndsWith(".obj", StringComparison.OrdinalIgnoreCase);
        bool isMeshProduct = path.EndsWith(".mesh", StringComparison.OrdinalIgnoreCase);
        if (!isObjSource && !isMeshProduct)
            throw new ArgumentException("动作与源文件类型不匹配");
        if (Instance == null) throw new InvalidOperationException("请先打开场景");
        CancelActivePreviewEditIfAny();
        string beforeMeshSel = selection;
        string mesh = isObjSource
            ? SourceImporterEnvironment.MirrorPath(path, ".obj", ".mesh")
            : path.Replace('\\', '/');
        if (!MeshRenderer.ValidMeshPath(mesh))
            throw new ArgumentException($"非法网格路径：{mesh}");
        if (AssetDatabase.TryGetCurrent(out var currentDb))
            currentDb.ReadMeshTriangles(mesh);
        else if (isMeshProduct)
            Mesh.ExpandTriangles(Mesh.Parse(File.ReadAllBytes(source), mesh), mesh);
        else
            AssetDatabase.Current.ReadMeshTriangles(mesh);
        var renderer = GameAssembly.CreateEditorMesh(mesh);
        // ASSET-06 D5：从 AssetArtifacts.json 填充 MeshGuid（支持无源 .mesh 添加到场景后双写稳定 GUID）。
        string meshGuid = TryLookupArtifactGuid(contentRoot, mesh);
        if (!string.IsNullOrEmpty(meshGuid) && string.IsNullOrEmpty(renderer.MeshGuid))
            renderer.MeshGuid = meshGuid;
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

    private static string TryLookupArtifactGuid(string contentRoot, string productPath)
    {
        try
        {
            string projectRoot = Environment.GetEnvironmentVariable("CASCADED_EDITOR_PROJECT_ROOT");
            if (string.IsNullOrWhiteSpace(projectRoot) && !string.IsNullOrWhiteSpace(contentRoot))
                projectRoot = Path.GetDirectoryName(Path.TrimEndingDirectorySeparator(Path.GetFullPath(contentRoot)));
            if (string.IsNullOrWhiteSpace(projectRoot) || !AssetArtifactManifest.Exists(projectRoot))
                return null;
            if (AssetArtifactManifest.TryLoad(projectRoot, out var manifest, out _, out _) &&
                manifest.TryGetByProductPath(productPath, out var entry))
                return entry.AssetGuid;
        }
        catch (Exception) { }
        return null;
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
        collapsedHierarchyIds.Clear();
        cachedInlineVertices.Clear();
        hierarchyFilter = string.Empty;
        choosingParent = false;
        addingMeshRenderer = false;
        meshDraftEntityId = null;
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
            if (!string.IsNullOrWhiteSpace(newRoot))
            {
                try
                {
                    var resolvedDiags = SceneCodec.ResolveAssetReferences(instance, AssetDatabase.ResolveGuidLookupRoot(newRoot));
                    foreach (var d in resolvedDiags)
                    {
                        if (!string.IsNullOrWhiteSpace(d.Diagnostic))
                            Host.LogFromEditor("[场景引用] " + d.Diagnostic);
                    }
                }
                catch (Exception) { }
            }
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
        choosingParent = false;
        addingMeshRenderer = false;
        meshDraftEntityId = null;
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
            var parentComp = candidate.FindComponent(SceneParentLinks.ComponentId);
            if (parentComp == null) continue;
            string pid = SceneParentLinks.ReadParentId(candidate);
            if (!string.IsNullOrEmpty(pid) && string.Equals(pid, targetId, StringComparison.OrdinalIgnoreCase))
            {
                string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(candidate);
                candidate.SetRawComponent(SceneParentLinks.ComponentId, null);
                SceneInstancing.MarkOverride(candidate, SceneInstanceOverrides.ComponentRemoved(SceneParentLinks.ComponentId));
                string[] afterOv = SceneUndoHelpers.SnapshotOverrides(candidate);
                ops.Add(new ComponentDeltaOp(GetScene, OnHistoryMutationApplied, candidate.Id, SceneParentLinks.ComponentId, parentComp, beforeOv, null, afterOv));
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

    internal bool ReparentEntity(string entityId, string newParentId, bool keepWorldTransform = true)
    {
        if (Instance == null || Play.Busy || pending || saveAsOpen || saveSubSceneOpen || string.IsNullOrWhiteSpace(entityId))
            return false;
        var entity = Instance.FindEntity(entityId);
        if (entity == null) return false;

        if (!SceneParentLinks.CanEditParentComponent(entity, SceneComponentRegistry.Active, out string editErr))
        {
            ReportError(editErr);
            return false;
        }

        string normParent = SceneParentLinks.NormalizeParentId(newParentId);
        if (!string.IsNullOrEmpty(normParent) && Instance.FindEntity(normParent) == null)
        {
            ReportError($"目标父实体不存在：{normParent}");
            return false;
        }
        if (SceneParentLinks.WouldCreateCycle(Instance, entityId, normParent))
        {
            ReportError("不能将实体挂到自身或其后代下（会形成父子环路）。");
            return false;
        }

        string currentParent = SceneParentLinks.ReadParentId(entity);
        var beforeComp = entity.FindComponent(SceneParentLinks.ComponentId);
        if (string.Equals(currentParent, normParent, StringComparison.Ordinal) &&
            ((string.IsNullOrEmpty(normParent) && beforeComp == null) || (!string.IsNullOrEmpty(normParent) && beforeComp != null)))
        {
            return false;
        }

        CancelActivePreviewEditIfAny();
        entity.Transform ??= Transform.Identity();
        var beforePos = entity.Transform.Position;
        var beforeRot = entity.Transform.Rotation;
        var beforeScl = entity.Transform.Scale;
        var afterPos = beforePos;
        var afterRot = beforeRot;
        var afterScl = beforeScl;

        if (keepWorldTransform)
        {
            if (!SceneTransformMath.TryComputeLocalTransformForReparent(
                    Instance, entityId, normParent,
                    out afterPos, out afterRot, out afterScl, out string mathErr))
            {
                ReportError(mathErr);
                return false;
            }
        }

        SceneComponentData afterComp;
        try
        {
            afterComp = string.IsNullOrEmpty(normParent)
                ? null
                : SceneParentLinks.CreateOrUpdateParentComponent(entity, normParent, SceneComponentRegistry.Active);
        }
        catch (Exception ex)
        {
            ReportError(ex.Message);
            return false;
        }

        string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(entity);
        entity.SetRawComponent(SceneParentLinks.ComponentId, afterComp);
        entity.Transform.Position = afterPos;
        entity.Transform.Rotation = afterRot;
        entity.Transform.Scale = afterScl;

        if (entity.SceneInstance != null)
        {
            if (afterComp == null)
                SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.ComponentRemoved(SceneParentLinks.ComponentId));
            else
                SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.Component(SceneParentLinks.ComponentId));

            if (beforePos.x != afterPos.x || beforePos.y != afterPos.y || beforePos.z != afterPos.z)
                SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.TransformPosition);
            if (beforeRot.x != afterRot.x || beforeRot.y != afterRot.y || beforeRot.z != afterRot.z)
                SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.TransformRotation);
            if (beforeScl.x != afterScl.x || beforeScl.y != afterScl.y || beforeScl.z != afterScl.z)
                SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.TransformScale);
        }

        string[] afterOv = SceneUndoHelpers.SnapshotOverrides(entity);
        choosingParent = false;
        ClearError();
        RecordTransaction(string.IsNullOrEmpty(normParent) ? "脱离父级" : "调整父子层级", new IUndoOperation[]
        {
            new ReparentDeltaOp(
                GetScene, OnHistoryMutationApplied, entity.Id,
                beforeComp, beforePos, beforeRot, beforeScl, beforeOv,
                afterComp, afterPos, afterRot, afterScl, afterOv)
        });
        return true;
    }

    internal bool AddCameraToSelected()
    {
        if (Instance == null || Play.Busy || pending || saveAsOpen || saveSubSceneOpen || string.IsNullOrEmpty(selection))
            return false;
        var entity = Instance.FindEntity(selection);
        if (entity == null || entity.Camera != null) return false;

        CancelActivePreviewEditIfAny();
        string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(entity);
        var next = new Camera();
        entity.Camera = next;
        SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.Camera);
        string[] afterOv = SceneUndoHelpers.SnapshotOverrides(entity);
        ClearError();
        RecordTransaction("添加相机", new IUndoOperation[]
        {
            new CameraDeltaOp(GetScene, OnHistoryMutationApplied, entity.Id, null, beforeOv, next, afterOv)
        });
        return true;
    }

    internal bool UpdateSelectedCamera(float fov, float nearClip, float farClip, bool allowMerge = true)
    {
        if (Instance == null || Play.Busy || pending || saveAsOpen || saveSubSceneOpen || string.IsNullOrEmpty(selection))
            return false;
        var entity = Instance.FindEntity(selection);
        if (entity?.Camera == null) return false;

        var candidate = new Camera
        {
            VerticalFovDegrees = fov,
            NearClip = nearClip,
            FarClip = farClip,
        };
        if (candidate.InvalidField is string badField)
        {
            ReportError($"相机参数无效（{badField}）：FOV 须在 (0, 180)，Near > 0 且 Far > Near。");
            return false;
        }
        var cur = entity.Camera;
        if (cur.VerticalFovDegrees == candidate.VerticalFovDegrees &&
            cur.NearClip == candidate.NearClip &&
            cur.FarClip == candidate.FarClip)
        {
            return false;
        }

        CancelActivePreviewEditIfAny();
        var beforeCam = cur.Snapshot();
        string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(entity);
        entity.Camera = candidate;
        SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.Camera);
        string[] afterOv = SceneUndoHelpers.SnapshotOverrides(entity);
        ClearError();
        RecordTransaction("修改相机", new IUndoOperation[]
        {
            new CameraDeltaOp(GetScene, OnHistoryMutationApplied, entity.Id, beforeCam, beforeOv, candidate, afterOv)
        }, mergeKey: allowMerge ? $"camera:{entity.Id}" : null);
        return true;
    }

    internal bool RemoveSelectedCamera()
    {
        if (Instance == null || Play.Busy || pending || saveAsOpen || saveSubSceneOpen || string.IsNullOrEmpty(selection))
            return false;
        var entity = Instance.FindEntity(selection);
        if (entity?.Camera == null) return false;

        CancelActivePreviewEditIfAny();
        var beforeCam = entity.Camera.Snapshot();
        string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(entity);
        entity.Camera = null;
        SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.Camera);
        string[] afterOv = SceneUndoHelpers.SnapshotOverrides(entity);
        ClearError();
        RecordTransaction("移除相机", new IUndoOperation[]
        {
            new CameraDeltaOp(GetScene, OnHistoryMutationApplied, entity.Id, beforeCam, beforeOv, null, afterOv)
        });
        return true;
    }

    private string SuggestInitialShaderPath()
    {
        if (Instance != null)
        {
            foreach (var e in Instance.Entities)
            {
                if (!string.IsNullOrWhiteSpace(e?.MeshRenderer?.ShaderPath))
                    return e.MeshRenderer.ShaderPath;
            }
        }
        return string.Empty;
    }

    private static bool TryValidateShaderPath(string raw, out string trimmed, out string error)
    {
        trimmed = (raw ?? string.Empty).Trim();
        error = null;
        try
        {
            var parsed = ShaderReference.Parse(trimmed);
            if (!MeshRenderer.ValidMeshPath(parsed.Entry))
            {
                error = $"着色器入口路径不合法：'{parsed.Entry}'";
                return false;
            }
            return true;
        }
        catch (Exception ex)
        {
            error = $"着色器路径无效：{ex.Message}";
            return false;
        }
    }

    internal bool AddMeshRendererToSelected(string shaderPath)
    {
        if (Instance == null || Play.Busy || pending || saveAsOpen || saveSubSceneOpen || string.IsNullOrEmpty(selection))
            return false;
        var entity = Instance.FindEntity(selection);
        if (entity == null || entity.MeshRenderer != null) return false;

        if (!TryValidateShaderPath(shaderPath, out string trimmedShader, out string shaderErr))
        {
            ReportError(shaderErr);
            return false;
        }

        CancelActivePreviewEditIfAny();
        string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(entity);
        var next = new MeshRenderer
        {
            ShaderPath = trimmedShader,
            ShaderGuid = null,
            Color = SceneValues.Vec(0.8f, 0.8f, 0.8f),
            Vertices = DefaultInlineTriangle(),
            MeshPath = null,
            MeshGuid = null,
        };
        if (next.GeometryError() is string geomErr)
        {
            ReportError(geomErr);
            return false;
        }
        entity.MeshRenderer = next;
        SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.MeshRenderer);
        string[] afterOv = SceneUndoHelpers.SnapshotOverrides(entity);
        addingMeshRenderer = false;
        meshDraftEntityId = null;
        ClearError();
        RecordTransaction("添加网格渲染器", new IUndoOperation[]
        {
            new MeshRendererDeltaOp(GetScene, OnHistoryMutationApplied, entity.Id, null, beforeOv, next, afterOv)
        });
        return true;
    }

    internal bool UpdateSelectedMeshShader(string shaderPath)
    {
        if (Instance == null || Play.Busy || pending || saveAsOpen || saveSubSceneOpen || string.IsNullOrEmpty(selection))
            return false;
        var entity = Instance.FindEntity(selection);
        if (entity?.MeshRenderer == null) return false;

        if (!TryValidateShaderPath(shaderPath, out string trimmed, out string shaderErr))
        {
            ReportError(shaderErr);
            return false;
        }
        if (string.Equals(entity.MeshRenderer.ShaderPath, trimmed, StringComparison.Ordinal))
            return false;

        CancelActivePreviewEditIfAny();
        var before = entity.MeshRenderer.Snapshot();
        string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(entity);
        var next = before.Snapshot();
        next.ShaderPath = trimmed;
        next.ShaderGuid = null; // Clear stale GUID so ResolveAssetReferences never rebinds old shader.
        entity.MeshRenderer = next;
        SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.MeshRenderer);
        string[] afterOv = SceneUndoHelpers.SnapshotOverrides(entity);
        meshDraftEntityId = null;
        ClearError();
        RecordTransaction("修改网格着色器", new IUndoOperation[]
        {
            new MeshRendererDeltaOp(GetScene, OnHistoryMutationApplied, entity.Id, before, beforeOv, next, afterOv)
        });
        return true;
    }

    internal bool UpdateSelectedMeshPath(string rawMeshPath, Func<string, bool> meshReadabilityValidator = null)
    {
        if (Instance == null || Play.Busy || pending || saveAsOpen || saveSubSceneOpen || string.IsNullOrEmpty(selection))
            return false;
        var entity = Instance.FindEntity(selection);
        if (entity?.MeshRenderer == null) return false;

        string trimmed = (rawMeshPath ?? string.Empty).Trim().Replace('\\', '/');
        var before = entity.MeshRenderer.Snapshot();
        var next = before.Snapshot();

        if (string.IsNullOrEmpty(trimmed))
        {
            if (before.MeshPath == null && before.Vertices != null)
                return false;
            next.MeshPath = null;
            next.MeshGuid = null;
            next.Vertices = cachedInlineVertices.TryGetValue(entity.Id, out var prevVerts) && prevVerts?.Length == MeshRenderer.VertexFloatCount
                ? (float[])prevVerts.Clone()
                : DefaultInlineTriangle();
        }
        else
        {
            if (!MeshRenderer.ValidMeshPath(trimmed) || !trimmed.EndsWith(".mesh", StringComparison.OrdinalIgnoreCase))
            {
                ReportError("网格路径必须是合法的相对 .mesh 路径（留空则切回内联三角形）。");
                return false;
            }
            if (string.Equals(before.MeshPath, trimmed, StringComparison.Ordinal))
                return false;
            bool readable = false;
            if (meshReadabilityValidator != null)
            {
                readable = meshReadabilityValidator(trimmed);
            }
            else if (AssetDatabase.Current != null)
            {
                try
                {
                    AssetDatabase.Current.ReadMeshTriangles(trimmed);
                    readable = true;
                }
                catch (Exception ex)
                {
                    ReportError($"无法读取网格资产 '{trimmed}'：{ex.Message}");
                    return false;
                }
            }
            else
            {
                ReportError($"无法校验网格资产 '{trimmed}'：资产数据库未就绪。");
                return false;
            }
            if (!readable)
            {
                ReportError($"网格资产 '{trimmed}' 不存在或不可读。");
                return false;
            }
            if (before.Vertices != null && before.Vertices.Length == MeshRenderer.VertexFloatCount)
                cachedInlineVertices[entity.Id] = (float[])before.Vertices.Clone();
            next.Vertices = null;
            next.MeshPath = trimmed;
            next.MeshGuid = null; // Clear stale GUID so ResolveAssetReferences never rebinds old mesh.
        }

        if (next.GeometryError() is string geomErr)
        {
            ReportError(geomErr);
            return false;
        }

        CancelActivePreviewEditIfAny();
        string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(entity);
        entity.MeshRenderer = next;
        SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.MeshRenderer);
        string[] afterOv = SceneUndoHelpers.SnapshotOverrides(entity);
        meshDraftEntityId = null;
        ClearError();
        RecordTransaction("修改网格路径", new IUndoOperation[]
        {
            new MeshRendererDeltaOp(GetScene, OnHistoryMutationApplied, entity.Id, before, beforeOv, next, afterOv)
        });
        return true;
    }

    internal bool UpdateSelectedMeshColor(float r, float g, float b, bool allowMerge = true)
    {
        if (Instance == null || Play.Busy || pending || saveAsOpen || saveSubSceneOpen || string.IsNullOrEmpty(selection))
            return false;
        var entity = Instance.FindEntity(selection);
        if (entity?.MeshRenderer == null) return false;
        if (!float.IsFinite(r) || !float.IsFinite(g) || !float.IsFinite(b))
        {
            ReportError("网格颜色必须是有限数值。");
            return false;
        }
        var cur = entity.MeshRenderer.Color;
        if (cur.x == r && cur.y == g && cur.z == b)
            return false;

        CancelActivePreviewEditIfAny();
        var before = entity.MeshRenderer.Snapshot();
        string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(entity);
        var next = before.Snapshot();
        next.Color = SceneValues.Vec(r, g, b);
        entity.MeshRenderer = next;
        SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.MeshRenderer);
        string[] afterOv = SceneUndoHelpers.SnapshotOverrides(entity);
        ClearError();
        RecordTransaction("修改网格颜色", new IUndoOperation[]
        {
            new MeshRendererDeltaOp(GetScene, OnHistoryMutationApplied, entity.Id, before, beforeOv, next, afterOv)
        }, mergeKey: allowMerge ? $"mesh:{entity.Id}:color" : null);
        return true;
    }

    internal bool RemoveSelectedMeshRenderer()
    {
        if (Instance == null || Play.Busy || pending || saveAsOpen || saveSubSceneOpen || string.IsNullOrEmpty(selection))
            return false;
        var entity = Instance.FindEntity(selection);
        if (entity?.MeshRenderer == null) return false;

        CancelActivePreviewEditIfAny();
        var before = entity.MeshRenderer.Snapshot();
        string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(entity);
        entity.MeshRenderer = null;
        SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.MeshRenderer);
        string[] afterOv = SceneUndoHelpers.SnapshotOverrides(entity);
        meshDraftEntityId = null;
        ClearError();
        RecordTransaction("移除网格渲染器", new IUndoOperation[]
        {
            new MeshRendererDeltaOp(GetScene, OnHistoryMutationApplied, entity.Id, before, beforeOv, null, afterOv)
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

    internal bool TrySaveSubScene(string fallbackContentRoot, string entityId, string rawRelativePath)
    {
        if (Play.Busy || Instance == null || string.IsNullOrWhiteSpace(entityId)) return false;
        try
        {
            string targetRoot = !string.IsNullOrWhiteSpace(root) ? root : fallbackContentRoot;
            if (string.IsNullOrWhiteSpace(targetRoot))
                throw new InvalidOperationException("当前工程缺少内容根");
            string normalized = (rawRelativePath ?? string.Empty).Trim().Replace('\\', '/');
            if (string.IsNullOrWhiteSpace(normalized) || !normalized.EndsWith(".scene", StringComparison.OrdinalIgnoreCase))
                throw new ArgumentException("子场景路径必须以 .scene 结尾");
            if (HasSavedKey && string.Equals(normalized, key.Replace('\\', '/'), StringComparison.OrdinalIgnoreCase))
                throw new InvalidOperationException("不能将子场景覆盖保存到当前已打开的场景自身（会形成自嵌套）。");
            string fullPath = AssetDatabase.ContentPath(targetRoot, normalized);
            CancelActivePreviewEditIfAny();

            // B4: Compute exact full reference closure (components + scripts), extract WITHOUT mutating source,
            // write to disk atomically FIRST, and only then link source entities & record undo transaction.
            var affectedIds = SceneInstancing.CollectExtractSubtreeIds(Instance, new[] { entityId });
            var beforeSnapshots = SnapshotEntitySetForUndo(affectedIds);
            var extracted = SceneInstancing.ExtractSubScene(
                Instance,
                new[] { entityId },
                sceneName: Path.GetFileNameWithoutExtension(normalized),
                linkSourceEntities: false,
                savedRelativePath: normalized);
            byte[] encoded = SceneCodec.Encode(extracted);
            string dir = Path.GetDirectoryName(fullPath);
            if (!string.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
            AssetMeta.WriteBytesAtomic(fullPath, encoded);

            SceneInstancing.LinkExtractedSourceEntities(Instance, affectedIds, extracted.AssetGuid, normalized);
            ImGuiEditorShell.References.Invalidate();
            RecordChangedEntitiesTransaction("保存为子场景", beforeSnapshots);
            saveSubSceneOpen = false;
            saveSubSceneEntityId = null;
            ClearError();
            return true;
        }
        catch (Exception ex)
        {
            ReportError(ex.Message);
            return false;
        }
    }

    internal void DrawHierarchy(IImGui ui, Action selected, string contentRoot, string defaultScene)
    {
        EmptyNewSceneRect = null;
        EmptyOpenDefaultRect = null;
        FirstHierarchyFoldRect = null;
        FirstHierarchyFoldCollapsed = false;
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
        var tree = SceneParentLinks.BuildHierarchySnapshot(Instance);
        string filter = hierarchyFilter.Trim();
        bool hasFilter = filter.Length > 0;
        HashSet<string> filterVisible = null;
        if (hasFilter)
        {
            filterVisible = new HashSet<string>(StringComparer.Ordinal);
            foreach (var e in Instance.Entities)
            {
                if (e == null) continue;
                if ((e.Name ?? string.Empty).IndexOf(filter, StringComparison.OrdinalIgnoreCase) >= 0)
                {
                    string walk = e.Id;
                    while (!string.IsNullOrEmpty(walk) && filterVisible.Add(walk))
                    {
                        if (!tree.EffectiveParentByChild.TryGetValue(walk, out walk))
                            break;
                    }
                }
            }
        }

        bool locked = Play.Busy || pending || saveAsOpen || saveSubSceneOpen;
        (string ChildId, string TargetParentId)? pendingReparent = null;
        bool anyDragging = false;
        const string EntityDragType = "CASCADED_ENTITY";
        const float IndentStep = 14.0f;

        // Iterative explicit stack rendering (O(N), zero recursion overflow on deep chains).
        var stack = new Stack<(Entity Entity, int Depth)>();
        for (int i = tree.Roots.Count - 1; i >= 0; --i)
            stack.Push((tree.Roots[i], 0));

        while (stack.Count > 0)
        {
            var (entity, depth) = stack.Pop();
            if (hasFilter && !filterVisible.Contains(entity.Id))
                continue;

            bool hasChildren = tree.ChildrenByParent.TryGetValue(entity.Id, out var children) && children.Count > 0;
            bool collapsed = !hasFilter && hasChildren && collapsedHierarchyIds.Contains(entity.Id);

            float indentWidth = depth * IndentStep;
            if (indentWidth > 0.0f) ui.Indent(indentWidth);
            try
            {
                if (hasChildren)
                {
                    bool clickFold = ui.Button((collapsed ? "[+]" : "[-]") + "##Fold_" + entity.Id);
                    if (FirstHierarchyFoldRect == null)
                    {
                        FirstHierarchyFoldRect = ui.LastItemRect();
                        FirstHierarchyFoldCollapsed = collapsed;
                    }
                    if (clickFold)
                    {
                        if (collapsed) collapsedHierarchyIds.Remove(entity.Id);
                        else collapsedHierarchyIds.Add(entity.Id);
                        if (FirstHierarchyFoldRect != null && string.Equals(entity.Id, tree.Roots.Count > 0 ? entity.Id : string.Empty, StringComparison.Ordinal))
                            FirstHierarchyFoldCollapsed = !collapsed;
                    }
                    ui.SameLine();
                }

                string suffix = tree.CycleEntityIds.Contains(entity.Id) ? " [环]"
                    : tree.BrokenParentEntityIds.Contains(entity.Id) ? " [断链]"
                    : tree.ConflictEntityIds.Contains(entity.Id) ? " [冲突]"
                    : string.Empty;

                if (ui.Selectable((entity.Name ?? string.Empty) + suffix + "##" + entity.Id, entity.Id == selection) && !pending && !Play.Busy)
                {
                    CancelActivePreviewEditIfAny();
                    history.BreakMergeChain();
                    selection = entity.Id;
                    choosingParent = false;
                    addingMeshRenderer = false;
                    meshDraftEntityId = null;
                    selected();
                }

                if (!locked)
                {
                    if (ui.BeginDragDropTextSource(EntityDragType, entity.Id, entity.Name ?? entity.Id))
                        anyDragging = true;
                    if (ui.AcceptDragDropTextTarget(EntityDragType))
                    {
                        string draggedId = ui.AcceptedText();
                        if (!string.IsNullOrEmpty(draggedId))
                            pendingReparent = (draggedId, entity.Id);
                    }
                }
            }
            finally
            {
                if (indentWidth > 0.0f) ui.Unindent(indentWidth);
            }

            if (hasChildren && !collapsed)
            {
                for (int c = children.Count - 1; c >= 0; --c)
                    stack.Push((children[c], depth + 1));
            }
        }

        // Compact actions & root drop target placed BELOW entity list to preserve existing top-row pixel offsets.
        ui.Separator();
        if (!locked)
        {
            ui.Selectable((anyDragging ? "[释放设为根级]" : "拖到此处设为根级") + "##HierarchyDropRoot", false);
            if (ui.AcceptDragDropTextTarget(EntityDragType))
            {
                string draggedId = ui.AcceptedText();
                if (!string.IsNullOrEmpty(draggedId))
                    pendingReparent = (draggedId, string.Empty);
            }
        }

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

        if (ui.InputText("过滤##HierarchyFilter", hierarchyFilter))
            hierarchyFilter = ui.AcceptedText();
        if (hierarchyFilter.Length > 0)
        {
            ui.SameLine();
            if (ui.Button("清空##HierarchyFilterClear"))
                hierarchyFilter = string.Empty;
        }

        if (pendingReparent is { } drop)
        {
            if (ReparentEntity(drop.ChildId, drop.TargetParentId, keepWorldOnReparent))
                selected();
        }
    }

    internal void DrawInspector(IImGui ui)
    {
        InspectorKeepWorldRect = null;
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
                DrawParentSection(ui, selected);
                DrawCameraSection(ui, selected);
                DrawMeshRendererSection(ui, selected);
                scriptInspector.Draw(
                    ui, selected, Generation, ref dirty,
                    getScene: GetScene,
                    onUndoApplied: OnHistoryMutationApplied,
                    recordTransaction: (lbl, ops) => RecordTransaction(lbl, ops));
                DrawSceneInstanceSection(ui, selected);
            }
        }
        catch (Exception ex) { ReportError(ex.Message); }
        if (error != null) ui.Text(error);
        if (Play.Error != null) ui.Text(Play.Error);
    }

    private void DrawParentSection(IImGui ui, Entity selected)
    {
        ui.SeparatorText("父级关系");
        if (!SceneParentLinks.CanEditParentComponent(selected, SceneComponentRegistry.Active, out string editErr))
        {
            ui.TextWrapped(editErr);
            return;
        }
        SceneParentLinks.TryReadParentId(selected, out string currentParentId, out _);
        Entity currentParent = string.IsNullOrEmpty(currentParentId) ? null : Instance.FindEntity(currentParentId);
        string parentLabel = string.IsNullOrEmpty(currentParentId)
            ? "无 (根级)"
            : (currentParent != null ? currentParent.Name : $"缺失 ({currentParentId})");
        ui.Text("当前父级：" + parentLabel);
        keepWorldOnReparent = ui.Checkbox("保持世界位姿##KeepWorld_" + selected.Id, keepWorldOnReparent);
        InspectorKeepWorldRect = ui.LastItemRect();

        if (ui.Button((choosingParent ? "取消选择" : "更改父级") + "##ChooseParent_" + selected.Id))
            choosingParent = !choosingParent;
        if (!string.IsNullOrEmpty(currentParentId))
        {
            ui.SameLine();
            if (ui.Button("脱离父级##DetachParent_" + selected.Id))
                ReparentEntity(selected.Id, string.Empty, keepWorldOnReparent);
        }

        if (choosingParent)
        {
            bool anyCandidate = false;
            foreach (var cand in Instance.Entities)
            {
                if (cand == null || string.Equals(cand.Id, selected.Id, StringComparison.Ordinal))
                    continue;
                if (SceneParentLinks.WouldCreateCycle(Instance, selected.Id, cand.Id))
                    continue;
                anyCandidate = true;
                bool isCurrent = string.Equals(cand.Id, currentParentId, StringComparison.Ordinal);
                if (ui.Selectable((cand.Name ?? cand.Id) + "##PickParent_" + selected.Id + "_" + cand.Id, isCurrent))
                {
                    ReparentEntity(selected.Id, cand.Id, keepWorldOnReparent);
                    choosingParent = false;
                    break;
                }
            }
            if (!anyCandidate) ui.Text("无可用非环父实体");
        }
    }

    private void DrawCameraSection(IImGui ui, Entity selected)
    {
        ui.SeparatorText("相机");
        if (selected.Camera == null)
        {
            if (ui.Button("+ 添加 Camera##AddCam_" + selected.Id))
                AddCameraToSelected();
            return;
        }
        var cam = selected.Camera;
        float fov = ui.InputFloat("FOV##CamFov_" + selected.Id, cam.VerticalFovDegrees);
        float near = ui.InputFloat("Near##CamNear_" + selected.Id, cam.NearClip);
        float far = ui.InputFloat("Far##CamFar_" + selected.Id, cam.FarClip);
        if (fov != cam.VerticalFovDegrees || near != cam.NearClip || far != cam.FarClip)
            UpdateSelectedCamera(fov, near, far, allowMerge: true);
        if (ui.Button("移除 Camera##RemCam_" + selected.Id))
            RemoveSelectedCamera();
    }

    private void DrawMeshRendererSection(IImGui ui, Entity selected)
    {
        ui.SeparatorText("网格渲染器");
        if (selected.MeshRenderer == null)
        {
            if (ui.Button((addingMeshRenderer ? "取消添加" : "+ 添加 MeshRenderer") + "##AddMeshToggle_" + selected.Id))
            {
                addingMeshRenderer = !addingMeshRenderer;
                if (addingMeshRenderer) meshShaderDraft = SuggestInitialShaderPath();
            }
            if (addingMeshRenderer)
            {
                if (ui.InputText("着色器##NewMeshShader_" + selected.Id, meshShaderDraft))
                    meshShaderDraft = ui.AcceptedText();
                if (ui.Button("确认添加##ConfirmAddMesh_" + selected.Id))
                    AddMeshRendererToSelected(meshShaderDraft);
            }
            return;
        }

        if (!string.Equals(meshDraftEntityId, selected.Id, StringComparison.Ordinal))
        {
            meshDraftEntityId = selected.Id;
            meshShaderDraft = selected.MeshRenderer.ShaderPath ?? string.Empty;
            meshPathDraft = selected.MeshRenderer.MeshPath ?? string.Empty;
        }

        if (ui.InputText("着色器##MeshShader_" + selected.Id, meshShaderDraft))
            meshShaderDraft = ui.AcceptedText();
        ui.SameLine();
        if (ui.Button("应用##ApplyMeshShader_" + selected.Id))
            UpdateSelectedMeshShader(meshShaderDraft);

        if (ui.InputText("网格##MeshPath_" + selected.Id, meshPathDraft))
            meshPathDraft = ui.AcceptedText();
        ui.SameLine();
        if (ui.Button("应用##ApplyMeshPath_" + selected.Id))
            UpdateSelectedMeshPath(meshPathDraft);

        var curColor = selected.MeshRenderer.Color;
        var editedColor = ui.ColorEdit("颜色##MeshColor_" + selected.Id,
            new ColorValue { r = curColor.x, g = curColor.y, b = curColor.z, a = 1.0f }, alpha: false);
        if (editedColor.r != curColor.x || editedColor.g != curColor.y || editedColor.b != curColor.z)
            UpdateSelectedMeshColor(editedColor.r, editedColor.g, editedColor.b, allowMerge: true);

        if (ui.Button("移除 MeshRenderer##RemMesh_" + selected.Id))
            RemoveSelectedMeshRenderer();
    }

    private List<(string Id, int Index, byte[] Bytes)> SnapshotEntitySetForUndo(ISet<string> entityIds)
    {
        var list = new List<(string, int, byte[])>();
        if (Instance == null || entityIds == null || entityIds.Count == 0) return list;
        for (int i = 0; i < Instance.Entities.Count; ++i)
        {
            var e = Instance.Entities[i];
            if (e != null && entityIds.Contains(e.Id))
                list.Add((e.Id, i, SceneCodec.EncodeEntity(e)));
        }
        return list;
    }

    private List<(string Id, int Index, byte[] Bytes)> SnapshotSameTemplateInstancesForUndo(SceneInstanceLink link)
    {
        var list = new List<(string, int, byte[])>();
        if (Instance == null || link == null) return list;
        for (int i = 0; i < Instance.Entities.Count; ++i)
        {
            var e = Instance.Entities[i];
            var l = e?.SceneInstance;
            if (l == null) continue;
            bool same = string.Equals(l.InstanceId, link.InstanceId, StringComparison.Ordinal) ||
                        (!string.IsNullOrEmpty(link.SourceSceneGuid) &&
                         string.Equals(l.SourceSceneGuid, link.SourceSceneGuid, StringComparison.OrdinalIgnoreCase)) ||
                        (!string.IsNullOrEmpty(link.SourceScenePath) &&
                         string.Equals(l.SourceScenePath, link.SourceScenePath, StringComparison.OrdinalIgnoreCase));
            if (same)
                list.Add((e.Id, i, SceneCodec.EncodeEntity(e)));
        }
        return list;
    }

    private List<(string Id, int Index, byte[] Bytes)> SnapshotAllInstancedEntitiesForUndo()
    {
        var list = new List<(string, int, byte[])>();
        if (Instance == null) return list;
        for (int i = 0; i < Instance.Entities.Count; ++i)
        {
            var e = Instance.Entities[i];
            if (e?.SceneInstance != null)
                list.Add((e.Id, i, SceneCodec.EncodeEntity(e)));
        }
        return list;
    }

    internal SceneSyncResult ApplyInstanceToSourceForUndo(string instanceId, string targetRoot, bool applyRootPosition = false)
    {
        if (Instance == null || Play.Busy || pending || string.IsNullOrWhiteSpace(instanceId) || string.IsNullOrWhiteSpace(targetRoot))
            return new SceneSyncResult();
        SceneInstanceLink link = null;
        foreach (var e in Instance.Entities)
        {
            if (e?.SceneInstance != null && string.Equals(e.SceneInstance.InstanceId, instanceId, StringComparison.Ordinal))
            {
                link = e.SceneInstance;
                break;
            }
        }
        if (link == null) return new SceneSyncResult();
        var before = SnapshotSameTemplateInstancesForUndo(link);
        var res = SceneInstancing.ApplyToSourceScene(Instance, instanceId, targetRoot, index: null, applyRootPosition: applyRootPosition, currentScenePath: key);
        syncDiagnostics = new List<SceneSyncDiagnostic>(res.Diagnostics);
        meshDraftEntityId = null;
        RecordChangedEntitiesTransaction("应用覆盖到源场景", before);
        ClearError();
        return res;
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
            var before = SnapshotAllInstancedEntitiesForUndo();
            var res = SceneInstancing.SyncScene(Instance, targetRoot, index: null, currentScenePath: key);
            syncDiagnostics = new List<SceneSyncDiagnostic>(res.Diagnostics);
            meshDraftEntityId = null;
            if (res.UpdatedEntities > 0) RecordChangedEntitiesTransaction("同步源场景", before);
            error = null;
        }
        ui.SameLine();
        if (ui.Button("应用到源场景##ApplySub_" + selected.Id) && !string.IsNullOrWhiteSpace(targetRoot))
        {
            ApplyInstanceToSourceForUndo(link.InstanceId, targetRoot, applyRootPosition: false);
        }
        if (ui.Button("还原覆盖##RevertSub_" + selected.Id) && !string.IsNullOrWhiteSpace(targetRoot))
        {
            var before = SnapshotInstanceEntitiesForUndo(link.InstanceId);
            var res = SceneInstancing.RevertAllOverrides(Instance, link.InstanceId, targetRoot, index: null, keepRootPosition: true, currentScenePath: key);
            syncDiagnostics = new List<SceneSyncDiagnostic>(res.Diagnostics);
            meshDraftEntityId = null;
            RecordChangedEntitiesTransaction("还原覆盖", before);
            error = null;
        }
        ui.SameLine();
        if (ui.Button("解包##UnpackSub_" + selected.Id))
        {
            var before = SnapshotInstanceEntitiesForUndo(link.InstanceId);
            SceneInstancing.UnpackInstance(Instance, link.InstanceId);
            meshDraftEntityId = null;
            RecordChangedEntitiesTransaction("解包子场景", before);
            error = null;
        }
    }
}
