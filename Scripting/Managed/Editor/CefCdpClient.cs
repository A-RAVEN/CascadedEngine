// CEF oracle 用的迷你 CDP 客户端（cef-realtime-web-panel 3.2 / design D4 / 验收面 B 修订）。
//
// 为什么是新写而不是复用：现有 oracle 是 WebView2 的 `ExecuteScriptAsync`（WebViewPanelHost.cs），
// 全仓没有 CDP 客户端；CEF 门面不做脚本求值（spec MUST）。这里只实现 oracle 需要的两件事：
//   * `HttpClient` 取 `http://127.0.0.1:<port>/json/list` 找到页面 target 的 webSocketDebuggerUrl；
//   * `ClientWebSocket` 发 `Runtime.evaluate`（returnByValue=true）并把字符串结果取回来。
// 不实现其它 CDP 域，不做事件订阅。
using System;
using System.Diagnostics;
using System.Globalization;
using System.Net.Http;
using System.Net.WebSockets;
using System.Text;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;

namespace Scripting.Managed.Editor
{
    /// <summary>CEF 远程调试端口上的最小 CDP 客户端（只支持 Runtime.evaluate 字符串求值）。</summary>
    internal sealed class CefCdpClient : IDisposable
    {
        private readonly HttpClient m_http = new HttpClient { Timeout = TimeSpan.FromSeconds(3) };
        private readonly StringBuilder m_receiveBuffer = new StringBuilder();
        // CEF 消息泵（主线程）。同步等待 CDP 响应期间**必须**继续泵：CEF 的 DevTools HTTP/WebSocket
        // 服务由浏览器进程的 UI 线程（= 本线程）推进，而本客户端是同步阻塞的——不泵就自重入死锁
        //（实测：外部进程读 /json/list 要 3.69 s，正是主线程被同步等占住导致；客户端 3 s 超时必失败）。
        private readonly Action m_pump;
        private ClientWebSocket m_socket;
        private int m_nextId = 1;

        internal CefCdpClient(Action pump)
        {
            m_pump = pump;
        }

        /// <summary>
        /// 等一个异步操作完成，期间持续泵 CEF（并给每次泵留出 1 ms 让出 CPU）。
        /// 超时抛 TimeoutException（由调用方转成点名错误码）。
        /// </summary>
        private void PumpUntil(Task task, int timeoutMs, string what)
        {
            Stopwatch watch = Stopwatch.StartNew();
            while (!task.IsCompleted)
            {
                if (watch.ElapsedMilliseconds > timeoutMs)
                {
                    throw new TimeoutException(what + " 超时（" + timeoutMs + " ms）");
                }
                m_pump?.Invoke();
                if (!task.IsCompleted)
                {
                    using var sleep = Profiler.Scope("Editor.CdpSleep");
                    Thread.Sleep(1);
                }
            }
            task.GetAwaiter().GetResult();
        }

        /// <summary>等一个带返回值的异步操作完成，期间持续泵 CEF。</summary>
        private T PumpUntil<T>(Task<T> task, int timeoutMs, string what)
        {
            PumpUntil((Task)task, timeoutMs, what);
            return task.Result;
        }

        /// <summary>最近一次失败原因（空串 = 没失败）。</summary>
        internal string LastError { get; private set; } = string.Empty;

        /// <summary>连接时用的端口（读数用）。</summary>
        internal int Port { get; private set; }

        internal bool Connected => m_socket != null && m_socket.State == WebSocketState.Open;

        /// <summary>
        /// 连到 CEF 的调试端口：轮询 /json/list 直到出现 page target，再连它的 WebSocket。
        /// 失败返回 false，原因写 LastError（面板/测试必须显式判红，不许静默当成"没有 oracle"）。
        /// </summary>
        internal bool Connect(int port, int timeoutMs)
        {
            LastError = string.Empty;
            Port = port;
            DateTime deadline = DateTime.UtcNow.AddMilliseconds(timeoutMs);
            string webSocketUrl = null;
            string lastHttpError = "还没有尝试";
            while (DateTime.UtcNow < deadline)
            {
                try
                {
                    string json;
                    using (HttpResponseMessage response = PumpUntil(
                               m_http.GetAsync("http://127.0.0.1:" + port.ToString(CultureInfo.InvariantCulture) +
                                               "/json/list"), 3000, "/json/list 请求"))
                    {
                        json = PumpUntil(response.Content.ReadAsStringAsync(), 3000, "/json/list 响应体");
                    }
                    using (JsonDocument document = JsonDocument.Parse(json))
                    {
                        foreach (JsonElement target in document.RootElement.EnumerateArray())
                        {
                            if (!target.TryGetProperty("type", out JsonElement type) ||
                                type.ValueKind != JsonValueKind.String || type.GetString() != "page")
                            {
                                continue;
                            }
                            if (target.TryGetProperty("webSocketDebuggerUrl", out JsonElement url) &&
                                url.ValueKind == JsonValueKind.String)
                            {
                                string candidate = url.GetString();
                                if (!string.IsNullOrEmpty(candidate))
                                {
                                    webSocketUrl = candidate;
                                    break;
                                }
                            }
                        }
                    }
                    if (!string.IsNullOrEmpty(webSocketUrl))
                    {
                        break;
                    }
                    lastHttpError = "/json/list 里没有 page target 的 webSocketDebuggerUrl";
                }
                catch (Exception ex)
                {
                    lastHttpError = ex.GetType().Name + ":" + ex.Message;
                }
                Thread.Sleep(200);
            }
            if (string.IsNullOrEmpty(webSocketUrl))
            {
                LastError = "E_CEF_CDP_ENDPOINT：端口 " + port + " 的 /json/list 没给出页面调试地址（" +
                            lastHttpError + "）";
                return false;
            }
            try
            {
                m_socket = new ClientWebSocket();
                m_socket.Options.KeepAliveInterval = TimeSpan.Zero;
                PumpUntil(m_socket.ConnectAsync(new Uri(webSocketUrl), CancellationToken.None),
                          Math.Max(1000, timeoutMs), "WebSocket 连接 " + webSocketUrl);
            }
            catch (Exception ex)
            {
                m_socket?.Dispose();
                m_socket = null;
                LastError = "E_CEF_CDP_CONNECT：连接 " + webSocketUrl + " 失败：" + ex.GetType().Name + ":" +
                            ex.Message;
                return false;
            }
            LastError = string.Empty;
            return true;
        }

        /// <summary>
        /// 执行一段 JS 并返回字符串结果（`returnByValue=true`）。失败返回空串，原因写 LastError。
        /// 同步阻塞（只在引擎主线程每 N 帧调一次；超时上限由调用方给）。
        /// </summary>
        internal string Evaluate(string expression, int timeoutMs)
        {
            if (!Connected)
            {
                LastError = "E_CEF_CDP_NOT_CONNECTED：CDP 未连接";
                return string.Empty;
            }
            int id = m_nextId++;
            string request = "{\"id\":" + id.ToString(CultureInfo.InvariantCulture) +
                             ",\"method\":\"Runtime.evaluate\",\"params\":{\"expression\":" +
                             JsonSerializer.Serialize(expression) + ",\"returnByValue\":true}}";
            try
            {
                byte[] payload = Encoding.UTF8.GetBytes(request);
                PumpUntil(m_socket.SendAsync(new ArraySegment<byte>(payload), WebSocketMessageType.Text, true,
                                             CancellationToken.None), Math.Max(500, timeoutMs),
                          "发送 Runtime.evaluate");
                return ReceiveForId(id, timeoutMs);
            }
            catch (Exception ex)
            {
                LastError = "E_CEF_CDP_EVALUATE：" + ex.GetType().Name + ":" + ex.Message;
                return string.Empty;
            }
        }

        private string ReceiveForId(int id, int timeoutMs)
        {
            using var scope = Profiler.Scope("Editor.CdpReceive");
            byte[] buffer = new byte[16 * 1024];
            while (true)
            {
                m_receiveBuffer.Clear();
                while (true)
                {
                    WebSocketReceiveResult result = PumpUntil(
                        m_socket.ReceiveAsync(new ArraySegment<byte>(buffer), CancellationToken.None),
                        Math.Max(500, timeoutMs), "接收 CDP 响应");
                    if (result.MessageType == WebSocketMessageType.Close)
                    {
                        LastError = "E_CEF_CDP_CLOSED：调试 WebSocket 被关闭";
                        return string.Empty;
                    }
                    m_receiveBuffer.Append(Encoding.UTF8.GetString(buffer, 0, result.Count));
                    if (result.EndOfMessage)
                    {
                        break;
                    }
                }
                string message = m_receiveBuffer.ToString();
                using (JsonDocument document = JsonDocument.Parse(message))
                {
                    JsonElement root = document.RootElement;
                    if (!root.TryGetProperty("id", out JsonElement responseId) ||
                        responseId.ValueKind != JsonValueKind.Number || responseId.GetInt32() != id)
                    {
                        continue;  // 事件或别的响应：跳过
                    }
                    if (root.TryGetProperty("error", out JsonElement error))
                    {
                        LastError = "E_CEF_CDP_ERROR：" + error.ToString();
                        return string.Empty;
                    }
                    if (!root.TryGetProperty("result", out JsonElement resultElement) ||
                        !resultElement.TryGetProperty("result", out JsonElement value))
                    {
                        LastError = "E_CEF_CDP_NO_RESULT：响应里没有 result.result";
                        return string.Empty;
                    }
                    if (value.TryGetProperty("value", out JsonElement payload) &&
                        payload.ValueKind == JsonValueKind.String)
                    {
                        LastError = string.Empty;
                        return payload.GetString() ?? string.Empty;
                    }
                    // 非字符串（对象/数字）：返回原始 JSON 文本，调用方自己决定怎么读。
                    LastError = string.Empty;
                    return value.ToString();
                }
            }
        }

        public void Dispose()
        {
            try
            {
                if (m_socket != null && m_socket.State == WebSocketState.Open)
                {
                    PumpUntil(m_socket.CloseAsync(WebSocketCloseStatus.NormalClosure, "close",
                                                  CancellationToken.None), 500, "关闭调试 WebSocket");
                }
            }
            catch (Exception)
            {
                // 关闭路径不覆盖已有错误。
            }
            m_socket?.Dispose();
            m_socket = null;
            m_http.Dispose();
        }
    }
}
