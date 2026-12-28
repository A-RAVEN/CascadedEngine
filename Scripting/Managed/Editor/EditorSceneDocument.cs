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
    private bool preEditDirty;
    private readonly ComponentInspector componentInspector = new();

    internal EditorSceneDocument(SceneModel initialScene = null)
    {
        Instance = initialScene;
    }

    internal SceneModel Instance { get; private set; }
    internal string Key => key ?? (Instance != null ? "Untitled.scene" : "-");
    internal bool HasSavedKey => !string.IsNullOrEmpty(key);
    internal string Root => root;
    internal string Selection => selection ?? "-";
    internal bool Dirty => dirty;
    internal bool PendingConfirm => pending;
    internal bool SaveAsOpen => saveAsOpen;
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
            var sourceScene = SceneCodec.Load(source);
            var created = SceneInstancing.Instantiate(
                Instance,
                sourceScene,
                path,
                rootOffset: null,
                contentRoot: contentRoot,
                index: null,
                targetScenePath: key);
            if (created.Count > 0) selection = created[0].Id;
            dirty = true;
            error = null;
            return $"已实例化子场景：{path}（{created.Count} 个实体）";
        }
        if (action != "add-mesh" || !path.EndsWith(".obj", StringComparison.OrdinalIgnoreCase))
            throw new ArgumentException("动作与源文件类型不匹配");
        if (Instance == null) throw new InvalidOperationException("请先打开场景");
        CancelActivePreviewEditIfAny();
        string mesh = SourceImporterEnvironment.MirrorPath(path, ".obj", ".mesh");
        AssetDatabase.Current.ReadMeshTriangles(mesh);
        var renderer = GameAssembly.CreateEditorMesh(mesh);
        Entity entity = Instance.AddEntity(Path.GetFileNameWithoutExtension(path));
        entity.MeshRenderer = renderer;
        selection = entity.Id;
        dirty = true;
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
        if (kind == PendingActionKind.New)
        {
            var fresh = new SceneModel();
            fresh.ContentRoot = newRoot;
            Instance = fresh;
            root = newRoot;
            key = null;
            selection = error = previewEditEntityId = null;
            dirty = true;
            pending = preEditDirty = saveAsOpen = pendingAfterSaveAs = saveSubSceneOpen = false;
            saveSubSceneEntityId = null;
            syncDiagnostics.Clear();
            pendingKind = PendingActionKind.None;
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
        dirty = pending = preEditDirty = saveAsOpen = pendingAfterSaveAs = saveSubSceneOpen = false;
        saveSubSceneEntityId = null;
        pendingKind = PendingActionKind.None;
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
        var entity = Instance?.Entities.Find(e => e?.Id == previewEditEntityId);
        if (entity?.Transform != null)
        {
            entity.Transform.Position = preEditPosition;
            entity.Transform.Rotation = preEditRotation;
            entity.Transform.Scale = preEditScale;
        }
        dirty = preEditDirty;
        previewEditEntityId = null;
    }

    private void SaveCurrent(string fallbackContentRoot)
    {
        CancelActivePreviewEditIfAny();
        string targetRoot = !string.IsNullOrWhiteSpace(root) ? root : fallbackContentRoot;
        AssetDatabase.Current.SaveScene(key, Instance, targetRoot);
        root = targetRoot;
        if (Instance != null) Instance.ContentRoot = targetRoot;
        ImGuiEditorShell.References.Invalidate();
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
        if (string.IsNullOrWhiteSpace(entityId))
        {
            selection = null;
            return true;
        }
        var entity = Instance.Entities.Find(e => e?.Id == entityId);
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
        var entity = Instance.Entities.Find(e => e?.Id == entityId);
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
                dirty = preEditDirty;
                previewEditEntityId = null;
                return true;
            }
            return false;
        }

        if (!Finite(position) || !Finite(rotation) || !Finite(scale))
            return false;

        if (phase == TransformEditPhase.Preview)
        {
            if (previewEditEntityId != entityId)
            {
                previewEditEntityId = entityId;
                preEditPosition = t.Position;
                preEditRotation = t.Rotation;
                preEditScale = t.Scale;
                preEditDirty = dirty;
            }
            t.Position = position;
            t.Rotation = rotation;
            t.Scale = scale;
            dirty = preEditDirty;
            error = null;
            return true;
        }

        // Commit
        bool posChanged = previewEditEntityId == entityId
            ? (preEditPosition.x != position.x || preEditPosition.y != position.y || preEditPosition.z != position.z)
            : (t.Position.x != position.x || t.Position.y != position.y || t.Position.z != position.z);
        bool rotChanged = previewEditEntityId == entityId
            ? (preEditRotation.x != rotation.x || preEditRotation.y != rotation.y || preEditRotation.z != rotation.z)
            : (t.Rotation.x != rotation.x || t.Rotation.y != rotation.y || t.Rotation.z != rotation.z);
        bool sclChanged = previewEditEntityId == entityId
            ? (preEditScale.x != scale.x || preEditScale.y != scale.y || preEditScale.z != scale.z)
            : (t.Scale.x != scale.x || t.Scale.y != scale.y || t.Scale.z != scale.z);
        t.Position = position;
        t.Rotation = rotation;
        t.Scale = scale;
        if (entity.SceneInstance != null)
        {
            if (posChanged) SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.TransformPosition);
            if (rotChanged) SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.TransformRotation);
            if (sclChanged) SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.TransformScale);
        }
        dirty = true;
        previewEditEntityId = null;
        error = null;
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
            dirty = true;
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
                selection = entity.Id;
                selected();
            }
        }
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
                ComponentInspector.DrawReadOnly(ui, Instance.Entities.Find(e => e.Id == selection));
                return;
            }
            var selected = Instance.Entities.Find(entity => entity.Id == selection);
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
                    selected.Transform.Position = SceneValues.Vec(x, y, z);
                    SceneInstancing.MarkOverride(selected, SceneInstanceOverrides.TransformPosition);
                    dirty = true;
                    error = null;
                }
                componentInspector.Draw(ui, selected, Generation, root, ref dirty);
                ui.SeparatorText("旋转 / 缩放");
                var rot = selected.Transform.Rotation;
                float rx = ui.InputFloat("RX##" + selected.Id, rot.x);
                float ry = ui.InputFloat("RY##" + selected.Id, rot.y);
                float rz = ui.InputFloat("RZ##" + selected.Id, rot.z);
                if (!float.IsFinite(rx) || !float.IsFinite(ry) || !float.IsFinite(rz))
                    error = "Rotation 必须是有限数值";
                else if (rx != rot.x || ry != rot.y || rz != rot.z)
                {
                    selected.Transform.Rotation = SceneValues.Vec(rx, ry, rz);
                    SceneInstancing.MarkOverride(selected, SceneInstanceOverrides.TransformRotation);
                    dirty = true;
                    error = null;
                }
                var scl = selected.Transform.Scale;
                float sx = ui.InputFloat("SX##" + selected.Id, scl.x);
                float sy = ui.InputFloat("SY##" + selected.Id, scl.y);
                float sz = ui.InputFloat("SZ##" + selected.Id, scl.z);
                if (!float.IsFinite(sx) || !float.IsFinite(sy) || !float.IsFinite(sz))
                    error = "Scale 必须是有限数值";
                else if (sx != scl.x || sy != scl.y || sz != scl.z)
                {
                    selected.Transform.Scale = SceneValues.Vec(sx, sy, sz);
                    SceneInstancing.MarkOverride(selected, SceneInstanceOverrides.TransformScale);
                    dirty = true;
                    error = null;
                }
                DrawSceneInstanceSection(ui, selected);
            }
        }
        catch (Exception ex) { error = ex.Message; }
        if (error != null) ui.Text(error);
        if (Play.Error != null) ui.Text(Play.Error);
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
            var res = SceneInstancing.SyncScene(Instance, targetRoot, index: null, currentScenePath: key);
            syncDiagnostics = new List<SceneSyncDiagnostic>(res.Diagnostics);
            if (res.UpdatedEntities > 0) dirty = true;
            error = null;
        }
        ui.SameLine();
        if (ui.Button("应用到源场景##ApplySub_" + selected.Id) && !string.IsNullOrWhiteSpace(targetRoot))
        {
            var res = SceneInstancing.ApplyToSourceScene(Instance, link.InstanceId, targetRoot, index: null, applyRootPosition: false, currentScenePath: key);
            syncDiagnostics = new List<SceneSyncDiagnostic>(res.Diagnostics);
            dirty = true;
            error = null;
        }
        if (ui.Button("还原覆盖##RevertSub_" + selected.Id) && !string.IsNullOrWhiteSpace(targetRoot))
        {
            var res = SceneInstancing.RevertAllOverrides(Instance, link.InstanceId, targetRoot, index: null, keepRootPosition: true, currentScenePath: key);
            syncDiagnostics = new List<SceneSyncDiagnostic>(res.Diagnostics);
            dirty = true;
            error = null;
        }
        ui.SameLine();
        if (ui.Button("解包##UnpackSub_" + selected.Id))
        {
            SceneInstancing.UnpackInstance(Instance, link.InstanceId);
            dirty = true;
            error = null;
        }
    }
}
