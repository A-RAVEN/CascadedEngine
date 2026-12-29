#pragma once
// CefWebView 模块内部公共件：路径 / 日志 / DLL 搜索序列 / 环境门控。
//
// 全部取自 cef-accelerated-osr-spike 探针（Test/CefOsrSpike/probe_common.*、cef_host.*）已实测的
// 序列，不重新发明：SetDefaultDllDirectories 必须是第一步（少它 libcef 加载不到），AddDllDirectory
// 只加 bin/cef（exe 目录与 system32 在搜索顺序里更靠前，产品后端静态导入的 vulkan-1.dll 仍是系统
// 那份）。bin/cef 由 stage-cef-runtime.ps1 落位，且已排除 vulkan-1.dll / d3dcompiler_47.dll。

#include <windows.h>

#include <cstdint>
#include <string>

namespace cef_webview
{
	// 产品 bin 下的 CEF 运行时子目录名（spec: 落 bin/cef/，隔离子目录）。
	inline constexpr wchar_t const* kCefRuntimeDirName = L"cef";

	// 门控（环境变量，值都是小写单词；未设 = 正常路径）：
	//   CASCADED_CEF_GATE=no-cef-init    —— 跳过 CefInitialize，面板必须显式错误态（红态构造）
	//   CASCADED_CEF_GATE=no-vulkan-ext  —— Vulkan 后端不请求 VK_KHR_external_memory_win32（红态构造）
	//   CASCADED_CEF_GATE=snapshot-fallback —— 面板退回 WebView2 快照纹理（C# 侧读，红态构造）
	inline constexpr char const* kGateVariable = "CASCADED_CEF_GATE";
	// CDP 端口（oracle 用；落在编辑器既有端口段 18390–18399 之内，避开 18390/18391/18393/18395 之外的既有占用）。
	inline constexpr char const* kCdpPortVariable = "CASCADED_CEF_CDP_PORT";
	inline constexpr int kDefaultCdpPort = 18395;

	std::string WideToUtf8(std::wstring const& text);
	std::wstring Utf8ToWide(std::string const& text);
	std::wstring JoinPath(std::wstring const& left, std::wstring const& right);
	std::wstring GetExeDir();
	std::wstring GetBinCefDir();
	bool FileExists(std::wstring const& path);
	bool EnsureDirectory(std::wstring const& path);

	std::string EnvText(char const* name);
	std::wstring EnvTextW(wchar_t const* name);
	int EnvInt(char const* name, int fallback);

	// 一次 CEF 进程内日志（带模块前缀，写 stdout 与调试输出）。只有 CEF 面板相关路径调用它。
	void Log(char const* format, ...);
	void LogLine(std::string const& text);

	// CEF 的 delay-load 前置：bin/cef 缺 libcef.dll 时返回 false 并写清路径（调用方必须显式报错，
	// 不许静默降级成黑图）。重复调用幂等。
	bool PrepareCefDllSearch(std::string& error);
	std::wstring LoadedLibcefPath();
}  // namespace cef_webview
