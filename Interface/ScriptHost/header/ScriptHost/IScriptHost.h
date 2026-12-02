#pragma once
#include <stdint.h>

// 引擎与托管侧（C#）之间唯一的手写接口。
// 它只暴露"有没有起来"与"每帧调一次"，任何引擎类型都不从这里过界
// （跨边界的形状规矩见 openspec/specs/csharp-bindable-surface/spec.md）。
namespace cs_script
{
	class IScriptHost
	{
	public:
		// 托管运行时与程序集是否都已加载成功
		virtual bool IsAvailable() const = 0;

		// 引擎每帧调一次；返回托管侧 Tick 的回值（0 = 成功，非 0 = 错误码）
		virtual int32_t Tick(double deltaSeconds) = 0;

		// 最近一次失败的原因（UTF-8，指向内部存储，调用方不得释放）；成功时返回空串
		virtual char const* LastError() const = 0;

		// 关闭：释放运行时句柄与程序集引用（由模块的 TryRelease 调用；可重复调）
		virtual void Shutdown() = 0;

		// 把某个接口的**某个实例**登记给托管侧：编号定接口，实例名定"同一接口的第几份实现"。
		// 同一对 (编号, 实例名) 再登记就是覆盖；不同实例名并存 —— 模块管理器那边本来就是
		// `接口类型 → { 实例名 → 实例 }`，宿主这一层以前只按编号取、隐含"每接口一个实例"
		// （`csharp-window-creation` 任务 5.4 / design D10）。托管侧通过函数表里的
		// get_interface_api 按同一对 (编号, 实例名) 拿到它。
		virtual void SetInterfaceInstance(uint32_t interfaceId, char const* instanceName, void* instance) = 0;

		// 按 (编号, 实例名) 取回登记过的实例指针；没登记过返回空。
		virtual void* GetInterfaceInstance(uint32_t interfaceId, char const* instanceName) const = 0;

		// 解析**反向接口**（CA_BIND_REVERSE，C# 实现）的强句柄 → 实现指针。
		// 场景：C# 经生成的 `<反向接口>Bindings.Create(impl)` 拿到句柄，把句柄交给 C++ 模块
		// （例如 `ICefPanel::SetCallback`）；模块拿本方法把句柄解回代理指针再回调。
		// 失败（编号没有反向登记表 / 句柄失效 / 代际不符）返回空，原因写进 LastError()。
		// 句柄表与路由只存在于宿主层（生成的 BindingRegistry 编在 CSharpHost.dll 里），
		// 所以解析入口也只能在宿主层 —— 它与 `GetInterfaceInstance` 同类的宿主职责。
		virtual void* ResolveReverseInterface(uint32_t interfaceId, uint64_t handle) = 0;

		// **只给测试用**：直接调一次跨边界的取表入口（`EngineApi::get_interface_api`）。
		// 存在的理由：那个入口平时只有托管侧能拿到，而"未知接口编号必须报错、不许静默返回 0"
		// 这条判据需要一个能在引擎侧造出这次调用的入口（`csharp-window-creation` 任务 4.2）。
		// 返回值与 `EngineApi::get_interface_api` 同义：0 = 失败（原因在 `LastError()` 里）。
		// 生产代码 MUST NOT 调用它。
		virtual uint32_t GetInterfaceApiForTest(uint32_t interfaceId, char const* instanceName, uint32_t version,
		                                        uint32_t size, void* out, void** instanceOut) = 0;

		virtual ~IScriptHost() = default;
	};
}
