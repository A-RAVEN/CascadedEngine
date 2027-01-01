using System;
using System.Collections.Generic;
using System.Globalization;
using System.Reflection;
using System.Text;
using System.Text.Json;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.CsScript;

namespace Scripting.Managed
{
    [Flags]
    public enum EngineCommandFlags : uint
    {
        None = 0u,
        ReadOnly = 1u << 0,
        Mutating = 1u << 1,
        EditorOnly = 1u << 2,
        DevOnly = 1u << 3,
        Hidden = 1u << 4,
    }

    public sealed class EngineCommandParam
    {
        public string Name { get; set; } = string.Empty;
        public string Type { get; set; } = "string"; // bool | int64 | double | string | json
        public bool Required { get; set; }
        public string DefaultJson { get; set; }
        public string Description { get; set; } = string.Empty;
    }

    public sealed class EngineCommandResult
    {
        public bool Ok { get; set; }
        public string ErrorCode { get; set; } = string.Empty;
        public string ErrorMessage { get; set; } = string.Empty;
        public string ResultJson { get; set; } = "{}";

        public static EngineCommandResult Success(string resultJson = "{}") => new()
        {
            Ok = true,
            ResultJson = string.IsNullOrWhiteSpace(resultJson) ? "{}" : resultJson,
        };

        public static EngineCommandResult SuccessObject(object payload) => new()
        {
            Ok = true,
            ResultJson = JsonSerializer.Serialize(payload),
        };

        public static EngineCommandResult Error(string code, string message) => new()
        {
            Ok = false,
            ErrorCode = string.IsNullOrEmpty(code) ? "E_CMD_FAILED" : code,
            ErrorMessage = message ?? string.Empty,
            ResultJson = "null",
        };
    }

    [AttributeUsage(AttributeTargets.Method, AllowMultiple = false)]
    public sealed class EngineCommandAttribute : Attribute
    {
        public string Name { get; }
        public string Description { get; set; } = string.Empty;
        public EngineCommandFlags Flags { get; set; } = EngineCommandFlags.ReadOnly;

        public EngineCommandAttribute(string name)
        {
            Name = name ?? string.Empty;
        }
    }

    public static unsafe class EngineCommands
    {
        private sealed class ManagedCommandEntry
        {
            public ulong LocalHandle;
            public ulong NativeHandle;
            public string Name = string.Empty;
            public string SchemaJson = "{}";
            public EngineCommandParam[] Parameters;
            public uint Flags;
            public string OwnerTag = string.Empty;
            public Func<JsonElement, EngineCommandResult> Handler;
        }

        private sealed class ManagedCVarEntry
        {
            public ulong LocalHandle;
            public ulong NativeHandle;
            public string Name = string.Empty;
            public string SchemaJson = "{}";
            public uint Flags;
            public string OwnerTag = string.Empty;
        }

        private sealed class StagedScope : IDisposable
        {
            private readonly long _prev;
            private bool _disposed;
            public StagedScope(long prev) => _prev = prev;
            public void Dispose()
            {
                if (_disposed) return;
                _disposed = true;
                lock (s_gate)
                {
                    s_stagingVersion = _prev;
                }
            }
        }

        private static readonly object s_gate = new();
        private static readonly Dictionary<string, ManagedCommandEntry> s_liveCommands = new(StringComparer.Ordinal);
        private static readonly Dictionary<ulong, ManagedCommandEntry> s_liveCommandsByHandle = new();
        private static readonly Dictionary<string, ManagedCVarEntry> s_liveCVars = new(StringComparer.Ordinal);
        private static readonly Dictionary<ulong, ManagedCVarEntry> s_liveCVarsByHandle = new();

        private static readonly Dictionary<long, List<ManagedCommandEntry>> s_stagedCommands = new();
        private static readonly Dictionary<long, List<ManagedCVarEntry>> s_stagedCVars = new();

        private static ulong s_nextLocalHandle = 1;
        private static long s_stagingVersion;
        private static ICommandBus s_nativeBus;
        private static bool s_boundTable;

        public static bool IsAvailable
        {
            get
            {
                lock (s_gate) return s_nativeBus != null;
            }
        }

        internal static string OwnerTagForVersion(long versionInstance) => "game:" + versionInstance.ToString(CultureInfo.InvariantCulture);

        internal static IDisposable StageVersion(long versionInstance)
        {
            lock (s_gate)
            {
                long prev = s_stagingVersion;
                s_stagingVersion = versionInstance;
                if (!s_stagedCommands.ContainsKey(versionInstance))
                    s_stagedCommands[versionInstance] = new List<ManagedCommandEntry>();
                if (!s_stagedCVars.ContainsKey(versionInstance))
                    s_stagedCVars[versionInstance] = new List<ManagedCVarEntry>();
                return new StagedScope(prev);
            }
        }

        internal static void DiscoverAttributedCommands(object scriptInstance, long versionInstance)
        {
            if (scriptInstance == null) return;
            string owner = OwnerTagForVersion(versionInstance);
            const BindingFlags flags = BindingFlags.Instance | BindingFlags.Static | BindingFlags.Public | BindingFlags.NonPublic;
            foreach (var method in scriptInstance.GetType().GetMethods(flags))
            {
                var attr = method.GetCustomAttribute<EngineCommandAttribute>();
                if (attr == null || string.IsNullOrWhiteSpace(attr.Name)) continue;
                var parms = method.GetParameters();
                object target = method.IsStatic ? null : scriptInstance;
                if (parms.Length == 0 && method.ReturnType == typeof(EngineCommandResult))
                {
                    var capturedMethod = method;
                    Register(attr.Name, attr.Description, _ => (EngineCommandResult)capturedMethod.Invoke(target, null),
                        attr.Flags, null, owner);
                }
                else if (parms.Length == 1 && parms[0].ParameterType == typeof(JsonElement) &&
                         method.ReturnType == typeof(EngineCommandResult))
                {
                    var capturedMethod = method;
                    Register(attr.Name, attr.Description, args => (EngineCommandResult)capturedMethod.Invoke(target, new object[] { args }),
                        attr.Flags, null, owner);
                }
            }
        }

        internal static void ActivateVersion(long versionInstance, long previousInstance)
        {
            lock (s_gate)
            {
                if (previousInstance != 0)
                {
                    UnregisterOwnerLocked(OwnerTagForVersion(previousInstance));
                }

                if (s_stagedCommands.TryGetValue(versionInstance, out var cmds))
                {
                    s_stagedCommands.Remove(versionInstance);
                    foreach (var entry in cmds)
                    {
                        if (s_liveCommands.ContainsKey(entry.Name)) continue;
                        SyncCommandToNativeLocked(entry);
                        if (s_nativeBus != null && entry.NativeHandle == 0) continue;
                        s_liveCommands[entry.Name] = entry;
                        s_liveCommandsByHandle[entry.LocalHandle] = entry;
                    }
                }

                if (s_stagedCVars.TryGetValue(versionInstance, out var cvars))
                {
                    s_stagedCVars.Remove(versionInstance);
                    foreach (var entry in cvars)
                    {
                        if (s_liveCVars.ContainsKey(entry.Name)) continue;
                        SyncCVarToNativeLocked(entry);
                        if (s_nativeBus != null && entry.NativeHandle == 0) continue;
                        s_liveCVars[entry.Name] = entry;
                        s_liveCVarsByHandle[entry.LocalHandle] = entry;
                    }
                }
            }
        }

        internal static void ClearVersion(long versionInstance)
        {
            if (versionInstance == 0) return;
            lock (s_gate)
            {
                s_stagedCommands.Remove(versionInstance);
                s_stagedCVars.Remove(versionInstance);
                UnregisterOwnerLocked(OwnerTagForVersion(versionInstance));
            }
        }

        public static ulong Register(
            string name,
            string description,
            Func<JsonElement, EngineCommandResult> handler,
            EngineCommandFlags flags = EngineCommandFlags.ReadOnly,
            EngineCommandParam[] parameters = null,
            string ownerTag = null)
        {
            if (string.IsNullOrWhiteSpace(name) || handler == null) return 0;
            string schemaJson = BuildCommandSchemaJson(description, parameters);

            lock (s_gate)
            {
                long staging = s_stagingVersion;
                long activeGame = GameAssembly.AssetAccessInstance;
                string effectiveOwner = !string.IsNullOrEmpty(ownerTag)
                    ? ownerTag
                    : (staging != 0 ? OwnerTagForVersion(staging)
                        : (activeGame != 0 ? OwnerTagForVersion(activeGame) : "managed"));

                ulong localHandle = s_nextLocalHandle++;
                var entry = new ManagedCommandEntry
                {
                    LocalHandle = localHandle,
                    Name = name,
                    SchemaJson = schemaJson,
                    Parameters = parameters,
                    Flags = (uint)flags,
                    OwnerTag = effectiveOwner,
                    Handler = handler,
                };

                if (staging != 0 && effectiveOwner == OwnerTagForVersion(staging))
                {
                    if (!s_stagedCommands.TryGetValue(staging, out var list))
                    {
                        list = new List<ManagedCommandEntry>();
                        s_stagedCommands[staging] = list;
                    }
                    list.Add(entry);
                    return localHandle;
                }

                if (s_liveCommands.ContainsKey(name)) return 0;
                SyncCommandToNativeLocked(entry);
                if (s_nativeBus != null && entry.NativeHandle == 0) return 0;
                s_liveCommands[name] = entry;
                s_liveCommandsByHandle[localHandle] = entry;
                return localHandle;
            }
        }

        public static ulong RegisterCVar(
            string name,
            string type,
            string defaultValueJson,
            string description = "",
            EngineCommandFlags flags = EngineCommandFlags.Mutating,
            string ownerTag = null)
        {
            if (string.IsNullOrWhiteSpace(name)) return 0;
            string schemaJson = BuildCVarSchemaJson(type, defaultValueJson, description);

            lock (s_gate)
            {
                long staging = s_stagingVersion;
                long activeGame = GameAssembly.AssetAccessInstance;
                string effectiveOwner = !string.IsNullOrEmpty(ownerTag)
                    ? ownerTag
                    : (staging != 0 ? OwnerTagForVersion(staging)
                        : (activeGame != 0 ? OwnerTagForVersion(activeGame) : "managed"));

                ulong localHandle = s_nextLocalHandle++;
                var entry = new ManagedCVarEntry
                {
                    LocalHandle = localHandle,
                    Name = name,
                    SchemaJson = schemaJson,
                    Flags = (uint)flags,
                    OwnerTag = effectiveOwner,
                };

                if (staging != 0 && effectiveOwner == OwnerTagForVersion(staging))
                {
                    if (!s_stagedCVars.TryGetValue(staging, out var list))
                    {
                        list = new List<ManagedCVarEntry>();
                        s_stagedCVars[staging] = list;
                    }
                    list.Add(entry);
                    return localHandle;
                }

                if (s_liveCVars.ContainsKey(name)) return 0;
                SyncCVarToNativeLocked(entry);
                if (s_nativeBus != null && entry.NativeHandle == 0) return 0;
                s_liveCVars[name] = entry;
                s_liveCVarsByHandle[localHandle] = entry;
                return localHandle;
            }
        }

        public static bool Unregister(ulong handle)
        {
            if (handle == 0) return false;
            lock (s_gate)
            {
                if (s_liveCommandsByHandle.TryGetValue(handle, out var cmd))
                {
                    s_liveCommandsByHandle.Remove(handle);
                    s_liveCommands.Remove(cmd.Name);
                    if (s_nativeBus != null && cmd.NativeHandle != 0)
                    {
                        try { s_nativeBus.UnregisterHandle(cmd.NativeHandle); }
                        catch (Exception) { }
                    }
                    return true;
                }
                if (s_liveCVarsByHandle.TryGetValue(handle, out var cv))
                {
                    s_liveCVarsByHandle.Remove(handle);
                    s_liveCVars.Remove(cv.Name);
                    if (s_nativeBus != null && cv.NativeHandle != 0)
                    {
                        try { s_nativeBus.UnregisterHandle(cv.NativeHandle); }
                        catch (Exception) { }
                    }
                    return true;
                }
                foreach (var kv in s_stagedCommands)
                {
                    int idx = kv.Value.FindIndex(c => c.LocalHandle == handle);
                    if (idx >= 0) { kv.Value.RemoveAt(idx); return true; }
                }
                foreach (var kv in s_stagedCVars)
                {
                    int idx = kv.Value.FindIndex(c => c.LocalHandle == handle);
                    if (idx >= 0) { kv.Value.RemoveAt(idx); return true; }
                }
                return false;
            }
        }

        public static uint UnregisterOwner(string ownerTag)
        {
            if (string.IsNullOrEmpty(ownerTag)) return 0;
            lock (s_gate)
            {
                return UnregisterOwnerLocked(ownerTag);
            }
        }

        public static EngineCommandResult Execute(string name, string argsJson = "{}")
        {
            Commands.AnimInspectCommand.Register();
            if (string.IsNullOrWhiteSpace(name))
                return EngineCommandResult.Error("E_CMD_INVALID_ARGS", "Command name is required");
            string normalizedArgs = string.IsNullOrWhiteSpace(argsJson) ? "{}" : argsJson;

            // Dispatch locally if this is a managed command (avoids main-thread deadlock when invoked from Editor UI).
            ManagedCommandEntry localCmd = null;
            ICommandBus nativeBus = null;
            lock (s_gate)
            {
                s_liveCommands.TryGetValue(name, out localCmd);
                nativeBus = s_nativeBus;
            }
            if (localCmd != null)
            {
                return InvokeManagedHandler(localCmd, normalizedArgs);
            }
            if (nativeBus == null)
            {
                return EngineCommandResult.Error("E_CMD_NOT_FOUND", "Command not found (native command bus unavailable): " + name);
            }

            try
            {
                // Scalar one-shot execution + pure read-only result fetch (safe under CodeGen two-pass string ABI).
                ulong resultId = nativeBus.ExecuteCommand(name, normalizedArgs);
                if (resultId == 0)
                    return EngineCommandResult.Error("E_CMD_FAILED", "Native command bus returned null resultId");
                string raw = nativeBus.GetExecuteResultJson(resultId);
                if (string.IsNullOrWhiteSpace(raw))
                    return EngineCommandResult.Error("E_CMD_FAILED", "Empty result JSON from native command bus");
                using var doc = JsonDocument.Parse(raw);
                var root = doc.RootElement;
                bool ok = root.TryGetProperty("ok", out var okEl) && okEl.ValueKind == JsonValueKind.True;
                string errCode = root.TryGetProperty("errorCode", out var ecEl) && ecEl.ValueKind == JsonValueKind.String
                    ? ecEl.GetString() : string.Empty;
                string errMsg = root.TryGetProperty("errorMessage", out var emEl) && emEl.ValueKind == JsonValueKind.String
                    ? emEl.GetString() : string.Empty;
                string resJson = root.TryGetProperty("result", out var rEl) ? rEl.GetRawText() : "null";
                return new EngineCommandResult
                {
                    Ok = ok,
                    ErrorCode = errCode ?? string.Empty,
                    ErrorMessage = errMsg ?? string.Empty,
                    ResultJson = resJson,
                };
            }
            catch (Exception ex)
            {
                return EngineCommandResult.Error("E_CMD_EXCEPTION", ex.Message);
            }
        }

        public static string ListCommandsJson(string prefix = "")
        {
            Commands.AnimInspectCommand.Register();
            ICommandBus nativeBus;
            lock (s_gate) nativeBus = s_nativeBus;
            if (nativeBus != null)
            {
                try
                {
                    string json = nativeBus.ListCommandsJson(prefix ?? string.Empty);
                    if (!string.IsNullOrWhiteSpace(json)) return json;
                }
                catch (Exception) { }
            }

            var items = new List<object>();
            lock (s_gate)
            {
                foreach (var kv in s_liveCommands)
                {
                    if (!string.IsNullOrEmpty(prefix) && !kv.Key.StartsWith(prefix, StringComparison.Ordinal))
                        continue;
                    items.Add(new
                    {
                        name = kv.Value.Name,
                        description = string.Empty,
                        thread = "MainThread",
                        owner = kv.Value.OwnerTag,
                        source = "managed",
                    });
                }
            }
            return JsonSerializer.Serialize(new { commands = items });
        }

        internal static void BindAndPump(EngineApiMirror* api)
        {
            Commands.AnimInspectCommand.Register();
            if (api == null) return;
            EnsureBoundNative(api);

            ICommandBus bus;
            lock (s_gate) bus = s_nativeBus;
            if (bus == null) return;

            for (int i = 0; i < 32; ++i)
            {
                string payload;
                try
                {
                    payload = bus.PeekPendingCallJson();
                }
                catch (Exception)
                {
                    break;
                }
                if (string.IsNullOrEmpty(payload)) break;

                ulong callId = 0;
                bool timedOut = false;
                string cmdName = string.Empty;
                string argsJson = "{}";
                try
                {
                    using var doc = JsonDocument.Parse(payload);
                    var root = doc.RootElement;
                    if (root.TryGetProperty("callId", out var idEl) && idEl.TryGetUInt64(out ulong parsedId))
                        callId = parsedId;
                    if (root.TryGetProperty("timedOut", out var toEl) && toEl.ValueKind == JsonValueKind.True)
                        timedOut = true;
                    if (root.TryGetProperty("name", out var nEl) && nEl.ValueKind == JsonValueKind.String)
                        cmdName = nEl.GetString() ?? string.Empty;
                    if (root.TryGetProperty("argsJson", out var aEl) && aEl.ValueKind == JsonValueKind.String)
                        argsJson = aEl.GetString() ?? "{}";
                }
                catch (Exception ex)
                {
                    if (callId != 0)
                    {
                        try { bus.CompleteCall(callId, false, "E_CMD_INVALID_ARGS", ex.Message); }
                        catch (Exception) { }
                    }
                    break;
                }

                if (callId == 0) break;

                // Discard timed-out queued calls without executing side effects on the main thread.
                if (timedOut)
                {
                    try { bus.CompleteCall(callId, false, "E_CMD_TIMEOUT", "Command timed out before dispatch"); }
                    catch (Exception) { }
                    continue;
                }

                ManagedCommandEntry entry;
                lock (s_gate) s_liveCommands.TryGetValue(cmdName, out entry);

                EngineCommandResult res = entry != null
                    ? InvokeManagedHandler(entry, argsJson)
                    : EngineCommandResult.Error("E_CMD_NOT_FOUND", "Managed command not found: " + cmdName);

                try
                {
                    bus.CompleteCall(
                        callId,
                        res.Ok,
                        res.Ok ? string.Empty : (res.ErrorCode ?? "E_CMD_FAILED"),
                        res.Ok ? (res.ResultJson ?? "{}") : (res.ErrorMessage ?? "Command failed"));
                }
                catch (Exception)
                {
                    break;
                }
            }
        }

        internal static void Shutdown()
        {
            lock (s_gate)
            {
                if (s_nativeBus != null)
                {
                    try { s_nativeBus.Dispose(); }
                    catch (Exception) { }
                    s_nativeBus = null;
                }
                s_boundTable = false;
                s_liveCommands.Clear();
                s_liveCommandsByHandle.Clear();
                s_liveCVars.Clear();
                s_liveCVarsByHandle.Clear();
                s_stagedCommands.Clear();
                s_stagedCVars.Clear();
                s_stagingVersion = 0;
            }
        }

        private static void EnsureBoundNative(EngineApiMirror* api)
        {
            lock (s_gate)
            {
                if (s_nativeBus != null) return;
            }

            try
            {
                const uint id = EngineApiBindings.CsScript__CommandBusInterfaceId;
                const uint expectedSize = ICommandBusBindings.ICommandBusApi_v2_Size;
                uint size = api->GetInterfaceApi(id, null, EngineApiBindings.TableVersion, 0, null, null);
                if (size != expectedSize) return;

                byte* table = stackalloc byte[(int)expectedSize];
                new Span<byte>(table, (int)expectedSize).Clear();
                void* inst = null;
                uint written = api->GetInterfaceApi(id, null, EngineApiBindings.TableVersion, size, table, &inst);
                if (written != expectedSize || inst == null) return;

                lock (s_gate)
                {
                    if (s_nativeBus != null) return;
                    if (!s_boundTable)
                    {
                        ICommandBusBindings.Bind(table);
                        s_boundTable = true;
                    }
                    s_nativeBus = new ICommandBus(new ICommandBusLease { Self = inst });
                    foreach (var cmd in s_liveCommands.Values)
                        SyncCommandToNativeLocked(cmd);
                    foreach (var cv in s_liveCVars.Values)
                        SyncCVarToNativeLocked(cv);
                }
            }
            catch (Exception)
            {
                // Host did not expose ICommandBus or not ready yet.
            }
        }

        private static void SyncCommandToNativeLocked(ManagedCommandEntry entry)
        {
            if (s_nativeBus == null || entry.NativeHandle != 0) return;
            try
            {
                entry.NativeHandle = s_nativeBus.RegisterCommand(
                    entry.Name, entry.SchemaJson, entry.Flags, entry.OwnerTag);
            }
            catch (Exception)
            {
                entry.NativeHandle = 0;
            }
        }

        private static void SyncCVarToNativeLocked(ManagedCVarEntry entry)
        {
            if (s_nativeBus == null || entry.NativeHandle != 0) return;
            try
            {
                entry.NativeHandle = s_nativeBus.RegisterCVar(
                    entry.Name, entry.SchemaJson, entry.Flags, entry.OwnerTag);
            }
            catch (Exception)
            {
                entry.NativeHandle = 0;
            }
        }

        private static uint UnregisterOwnerLocked(string ownerTag)
        {
            uint removed = 0;
            var cmdToRemove = new List<ManagedCommandEntry>();
            foreach (var entry in s_liveCommands.Values)
            {
                if (entry.OwnerTag == ownerTag) cmdToRemove.Add(entry);
            }
            foreach (var entry in cmdToRemove)
            {
                s_liveCommands.Remove(entry.Name);
                s_liveCommandsByHandle.Remove(entry.LocalHandle);
                ++removed;
            }

            var cvarToRemove = new List<ManagedCVarEntry>();
            foreach (var entry in s_liveCVars.Values)
            {
                if (entry.OwnerTag == ownerTag) cvarToRemove.Add(entry);
            }
            foreach (var entry in cvarToRemove)
            {
                s_liveCVars.Remove(entry.Name);
                s_liveCVarsByHandle.Remove(entry.LocalHandle);
                ++removed;
            }

            if (s_nativeBus != null)
            {
                try { s_nativeBus.UnregisterOwner(ownerTag); }
                catch (Exception) { }
            }
            return removed;
        }

        private static EngineCommandResult InvokeManagedHandler(ManagedCommandEntry entry, string argsJson)
        {
            try
            {
                using var doc = JsonDocument.Parse(string.IsNullOrWhiteSpace(argsJson) ? "{}" : argsJson);
                if (doc.RootElement.ValueKind != JsonValueKind.Object)
                    return EngineCommandResult.Error("E_CMD_INVALID_ARGS", "Command arguments must be a JSON object");
                if (entry.Parameters != null)
                {
                    for (int i = 0; i < entry.Parameters.Length; ++i)
                    {
                        var p = entry.Parameters[i];
                        if (p == null || string.IsNullOrWhiteSpace(p.Name)) continue;
                        if (!doc.RootElement.TryGetProperty(p.Name, out var val))
                        {
                            if (p.Required)
                                return EngineCommandResult.Error("E_CMD_INVALID_ARGS", "Missing required parameter: " + p.Name);
                            continue;
                        }
                        string pt = string.IsNullOrWhiteSpace(p.Type) ? "string" : p.Type.ToLowerInvariant();
                        bool typeOk = pt switch
                        {
                            "bool" => val.ValueKind == JsonValueKind.True || val.ValueKind == JsonValueKind.False,
                            "int64" => val.ValueKind == JsonValueKind.Number && val.TryGetInt64(out _),
                            "double" => val.ValueKind == JsonValueKind.Number,
                            "string" => val.ValueKind == JsonValueKind.String,
                            "json" => true,
                            _ => true,
                        };
                        if (!typeOk)
                            return EngineCommandResult.Error("E_CMD_INVALID_ARGS", $"Parameter '{p.Name}' must be {pt}");
                    }
                }
                var res = entry.Handler(doc.RootElement);
                return res ?? EngineCommandResult.Success("{}");
            }
            catch (JsonException jex)
            {
                return EngineCommandResult.Error("E_CMD_INVALID_ARGS", "Malformed JSON args: " + jex.Message);
            }
            catch (Exception ex)
            {
                return EngineCommandResult.Error("E_CMD_EXCEPTION", ex.GetBaseException().Message);
            }
        }

        private static string BuildCommandSchemaJson(string description, EngineCommandParam[] parameters)
        {
            var sb = new StringBuilder(128);
            sb.Append("{\"description\":");
            sb.Append(JsonSerializer.Serialize(description ?? string.Empty));
            sb.Append(",\"params\":[");
            if (parameters != null)
            {
                int written = 0;
                for (int i = 0; i < parameters.Length; ++i)
                {
                    var p = parameters[i];
                    if (p == null || string.IsNullOrWhiteSpace(p.Name)) continue;
                    if (written > 0) sb.Append(',');
                    ++written;
                    sb.Append("{\"name\":");
                    sb.Append(JsonSerializer.Serialize(p.Name));
                    sb.Append(",\"type\":");
                    sb.Append(JsonSerializer.Serialize(string.IsNullOrWhiteSpace(p.Type) ? "string" : p.Type));
                    sb.Append(",\"required\":");
                    sb.Append(p.Required ? "true" : "false");
                    sb.Append(",\"description\":");
                    sb.Append(JsonSerializer.Serialize(p.Description ?? string.Empty));
                    if (!string.IsNullOrWhiteSpace(p.DefaultJson))
                    {
                        sb.Append(",\"default\":");
                        sb.Append(p.DefaultJson);
                    }
                    sb.Append('}');
                }
            }
            sb.Append("]}");
            return sb.ToString();
        }

        private static string BuildCVarSchemaJson(string type, string defaultValueJson, string description)
        {
            var sb = new StringBuilder(128);
            sb.Append("{\"description\":");
            sb.Append(JsonSerializer.Serialize(description ?? string.Empty));
            sb.Append(",\"type\":");
            sb.Append(JsonSerializer.Serialize(string.IsNullOrWhiteSpace(type) ? "string" : type));
            if (!string.IsNullOrWhiteSpace(defaultValueJson))
            {
                sb.Append(",\"default\":");
                sb.Append(defaultValueJson);
            }
            sb.Append('}');
            return sb.ToString();
        }
    }
}
