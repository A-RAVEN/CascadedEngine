using System;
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
    private string root, key, selection, error, nextRoot, nextKey;
    private bool dirty, pending;
    private string previewEditEntityId;
    private Scripting.Generated.Bindings.GraphicsBackend.float3 preEditPosition, preEditRotation, preEditScale;
    private bool preEditDirty;
    private readonly ComponentInspector componentInspector = new();

    internal EditorSceneDocument(SceneModel initialScene = null)
    {
        Instance = initialScene;
    }
    internal SceneModel Instance { get; private set; }
    internal string Key => key ?? "-";
    internal string Root => root;
    internal string Selection => selection ?? "-";
    internal bool Dirty => dirty;
    internal string Error => error ?? "-";
    internal ItemRect? RunButtonRect { get; private set; }
    internal ItemRect? StopButtonRect { get; private set; }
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
            Request(contentRoot, path);
            return pending ? "请在 Inspector 确认未保存的修改" : "已打开场景";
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

    private void Request(string newRoot, string newKey)
    {
        CancelActivePreviewEditIfAny();
        if (dirty)
        {
            nextRoot = newRoot;
            nextKey = newKey;
            pending = true;
        }
        else Switch(newRoot, newKey);
    }

    private void Switch(string newRoot, string newKey)
    {
        var instance = newKey == null ? null : AssetDatabase.Current.OpenScene(newRoot, newKey).Instantiate();
        componentInspector.Reset();
        if (instance != null) instance.ContentRoot = newRoot;
        Instance = instance;
        root = newRoot;
        key = newKey;
        selection = error = previewEditEntityId = null;
        dirty = pending = preEditDirty = false;
        Generation++;
    }

    private void ConfirmSwitch(bool save)
    {
        if (save) Save();
        pending = false;
        Switch(nextRoot, nextKey);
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

    private void Save()
    {
        CancelActivePreviewEditIfAny();
        AssetDatabase.Current.SaveScene(key, Instance, root);
        ImGuiEditorShell.References.Invalidate();
        dirty = false;
        error = null;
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
        t.Position = position;
        t.Rotation = rotation;
        t.Scale = scale;
        dirty = true;
        previewEditEntityId = null;
        error = null;
        return true;
    }

    internal void DrawHierarchy(IImGui ui, Action selected)
    {
        if (Instance == null) { ui.Text("尚未打开场景"); return; }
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
        RunButtonRect = null;
        StopButtonRect = null;
        try
        {
            if (Instance == null) { ui.Text("从资产浏览器打开场景"); return; }
            ui.Text(key + (dirty ? " *" : ""));
            if (Play.Busy)
            {
                bool stop = ui.Button("停止");
                StopButtonRect = ui.LastItemRect();
                if (stop) Play.RequestStop();
                ComponentInspector.DrawReadOnly(ui, Instance.Entities.Find(e => e.Id == selection));
                return;
            }
            if (pending)
            {
                componentInspector.Reset();
                ui.Text("当前场景有未保存的修改");
                if (ui.Button("保存并继续")) ConfirmSwitch(true);
                else if (ui.Button("放弃修改")) ConfirmSwitch(false);
                else if (ui.Button("留在当前场景")) pending = false;
            }
            else
            {
                if (ui.Button("保存")) Save();
                ui.SameLine();
                if (ui.Button("关闭")) { Request(null, null); return; }
                ui.SameLine();
                bool run = ui.Button("运行");
                RunButtonRect = ui.LastItemRect();
                var selected = Instance.Entities.Find(entity => entity.Id == selection);
                if (selected == null) ui.Text("在 Hierarchy 选择对象");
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
                        dirty = true;
                        error = null;
                    }
                }
                if (run)
                {
                    CancelActivePreviewEditIfAny();
                    componentInspector.Reset();
                    Play.Request(Instance, Key);
                }
            }
        }
        catch (Exception ex) { error = ex.Message; }
        if (error != null) ui.Text(error);
        if (Play.Error != null) ui.Text(Play.Error);
    }
}
