Scripting.Managed.Editor.EditorHostBootstrap.Register();
ModulePlanTests.Run();
ModuleProjectTests.Run();

internal static class Check
{
    internal static void True(bool condition, string message)
    {
        if (!condition) throw new Exception(message);
    }

    internal static void Lines(IEnumerable<string> actual, params string[] expected)
    {
        var lines = actual.ToArray();
        True(lines.SequenceEqual(expected), $"Expected:\n{string.Join('\n', expected)}\nObserved:\n{string.Join('\n', lines)}");
    }

    internal static void Failure<T>(Action action, params string[] details) where T : Exception
    {
        try { action(); }
        catch (T ex)
        {
            foreach (var detail in details)
                True(ex.Message.Contains(detail, StringComparison.Ordinal), $"Missing '{detail}' in '{ex.Message}'.");
            return;
        }
        throw new Exception($"Expected {typeof(T).Name}.");
    }
}
