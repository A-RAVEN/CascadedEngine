#pragma once
// editor-agent-control 1.2 / 2.1 / 2.2：agent 三命令的 **C++ 侧进程内通道**（PROTOCOL.md 2.8 的实现侧约定）。
//
// C# 侧是 `Scripting/Managed/Editor/AgentChannel.cs`，两侧共用：
//   * `<统一临时根>\agent-shots\agent-request.txt`（C# 写、C++ 读、读完删）
//   * `<统一临时根>\agent-shots\agent-response.txt`（C++ 写、C# 读、读完删）
//   * 环境变量 `CASCADED_AGENT_REQUEST_ID`（有请求待处理的旗标；C++ 应答后清空）
//   * 环境变量 `CASCADED_AGENT_READY`（C++ 跑过第一帧门控 docking 帧后置 1）
//   * 环境变量 `CASCADED_AGENT_TICK`（C# 每 tick 写的壳帧号；ui-query 应答时回填成 `agent_tick`）
//
// 通道存在的理由见 design D2：C# 绑定面没有 Readback、也没有 IMGUIContext，捕获/注入/读数只能在 C++，
// 而命令入口在 C#；同进程共享文件是唯一不扩绑定面的握手方式（与 `CASCADED_IMGUI_ASSET_BROWSER_MOUSE`
// 同一类进程内握手）。
#include <string>
#include <utility>
#include <vector>

namespace imgui_display
{
	/// 一条 agent 请求（字段名与 PROTOCOL.md 2.8 的 args 一一对应）。
	struct EditorAgentRequest
	{
		int id = 0;
		std::string command;  // ui-screenshot / ui-action / ui-query
		std::string target;   // window | panel:<窗口名> | 页签目标窗口名（ui-query 为空）
		std::string selftest; // wrong-src / no-inject / stale-query（生产为空）
		int tick = 0;         // C# 的壳帧号（ui-query 回填成 agent_tick）
	};

	using EditorAgentField = std::pair<std::string, std::string>;

	/// 门控 `CASCADED_EDITOR_AGENT` 是否开（非空且不是 "0"）。
	bool IsEditorAgentGateEnabled();

	/// 通道目录（`<统一临时根>\agent-shots`；统一临时根解析失败返回空串）。
	std::string EditorAgentChannelDir();

	/// 读一条待处理请求（读完删请求文件并清旗标）。没有请求返回 false 且 `*error` 为空；
	/// 有旗标但请求文件读不出来时返回 false 且 `*error` 点名原因。
	bool TryTakeEditorAgentRequest(EditorAgentRequest* out, std::string* error);

	/// 写应答（`key=value` 行；必须含 `id` / `ok`；失败时含 `code` / `message`）。
	bool WriteEditorAgentResponse(std::vector<EditorAgentField> const& fields, std::string* error);

	/// 把 ui-query 的读数块追加进 `CASCADED_EDITOR_READINGS_FILE`：以 `agent_tick=<tick>` 起、`agent_block_end` 止
	/// （同 tick 对账的锚；只在这条命令上用，无请求帧不写）。
	void AppendEditorAgentReadingsBlock(int tick, std::vector<EditorAgentField> const& fields);

	/// 追加一行或多行原始读数（`key=value`，不加块首尾标记）：ui-action 的注入诊断用
	///（页签矩形 / 注入点 / 当前 io 鼠标位置 / 悬停窗），无请求帧不写。
	void AppendEditorAgentReadingsLines(std::vector<EditorAgentField> const& fields);

	/// 置 `CASCADED_AGENT_READY=1`（幂等：只在第一次调用时写）。
	void PublishEditorAgentReady();
}
