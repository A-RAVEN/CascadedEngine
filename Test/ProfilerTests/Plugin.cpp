#include <Profiler/Profiler.h>

namespace
{
    using Callback = void (*)();

    void CA_PROFILER_PLUGIN_ENTRY(Callback nested)
    {
        CA_PROFILE_SCOPE("PluginScope");
        if (nested)
            nested();
    }
}

extern "C" __declspec(dllexport) void ProfilerPluginBind(caprof::IRuntime* runtime)
{
    caprof::Bind(runtime);
}

extern "C" __declspec(dllexport) caprof::IRuntime* ProfilerPluginBinding()
{
    return caprof::Get();
}

extern "C" __declspec(dllexport) void ProfilerPluginRun(Callback nested)
{
    CA_PROFILER_PLUGIN_ENTRY(nested);
}
