using System;
using System.Collections.Generic;
using System.IO;
using Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Generated.Bindings.ImguiDisplay;
using Scripting.Managed.Assets;
using Scripting.Managed.Assets.Importers;
using Scripting.Managed.Scene;
using SceneModel = Scripting.Managed.Scene.Scene;

namespace Scripting.Managed.Editor;

// IMeshAuthoring moved to Scripting/Managed/IMeshAuthoring.cs (pure runtime contract, same namespace)

internal sealed class EditorSceneDocument
{
    private enum PendingActionKind { None, New, Open, Close }

    // ImGuiWindowFlags_NoCollapse (32) | ImGuiWindowFlags_AlwaysAutoResize (64) | ImGuiWindowFlags_NoDocking (1024)
    private const int FloatingDialogFlags = 32 | 64 | 1024;

    private string root, key, selection, error, nextRoot, nextKey;
    private readonly List<string> selectedOrder = new();
    private readonly HashSet<string> selectedSet = new(StringComparer.Ordinal);
    private string selectionAnchor;
    private float batchOffsetX, batchOffsetY, batchOffsetZ;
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
    internal IReadOnlyList<string> SelectedIds => selectedOrder;
    internal string SelectionAnchor => selectionAnchor;
    internal bool IsSelected(string entityId) => !string.IsNullOrEmpty(entityId) && selectedSet.Contains(entityId);
    internal string HierarchyDropHoveredEntityId { get; private set; }
    internal bool HierarchyRootDropHovered { get; private set; }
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
    internal bool KeepWorldOnReparent { get => keepWorldOnReparent; set => keepWorldOnReparent = value; }
    internal string HierarchyFilter { get => hierarchyFilter; set => hierarchyFilter = value ?? string.Empty; }
    internal bool IsHierarchyCollapsed(string entityId) => !string.IsNullOrEmpty(entityId) && collapsedHierarchyIds.Contains(entityId);
    internal void SetHierarchyCollapsed(string entityId, bool collapsed)
    {
        if (string.IsNullOrEmpty(entityId)) return;
        if (collapsed) collapsedHierarchyIds.Add(entityId);
        else collapsedHierarchyIds.Remove(entityId);
    }

    private bool EntityExists(string entityId) =>
        !string.IsNullOrEmpty(entityId) && Instance != null && Instance.FindEntity(entityId) != null;

    internal void SetSingleSelection(string entityId)
    {
        string id = EntityExists(entityId) ? entityId : null;
        selectedOrder.Clear();
        selectedSet.Clear();
        if (id != null)
        {
            selectedOrder.Add(id);
            selectedSet.Add(id);
        }
        selection = id;
        selectionAnchor = id;
    }

    internal void ClearSelection() => SetSingleSelection(null);

    /// <summary>Removes stale IDs from the selection set (run after Undo/Redo, scene switches or mutations).</summary>
    internal void PruneSelection()
    {
        for (int i = selectedOrder.Count - 1; i >= 0; --i)
        {
            string id = selectedOrder[i];
            if (!EntityExists(id))
            {
                selectedOrder.RemoveAt(i);
                selectedSet.Remove(id);
            }
        }
        selectedSet.Clear();
        foreach (string id in selectedOrder) selectedSet.Add(id);
        if (!string.IsNullOrEmpty(selection) && selectedSet.Contains(selection))
        {
            // primary stays inside the surviving set
        }
        else if (EntityExists(selection))
        {
            selectedOrder.Add(selection);
            selectedSet.Add(selection);
        }
        else
        {
            selection = selectedOrder.Count > 0 ? selectedOrder[^1] : null;
        }
        if (string.IsNullOrEmpty(selectionAnchor) || !EntityExists(selectionAnchor))
            selectionAnchor = selection;
    }

    internal static List<string> GetTopLevelSelectedRoots(SceneModel scene, IReadOnlyCollection<string> ids)
    {
        var result = new List<string>();
        if (scene == null || ids == null || ids.Count == 0) return result;
        var selected = new HashSet<string>(StringComparer.Ordinal);
        foreach (string id in ids)
            if (!string.IsNullOrEmpty(id) && scene.FindEntity(id) != null)
                selected.Add(id);
        if (selected.Count == 0) return result;
        var snapshot = SceneParentLinks.BuildHierarchySnapshot(scene);
        foreach (var entity in scene.Entities)
        {
            if (entity == null || !selected.Contains(entity.Id)) continue;
            bool hasSelectedAncestor = false;
            var visited = new HashSet<string>(StringComparer.Ordinal) { entity.Id };
            string cursor = entity.Id;
            while (snapshot.EffectiveParentByChild.TryGetValue(cursor, out string parent) &&
                   !string.IsNullOrEmpty(parent))
            {
                if (selected.Contains(parent))
                {
                    hasSelectedAncestor = true;
                    break;
                }
                if (!visited.Add(parent)) break;
                cursor = parent;
            }
            if (!hasSelectedAncestor) result.Add(entity.Id);
        }
        return result;
    }

    internal void ApplyHierarchyClick(string entityId, uint modifiers)
    {
        if (!EntityExists(entityId)) return;
        uint mods = modifiers & 7u;
        bool ctrl = (mods & 1u) != 0;
        bool shift = (mods & 2u) != 0;
        if (shift)
        {
            var rows = ComputeHierarchyDisplayRows();
            int clickedIndex = -1;
            int anchorIndex = -1;
            for (int i = 0; i < rows.Count; ++i)
            {
                string id = rows[i].Entity?.Id;
                if (string.Equals(id, entityId, StringComparison.Ordinal)) clickedIndex = i;
                if (!string.IsNullOrEmpty(selectionAnchor) &&
                    string.Equals(id, selectionAnchor, StringComparison.Ordinal)) anchorIndex = i;
            }
            if (clickedIndex < 0) return;
            if (anchorIndex < 0)
            {
                SetSingleSelection(entityId);
                return;
            }
            int lo = Math.Min(anchorIndex, clickedIndex);
            int hi = Math.Max(anchorIndex, clickedIndex);
            selectedOrder.Clear();
            selectedSet.Clear();
            for (int i = lo; i <= hi; ++i)
            {
                string id = rows[i].Entity.Id;
                selectedOrder.Add(id);
                selectedSet.Add(id);
            }
            selection = entityId;
            // Keep selectionAnchor unchanged so repeated Shift+Click adjusts the range continuously.
            return;
        }
        if (ctrl)
        {
            if (selectedSet.Contains(entityId))
            {
                selectedSet.Remove(entityId);
                selectedOrder.Remove(entityId);
                if (string.Equals(selection, entityId, StringComparison.Ordinal))
                    selection = selectedOrder.Count > 0 ? selectedOrder[^1] : null;
            }
            else
            {
                selectedOrder.Add(entityId);
                selectedSet.Add(entityId);
                selection = entityId;
            }
            selectionAnchor = entityId;
            return;
        }
        SetSingleSelection(entityId);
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
                SetSingleSelection(created[0].Id);
                RecordTransaction("实例化子场景", ops, beforeSel);
            }
            error = null;
            return $"已实例化子场景：{path}（{created.Count} 个实体）";
        }
        if (action != "add-mesh")
            throw new ArgumentException("动作与源文件类型不匹配");
        bool isObjSource = path.EndsWith(".obj", StringComparison.OrdinalIgnoreCase);
        bool isGltfSource = path.EndsWith(".glb", StringComparison.OrdinalIgnoreCase) ||
                            path.EndsWith(".gltf", StringComparison.OrdinalIgnoreCase);
        bool isMeshProduct = path.EndsWith(".mesh", StringComparison.OrdinalIgnoreCase);
        if (!isObjSource && !isGltfSource && !isMeshProduct)
            throw new ArgumentException("动作与源文件类型不匹配");
        if (Instance == null) throw new InvalidOperationException("请先打开场景");
        CancelActivePreviewEditIfAny();
        string beforeMeshSel = selection;
        string mesh;
        if (isObjSource)
            mesh = SourceImporterEnvironment.MirrorPath(path, ".obj", ".mesh");
        else if (isGltfSource)
            mesh = ResolveModelPrimaryMeshPath(contentRoot, path.Replace('\\', '/'))
                   ?? throw new InvalidOperationException($"找不到 {path} 对应的已导入 .mesh 子产物");
        else
            mesh = path.Replace('\\', '/');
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
        SetSingleSelection(entity.Id);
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
            ClearSelection();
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
        ClearSelection();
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
        SetSingleSelection(step.BeforeSelection != null && Instance.FindEntity(step.BeforeSelection) != null
            ? step.BeforeSelection
            : null);
        PruneSelection();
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
        SetSingleSelection(step.AfterSelection != null && Instance.FindEntity(step.AfterSelection) != null
            ? step.AfterSelection
            : null);
        PruneSelection();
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
        SetSingleSelection(entity.Id);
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
        SetSingleSelection(clone.Id);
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
        SetSingleSelection(selection);
        componentInspector.Reset();
        scriptInspector.Reset();
        RecordTransaction("删除实体", ops, beforeSel);
        return true;
    }

    private sealed class ReparentPlan
    {
        internal Entity Entity;
        internal string NormParent;
        internal SceneComponentData BeforeComp;
        internal SceneComponentData AfterComp;
        internal string CurrentParent;
        internal float3 BeforePos, BeforeRot, BeforeScale;
        internal float3 AfterPos, AfterRot, AfterScale;
        internal string[] BeforeOverrides;
        internal bool Unchanged;
    }

    private static bool SameFloat3(float3 a, float3 b) => a.x == b.x && a.y == b.y && a.z == b.z;

    private bool RejectDrop(string message)
    {
        error = message;
        if (!string.IsNullOrWhiteSpace(message))
            EditorConsoleLog.Global.Record(EditorLogLevel.Warning, "Scene", message);
        return false;
    }

    private void RollbackAddedEntities(IReadOnlyList<Entity> created)
    {
        if (Instance == null || created == null) return;
        for (int i = created.Count - 1; i >= 0; --i)
        {
            var entity = created[i];
            if (entity != null) Instance.RemoveEntityById(entity.Id, out _, out _);
        }
    }

    /// <summary>Stage-1 pure validation/planning for reparenting one entity (no scene mutation).</summary>
    private bool TryPlanReparent(Entity entity, string normParent, bool keepWorldTransform, out ReparentPlan plan)
    {
        plan = null;
        if (Instance == null || entity == null) return false;
        if (!SceneParentLinks.CanEditParentComponent(entity, SceneComponentRegistry.Active, out string editErr))
        {
            ReportError(editErr);
            return false;
        }
        var beforeComp = entity.FindComponent(SceneParentLinks.ComponentId);
        string currentParent = SceneParentLinks.ReadParentId(entity);
        bool sameParent = string.Equals(currentParent, normParent, StringComparison.Ordinal) &&
            ((string.IsNullOrEmpty(normParent) && beforeComp == null) ||
             (!string.IsNullOrEmpty(normParent) && beforeComp != null));
        entity.Transform ??= Transform.Identity();
        var beforePos = entity.Transform.Position;
        var beforeRot = entity.Transform.Rotation;
        var beforeScale = entity.Transform.Scale;
        var afterPos = beforePos;
        var afterRot = beforeRot;
        var afterScale = beforeScale;
        if (keepWorldTransform && !sameParent)
        {
            if (!SceneTransformMath.TryComputeLocalTransformForReparent(
                    Instance, entity.Id, normParent,
                    out afterPos, out afterRot, out afterScale, out string mathErr))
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
        plan = new ReparentPlan
        {
            Entity = entity,
            NormParent = normParent,
            BeforeComp = beforeComp,
            AfterComp = afterComp,
            CurrentParent = currentParent,
            BeforePos = beforePos,
            BeforeRot = beforeRot,
            BeforeScale = beforeScale,
            AfterPos = afterPos,
            AfterRot = afterRot,
            AfterScale = afterScale,
            BeforeOverrides = SceneUndoHelpers.SnapshotOverrides(entity),
            Unchanged = sameParent,
        };
        return true;
    }

    /// <summary>Stage-2 applies a validated reparent plan and returns its O(1) delta undo op.</summary>
    private ReparentDeltaOp ApplyReparentPlanAndCreateOp(ReparentPlan plan)
    {
        var entity = plan.Entity;
        entity.Transform ??= Transform.Identity();
        entity.SetRawComponent(SceneParentLinks.ComponentId, plan.AfterComp);
        entity.Transform.Position = plan.AfterPos;
        entity.Transform.Rotation = plan.AfterRot;
        entity.Transform.Scale = plan.AfterScale;
        if (entity.SceneInstance != null)
        {
            if (plan.AfterComp == null)
                SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.ComponentRemoved(SceneParentLinks.ComponentId));
            else
                SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.Component(SceneParentLinks.ComponentId));
            if (!SameFloat3(plan.BeforePos, plan.AfterPos))
                SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.TransformPosition);
            if (!SameFloat3(plan.BeforeRot, plan.AfterRot))
                SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.TransformRotation);
            if (!SameFloat3(plan.BeforeScale, plan.AfterScale))
                SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.TransformScale);
        }
        string[] afterOverrides = SceneUndoHelpers.SnapshotOverrides(entity);
        return new ReparentDeltaOp(
            GetScene, OnHistoryMutationApplied, entity.Id,
            plan.BeforeComp, plan.BeforePos, plan.BeforeRot, plan.BeforeScale, plan.BeforeOverrides,
            plan.AfterComp, plan.AfterPos, plan.AfterRot, plan.AfterScale, afterOverrides);
    }

    private string ResolveAssetsRootForMeshRead(string assetRoot)
    {
        string trimmed = Path.TrimEndingDirectorySeparator(Path.GetFullPath(assetRoot));
        if (string.Equals(Path.GetFileName(trimmed), "CAResources", StringComparison.OrdinalIgnoreCase))
        {
            string parent = Path.GetDirectoryName(trimmed);
            if (!string.IsNullOrEmpty(parent))
            {
                string sibling = Path.Combine(parent, "CAAssets");
                if (Directory.Exists(sibling)) return sibling;
            }
        }
        return trimmed;
    }

    /// <summary>
    /// Drops an asset-browser asset onto the Hierarchy or SceneView. Supports .scene (with cycle guard and
    /// optional parent attach preserving SyncScene overrides), .mesh (incl. sourceless artifacts, MeshGuid filled)
    /// and split-root .obj. Each accepted drop is one atomic UndoHistory transaction; unsupported/blocked drops
    /// leave entities, history and Dirty untouched.
    /// </summary>
    internal bool DropAssetFromBrowser(string assetRoot, string assetPath, string targetParentId)
    {
        if (Instance == null) return RejectDrop("请先打开场景");
        if (Play.Busy) return RejectDrop("试玩期间不可拖放实例化资产");
        if (pending || saveAsOpen || saveSubSceneOpen)
            return RejectDrop("当前有未完成的场景操作，暂不可拖放实例化资产");
        if (string.IsNullOrWhiteSpace(assetRoot) || !Directory.Exists(assetRoot))
            return RejectDrop("资产根不可用：" + (assetRoot ?? string.Empty));
        if (string.IsNullOrWhiteSpace(assetPath) || !MeshRenderer.ValidMeshPath(assetPath))
            return RejectDrop("非法资产路径：" + (assetPath ?? string.Empty));
        string normPath = assetPath.Trim().Replace('\\', '/');
        string ext = Path.GetExtension(normPath).ToLowerInvariant();
        if (ext != ".scene" && ext != ".mesh" && ext != ".obj" && ext != ".glb" && ext != ".gltf")
            return RejectDrop("不支持直接拖放实例化该资产类型：" + normPath);
        string normParent = SceneParentLinks.NormalizeParentId(targetParentId);
        if (!string.IsNullOrEmpty(normParent) && Instance.FindEntity(normParent) == null)
            return RejectDrop("目标父实体不存在：" + normParent);
        if (ext == ".scene") return DropSceneAsset(assetRoot, normPath, normParent);
        return DropMeshAsset(assetRoot, normPath, ext == ".obj" || ext == ".glb" || ext == ".gltf", normParent);
    }

    private bool DropSceneAsset(string assetRoot, string normPath, string normParent)
    {
        string full;
        try { full = AssetDatabase.ContentPath(assetRoot, normPath); }
        catch (Exception ex) { return RejectDrop("非法场景路径：" + ex.Message); }
        if (!File.Exists(full)) return RejectDrop("找不到拖放的场景文件：" + normPath);
        SceneModel sourceScene;
        try { sourceScene = SceneCodec.Load(full); }
        catch (Exception ex) { return RejectDrop("读取子场景失败：" + ex.Message); }
        int startIndex = Instance.Entities.Count;
        string beforeSel = selection;
        IReadOnlyList<Entity> created;
        try
        {
            created = SceneInstancing.Instantiate(
                Instance, sourceScene, normPath, rootOffset: null,
                contentRoot: assetRoot, index: null, targetScenePath: key);
        }
        catch (Exception ex) { return RejectDrop(ex.Message); }
        if (created.Count == 0)
        {
            RollbackAddedEntities(created);
            return RejectDrop("子场景不包含可实例化实体：" + normPath);
        }
        var createdIds = new HashSet<string>(StringComparer.Ordinal);
        foreach (var e in created) if (e != null) createdIds.Add(e.Id);
        var roots = new List<Entity>();
        foreach (var e in created)
        {
            if (e == null) continue;
            string pid = SceneParentLinks.ReadParentId(e);
            if (string.IsNullOrEmpty(pid) || !createdIds.Contains(pid)) roots.Add(e);
        }
        // Compute every parent attach plan BEFORE mutating the new entities; any failure rolls back cleanly.
        var plans = new List<ReparentPlan>();
        if (!string.IsNullOrEmpty(normParent))
        {
            foreach (var root in roots)
            {
                if (!TryPlanReparent(root, normParent, keepWorldOnReparent, out var plan))
                {
                    RollbackAddedEntities(created);
                    return false;
                }
                plans.Add(plan);
            }
        }
        CancelActivePreviewEditIfAny();
        var ops = new List<IUndoOperation>(created.Count);
        foreach (var plan in plans) ApplyReparentPlanAndCreateOp(plan);
        for (int i = 0; i < created.Count; ++i)
            ops.Add(new EntityLifecycleOp(GetScene, OnHistoryMutationApplied, created[i].Id, startIndex + i, null, SceneCodec.EncodeEntity(created[i])));
        componentInspector.Reset();
        scriptInspector.Reset();
        SetSingleSelection(roots.Count > 0 ? roots[0].Id : created[0].Id);
        RecordTransaction("拖放实例化子场景", ops, beforeSel);
        return true;
    }

    private bool DropMeshAsset(string assetRoot, string normPath, bool isObjSource, string normParent)
    {
        string full;
        try { full = AssetDatabase.ContentPath(assetRoot, normPath); }
        catch (Exception ex) { return RejectDrop("非法网格路径：" + ex.Message); }
        if (!File.Exists(full)) return RejectDrop("找不到拖放的网格资产：" + normPath);
        string mesh;
        if (isObjSource)
        {
            mesh = normPath.EndsWith(".obj", StringComparison.OrdinalIgnoreCase)
                ? SourceImporterEnvironment.MirrorPath(normPath, ".obj", ".mesh")
                : ResolveModelPrimaryMeshPath(assetRoot, normPath);
            if (string.IsNullOrWhiteSpace(mesh))
                return RejectDrop("找不到模型容器对应的主 .mesh 子产物：" + normPath);
        }
        else
        {
            mesh = normPath;
        }
        if (!MeshRenderer.ValidMeshPath(mesh))
            return RejectDrop("非法网格产物路径：" + mesh);
        string assetsRoot = ResolveAssetsRootForMeshRead(assetRoot);
        try
        {
            if (AssetDatabase.TryGetCurrent(out var currentDb))
            {
                currentDb.ReadMeshTriangles(mesh);
            }
            else if (isObjSource)
            {
                string meshFull = AssetDatabase.ContentPath(assetsRoot, mesh);
                if (!File.Exists(meshFull))
                    return RejectDrop("找不到 .obj 对应的镜像网格产物：" + mesh);
                Mesh.ExpandTriangles(Mesh.Parse(File.ReadAllBytes(meshFull), mesh), mesh);
            }
            else
            {
                Mesh.ExpandTriangles(Mesh.Parse(File.ReadAllBytes(full), mesh), mesh);
            }
        }
        catch (Exception ex) { return RejectDrop("网格读取失败：" + ex.Message); }
        MeshRenderer renderer;
        try { renderer = GameAssembly.CreateEditorMesh(mesh); }
        catch (Exception ex) { return RejectDrop("无法创建网格渲染组件：" + ex.Message); }
        string meshGuid = TryLookupArtifactGuid(assetsRoot, mesh);
        if (!string.IsNullOrEmpty(meshGuid) && string.IsNullOrEmpty(renderer.MeshGuid))
            renderer.MeshGuid = meshGuid;
        int meshIdx = Instance.Entities.Count;
        string beforeSel = selection;
        CancelActivePreviewEditIfAny();
        Entity entity = Instance.AddEntity(Path.GetFileNameWithoutExtension(normPath));
        entity.MeshRenderer = renderer;
        if (!string.IsNullOrEmpty(normParent))
        {
            if (!TryPlanReparent(entity, normParent, keepWorldOnReparent, out var plan))
            {
                Instance.RemoveEntityById(entity.Id, out _, out _);
                return false;
            }
            ApplyReparentPlanAndCreateOp(plan);
        }
        componentInspector.Reset();
        scriptInspector.Reset();
        SetSingleSelection(entity.Id);
        RecordTransaction("拖放实例化网格", new IUndoOperation[]
        {
            new EntityLifecycleOp(GetScene, OnHistoryMutationApplied, entity.Id, meshIdx, null, SceneCodec.EncodeEntity(entity))
        }, beforeSel);
        return true;
    }

    internal bool DeleteSelectedEntities()
    {
        if (Instance == null || Play.Busy || pending || saveAsOpen || saveSubSceneOpen)
            return false;
        PruneSelection();
        var ids = new List<string>(selectedOrder);
        if (ids.Count == 0) return false;
        if (ids.Count == 1) return DeleteSelectedEntity();
        foreach (string id in ids)
            if (Instance.FindEntity(id) == null) return false;
        CancelActivePreviewEditIfAny();
        string beforeSel = selection;
        var deleteSet = new HashSet<string>(ids, StringComparer.Ordinal);
        var ops = new List<IUndoOperation>();
        // Clean dangling transform.parent on surviving children inside the same atomic transaction.
        foreach (var candidate in Instance.Entities)
        {
            if (candidate == null || deleteSet.Contains(candidate.Id)) continue;
            var parentComp = candidate.FindComponent(SceneParentLinks.ComponentId);
            if (parentComp == null) continue;
            string pid = SceneParentLinks.ReadParentId(candidate);
            if (!string.IsNullOrEmpty(pid) && deleteSet.Contains(pid))
            {
                string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(candidate);
                candidate.SetRawComponent(SceneParentLinks.ComponentId, null);
                SceneInstancing.MarkOverride(candidate, SceneInstanceOverrides.ComponentRemoved(SceneParentLinks.ComponentId));
                string[] afterOv = SceneUndoHelpers.SnapshotOverrides(candidate);
                ops.Add(new ComponentDeltaOp(GetScene, OnHistoryMutationApplied, candidate.Id, SceneParentLinks.ComponentId, parentComp, beforeOv, null, afterOv));
            }
        }
        var removed = new List<(string Id, int Index, byte[] Bytes)>();
        for (int i = Instance.Entities.Count - 1; i >= 0; --i)
        {
            var e = Instance.Entities[i];
            if (e != null && deleteSet.Contains(e.Id))
                removed.Add((e.Id, i, SceneCodec.EncodeEntity(e)));
        }
        int minRemovedIdx = Instance.Entities.Count;
        foreach (var item in removed)
        {
            Instance.RemoveEntityById(item.Id, out int removedIdx, out _);
            if (item.Index < minRemovedIdx) minRemovedIdx = item.Index;
            ops.Add(new EntityLifecycleOp(GetScene, OnHistoryMutationApplied, item.Id, item.Index, item.Bytes, null));
        }
        string fallback = Instance.Entities.Count == 0
            ? null
            : Instance.Entities[Math.Min(minRemovedIdx >= 0 ? minRemovedIdx : 0, Instance.Entities.Count - 1)]?.Id;
        SetSingleSelection(fallback);
        componentInspector.Reset();
        scriptInspector.Reset();
        RecordTransaction("批量删除实体", ops, beforeSel);
        return true;
    }

    private string GenerateUniqueEntityNameWithSet(string baseName, HashSet<string> existing)
    {
        string clean = string.IsNullOrWhiteSpace(baseName) ? "Entity" : baseName.Trim();
        if (!existing.Contains(clean)) return clean;
        for (int n = 2; n < 1000000; ++n)
        {
            string cand = $"{clean} ({n})";
            if (!existing.Contains(cand)) return cand;
        }
        return clean + "_" + Guid.NewGuid().ToString("N")[..6];
    }

    internal bool DuplicateSelectedEntities()
    {
        if (Instance == null || Play.Busy || pending || saveAsOpen || saveSubSceneOpen)
            return false;
        PruneSelection();
        var selectedNow = new List<string>(selectedOrder);
        if (selectedNow.Count == 0) return false;
        if (selectedNow.Count == 1) return DuplicateSelectedEntity() != null;
        var topRoots = GetTopLevelSelectedRoots(Instance, selectedNow);
        if (topRoots.Count == 0) return false;
        CancelActivePreviewEditIfAny();
        string beforeSel = selection;
        var topRootSet = new HashSet<string>(topRoots, StringComparer.Ordinal);
        var snapshot = SceneParentLinks.BuildHierarchySnapshot(Instance);
        var cloneSet = new HashSet<string>(StringComparer.Ordinal);
        var stack = new Stack<string>();
        foreach (string rootId in topRoots) stack.Push(rootId);
        while (stack.Count > 0)
        {
            string current = stack.Pop();
            if (!cloneSet.Add(current)) continue;
            if (snapshot.ChildrenByParent.TryGetValue(current, out var children))
                for (int i = children.Count - 1; i >= 0; --i)
                    if (children[i] != null) stack.Push(children[i].Id);
        }
        var sources = new List<Entity>();
        foreach (var e in Instance.Entities)
            if (e != null && cloneSet.Contains(e.Id)) sources.Add(e);
        if (sources.Count == 0) return false;
        var idMap = new Dictionary<string, string>(StringComparer.Ordinal);
        foreach (var src in sources) idMap[src.Id] = Guid.NewGuid().ToString("D");
        var originalParents = new Dictionary<string, string>(StringComparer.Ordinal);
        foreach (var src in sources) originalParents[src.Id] = SceneParentLinks.ReadParentId(src);
        var extraNames = new HashSet<string>(StringComparer.Ordinal);
        foreach (var e in Instance.Entities)
            if (!string.IsNullOrEmpty(e?.Name)) extraNames.Add(e.Name);
        int startIndex = Instance.Entities.Count;
        var clones = new List<Entity>(sources.Count);
        foreach (var src in sources)
        {
            var clone = SceneCodec.DecodeEntity(SceneCodec.EncodeEntity(src), src.Id);
            clone.Id = idMap[src.Id];
            string baseName = (string.IsNullOrWhiteSpace(src.Name) ? "Entity" : src.Name) +
                (topRootSet.Contains(src.Id) ? " Copy" : string.Empty);
            clone.Name = GenerateUniqueEntityNameWithSet(baseName, extraNames);
            extraNames.Add(clone.Name);
            clone.SceneInstance = null;
            string parentId = originalParents[src.Id];
            if (!string.IsNullOrEmpty(parentId) && idMap.TryGetValue(parentId, out string mappedParent))
            {
                var comp = SceneParentLinks.CreateOrUpdateParentComponent(clone, mappedParent, SceneComponentRegistry.Active);
                clone.SetRawComponent(SceneParentLinks.ComponentId, comp);
            }
            clones.Add(clone);
        }
        var ops = new List<IUndoOperation>(clones.Count);
        for (int i = 0; i < clones.Count; ++i)
        {
            var clone = clones[i];
            int idx = startIndex + i;
            Instance.InsertEntityAt(idx, clone);
            ops.Add(new EntityLifecycleOp(GetScene, OnHistoryMutationApplied, clone.Id, idx, null, SceneCodec.EncodeEntity(clone)));
        }
        selectedOrder.Clear();
        selectedSet.Clear();
        foreach (var clone in clones)
        {
            selectedOrder.Add(clone.Id);
            selectedSet.Add(clone.Id);
        }
        string primary = topRoots.Count > 0 && idMap.TryGetValue(topRoots[0], out string firstClone) ? firstClone : clones[0].Id;
        selection = primary;
        selectionAnchor = primary;
        componentInspector.Reset();
        scriptInspector.Reset();
        RecordTransaction("批量复制实体", ops, beforeSel);
        return true;
    }

    internal bool ReparentEntities(IReadOnlyList<string> ids, string targetParentId, bool keepWorldTransform = true)
    {
        if (Instance == null || Play.Busy || pending || saveAsOpen || saveSubSceneOpen)
            return false;
        if (ids == null || ids.Count == 0) return false;
        var unique = new List<string>();
        var seen = new HashSet<string>(StringComparer.Ordinal);
        foreach (string raw in ids)
        {
            if (string.IsNullOrWhiteSpace(raw))
            {
                ReportError("实体 ID 不能为空");
                return false;
            }
            string id = raw.Trim();
            if (Instance.FindEntity(id) == null)
            {
                ReportError("实体不存在：" + id);
                return false;
            }
            if (seen.Add(id)) unique.Add(id);
        }
        if (unique.Count == 0) return false;
        var topRoots = GetTopLevelSelectedRoots(Instance, unique);
        if (topRoots.Count == 0) return false;
        if (topRoots.Count == 1) return ReparentEntity(topRoots[0], targetParentId, keepWorldTransform);
        string normParent = SceneParentLinks.NormalizeParentId(targetParentId);
        if (!string.IsNullOrEmpty(normParent) && Instance.FindEntity(normParent) == null)
        {
            ReportError($"目标父实体不存在：{normParent}");
            return false;
        }
        var movingSet = new HashSet<string>(topRoots, StringComparer.Ordinal);
        if (!string.IsNullOrEmpty(normParent) && movingSet.Contains(normParent))
        {
            ReportError("不能将实体挂到选中实体或其自身下（会形成父子环路）。");
            return false;
        }
        // Stage 1: validate every entity (cycle + TRS shear) without mutating anything.
        var plans = new List<ReparentPlan>(topRoots.Count);
        foreach (string id in topRoots)
        {
            if (SceneParentLinks.WouldCreateCycle(Instance, id, normParent))
            {
                ReportError("不能将实体挂到自身或其后代下（会形成父子环路）。");
                return false;
            }
            if (!TryPlanReparent(Instance.FindEntity(id), normParent, keepWorldTransform, out var plan))
                return false;
            plans.Add(plan);
        }
        bool anyChange = false;
        foreach (var plan in plans)
            if (!plan.Unchanged) anyChange = true;
        if (!anyChange) return false;
        CancelActivePreviewEditIfAny();
        var ops = new List<IUndoOperation>(plans.Count);
        foreach (var plan in plans)
        {
            if (plan.Unchanged) continue;
            ops.Add(ApplyReparentPlanAndCreateOp(plan));
        }
        choosingParent = false;
        ClearError();
        RecordTransaction(string.IsNullOrEmpty(normParent) ? "批量脱离父级" : "批量调整父子层级", ops);
        return true;
    }

    internal bool ApplyBatchPositionOffset(float dx, float dy, float dz)
    {
        if (Instance == null || Play.Busy || pending || saveAsOpen || saveSubSceneOpen)
            return false;
        if (!float.IsFinite(dx) || !float.IsFinite(dy) || !float.IsFinite(dz))
        {
            ReportError("批量位移必须为有限数值");
            return false;
        }
        PruneSelection();
        var ids = new List<string>(selectedOrder);
        if (ids.Count == 0) return false;
        if (dx == 0f && dy == 0f && dz == 0f) return false;
        // Stage 1: pre-validate finiteness for every entity so overflow cannot partially mutate or corrupt JSON save.
        var targets = new List<(Entity Entity, float3 BeforePos, float3 NextPos)>(ids.Count);
        foreach (string id in ids)
        {
            var entity = Instance.FindEntity(id);
            if (entity == null) continue;
            var beforePos = entity.Transform != null ? entity.Transform.Position : SceneValues.Vec(0f, 0f, 0f);
            float nx = beforePos.x + dx;
            float ny = beforePos.y + dy;
            float nz = beforePos.z + dz;
            if (!float.IsFinite(nx) || !float.IsFinite(ny) || !float.IsFinite(nz))
            {
                ReportError("批量位移结果超出有限浮点范围");
                return false;
            }
            targets.Add((entity, beforePos, SceneValues.Vec(nx, ny, nz)));
        }
        if (targets.Count == 0) return false;
        CancelActivePreviewEditIfAny();
        var ops = new List<IUndoOperation>(targets.Count);
        foreach (var item in targets)
        {
            var entity = item.Entity;
            entity.Transform ??= Transform.Identity();
            var rot = entity.Transform.Rotation;
            var scl = entity.Transform.Scale;
            string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(entity);
            entity.Transform.Position = item.NextPos;
            if (entity.SceneInstance != null)
                SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.TransformPosition);
            string[] afterOv = SceneUndoHelpers.SnapshotOverrides(entity);
            ops.Add(new TransformDeltaOp(GetScene, OnHistoryMutationApplied, entity.Id,
                item.BeforePos, rot, scl, beforeOv,
                item.NextPos, rot, scl, afterOv));
        }
        if (ops.Count == 0) return false;
        componentInspector.Reset();
        scriptInspector.Reset();
        RecordTransaction("批量偏移实体", ops);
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
            ClearSelection();
            return true;
        }
        var entity = Instance.FindEntity(entityId);
        if (entity == null) return false;
        SetSingleSelection(entity.Id);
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
        HierarchyDropHoveredEntityId = null;
        HierarchyRootDropHovered = false;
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

                bool clickedRow = ui.Selectable((entity.Name ?? string.Empty) + suffix + "##" + entity.Id, IsSelected(entity.Id));
                if (ui.ItemHovered() && !locked)
                    HierarchyDropHoveredEntityId = entity.Id;
                if (clickedRow && !pending && !Play.Busy)
                {
                    CancelActivePreviewEditIfAny();
                    history.BreakMergeChain();
                    ApplyHierarchyClick(entity.Id, ui.KeyModifiers());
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
            if (ui.ItemHovered()) HierarchyRootDropHovered = true;
            if (ui.AcceptDragDropTextTarget(EntityDragType))
            {
                string draggedId = ui.AcceptedText();
                if (!string.IsNullOrEmpty(draggedId))
                    pendingReparent = (draggedId, string.Empty);
            }
        }

        PruneSelection();
        bool hasSelection = selectedSet.Count > 0 || (!string.IsNullOrEmpty(selection) && Instance.FindEntity(selection) != null);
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
            DuplicateSelectedEntities();
            selected();
        }
        ui.SameLine();
        if (ui.Button("删除##HierarchyDel"))
        {
            DeleteSelectedEntities();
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
            if (IsSelected(drop.ChildId) && selectedSet.Count > 1)
            {
                var roots = GetTopLevelSelectedRoots(Instance, selectedOrder);
                if (roots.Count > 0 && ReparentEntities(roots, drop.TargetParentId, keepWorldOnReparent))
                    selected();
            }
            else if (ReparentEntity(drop.ChildId, drop.TargetParentId, keepWorldOnReparent))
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
            PruneSelection();
            if (Play.Busy)
            {
                animPreview.Reset();
                if (selectedSet.Count > 1)
                {
                    ui.SeparatorText($"已选中 {selectedSet.Count} 个实体");
                    ui.Text("试玩中只读");
                }
                var playEntity = Instance.FindEntity(selection);
                ComponentInspector.DrawReadOnly(ui, playEntity);
                ScriptInspector.DrawReadOnly(ui, playEntity);
                return;
            }
            if (selectedSet.Count > 1)
            {
                DrawMultiSelectionInspector(ui);
                if (error != null) ui.Text(error);
                if (Play.Error != null) ui.Text(Play.Error);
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
                DrawAnimationPreviewSection(ui, selected);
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

    private void DrawMultiSelectionInspector(IImGui ui)
    {
        ui.SeparatorText($"已选中 {selectedSet.Count} 个实体");
        ui.Text("批量位移偏移 (Δ)");
        batchOffsetX = ui.InputFloat("ΔX##BatchOffsetX", batchOffsetX);
        batchOffsetY = ui.InputFloat("ΔY##BatchOffsetY", batchOffsetY);
        batchOffsetZ = ui.InputFloat("ΔZ##BatchOffsetZ", batchOffsetZ);
        if (ui.Button("应用偏移##BatchApplyOffset"))
        {
            if (ApplyBatchPositionOffset(batchOffsetX, batchOffsetY, batchOffsetZ))
            {
                batchOffsetX = 0f;
                batchOffsetY = 0f;
                batchOffsetZ = 0f;
            }
        }
        if (ui.Button("批量复制##BatchDup"))
            DuplicateSelectedEntities();
        ui.SameLine();
        if (ui.Button("批量删除##BatchDel"))
            DeleteSelectedEntities();
        if (ui.Button("移至根级##BatchToRoot"))
        {
            var roots = GetTopLevelSelectedRoots(Instance, selectedOrder);
            if (roots.Count > 0) ReparentEntities(roots, string.Empty, keepWorldOnReparent);
        }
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

    /// <summary>非破坏性编辑器动画预览会话状态（仅驻留内存，绝不污染场景脏状态或写入 .scene）。</summary>
    internal sealed class AnimationPreviewSession
    {
        public string EntityId { get; private set; }
        public string ClipPath { get; private set; }
        public float Duration { get; private set; }
        public float Time { get; private set; }
        public bool Playing { get; private set; }
        private long lastTickMs;

        public void SyncTarget(string entityId, string clipPath, float duration)
        {
            if (!string.Equals(EntityId, entityId, StringComparison.Ordinal) ||
                !string.Equals(ClipPath, clipPath, StringComparison.OrdinalIgnoreCase))
            {
                EntityId = entityId;
                ClipPath = clipPath;
                Duration = MathF.Max(0f, duration);
                Time = 0f;
                Playing = false;
                lastTickMs = Environment.TickCount64;
                return;
            }
            Duration = MathF.Max(0f, duration);
            if (Duration > 0f && Time > Duration) Time = Duration;
        }

        public void TogglePlay()
        {
            Playing = !Playing;
            lastTickMs = Environment.TickCount64;
        }

        public void Scrub(float nextTime)
        {
            Playing = false;
            Time = Duration > 0f ? Math.Clamp(nextTime, 0f, Duration) : MathF.Max(0f, nextTime);
            lastTickMs = Environment.TickCount64;
        }

        public void Tick()
        {
            long now = Environment.TickCount64;
            if (!Playing || Duration <= 0f)
            {
                lastTickMs = now;
                return;
            }
            float dt = (now - lastTickMs) / 1000f;
            lastTickMs = now;
            if (dt > 0f && dt < 1f)
                Time = (Time + dt) % Duration;
        }

        public void Reset()
        {
            EntityId = null;
            ClipPath = null;
            Duration = 0f;
            Time = 0f;
            Playing = false;
            lastTickMs = 0;
        }
    }

    internal readonly AnimationPreviewSession animPreview = new();
    private string cachedPreviewClipPath;
    private long cachedPreviewClipTicks;
    private float cachedPreviewClipDuration;

    private void DrawAnimationPreviewSection(IImGui ui, Entity selected)
    {
        var animatorComp = selected?.FindComponent("cascaded.animation.animator");
        if (animatorComp == null)
        {
            if (animPreview.EntityId == selected?.Id) animPreview.Reset();
            return;
        }

        string clipPath = null;
        string clipGuid = null;
        if (animatorComp.Data.ValueKind == System.Text.Json.JsonValueKind.Object &&
            animatorComp.Data.TryGetProperty("DefaultClip", out var clipEl))
        {
            if (clipEl.ValueKind == System.Text.Json.JsonValueKind.String) clipPath = clipEl.GetString();
            else if (clipEl.ValueKind == System.Text.Json.JsonValueKind.Object)
            {
                if (clipEl.TryGetProperty("path", out var p) && p.ValueKind == System.Text.Json.JsonValueKind.String) clipPath = p.GetString();
                if (clipEl.TryGetProperty("guid", out var g) && g.ValueKind == System.Text.Json.JsonValueKind.String) clipGuid = g.GetString();
            }
        }

        string assetRoot = !string.IsNullOrWhiteSpace(root) ? root : EditorService.AssetRootCache;
        string resolvedRel = clipPath;
        if (!string.IsNullOrWhiteSpace(clipGuid) && !string.IsNullOrWhiteSpace(assetRoot) && Directory.Exists(assetRoot))
        {
            var res = AssetDatabase.Current?.ResolveReference(assetRoot, clipPath, clipGuid);
            if (res != null && (res.Kind == AssetReferenceResolutionKind.ResolvedByGuid ||
                res.Kind == AssetReferenceResolutionKind.ResolvedByPathFallback))
                resolvedRel = res.ResolvedPath;
        }

        float duration = 0f;
        if (!string.IsNullOrWhiteSpace(resolvedRel) && !string.IsNullOrWhiteSpace(assetRoot))
        {
            try
            {
                string full = Path.Combine(assetRoot, resolvedRel.Replace('/', Path.DirectorySeparatorChar));
                if (File.Exists(full))
                {
                    long ticks = File.GetLastWriteTimeUtc(full).Ticks;
                    if (string.Equals(cachedPreviewClipPath, full, StringComparison.OrdinalIgnoreCase) &&
                        cachedPreviewClipTicks == ticks)
                    {
                        duration = cachedPreviewClipDuration;
                    }
                    else
                    {
                        var clip = AnimationClip.Parse(File.ReadAllBytes(full), resolvedRel);
                        duration = clip.Duration;
                        cachedPreviewClipPath = full;
                        cachedPreviewClipTicks = ticks;
                        cachedPreviewClipDuration = duration;
                    }
                }
            }
            catch (Exception) { duration = 0f; }
        }

        animPreview.SyncTarget(selected.Id, resolvedRel ?? string.Empty, duration);
        animPreview.Tick();

        ui.SeparatorText("动画预览（只读 · 不污染场景）");
        ui.Text($"剪辑：{(string.IsNullOrEmpty(resolvedRel) ? "未绑定" : Path.GetFileName(resolvedRel))}  时长：{duration:F2}s");
        if (ui.Button((animPreview.Playing ? "暂停预览" : "播放预览") + "##AnimPrevPlay_" + selected.Id))
            animPreview.TogglePlay();
        ui.SameLine();
        if (ui.Button("复位##AnimPrevReset_" + selected.Id))
            animPreview.Scrub(0f);

        float sliderMax = duration > 0f ? duration : 1.0f;
        float nextTime = ui.SliderFloat("时间 (s)##AnimPrevTime_" + selected.Id, animPreview.Time, 0f, sliderMax);
        if (float.IsFinite(nextTime) && MathF.Abs(nextTime - animPreview.Time) > 1e-4f)
            animPreview.Scrub(nextTime);
    }

    internal AnimationPreviewOverride GetAnimationPreviewOverride()
    {
        if (Play.Busy || string.IsNullOrEmpty(animPreview.EntityId))
            return default;
        return new AnimationPreviewOverride(
            animPreview.EntityId,
            animPreview.ClipPath ?? string.Empty,
            animPreview.Time,
            animPreview.Playing);
    }

    private static string ResolveModelPrimaryMeshPath(string contentOrAssetRoot, string sourceRelPath)
    {
        if (string.IsNullOrWhiteSpace(contentOrAssetRoot) || string.IsNullOrWhiteSpace(sourceRelPath))
            return null;
        string normalized = sourceRelPath.Replace('\\', '/').TrimStart('/');
        string projectRoot = Directory.GetParent(Path.GetFullPath(contentOrAssetRoot).TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar))?.FullName;
        if (string.IsNullOrWhiteSpace(projectRoot) || !AssetArtifactManifest.Exists(projectRoot))
            return null;
        if (!AssetArtifactManifest.TryLoad(projectRoot, out var manifest, out _, out _) || manifest == null)
            return null;
        var entries = manifest.FindAllBySourcePath(normalized);
        if (entries == null || entries.Count == 0)
            return null;
        for (int i = 0; i < entries.Count; ++i)
        {
            if (string.Equals(entries[i].Role, "primary", StringComparison.OrdinalIgnoreCase) &&
                entries[i].ProductPath.EndsWith(".mesh", StringComparison.OrdinalIgnoreCase))
                return entries[i].ProductPath;
        }
        for (int i = 0; i < entries.Count; ++i)
        {
            if (entries[i].ProductPath.EndsWith(".mesh", StringComparison.OrdinalIgnoreCase))
                return entries[i].ProductPath;
        }
        return null;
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
