using System;
using System.IO;
using Scripting.Managed.Editor;

internal static class ReferenceTests
{
    internal static void Run()
    {
        string a = Directory.CreateTempSubdirectory("sourceA").FullName;
        string b = Directory.CreateTempSubdirectory("sourceB").FullName;
        var client = new EditorClient();
        var drag = new ReferenceDrag();
        const string path = "Art/Albedo.png";
        static void Require(bool value) { if (!value) throw new Exception("gesture invariant"); }
        static void Reject(Action action)
        {
            try { action(); throw new Exception("stale ticket"); }
            catch (InvalidOperationException) { }
        }
        try
        {
            drag.Frame(1, a, "scene1");
            string stale = drag.Request(client, a, path, "1", null);
            drag.Frame(1, b, "scene1");
            Reject(() => drag.Request(client, a, path, "1", stale));
            Require(drag.Frame(-1, b, "scene1") == null);
            drag.Frame(2, a, "scene1");
            Reject(() => drag.Request(client, a, path, "1", stale));
            Reject(() => drag.Request(client, a, path, "1", null));
            var ticket = drag.Request(client, a, path, "2", null);
            Reject(() => drag.Request(client, a, path, "1", stale));
            Reject(() => drag.Request(new EditorClient(), a, path, "2", ticket));
            Reject(() => drag.Request(client, a, "Else.png", "2", ticket));
            drag.Request(client, a, path, "2", ticket);
            Reject(() => drag.Request(client, a, path, "2", ticket));
            Require(drag.Frame(2, a, "scene2") == null && drag.Frame(-2, a, "scene2") == null);
            for (int i = 3; i <= 6; ++i)
            {
                drag.Frame(i, a, "asset");
                string s = i.ToString();
                drag.Request(client, a, path, s, drag.Request(client, a, path, s, null));
                if (i == 3) drag.Frame(0, a, "asset");
                if (i == 4) drag.Frame(i, b, "asset");
                client.Closed = i == 5;
                Require(drag.Frame(-i, a, "asset") == (i == 6 ? path : null));
                Require(drag.Frame(-i, a, "asset") == null);
                client.Closed = false;
            }
            Console.WriteLine("PASS reference gestures: cross-root, replay, target, disconnect, cancel, single release");
        }
        finally { Directory.Delete(a); Directory.Delete(b); }
    }
}
