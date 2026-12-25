"""Compile negative generator fixtures and round-trip a renamed CLR type without JSON reflection."""
from pathlib import Path
from tempfile import TemporaryDirectory
import os
import re
import subprocess
from xml.sax.saxutils import escape

ROOT = Path(__file__).resolve().parents[1]
GAME = ROOT / "Scripting/Game/Cascaded.Game.csproj"
ENGINE = ROOT / "Scripting/Managed/bin/Debug/net8.0/Scripting.Managed.dll"
ANALYZER = ROOT / "Scripting/AssetGenerator/bin/Debug/netstandard2.0/Cascaded.AssetGenerator.dll"

MODEL = """using Scripting.Managed.Assets;
using System.Collections.Generic;
[AssetType("fixture.value", Version = 1)]
public sealed partial class Sample
{
    public Payload Data;
    public List<Payload[]> Rows { get; set; }
}
public struct Payload
{
    public ulong Count;
    public double Weight;
    public string Name;
}
[AssetType("fixture.gold", Extension = ".mat", Version = 2)]
[CreateAssetMenu("Material/Gold", Icon = "Au")]
public sealed partial class Gold { public int Weight = 31; }
[AssetType("fixture.grass", Extension = ".mat")]
[CreateAssetMenu("Material/Grass", Icon = "Leaf")]
public sealed partial class Grass { public int Height = 17; }
[AssetType("fixture.config", Extension = ".config")]
[CreateAssetMenu("Options/World", Icon = "Cfg")]
public sealed partial class WorldOptions { public int Size = 64; }
[AssetType("fixture.link", Extension=".link")]
public sealed partial class Link
{
    public AssetRef<Texture2D> Map;
    public int Priority;
}
[Scripting.Managed.Scene.SceneComponent("fixture.assignment")]
public struct Assignment { public AssetRef<Gold> Material; public int Layer; }
public struct Side { public float Weight { get; set; } }
public class Optional { public int Number; }
public enum Flag { Off = -1, On = 7 }
[AssetType("fixture.surface", Extension=".mat")]
public sealed partial class Surface
{
    public Side Left { get; set; }
    public Side Right { get; set; }
    public System.Numerics.Vector2 UV;
    public System.Numerics.Vector3 Direction;
    [Color] public System.Numerics.Vector4 Color;
    public System.Numerics.Vector4 Plain;
    [Range(0,1)] public float Roughness;
    public Optional Child;
    public string[] Tags;
    public Flag Option;
}
"""
PROGRAM = '''using System;
using System.IO;
using System.Text.Json;
using Scripting.Managed.Assets;
if (JsonSerializer.IsReflectionEnabledByDefault) throw new Exception("reflection enabled");
void Check(byte[] bytes, string type, int version, string field, int expected)
{
    using var json = JsonDocument.Parse(bytes);
    var root = json.RootElement;
    if (root.GetProperty("type").GetString() != type || root.GetProperty("version").GetInt32() != version ||
        root.GetProperty("data").GetProperty(field).GetInt32() != expected) throw new Exception(type);
}
Check(new Gold().Serialize(), "fixture.gold", 2, "Weight", 31);
Check(new Grass().Serialize(), "fixture.grass", 1, "Height", 17);
Check(new WorldOptions().Serialize(), "fixture.config", 1, "Size", 64);
if (Gold.GeneratedCodec.Extension != ".mat" || Grass.GeneratedCodec.Menu != "Material/Grass" ||
    WorldOptions.GeneratedCodec.Icon != "Cfg" || Sample.GeneratedCodec.Menu != null) throw new Exception("menu");
foreach (var bad in new (string Ext, string Menu)[] {
    (null, "Other/Null"), (".ScEnE", "Other/Scene"), ("../json", "Other/File"), (".mat", "Bad//Menu")
})
{
    var codec = new GeneratedAssetCodec<Gold>("bad.menu", 1, null, null, bad.Ext, bad.Menu, null);
    try { GeneratedAssetCodec.Register(codec); throw new Exception("accepted illegal menu"); }
    catch (InvalidOperationException e) when (e.Message.Contains("Extension") && e.Message.Contains("bad.menu")) { }
}
const string file = "previous.asset";
var link = (Link)GeneratedAssetCodec.Decode("""{"type":"fixture.link","version":1,"data":{"Map":"lost/sky.png","Priority":3}}"""u8, file);
var components = new Scripting.Managed.Scene.SceneComponentRegistry();
Cascaded.Generated.Fixture.SceneComponents.Register(components);
var assignment = components.Get<Assignment>();
using var assignmentJson = JsonDocument.Parse("""{"Material":"lost/Gold.mat","Layer":14}""");
var a = assignment.Decode(assignmentJson.RootElement);
var copy = a;
copy.Layer = 19;
link.Priority = 4;
using var encodedLink = JsonDocument.Parse(link.Serialize());
using var encodedScene = JsonDocument.Parse(assignment.Encode(copy));
if (a.Layer != 14 || encodedScene.RootElement.GetProperty("Layer").GetInt32() != 19 ||
    encodedScene.RootElement.GetProperty("Material").GetString() != "lost/Gold.mat" ||
    encodedLink.RootElement.GetProperty("data").GetProperty("Map").GetString() != "lost/sky.png" ||
    encodedLink.RootElement.GetProperty("data").GetProperty("Priority").GetInt32() != 4 ||
    Link.GeneratedCodec.Fields[0].ReferenceType != "Texture2D" ||
    !System.Linq.Enumerable.Any(assignment.Fields, f => f.ReferenceType == "fixture.gold"))
    throw new Exception("reference copy or target");
using var empty = JsonDocument.Parse("null");
using var cleared = JsonDocument.Parse(assignment.WithField(encodedScene.RootElement, "Material", empty.RootElement));
using var clearedLink = JsonDocument.Parse(Link.GeneratedCodec.WithField(link.Serialize(), "Map", empty.RootElement));
if (cleared.RootElement.GetProperty("Material").ValueKind != JsonValueKind.Null ||
    clearedLink.RootElement.GetProperty("data").GetProperty("Map").ValueKind != JsonValueKind.Null ||
    !assignment.Decode(cleared.RootElement).Material.IsEmpty) throw new Exception("reference null");
foreach (string path in new[] {"", "C:/folder/a.png", "a/../b", "a//b", "/a", "a/CON.png", @"a\\b"})
{
    using var badKey = JsonDocument.Parse(((char)34) + JsonEncodedText.Encode(path).ToString() + ((char)34));
    try { Link.GeneratedCodec.WithField(link.Serialize(), "Map", badKey.RootElement); throw new Exception("bad asset key " + path); }
    catch (Exception ex) when (ex is AssetFormatException or JsonException) { }
    try { assignment.WithField(assignmentJson.RootElement, "Material", badKey.RootElement); throw new Exception("bad scene key " + path); }
    catch (InvalidDataException) { }
}
var codec2 = Surface.GeneratedCodec;
var input = """{"type":"fixture.surface","version":1,"data":{"Left":{"Weight":1},"Right":{"Weight":2},"UV":[1,2],"Direction":[3,4,5],"Color":[6,7,8,9],"Plain":[4,3,2,1],"Roughness":0.75,"Child":null,"Tags":[null,"tag"],"Option":7}}""";
byte[] original = System.Text.Encoding.UTF8.GetBytes(input);
var initial = (Surface)GeneratedAssetCodec.Decode(original, file);
if (initial.UV.Y != 2 || initial.Direction.Z != 5 || initial.Color.W != 9 || initial.Plain.X != 4 ||
    initial.Option != Flag.On || initial.Left.Weight != 1) throw new Exception("independent vector axes");
AssetField Find(string key) => System.Linq.Enumerable.Single(codec2.Fields, f => f.Key == key);
if (Find("Color").Kind != AssetFieldKind.Color4 || Find("Plain").Kind != AssetFieldKind.Vector4 ||
    Find("Roughness").Maximum != 1 || Find("Left.Weight").Maximum != null ||
    Find("Option").Choices[1].Number != "7") throw new Exception("metadata");
byte[] Edit(string key, string json)
{
    using var d = JsonDocument.Parse(json);
    return codec2.WithField(original, key, d.RootElement);
}
using (var read = JsonDocument.Parse(Edit("Left.Weight","9")))
{
    var data = read.RootElement.GetProperty("data");
    if (data.GetProperty("Left").GetProperty("Weight").GetSingle() != 9 ||
        data.GetProperty("Right").GetProperty("Weight").GetSingle() != 2 ||
        data.GetProperty("Tags").GetRawText() != """[null,"tag"]""" ||
        data.GetProperty("Child").ValueKind != JsonValueKind.Null ||
        data.GetProperty("UV").GetRawText() != "[1,2]" ||
        data.GetProperty("Direction").GetRawText() != "[3,4,5]" ||
        data.GetProperty("Color").GetRawText() != "[6,7,8,9]") throw new Exception("field isolation");
}
foreach (var (key, value) in new[] { ("UV","[1]"), ("Color","[1,2,3,4,5]"), ("Direction","[1,null,3]"),
    ("UV","[1,1e123]"), ("Child.Number","2"), ("Roughness","-1"), ("Option","3"), ("Tags","[]") })
{
    try { Edit(key, value); throw new Exception("unexpected edit " + key); }
    catch (AssetFormatException) { }
}
Edit("Roughness","0"); Edit("Roughness","1");
if (args[0] == "write")
{
    var package = System.Runtime.Loader.AssemblyLoadContext.Default.LoadFromAssemblyPath(Path.GetFullPath("Conflict.dll"));
    try { System.Runtime.CompilerServices.RuntimeHelpers.RunModuleConstructor(package.ManifestModule.ModuleHandle); }
    catch (TypeInitializationException ex) when (ex.ToString().Contains("Duplicate menu")) { package = null; }
    if (package != null || new Gold().Serialize().Length == 0) throw new Exception("cross-package collision");
    try {
        GeneratedAssetCodec.Decode("""{"type":"other.first","version":1,"data":{}}"""u8, file);
        throw new Exception("partial registration");
    } catch (AssetFormatException e) when (e.Message.Contains("Unknown asset type")) { }
}
if (args[0] == "write")
{
    var independent = (Sample)GeneratedAssetCodec.Decode(
        """{"data":{"Rows":[],"Data":{"Count":7,"Weight":0.5,"Name":"tree"}},"version":1,"type":"fixture.value"}"""u8, file);
    if (independent.Rows.Count != 0 || independent.Data.Count != 7 || independent.Data.Weight != 0.5 ||
        independent.Data.Name != "tree") throw new Exception("hand-authored JSON");
    File.WriteAllBytes(file, new Sample { Data = new Payload { Count = ulong.MaxValue, Weight = 1.25, Name = null },
        Rows = new() { Array.Empty<Payload>(), null } }.Serialize());
    using var json = JsonDocument.Parse(File.ReadAllBytes(file));
    var data = json.RootElement.GetProperty("data");
    if (json.RootElement.GetProperty("type").GetString() != "fixture.value" ||
        data.GetProperty("Data").GetProperty("Count").GetUInt64() != ulong.MaxValue ||
        data.GetProperty("Rows")[1].ValueKind != JsonValueKind.Null) throw new Exception("encoded JSON");
}
else
{
    var model = (Sample)GeneratedAssetCodec.Decode(File.ReadAllBytes(file), file);
    if (model.Data.Count != ulong.MaxValue || model.Data.Weight != 1.25 || model.Data.Name != null ||
        model.Rows.Count != 2 || model.Rows[0].Length != 0 || model.Rows[1] != null) throw new Exception("fields");
}
'''
CASES = {
    "reference": (MODEL.replace("AssetRef<Texture2D>", "AssetRef<Mesh>"), "Unsupported AssetRef", "Link"),
    "color": (MODEL.replace("public System.Numerics.Vector2 UV;", "[Color] public System.Numerics.Vector2 UV;"), "Color", "UV"),
    "range": (MODEL.replace("Range(0,1)", "Range(2,1)"), "Range", "Roughness"),
    "nonfinite": (MODEL.replace("Range(0,1)", "Range(0,double.PositiveInfinity)"), "Range", "Roughness"),
    "fractional": (MODEL.replace("public int Number;", "[Range(0.5,1)] public int Number;"), "Range", "Number"),
    "reserved": (MODEL.replace('".config"', '".ScEnE"'), "Extension", "WorldOptions"),
    "path": (MODEL.replace('".config"', '"../dir"'), "Extension", "WorldOptions"),
    "menu": (MODEL.replace('Material/Grass', 'material/gold'), "Duplicate menu", "Grass"),
    "no-extension": (MODEL.replace(', Extension = ".config"', ''), "CreateAssetMenu", "WorldOptions"),
    "invalid-menu": (MODEL.replace("Material/Gold", "Material//Gold"), "CreateAssetMenu", "Gold"),
    "duplicate": (MODEL + '[AssetType("fixture.value")] public sealed partial class Other {}', "Duplicate", "Other"),
    "version": (MODEL.replace("Version = 1", "Version = 0"), "Version", "Sample"),
    "constructor": (MODEL.replace("public Payload Data;", "private Sample() {} public Payload Data;"),
                    "constructor", "Sample"),
    "delegate": (MODEL.replace("public ulong Count;", "public System.Action Callback;"),
                 "Callback", "Payload.Callback"),
    "cycle": (MODEL.replace("public ulong Count;", "public Sample Back;"), "recursive", "Payload.Back"),
    "empty-id": (MODEL.replace("fixture.value", " "), "stable ID", "Sample"),
}


def command(args, folder, success=True):
    result = subprocess.run(args, cwd=folder, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            encoding="utf-8", errors="replace", timeout=180,
                            env={**os.environ, "DOTNET_CLI_UI_LANGUAGE": "en-US"})
    if (result.returncode == 0) != success:
        raise RuntimeError(result.stdout)
    return result.stdout


def check_protocol(root=ROOT):
    editor = root / "Scripting/Managed/Editor"
    doc = (editor / "PROTOCOL.md").read_text("utf-8")
    host = (editor / "EditorProtocol.cs").read_text("utf-8")
    web = (root / "EditorWeb/src/protocol.ts").read_text("utf-8")
    commands = set(re.findall(r"^\| `([a-z-]+)` \|", doc.split("### 2.5")[0], re.M))
    codes = set(re.findall(r"^\| `(E_[A-Z_]+)` \|", doc.split("## 3. 错误码")[1].split("## 4.")[0], re.M))
    events = {"object-changed", "object-invalidated", "assets-changed"}
    if not (len(commands) == 12 and len(codes) == 12):
        raise AssertionError((commands, codes))
    if commands != set(re.findall(r'"([a-z-]+)"', host.split("s_knownCommands =")[1].split("};")[0])):
        raise AssertionError('host commands differ from protocol')
    if commands != set(re.findall(r"'([a-z-]+)'", web.split("type CommandName =")[1].split(";")[0])):
        raise AssertionError('web commands differ from protocol')
    if codes != set(re.findall(r'const string Error\w+ = "(E_\w+)"', host)):
        raise AssertionError('host errors differ from protocol')
    if codes != set(re.findall(r"'(E_\w+)'", web.split('type ErrorCode =')[1].split(";")[0])):
        raise AssertionError('web errors differ from protocol')
    if events != set(re.findall(r'\["event"\] = "([a-z-]+)"', host)):
        raise AssertionError('host events differ from protocol')
    if events != set(re.findall(r"'([a-z-]+)'", web.split("event: ")[1].split(";")[0])):
        raise AssertionError('web events differ from protocol')
    if not ("Version = 1;" in host and "PROTOCOL_VERSION = 1 " in web and '"protocolVersion":1' in doc.replace(" ", "")):
        raise AssertionError('protocol version mismatch')
    if re.findall(r"(\w+): string", web.split("interface AssetEntry {")[1].split("}")[0]) != ["path", "kind"]:
        raise AssertionError('AssetEntry field mismatch')
    cs = host + (editor / "AssetAuthoring.cs").read_text("utf-8")
    for field in "assetAuthoring assetDrag ticket generation items labels typeId version extension icon menu directory name sequence gesture paths action path".split():
        if not all(re.search(r"\b" + field + r"\b", s) for s in (web, cs, doc)):
            raise AssertionError(field)
    print("Protocol v1: 12 commands, 12 errors, 3 events, fields verified.")


def run():
    check_protocol()
    command(["dotnet", "build", str(GAME), "-v:q"], ROOT)
    project = f"""<Project Sdk="Microsoft.NET.Sdk">
      <PropertyGroup><TargetFramework>net8.0</TargetFramework><OutputType>Exe</OutputType>
        <EmitCompilerGeneratedFiles>true</EmitCompilerGeneratedFiles>
        <JsonSerializerIsReflectionEnabledByDefault>false</JsonSerializerIsReflectionEnabledByDefault>
      </PropertyGroup><ItemGroup>
        <Reference Include="Scripting.Managed"><HintPath>{escape(str(ENGINE))}</HintPath></Reference>
        <Analyzer Include="{escape(str(ANALYZER))}" />
      </ItemGroup></Project>"""
    tmp = ROOT / "tmp"
    tmp.mkdir(exist_ok=True)
    with TemporaryDirectory(prefix="asset-codecs-", dir=tmp) as folder:
        folder = Path(folder)
        package = folder / "obj/Package"
        package.mkdir(parents=True)
        (package / "Conflict.csproj").write_text(project.replace("<OutputType>Exe</OutputType>", ""), encoding="utf-8")
        (package / "Types.cs").write_text('''using Scripting.Managed.Assets;
[AssetType("other.first")] public sealed partial class First {}
[AssetType("other.second", Extension = ".thing")]
[CreateAssetMenu("material/GOLD")] public sealed partial class Second {}
''', encoding="utf-8")
        command(["dotnet", "build", "-v:q"], package)
        (folder / "Conflict.dll").write_bytes((package / "bin/Debug/net8.0/Conflict.dll").read_bytes())
        (folder / "Fixture.csproj").write_text(project, encoding="utf-8")
        model = folder / "Data.cs"
        program = folder / "Program.cs"
        program.write_text(PROGRAM, encoding="utf-8")
        for label, (bad, message, member) in CASES.items():
            model.write_text(bad, encoding="utf-8")
            output = command(["dotnet", "build", "-v:q"], folder, success=False)
            lines = [s for s in output.splitlines() if re.search(r"Data\.cs\(\d+,\d+\).*error CAAS001", s)]
            if not any(message in s and member in s for s in lines):
                raise RuntimeError(output)
            print(label + ": " + lines[0], flush=True)
        for name, mode in [("Sample", "write"), ("Renamed", "read")]:
            model.write_text(MODEL.replace("Sample", name), encoding="utf-8")
            program.write_text(PROGRAM.replace("Sample", name), encoding="utf-8")
            command(["dotnet", "build", "-v:q"], folder)
            command(["dotnet", "bin/Debug/net8.0/Fixture.dll", mode], folder)
        # Compile a nested resource declaration as well as a nested payload.
        nested = MODEL.replace('[AssetType(', 'public partial class Content {\n[AssetType(', 1)
        nested = nested.replace('public struct Payload', '}\npublic struct Payload')
        model.write_text(nested, encoding="utf-8")
        program.write_text(PROGRAM.replace("Sample", "Content.Sample"), encoding="utf-8")
        command(["dotnet", "build", "-v:q"], folder)
        command(["dotnet", "bin/Debug/net8.0/Fixture.dll", "read"], folder)
        emitted = "\n".join(p.read_text(encoding="utf-8-sig") for p in (folder / "obj").rglob("*.g.cs"))
        for required in ["Utf8JsonReader", "Utf8JsonWriter", "value.@Weight", "GeneratedAssetCodec.Register("]:
            if required not in emitted:
                raise AssertionError(required)
        for forbidden in ["GetTypes(", "GetFields(", "GetProperties(", "Activator.", "JsonSerializer.", "System.Reflection."]:
            if forbidden in emitted:
                raise AssertionError(forbidden)
        for manifest in [folder / "bin/Debug/net8.0/Fixture.deps.json",
                         GAME.parent / "bin/Debug/net8.0/GameScripts.deps.json"]:
            deps = manifest.read_text(encoding="utf-8")
            if not ("CodeAnalysis" not in deps and "AssetGenerator" not in deps):
                raise AssertionError(manifest)
        print("CLR rename, generated source inspection and reflection-disabled roundtrip passed.")


if __name__ == "__main__":
    run()
