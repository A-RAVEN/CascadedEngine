// editor-window-panel 任务 1.4：协议 v1 的 C# 侧（唯一事实源是 Editor/PROTOCOL.md）。
//
// 分工：**监听线程只做形状校验**（JSON 能否解析、type 是否认识、requestId/command/objectId 是否齐、
// args 形状是否符合 PROTOCOL.md 的字段类型），校验通过才入队；语义校验（宽高必须 > 0、对象是否存在）
// 在主线程执行命令时做。形状错误直接回 E_BAD_MESSAGE，**不入引擎队列**（D4）。
//
// 这里只用 BCL 的 System.Text.Json（D3：零 NuGet 服务依赖）。
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;
using System.Text.Json;

namespace Scripting.Managed.Editor
{
    internal enum EditorInboundKind
    {
        Hello = 1,
        Command = 2,
        // editor-web-render-spike 2.2 / 2.3：渲染原型通道的三类消息（PROTOCOL.md §7）。
        // 只有 CASCADED_EDITOR_SPIKE=web-render 门控开启时才被识别；关着时按未知类型回 E_BAD_MESSAGE。
        SpikeHello = 3,
        SpikeFrame = 4,
        SpikeReport = 5,
    }

    /// <summary>一个采样点的 RGBA（原生帧与网页回传共用同一形状）。</summary>
    internal sealed class SpikeSampleValue
    {
        internal string Name = string.Empty;
        internal int R;
        internal int G;
        internal int B;
        internal int A;
    }

    /// <summary>`spike-frame`：C++ 原生读回的一帧（PROTOCOL.md 7.2）。</summary>
    internal sealed class SpikeFramePayload
    {
        internal int Frame;
        internal int Width;
        internal int Height;
        internal string Path = string.Empty;
        internal string Hash = string.Empty;
        internal string Pixels = string.Empty;
        internal List<SpikeSampleValue> Samples = new List<SpikeSampleValue>();
        /// <summary>原始 JSON 文本（服务端原样转发给原型页，不重新序列化）。</summary>
        internal string RawJson = string.Empty;
    }

    /// <summary>`spike-report`：原型页从 canvas 自读回的对账数据（PROTOCOL.md 7.3）。</summary>
    internal sealed class SpikeReportPayload
    {
        internal int Frame;
        internal int Width;
        internal int Height;
        internal int CanvasWidth;
        internal int CanvasHeight;
        internal double RectWidth;
        internal double RectHeight;
        internal string Display = string.Empty;
        internal string Visibility = string.Empty;
        internal string Hash = string.Empty;
        internal string HashAlgorithm = string.Empty;
        internal int Webgpu;
        internal List<SpikeSampleValue> Samples = new List<SpikeSampleValue>();
    }

    /// <summary>一条已通过形状校验的命令（字段含义见 PROTOCOL.md 第 2.3 节）。</summary>
    internal sealed class EditorCommand
    {
        internal int RequestId;
        internal string Name = string.Empty;
        internal int ObjectId;
        internal string Title = string.Empty;
        internal int Width;
        internal int Height;
        /// <summary>`asset-details` 请求的条目路径与种类（PROTOCOL.md 2.7）。</summary>
        internal string DetailPath = string.Empty;
        internal string SceneAction;
        internal string AssetAction, Generation, TypeId, Directory, LeafName, NewName, Gesture, Ticket;
        /// <summary>`anim-inspect`（ANIM-03 US4）可选实体 id 与输出格式（json / mermaid，默认 json）。</summary>
        internal string AnimEntityId = string.Empty;
        internal string AnimFormat = "json";
        /// <summary>`set-cef-mode`（RENDER-02 D3）目标面板模式：assets / anim-graph。</summary>
        internal string CefMode = string.Empty;
        internal bool Force;
        internal int Sequence;
        internal readonly List<string> Paths = new();
        internal int SceneGeneration;
        internal string DetailKind = string.Empty;
        // ---- editor-agent-control（PROTOCOL.md 2.8）：agent 三命令的 args 扩展字段 ----
        /// <summary>`ui-screenshot` 的 target（`window` / `panel:<窗口名>`）；`ui-action` 的页签目标窗口名。</summary>
        internal string Target = string.Empty;
        /// <summary>`ui-action` 的页面求值表达式（page-eval）；与 Target 二选一。</summary>
        internal string Expression = string.Empty;
        /// <summary>仅测试用的红态构造字段（wrong-src / no-inject / stale-query）。</summary>
        internal string Selftest = string.Empty;
    }

    /// <summary>入队项：hello 或 command。客户端引用只用来把结果写回该客户端的发送队列。</summary>
    internal sealed class EditorInbound
    {
        internal EditorInboundKind Kind;
        internal EditorClient Client;
        internal int ProtocolVersion;
        internal EditorCommand Command;
        internal SpikeFramePayload Frame;
        internal SpikeReportPayload Report;
        internal int Webgpu;
    }

    /// <summary>对象快照（PROTOCOL.md 2.4 的 object 记录）：值全部来自主线程对真实窗口的读回。</summary>
    internal sealed class EditorObjectSnapshot
    {
        internal int Id;
        internal string Title = string.Empty;
        internal int Width;
        internal int Height;

        internal Dictionary<string, object> ToJson()
        {
            return new Dictionary<string, object>
            {
                ["id"] = Id,
                ["title"] = Title,
                ["width"] = Width,
                ["height"] = Height,
            };
        }
    }

    internal static class EditorProtocol
    {
        internal const int Version = 1;
        internal const string ErrorProtocolVersion = "E_PROTOCOL_VERSION";
        internal const string ErrorUnknownObject = "E_UNKNOWN_OBJECT";
        internal const string ErrorObjectInvalidated = "E_OBJECT_INVALIDATED";
        internal const string ErrorInvalidArg = "E_INVALID_ARG";
        internal const string ErrorUndoEmpty = "E_UNDO_EMPTY";
        internal const string ErrorBadMessage = "E_BAD_MESSAGE";
        // editor-asset-browser 1.3：资产根不可用（门面未绑 / 根空串 / 目录不存在 / 枚举 IO 错误 /
        // 门面底层抛错）。不用 E_INVALID_ARG 兜底：那个码的触发定义是 set-* 的参数非法（PROTOCOL.md 第 3 节）。
        internal const string ErrorAssetRoot = "E_ASSET_ROOT";
        // asset-browser-v2 1.1：详情请求无法回答（路径非法/不存在/内容根不可用/没有提供者能回答）。
        internal const string ErrorAssetAuthoring = "E_ASSET_AUTHORING";
        internal const string ErrorSceneEdit = "E_SCENE_EDIT";
        internal const string ErrorAssetDetails = "E_ASSET_DETAILS";
        // editor-agent-control 1.1（PROTOCOL.md 2.8 / 第 3 节）：agent 门控关（或 C++ agent 侧未就绪 /
        // 应答超时）；ui-screenshot 时目标窗口最小化（捕获 pass 无内容，不回空图或旧图）。
        internal const string ErrorAgentDisabled = "E_AGENT_DISABLED";
        internal const string ErrorAgentMinimized = "E_AGENT_MINIMIZED";

        // ---- agent 三命令（PROTOCOL.md 2.8）----
        internal const string AgentGateVariable = "CASCADED_EDITOR_AGENT";
        internal const string AgentTargetWindow = "window";
        internal const string AgentTargetPanelPrefix = "panel:";
        internal const string AgentActionSelectTab = "select-tab";
        internal const string AgentActionPageEval = "page-eval";
        internal const string AgentSelftestWrongSrc = "wrong-src";
        internal const string AgentSelftestNoInject = "no-inject";
        internal const string AgentSelftestStaleQuery = "stale-query";

        /// <summary>
        /// agent 门控是否开启（`CASCADED_EDITOR_AGENT` 非空且不是 "0"）。由 EditorService 在启动时读环境变量、
        /// 每条 agent 命令执行时现读一次（测试要在同一进程里开关门控，不能缓存）。
        /// </summary>
        internal static bool AgentGateEnabled()
        {
            string value = Environment.GetEnvironmentVariable(AgentGateVariable);
            return !string.IsNullOrEmpty(value) && value != "0";
        }

        // ---- 资产条目种类（editor-code-source-display 5.1；PROTOCOL.md 2.6 与 protocol.ts 三处镜像）----
        // 条目只有 path + kind 两个字段（2026-11-25 用户裁定）：种类由扩展名映射（AssetDisplayProviders.KindOf），
        // 标记类型由显示提供者产出。unified-content-resource-model D6：所有条目 path 一律相对**内容根**
        // CAResources（source-omitted 的 path 是取回目录，相对工程根）—— 单基准，前端不再按 kind 区分。
        internal const string AssetKindShaderSource = "shader-source";
        internal const string AssetKindCSharpSource = "csharp-source";
        internal const string AssetKindShaderSourceMissing = "shader-source-missing";
        internal const string AssetKindSourceOmitted = "source-omitted";
        // asset-browser-v2 1.1：shLib 编译模块的虚拟条目种类（path = 库文件名 + "/" + 相对内容根源路径，
        // 仅树分组与 asset-details 查询键，不对应磁盘文件）。
        internal const string AssetKindShaderModule = "shader-module";
        // ASSET-06：稀疏无源工程中导入产物的只读投影种类（与 PROTOCOL.md 2.6 / EditorWeb/src/protocol.ts 逐字一致）。
        internal const string AssetKindTextureArtifact = "texture-artifact";
        internal const string AssetKindMeshArtifact = "mesh-artifact";
        internal const string AssetKindAudioArtifact = "audio-artifact";
        internal const string AssetKindSkeletonArtifact = "skeleton-artifact";
        internal const string AssetKindAnimationArtifact = "animation-artifact";
        internal const string AssetKindArtifactReadonly = "artifact-readonly";

        // asset-browser-v2 1.1：握手测试门控字段与取值（PROTOCOL.md §5，仅测试用，生产前端忽略）。
        // 前端从资产页 URL 查询参数读；后端只镜像字段名/取值，不参与路由（详情按 kind 找提供者）。
        internal const string AssetV2HandshakeField = "assetV2";
        internal const string AssetV2OffSelection = "off-selection";
        internal const string AssetV2OffFilter = "off-filter";
        internal const string AssetV2OffModules = "off-modules";

        private static readonly HashSet<string> s_knownCommands = new HashSet<string>
        {
            "get-object", "list-objects", "set-title", "set-size", "undo", "list-assets", "asset-details", "scene-asset-action", "asset-authoring",
            // editor-agent-control：命令集 7 → 10（PROTOCOL.md 2.3 / 2.8）。
            "ui-screenshot", "ui-action", "ui-query",
            // ANIM-03 US4：只读动画拓扑/运行态审视（非对象作用域命令）。
            "anim-inspect",
            // RENDER-02 D3：单实例 CEF 面板在 assets / anim-graph 间受控切换（非对象作用域命令）。
            "set-cef-mode",
        };

        /// <summary>
        /// 渲染原型通道是否开启（由 EditorService 在服务启动时按 CASCADED_EDITOR_SPIKE=web-render 设置）。
        /// 关着时 `spike-hello` / `spike-frame` / `spike-report` 都按未知消息类型处理（E_BAD_MESSAGE），
        /// 既有面板客户端的可见行为不变。
        /// </summary>
        internal static bool SpikeMessagesEnabled;

        private static bool IsObjectScoped(string command)
        {
            return command == "get-object" || command == "set-title" || command == "set-size" || command == "undo";
        }

        /// <summary>
        /// 形状校验。成功返回 true 并填 inbound；失败返回 false 并给出协议错误码与消息
        ///（requestId 尽量回填：能解析到就回填，解析不到为 0 —— PROTOCOL.md 第 3 节的约定）。
        /// </summary>
        internal static bool TryParse(string json, out EditorInbound inbound, out int requestId,
            out string errorCode, out string errorMessage)
        {
            inbound = null;
            requestId = 0;
            errorCode = string.Empty;
            errorMessage = string.Empty;
            if (string.IsNullOrWhiteSpace(json))
            {
                errorCode = ErrorBadMessage;
                errorMessage = "空消息不是 JSON 对象";
                return false;
            }
            JsonDocument document;
            try
            {
                document = JsonDocument.Parse(json);
            }
            catch (JsonException ex)
            {
                errorCode = ErrorBadMessage;
                errorMessage = "JSON 解析失败：" + ex.Message;
                return false;
            }
            using (document)
            {
                JsonElement root = document.RootElement;
                if (root.ValueKind != JsonValueKind.Object)
                {
                    errorCode = ErrorBadMessage;
                    errorMessage = "消息必须是 JSON 对象";
                    return false;
                }
                if (!root.TryGetProperty("type", out JsonElement typeElement) ||
                    typeElement.ValueKind != JsonValueKind.String)
                {
                    errorCode = ErrorBadMessage;
                    errorMessage = "缺少字符串字段 type";
                    return false;
                }
                string type = typeElement.GetString() ?? string.Empty;
                if (type == "hello")
                {
                    int version = 0;
                    if (root.TryGetProperty("protocolVersion", out JsonElement versionElement))
                    {
                        if (versionElement.ValueKind != JsonValueKind.Number ||
                            !versionElement.TryGetInt32(out version))
                        {
                            errorCode = ErrorBadMessage;
                            errorMessage = "protocolVersion 必须是整数";
                            return false;
                        }
                    }
                    inbound = new EditorInbound { Kind = EditorInboundKind.Hello, ProtocolVersion = version };
                    return true;
                }
                if (type == "command")
                {
                    return TryParseCommand(root, out inbound, out requestId, out errorCode, out errorMessage);
                }
                // 渲染原型通道（PROTOCOL.md §7）：门控关着时走下面的"未知消息类型"，与既有行为一致。
                if (SpikeMessagesEnabled && type == "spike-hello")
                {
                    return TryParseSpikeHello(root, out inbound, out errorCode, out errorMessage);
                }
                if (SpikeMessagesEnabled && type == "spike-frame")
                {
                    return TryParseSpikeFrame(json, root, out inbound, out errorCode, out errorMessage);
                }
                if (SpikeMessagesEnabled && type == "spike-report")
                {
                    return TryParseSpikeReport(root, out inbound, out errorCode, out errorMessage);
                }
                errorCode = ErrorBadMessage;
                errorMessage = "未知消息类型：" + type;
                return false;
            }
        }

        // ---- 渲染原型通道（editor-web-render-spike 2.3；形状见 PROTOCOL.md §7）----

        private static bool TryParseSpikeHello(JsonElement root, out EditorInbound inbound, out string errorCode,
            out string errorMessage)
        {
            inbound = null;
            errorCode = ErrorBadMessage;
            errorMessage = string.Empty;
            int webgpu = 0;
            if (root.TryGetProperty("webgpu", out JsonElement gpuElement) &&
                (gpuElement.ValueKind != JsonValueKind.Number || !gpuElement.TryGetInt32(out webgpu)))
            {
                errorMessage = "spike-hello 的 webgpu 必须是整数";
                return false;
            }
            inbound = new EditorInbound { Kind = EditorInboundKind.SpikeHello, Webgpu = webgpu };
            errorCode = string.Empty;
            return true;
        }

        private static bool TryParseSpikeSamples(JsonElement root, List<SpikeSampleValue> samples,
            out string errorMessage)
        {
            errorMessage = string.Empty;
            if (!root.TryGetProperty("samples", out JsonElement samplesElement) ||
                samplesElement.ValueKind != JsonValueKind.Array)
            {
                errorMessage = "缺少 samples 数组";
                return false;
            }
            foreach (JsonElement item in samplesElement.EnumerateArray())
            {
                if (item.ValueKind != JsonValueKind.Object)
                {
                    errorMessage = "samples 的元素必须是对象";
                    return false;
                }
                if (!item.TryGetProperty("name", out JsonElement nameElement) ||
                    nameElement.ValueKind != JsonValueKind.String)
                {
                    errorMessage = "采样点缺少字符串 name";
                    return false;
                }
                var sample = new SpikeSampleValue { Name = nameElement.GetString() ?? string.Empty };
                if (!TryReadChannel(item, "r", out sample.R) || !TryReadChannel(item, "g", out sample.G) ||
                    !TryReadChannel(item, "b", out sample.B) || !TryReadChannel(item, "a", out sample.A))
                {
                    errorMessage = "采样点 " + sample.Name + " 的 r/g/b/a 必须是 0..255 的整数";
                    return false;
                }
                if (sample.Name.Length == 0)
                {
                    errorMessage = "采样点的 name 不能为空";
                    return false;
                }
                samples.Add(sample);
            }
            if (samples.Count == 0)
            {
                errorMessage = "samples 不能是空数组";
                return false;
            }
            return true;
        }

        private static bool TryReadChannel(JsonElement element, string name, out int value)
        {
            value = 0;
            if (!element.TryGetProperty(name, out JsonElement channel) ||
                channel.ValueKind != JsonValueKind.Number || !channel.TryGetInt32(out value))
            {
                return false;
            }
            return value >= 0 && value <= 255;
        }

        private static bool TryParseSpikeFrame(string json, JsonElement root, out EditorInbound inbound,
            out string errorCode, out string errorMessage)
        {
            inbound = null;
            errorCode = ErrorBadMessage;
            errorMessage = string.Empty;
            var frame = new SpikeFramePayload { RawJson = json };
            if (!root.TryGetProperty("frame", out JsonElement frameElement) ||
                frameElement.ValueKind != JsonValueKind.Number || !frameElement.TryGetInt32(out frame.Frame) ||
                frame.Frame < 1)
            {
                errorMessage = "spike-frame 缺少 ≥1 的整数 frame";
                return false;
            }
            if (!root.TryGetProperty("width", out JsonElement widthElement) ||
                widthElement.ValueKind != JsonValueKind.Number || !widthElement.TryGetInt32(out frame.Width) ||
                !root.TryGetProperty("height", out JsonElement heightElement) ||
                heightElement.ValueKind != JsonValueKind.Number || !heightElement.TryGetInt32(out frame.Height))
            {
                errorMessage = "spike-frame 缺少整数 width / height";
                return false;
            }
            if (frame.Width != SpikeChannel.TextureSize || frame.Height != SpikeChannel.TextureSize)
            {
                errorMessage = "spike-frame 的尺寸必须是 " + SpikeChannel.TextureSize + "×" +
                               SpikeChannel.TextureSize + "（本批写死）：" + frame.Width + "×" + frame.Height;
                return false;
            }
            if (!root.TryGetProperty("path", out JsonElement pathElement) ||
                pathElement.ValueKind != JsonValueKind.String)
            {
                errorMessage = "spike-frame 缺少字符串 path";
                return false;
            }
            frame.Path = pathElement.GetString() ?? string.Empty;
            if (!root.TryGetProperty("hash", out JsonElement hashElement) ||
                hashElement.ValueKind != JsonValueKind.String)
            {
                errorMessage = "spike-frame 缺少字符串 hash";
                return false;
            }
            frame.Hash = hashElement.GetString() ?? string.Empty;
            if (!IsHex8(frame.Hash))
            {
                errorMessage = "spike-frame 的 hash 必须是 8 位十六进制：" + frame.Hash;
                return false;
            }
            if (!root.TryGetProperty("pixels", out JsonElement pixelsElement) ||
                pixelsElement.ValueKind != JsonValueKind.String)
            {
                errorMessage = "spike-frame 缺少字符串 pixels";
                return false;
            }
            frame.Pixels = pixelsElement.GetString() ?? string.Empty;
            // 256×256×4 = 262144 字节 → 标准 base64 定长 349528 字符；长度不符说明帧被截断或编码方式不对，
            // 在形状校验就拦下（否则页面解码失败只会表现成"没回传"，红态原因会指向错误的机制）。
            const int expectedBase64Length = 349528;
            if (frame.Pixels.Length != expectedBase64Length)
            {
                errorMessage = "spike-frame 的 pixels 长度不符：期望 " + expectedBase64Length + " 字符（262144 字节的 base64），实际 " +
                               frame.Pixels.Length;
                return false;
            }
            if (!TryParseSpikeSamples(root, frame.Samples, out errorMessage))
            {
                return false;
            }
            inbound = new EditorInbound { Kind = EditorInboundKind.SpikeFrame, Frame = frame };
            errorCode = string.Empty;
            return true;
        }

        private static bool TryParseSpikeReport(JsonElement root, out EditorInbound inbound, out string errorCode,
            out string errorMessage)
        {
            inbound = null;
            errorCode = ErrorBadMessage;
            errorMessage = string.Empty;
            var report = new SpikeReportPayload();
            if (!root.TryGetProperty("frame", out JsonElement frameElement) ||
                frameElement.ValueKind != JsonValueKind.Number || !frameElement.TryGetInt32(out report.Frame))
            {
                errorMessage = "spike-report 缺少整数 frame";
                return false;
            }
            if (!ReadIntField(root, "width", out report.Width) || !ReadIntField(root, "height", out report.Height))
            {
                errorMessage = "spike-report 缺少整数 width / height";
                return false;
            }
            if (!ReadIntField(root, "canvasWidth", out report.CanvasWidth) ||
                !ReadIntField(root, "canvasHeight", out report.CanvasHeight))
            {
                errorMessage = "spike-report 缺少整数 canvasWidth / canvasHeight";
                return false;
            }
            if (!ReadDoubleField(root, "rectWidth", out report.RectWidth) ||
                !ReadDoubleField(root, "rectHeight", out report.RectHeight))
            {
                errorMessage = "spike-report 缺少数字 rectWidth / rectHeight";
                return false;
            }
            if (!ReadStringField(root, "display", out report.Display) ||
                !ReadStringField(root, "visibility", out report.Visibility))
            {
                errorMessage = "spike-report 缺少字符串 display / visibility";
                return false;
            }
            if (!ReadStringField(root, "hash", out report.Hash) ||
                !ReadStringField(root, "hashAlgorithm", out report.HashAlgorithm))
            {
                errorMessage = "spike-report 缺少字符串 hash / hashAlgorithm";
                return false;
            }
            if (root.TryGetProperty("webgpu", out JsonElement gpuElement) &&
                gpuElement.ValueKind == JsonValueKind.Number && !gpuElement.TryGetInt32(out report.Webgpu))
            {
                report.Webgpu = 0;
            }
            if (!TryParseSpikeSamples(root, report.Samples, out errorMessage))
            {
                return false;
            }
            inbound = new EditorInbound { Kind = EditorInboundKind.SpikeReport, Report = report };
            errorCode = string.Empty;
            return true;
        }

        private static bool ReadIntField(JsonElement root, string name, out int value)
        {
            value = 0;
            return root.TryGetProperty(name, out JsonElement element) && element.ValueKind == JsonValueKind.Number &&
                   element.TryGetInt32(out value);
        }

        private static bool ReadDoubleField(JsonElement root, string name, out double value)
        {
            value = 0.0;
            return root.TryGetProperty(name, out JsonElement element) && element.ValueKind == JsonValueKind.Number &&
                   element.TryGetDouble(out value);
        }

        private static bool ReadStringField(JsonElement root, string name, out string value)
        {
            value = string.Empty;
            if (!root.TryGetProperty(name, out JsonElement element) || element.ValueKind != JsonValueKind.String)
            {
                return false;
            }
            value = element.GetString() ?? string.Empty;
            return true;
        }

        private static bool IsHex8(string text)
        {
            if (text.Length != 8)
            {
                return false;
            }
            foreach (char character in text)
            {
                bool hex = (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f') ||
                           (character >= 'A' && character <= 'F');
                if (!hex)
                {
                    return false;
                }
            }
            return true;
        }

        private static bool TryParseCommand(JsonElement root, out EditorInbound inbound, out int requestId,
            out string errorCode, out string errorMessage)
        {
            inbound = null;
            requestId = 0;
            errorCode = ErrorBadMessage;
            errorMessage = string.Empty;

            if (!root.TryGetProperty("requestId", out JsonElement requestElement) ||
                requestElement.ValueKind != JsonValueKind.Number ||
                !requestElement.TryGetInt32(out requestId))
            {
                errorMessage = "命令缺少整数 requestId";
                return false;
            }
            if (!root.TryGetProperty("command", out JsonElement commandElement) ||
                commandElement.ValueKind != JsonValueKind.String)
            {
                errorMessage = "命令缺少字符串 command";
                return false;
            }
            string command = commandElement.GetString() ?? string.Empty;
            if (!s_knownCommands.Contains(command))
            {
                errorMessage = "未知命令：" + command;
                return false;
            }

            var parsed = new EditorCommand { RequestId = requestId, Name = command };
            if (IsObjectScoped(command))
            {
                if (!root.TryGetProperty("objectId", out JsonElement objectElement) ||
                    objectElement.ValueKind != JsonValueKind.Number ||
                    !objectElement.TryGetInt32(out parsed.ObjectId))
                {
                    errorMessage = "命令 " + command + " 缺少整数 objectId";
                    return false;
                }
            }
            else if (root.TryGetProperty("objectId", out JsonElement ignoredObject) &&
                     ignoredObject.ValueKind == JsonValueKind.Number)
            {
                // list-objects / list-assets 不使用 objectId；给了数字就当 0（文档写明"给了也被忽略"）。
                parsed.ObjectId = 0;
            }

            if (root.TryGetProperty("args", out JsonElement argsElement))
            {
                if (argsElement.ValueKind != JsonValueKind.Object)
                {
                    errorMessage = "args 必须是 JSON 对象";
                    return false;
                }
                if (command == "set-title")
                {
                    // 形状错误与非法参数分开：args 不是对象 = 形状错（E_BAD_MESSAGE）；
                    // title 缺失/不是字符串 = 非法参数（E_INVALID_ARG，PROTOCOL.md 第 3 节）。
                    if (!argsElement.TryGetProperty("title", out JsonElement titleElement) ||
                        titleElement.ValueKind != JsonValueKind.String)
                    {
                        errorCode = ErrorInvalidArg;
                        errorMessage = "set-title 的 args.title 必须是字符串";
                        return false;
                    }
                    parsed.Title = titleElement.GetString() ?? string.Empty;
                }
                else if (command == "set-size")
                {
                    if (!argsElement.TryGetProperty("width", out JsonElement widthElement) ||
                        widthElement.ValueKind != JsonValueKind.Number ||
                        !widthElement.TryGetInt32(out parsed.Width) ||
                        !argsElement.TryGetProperty("height", out JsonElement heightElement) ||
                        heightElement.ValueKind != JsonValueKind.Number ||
                        !heightElement.TryGetInt32(out parsed.Height))
                    {
                        errorCode = ErrorInvalidArg;
                        errorMessage = "set-size 的 args.width / args.height 必须是整数";
                        return false;
                    }
                }
                else if (command == "asset-authoring")
                {
                    string Text(string key) => argsElement.TryGetProperty(key, out var field) &&
                        field.ValueKind == JsonValueKind.String ? field.GetString() : null;
                    parsed.AssetAction = Text("action");
                    parsed.Generation = Text("generation");
                    parsed.TypeId = Text("typeId");
                    parsed.Directory = Text("directory");
                    parsed.LeafName = Text("name");
                    parsed.NewName = Text("newName");
                    parsed.DetailPath = Text("path");
                    parsed.Gesture = Text("gesture");
                    parsed.Ticket = Text("ticket");
                    bool valid = parsed.AssetAction switch
                    {
                        "catalog" => ReadPaths(argsElement, parsed.Paths),
                        "create" => parsed.Generation != null && parsed.TypeId != null &&
                            parsed.Directory != null && parsed.LeafName != null,
                        "select" => parsed.Generation != null && parsed.DetailPath != null &&
                            argsElement.TryGetProperty("sequence", out var seq) && seq.ValueKind == JsonValueKind.Number &&
                            seq.TryGetInt32(out parsed.Sequence) && parsed.Sequence > 0,
                        "drag" => parsed.DetailPath != null && parsed.Gesture != null,
                        "rename" => !string.IsNullOrEmpty(parsed.DetailPath) && !string.IsNullOrEmpty(parsed.NewName),
                        "move" => !string.IsNullOrEmpty(parsed.DetailPath) && parsed.Directory != null,
                        "delete" => !string.IsNullOrEmpty(parsed.DetailPath),
                        "reveal" => !string.IsNullOrEmpty(parsed.DetailPath),
                        "reimport-artifact" => !string.IsNullOrEmpty(parsed.DetailPath),
                        "sync-artifact" => !string.IsNullOrEmpty(parsed.DetailPath) && ReadOptionalBool(argsElement, "force", out parsed.Force),
                        "extract-subasset" => !string.IsNullOrEmpty(parsed.DetailPath),
                        _ => false
                    };
                    if (!valid)
                    {
                        errorMessage = "asset-authoring 参数错误";
                        return false;
                    }
                }
                else if (command == "scene-asset-action")
                {
                    // PROTOCOL.md 场景资产操作：args.action 为 open / add-mesh / instantiate-scene，args.path 相对 CAResources。
                    if (!argsElement.TryGetProperty("action", out var action) || action.ValueKind != JsonValueKind.String ||
                        !argsElement.TryGetProperty("path", out var path) || path.ValueKind != JsonValueKind.String)
                    {
                        errorCode = ErrorBadMessage;
                        errorMessage = "scene-asset-action 需要字符串 action 与 path";
                        return false;
                    }
                    parsed.SceneAction = action.GetString();
                    parsed.DetailPath = path.GetString();
                    parsed.SceneGeneration = ImGuiEditorShell.DocumentGeneration;
                }
                else if (command == "asset-details")
                {
                    // 形状错误 = E_BAD_MESSAGE（args 缺 path/kind 或不是非空字符串，PROTOCOL.md 2.3 / 3）。
                    if (!argsElement.TryGetProperty("path", out JsonElement pathElement) ||
                        pathElement.ValueKind != JsonValueKind.String ||
                        (parsed.DetailPath = pathElement.GetString() ?? string.Empty).Length == 0 ||
                        !argsElement.TryGetProperty("kind", out JsonElement kindElement) ||
                        kindElement.ValueKind != JsonValueKind.String ||
                        (parsed.DetailKind = kindElement.GetString() ?? string.Empty).Length == 0)
                    {
                        errorCode = ErrorBadMessage;
                        errorMessage = "asset-details 的 args.path / args.kind 必须是非空字符串";
                        return false;
                    }
                }
                else if (command == "ui-screenshot")
                {
                    if (!argsElement.TryGetProperty("target", out JsonElement targetElement) ||
                        targetElement.ValueKind != JsonValueKind.String)
                    {
                        errorCode = ErrorBadMessage;
                        errorMessage = "ui-screenshot 的 args.target 必须是字符串";
                        return false;
                    }
                    parsed.Target = targetElement.GetString() ?? string.Empty;
                    if (parsed.Target != AgentTargetWindow &&
                        !parsed.Target.StartsWith(AgentTargetPanelPrefix, StringComparison.Ordinal))
                    {
                        errorCode = ErrorInvalidArg;
                        errorMessage = "ui-screenshot 的 args.target 只认 window / panel:<窗口名>，实际 " + parsed.Target;
                        return false;
                    }
                    if (parsed.Target == AgentTargetPanelPrefix)
                    {
                        errorCode = ErrorInvalidArg;
                        errorMessage = "ui-screenshot 的 args.target = panel: 后面必须跟窗口名";
                        return false;
                    }
                    if (!TryReadAgentSelftest(argsElement, command, parsed, out errorCode, out errorMessage))
                    {
                        return false;
                    }
                }
                else if (command == "ui-action")
                {
                    string target = string.Empty;
                    string expression = string.Empty;
                    if (argsElement.TryGetProperty("target", out JsonElement targetElement))
                    {
                        if (targetElement.ValueKind != JsonValueKind.String)
                        {
                            errorCode = ErrorBadMessage;
                            errorMessage = "ui-action 的 args.target 必须是字符串";
                            return false;
                        }
                        target = targetElement.GetString() ?? string.Empty;
                    }
                    if (argsElement.TryGetProperty("expression", out JsonElement expressionElement))
                    {
                        if (expressionElement.ValueKind != JsonValueKind.String)
                        {
                            errorCode = ErrorBadMessage;
                            errorMessage = "ui-action 的 args.expression 必须是字符串";
                            return false;
                        }
                        expression = expressionElement.GetString() ?? string.Empty;
                    }
                    // target / expression **二选一**（PROTOCOL.md 2.8）：同给或都不给 = args 形状不符。
                    if ((target.Length == 0) == (expression.Length == 0))
                    {
                        errorCode = ErrorBadMessage;
                        errorMessage = "ui-action 的 args 必须恰好给 target（select-tab）或 expression（page-eval）之一";
                        return false;
                    }
                    parsed.Target = target;
                    parsed.Expression = expression;
                    if (!TryReadAgentSelftest(argsElement, command, parsed, out errorCode, out errorMessage))
                    {
                        return false;
                    }
                }
                else if (command == "ui-query")
                {
                    if (!TryReadAgentSelftest(argsElement, command, parsed, out errorCode, out errorMessage))
                    {
                        return false;
                    }
                }
                else if (command == "anim-inspect")
                {
                    // ANIM-03 US4：只读动画拓扑自省（非对象作用域）；args 可省略。
                    if (argsElement.TryGetProperty("entityId", out JsonElement animEntityEl) &&
                        animEntityEl.ValueKind != JsonValueKind.Null)
                    {
                        if (animEntityEl.ValueKind != JsonValueKind.String)
                        {
                            errorCode = ErrorBadMessage;
                            errorMessage = "anim-inspect 的 args.entityId 必须是字符串";
                            return false;
                        }
                        parsed.AnimEntityId = animEntityEl.GetString() ?? string.Empty;
                    }
                    if (argsElement.TryGetProperty("format", out JsonElement animFormatEl) &&
                        animFormatEl.ValueKind != JsonValueKind.Null)
                    {
                        if (animFormatEl.ValueKind != JsonValueKind.String)
                        {
                            errorCode = ErrorBadMessage;
                            errorMessage = "anim-inspect 的 args.format 必须是字符串";
                            return false;
                        }
                        string fmt = (animFormatEl.GetString() ?? "json").Trim().ToLowerInvariant();
                        if (fmt.Length == 0) fmt = "json";
                        if (fmt != "json" && fmt != "mermaid")
                        {
                            errorCode = ErrorInvalidArg;
                            errorMessage = "anim-inspect 的 args.format 只认 json / mermaid，实际 " + fmt;
                            return false;
                        }
                        parsed.AnimFormat = fmt;
                    }
                }
                else if (command == "set-cef-mode")
                {
                    // RENDER-02 D3：mode 缺失 / 非字符串 / 非法值都是参数错误（E_INVALID_ARG）。
                    if (!argsElement.TryGetProperty("mode", out JsonElement modeEl) ||
                        modeEl.ValueKind != JsonValueKind.String)
                    {
                        errorCode = ErrorInvalidArg;
                        errorMessage = "set-cef-mode 的 args.mode 必须是字符串";
                        return false;
                    }
                    string mode = (modeEl.GetString() ?? string.Empty).Trim().ToLowerInvariant();
                    if (mode != "assets" && mode != "anim-graph")
                    {
                        errorCode = ErrorInvalidArg;
                        errorMessage = "set-cef-mode 的 args.mode 只认 assets / anim-graph，实际 " +
                                       (mode.Length == 0 ? "（空串）" : mode);
                        return false;
                    }
                    parsed.CefMode = mode;
                }
            }
            else if (command == "set-title" || command == "set-size" || command == "asset-details" || command == "scene-asset-action" || command == "asset-authoring" ||
                     command == "ui-screenshot" || command == "ui-action" || command == "set-cef-mode")
            {
                errorCode = ErrorBadMessage;
                errorMessage = "命令 " + command + " 缺少 args 对象";
                return false;
            }

            inbound = new EditorInbound
            {
                Kind = EditorInboundKind.Command,
                Command = parsed,
            };
            errorCode = string.Empty;
            return true;
        }

        /// <summary>
        /// 读仅测试用的红态字段 `args.selftest`（PROTOCOL.md 2.8）：缺省 = 不是红态；给了就必须是该命令认的取值，
        /// 否则 `E_INVALID_ARG`（参数非法，零原生调用）。三个红态各自绑一条命令，不许串用。
        /// </summary>
        private static bool TryReadAgentSelftest(JsonElement args, string command, EditorCommand parsed,
            out string errorCode, out string errorMessage)
        {
            errorCode = string.Empty;
            errorMessage = string.Empty;
            if (!args.TryGetProperty("selftest", out JsonElement selftestElement))
            {
                return true;
            }
            if (selftestElement.ValueKind != JsonValueKind.String)
            {
                errorCode = ErrorBadMessage;
                errorMessage = command + " 的 args.selftest 必须是字符串";
                return false;
            }
            string selftest = selftestElement.GetString() ?? string.Empty;
            bool known;
            if (command == "ui-screenshot")
            {
                known = selftest == AgentSelftestWrongSrc;
            }
            else if (command == "ui-action")
            {
                known = selftest == AgentSelftestNoInject;
            }
            else
            {
                known = selftest == AgentSelftestStaleQuery;
            }
            if (!known)
            {
                errorCode = ErrorInvalidArg;
                errorMessage = command + " 的 args.selftest 只认该命令的红态取值，实际 " +
                               (selftest.Length == 0 ? "（空串）" : selftest);
                return false;
            }
            parsed.Selftest = selftest;
            return true;
        }

        // ---- 出站消息构造（形态见 PROTOCOL.md 第 2 节）----

        private static bool ReadOptionalBool(JsonElement args, string name, out bool value)
        {
            value = false;
            if (!args.TryGetProperty(name, out var prop)) return true;
            if (prop.ValueKind == JsonValueKind.True) { value = true; return true; }
            if (prop.ValueKind == JsonValueKind.False) { value = false; return true; }
            return false;
        }

        private static bool ReadPaths(JsonElement args, List<string> paths)
        {
            if (!args.TryGetProperty("paths", out var list)) return true;
            if (list.ValueKind != JsonValueKind.Array) return false;
            foreach (var path in list.EnumerateArray())
            {
                if (path.ValueKind != JsonValueKind.String) return false;
                paths.Add(path.GetString());
            }
            return true;
        }

        internal static string BuildAuthoringResult(int requestId, object value) =>
            JsonSerializer.Serialize(new { type = "result", requestId, ok = true, value });

        /// <summary>`set-cef-mode` 结果外壳（RENDER-02 D3）：value = { mode }。</summary>
        internal static string BuildSetCefModeResult(int requestId, string mode) =>
            JsonSerializer.Serialize(new Dictionary<string, object>
            {
                ["type"] = "result",
                ["requestId"] = requestId,
                ["ok"] = true,
                ["value"] = new Dictionary<string, object> { ["mode"] = mode ?? string.Empty },
            });

        /// <summary>
        /// `anim-inspect` 结果外壳（ANIM-03 US4）：value 直接内嵌 anim.inspect 返回的原始 JSON
        ///（json 为拓扑+实时态快照对象，mermaid 为解码后即 stateDiagram-v2 的 JSON 字符串）。
        /// </summary>
        internal static string BuildAnimInspectResult(int requestId, bool ok, string resultJson,
            string errorCode, string errorMessage)
        {
            if (!ok)
                return BuildError(requestId, string.IsNullOrEmpty(errorCode) ? "E_CMD_FAILED" : errorCode,
                    errorMessage ?? string.Empty);
            string raw = string.IsNullOrWhiteSpace(resultJson) ? "null" : resultJson;
            try
            {
                using JsonDocument document = JsonDocument.Parse(raw);
                using var stream = new MemoryStream();
                using (var writer = new Utf8JsonWriter(stream))
                {
                    writer.WriteStartObject();
                    writer.WriteString("type", "result");
                    writer.WriteNumber("requestId", requestId);
                    writer.WriteBoolean("ok", true);
                    writer.WritePropertyName("value");
                    document.RootElement.WriteTo(writer);
                    writer.WriteEndObject();
                }
                return Encoding.UTF8.GetString(stream.ToArray());
            }
            catch (JsonException)
            {
                return BuildError(requestId, "E_CMD_FAILED", "anim.inspect returned malformed JSON");
            }
        }

        internal static string BuildWelcome(IEnumerable<EditorObjectSnapshot> objects)
        {
            var list = new List<object>();
            foreach (EditorObjectSnapshot snapshot in objects)
            {
                list.Add(snapshot.ToJson());
            }
            return JsonSerializer.Serialize(new Dictionary<string, object>
            {
                ["type"] = "welcome",
                ["sceneEditing"] = ImGuiEditorShell.Active,
                ["assetAuthoring"] = ImGuiEditorShell.Active,
                ["assetDrag"] = ImGuiEditorShell.EmbeddedAssetPanel,
                ["protocolVersion"] = Version,
                ["objects"] = list,
            });
        }

        internal static string BuildSceneResult(int requestId, string message) =>
            JsonSerializer.Serialize(new { type = "result", requestId, ok = true, value = new { message } });

        internal static string BuildObjectResult(int requestId, EditorObjectSnapshot snapshot)
        {
            return JsonSerializer.Serialize(new Dictionary<string, object>
            {
                ["type"] = "result",
                ["requestId"] = requestId,
                ["ok"] = true,
                ["value"] = new Dictionary<string, object> { ["object"] = snapshot.ToJson() },
            });
        }

        internal static string BuildObjectsResult(int requestId, IEnumerable<EditorObjectSnapshot> objects)
        {
            var list = new List<object>();
            foreach (EditorObjectSnapshot snapshot in objects)
            {
                list.Add(snapshot.ToJson());
            }
            return JsonSerializer.Serialize(new Dictionary<string, object>
            {
                ["type"] = "result",
                ["requestId"] = requestId,
                ["ok"] = true,
                ["value"] = new Dictionary<string, object> { ["objects"] = list },
            });
        }

        internal static string BuildError(int requestId, string code, string message)
        {
            return JsonSerializer.Serialize(new Dictionary<string, object>
            {
                ["type"] = "result",
                ["requestId"] = requestId,
                ["ok"] = false,
                ["error"] = new Dictionary<string, object> { ["code"] = code, ["message"] = message },
            });
        }

        // ---- 资产浏览（editor-asset-browser 1.3；形状见 PROTOCOL.md 2.4 / 2.5 / 2.6）----

        /// <summary>`list-assets` 的成功结果：`value.assets` 为条目数组（空数组 = 合法空态），`value.directories` 为相对子目录列表。</summary>
        internal static string BuildAssetsResult(int requestId, IEnumerable<AssetEntry> assets,
            IEnumerable<string> directories = null)
        {
            var list = new List<object>();
            foreach (AssetEntry entry in assets)
            {
                list.Add(entry.ToJson());
            }
            var value = new Dictionary<string, object> { ["assets"] = list };
            if (directories != null)
            {
                value["directories"] = new List<string>(directories);
            }
            return JsonSerializer.Serialize(new Dictionary<string, object>
            {
                ["type"] = "result",
                ["requestId"] = requestId,
                ["ok"] = true,
                ["value"] = value,
            });
        }

        /// <summary>
        /// `asset-details` 的成功结果：`value` 是详情对象（字段见 PROTOCOL.md 2.7）。详情由显示提供者回答，
        /// 协议层只负责外壳形状。
        /// </summary>
        internal static string BuildAssetDetailsResult(int requestId, AssetDetails details)
        {
            return JsonSerializer.Serialize(new Dictionary<string, object>
            {
                ["type"] = "result",
                ["requestId"] = requestId,
                ["ok"] = true,
                ["value"] = details.ToJson(),
            });
        }

        /// <summary>
        /// `assets-changed` 广播事件：**不带 objectId**（资产变化不是某个对象的变化），`fields` 只有本次
        /// 枚举相对上次快照的增删条数；客户端收到后重发 `list-assets` 重拉条目本体。
        /// </summary>
        internal static string BuildAssetsChangedEvent(int added, int removed)
        {
            return JsonSerializer.Serialize(new Dictionary<string, object>
            {
                ["type"] = "event",
                ["event"] = "assets-changed",
                ["fields"] = new Dictionary<string, object> { ["added"] = added, ["removed"] = removed },
            });
        }

        /// <summary>
        /// `ui-screenshot` 的成功结果（PROTOCOL.md 2.8）：C++ 侧落盘的 PNG **绝对路径**与尺寸。
        /// C# 不碰像素（绑定面没有 Readback），只把 C++ 报回来的三个字段转成 WS 结果。
        /// </summary>
        internal static string BuildScreenshotResult(int requestId, string path, int width, int height)
        {
            return JsonSerializer.Serialize(new Dictionary<string, object>
            {
                ["type"] = "result",
                ["requestId"] = requestId,
                ["ok"] = true,
                ["value"] = new Dictionary<string, object>
                {
                    ["path"] = path,
                    ["width"] = width,
                    ["height"] = height,
                },
            });
        }

        /// <summary>`ui-action` 的 select-tab 成功结果：回切到的窗口名与实际选中的页签名。</summary>
        internal static string BuildSelectTabResult(int requestId, string window, string selected)
        {
            return JsonSerializer.Serialize(new Dictionary<string, object>
            {
                ["type"] = "result",
                ["requestId"] = requestId,
                ["ok"] = true,
                ["value"] = new Dictionary<string, object>
                {
                    ["action"] = AgentActionSelectTab,
                    ["window"] = window,
                    ["selected"] = selected,
                    ["result"] = null,
                },
            });
        }

        /// <summary>`ui-action` 的 page-eval 成功结果：`result` 是脚本返回值（字符串或 JSON 文本）。</summary>
        internal static string BuildPageEvalResult(int requestId, string result)
        {
            return JsonSerializer.Serialize(new Dictionary<string, object>
            {
                ["type"] = "result",
                ["requestId"] = requestId,
                ["ok"] = true,
                ["value"] = new Dictionary<string, object>
                {
                    ["action"] = AgentActionPageEval,
                    ["window"] = string.Empty,
                    ["selected"] = string.Empty,
                    ["result"] = result,
                },
            });
        }

        /// <summary>
        /// `ui-query` 的成功结果（PROTOCOL.md 2.8）：`tick` = 壳帧号，`cpp` / `shell` / `page` 三组分别保留
        /// 各自来源的字段原命名（三套来源格式各异，不强行同名）。
        /// </summary>
        internal static string BuildQueryResult(int requestId, int tick, Dictionary<string, object> cpp,
            Dictionary<string, object> shell, Dictionary<string, object> page)
        {
            return JsonSerializer.Serialize(new Dictionary<string, object>
            {
                ["type"] = "result",
                ["requestId"] = requestId,
                ["ok"] = true,
                ["value"] = new Dictionary<string, object>
                {
                    ["tick"] = tick,
                    ["cpp"] = cpp,
                    ["shell"] = shell,
                    ["page"] = page,
                },
            });
        }

        internal static string BuildChangedEvent(int objectId, Dictionary<string, object> fields)
        {
            return JsonSerializer.Serialize(new Dictionary<string, object>
            {
                ["type"] = "event",
                ["event"] = "object-changed",
                ["objectId"] = objectId,
                ["fields"] = fields,
            });
        }

        internal static string BuildInvalidatedEvent(int objectId)
        {
            return JsonSerializer.Serialize(new Dictionary<string, object>
            {
                ["type"] = "event",
                ["event"] = "object-invalidated",
                ["objectId"] = objectId,
                ["fields"] = new Dictionary<string, object>(),
            });
        }
    }
}
