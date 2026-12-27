using System;
using System.IO;
using System.Linq;
using System.Numerics;
using System.Text.Json;
using Scripting.Managed.Scene;

static void Check(bool test)
{
    if (!test) throw new Exception("component expectation failed");
}
static JsonElement Json(string text)
{
    using var doc = JsonDocument.Parse(text);
    return doc.RootElement.Clone();
}
static void Reject(Action action, string key)
{
    try { action(); }
    catch (InvalidDataException e) when (e.Message.Contains(key)) { Console.WriteLine(e.Message); return; }
    throw new Exception("Missing diagnostic " + key);
}
Check(!JsonSerializer.IsReflectionEnabledByDefault);
var table = new SceneComponentRegistry();
ComponentSetup.Install(table);
var box = table.Get<A.BoxCollider>();
var body = table.Get<Body>();
var tag = table.Get<Tag>();
Check(table.Items.Count == 4 && table.Find("fixture.box") == box && box.Version == 2 &&
    table.Get<B.BoxCollider>().CreateDefault().Layer == 47 && table.Find("fixture.zone").Version == 3 &&
    tag.CreateDefault().Label == "default");
Check(box.CreateDefault().Extents == new Vector3(1,2,3) && box.CreateDefault().Trigger &&
    body.CreateDefault() is { Awake: true, Mass: 5.5f, Layer: 8, Mode: BodyMode.Dynamic });
Check(box.Fields.Single(f => f.Key == "Extents").Kind == FieldKind.Vector3 &&
    tag.Fields.Single(f => f.Key == "Label").Kind == FieldKind.String &&
    body.Fields.Select(f => (f.Key, f.Kind)).SequenceEqual(new[] {
        ("Awake", FieldKind.Boolean), ("Layer", FieldKind.Int32), ("Mass", FieldKind.Single), ("Mode", FieldKind.Enum)
    }) && body.Fields.Last().Options.SequenceEqual(new[] { "Fixed", "Dynamic" }));
var original = box.Decode(Json("""{"Trigger":false,"Extents":[-2,7,9.5]}"""));
Check(!original.Trigger && box.Get<Vector3>(original,"Extents") == new Vector3(-2,7,9.5f));
var edited = box.With(original, "Extents", new Vector3(11,12,15));
using var output = JsonDocument.Parse(box.Encode(edited));
var extents = output.RootElement.GetProperty("Extents").EnumerateArray().Select(n => n.GetSingle());
Check(output.RootElement.EnumerateObject().Count() == 2 && extents.SequenceEqual(new float[] {11,12,15})
    && !output.RootElement.GetProperty("Trigger").GetBoolean() && original.Extents.X == -2);
const string text = """{"Mode":"Fixed","Mass":1.25,"Awake":false,"Layer":-3}""";
var input = Json(text);
var rigid = body.Decode(input);
Check(!body.Get<bool>(rigid,"Awake") && body.Get<int>(rigid,"Layer") == -3 &&
    body.Get<float>(rigid,"Mass") == 1.25f && body.Get<BodyMode>(rigid,"Mode") == BodyMode.Fixed);
void Expect(Body copy, bool awake = false, int layer = -3, float mass = 1.25f, string mode = "Fixed")
{
    using var json = JsonDocument.Parse(body.Encode(copy));
    var obj = json.RootElement;
    Check(obj.EnumerateObject().Count() == 4 && obj.GetProperty("Awake").GetBoolean() == awake &&
        obj.GetProperty("Layer").GetInt32() == layer && obj.GetProperty("Mass").GetSingle() == mass &&
        obj.GetProperty("Mode").GetString() == mode);
}
Expect(body.With(rigid,"Awake",true), awake:true);
Expect(body.With(rigid,"Layer",123), layer:123);
Expect(body.With(rigid,"Mass",7.75f), mass:7.75f);
Expect(body.With(rigid,"Mode",BodyMode.Dynamic), mode:"Dynamic");
foreach (var invalid in new[] { "5", "[1,2]", "[1,2,3,4]", "[1,1e100,3]", "[1,false,3]" })
    Reject(() => box.Decode(Json("{\"Trigger\":true,\"Extents\":" + invalid + "}")), "fixture.box.Extents");
foreach (var invalid in new[] { "0", "\"4\"", "\"fixed\"", "\"None\"" })
    Reject(() => body.Decode(Json(text.Replace("\"Fixed\"", invalid))), "fixture.body.Mode");
foreach (var (bad, key) in new[] { (text.Replace("-3","2147483648"), "Layer"),
    (text.Replace("1.25", "1e100"), "Mass"), (text.Replace(",\"Layer\":-3", ""), "Layer"),
    (text.Replace("-3","0,\"Layer\":1"), "Layer"), (text.Replace("Mass","Extra"), "Extra") })
    Reject(() => body.Decode(Json(bad)), "fixture.body." + key);
Reject(() => body.With(rigid, "Mass", float.NaN), "fixture.body.Mass");
Reject(() => body.With(rigid, "Mode", (BodyMode)77), "fixture.body.Mode");
Reject(() => box.With(original, "Extents", new Vector3(1,2,float.PositiveInfinity)), "fixture.box.Extents");
Reject(() => body.WithField(input, "Layer", Json("1.2")), "fixture.body.Layer");
Check(tag.Decode(Json("""{"Label":null}""")).Label == string.Empty);
var renamedTag = tag.With(tag.CreateDefault(), "Label", "hero-parent");
Check(tag.Get<string>(renamedTag, "Label") == "hero-parent");
using (var tagJson = JsonDocument.Parse(tag.WithField(Json("""{"Label":"a"}"""), "Label", Json("\"b\""))))
    Check(tagJson.RootElement.GetProperty("Label").GetString() == "b");
Reject(() => tag.Decode(Json("""{"Label":42}""")), "fixture.tag.Label");
Check(input.GetRawText() == text && original.Extents == new Vector3(-2,7,9.5f));
Expect(rigid);
Console.WriteLine("PASS: constructors, field access, independent JSON and rejected edits.");

// A game can have its own global types. Generated code must bind the engine contracts.
internal sealed class FieldFormats { }
internal sealed class ComponentField<T, V> { }
internal sealed class SceneComponentCodec<T> { }
