// 新运行时的用例都在各自文件里，这个文件只剩测试入口与一个分配烟测。
//
// 原先这里还有一整套**旧运行时**的夹具与用例（`TestStruct0/1/2/3`、`TestHash*`、`TestSerialize0`）：
// 它们测的是旧序列化 / 反序列化与旧哈希驱动那条已经退场的路，而且 `TestHash*` 与 `TestSerialize0`
// 在 `main` 里本来就是注释掉的（只剩 `TestAllocation` 真被调用）。新运行时的对应读数在
// `CodeGenRuntimeTest.cpp` / `PipelineStateObjectTest.cpp` / `GeneratedHashTest.cpp` 里。
// 删掉这批夹具之后，旧侧那份"把 `shared_ptr` / `unique_ptr` 成员当托管指针"的特化就没有使用者了 ——
// 它原先只为让含 `shared_ptr` 成员的夹具过旧反射的 `object incompatible for reflection` 断言；
// 实测删掉它整个工程只剩这个夹具文件编不过，所以它随夹具一起从 CASTL 头里删掉了。
#include <CASTL/CASharedPtr.h>
#include <CASTL/CAVector.h>
#include <cstdio>
#include <mimalloc.h>

// 分配烟测：只做分配 / 释放，最后打一份 mimalloc 统计。它不碰序列化，所以用本地结构体，
// 不再依赖上面那批旧夹具。
void TestAllocation()
{
	struct AllocProbe
	{
		castl::shared_ptr<float> value;
		float                    a = 0.0f;
		float                    b = 0.0f;
		float*                   raw = nullptr;
	};

	{
		AllocProbe* testStr = new AllocProbe[32];
		delete[] testStr;
	}

	{
		AllocProbe* testStr = new AllocProbe();
		delete testStr;
	}

	{
		castl::vector<AllocProbe> testVec;
		for (int i = 0; i < 3; ++i)
		{
			testVec.emplace_back();
		}
	}
	mi_stats_print(NULL);
}


// runtime TypeRegistry check (defined in EmitReflectionTest.cpp).
bool RunTypeRegistryTest();
// generated serialization roundtrip check (defined in GeneratedSerializerTest.cpp).
bool RunGeneratedSerializationTest();
// generated hash/equality check (defined in GeneratedHashTest.cpp).
bool RunGeneratedHashTest();
bool RunGeneratedContainerTest();
bool RunGeneratedHashContainerTest();
// CodeGen 自有读写运行时的判据（定义在 CodeGenRuntimeTest.cpp）。
bool RunCodeGenRuntimeTest();
// 真实类型（CPipelineStateObject 一族）的迁移判据（定义在 PipelineStateObjectTest.cpp）。
bool RunPipelineStateObjectTest();
// 私有成员 + 类内友元入口（`CA_CODEGEN_FRIEND`）的判据（定义在 FriendLikeTest.cpp）：
// 生成物按成员名读私有成员，编得过才算友元真的生效。
bool RunFriendLikeTest();
// `TResource` 的新老批字节对拍（定义在 ResourceBatchTest.cpp）。
bool RunResourceBatchTest();
// D3D12 后端 `graphics_backend::ShaderLibrary` 的新老字节对拍（定义在 ShaderLibraryBytesTest.cpp）。
bool RunShaderLibraryBytesTest();
// resource-importer-refactor 4.1：旧 1:1 导入器退役 / 导入器不注册 / 拉取式接口形状
// （定义在 ResourceImporterTest.cpp）。
bool RunResourceImporterTest();
bool RunBindingsGetApiTest();
bool RunBindingsHandleTest();
bool RunBindingsWeakHandleTest();
bool RunBindingsLayoutTest();
bool RunBindingsNestedLayoutTest();
bool RunBindingsCallbackTest();
bool RunBindingsCrossInterfaceTest();
bool RunBindingsRenderFoundationTest();
// 5.1：桥测试件随桥一起退役（原生面判据由 RunNativeSurfaceTest 与四条渲染用例承接）。
bool RunWindowBindingsCompileTest();
// 原生形态夹具：非纯虚 virtual / 非虚公开方法 / 自返回链式的原生行为（本 change 任务 2.2）
bool RunBindingsNativeShapesTest();
// 原生五类表面（本 change 任务 2.4 / D12+D13）：工厂槽、WindowHandle 三方法、标量容器两段式。
bool RunNativeSurfaceTest();
// FileLoader 三函数的失败显式化（failure-visibility-hygiene 1.2）：缺失路径读 / 缺失目录写必须抛
// `cacore::file_error` 并点名路径；0 字节文件合法（返回空，不抛）。
bool RunFileLoaderErrorTest();
// 反向投影的结构判据（csharp-reverse-interface-binding 3.1）：代理继承/非抽象、句柄 kind 1→4、
// 每条被绑定虚方法真的调到、跳过的方法抛 1013、releaseUser 只调一次、保活计数 1→0、旧句柄 1001。
bool RunBindingsReverseTest();
bool RunModuleLifecycleTest();
bool RunArrayRefTest();
bool RunGPUMemoryLedgerTest();



int main(int argc, char* argv[])
{
	TestAllocation();

	// All three generated-code checks run on EVERY invocation and are reported individually: the
	// aggregate exit code is what fails the build, but the log must show which of them went red and
	// which stayed green in the SAME run (goal item 1: each assertion class needs its own red state,
	// observed while the other two are still passing). Returning early on the first failure — the old
	// behaviour — made that observation impossible.
	bool allOk = true;
	if (!RunModuleLifecycleTest()) allOk = false;
	if (!RunGPUMemoryLedgerTest()) allOk = false;
	if (!RunArrayRefTest())
	{
		std::puts("ArrayRefTest FAILED");
		allOk = false;
	}
	else std::puts("ArrayRefTest PASS");

	// `IWindow` 的绑定产物能被编译并链接（csharp-bindings-generator 任务 2.10）
	if (!RunWindowBindingsCompileTest())
	{
		std::puts("Window bindings compile test FAILED");
		allOk = false;
	}
	else
	{
		std::puts("Window bindings compile test PASSED");
	}

	// 布局清单：镜像结构体与 C++ 侧的真实布局一致（csharp-bindings-generator 任务 2.5）
	if (!RunBindingsLayoutTest())
	{
		std::puts("Bindings layout manifest test FAILED");
		allOk = false;
	}
	else
	{
		std::puts("Bindings layout manifest test PASSED");
	}

	// 嵌套纯标量记录：递归镜像、按值搬运、defaulted 比较运算符与非法嵌套拒绝（本 change 任务 1.1）
	if (!RunBindingsNestedLayoutTest())
	{
		std::puts("Bindings nested layout test FAILED");
		allOk = false;
	}
	else
	{
		std::puts("Bindings nested layout test PASSED");
	}

	// `castl::function<void(...)>` 回调的原生注册 / 参数顺序 / 替换 / 注销 / 重入 / 异常
	// （本 change 任务 1.2 / 2.1）
	if (!RunBindingsCallbackTest())
	{
		std::puts("Bindings callback test FAILED");
		allOk = false;
	}
	else
	{
		std::puts("Bindings callback test PASSED");
	}

	// 弱句柄：登记不抬高引用计数、对象被回收后旧句柄报 1001（`csharp-window-creation` 任务 1.4）
	if (!RunBindingsWeakHandleTest())
	{
		std::puts("Bindings weak handle test FAILED");
		// 任务 5.9：这里原来写的是 `return false;` —— 在 `int main` 里等于退 0，
		// 于是"只看退出码"的判据永远绿。改成置 allOk，让退出码真的变红。
		allOk = false;
	}
	else
	{
		std::puts("Bindings weak handle test PASSED");
	}

	// 句柄表：序号 + 代际、配对释放、失效报错（csharp-bindings-generator 任务 2.4）
	if (!RunBindingsHandleTest())
	{
		std::puts("Bindings handle table test FAILED");
		allOk = false;
	}
	else
	{
		std::puts("Bindings handle table test PASSED");
	}

	// 绑定函数表的取表校验（csharp-bindings-generator 任务 2.2）
	if (!RunBindingsGetApiTest())
	{
		std::puts("Bindings GetApi test FAILED");
		allOk = false;
	}
	else
	{
		std::puts("Bindings GetApi test PASSED");
	}

	// 跨头文件资源 / 发行接口：发行者与目标两类入口、shared_ptr 入参重建、弱/借用返回与见证
	// （csharp-render-binding-foundations 任务 1.2）
	if (!RunBindingsCrossInterfaceTest())
	{
		std::puts("Bindings cross interface test FAILED");
		allOk = false;
	}
	else
	{
		std::puts("Bindings cross interface test PASSED");
	}

	// 渲染基础形状：记录 / 枚举 / 标志位 / 包装值 / 字节混合参数的原生行为 + 生成期拒绝
	// （csharp-render-binding-foundations 任务 1.3）
	if (!RunBindingsRenderFoundationTest())
	{
		std::puts("Bindings render foundation test FAILED");
		allOk = false;
	}
	else
	{
		std::puts("Bindings render foundation test PASSED");
	}

	// 原生形态夹具：非纯虚 virtual / 非虚公开方法 / 自返回链式（本 change 任务 2.2）
	if (!RunBindingsNativeShapesTest())
	{
		std::puts("Bindings native shapes test FAILED");
		allOk = false;
	}
	else
	{
		std::puts("Bindings native shapes test PASSED");
	}

	// 原生五类表面（本 change 任务 2.4 / D12+D13）
	if (!RunNativeSurfaceTest())
	{
		std::puts("Bindings native surface test FAILED");
		allOk = false;
	}
	else
	{
		std::puts("Bindings native surface test PASSED");
	}

	if (!RunTypeRegistryTest())
	{
		std::puts("TypeRegistry test FAILED");
		allOk = false;
	}
	else
	{
		std::puts("CodeGen TypeRegistry test PASSED");
	}

	if (!RunGeneratedSerializationTest())
	{
		std::puts("Generated serialization test FAILED");
		allOk = false;
	}
	else
	{
		std::puts("CodeGen serialization test PASSED");
	}

	if (!RunGeneratedHashTest())
	{
		std::puts("Generated hash test FAILED");
		allOk = false;
	}
	else
	{
		std::puts("CodeGen hash test PASSED");
	}

	if (!RunGeneratedContainerTest())
	{
		std::puts("Generated container test FAILED");
		allOk = false;
	}
	if (!RunGeneratedHashContainerTest())
	{
		std::puts("Generated container hash test FAILED");
		allOk = false;
	}

	if (!RunCodeGenRuntimeTest())
	{
		std::puts("CodeGen runtime read/write test FAILED");
		allOk = false;
	}

	if (!RunPipelineStateObjectTest())
	{
		std::puts("CPipelineStateObject migration test FAILED");
		allOk = false;
	}

	if (!RunFriendLikeTest())
	{
		std::puts("CodeGen private-member friend entry test FAILED");
		allOk = false;
	}

	if (!RunResourceBatchTest())
	{
		std::puts("CodeGen TResource batch roundtrip test FAILED");
		allOk = false;
	}

	if (!RunShaderLibraryBytesTest())
	{
		std::puts("CodeGen ShaderLibrary (D3D12) bytes test FAILED");
		allOk = false;
	}

	// resource-importer-refactor 4.1：旧 1:1 导入器退役 / 导入器不注册 / 拉取式接口形状
	// （源码范围零命中 + 编译期签名 + 迭代器最小行为）。
	if (!RunResourceImporterTest())
	{
		std::puts("Resource importer retirement/decoupling test FAILED");
		allOk = false;
	}
	else
	{
		std::puts("Resource importer retirement/decoupling test PASSED");
	}

	if (!RunFileLoaderErrorTest())
	{
		std::puts("FileLoader error channel test FAILED");
		allOk = false;
	}
	else
	{
		std::puts("FileLoader error channel test PASSED");
	}

	// 反向投影（C# 实现 C++）的结构判据：代理 / 句柄 kind / releaseUser / 跳过方法 1013
	// （csharp-reverse-interface-binding 3.1）。
	if (!RunBindingsReverseTest())
	{
		std::puts("Bindings reverse projection test FAILED");
		allOk = false;
	}
	else
	{
		std::puts("Bindings reverse projection test PASSED");
	}

	return allOk ? 0 : 1;
}
