#include <Windows.h>
#include <shellapi.h>

#include <CACore/CAModuleManager.h>
#include <CommandBus/ICommandRegistry.h>
#include <CommandBus/ScriptCommandBusAdapter.h>
#include <Profiler/BuiltinHost.h>
#include <Profiler/Profiler.h>
#include <ScriptHost/IProfilerControl.h>
#include <CascadedTemp.h>
#include <DebugUtils.h>
#include <CAResource/ResourceImportingSystem.h>
#include <CAResource/ResourceManagingSystem.h>
#include <CAWindow/IWindowEnumeration.h>
#include <CAWindow/WindowInput.h>
#include <CAWindow/WindowSystem.h>
#include <CRenderBackend.h>
#include <GPUGraph.h>
#include <GPUMemoryStatistics.h>
#include <ShaderLibraryMount.h>
#include <IMGUIContext/IMGUIContext.h>
#include <IMGUIContext/IImGuiUI.h>
#include <ScriptHost/IScriptHost.h>
#include <ThreadManager.h>
#include <BindingRegistry.Bindings.h>
#include <sha256.h>
#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

namespace
{
namespace fs = std::filesystem;

std::wstring Utf8ToWide(std::string const& text);
fs::path PathFromUtf8(std::string const& text);
std::string PathToUtf8(fs::path const& path);
std::wstring EnvTextW(wchar_t const* name);

// Out-of-frame safe editor profiler controller (P4 D5):
// StopCapture closes admission immediately inside ImGui OnFrame and queues Drain/seal/HTML/unload
// for the main loop frame boundary so Editor.OnFrame scope never self-deadlocks Drain.
class EditorProfilerControl final : public cs_script::IProfilerControl
{
public:
	EditorProfilerControl(caprof::IRuntime* runtime, fs::path exeDir, fs::path defaultOutDir)
		: m_runtime(runtime), m_exeDir(std::move(exeDir)), m_defaultOutDir(std::move(defaultOutDir))
	{
	}

	~EditorProfilerControl() override
	{
		ShutdownAndFlush();
	}

	bool IsAvailable() const override
	{
		return caprof::BuiltinProfilerHost::IsDllAvailable(caprof::BuiltinProfilerHost::DefaultDllPath(m_exeDir));
	}

	bool StartCapture(castl::string const& outputPath, uint64_t maxBytes) override
	{
		JoinHtmlWorker();
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_host.IsActive() || m_pendingStop)
		{
			m_lastError = "Profiler capture is already active or draining";
			return false;
		}
		fs::path const dllPath = caprof::BuiltinProfilerHost::DefaultDllPath(m_exeDir);
		if (!caprof::BuiltinProfilerHost::IsDllAvailable(dllPath))
		{
			m_state = "error";
			m_lastError = "Profiler_Builtin.dll is not installed";
			return false;
		}

		std::string targetCapf = outputPath;
		if (targetCapf.empty())
		{
			auto const ms = std::chrono::duration_cast<std::chrono::milliseconds>(
				std::chrono::system_clock::now().time_since_epoch()).count();
			fs::path p = m_defaultOutDir / ("capture_" + std::to_string(ms) + ".capf");
			targetCapf = PathToUtf8(p);
		}

		CAProfilerBuiltinBudget budget{};
		budget.structSize = sizeof(budget);
		budget.maxBytes = maxBytes ? maxBytes : (16ull * 1024ull * 1024ull);

		std::string err;
		if (!m_host.Start(m_runtime, dllPath, &budget, err))
		{
			m_state = "error";
			m_lastError = err;
			return false;
		}
		m_capfPath = targetCapf;
		m_htmlPath.clear();
		m_lastError.clear();
		m_lastStats = {};
		m_state = "recording";
		return true;
	}

	bool StopCapture(uint32_t timeoutMs) override
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (!m_host.IsActive() || m_pendingStop)
		{
			m_lastError = m_pendingStop ? "Profiler capture stop is already pending" : "No active profiler capture";
			return false;
		}
		m_host.RequestStopAdmissionOnly();
		m_pendingStop = true;
		m_pendingTimeoutMs = timeoutMs ? timeoutMs : 3000u;
		m_state = "draining";
		return true;
	}

	castl::string StatusJson() const override
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		CAProfilerBuiltinStats st = m_lastStats;
		if (m_host.IsActive())
		{
			m_host.QueryLiveStats(st);
		}
		uint64_t const totalDrops =
			st.dropThreadBudget + st.dropBufferFull + st.dropStackOverflow +
			st.dropMarkerBudget + st.dropAsyncBudget + st.dropIncompleteParent;
		auto esc = [](std::string const& s) {
			std::string out;
			out.reserve(s.size() + 8);
			for (unsigned char c : s)
			{
				if (c == '\\') out += "\\\\";
				else if (c == '"') out += "\\\"";
				else if (c == '\n') out += "\\n";
				else if (c == '\r') out += "\\r";
				else if (c < 0x20) out += ' ';
				else out.push_back(static_cast<char>(c));
			}
			return out;
		};
		std::string json = "{";
		json += "\"available\":" + std::string(IsAvailable() ? "true" : "false");
		json += ",\"state\":\"" + esc(m_state) + "\"";
		json += ",\"capfPath\":\"" + esc(m_capfPath) + "\"";
		json += ",\"htmlPath\":\"" + esc(m_htmlPath) + "\"";
		json += ",\"usedBytes\":" + std::to_string(st.usedBytes);
		json += ",\"maxBytes\":" + std::to_string(st.maxBytes);
		json += ",\"zoneCount\":" + std::to_string(st.zoneCount);
		json += ",\"totalDrops\":" + std::to_string(totalDrops);
		json += ",\"drainedCleanly\":" + std::string(st.drainedCleanly ? "true" : "false");
		json += ",\"lastError\":\"" + esc(m_lastError) + "\"";
		json += "}";
		return json;
	}

	castl::string TelemetryJson() const override
	{
		std::lock_guard<std::mutex> lock(m_telemetryMutex);
		return castl::string(m_cachedTelemetryJson.data(), m_cachedTelemetryJson.size());
	}

	void RecordFrameTelemetry(
		uint64_t frameIndex,
		double windowPumpMs,
		double mainPumpMs,
		double scriptTickMs,
		double imguiMs,
		double gpuExecuteMs,
		double totalMs,
		graphics_backend::CRenderBackend* backend)
	{
		auto const now = std::chrono::steady_clock::now();
		if (backend && (!m_hasGpuMemSample ||
			std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastGpuMemSampleTime).count() >= 250))
		{
			m_hasGpuMemSample = true;
			m_lastGpuMemSampleTime = now;
			if (auto* provider = dynamic_cast<graphics_backend::gpu_memory::Provider*>(backend))
			{
				auto snap = provider->CaptureMemory(graphics_backend::gpu_memory::Mode::Summary, "editor_monitor");
				if (snap.status == graphics_backend::gpu_memory::Status::Ready)
				{
					m_gpuMemStatus = "ok";
					uint64_t allocBytes = 0, capBytes = 0, objCount = 0, transientBytes = 0;
					uint64_t usageBytes = 0, budgetBytes = 0;
					for (auto const& d : snap.domains)
					{
						allocBytes += d.allocated;
						capBytes += d.capacity;
					}
					for (auto const& b : snap.budgets)
					{
						if (b.usage) usageBytes = std::max(usageBytes, *b.usage);
						if (b.budget) budgetBytes = std::max(budgetBytes, *b.budget);
					}
					for (auto const& g : snap.groups)
					{
						objCount += g.objects;
						if (allocBytes == 0) allocBytes += g.allocated;
					}
					for (auto const& c : snap.contexts)
					{
						transientBytes += c.temporaryBytes;
					}
					m_gpuAllocatedBytes = allocBytes;
					m_gpuCapacityBytes = capBytes;
					m_gpuUsageBytes = usageBytes;
					m_gpuBudgetBytes = budgetBytes;
					m_gpuTransientBytes = transientBytes;
					m_gpuObjectCount = objCount;
					m_gpuBufferPooling = snap.bufferPooling;
					m_gpuPersistentPages = snap.persistentPages.size();
				}
				else if (snap.status == graphics_backend::gpu_memory::Status::Disabled)
				{
					m_gpuMemStatus = "disabled";
				}
				else
				{
					m_gpuMemStatus = "unsupported";
				}
			}
			else
			{
				m_gpuMemStatus = "unsupported";
			}
		}

		char buf[1024];
		int n = std::snprintf(
			buf, sizeof(buf),
			"{\"frameIndex\":%llu,\"windowPumpMs\":%.4f,\"mainPumpMs\":%.4f,\"scriptTickMs\":%.4f,"
			"\"imguiMs\":%.4f,\"gpuExecuteMs\":%.4f,\"totalMs\":%.4f,"
			"\"gpuMemoryStatus\":\"%s\",\"gpuAllocatedBytes\":%llu,\"gpuCapacityBytes\":%llu,"
			"\"gpuUsageBytes\":%llu,\"gpuBudgetBytes\":%llu,\"gpuTransientBytes\":%llu,"
			"\"gpuObjectCount\":%llu,\"gpuBufferPooling\":%s,\"gpuPersistentPages\":%llu,"
			"\"tracyCompiled\":%s}",
			static_cast<unsigned long long>(frameIndex),
			windowPumpMs, mainPumpMs, scriptTickMs, imguiMs, gpuExecuteMs, totalMs,
			m_gpuMemStatus.c_str(),
			static_cast<unsigned long long>(m_gpuAllocatedBytes),
			static_cast<unsigned long long>(m_gpuCapacityBytes),
			static_cast<unsigned long long>(m_gpuUsageBytes),
			static_cast<unsigned long long>(m_gpuBudgetBytes),
			static_cast<unsigned long long>(m_gpuTransientBytes),
			static_cast<unsigned long long>(m_gpuObjectCount),
			m_gpuBufferPooling ? "true" : "false",
			static_cast<unsigned long long>(m_gpuPersistentPages),
#ifdef CA_WITH_TRACY
			"true"
#else
			"false"
#endif
		);
		std::lock_guard<std::mutex> lock(m_telemetryMutex);
		if (n > 0) m_cachedTelemetryJson.assign(buf, static_cast<size_t>(std::min<int>(n, static_cast<int>(sizeof(buf) - 1))));
	}

	void FlushPendingStopOutOfFrame()
	{
		std::string capfPath;
		uint32_t timeoutMs = 3000u;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (!m_pendingStop) return;
			m_pendingStop = false;
			capfPath = m_capfPath;
			timeoutMs = m_pendingTimeoutMs;
		}
		CAProfilerBuiltinStats stats{};
		std::string err;
		bool const ok = m_host.StopAndUnload(capfPath, timeoutMs, &stats, err);
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			m_lastStats = stats;
			if (!ok)
			{
				m_state = "error";
				m_lastError = err;
				return;
			}
			m_state = "idle";
			m_lastError.clear();
		}

		// Launch offline HTML export asynchronously via Tools/profiler_cli.py when available.
		fs::path cliPath = LocateProfilerCli();
		if (!cliPath.empty() && !capfPath.empty())
		{
			fs::path htmlOut = PathFromUtf8(capfPath);
			htmlOut.replace_extension(L".html");
			std::string htmlOutUtf8 = PathToUtf8(htmlOut);
			JoinHtmlWorker();
			m_htmlWorker = std::thread([this, cliPath, capfPath, htmlOutUtf8]() {
				std::wstring cmd = L"python -B \"" + cliPath.wstring() + L"\" html \"" +
					Utf8ToWide(capfPath) + L"\" --output \"" + Utf8ToWide(htmlOutUtf8) + L"\"";
				STARTUPINFOW si{};
				si.cb = sizeof(si);
				si.dwFlags = STARTF_USESHOWWINDOW;
				si.wShowWindow = SW_HIDE;
				PROCESS_INFORMATION pi{};
				std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
				cmdBuf.push_back(L'\0');
				if (::CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, FALSE,
					CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
				{
					::WaitForSingleObject(pi.hProcess, 30000);
					DWORD exitCode = 1;
					::GetExitCodeProcess(pi.hProcess, &exitCode);
					::CloseHandle(pi.hThread);
					::CloseHandle(pi.hProcess);
					std::lock_guard<std::mutex> lock(m_mutex);
					if (exitCode == 0)
					{
						m_htmlPath = htmlOutUtf8;
					}
					else if (m_lastError.empty())
					{
						m_lastError = "profiler_cli.py html exited with code " + std::to_string(exitCode);
					}
				}
			});
		}
	}

	void ShutdownAndFlush()
	{
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (m_host.IsActive() && !m_pendingStop)
			{
				m_host.RequestStopAdmissionOnly();
				m_pendingStop = true;
				m_pendingTimeoutMs = 3000u;
			}
		}
		FlushPendingStopOutOfFrame();
		JoinHtmlWorker();
	}

private:
	void JoinHtmlWorker()
	{
		if (m_htmlWorker.joinable()) m_htmlWorker.join();
	}

	fs::path LocateProfilerCli() const
	{
		std::error_code ec;
		if (fs::path p = m_exeDir.parent_path() / L"tools" / L"profiler_cli.py"; fs::is_regular_file(p, ec))
			return p;
		if (std::wstring sdk = EnvTextW(L"CASCADED_ENGINE_SDK"); !sdk.empty())
		{
			if (fs::path p = fs::path(sdk) / L"tools" / L"profiler_cli.py"; fs::is_regular_file(p, ec))
				return p;
		}
		fs::path cur = m_exeDir;
		for (int i = 0; i < 6; ++i)
		{
			if (fs::path p = cur / L"Tools" / L"profiler_cli.py"; fs::is_regular_file(p, ec))
				return p;
			if (!cur.has_parent_path() || cur.parent_path() == cur) break;
			cur = cur.parent_path();
		}
		return {};
	}

	caprof::IRuntime* m_runtime = nullptr;
	fs::path m_exeDir;
	fs::path m_defaultOutDir;
	caprof::BuiltinProfilerHost m_host;
	mutable std::mutex m_mutex;
	std::string m_state = "idle";
	std::string m_capfPath;
	std::string m_htmlPath;
	std::string m_lastError;
	bool m_pendingStop = false;
	mutable std::mutex m_telemetryMutex;
	std::string m_cachedTelemetryJson = "{\"frameIndex\":0,\"gpuMemoryStatus\":\"disabled\"}";
	bool m_hasGpuMemSample = false;
	std::chrono::steady_clock::time_point m_lastGpuMemSampleTime{};
	std::string m_gpuMemStatus = "disabled";
	uint64_t m_gpuAllocatedBytes = 0;
	uint64_t m_gpuCapacityBytes = 0;
	uint64_t m_gpuUsageBytes = 0;
	uint64_t m_gpuBudgetBytes = 0;
	uint64_t m_gpuTransientBytes = 0;
	uint64_t m_gpuObjectCount = 0;
	bool m_gpuBufferPooling = false;
	uint64_t m_gpuPersistentPages = 0;
	uint32_t m_pendingTimeoutMs = 3000u;
	CAProfilerBuiltinStats m_lastStats{};
	std::thread m_htmlWorker;
};

struct EditorOptions
{
	std::string projectPath;
	std::string sceneKey;
	std::string assemblyPath;
	std::string backend = "vulkan";
	int width = 1440;
	int height = 900;
	bool widthSpecified = false;
	bool heightSpecified = false;
	int headlessFrames = 0;
	bool projectManager = false;
	bool importArtifacts = false;
	bool pushCache = false;
	bool noCommandPipe = false;
	bool noActivate = false;
	bool backgroundInput = false;
	std::vector<std::string> execCommands;
	bool help = false;
};

void PrintUsage(std::ostream& out)
{
	out << "Usage: CascadedEditor [--project <dir> | --project-manager] [options]\n"
		<< "Options:\n"
		<< "  --project <dir>         Open a project root directory (CAResources/ or sparse CAAssets/ + manifest)\n"
		<< "  --project-manager       Open the built-in ImGui Project Manager (default when no --project and no --headless)\n"
		<< "  --import-artifacts      Unattended C# asset import to CAAssets/ + AssetArtifacts.json and exit\n"
		<< "  --push-cache            With --import-artifacts, push imported artifacts to configured DDC\n"
		<< "  --scene <relPath>       Optional. Scene path relative to <project>/CAAssets/ (overrides EditorProject.json)\n"
		<< "  --assembly <dllPath>    Optional. Explicit GameScripts.dll path\n"
		<< "  --backend <name>        Graphics backend: vulkan (default) or d3d12\n"
		<< "  --width <px>            Window width in [320, 7680] (default: 1440, or 960 in Project Manager)\n"
		<< "  --height <px>           Window height in [240, 4320] (default: 900, or 640 in Project Manager)\n"
		<< "  --headless <frames>     Run N frames with hidden window and exit cleanly (for CI/smoke)\n"
		<< "  --exec \"<cmd>\"          Queue an engine command to execute once editor initializes (repeatable)\n"
		<< "  --no-command-pipe       Disable the local Named Pipe JSON-RPC server for this editor session\n"
		<< "  --no-activate           Open visible windows in the background without stealing OS foreground focus\n"
		<< "  --background-input      Enable isolated background input channel via CommandBus (implies --no-activate)\n"
		<< "  --help                  Print this help message and exit\n";
}

bool ParseIntArg(char const* text, int& outValue)
{
	if (!text || !*text) return false;
	char* end = nullptr;
	long v = std::strtol(text, &end, 10);
	if (!end || *end != '\0') return false;
	outValue = static_cast<int>(v);
	return true;
}

bool ParseArgs(std::vector<std::string> const& args, EditorOptions& opt, std::string& error)
{
	for (size_t i = 1; i < args.size(); ++i)
	{
		std::string const& arg = args[i];
		auto needValue = [&](char const* flag) -> char const* {
			if (i + 1 >= args.size())
			{
				error = std::string("Missing value for ") + flag;
				return nullptr;
			}
			return args[++i].c_str();
		};

		if (arg == "--help" || arg == "-h")
		{
			opt.help = true;
			return true;
		}
		else if (arg == "--project-manager")
		{
			opt.projectManager = true;
		}
		else if (arg == "--import-artifacts")
		{
			opt.importArtifacts = true;
		}
		else if (arg == "--push-cache")
		{
			opt.pushCache = true;
		}
		else if (arg == "--project")
		{
			auto* v = needValue("--project");
			if (!v) return false;
			opt.projectPath = v;
		}
		else if (arg == "--scene")
		{
			auto* v = needValue("--scene");
			if (!v) return false;
			opt.sceneKey = v;
		}
		else if (arg == "--assembly")
		{
			auto* v = needValue("--assembly");
			if (!v) return false;
			opt.assemblyPath = v;
		}
		else if (arg == "--backend")
		{
			auto* v = needValue("--backend");
			if (!v) return false;
			opt.backend = v;
		}
		else if (arg == "--width")
		{
			auto* v = needValue("--width");
			if (!v || !ParseIntArg(v, opt.width) || opt.width < 320 || opt.width > 7680)
			{
				error = "Invalid --width value (expected integer in [320, 7680])";
				return false;
			}
			opt.widthSpecified = true;
		}
		else if (arg == "--height")
		{
			auto* v = needValue("--height");
			if (!v || !ParseIntArg(v, opt.height) || opt.height < 240 || opt.height > 4320)
			{
				error = "Invalid --height value (expected integer in [240, 4320])";
				return false;
			}
			opt.heightSpecified = true;
		}
		else if (arg == "--headless")
		{
			auto* v = needValue("--headless");
			if (!v || !ParseIntArg(v, opt.headlessFrames) || opt.headlessFrames < 1)
			{
				error = "Invalid --headless value (expected positive integer)";
				return false;
			}
		}
		else if (arg == "--exec")
		{
			auto* v = needValue("--exec");
			if (!v || !*v)
			{
				error = "Invalid --exec value (expected non-empty command string)";
				return false;
			}
			opt.execCommands.emplace_back(v);
		}
		else if (arg == "--no-command-pipe")
		{
			opt.noCommandPipe = true;
		}
		else if (arg == "--no-activate")
		{
			opt.noActivate = true;
		}
		else if (arg == "--background-input")
		{
			opt.backgroundInput = true;
			opt.noActivate = true;
		}
		else
		{
			error = "Unknown argument: " + arg;
			return false;
		}
	}

	if (opt.pushCache && !opt.importArtifacts)
	{
		error = "--push-cache requires --import-artifacts";
		return false;
	}
	if (opt.importArtifacts && opt.projectManager)
	{
		error = "Cannot combine --import-artifacts with --project-manager";
		return false;
	}
	if (opt.importArtifacts && opt.headlessFrames > 0)
	{
		error = "Cannot combine --import-artifacts with --headless";
		return false;
	}
	if (opt.projectManager && !opt.projectPath.empty())
	{
		error = "Cannot combine --project-manager with --project <dir>";
		return false;
	}
	if (opt.projectPath.empty())
	{
		if (opt.importArtifacts)
		{
			error = "Missing required argument: --project <dir> for --import-artifacts";
			return false;
		}
		if (!opt.projectManager)
		{
			if (opt.headlessFrames > 0)
			{
				error = "Missing required argument: --project <dir> (or --project-manager) in --headless mode";
				return false;
			}
			opt.projectManager = true;
		}
	}
	if (opt.projectManager)
	{
		if (!opt.widthSpecified) opt.width = 960;
		if (!opt.heightSpecified) opt.height = 640;
	}
	if (opt.backend != "vulkan" && opt.backend != "d3d12")
	{
		error = "Unsupported --backend '" + opt.backend + "' (expected 'vulkan' or 'd3d12')";
		return false;
	}
	return true;
}

std::wstring Utf8ToWide(std::string const& text)
{
	if (text.empty()) return {};
	int const len = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
	if (len <= 0) return {};
	std::wstring wide(static_cast<size_t>(len), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), len);
	return wide;
}

std::string WideToUtf8(std::wstring const& text)
{
	if (text.empty()) return {};
	int const len = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
	if (len <= 0) return {};
	std::string utf8(static_cast<size_t>(len), '\0');
	WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), utf8.data(), len, nullptr, nullptr);
	return utf8;
}

fs::path PathFromUtf8(std::string const& text)
{
	return fs::path(Utf8ToWide(text));
}

std::string PathToUtf8(fs::path const& path)
{
	return WideToUtf8(path.wstring());
}

std::string PathToGenericUtf8(fs::path const& path)
{
	return WideToUtf8(path.generic_wstring());
}

std::wstring EnvTextW(wchar_t const* name)
{
	DWORD const required = GetEnvironmentVariableW(name, nullptr, 0);
	if (required == 0) return {};
	std::wstring buf(required, L'\0');
	DWORD const written = GetEnvironmentVariableW(name, buf.data(), required);
	if (written == 0 || written >= required) return {};
	buf.resize(written);
	return buf;
}

std::string EnvTextUtf8(wchar_t const* name)
{
	return WideToUtf8(EnvTextW(name));
}

std::string EnvTextA(char const* name)
{
	return EnvTextUtf8(Utf8ToWide(name ? std::string(name) : std::string()).c_str());
}

std::vector<std::string> ReadCommandLineArgsUtf8(int argc, char** argv)
{
	int wargc = 0;
	if (LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc); wargv != nullptr && wargc > 0)
	{
		std::vector<std::string> out;
		out.reserve(static_cast<size_t>(wargc));
		for (int i = 0; i < wargc; ++i)
		{
			out.push_back(WideToUtf8(wargv[i] ? std::wstring(wargv[i]) : std::wstring()));
		}
		LocalFree(wargv);
		return out;
	}
	std::vector<std::string> fallback;
	fallback.reserve(static_cast<size_t>(argc));
	for (int i = 0; i < argc; ++i)
		fallback.emplace_back(argv[i] ? argv[i] : "");
	return fallback;
}

// Strict recursive-descent JSON parser for EditorProject.json (v1 & v2).
struct StrictJsonParser
{
	std::string const& s;
	size_t pos = 0;

	void SkipWs()
	{
		while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' || s[pos] == '\n'))
			++pos;
	}

	bool Consume(char ch)
	{
		SkipWs();
		if (pos < s.size() && s[pos] == ch)
		{
			++pos;
			return true;
		}
		return false;
	}

	bool ParseHex4(uint32_t& out)
	{
		if (pos + 4 > s.size()) return false;
		out = 0;
		for (int i = 0; i < 4; ++i)
		{
			char c = s[pos++];
			out <<= 4;
			if (c >= '0' && c <= '9') out |= static_cast<uint32_t>(c - '0');
			else if (c >= 'a' && c <= 'f') out |= static_cast<uint32_t>(10 + (c - 'a'));
			else if (c >= 'A' && c <= 'F') out |= static_cast<uint32_t>(10 + (c - 'A'));
			else return false;
		}
		return true;
	}

	static void AppendUtf8(std::string& dst, uint32_t cp)
	{
		if (cp <= 0x7Fu)
		{
			dst.push_back(static_cast<char>(cp));
		}
		else if (cp <= 0x7FFu)
		{
			dst.push_back(static_cast<char>(0xC0u | ((cp >> 6) & 0x1Fu)));
			dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
		}
		else if (cp <= 0xFFFFu)
		{
			dst.push_back(static_cast<char>(0xE0u | ((cp >> 12) & 0x0Fu)));
			dst.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
			dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
		}
		else
		{
			dst.push_back(static_cast<char>(0xF0u | ((cp >> 18) & 0x07u)));
			dst.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
			dst.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
			dst.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
		}
	}

	bool ParseString(std::string& out)
	{
		SkipWs();
		if (pos >= s.size() || s[pos] != '"') return false;
		++pos;
		out.clear();
		while (pos < s.size())
		{
			unsigned char c = static_cast<unsigned char>(s[pos++]);
			if (c == '"') return true;
			if (c < 0x20u) return false;
			if (c == '\\')
			{
				if (pos >= s.size()) return false;
				char esc = s[pos++];
				switch (esc)
				{
					case '"': out.push_back('"'); break;
					case '\\': out.push_back('\\'); break;
					case '/': out.push_back('/'); break;
					case 'b': out.push_back('\b'); break;
					case 'f': out.push_back('\f'); break;
					case 'n': out.push_back('\n'); break;
					case 'r': out.push_back('\r'); break;
					case 't': out.push_back('\t'); break;
					case 'u':
					{
						uint32_t cp = 0;
						if (!ParseHex4(cp)) return false;
						if (cp == 0u) return false;
						if (cp >= 0xD800u && cp <= 0xDBFFu)
						{
							if (pos + 2 > s.size() || s[pos] != '\\' || s[pos + 1] != 'u') return false;
							pos += 2;
							uint32_t low = 0;
							if (!ParseHex4(low) || low < 0xDC00u || low > 0xDFFFu) return false;
							cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
						}
						else if (cp >= 0xDC00u && cp <= 0xDFFFu)
						{
							return false;
						}
						AppendUtf8(out, cp);
						break;
					}
					default: return false;
				}
			}
			else
			{
				out.push_back(static_cast<char>(c));
			}
		}
		return false;
	}

	bool ParseInt(int& out)
	{
		SkipWs();
		if (pos >= s.size()) return false;
		size_t start = pos;
		if (s[pos] == '-') ++pos;
		if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') return false;
		if (s[pos] == '0')
		{
			++pos;
			if (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') return false;
		}
		else
		{
			while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') ++pos;
		}
		if (pos < s.size() && (s[pos] == '.' || s[pos] == 'e' || s[pos] == 'E')) return false;
		std::string numStr = s.substr(start, pos - start);
		char* end = nullptr;
		long val = std::strtol(numStr.c_str(), &end, 10);
		if (!end || *end != '\0') return false;
		out = static_cast<int>(val);
		return true;
	}

	bool ParseStringArray(std::vector<std::string>& out)
	{
		out.clear();
		if (!Consume('[')) return false;
		if (Consume(']')) return true;
		while (true)
		{
			std::string item;
			if (!ParseString(item)) return false;
			out.push_back(std::move(item));
			if (Consume(']')) return true;
			if (!Consume(',')) return false;
		}
	}

	bool SkipValue(int depth = 0)
	{
		if (depth > 32) return false;
		SkipWs();
		if (pos >= s.size()) return false;
		char c = s[pos];
		if (c == '"')
		{
			std::string dummy;
			return ParseString(dummy);
		}
		if (c == '{')
		{
			++pos;
			if (Consume('}')) return true;
			while (true)
			{
				std::string k;
				if (!ParseString(k) || !Consume(':') || !SkipValue(depth + 1)) return false;
				if (Consume('}')) return true;
				if (!Consume(',')) return false;
			}
		}
		if (c == '[')
		{
			++pos;
			if (Consume(']')) return true;
			while (true)
			{
				if (!SkipValue(depth + 1)) return false;
				if (Consume(']')) return true;
				if (!Consume(',')) return false;
			}
		}
		if (s.compare(pos, 4, "true") == 0) { pos += 4; return true; }
		if (s.compare(pos, 5, "false") == 0) { pos += 5; return true; }
		if (s.compare(pos, 4, "null") == 0) { pos += 4; return true; }
		if (c == '-' || (c >= '0' && c <= '9'))
		{
			if (s[pos] == '-') ++pos;
			if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') return false;
			if (s[pos] == '0') ++pos;
			else while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') ++pos;
			if (pos < s.size() && s[pos] == '.')
			{
				++pos;
				if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') return false;
				while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') ++pos;
			}
			if (pos < s.size() && (s[pos] == 'e' || s[pos] == 'E'))
			{
				++pos;
				if (pos < s.size() && (s[pos] == '+' || s[pos] == '-')) ++pos;
				if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') return false;
				while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') ++pos;
			}
			return true;
		}
		return false;
	}
};

struct HeadlessTempGuard
{
	fs::path dir;
	~HeadlessTempGuard()
	{
		if (!dir.empty())
		{
			std::error_code ec;
			fs::remove_all(dir, ec);
		}
	}
};

fs::path ResolveNormalizedPath(fs::path const& raw, std::error_code& ec)
{
	fs::path absPath = fs::absolute(raw, ec);
	if (ec) return {};
	fs::path norm = fs::weakly_canonical(absPath, ec);
	if (ec)
	{
		ec.clear();
		return absPath.lexically_normal();
	}
	return norm;
}

bool IsPathStrictlyInside(fs::path const& baseDir, fs::path const& candidate, bool allowEqual = false)
{
	std::error_code ec;
	fs::path baseNorm = ResolveNormalizedPath(baseDir, ec);
	if (ec) return false;
	fs::path candNorm = ResolveNormalizedPath(candidate, ec);
	if (ec) return false;
	if (candNorm == baseNorm) return allowEqual;
	fs::path rel = fs::relative(candNorm, baseNorm, ec);
	if (ec || rel.empty() || rel == ".") return false;
	for (auto const& part : rel)
	{
		if (part == "..") return false;
	}
	return !rel.is_absolute();
}

struct ProjectManifest
{
	int schemaVersion = 1;
	std::string name;
	std::string engineVersion;
	std::string defaultScene;
	std::string gameAssembly;
	std::vector<std::string> packages;
};

bool LoadProjectManifest(fs::path const& projectRoot, ProjectManifest& out, std::string& error)
{
	out = {};
	fs::path manifestPath = projectRoot / "EditorProject.json";
	if (!fs::is_regular_file(manifestPath)) return true;
	std::ifstream in(manifestPath, std::ios::binary);
	if (!in)
	{
		error = "Failed to open EditorProject.json: " + PathToUtf8(manifestPath);
		return false;
	}
	std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	if (text.size() >= 3 &&
		static_cast<unsigned char>(text[0]) == 0xEF &&
		static_cast<unsigned char>(text[1]) == 0xBB &&
		static_cast<unsigned char>(text[2]) == 0xBF)
	{
		text.erase(0, 3);
	}

	StrictJsonParser parser{ text, 0 };
	if (!parser.Consume('{'))
	{
		error = "Malformed EditorProject.json: root must be a JSON object";
		return false;
	}
	if (!parser.Consume('}'))
	{
		std::unordered_set<std::string> seenKeys;
		while (true)
		{
			std::string key;
			if (!parser.ParseString(key) || !parser.Consume(':'))
			{
				error = "Malformed EditorProject.json: expected key/value pair";
				return false;
			}
			if (!seenKeys.insert(key).second)
			{
				error = "Malformed EditorProject.json: duplicate key '" + key + "'";
				return false;
			}
			if (key == "schemaVersion")
			{
				if (!parser.ParseInt(out.schemaVersion) || out.schemaVersion < 1 || out.schemaVersion > 2)
				{
					error = "Malformed EditorProject.json: unsupported schemaVersion (expected 1 or 2)";
					return false;
				}
			}
			else if (key == "name")
			{
				if (!parser.ParseString(out.name))
				{
					error = "Malformed EditorProject.json: 'name' must be a string";
					return false;
				}
			}
			else if (key == "engineVersion")
			{
				if (!parser.ParseString(out.engineVersion))
				{
					error = "Malformed EditorProject.json: 'engineVersion' must be a string";
					return false;
				}
			}
			else if (key == "defaultScene")
			{
				if (!parser.ParseString(out.defaultScene))
				{
					error = "Malformed EditorProject.json: 'defaultScene' must be a string";
					return false;
				}
			}
			else if (key == "gameAssembly")
			{
				if (!parser.ParseString(out.gameAssembly))
				{
					error = "Malformed EditorProject.json: 'gameAssembly' must be a string";
					return false;
				}
			}
			else if (key == "packages")
			{
				if (!parser.ParseStringArray(out.packages))
				{
					error = "Malformed EditorProject.json: 'packages' must be an array of strings";
					return false;
				}
			}
			else
			{
				if (!parser.SkipValue())
				{
					error = "Malformed EditorProject.json: invalid JSON value for key '" + key + "'";
					return false;
				}
			}
			if (parser.Consume('}')) break;
			if (!parser.Consume(','))
			{
				error = "Malformed EditorProject.json: expected ',' or '}'";
				return false;
			}
		}
	}
	parser.SkipWs();
	if (parser.pos != text.size())
	{
		error = "Malformed EditorProject.json: unexpected trailing content";
		return false;
	}

	if (!out.defaultScene.empty())
	{
		fs::path sceneRel = PathFromUtf8(out.defaultScene);
		fs::path assetsDir = projectRoot / L"CAAssets";
		if (sceneRel.empty() || sceneRel.is_absolute() || !IsPathStrictlyInside(assetsDir, assetsDir / sceneRel, false))
		{
			error = "Invalid EditorProject.json: defaultScene must stay strictly inside CAAssets/ ('" + out.defaultScene + "')";
			return false;
		}
	}
	if (out.schemaVersion >= 2 && !out.gameAssembly.empty())
	{
		fs::path asmRel = PathFromUtf8(out.gameAssembly);
		if (asmRel.empty() || asmRel.is_absolute() || !IsPathStrictlyInside(projectRoot, projectRoot / asmRel, false))
		{
			error = "Invalid EditorProject.json (v2): gameAssembly must stay strictly inside project root ('" + out.gameAssembly + "')";
			return false;
		}
	}
	return true;
}

bool ValidateArtifactManifestFile(fs::path const& filePath, std::string& error)
{
	std::ifstream in(filePath, std::ios::binary);
	if (!in)
	{
		error = "Failed to open AssetArtifacts.json: " + PathToUtf8(filePath);
		return false;
	}
	std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	if (text.size() >= 3 &&
		static_cast<unsigned char>(text[0]) == 0xEF &&
		static_cast<unsigned char>(text[1]) == 0xBB &&
		static_cast<unsigned char>(text[2]) == 0xBF)
	{
		text.erase(0, 3);
	}
	StrictJsonParser parser{ text, 0 };
	if (!parser.Consume('{'))
	{
		error = "Malformed AssetArtifacts.json: root must be a JSON object";
		return false;
	}
	bool hasSchemaVersion = false;
	int schemaVersion = 0;
	bool hasEntries = false;
	if (!parser.Consume('}'))
	{
		std::unordered_set<std::string> seenKeys;
		while (true)
		{
			std::string key;
			if (!parser.ParseString(key) || !parser.Consume(':'))
			{
				error = "Malformed AssetArtifacts.json: expected key/value pair";
				return false;
			}
			if (!seenKeys.insert(key).second)
			{
				error = "Malformed AssetArtifacts.json: duplicate key '" + key + "'";
				return false;
			}
			if (key == "schemaVersion")
			{
				if (!parser.ParseInt(schemaVersion) || schemaVersion != 1)
				{
					error = "Malformed AssetArtifacts.json: schemaVersion must be integer 1";
					return false;
				}
				hasSchemaVersion = true;
			}
			else if (key == "entries")
			{
				if (!parser.Consume('['))
				{
					error = "Malformed AssetArtifacts.json: 'entries' must be a JSON array";
					return false;
				}
				if (!parser.Consume(']'))
				{
					while (true)
					{
						parser.SkipWs();
						if (parser.pos >= text.size() || text[parser.pos] != '{' || !parser.SkipValue())
						{
							error = "Malformed AssetArtifacts.json: every element in 'entries' must be a JSON object";
							return false;
						}
						if (parser.Consume(']')) break;
						if (!parser.Consume(','))
						{
							error = "Malformed AssetArtifacts.json: expected ',' or ']' in entries";
							return false;
						}
					}
				}
				hasEntries = true;
			}
			else
			{
				error = "Malformed AssetArtifacts.json: unknown root key '" + key + "'";
				return false;
			}
			if (parser.Consume('}')) break;
			if (!parser.Consume(','))
			{
				error = "Malformed AssetArtifacts.json: expected ',' or '}'";
				return false;
			}
		}
	}
	parser.SkipWs();
	if (parser.pos != text.size())
	{
		error = "Malformed AssetArtifacts.json: unexpected trailing content";
		return false;
	}
	if (!hasSchemaVersion || !hasEntries)
	{
		error = "Malformed AssetArtifacts.json: missing required 'schemaVersion' (1) or 'entries' array";
		return false;
	}
	return true;
}

std::string FileSha256(fs::path const& path)
{
	std::ifstream input(path, std::ios::binary);
	if (!input) return {};
	SHA256 hash;
	char bytes[65536];
	while (input)
	{
		input.read(bytes, sizeof(bytes));
		hash.add(bytes, static_cast<size_t>(input.gcount()));
	}
	if (!input.eof() || input.bad()) return {};
	return hash.getHash();
}

struct ReloadRelease
{
	fs::path assembly;
	fs::path library;
	std::string digest;
};

ReloadRelease TrySelectReloadRelease(fs::path const& projectRoot, std::string const& backend)
{
	auto store = projectRoot / ".cascaded" / "shader-reload" / backend;
	auto marker = store / "current";
	if (!fs::is_regular_file(marker)) return {};
	std::string id, gameHash, libHash, manifestHash, extra;
	std::ifstream stream(marker);
	if (!(stream >> id >> gameHash >> libHash >> manifestHash) || (stream >> extra))
		return {};
	auto root = store / id;
	auto dll = root / "game" / "GameScripts.dll";
	auto lib = root / "CAAssets" / (backend == "vulkan" ? "VulkanShaderLibrary.shLib" : "D3D12ShaderLibrary.shLib");
	auto manifest = graphics_backend::ShaderManifestPath(lib);
	if (!fs::is_regular_file(dll) || !fs::is_regular_file(lib) || !fs::is_regular_file(manifest))
		return {};
	if (FileSha256(dll) != gameHash || FileSha256(lib) != libHash || FileSha256(manifest) != manifestHash)
		return {};
	return { dll, lib, libHash };
}

fs::path ResolveExecutableDir()
{
	wchar_t exe[MAX_PATH]{};
	GetModuleFileNameW(nullptr, exe, MAX_PATH);
	return fs::path(exe).parent_path();
}

fs::path ResolveEngineSdkDir(fs::path const& exeDir)
{
	std::error_code ec;
	auto isSdkRoot = [&](fs::path const& dir) -> bool {
		return !dir.empty() && fs::is_regular_file(dir / "sdk" / "msbuild" / "Cascaded.Game.props", ec);
	};
	if (auto envSdk = EnvTextW(L"CASCADED_ENGINE_SDK"); !envSdk.empty())
	{
		fs::path cand = ResolveNormalizedPath(fs::path(envSdk), ec);
		if (!ec && isSdkRoot(cand)) return cand;
	}
	if (exeDir.has_parent_path())
	{
		fs::path parent = exeDir.parent_path();
		if (isSdkRoot(parent)) return parent;
	}
	fs::path cur = exeDir;
	for (int i = 0; i < 6; ++i)
	{
		if (isSdkRoot(cur)) return cur;
		if (!cur.has_parent_path() || cur == cur.parent_path()) break;
		cur = cur.parent_path();
	}
	return {};
}

fs::path FindEditorConfigsDir(fs::path const& exeDir, fs::path const& sdkRoot)
{
	std::error_code ec;
	if (fs::is_directory(exeDir / "EditorConfigs", ec))
		return exeDir / "EditorConfigs";
	if (!sdkRoot.empty() && fs::is_directory(sdkRoot / "bin" / "EditorConfigs", ec))
		return sdkRoot / "bin" / "EditorConfigs";
	fs::path p = exeDir;
	for (int i = 0; i < 6; ++i)
	{
		if (fs::is_directory(p / "EditorConfigs", ec))
			return p / "EditorConfigs";
		if (!p.has_parent_path() || p == p.parent_path()) break;
		p = p.parent_path();
	}
	if (fs::is_directory("EditorConfigs", ec))
		return fs::absolute("EditorConfigs", ec);
	return exeDir / "EditorConfigs";
}

bool IsCefSubprocess(int argc, char** argv)
{
	for (int i = 1; i < argc; ++i)
	{
		if (argv[i] != nullptr && std::strncmp(argv[i], "--type=", 7) == 0)
			return true;
	}
	return false;
}

int DispatchCefSubprocessIfAny()
{
	HMODULE cefModule = ::LoadLibraryW(L"CefWebView.dll");
	if (cefModule == nullptr) return -1;
	using DispatchFn = int (*)();
	auto dispatch = reinterpret_cast<DispatchFn>(::GetProcAddress(cefModule, "CefWebViewDispatchSubprocess"));
	if (dispatch == nullptr) return -1;
	return dispatch();
}

double ReadSlowFrameThresholdMs()
{
	std::string text = EnvTextA("CASCADED_EDITOR_SLOW_FRAME_MS");
	if (text.empty()) return 100.0;
	char* end = nullptr;
	double value = std::strtod(text.c_str(), &end);
	if (!end || *end != '\0' || !(value > 0.0)) return 100.0;
	return value;
}

bool PathsEquivalentSafe(fs::path const& a, fs::path const& b)
{
	if (a.empty() || b.empty()) return false;
	std::error_code ec;
	bool eq = fs::equivalent(a, b, ec);
	return !ec && eq;
}

struct ModalSizeMoveTracker
{
	HWND hwnd = nullptr;
	WNDPROC prevProc = nullptr;
	bool inModalLoop = false;
	bool sawModalThisFrame = false;

	static constexpr wchar_t const* kPropName = L"CascadedEditorModalSizeMove";

	static LRESULT CALLBACK SubclassProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
	{
		auto* self = reinterpret_cast<ModalSizeMoveTracker*>(::GetPropW(hWnd, kPropName));
		if (self)
		{
			if (msg == WM_ENTERSIZEMOVE)
			{
				self->inModalLoop = true;
				self->sawModalThisFrame = true;
			}
			else if (msg == WM_EXITSIZEMOVE)
			{
				self->inModalLoop = false;
				self->sawModalThisFrame = true;
			}
			WNDPROC next = self->prevProc;
			if (msg == WM_NCDESTROY)
			{
				self->Detach();
			}
			return next ? ::CallWindowProcW(next, hWnd, msg, wParam, lParam)
			            : ::DefWindowProcW(hWnd, msg, wParam, lParam);
		}
		return ::DefWindowProcW(hWnd, msg, wParam, lParam);
	}

	void Attach(HWND target)
	{
		if (!target || hwnd) return;
		hwnd = target;
		::SetPropW(hwnd, kPropName, this);
		prevProc = reinterpret_cast<WNDPROC>(::SetWindowLongPtrW(
			hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&ModalSizeMoveTracker::SubclassProc)));
	}

	void Detach()
	{
		if (!hwnd) return;
		if (prevProc)
		{
			auto const currentProc = ::GetWindowLongPtrW(hwnd, GWLP_WNDPROC);
			if (currentProc == reinterpret_cast<LONG_PTR>(&ModalSizeMoveTracker::SubclassProc))
			{
				::SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(prevProc));
			}
		}
		::RemovePropW(hwnd, kPropName);
		hwnd = nullptr;
		prevProc = nullptr;
	}

	~ModalSizeMoveTracker()
	{
		Detach();
	}
};
} // namespace

int main(int argc, char** argv)
{
	// CEF renderer/gpu/utility helper subprocesses must dispatch and return before any CLI/COM/engine init.
	if (IsCefSubprocess(argc, argv))
	{
		int const cefExit = DispatchCefSubprocessIfAny();
		if (cefExit >= 0) return cefExit;
	}

	std::vector<std::string> const cliArgs = ReadCommandLineArgsUtf8(argc, argv);
	EditorOptions opt;
	std::string parseError;
	if (!ParseArgs(cliArgs, opt, parseError))
	{
		std::cerr << "Error: " << parseError << "\n\n";
		PrintUsage(std::cerr);
		return 2;
	}
	if (opt.help)
	{
		PrintUsage(std::cout);
		return 0;
	}

	std::error_code pathEc;
	fs::path const exeDir = ResolveExecutableDir();
	fs::path const sdkRoot = ResolveEngineSdkDir(exeDir);
	if (!sdkRoot.empty() && EnvTextW(L"CASCADED_ENGINE_SDK").empty())
	{
		SetEnvironmentVariableW(L"CASCADED_ENGINE_SDK", sdkRoot.c_str());
	}

	fs::path projectRoot;
	fs::path resourceRoot;
	bool hasResources = false;
	bool hasAssets = false;
	bool hasProjectManifest = false;
	bool hasArtifactManifest = false;
	if (!opt.projectManager)
	{
		auto isDirSafe = [](fs::path const& p) -> bool {
			std::error_code ec;
			return !p.empty() && fs::is_directory(p, ec) && !ec;
		};
		auto isFileSafe = [](fs::path const& p) -> bool {
			std::error_code ec;
			return !p.empty() && fs::is_regular_file(p, ec) && !ec;
		};
		pathEc.clear();
		projectRoot = ResolveNormalizedPath(PathFromUtf8(opt.projectPath), pathEc);
		resourceRoot = projectRoot / L"CAResources";
		hasResources = !pathEc && isDirSafe(resourceRoot);
		hasAssets = !pathEc && isDirSafe(projectRoot / L"CAAssets");
		hasProjectManifest = !pathEc && isFileSafe(projectRoot / L"EditorProject.json");
		hasArtifactManifest = !pathEc && isFileSafe(projectRoot / L"AssetArtifacts.json");
		bool const validProjectDir = !pathEc && isDirSafe(projectRoot) &&
			(hasResources || (hasAssets && (hasProjectManifest || hasArtifactManifest)));
		if (!validProjectDir)
		{
			std::cerr << "Error: Invalid --project directory '" << opt.projectPath
					  << "' (must exist and contain CAResources/, or sparse CAAssets/ with valid EditorProject.json or AssetArtifacts.json).\n";
			return 1;
		}
		if (opt.importArtifacts && !hasResources)
		{
			std::cerr << "Error: --import-artifacts requires CAResources/ in --project directory '" << opt.projectPath << "'.\n";
			return 1;
		}
	}

	// When running from an assembled standalone Engine SDK (outside the source repo) without an explicit
	// CASCADED_TMP_DIR, redirect temp & CEF cache into a short writable user temp folder so the
	// Engine SDK directory remains strictly read-only, CascadedTemp::Root() never throws, and deep
	// project paths never trip Windows MAX_PATH during headless shader staging.
	bool const isStandaloneSdk = !sdkRoot.empty() && fs::is_regular_file(sdkRoot / "sdk-manifest.json", pathEc);
	if (isStandaloneSdk && EnvTextW(L"CASCADED_TMP_DIR").empty())
	{
		std::error_code tmpEc;
		fs::path sdkTmp;
		if (auto localApp = EnvTextW(L"LOCALAPPDATA"); !localApp.empty())
		{
			sdkTmp = fs::path(localApp) / L"CascadedEngine" / L"tmp";
		}
		else if (!projectRoot.empty())
		{
			sdkTmp = projectRoot / L".cascaded" / L"tmp";
		}
		if (!sdkTmp.empty())
		{
			fs::create_directories(sdkTmp, tmpEc);
			if (!tmpEc)
			{
				SetEnvironmentVariableW(L"CASCADED_TMP_DIR", sdkTmp.c_str());
			}
		}
	}

	fs::path const editorConfigDir = FindEditorConfigsDir(exeDir, sdkRoot);
	ProjectManifest manifest;
	ReloadRelease release;
	std::string initialScene;
	fs::path gameAssembly;
	HeadlessTempGuard headlessGuard;
	fs::path assetRoot;

	if (!opt.projectManager)
	{
		std::string manifestError;
		if (!LoadProjectManifest(projectRoot, manifest, manifestError))
		{
			std::cerr << "Error: " << manifestError << "\n";
			return 1;
		}
		if (hasArtifactManifest && !ValidateArtifactManifestFile(projectRoot / L"AssetArtifacts.json", manifestError))
		{
			std::cerr << "Error: " << manifestError << "\n";
			return 1;
		}
		release = TrySelectReloadRelease(projectRoot, opt.backend);
		initialScene = !opt.sceneKey.empty() ? opt.sceneKey : manifest.defaultScene;
		if (!initialScene.empty())
		{
			fs::path sceneRel = PathFromUtf8(initialScene);
			fs::path assetsDir = projectRoot / L"CAAssets";
			if (sceneRel.empty() || sceneRel.is_absolute() || !IsPathStrictlyInside(assetsDir, assetsDir / sceneRel, false))
			{
				std::cerr << "Error: Scene path must stay strictly inside CAAssets/ ('" << initialScene << "')\n";
				return 1;
			}
		}

		fs::path manifestAssembly;
		if (!manifest.gameAssembly.empty())
		{
			std::error_code candEc;
			fs::path candidate = ResolveNormalizedPath(projectRoot / PathFromUtf8(manifest.gameAssembly), candEc);
			if (!candEc && !candidate.empty() && fs::is_regular_file(candidate, candEc))
				manifestAssembly = candidate;
		}

		// Resolve project GameScripts.dll in deterministic priority order.
		// Whenever a caller override or newer manifest assembly overrides a cached ReloadRelease,
		// invalidate BOTH release.assembly AND release.library atomically to prevent DLL/shLib split-brain.
		if (!opt.assemblyPath.empty())
		{
			std::error_code asmEc;
			gameAssembly = ResolveNormalizedPath(PathFromUtf8(opt.assemblyPath), asmEc);
			if (asmEc || gameAssembly.empty() || !fs::is_regular_file(gameAssembly, asmEc))
			{
				std::cerr << "Error: --assembly file not found: " << opt.assemblyPath << "\n";
				return 1;
			}
			if (!PathsEquivalentSafe(gameAssembly, release.assembly))
				release = {};
		}
		else if (auto envAsm = EnvTextW(L"CASCADED_GAME_ASSEMBLY"); !envAsm.empty() && fs::is_regular_file(fs::path(envAsm), pathEc))
		{
			gameAssembly = fs::path(envAsm);
			if (!PathsEquivalentSafe(gameAssembly, release.assembly))
				release = {};
		}
		else if (!release.assembly.empty())
		{
			bool manifestNewer = false;
			if (!manifestAssembly.empty())
			{
				std::error_code mEc, rEc;
				auto const mTime = fs::last_write_time(manifestAssembly, mEc);
				auto const rTime = fs::last_write_time(release.assembly, rEc);
				if (!mEc && !rEc && mTime > rTime)
					manifestNewer = true;
			}
			if (manifestNewer)
			{
				gameAssembly = manifestAssembly;
				release = {};
			}
			else
			{
				gameAssembly = release.assembly;
			}
		}
		else if (!manifestAssembly.empty())
		{
			gameAssembly = manifestAssembly;
		}
		else if (!manifest.gameAssembly.empty())
		{
			std::cerr << "Warning: EditorProject.json gameAssembly not found (" << PathToUtf8(projectRoot / PathFromUtf8(manifest.gameAssembly))
					  << "); starting editor without prebuilt game assembly.\n";
		}
		if (gameAssembly.empty())
		{
			fs::path fixtureCandidate = exeDir.parent_path() / "render-fixtures" / projectRoot.filename() / "GameScripts.dll";
			if (fs::is_regular_file(fixtureCandidate, pathEc))
				gameAssembly = fixtureCandidate;
		}

		// Unattended real C# asset import mode (ASSET-06 D6): runs without GPU/Window/CEF/ImGui,
		// invokes registered C# importers (built-in + loaded game/package assemblies), writes
		// projectRoot/CAAssets/ + projectRoot/AssetArtifacts.json, and optionally pushes to DDC.
		if (opt.importArtifacts)
		{
			std::error_code importEc;
			assetRoot = projectRoot / L"CAAssets";
			fs::create_directories(assetRoot, importEc);

			SetEnvironmentVariableA("CASCADED_EDITOR", nullptr);
			SetEnvironmentVariableA("CASCADED_EDITOR_PROJECT_MANAGER", nullptr);
			SetEnvironmentVariableA("CASCADED_EDITOR_IMPORT_ARTIFACTS", "1");
			SetEnvironmentVariableA("CASCADED_EDITOR_IMPORT_PUSH_CACHE", opt.pushCache ? "1" : nullptr);
			SetEnvironmentVariableA("CASCADED_ASSET_WRITE_MANIFEST", "1");
			SetEnvironmentVariableW(L"CASCADED_EDITOR_PROJECT_ROOT", projectRoot.c_str());
			SetEnvironmentVariableW(L"CASCADED_MOUNTED_PROJECT_ROOT", projectRoot.c_str());
			if (!gameAssembly.empty())
			{
				SetEnvironmentVariableW(L"CASCADED_GAME_ASSEMBLY", gameAssembly.c_str());
				SetEnvironmentVariableA("CASCADED_GAME_ASSEMBLY_OPTIONAL", nullptr);
			}
			else
			{
				SetEnvironmentVariableW(L"CASCADED_GAME_ASSEMBLY", nullptr);
				SetEnvironmentVariableA("CASCADED_GAME_ASSEMBLY_OPTIONAL", "1");
			}

			std::cout << "[CascadedEditor] mode=import-artifacts project=" << PathToUtf8(projectRoot)
					  << " pushCache=" << (opt.pushCache ? 1 : 0)
					  << " assembly=" << (gameAssembly.empty() ? "(none)" : PathToUtf8(gameAssembly))
					  << std::endl;

			cacore::CAModuleManager importModules;
			cacore::IModuleManager* pImportModules = &importModules;
			CA_ADD_MODULE(pImportModules, ThreadManager);
			CA_ADD_MODULE(pImportModules, IOManager_FS);
			CA_ADD_MODULE(pImportModules, CAGeneralReourceSystem);
			CA_ADD_MODULE(pImportModules, CSharpHost);
			pImportModules->LinkModules();

			auto* pResources = pImportModules->GetInstance<resource_management::ResourceManagingSystem>();
			auto* pScriptHost = pImportModules->GetInstance<cs_script::IScriptHost>();
			if (!pResources || !pScriptHost || !pScriptHost->IsAvailable())
			{
				std::cerr << "Error: Failed to initialize modules for --import-artifacts."
						  << (pScriptHost && !pScriptHost->IsAvailable() ? std::string(" ScriptHost: ") + pScriptHost->LastError() : "")
						  << "\n";
				return 1;
			}
			pResources->SetResourceRootPath(PathToGenericUtf8(assetRoot));
			int32_t rc = pScriptHost->Tick(0.016);
			int importExit = 0;
			if (rc < 0)
			{
				std::cerr << "Error: --import-artifacts failed: " << pScriptHost->LastError() << "\n";
				importExit = 1;
			}
			pScriptHost->Shutdown();
			return importExit;
		}

		// Headless runs place CAAssets and its sibling CAAssets.shader-manifests under one RAII temp folder.
		// Mirror persistent runtime assets from projectRoot/CAAssets (e.g. .scene, .cue, .aud, .rml, .rcss)
		// so headless smoke tests can open the real project scene & assets without dirtying the workspace CAAssets/.
		// In sourceless projects (no CAResources/Shaders), preserve precompiled .shLib and CAAssets.shader-manifests/.
		std::error_code ec;
		bool const hasShaderSources = hasResources && fs::is_directory(resourceRoot / L"Shaders", ec);
		if (opt.headlessFrames > 0)
		{
			headlessGuard.dir = cacore::CascadedTemp::Root() / ("ed-" + std::to_string(GetCurrentProcessId()));
			assetRoot = headlessGuard.dir / "CAAssets";
			fs::create_directories(assetRoot, ec);
			fs::path const srcAssets = projectRoot / "CAAssets";
			if (fs::is_directory(srcAssets, ec))
			{
				std::error_code iterEc;
				for (fs::recursive_directory_iterator it(srcAssets, fs::directory_options::skip_permission_denied, iterEc), end;
					 it != end; it.increment(iterEc))
				{
					if (iterEc) break;
					fs::path const entryPath = it->path();
					if (it->is_symlink(iterEc)) continue;
					fs::path const rel = fs::relative(entryPath, srcAssets, iterEc);
					if (iterEc || rel.empty()) continue;
					if (it->is_directory(iterEc))
					{
						fs::create_directories(assetRoot / rel, iterEc);
						continue;
					}
					if (!it->is_regular_file(iterEc)) continue;
					std::string ext = PathToUtf8(entryPath.extension());
					std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
					if (ext == ".shlib" && hasShaderSources) continue; // Recompiled cleanly into isolated temp folder when shader sources exist.
					fs::path const dstFile = assetRoot / rel;
					fs::create_directories(dstFile.parent_path(), iterEc);
					fs::copy_file(entryPath, dstFile, fs::copy_options::overwrite_existing, iterEc);
				}
			}
			if (!hasShaderSources)
			{
				fs::path const srcManifests = projectRoot / "CAAssets.shader-manifests";
				fs::path const dstManifests = headlessGuard.dir / "CAAssets.shader-manifests";
				if (fs::is_directory(srcManifests, ec))
				{
					std::error_code iterEc;
					for (fs::recursive_directory_iterator it(srcManifests, fs::directory_options::skip_permission_denied, iterEc), end;
						 it != end; it.increment(iterEc))
					{
						if (iterEc) break;
						fs::path const entryPath = it->path();
						if (it->is_symlink(iterEc)) continue;
						fs::path const rel = fs::relative(entryPath, srcManifests, iterEc);
						if (iterEc || rel.empty()) continue;
						if (it->is_directory(iterEc))
						{
							fs::create_directories(dstManifests / rel, iterEc);
							continue;
						}
						if (!it->is_regular_file(iterEc)) continue;
						fs::path const dstFile = dstManifests / rel;
						fs::create_directories(dstFile.parent_path(), iterEc);
						fs::copy_file(entryPath, dstFile, fs::copy_options::overwrite_existing, iterEc);
					}
				}
			}
		}
		else
		{
			assetRoot = projectRoot / "CAAssets";
			fs::create_directories(assetRoot, ec);
		}
	}

	// Configure editor environment before CSharpHost boots.
	SetEnvironmentVariableA("CASCADED_EDITOR", "1");
	SetEnvironmentVariableA("CASCADED_EDITOR_UI", "imgui");
	SetEnvironmentVariableA("CASCADED_EDITOR_PROJECT_MANAGER", opt.projectManager ? "1" : nullptr);
	SetEnvironmentVariableA("CASCADED_EDITOR_BACKEND", opt.backend.c_str());
	SetEnvironmentVariableA("CASCADED_EDITOR_HEADLESS", opt.headlessFrames > 0 ? "1" : nullptr);
	SetEnvironmentVariableA("CASCADED_IMGUI_DOCKING_FRAME", "1");
	SetEnvironmentVariableA("CASCADED_IMGUI_CJK_FONT", "1");
	SetEnvironmentVariableA("CASCADED_EDITOR_SOURCE_DISPLAY", opt.projectManager ? "off" : "on");
	SetEnvironmentVariableA("CASCADED_EDITOR_STOP", nullptr);
	SetEnvironmentVariableA("CASCADED_EDITOR_EXIT_REQUEST", nullptr);
	SetEnvironmentVariableA("CASCADED_EDITOR_UI_HANDLE", nullptr);
	SetEnvironmentVariableA("CASCADED_PROJECT_SHADER_STATUS", nullptr);
	SetEnvironmentVariableW(L"CASCADED_REJECTED_PROJECT_SHADER_PATH", nullptr);
	if (opt.projectManager)
	{
		SetEnvironmentVariableW(L"CASCADED_EDITOR_PROJECT_ROOT", nullptr);
		SetEnvironmentVariableW(L"CASCADED_MOUNTED_PROJECT_ROOT", nullptr);
		SetEnvironmentVariableW(L"CASCADED_GAME_ASSEMBLY", nullptr);
		SetEnvironmentVariableA("CASCADED_GAME_ASSEMBLY_OPTIONAL", nullptr);
		SetEnvironmentVariableA("CASCADED_EDITOR_INITIAL_SCENE", nullptr);
	}
	else
	{
		SetEnvironmentVariableW(L"CASCADED_EDITOR_PROJECT_ROOT", projectRoot.c_str());
		SetEnvironmentVariableW(L"CASCADED_MOUNTED_PROJECT_ROOT", projectRoot.c_str());
		if (!gameAssembly.empty())
		{
			SetEnvironmentVariableW(L"CASCADED_GAME_ASSEMBLY", gameAssembly.c_str());
			SetEnvironmentVariableA("CASCADED_GAME_ASSEMBLY_OPTIONAL", nullptr);
		}
		else
		{
			SetEnvironmentVariableW(L"CASCADED_GAME_ASSEMBLY", nullptr);
			bool const hasGameProject = fs::is_regular_file(projectRoot / "Scripting" / "Game" / "Cascaded.Game.csproj", pathEc);
			SetEnvironmentVariableA("CASCADED_GAME_ASSEMBLY_OPTIONAL", hasGameProject ? "1" : nullptr);
		}

		if (!initialScene.empty())
			SetEnvironmentVariableW(L"CASCADED_EDITOR_INITIAL_SCENE", Utf8ToWide(initialScene).c_str());
		else
			SetEnvironmentVariableW(L"CASCADED_EDITOR_INITIAL_SCENE", nullptr);
	}

	// Enable VSync by default in visible interactive mode (unless explicitly overridden).
	if (opt.headlessFrames == 0 && EnvTextA("CASCADED_VSYNC").empty() && EnvTextA("CASCADED_DISABLE_VSYNC") != "1")
	{
		SetEnvironmentVariableA("CASCADED_VSYNC", "1");
	}

	// Pick a non-conflicting local editor service port if caller did not specify one.
	if (EnvTextA("CASCADED_EDITOR_PORT").empty())
	{
		int defaultPort = 18500 + static_cast<int>(GetCurrentProcessId() % 500);
		SetEnvironmentVariableA("CASCADED_EDITOR_PORT", std::to_string(defaultPort).c_str());
	}

	if (opt.projectManager)
	{
		std::cout << "[CascadedEditor] mode=project-manager backend=" << opt.backend
				  << " size=" << opt.width << "x" << opt.height
				  << " headless=" << opt.headlessFrames << std::endl;
	}
	else
	{
		std::cout << "[CascadedEditor] project=" << PathToUtf8(projectRoot)
				  << " backend=" << opt.backend
				  << " assembly=" << (gameAssembly.empty() ? "(none)" : PathToUtf8(gameAssembly))
				  << " scene=" << (initialScene.empty() ? "(none)" : initialScene)
				  << " headless=" << opt.headlessFrames << std::endl;
	}

	int exitCode = 0;
	{
		cacore::CAModuleManager moduleManager;
		cacore::IModuleManager* pModuleManager = &moduleManager;
		CA_ADD_MODULE(pModuleManager, ProfilerRuntime);
		CA_ADD_MODULE(pModuleManager, ThreadManager);
		if (opt.backend == "d3d12")
		{
			CA_ADD_MODULE(pModuleManager, D3D12RenderBackend);
		}
		else
		{
			CA_ADD_MODULE(pModuleManager, VulkanRenderBackend);
		}

		CA_ADD_MODULE(pModuleManager, ShaderCompilerSlang);
		CA_ADD_MODULE(pModuleManager, WindowSystem);
		CA_ADD_MODULE(pModuleManager, IOManager_FS);
		CA_ADD_MODULE(pModuleManager, CAGeneralReourceSystem);
		CA_ADD_MODULE(pModuleManager, IMGUIContext);
		CA_ADD_MODULE(pModuleManager, CSharpHost);
		if (!opt.projectManager)
		{
			CA_ADD_MODULE(pModuleManager, CefWebView);
		}

		pModuleManager->LinkModules();

		auto* pProfilerRuntime = pModuleManager->GetInstance<caprof::IRuntime>();
		caprof::Bind(pProfilerRuntime);
		fs::path defaultProfDir;
		if (opt.projectManager)
		{
			try
			{
				defaultProfDir = cacore::CascadedTemp::Root() / L"profiles";
			}
			catch (...)
			{
				std::error_code profEc;
				fs::path const localApp = EnvTextW(L"LOCALAPPDATA");
				defaultProfDir = !localApp.empty()
					? (localApp / L"CascadedEngine" / L"profiles")
					: (fs::temp_directory_path(profEc) / L"CascadedEngine" / L"profiles");
			}
		}
		else
		{
			defaultProfDir = projectRoot / L".cascaded" / L"profiles";
		}
		EditorProfilerControl profilerControl(pProfilerRuntime, exeDir, defaultProfDir);

		auto* pThreadManager = pModuleManager->GetInstance<thread_management::CThreadManager>();
		auto* pBackend = pModuleManager->GetInstance<graphics_backend::CRenderBackend>();
		auto* pWindowSystem = pModuleManager->GetInstance<cawindow::IWindowSystem>();
		auto* pImGui = pModuleManager->GetInstance<imgui_display::IMGUIContext>();
		auto* pResources = pModuleManager->GetInstance<resource_management::ResourceManagingSystem>();
		auto* pImporter = pModuleManager->GetInstance<resource_management::ResourceImportingSystem>();
		auto* pScriptHost = pModuleManager->GetInstance<cs_script::IScriptHost>();

		if (!pThreadManager || !pBackend || !pWindowSystem || !pImGui || !pResources || !pImporter || !pScriptHost || !pScriptHost->IsAvailable())
		{
			std::cerr << "Error: Core engine/editor modules failed to initialize."
					  << (pScriptHost && !pScriptHost->IsAvailable() ? std::string(" ScriptHost: ") + pScriptHost->LastError() : "")
					  << "\n";
			return 1;
		}

		if (!opt.projectManager)
		{
			pResources->SetResourceRootPath(PathToGenericUtf8(assetRoot));
		}

		auto* mounts = dynamic_cast<graphics_backend::IShaderLibraryMounts*>(pBackend);
		if (!mounts)
		{
			std::cerr << "Error: Render backend does not implement IShaderLibraryMounts.\n";
			return 1;
		}

		std::string const libFilename = (opt.backend == "vulkan") ? "VulkanShaderLibrary.shLib" : "D3D12ShaderLibrary.shLib";
		fs::path const editorShaderLib = exeDir / "EditorShaders" / libFilename;
		auto uiMount = mounts->MountShaderLibrary("Editor", editorShaderLib, graphics_backend::ShaderManifestPath(editorShaderLib));
		if (!uiMount)
		{
			std::cerr << "Error: Failed to mount EditorShaders (" << PathToUtf8(editorShaderLib) << "): " << uiMount.error << "\n";
			return 1;
		}
		ShaderInfo uiShader;
		uiShader.path = "Editor::Shaders/Imgui";

		// Scan & mount optional project shaders (skipped in Project Manager mode).
		if (!opt.projectManager)
		{
			if (release.library.empty() && hasResources)
				pImporter->ScanSourceDirectory(PathToGenericUtf8(resourceRoot));
			fs::path const projectShaderLib = release.library.empty() ? (assetRoot / libFilename) : release.library;
			std::string shaderDiag = mounts->ProjectImportError();
			if (fs::is_regular_file(projectShaderLib) || fs::is_regular_file(graphics_backend::ShaderManifestPath(projectShaderLib)) || !shaderDiag.empty())
			{
				auto projectMount = mounts->MountShaderLibrary("Project", projectShaderLib, graphics_backend::ShaderManifestPath(projectShaderLib));
				if (!projectMount)
				{
					shaderDiag += "\n" + projectMount.error;
					std::cerr << "[CascadedEditor] Project shader mount warning: " << shaderDiag << "\n";
					SetEnvironmentVariableW(L"CASCADED_REJECTED_PROJECT_SHADER_PATH", projectShaderLib.c_str());
				}
				else
				{
					SetEnvironmentVariableW(L"CASCADED_REJECTED_PROJECT_SHADER_PATH", nullptr);
				}
				if (!shaderDiag.empty())
					SetEnvironmentVariableW(L"CASCADED_PROJECT_SHADER_STATUS", Utf8ToWide(shaderDiag).c_str());
			}
		}

		bool const showWindow = (opt.headlessFrames == 0);
		if (opt.noActivate || opt.backgroundInput)
		{
			if (auto* winEnum = dynamic_cast<cawindow::IWindowEnumeration*>(pWindowSystem))
				winEnum->SetNoActivateMode(true);
		}
		std::string const title = opt.projectManager
			? ("CascadedEditor - Project Manager [" + opt.backend + "]")
			: ("CascadedEditor - " + PathToUtf8(projectRoot.filename()) + " [" + opt.backend + "]");
		auto weakWin = pWindowSystem->NewWindow(opt.width, opt.height, title, showWindow, showWindow && !opt.noActivate);
		auto window = weakWin.lock();
		if (!window)
		{
			std::cerr << "Error: Failed to create main editor window.\n";
			return 1;
		}

		pScriptHost->SetInterfaceInstance(kBindingInterfaceIdcawindow__IWindow, "Window", window.get());
		pScriptHost->SetInterfaceInstance(kBindingInterfaceIdcawindow__IWindowSystem, "WindowSystem_GLFW", pWindowSystem);
		pScriptHost->SetInterfaceInstance(kBindingInterfaceIdcs_script__IProfilerControl, nullptr, &profilerControl);

		// CLI-01: Self-registering engine command bus + local Named Pipe JSON-RPC server.
		auto commandRegistry = cacmd::CreateCommandRegistry();
		cacmd::ScriptCommandBusAdapter commandBusAdapter(commandRegistry);
		pScriptHost->SetInterfaceInstance(kBindingInterfaceIdcs_script__ICommandBus, nullptr, &commandBusAdapter);

		// Register native profiler control commands (owned by Editor host).
		std::vector<cacmd::CommandRegistration> nativeCmdGuards;
		{
			cacmd::CommandSpec st;
			st.name = "profiler.status";
			st.description = "Query built-in profiler capture availability, state, and drop statistics.";
			st.thread = cacmd::ECommandThread::AnyThread;
			st.flags = cacmd::ECommandFlags::ReadOnly | cacmd::ECommandFlags::EditorOnly;
			st.ownerTag = "editor.native";
			nativeCmdGuards.emplace_back(commandRegistry, commandRegistry->RegisterCommand(
				st, [&profilerControl](std::string const&) {
					castl::string s = profilerControl.StatusJson();
					return cacmd::CommandResult::Ok(std::string(s.c_str(), s.size()));
				}));

			auto parseJsonStringField = [](std::string const& jsonText, char const* key, std::string& outVal, bool& found) -> bool {
				found = false;
				std::string needle = std::string("\"") + key + "\"";
				size_t pos = jsonText.find(needle);
				if (pos == std::string::npos) return true;
				size_t colon = jsonText.find(':', pos + needle.size());
				if (colon == std::string::npos) return false;
				size_t i = colon + 1;
				while (i < jsonText.size() && (jsonText[i] == ' ' || jsonText[i] == '\t' || jsonText[i] == '\r' || jsonText[i] == '\n')) ++i;
				if (i >= jsonText.size() || jsonText[i] != '"') return false;
				++i;
				outVal.clear();
				while (i < jsonText.size())
				{
					char c = jsonText[i++];
					if (c == '"') { found = true; return true; }
					if (c != '\\') { outVal.push_back(c); continue; }
					if (i >= jsonText.size()) return false;
					char e = jsonText[i++];
					switch (e)
					{
					case '"': outVal.push_back('"'); break;
					case '\\': outVal.push_back('\\'); break;
					case '/': outVal.push_back('/'); break;
					case 'b': outVal.push_back('\b'); break;
					case 'f': outVal.push_back('\f'); break;
					case 'n': outVal.push_back('\n'); break;
					case 'r': outVal.push_back('\r'); break;
					case 't': outVal.push_back('\t'); break;
					case 'u':
					{
						if (i + 4 > jsonText.size()) return false;
						uint32_t cp = 0;
						for (int k = 0; k < 4; ++k)
						{
							char h = jsonText[i++];
							cp <<= 4;
							if (h >= '0' && h <= '9') cp |= static_cast<uint32_t>(h - '0');
							else if (h >= 'a' && h <= 'f') cp |= static_cast<uint32_t>(10 + h - 'a');
							else if (h >= 'A' && h <= 'F') cp |= static_cast<uint32_t>(10 + h - 'A');
							else return false;
						}
						if (cp < 0x80u) outVal.push_back(static_cast<char>(cp));
						else if (cp < 0x800u) { outVal.push_back(static_cast<char>(0xC0u | (cp >> 6))); outVal.push_back(static_cast<char>(0x80u | (cp & 0x3Fu))); }
						else { outVal.push_back(static_cast<char>(0xE0u | (cp >> 12))); outVal.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu))); outVal.push_back(static_cast<char>(0x80u | (cp & 0x3Fu))); }
						break;
					}
					default: return false;
					}
				}
				return false;
			};
			auto parseJsonInt64Field = [](std::string const& jsonText, char const* key, int64_t& outVal, bool& found) -> bool {
				found = false;
				std::string needle = std::string("\"") + key + "\"";
				size_t pos = jsonText.find(needle);
				if (pos == std::string::npos) return true;
				size_t colon = jsonText.find(':', pos + needle.size());
				if (colon == std::string::npos) return false;
				char const* start = jsonText.c_str() + colon + 1;
				while (*start == ' ' || *start == '\t' || *start == '\r' || *start == '\n') ++start;
				char* endPtr = nullptr;
				errno = 0;
				long long v = std::strtoll(start, &endPtr, 10);
				if (endPtr == start || errno == ERANGE) return false;
				found = true;
				outVal = static_cast<int64_t>(v);
				return true;
			};

			cacmd::CommandSpec startSpec;
			startSpec.name = "profiler.start";
			startSpec.description = "Start a built-in profiler capture to an optional .capf path.";
			startSpec.thread = cacmd::ECommandThread::MainThread;
			startSpec.flags = cacmd::ECommandFlags::Mutating | cacmd::ECommandFlags::EditorOnly;
			startSpec.ownerTag = "editor.native";
			startSpec.params.push_back({ "path", cacmd::EParamType::String, false, "\"\"", "Optional output .capf file path." });
			startSpec.params.push_back({ "maxBytes", cacmd::EParamType::Int64, false, "16777216", "Optional memory budget in bytes (> 0)." });
			nativeCmdGuards.emplace_back(commandRegistry, commandRegistry->RegisterCommand(
				startSpec, [&profilerControl, parseJsonStringField, parseJsonInt64Field](std::string const& args) {
					std::string outPath;
					bool hasPath = false;
					if (!parseJsonStringField(args, "path", outPath, hasPath))
						return cacmd::CommandResult::Error("E_CMD_INVALID_ARGS", "Invalid string parameter 'path'");
					uint64_t maxBytes = 16ull * 1024ull * 1024ull;
					int64_t rawMaxBytes = 0;
					bool hasMaxBytes = false;
					if (!parseJsonInt64Field(args, "maxBytes", rawMaxBytes, hasMaxBytes))
						return cacmd::CommandResult::Error("E_CMD_INVALID_ARGS", "Invalid int64 parameter 'maxBytes'");
					if (hasMaxBytes)
					{
						if (rawMaxBytes <= 0)
							return cacmd::CommandResult::Error("E_CMD_INVALID_ARGS", "Parameter 'maxBytes' must be > 0");
						maxBytes = static_cast<uint64_t>(rawMaxBytes);
					}
					bool ok = profilerControl.StartCapture(outPath, maxBytes);
					castl::string status = profilerControl.StatusJson();
					if (!ok)
						return cacmd::CommandResult::Error("E_PROFILER_START_FAILED", std::string(status.c_str(), status.size()));
					return cacmd::CommandResult::Ok(std::string(status.c_str(), status.size()));
				}));

			cacmd::CommandSpec stopSpec;
			stopSpec.name = "profiler.stop";
			stopSpec.description = "Stop active built-in profiler capture and queue out-of-frame drain/seal.";
			stopSpec.thread = cacmd::ECommandThread::MainThread;
			stopSpec.flags = cacmd::ECommandFlags::Mutating | cacmd::ECommandFlags::EditorOnly;
			stopSpec.ownerTag = "editor.native";
			stopSpec.params.push_back({ "timeoutMs", cacmd::EParamType::Int64, false, "3000", "Drain timeout in milliseconds (> 0)." });
			nativeCmdGuards.emplace_back(commandRegistry, commandRegistry->RegisterCommand(
				stopSpec, [&profilerControl, parseJsonInt64Field](std::string const& args) {
					uint32_t timeoutMs = 3000u;
					int64_t rawTimeout = 0;
					bool hasTimeout = false;
					if (!parseJsonInt64Field(args, "timeoutMs", rawTimeout, hasTimeout))
						return cacmd::CommandResult::Error("E_CMD_INVALID_ARGS", "Invalid int64 parameter 'timeoutMs'");
					if (hasTimeout)
					{
						if (rawTimeout <= 0 || rawTimeout > 600000)
							return cacmd::CommandResult::Error("E_CMD_INVALID_ARGS", "Parameter 'timeoutMs' must be in 1..600000");
						timeoutMs = static_cast<uint32_t>(rawTimeout);
					}
					bool ok = profilerControl.StopCapture(timeoutMs);
					castl::string status = profilerControl.StatusJson();
					if (!ok)
						return cacmd::CommandResult::Error("E_PROFILER_STOP_FAILED", std::string(status.c_str(), status.size()));
					return cacmd::CommandResult::Ok(std::string(status.c_str(), status.size()));
				}));

			// Opt-in background non-activating input & window channel (registered ONLY when --background-input is set).
			if (opt.backgroundInput)
			{
				auto parseJsonDoubleField = [](std::string const& jsonText, char const* key, double& outVal, bool& found) -> bool {
					found = false;
					std::string needle = std::string("\"") + key + "\"";
					size_t pos = jsonText.find(needle);
					if (pos == std::string::npos) return true;
					size_t colon = jsonText.find(':', pos + needle.size());
					if (colon == std::string::npos) return false;
					char const* start = jsonText.c_str() + colon + 1;
					while (*start == ' ' || *start == '\t' || *start == '\r' || *start == '\n') ++start;
					char* endPtr = nullptr;
					errno = 0;
					double v = std::strtod(start, &endPtr);
					if (endPtr == start || errno == ERANGE || !std::isfinite(v)) return false;
					found = true;
					outVal = v;
					return true;
				};
				auto parseJsonBoolField = [](std::string const& jsonText, char const* key, bool& outVal, bool& found) -> bool {
					found = false;
					std::string needle = std::string("\"") + key + "\"";
					size_t pos = jsonText.find(needle);
					if (pos == std::string::npos) return true;
					size_t colon = jsonText.find(':', pos + needle.size());
					if (colon == std::string::npos) return false;
					size_t i = colon + 1;
					while (i < jsonText.size() && (jsonText[i] == ' ' || jsonText[i] == '\t' || jsonText[i] == '\r' || jsonText[i] == '\n')) ++i;
					if (jsonText.compare(i, 4, "true") == 0) { found = true; outVal = true; return true; }
					if (jsonText.compare(i, 5, "false") == 0) { found = true; outVal = false; return true; }
					return false;
				};
				auto* inputEndpoint = dynamic_cast<cawindow::WindowInputEndpoint*>(window.get());
				uint32_t const bgFlags = cacmd::ECommandFlags::Mutating | cacmd::ECommandFlags::EditorOnly | cacmd::ECommandFlags::DevOnly;

				// input.mouse_move
				{
					cacmd::CommandSpec spec;
					spec.name = "input.mouse_move";
					spec.description = "Inject a client-space mouse move event into the isolated background input channel.";
					spec.thread = cacmd::ECommandThread::MainThread;
					spec.flags = bgFlags;
					spec.ownerTag = "editor.bg_input";
					spec.params.push_back({ "x", cacmd::EParamType::Double, true, "0", "Client-space X coordinate." });
					spec.params.push_back({ "y", cacmd::EParamType::Double, true, "0", "Client-space Y coordinate." });
					spec.params.push_back({ "mods", cacmd::EParamType::Int64, false, "0", "Optional GLFW modifier bitmask." });
					nativeCmdGuards.emplace_back(commandRegistry, commandRegistry->RegisterCommand(
						spec, [inputEndpoint, parseJsonDoubleField, parseJsonInt64Field](std::string const& args) {
							if (!inputEndpoint) return cacmd::CommandResult::Error("E_INPUT_UNAVAILABLE", "WindowInputEndpoint unavailable");
							double x = 0.0, y = 0.0;
							int64_t mods = 0;
							bool fx = false, fy = false, fm = false;
							if (!parseJsonDoubleField(args, "x", x, fx) || !fx ||
								!parseJsonDoubleField(args, "y", y, fy) || !fy ||
								!parseJsonInt64Field(args, "mods", mods, fm))
								return cacmd::CommandResult::Error("E_CMD_INVALID_ARGS", "Invalid x/y/mods for input.mouse_move");
							cawindow::WindowEvent ev{ cawindow::InputKind::Move };
							ev.x = static_cast<float>(x);
							ev.y = static_cast<float>(y);
							ev.mods = static_cast<int>(mods);
							inputEndpoint->QueueInput(std::move(ev));
							return cacmd::CommandResult::Ok("{\"queued\":true}");
						}));
				}
				// input.mouse_button
				{
					cacmd::CommandSpec spec;
					spec.name = "input.mouse_button";
					spec.description = "Inject a client-space mouse button down/up event into the isolated background input channel.";
					spec.thread = cacmd::ECommandThread::MainThread;
					spec.flags = bgFlags;
					spec.ownerTag = "editor.bg_input";
					spec.params.push_back({ "button", cacmd::EParamType::Int64, false, "0", "Mouse button (0=left, 1=right, 2=middle)." });
					spec.params.push_back({ "action", cacmd::EParamType::String, true, "\"down\"", "Action: down or up." });
					spec.params.push_back({ "x", cacmd::EParamType::Double, true, "0", "Client-space X coordinate." });
					spec.params.push_back({ "y", cacmd::EParamType::Double, true, "0", "Client-space Y coordinate." });
					spec.params.push_back({ "mods", cacmd::EParamType::Int64, false, "0", "Optional GLFW modifier bitmask." });
					nativeCmdGuards.emplace_back(commandRegistry, commandRegistry->RegisterCommand(
						spec, [inputEndpoint, parseJsonStringField, parseJsonDoubleField, parseJsonInt64Field](std::string const& args) {
							if (!inputEndpoint) return cacmd::CommandResult::Error("E_INPUT_UNAVAILABLE", "WindowInputEndpoint unavailable");
							int64_t button = 0, mods = 0;
							double x = 0.0, y = 0.0;
							std::string action;
							bool fb = false, fa = false, fx = false, fy = false, fm = false;
							if (!parseJsonInt64Field(args, "button", button, fb) || button < 0 || button > 7 ||
								!parseJsonStringField(args, "action", action, fa) || !fa || (action != "down" && action != "up") ||
								!parseJsonDoubleField(args, "x", x, fx) || !fx ||
								!parseJsonDoubleField(args, "y", y, fy) || !fy ||
								!parseJsonInt64Field(args, "mods", mods, fm))
								return cacmd::CommandResult::Error("E_CMD_INVALID_ARGS", "Invalid parameters for input.mouse_button");
							cawindow::WindowEvent ev{ cawindow::InputKind::Button };
							ev.key = static_cast<int>(button);
							ev.action = (action == "down") ? 1 : 0;
							ev.x = static_cast<float>(x);
							ev.y = static_cast<float>(y);
							ev.mods = static_cast<int>(mods);
							inputEndpoint->QueueInput(std::move(ev));
							return cacmd::CommandResult::Ok("{\"queued\":true}");
						}));
				}
				// input.mouse_wheel
				{
					cacmd::CommandSpec spec;
					spec.name = "input.mouse_wheel";
					spec.description = "Inject a client-space mouse wheel scroll event into the isolated background input channel.";
					spec.thread = cacmd::ECommandThread::MainThread;
					spec.flags = bgFlags;
					spec.ownerTag = "editor.bg_input";
					spec.params.push_back({ "dx", cacmd::EParamType::Double, false, "0", "Horizontal scroll delta (notches)." });
					spec.params.push_back({ "dy", cacmd::EParamType::Double, true, "0", "Vertical scroll delta (notches)." });
					spec.params.push_back({ "x", cacmd::EParamType::Double, true, "0", "Client-space X coordinate." });
					spec.params.push_back({ "y", cacmd::EParamType::Double, true, "0", "Client-space Y coordinate." });
					spec.params.push_back({ "mods", cacmd::EParamType::Int64, false, "0", "Optional GLFW modifier bitmask." });
					nativeCmdGuards.emplace_back(commandRegistry, commandRegistry->RegisterCommand(
						spec, [inputEndpoint, parseJsonDoubleField, parseJsonInt64Field](std::string const& args) {
							if (!inputEndpoint) return cacmd::CommandResult::Error("E_INPUT_UNAVAILABLE", "WindowInputEndpoint unavailable");
							double dx = 0.0, dy = 0.0, x = 0.0, y = 0.0;
							int64_t mods = 0;
							bool fdx = false, fdy = false, fx = false, fy = false, fm = false;
							if (!parseJsonDoubleField(args, "dx", dx, fdx) ||
								!parseJsonDoubleField(args, "dy", dy, fdy) || !fdy ||
								!parseJsonDoubleField(args, "x", x, fx) || !fx ||
								!parseJsonDoubleField(args, "y", y, fy) || !fy ||
								!parseJsonInt64Field(args, "mods", mods, fm))
								return cacmd::CommandResult::Error("E_CMD_INVALID_ARGS", "Invalid parameters for input.mouse_wheel");
							cawindow::WindowEvent ev{ cawindow::InputKind::Wheel };
							ev.dx = static_cast<float>(dx);
							ev.dy = static_cast<float>(dy);
							ev.x = static_cast<float>(x);
							ev.y = static_cast<float>(y);
							ev.mods = static_cast<int>(mods);
							inputEndpoint->QueueInput(std::move(ev));
							return cacmd::CommandResult::Ok("{\"queued\":true}");
						}));
				}
				// input.key
				{
					cacmd::CommandSpec spec;
					spec.name = "input.key";
					spec.description = "Inject a GLFW key down/up event into the isolated background input channel.";
					spec.thread = cacmd::ECommandThread::MainThread;
					spec.flags = bgFlags;
					spec.ownerTag = "editor.bg_input";
					spec.params.push_back({ "key", cacmd::EParamType::Int64, true, "0", "GLFW keycode (e.g. 87='W', 32=Space, 256=Escape)." });
					spec.params.push_back({ "action", cacmd::EParamType::String, true, "\"down\"", "Action: down or up." });
					spec.params.push_back({ "mods", cacmd::EParamType::Int64, false, "0", "Optional GLFW modifier bitmask." });
					nativeCmdGuards.emplace_back(commandRegistry, commandRegistry->RegisterCommand(
						spec, [inputEndpoint, parseJsonStringField, parseJsonInt64Field](std::string const& args) {
							if (!inputEndpoint) return cacmd::CommandResult::Error("E_INPUT_UNAVAILABLE", "WindowInputEndpoint unavailable");
							int64_t key = 0, mods = 0;
							std::string action;
							bool fk = false, fa = false, fm = false;
							if (!parseJsonInt64Field(args, "key", key, fk) || !fk || key < 0 || key > 348 ||
								!parseJsonStringField(args, "action", action, fa) || !fa || (action != "down" && action != "up") ||
								!parseJsonInt64Field(args, "mods", mods, fm))
								return cacmd::CommandResult::Error("E_CMD_INVALID_ARGS", "Invalid parameters for input.key");
							cawindow::WindowEvent ev{ cawindow::InputKind::Key };
							ev.key = static_cast<int>(key);
							ev.physicalKey = static_cast<int>(key);
							ev.action = (action == "down") ? 1 : 0;
							ev.mods = static_cast<int>(mods);
							inputEndpoint->QueueInput(std::move(ev));
							return cacmd::CommandResult::Ok("{\"queued\":true}");
						}));
				}
				// input.focus
				{
					cacmd::CommandSpec spec;
					spec.name = "input.focus";
					spec.description = "Inject a synthetic window focus gain/loss event without changing OS foreground focus.";
					spec.thread = cacmd::ECommandThread::MainThread;
					spec.flags = bgFlags;
					spec.ownerTag = "editor.bg_input";
					spec.params.push_back({ "focused", cacmd::EParamType::Bool, true, "true", "Synthetic focus state." });
					nativeCmdGuards.emplace_back(commandRegistry, commandRegistry->RegisterCommand(
						spec, [inputEndpoint, parseJsonBoolField](std::string const& args) {
							if (!inputEndpoint) return cacmd::CommandResult::Error("E_INPUT_UNAVAILABLE", "WindowInputEndpoint unavailable");
							bool focused = true, ff = false;
							if (!parseJsonBoolField(args, "focused", focused, ff) || !ff)
								return cacmd::CommandResult::Error("E_CMD_INVALID_ARGS", "Invalid boolean 'focused' for input.focus");
							cawindow::WindowEvent ev{ cawindow::InputKind::Focus };
							ev.action = focused ? 1 : 0;
							inputEndpoint->QueueInput(std::move(ev));
							return cacmd::CommandResult::Ok("{\"queued\":true}");
						}));
				}
				// window.state (non-activating Win32 maximize/minimize/restore/resize)
				{
					cacmd::CommandSpec spec;
					spec.name = "window.state";
					spec.description = "Change main editor window geometry/state without activating or stealing OS foreground focus.";
					spec.thread = cacmd::ECommandThread::MainThread;
					spec.flags = bgFlags;
					spec.ownerTag = "editor.bg_input";
					spec.params.push_back({ "action", cacmd::EParamType::String, true, "\"restore\"", "Action: maximize, minimize, restore, resize." });
					spec.params.push_back({ "width", cacmd::EParamType::Int64, false, "0", "Target outer width for resize." });
					spec.params.push_back({ "height", cacmd::EParamType::Int64, false, "0", "Target outer height for resize." });
					nativeCmdGuards.emplace_back(commandRegistry, commandRegistry->RegisterCommand(
						spec, [window, parseJsonStringField, parseJsonInt64Field](std::string const& args) {
							std::string action;
							int64_t width = 0, height = 0;
							bool fa = false, fw = false, fh = false;
							if (!parseJsonStringField(args, "action", action, fa) || !fa ||
								!parseJsonInt64Field(args, "width", width, fw) ||
								!parseJsonInt64Field(args, "height", height, fh))
								return cacmd::CommandResult::Error("E_CMD_INVALID_ARGS", "Invalid parameters for window.state");
							HWND hwnd = nullptr;
							if (auto* hp = static_cast<HWND*>(window->GetNativeWindowHandle())) hwnd = *hp;
							if (!hwnd) return cacmd::CommandResult::Error("E_WINDOW_UNAVAILABLE", "Main HWND unavailable");
							if (action == "maximize")
							{
								HMONITOR mon = ::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
								MONITORINFO mi{};
								mi.cbSize = sizeof(mi);
								if (!::GetMonitorInfoW(mon, &mi))
									return cacmd::CommandResult::Error("E_WINDOW_FAILED", "GetMonitorInfoW failed");
								int const mw = mi.rcWork.right - mi.rcWork.left;
								int const mh = mi.rcWork.bottom - mi.rcWork.top;
								::ShowWindow(hwnd, SW_SHOWNOACTIVATE);
								::SetWindowPos(hwnd, HWND_BOTTOM, mi.rcWork.left, mi.rcWork.top, mw, mh, SWP_NOACTIVATE);
							}
							else if (action == "minimize")
							{
								::ShowWindow(hwnd, SW_SHOWMINNOACTIVE);
							}
							else if (action == "restore")
							{
								::ShowWindow(hwnd, SW_SHOWNOACTIVATE);
								::SetWindowPos(hwnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
							}
							else if (action == "resize")
							{
								if (width < 320 || width > 7680 || height < 240 || height > 4320)
									return cacmd::CommandResult::Error("E_CMD_INVALID_ARGS", "Resize width/height out of bounds");
								::ShowWindow(hwnd, SW_SHOWNOACTIVATE);
								::SetWindowPos(hwnd, HWND_BOTTOM, 80, 60, static_cast<int>(width), static_cast<int>(height), SWP_NOACTIVATE);
							}
							else
							{
								return cacmd::CommandResult::Error("E_CMD_INVALID_ARGS", "Unknown action (expected maximize/minimize/restore/resize)");
							}
							return cacmd::CommandResult::Ok("{\"applied\":true}");
						}));
				}
			}
		}

		auto commandPipeServer = cacmd::CreateCommandPipeServer();
		if (!opt.noCommandPipe && commandPipeServer)
		{
			cacmd::InstanceInfo pipeInfo;
			pipeInfo.role = "editor";
			pipeInfo.backend = opt.backend;
			pipeInfo.projectRoot = opt.projectManager ? "" : PathToUtf8(projectRoot);
			std::string pipeErr;
			if (!commandPipeServer->Start(commandRegistry, pipeInfo, {}, pipeErr))
			{
				std::cerr << "[CascadedEditor] Warning: CommandBus pipe failed to start: " << pipeErr << "\n";
			}
		}
		bool execCommandsDispatched = opt.execCommands.empty();

		{
			auto scheduler = pThreadManager->NewScheduler();
			auto initGraph = castl::make_shared<graphics_backend::GPUGraph>();
			pImGui->Initialize(PathToGenericUtf8(editorConfigDir), window, initGraph.get(), uiShader);
			pBackend->ExecuteGraph(scheduler.get(), initGraph);
		}
		if (opt.backgroundInput)
		{
			if (auto* ep = dynamic_cast<cawindow::WindowInputEndpoint*>(window.get()))
				ep->SetSyntheticInputIsolated(true);
		}
		ImGui::GetIO().IniFilename = nullptr;

		bool callbackBound = false;
		int renderedFrames = 0;
		int boundFrames = 0;
		int slowFrames = 0;
		double const slowThresholdMs = ReadSlowFrameThresholdMs();
		std::vector<double> steadyFrameMs;
		steadyFrameMs.reserve(256);

		HWND mainHwnd = nullptr;
		if (auto* hwndPtr = static_cast<HWND*>(window->GetNativeWindowHandle()))
		{
			mainHwnd = *hwndPtr;
		}
		ModalSizeMoveTracker modalTracker;
		if (showWindow && mainHwnd)
		{
			modalTracker.Attach(mainHwnd);
		}

		auto isMainWindowMinimized = [&]() -> bool {
			if (!showWindow) return false;
			if (window->GetWindowMinimized()) return true;
			if (mainHwnd)
			{
				if (::IsIconic(mainHwnd)) return true;
				RECT rc{};
				if (!::GetClientRect(mainHwnd, &rc) || (rc.right - rc.left) <= 0 || (rc.bottom - rc.top) <= 0)
					return true;
			}
			int cw = 0, ch = 0;
			window->GetWindowSize(cw, ch);
			return cw <= 0 || ch <= 0;
		};

		auto anyVisibleUnminimizedProcessWindow = [&]() -> bool {
			struct EnumState { DWORD pid; bool found; } st{ ::GetCurrentProcessId(), false };
			::EnumWindows([](HWND h, LPARAM lp) -> BOOL {
				auto* s = reinterpret_cast<EnumState*>(lp);
				if (!::IsWindowVisible(h) || ::IsIconic(h)) return TRUE;
				DWORD wpid = 0;
				::GetWindowThreadProcessId(h, &wpid);
				if (wpid == s->pid)
				{
					RECT rc{};
					if (::GetClientRect(h, &rc) && (rc.right - rc.left) > 0 && (rc.bottom - rc.top) > 0)
					{
						s->found = true;
						return FALSE;
					}
				}
				return TRUE;
			}, reinterpret_cast<LPARAM>(&st));
			return st.found;
		};

		auto lastTime = std::chrono::steady_clock::now();
		using SteadyClock = std::chrono::steady_clock;
		auto toMs = [](SteadyClock::time_point a, SteadyClock::time_point b) -> double {
			return std::chrono::duration<double, std::milli>(b - a).count();
		};

		while (true)
		{
			auto const t0 = SteadyClock::now();
			modalTracker.sawModalThisFrame = modalTracker.inModalLoop;

			pWindowSystem->UpdateSystem();
			auto const t1 = SteadyClock::now();
			if (window->WindowShouldClose()) break;

			pThreadManager->PumpMainThread(64);
			commandRegistry->PumpMainThread(32);
			auto const t2 = SteadyClock::now();

			double dt = 1.0 / 60.0;
			if (showWindow)
			{
				auto now = SteadyClock::now();
				dt = std::clamp(std::chrono::duration<double>(now - lastTime).count(), 1e-4, 0.1);
				lastTime = now;
			}
			ImGui::GetIO().DeltaTime = static_cast<float>(dt);

			int32_t tickRc = pScriptHost->Tick(dt);
			auto const t3 = SteadyClock::now();
			if (tickRc < 0)
			{
				std::cerr << "Error: Managed host Tick failed: " << pScriptHost->LastError() << "\n";
				exitCode = 1;
				break;
			}
			if (EnvTextA("CASCADED_EDITOR_EXIT_REQUEST") == "1" || window->WindowShouldClose())
			{
				break;
			}

			if (!callbackBound)
			{
				std::string handleText = EnvTextA("CASCADED_EDITOR_UI_HANDLE");
				if (!handleText.empty())
				{
					uint64_t handle = std::strtoull(handleText.c_str(), nullptr, 10);
					if (handle != 0)
					{
						auto* ui = static_cast<imgui_display::IImGuiUI*>(
							pScriptHost->ResolveReverseInterface(kBindingInterfaceIdimgui_display__IImGuiUI, handle));
						if (ui)
						{
							pImGui->SetFrameCallback(ui);
							callbackBound = true;
							std::cout << "[CascadedEditor] ImGui shell callback bound (handle=" << handle << ")" << std::endl;
						}
					}
				}
			}

			if (isMainWindowMinimized())
			{
				if (pWindowSystem->GetWindowCount() <= 1 || !anyVisibleUnminimizedProcessWindow())
				{
					std::this_thread::sleep_for(std::chrono::milliseconds(16));
				}
				continue;
			}

			pImGui->UpdateIMGUI();
			auto scheduler = pThreadManager->NewScheduler();
			auto graph = castl::make_shared<graphics_backend::GPUGraph>();
			pImGui->PrepareDrawData(graph.get());
			pImGui->Draw(graph.get());
			for (auto& surface : pImGui->GetWindowHandles())
			{
				auto const sz = surface->GetSizeSafe();
				if (sz.x > 0 && sz.y > 0)
				{
					graph->Present(graphics_backend::ImageHandle(surface));
				}
			}
			auto const t4 = SteadyClock::now();
			if (!isMainWindowMinimized() && (!graph->GetGraphStages().empty() || !graph->GetFinalizePass().m_PresentBackBuffers.empty()))
			{
				auto const outcome = pBackend->ExecuteGraphWithResult(scheduler.get(), graph);
				bool const failed =
					outcome.status != graphics_backend::GraphStatus::Success &&
					outcome.status != graphics_backend::GraphStatus::Empty;
				if (failed)
				{
					bool const benignMinimizeAcquire =
						outcome.error == graphics_backend::GraphError::Acquire && isMainWindowMinimized();
					if (!benignMinimizeAcquire)
					{
						std::cerr << "[CascadedEditor] graph failed: status="
								  << static_cast<int>(outcome.status)
								  << ", error=" << static_cast<int>(outcome.error)
								  << ", accepted=" << outcome.submissions << std::endl;
					}
				}
			}
			auto const t5 = SteadyClock::now();

			++renderedFrames;
			if (callbackBound) ++boundFrames;
			if (!execCommandsDispatched && callbackBound && boundFrames >= 1)
			{
				execCommandsDispatched = true;
				for (auto const& rawExec : opt.execCommands)
				{
					std::string cmdName, argsJson, parseErr;
					if (!cacmd::ParseExecCommandLine(rawExec, cmdName, argsJson, parseErr))
					{
						std::cerr << "[CascadedEditor] --exec parse error: " << parseErr << "\n";
						continue;
					}
					if (!commandRegistry->EnqueueMainThread(cmdName, argsJson))
					{
						std::cerr << "[CascadedEditor] --exec failed to dispatch: " << rawExec << "\n";
					}
				}
			}
			profilerControl.FlushPendingStopOutOfFrame();

			double const totalMs = toMs(t0, t5);
			profilerControl.RecordFrameTelemetry(
				static_cast<uint64_t>(renderedFrames),
				toMs(t0, t1),
				toMs(t1, t2),
				toMs(t2, t3),
				toMs(t3, t4),
				toMs(t4, t5),
				totalMs,
				pBackend);
			bool const modalResize = modalTracker.sawModalThisFrame || modalTracker.inModalLoop;
			if (callbackBound && boundFrames > 10 && !modalResize)
			{
				steadyFrameMs.push_back(totalMs);
			}
			if (!modalResize && totalMs > slowThresholdMs)
			{
				++slowFrames;
				std::cerr << std::fixed << std::setprecision(2)
						  << "[CascadedEditor][SlowFrame] frame=" << renderedFrames
						  << " bound=" << boundFrames
						  << " totalMs=" << totalMs
						  << " windowPump=" << toMs(t0, t1)
						  << " mainPump=" << toMs(t1, t2)
						  << " scriptTick=" << toMs(t2, t3)
						  << " imgui=" << toMs(t3, t4)
						  << " gpuExecute=" << toMs(t4, t5)
						  << " modalResize=" << (modalResize ? 1 : 0)
						  << std::endl;
			}

			if (opt.headlessFrames > 0 && callbackBound && boundFrames >= opt.headlessFrames)
				break;
			if (opt.headlessFrames > 0 && renderedFrames >= opt.headlessFrames + 120)
			{
				std::cerr << "Error: ImGui editor shell callback did not become active within headless frame budget.\n";
				exitCode = 1;
				break;
			}
		}

		modalTracker.Detach();

		double steadyMaxFrameMs = 0.0;
		double steadyP95FrameMs = 0.0;
		if (!steadyFrameMs.empty())
		{
			std::sort(steadyFrameMs.begin(), steadyFrameMs.end());
			steadyMaxFrameMs = steadyFrameMs.back();
			size_t const p95Index = std::min(
				steadyFrameMs.size() - 1,
				static_cast<size_t>(std::ceil(static_cast<double>(steadyFrameMs.size()) * 0.95)) - 1);
			steadyP95FrameMs = steadyFrameMs[p95Index];
		}

		// Clean ordered teardown (mirrors B5 multi-viewport & CEF shutdown guarantees).
		SetEnvironmentVariableA("CASCADED_EDITOR_STOP", "1");
		for (int i = 0; i < 4; ++i)
		{
			pWindowSystem->UpdateSystem();
			pThreadManager->PumpMainThread(64);
			(void)pScriptHost->Tick(0.016);
		}
		if (commandPipeServer) commandPipeServer->Stop();
		nativeCmdGuards.clear();
		pImGui->SetFrameCallback(nullptr);
		pBackend->WaitIdle();
		profilerControl.ShutdownAndFlush();
		pScriptHost->SetInterfaceInstance(kBindingInterfaceIdcs_script__IProfilerControl, nullptr, nullptr);
		pScriptHost->SetInterfaceInstance(kBindingInterfaceIdcs_script__ICommandBus, nullptr, nullptr);
		pScriptHost->Shutdown();
		caprof::Bind(nullptr);
		pImGui->Release();
		window.reset();
		std::cout << std::fixed << std::setprecision(2)
				  << "[CascadedEditor] clean exit (frames=" << renderedFrames
				  << ", boundFrames=" << boundFrames
				  << ", callbackBound=" << (callbackBound ? 1 : 0)
				  << ", steadySamples=" << steadyFrameMs.size()
				  << ", steadyMaxFrameMs=" << steadyMaxFrameMs
				  << ", steadyP95FrameMs=" << steadyP95FrameMs
				  << ", slowFrames=" << slowFrames << ")" << std::endl;
	}

	return exitCode;
}
