# ProfilerRuntime 接入指南

宿主选择并持有采集后端，运行时负责采样点注册、事件转发和停止排空。线程调度器和两套图形后端使用这套原生接口。下文用最小日志后端演示通用接口。正式采集可使用默认关闭的 [Tracy 后端](../Profiler_Tracy/README.md)，也可查阅 [引擎设计手册](../docs/design.html#profiler)。

## 在业务代码里插桩

业务目标链接 CMake 接口库 `Profiler`，包含 `<Profiler/Profiler.h>`。`CA_PROFILE_SCOPE` 和 `CA_PROFILE_FUNCTION` 分别采集具名词法作用域及函数作用域，离开作用域时自动结束。

```cpp
#include <Profiler/Profiler.h>

void UpdateVisibility(int visibleCount)
{
    CA_PROFILE_FUNCTION();
    {
        CA_PROFILE_SCOPE("Build visibility list");
        // 在这里构建可见列表。
    }
    CA_PROFILE_MARK("Visibility ready");
    CA_PROFILE_COUNTER("Visible objects", visibleCount);
}
```

`CA_PROFILE_THREAD("Render worker")` 由工作线程给自己命名。`CA_PROFILE_FRAME("Simulation frame")` 可标记分组边界，事件配对和排空可独立完成。在关闭或未绑定时，宏跳过参数求值、注册、分配和后端调用，也不读时钟。使用 `target_compile_definitions(MyTarget PRIVATE CA_PROFILE_ENABLED=0)` 可裁剪该目标的插桩，宏参数不会求值。

同一宏位置在每个采集代际缓存一个 `MarkerId`，名称宜使用稳定的字符串。动态名称应显式调用 `RegisterMarker({name, category, function, file, line})`，运行时按这五项的完整内容去重。注册会复制文本，调用期间输入须为有效的 C 字符串。每代最多接受 8192 个不同采样点，每个文本字段最多 1024 字节，四个字段累计最多 1 MiB（含各字段的 NUL）。空或空指针的 `name`、超过上限以及后端拒绝的注册均返回 `0`。新的采集代际须重新注册，宏缓存自动处理这一变化。

自行使用 `caprof::Site` 时，把描述放进延迟工厂，例如 `site.Resolve(*runtime, [&] { return caprof::Marker{name, "Scheduler", function, file, line}; })`。调用方先检查采集已启用。每个 `Site` 每代只缓存一个 ID，因此会变化的名称要走显式注册。

## 实现采集后端

实现 `<Profiler/Backend.h>` 中的 `caprof::IBackend`。`Name()` 返回实例的稳定选择名，`Capabilities()` 返回支持的事件位。后端负责采集所需的时间戳，并处理多个线程同时上报事件。`Register` 收到的文本归运行时所有，可在运行时存活且下一次成功开启采集前引用。`ThreadName` 的输入只在调用期间借用，需要持久保存时请复制。后端回调声明为 `noexcept`，应避免从回调再次调用运行时。

下面是用于验证事件顺序的最小后端。它只开启同步区间和瞬时标记，在标准错误流输出事件。

```cpp
#include <Profiler/Backend.h>
#include <cstdio>

class EventLog final : public caprof::IBackend
{
public:
    std::string_view Name() const noexcept override { return "EventLog"; }
    uint32_t Capabilities() const noexcept override { return caprof::Zones | caprof::Marks; }
    bool Register(caprof::MarkerId id, const caprof::Marker& marker) noexcept override
    {
        std::fprintf(stderr, "register %llu %s\n", static_cast<unsigned long long>(id), marker.name);
        return true;
    }
    bool Begin(caprof::MarkerId id) noexcept override
    {
        std::fprintf(stderr, "begin %llu\n", static_cast<unsigned long long>(id));
        return true;
    }
    void End() noexcept override { std::fputs("end\n", stderr); }
    void Mark(caprof::MarkerId id) noexcept override
    {
        std::fprintf(stderr, "mark %llu\n", static_cast<unsigned long long>(id));
    }
};
```

`Begin` 返回 `false` 表示后端未开启区间。对成功开启的区间，运行时在同一线程按后进先出调用 `End`。直接使用接口时，`BeginScope` 返回的非零令牌必须在该线程按此顺序交给 `EndScope`，重复、乱序和跨线程结束返回 `false`。跨线程活动需后端提供 `caprof::Async`，从 `BeginAsync` 取得非零令牌再用 `EndAsync` 结束。后端拒绝开始或缺少该能力时返回 `0`。

## 由宿主装配和关停

宿主先创建或登记后端候选，再登记运行时，最后登记依赖的业务与工作线程模块。链接模块后选择后端，并在启动调用线程前设置每个模块自身的绑定。把下面的 `main` 与上面的 `EventLog` 和 `UpdateVisibility` 放进同一个 `main.cpp`，然后在引擎 CMake 工程中添加这两行。

```cmake
add_executable(ProfileDemo main.cpp)
target_link_libraries(ProfileDemo PRIVATE ProfilerRuntime)
```

```cpp
#include <CACore/CAModuleManager.h>
#include <Profiler/Profiler.h>

int main()
{
    EventLog backend;
    cacore::CAModuleManager modules;
    cacore::IModuleManager* registry = &modules;
    CA_ADD_MODULE(registry, ProfilerRuntime);
    registry->LinkModules();

    auto* runtime = registry->GetInstance<caprof::IRuntime>();
    caprof::IBackend* choices[] = {&backend};
    if (runtime && runtime->Start("EventLog", choices))
        caprof::Bind(runtime);
    UpdateVisibility(42);

    if (runtime) {
        runtime->Stop();
        while (runtime->Drain(1000) != 0)
            std::fputs("Waiting for active profile events\n", stderr);
    }
    caprof::Bind(nullptr);
}
```

忽略注册输出，`ProfileDemo` 依次记录函数区间开始、内层区间开始、内层结束、瞬时标记、函数区间结束。

`Start` 的名称为空时保持停用。非空名称必须在候选中恰好命中一个后端，找不到或有同名候选时返回 `false` 并输出诊断。若后端由模块工厂提供，宿主应维护候选集合，使 `Start` 能看到每个候选。各 DLL 通过自身的初始化或链接回调调用 `caprof::Bind(runtime)`，只在 EXE 内调用 `Bind` 无法替其它 DLL 设置绑定。

宿主串行执行启动、停止及观察者配置。`Observe` 可安装一个状态回调，登记时及启停时接收当前代际和能力。用 `Observe(nullptr, nullptr)` 解除，回调与上下文须存活到解除或运行时销毁。回调中应避免调用运行时控制方法。

1. 调用 `Stop()` 关闭新入口，让已经开始的同步作用域及异步活动按协议结束。
2. 让调用线程退出并加入。确保异步令牌的完成路径在退出前获得执行机会。
3. 从没有持有该运行时活动作用域的控制线程调用 `Drain(timeoutMs)`，检查返回的未完成活动与在途调用数。非零时保留运行时、后端及相关模块，待剩余活动完成后重试。若只停采，返回零后可以用 `Start` 开启新代际。
4. 确认排空且所有调用方已停用后，在宿主和每个 DLL 内分别 `Bind(nullptr)`。如有观察者则解除，再按模块注册的逆序销毁，使运行时先于后端释放。
