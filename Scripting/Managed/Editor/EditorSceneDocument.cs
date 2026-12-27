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
    private readonly ComponentInspector componentInspector = new();
    internal SceneModel Instance { get; private set; }
    internal string Key => key ?? "-";
    internal string Root => root;
    internal string Selection => selection ?? "-";
    internal bool Dirty => dirty;
    internal string Error => error ?? "-";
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
            Request(contentRoot, path);
            return pending ? "请在 Inspector 确认未保存的修改" : "已打开场景";
        }
        if (action != "add-mesh" || !path.EndsWith(".obj", StringComparison.OrdinalIgnoreCase))
            throw new ArgumentException("动作与源文件类型不匹配");
        if (Instance == null) throw new InvalidOperationException("请先打开场景");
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
        selection = error = null;
        dirty = pending = false;
        Generation++;
    }

    private void ConfirmSwitch(bool save)
    {
        if (save) Save();
        pending = false;
        Switch(nextRoot, nextKey);
    }

    private void Save()
    {
        AssetDatabase.Current.SaveScene(key, Instance, root);
        ImGuiEditorShell.References.Invalidate();
        dirty = false;
        error = null;
    }

    internal bool SelectFromPreview(string entityId, Action onSelected)
    {
        if (Instance == null || Play.Busy || pending) return false;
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

    internal void DrawHierarchy(IImGui ui, Action selected)
    {
        if (Instance == null) { ui.Text("尚未打开场景"); return; }
        ui.SeparatorText($"对象  ·  {Instance.Entities.Count}");
        foreach (var entity in Instance.Entities)
        {
            if (ui.Selectable(entity.Name + "##" + entity.Id, entity.Id == selection) && !pending && !Play.Busy)
            {
                selection = entity.Id;
                selected();
            }
        }
    }

    internal void DrawInspector(IImGui ui)
    {
        try
        {
            if (Instance == null) { ui.Text("从资产浏览器打开场景"); return; }
            ui.Text(key + (dirty ? " *" : ""));
            if (Play.Busy)
            {
                if (ui.Button("停止")) Play.RequestStop();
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
                }
                if (run)
                {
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
