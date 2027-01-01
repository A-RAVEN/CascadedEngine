using System;
using System.Collections.Generic;
using System.Runtime.CompilerServices;
using System.Text;
using System.Text.Json;
using System.Threading;

namespace Scripting.Managed.Commands;

/// <summary>
/// CLI-01 只读命令 <c>anim.inspect</c>（ANIM-03 D7 / US4）：
/// - 仅依赖 <see cref="AnimDebugRegistry"/> 纯数据快照契约（零 Cascaded.Animation 引用，守住 PKG-03 反向依赖红线）；
/// - <c>format=json</c>：返回结构化拓扑 + 实时运行态 JSON 对象；
/// - <c>format=mermaid</c>：通过 <see cref="EngineCommandResult.SuccessObject(object)"/> 返回合法 JSON 字符串
///   （解码后为标准 Mermaid <c>stateDiagram-v2</c> 文本，兼容 CommandPipeServer 严格 JSON 解析契约）。
/// </summary>
public static class AnimInspectCommand
{
    public const string CommandName = "anim.inspect";
    public const string MermaidHeader = "stateDiagram-v2";

    private const string OwnerTag = "anim.inspect";
    private static readonly JsonSerializerOptions s_camelCase = new()
    {
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
    };
    private static int s_registered;

    /// <summary>幂等注册 <c>anim.inspect</c>（ReadOnly 标志；ownerTag 固定，不受游戏脚本版本切换影响）。</summary>
    public static bool Register()
    {
        if (Interlocked.CompareExchange(ref s_registered, 1, 0) != 0)
            return true;
        ulong handle = EngineCommands.Register(
            CommandName,
            "Inspect animation state machine topology and live telemetry (format=json|mermaid, optional entityId).",
            Execute,
            EngineCommandFlags.ReadOnly,
            new[]
            {
                new EngineCommandParam
                {
                    Name = "entityId",
                    Type = "string",
                    Required = false,
                    Description = "Target animation runtime entity id (optional when a single runtime is registered).",
                },
                new EngineCommandParam
                {
                    Name = "format",
                    Type = "string",
                    Required = false,
                    DefaultJson = "\"json\"",
                    Description = "Output format: json (default) or mermaid.",
                },
            },
            OwnerTag);
        if (handle == 0)
        {
            Interlocked.Exchange(ref s_registered, 0);
            return false;
        }
        return true;
    }

    internal static EngineCommandResult Execute(JsonElement args)
    {
        string entityId = string.Empty;
        string format = "json";
        if (args.ValueKind == JsonValueKind.Object)
        {
            if (args.TryGetProperty("entityId", out JsonElement entityEl) && entityEl.ValueKind != JsonValueKind.Null)
            {
                if (entityEl.ValueKind != JsonValueKind.String)
                    return EngineCommandResult.Error("E_CMD_INVALID_ARGS", "Parameter 'entityId' must be string");
                entityId = entityEl.GetString() ?? string.Empty;
            }
            if (args.TryGetProperty("format", out JsonElement formatEl) && formatEl.ValueKind != JsonValueKind.Null)
            {
                if (formatEl.ValueKind != JsonValueKind.String)
                    return EngineCommandResult.Error("E_CMD_INVALID_ARGS", "Parameter 'format' must be string");
                format = (formatEl.GetString() ?? "json").Trim().ToLowerInvariant();
            }
        }
        if (format.Length == 0) format = "json";
        if (format != "json" && format != "mermaid")
            return EngineCommandResult.Error("E_CMD_INVALID_ARGS", "Parameter 'format' must be 'json' or 'mermaid'");

        if (!string.IsNullOrEmpty(entityId))
        {
            if (!AnimDebugRegistry.TryGetSnapshot(entityId, out AnimDebugSnapshot snapshot))
                return EngineCommandResult.Error("E_ANIM_ENTITY_NOT_FOUND",
                    "Animation runtime entity not found: " + entityId);
            return format == "mermaid"
                ? EngineCommandResult.SuccessObject(BuildMermaidText(snapshot))
                : EngineCommandResult.Success(JsonSerializer.Serialize(snapshot, s_camelCase));
        }

        AnimDebugSnapshot[] all = AnimDebugRegistry.GetAllSnapshots();
        if (format == "mermaid")
        {
            string text;
            if (all.Length == 0) text = MermaidHeader;
            else if (all.Length == 1) text = BuildMermaidText(all[0]);
            else text = BuildMermaidComposite(all);
            return EngineCommandResult.SuccessObject(text);
        }
        if (all.Length == 1)
            return EngineCommandResult.Success(JsonSerializer.Serialize(all[0], s_camelCase));
        return EngineCommandResult.Success(JsonSerializer.Serialize(new { count = all.Length, entities = all }, s_camelCase));
    }

    /// <summary>把单个实体的只读快照渲染为标准 Mermaid stateDiagram-v2 文本。</summary>
    public static string BuildMermaidText(AnimDebugSnapshot snapshot)
    {
        var sb = new StringBuilder(256);
        sb.Append(MermaidHeader);
        sb.Append('\n');
        if (snapshot == null) return sb.ToString();
        AppendMermaidBody(sb, snapshot, "    ", string.Empty);
        return sb.ToString();
    }

    private static string BuildMermaidComposite(AnimDebugSnapshot[] snapshots)
    {
        var sb = new StringBuilder(256);
        sb.Append(MermaidHeader);
        sb.Append('\n');
        for (int i = 0; i < snapshots.Length; ++i)
        {
            var s = snapshots[i];
            string id = SanitizeId($"entity_{i}_" + s.EntityId);
            string prefix = $"e{i}_";
            sb.Append("    state \"").Append(EscapeLabel(string.IsNullOrEmpty(s.EntityId) ? "entity" : s.EntityId))
              .Append("\" as ").Append(id).Append(" {\n");
            AppendMermaidBody(sb, s, "        ", prefix);
            sb.Append("    }\n");
        }
        return sb.ToString();
    }

    private static void AppendMermaidBody(StringBuilder sb, AnimDebugSnapshot snapshot, string indent, string idPrefix)
    {
        var nodes = snapshot.Nodes ?? new List<AnimDebugNode>();
        var edges = snapshot.Edges ?? new List<AnimDebugEdge>();
        string anyId = string.IsNullOrEmpty(idPrefix) ? "AnyState" : idPrefix + "AnyState";

        bool anyEdge = false;
        for (int i = 0; i < edges.Count; ++i)
        {
            if (string.Equals(edges[i].Kind, "any", StringComparison.Ordinal) ||
                string.Equals(edges[i].From, "*", StringComparison.Ordinal))
            {
                anyEdge = true;
                break;
            }
        }

        for (int i = 0; i < nodes.Count; ++i)
        {
            var node = nodes[i];
            string id = QualifyId(idPrefix, node.Key);
            string label = string.IsNullOrEmpty(node.Name) ? node.Key : node.Name;
            sb.Append(indent).Append("state \"").Append(EscapeLabel(label)).Append("\" as ").Append(id).Append('\n');
        }
        if (anyEdge)
            sb.Append(indent).Append("state \"Any\" as ").Append(anyId).Append('\n');

        if (!string.IsNullOrEmpty(snapshot.InitialState))
        {
            sb.Append(indent).Append("[*] --> ").Append(QualifyId(idPrefix, snapshot.InitialState)).Append('\n');
        }

        for (int i = 0; i < edges.Count; ++i)
        {
            var edge = edges[i];
            if (edge == null) continue;
            bool isAny = string.Equals(edge.Kind, "any", StringComparison.Ordinal) ||
                         string.Equals(edge.From, "*", StringComparison.Ordinal);
            string from = isAny ? anyId : QualifyId(idPrefix, edge.From);
            string to = QualifyId(idPrefix, edge.To);
            sb.Append(indent).Append(from).Append(" --> ").Append(to);
            string label = edge.Condition ?? string.Empty;
            if (isAny && label.Length == 0) label = "any";
            if (label.Length > 0)
                sb.Append(" : ").Append(EscapeLabel(label));
            sb.Append('\n');
        }
    }

    private static string QualifyId(string idPrefix, string raw)
    {
        string baseId = SanitizeId(raw);
        return string.IsNullOrEmpty(idPrefix) ? baseId : idPrefix + baseId;
    }

    private static string SanitizeId(string raw)
    {
        if (string.IsNullOrEmpty(raw)) return "S_";
        var sb = new StringBuilder(raw.Length + 2);
        for (int i = 0; i < raw.Length; ++i)
        {
            char c = raw[i];
            bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
            sb.Append(ok ? c : '_');
        }
        if (sb.Length == 0) return "S_";
        char first = sb[0];
        if (first >= '0' && first <= '9') sb.Insert(0, 'S');
        string result = sb.ToString();
        if (string.Equals(result, "AnyState", StringComparison.Ordinal)) result = "AnyState_";
        if (string.Equals(result, "stateDiagram_v2", StringComparison.Ordinal)) result = "S_" + result;
        return result;
    }

    private static string EscapeLabel(string text)
    {
        if (string.IsNullOrEmpty(text)) return string.Empty;
        var sb = new StringBuilder(text.Length);
        for (int i = 0; i < text.Length; ++i)
        {
            char c = text[i];
            switch (c)
            {
                case '\r':
                case '\n':
                case '\t':
                    sb.Append(' ');
                    break;
                case '"':
                    sb.Append('\'');
                    break;
                default:
                    sb.Append(c);
                    break;
            }
        }
        return sb.ToString().Trim();
    }
}
