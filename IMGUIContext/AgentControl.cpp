// editor-agent-control 1.2：agent 三命令的 C++ 侧通道实现（声明与理由见 AgentControl.h）。
#include "IMGUIContext/AgentControl.h"

#include <CascadedTemp.h>

#include <windows.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace imgui_display
{
	namespace
	{
		char const* const kAgentGateVariable = "CASCADED_EDITOR_AGENT";
		char const* const kAgentRequestVariable = "CASCADED_AGENT_REQUEST_ID";
		char const* const kAgentReadyVariable = "CASCADED_AGENT_READY";
		char const* const kAgentTickVariable = "CASCADED_AGENT_TICK";
		char const* const kReadingsVariable = "CASCADED_EDITOR_READINGS_FILE";
		char const* const kRequestFileName = "agent-request.txt";
		char const* const kResponseFileName = "agent-response.txt";
		char const* const kDirectoryName = "agent-shots";

		std::string ReadEnvironmentText(char const* name)
		{
			DWORD const needed = ::GetEnvironmentVariableA(name, nullptr, 0);
			if (needed == 0)
			{
				return std::string();
			}
			std::string text(static_cast<size_t>(needed), '\0');
			DWORD const written = ::GetEnvironmentVariableA(name, text.data(), needed);
			if (written == 0)
			{
				return std::string();
			}
			text.resize(static_cast<size_t>(written));
			return text;
		}

		void WriteEnvironmentText(char const* name, std::string const& text)
		{
			::SetEnvironmentVariableA(name, text.empty() ? nullptr : text.c_str());
		}

		std::filesystem::path ChannelDirectory()
		{
			try
			{
				std::filesystem::path const directory = cacore::CascadedTemp::Root() / kDirectoryName;
				std::error_code ignored;
				std::filesystem::create_directories(directory, ignored);
				return directory;
			}
			catch (std::exception const&)
			{
				// 统一临时根解析失败（仓库外运行且没设 CASCADED_TMP_DIR）：返回空路径，由调用方点名失败。
				return std::filesystem::path();
			}
		}

		std::string Utf8FromPath(std::filesystem::path const& path)
		{
			try
			{
				// C++20 的 u8string() 返回 std::u8string：先取 UTF-8 字节再当窄串用。
				std::u8string const text = path.u8string();
				return std::string(reinterpret_cast<char const*>(text.c_str()), text.size());
			}
			catch (std::exception const&)
			{
				return std::string();
			}
		}
	}

	bool IsEditorAgentGateEnabled()
	{
		std::string const value = ReadEnvironmentText(kAgentGateVariable);
		return !value.empty() && value != "0";
	}

	std::string EditorAgentChannelDir()
	{
		return Utf8FromPath(ChannelDirectory());
	}

	void PublishEditorAgentReady()
	{
		// 幂等但**不自缓存**：测试用例结束时环境清理守卫会把它清掉，下一条用例再开 agent 门控时要能重新置 1。
		// 每帧一次环境变量读（与门控读同一量级），值已经是 1 就不写。
		if (ReadEnvironmentText(kAgentReadyVariable) == "1")
		{
			return;
		}
		WriteEnvironmentText(kAgentReadyVariable, "1");
	}

	bool TryTakeEditorAgentRequest(EditorAgentRequest* out, std::string* error)
	{
		*error = std::string();
		std::string const flag = ReadEnvironmentText(kAgentRequestVariable);
		if (flag.empty() || flag == "0")
		{
			return false;
		}
		std::filesystem::path const directory = ChannelDirectory();
		if (directory.empty())
		{
			*error = "统一临时根解析失败（找不到仓库根，请设 CASCADED_TMP_DIR）";
			WriteEnvironmentText(kAgentRequestVariable, std::string());
			return false;
		}
		std::filesystem::path const requestPath = directory / kRequestFileName;
		std::ifstream in(requestPath, std::ios::in | std::ios::binary);
		if (!in)
		{
			*error = "agent 请求文件读不出来（" + Utf8FromPath(requestPath) + "）";
			WriteEnvironmentText(kAgentRequestVariable, std::string());
			return false;
		}
		std::ostringstream content;
		content << in.rdbuf();
		in.close();
		{
			std::error_code ignored;
			std::filesystem::remove(requestPath, ignored);
		}
		// 读完就清旗标：同一条请求不会被下一帧重复处理（C# 提交新请求时会重新举旗标）。
		WriteEnvironmentText(kAgentRequestVariable, std::string());

		*out = EditorAgentRequest();
		std::istringstream lines(content.str());
		std::string line;
		while (std::getline(lines, line))
		{
			if (!line.empty() && line.back() == '\r')
			{
				line.pop_back();
			}
			std::size_t const equals = line.find('=');
			if (equals == std::string::npos || equals == 0)
			{
				continue;
			}
			std::string const key = line.substr(0, equals);
			std::string const value = line.substr(equals + 1);
			if (key == "id")
			{
				out->id = std::atoi(value.c_str());
			}
			else if (key == "command")
			{
				out->command = value;
			}
			else if (key == "target")
			{
				out->target = value;
			}
			else if (key == "selftest")
			{
				out->selftest = value;
			}
			else if (key == "tick")
			{
				out->tick = std::atoi(value.c_str());
			}
		}
		if (out->id <= 0 || out->command.empty())
		{
			*error = "agent 请求文件缺 id / command（内容 " + std::to_string(content.str().size()) + " 字节）";
			return false;
		}
		return true;
	}

	bool WriteEditorAgentResponse(std::vector<EditorAgentField> const& fields, std::string* error)
	{
		*error = std::string();
		std::filesystem::path const directory = ChannelDirectory();
		if (directory.empty())
		{
			*error = "统一临时根解析失败（找不到仓库根，请设 CASCADED_TMP_DIR）";
			return false;
		}
		std::filesystem::path const responsePath = directory / kResponseFileName;
		std::ostringstream text;
		for (EditorAgentField const& field : fields)
		{
			text << field.first << '=' << field.second << '\n';
		}
		std::ofstream out(responsePath, std::ios::out | std::ios::binary | std::ios::trunc);
		if (!out)
		{
			*error = "写 agent 应答文件失败（" + Utf8FromPath(responsePath) + "）";
			return false;
		}
		out << text.str();
		out.close();
		return true;
	}

	void AppendEditorAgentReadingsLines(std::vector<EditorAgentField> const& fields)
	{
		std::string const readings = ReadEnvironmentText(kReadingsVariable);
		if (readings.empty())
		{
			return;
		}
		std::ofstream out(readings, std::ios::out | std::ios::binary | std::ios::app);
		if (!out)
		{
			return;
		}
		for (EditorAgentField const& field : fields)
		{
			out << field.first << '=' << field.second << "\n";
		}
	}

	void AppendEditorAgentReadingsBlock(int tick, std::vector<EditorAgentField> const& fields)
	{
		std::string const readings = ReadEnvironmentText(kReadingsVariable);
		if (readings.empty())
		{
			return;
		}
		std::ofstream out(readings, std::ios::out | std::ios::binary | std::ios::app);
		if (!out)
		{
			return;
		}
		out << "agent_tick=" << tick << "\n";
		for (EditorAgentField const& field : fields)
		{
			out << field.first << '=' << field.second << "\n";
		}
		// 结束标记：测试要从读数文件里精确取出这一块（同一份文件里还有宿主每帧写的同名键）。
		out << "agent_block_end=1\n";
	}
}
