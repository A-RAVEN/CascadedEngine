// CefWebView 模块入口（cef-realtime-web-panel 1.1）：把 ICefPanel 注册成模块实例，并提供
// 宿主 exe 在 `main` 最前调的 CEF 子进程分派入口。
//
// 规则来源（design D1 / 影响面 003）：
//   * `CefExecuteProcess` MUST 在宿主 `main` 最前、早于 MiniDump 与 CRT 钩子 —— 否则每个 CEF
//     子进程继承崩溃处理器、把 crash_*.dmp 写进工作目录（check_csharp_host_failures.py 的
//     new_dumps==0 判据会被打破）。宿主经 LoadLibrary + GetProcAddress 调本文件的导出函数。
//   * CEF 子进程 MUST NOT 碰 COM：本函数在 CefExecuteProcess 返回前不做任何 COM 初始化。
//   * bin/cef 未落位时返回 -1（不是子进程），宿主继续正常 main；其它用例不受影响。
#define CA_IMPLEMENT_MODULE 1

#include <CACore/CAModuleImplementation.h>

#include "CefCommon.h"
#include "CefPanel.h"

#include <include/cef_app.h>

namespace cef_webview
{
	namespace
	{
		// CefExecuteProcess 每进程只允许调一次；结果缓存（子进程返回后进程就退出了）。
		int g_DispatchResult = -1;
		bool g_DispatchDone = false;
	}
}  // namespace cef_webview

extern "C" __declspec(dllexport) int CefWebViewDispatchSubprocess()
{
	if (cef_webview::g_DispatchDone)
	{
		return cef_webview::g_DispatchResult;
	}
	cef_webview::g_DispatchDone = true;
	cef_webview::g_DispatchResult = -1;

	// 运行时未落位：不报错、不写日志噪音，宿主继续正常 main（spec：其它用例不受影响）。
	std::string prepareError;
	if (!cef_webview::PrepareCefDllSearch(prepareError))
	{
		return -1;
	}
	CefMainArgs mainArgs(GetModuleHandleW(nullptr));
	const int processResult = CefExecuteProcess(mainArgs, nullptr, nullptr);
	if (processResult >= 0)
	{
		cef_webview::g_DispatchResult = processResult;
	}
	return cef_webview::g_DispatchResult;
}

extern "C" __declspec(dllexport) int CefWebViewPrepareDllSearch()
{
	std::string error;
	return cef_webview::PrepareCefDllSearch(error) ? 1 : 0;
}

namespace cef_webview
{
	CA_MODULE_INSTANCE(cef_webview::ICefPanel, cef_webview::CefPanel, CefPanel);
}
