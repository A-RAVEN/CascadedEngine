#include "CefCommon.h"

#include <DebugUtils.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <mutex>

namespace cef_webview
{
	namespace
	{
		// 日志互斥量**故意泄漏**（堆上 new、永不析构）：`CefPanel::~CefPanel → ShutdownCef` 在进程退出
		// （CRT 静态析构之后）还会打日志，此时文件作用域 static 的 std::mutex 可能已经销毁，
		// lock 它就是踩已释放内存（实测崩溃：crash_20261202_173803.dmp 的调用栈含 cef_webview::Log）。
		std::mutex& LogMutex()
		{
			static std::mutex* mutex = new std::mutex();
			return *mutex;
		}
		std::wstring g_LibcefPath;
		bool g_DllSearchPrepared = false;
	}

	std::string WideToUtf8(std::wstring const& text)
	{
		if (text.empty())
		{
			return {};
		}
		const int length = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0,
		                                       nullptr, nullptr);
		if (length <= 0)
		{
			return {};
		}
		std::string result(static_cast<size_t>(length), '\0');
		WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), result.data(), length, nullptr,
		                    nullptr);
		return result;
	}

	std::wstring Utf8ToWide(std::string const& text)
	{
		if (text.empty())
		{
			return {};
		}
		const int length = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
		if (length <= 0)
		{
			return {};
		}
		std::wstring result(static_cast<size_t>(length), L'\0');
		MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), result.data(), length);
		return result;
	}

	std::wstring JoinPath(std::wstring const& left, std::wstring const& right)
	{
		if (left.empty())
		{
			return right;
		}
		if (right.empty())
		{
			return left;
		}
		std::wstring result = left;
		if (result.back() != L'\\' && result.back() != L'/')
		{
			result.push_back(L'\\');
		}
		result += right;
		return result;
	}

	std::wstring GetExeDir()
	{
		wchar_t buffer[MAX_PATH * 4] = {};
		const DWORD length = GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(std::size(buffer)));
		if (length == 0)
		{
			return {};
		}
		std::wstring path(buffer, length);
		const size_t position = path.find_last_of(L"\\/");
		if (position == std::wstring::npos)
		{
			return {};
		}
		return path.substr(0, position);
	}

	std::wstring GetBinCefDir()
	{
		return JoinPath(GetExeDir(), kCefRuntimeDirName);
	}

	bool FileExists(std::wstring const& path)
	{
		const DWORD attributes = GetFileAttributesW(path.c_str());
		return attributes != INVALID_FILE_ATTRIBUTES;
	}

	bool EnsureDirectory(std::wstring const& path)
	{
		if (path.empty())
		{
			return false;
		}
		std::error_code ec;
		std::filesystem::path dir(path);
		if (std::filesystem::is_directory(dir, ec))
		{
			return true;
		}
		std::filesystem::create_directories(dir, ec);
		return !ec && std::filesystem::is_directory(dir, ec);
	}

	std::wstring EnvTextW(wchar_t const* name)
	{
		const DWORD required = GetEnvironmentVariableW(name, nullptr, 0);
		if (required == 0)
		{
			return {};
		}
		std::wstring buffer(required, L'\0');
		const DWORD written = GetEnvironmentVariableW(name, buffer.data(), required);
		if (written == 0 || written >= required)
		{
			return {};
		}
		buffer.resize(written);
		return buffer;
	}

	std::string EnvText(char const* name)
	{
		const std::wstring wide = EnvTextW(Utf8ToWide(name ? std::string(name) : std::string()).c_str());
		return WideToUtf8(wide);
	}

	int EnvInt(char const* name, int fallback)
	{
		const std::string text = EnvText(name);
		if (text.empty())
		{
			return fallback;
		}
		char* end = nullptr;
		const long value = std::strtol(text.c_str(), &end, 10);
		if (end == text.c_str() || *end != '\0' || value <= 0 || value > 65535)
		{
			return fallback;
		}
		return static_cast<int>(value);
	}

	void LogLine(std::string const& text)
	{
		// 用 Win32 句柄直接写 stdout，**不走 CRT 的 stdout FILE 对象**：进程退出阶段 CRT 可能已经
		// 关闭/销毁 stdout（fwrite 会踩空），GetStdHandle + WriteFile 在这种情况下只是返回 FALSE。
		std::lock_guard<std::mutex> guard(LogMutex());
		std::string line = text;
		line += "\n";
		HANDLE const out = ::GetStdHandle(STD_OUTPUT_HANDLE);
		if (out != nullptr && out != INVALID_HANDLE_VALUE)
		{
			DWORD written = 0;
			::WriteFile(out, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
		}
		::OutputDebugStringW(Utf8ToWide("[CefWebView] " + line).c_str());
	}

	void Log(char const* format, ...)
	{
		char buffer[8192] = {};
		va_list arguments;
		va_start(arguments, format);
		std::vsnprintf(buffer, sizeof(buffer), format, arguments);
		va_end(arguments);
		LogLine(std::string("[CEF] ") + buffer);
	}

	bool PrepareCefDllSearch(std::string& error)
	{
		if (g_DllSearchPrepared)
		{
			return true;
		}
		const std::wstring cefDir = GetBinCefDir();
		const std::wstring libcefPath = JoinPath(cefDir, L"libcef.dll");
		if (!FileExists(libcefPath))
		{
			error = "E_CEF_RUNTIME_MISSING：找不到 libcef.dll：" + WideToUtf8(libcefPath) +
			        "（先运行 CefWebView/fetch-cef.ps1 并构建，post-build 会落位到 bin/cef）";
			return false;
		}
		// 第一步必须是 SetDefaultDllDirectories：没有它 AddDllDirectory 不生效，libcef 加载不到
		// （spike 实测；design D5 写死的完整序列）。
		if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS))
		{
			error = "E_CEF_DLL_SEARCH：SetDefaultDllDirectories 失败，Win32 错误码 " +
			        std::to_string(GetLastError());
			return false;
		}
		if (AddDllDirectory(cefDir.c_str()) == nullptr)
		{
			error = "E_CEF_DLL_SEARCH：AddDllDirectory(" + WideToUtf8(cefDir) + ") 失败，Win32 错误码 " +
			        std::to_string(GetLastError());
			return false;
		}
		SetDllDirectoryW(L"");
		HMODULE module = LoadLibraryExW(libcefPath.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
		if (module == nullptr)
		{
			error = "E_CEF_DLL_SEARCH：LoadLibraryExW(libcef.dll) 失败，Win32 错误码 " +
			        std::to_string(GetLastError());
			return false;
		}
		wchar_t actualPath[MAX_PATH * 4] = {};
		GetModuleFileNameW(module, actualPath, static_cast<DWORD>(std::size(actualPath)));
		if (_wcsicmp(actualPath, libcefPath.c_str()) != 0)
		{
			error = "E_CEF_DLL_SEARCH：进程里已加载的 libcef.dll 不是预期路径：实际 " + WideToUtf8(actualPath) +
			        "，预期 " + WideToUtf8(libcefPath);
			return false;
		}
		g_LibcefPath = actualPath;
		g_DllSearchPrepared = true;
		Log("libcef.dll = %s", WideToUtf8(g_LibcefPath).c_str());
		return true;
	}

	std::wstring LoadedLibcefPath()
	{
		return g_LibcefPath;
	}
}  // namespace cef_webview
