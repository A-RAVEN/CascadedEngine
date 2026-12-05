// editor-agent-control 1.1：agent 三命令的 **C# ↔ C++ 进程内通道**（design D2 / D3 / D4 的落地细节）。
//
// 为什么需要一条文件通道：捕获、Readback、WIC 编码、io 事件注入、C++ 读数都在 C++ 侧，而命令的
// 入口是 C# 的 EditorService（WS）。C# 绑定面没有 Readback、也没有 IMGUIContext（design D2：
// `CA_BIND_SKIP(Readback, …)`），所以两侧只能经**同一进程内的共享载体**握手 —— 这里用统一临时根下的
// 两个文本文件（请求 / 应答）+ 一个环境变量当"有请求待处理"的旗标（与既有 `CASCADED_IMGUI_ASSET_BROWSER_MOUSE`
// 同一类进程内握手，不引入新依赖）：
//
//   * 请求：`<统一临时根>\agent-shots\agent-request.txt`（key=value 行；C# 写、C++ 读、C++ 读完删）
//   * 应答：`<统一临时根>\agent-shots\agent-response.txt`（key=value 行；C++ 写、C# 读、C# 读完删）
//   * 旗标：环境变量 `CASCADED_AGENT_REQUEST_ID` = 待处理请求的编号（空 = 无请求；C++ 应答后清空）
//
// 时序（同一引擎主线程，无并发）：C# 的 Tick 里写请求 → 同帧 C++ 的 `UpdateDockingFrame` 读请求并应答
// → 下一帧 C# 的 Tick 读到应答、把 result 发回该 requestId。**命令因此是延迟一个 tick 完成的**，
// 客户端只认 `requestId` 配对的 result（PROTOCOL.md 1 的语义不变）。
//
// 门控：两侧都读 `CASCADED_EDITOR_AGENT`（默认关）。关着时 C# 在这里根本不写请求，C++ 也不会看到旗标。
using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Text;

namespace Scripting.Managed.Editor
{
    /// <summary>agent 请求/应答文件通道（C# 侧）。只在引擎主线程调用。</summary>
    internal static class AgentChannel
    {
        /// <summary>通道目录名（统一临时根下的子目录，PROTOCOL.md 2.8 的 PNG 也落这里）。</summary>
        internal const string DirectoryName = "agent-shots";

        /// <summary>`CASCADED_AGENT_REQUEST_ID`：有请求待处理时的旗标（C++ 应答后清空）。</summary>
        internal const string RequestVariable = "CASCADED_AGENT_REQUEST_ID";

        /// <summary>`CASCADED_AGENT_READY`：C++ 侧至少跑过一帧门控 docking 帧后置 1（agent 侧就绪）。</summary>
        internal const string ReadyVariable = "CASCADED_AGENT_READY";

        /// <summary>`CASCADED_AGENT_TICK`：C# 每 tick 写一次自己的壳帧号，C++ 应答 ui-query 时原样回填。</summary>
        internal const string TickVariable = "CASCADED_AGENT_TICK";

        private const string RequestFileName = "agent-request.txt";
        private const string ResponseFileName = "agent-response.txt";

        private static string s_directory = string.Empty;
        private static int s_nextId = 1;

        /// <summary>通道目录（统一临时根解析失败时返回空串，由调用方转成显式错误）。</summary>
        internal static string Directory
        {
            get
            {
                if (s_directory.Length != 0)
                {
                    return s_directory;
                }
                try
                {
                    s_directory = Path.Combine(CascadedTemp.Root, DirectoryName);
                    System.IO.Directory.CreateDirectory(s_directory);
                }
                catch (Exception)
                {
                    s_directory = string.Empty;
                }
                return s_directory;
            }
        }

        /// <summary>C++ agent 侧是否就绪（门控 docking 帧跑过至少一帧）。</summary>
        internal static bool PeerReady =>
            System.Environment.GetEnvironmentVariable(ReadyVariable) == "1";

        /// <summary>把本 tick 的壳帧号写给 C++（ui-query 应答时原样回填，作为同 tick 对账的锚）。</summary>
        internal static void PublishTick(int tick)
        {
            System.Environment.SetEnvironmentVariable(TickVariable, tick.ToString(CultureInfo.InvariantCulture));
        }

        /// <summary>
        /// 写一条请求并举起旗标。成功返回请求编号（≥1）；失败返回 0，原因写 error。
        /// </summary>
        internal static int Submit(string command, string target, string selftest, int tick, out string error)
        {
            error = string.Empty;
            string directory = Directory;
            if (directory.Length == 0)
            {
                error = "统一临时根解析失败（找不到仓库根，请设 CASCADED_TMP_DIR）";
                return 0;
            }
            int id = s_nextId++;
            var text = new StringBuilder(256);
            text.Append("id=").Append(id.ToString(CultureInfo.InvariantCulture)).Append('\n');
            text.Append("command=").Append(command).Append('\n');
            text.Append("target=").Append(target).Append('\n');
            text.Append("selftest=").Append(selftest).Append('\n');
            text.Append("tick=").Append(tick.ToString(CultureInfo.InvariantCulture)).Append('\n');
            try
            {
                // 先写文件、后举旗标：C++ 看到旗标时请求文件一定已完整落盘。
                File.WriteAllText(Path.Combine(directory, RequestFileName), text.ToString(), new UTF8Encoding(false));
            }
            catch (Exception ex)
            {
                error = "写 agent 请求文件失败：" + ex.GetType().Name + ":" + ex.Message;
                return 0;
            }
            System.Environment.SetEnvironmentVariable(RequestVariable, id.ToString(CultureInfo.InvariantCulture));
            return id;
        }

        /// <summary>
        /// 读一条应答（C++ 写完、C# 读完删）。没有应答 / 应答不是本请求编号时返回 null（fields 为 null）。
        /// </summary>
        internal static bool TryTakeResponse(int requestId, out Dictionary<string, string> fields)
        {
            fields = null;
            string directory = Directory;
            if (directory.Length == 0)
            {
                return false;
            }
            string path = Path.Combine(directory, ResponseFileName);
            string text;
            try
            {
                if (!File.Exists(path))
                {
                    return false;
                }
                text = File.ReadAllText(path);
            }
            catch (Exception)
            {
                return false;
            }
            var parsed = new Dictionary<string, string>(StringComparer.Ordinal);
            foreach (string rawLine in text.Split('\n'))
            {
                string line = rawLine.TrimEnd('\r');
                int equals = line.IndexOf('=');
                if (equals <= 0)
                {
                    continue;
                }
                parsed[line.Substring(0, equals)] = line.Substring(equals + 1);
            }
            if (!parsed.TryGetValue("id", out string idText) ||
                !int.TryParse(idText, NumberStyles.Integer, CultureInfo.InvariantCulture, out int id) || id != requestId)
            {
                // 旧应答（属于上一条请求）：直接丢掉，避免后续请求被错配。
                if (parsed.ContainsKey("id"))
                {
                    TryDelete(path);
                }
                return false;
            }
            TryDelete(path);
            fields = parsed;
            return true;
        }

        /// <summary>放弃一条还没应答的请求（超时 / 服务关停）：清旗标，避免 C++ 下一帧再处理旧请求。</summary>
        internal static void Abandon(int requestId)
        {
            if (System.Environment.GetEnvironmentVariable(RequestVariable) ==
                requestId.ToString(CultureInfo.InvariantCulture))
            {
                System.Environment.SetEnvironmentVariable(RequestVariable, null);
            }
            TryDelete(Path.Combine(Directory.Length == 0 ? "." : Directory, RequestFileName));
        }

        private static void TryDelete(string path)
        {
            try
            {
                if (File.Exists(path))
                {
                    File.Delete(path);
                }
            }
            catch (Exception)
            {
                // 删不掉不影响判据（下次请求会覆盖同一路径）。
            }
        }
    }
}
