// Test only. Interpose on the generated slots, preserving their exact generated signatures.
// Independent of the managed benchmark counters so missing/extra crossings are detectable.
namespace profiler_probe
{
    static std::atomic<unsigned> operations{}, checks{};

    template<auto Function> struct Counted;
    template<class Ret, class... Args, Ret(*Function)(Args...)>
    struct Counted<Function>
    {
        static Ret Call(Args... args)
        {
            ++operations;
            return Function(args...);
        }
    };

    static uint32_t Fetch(uint32_t id, const char* name, uint32_t version, uint32_t size,
                          void* output, void** instance)
    {
        const auto written = ca_bind_registry::GetInterfaceApi(id, name, version, size, output, instance);
        if (id != kBindingInterfaceIdcs_script__IProfilerApi || !output ||
            written != sizeof(cs_script__IProfilerApiApi_v2)) return written;
        auto& table = *static_cast<cs_script__IProfilerApiApi_v2*>(output);
        if (std::getenv("CASCADED_PROFILER_BAD_LAYOUT"))
        {
            ++table.abi_version;
            return written;
        }
        table.LastErrorCode = [](void* self) -> int32_t {
            ++checks;
            return cs_script__IProfilerApi__LastErrorCode(self);
        };
#define PROFILE_SLOT(field) table.field = &Counted<&cs_script__IProfilerApi__##field>::Call
        PROFILE_SLOT(RegisterMarker);
        PROFILE_SLOT(BeginScope);
        PROFILE_SLOT(EndScope);
        PROFILE_SLOT(Mark);
        PROFILE_SLOT(Counter);
        PROFILE_SLOT(Capabilities);
        PROFILE_SLOT(BeginAsync);
        PROFILE_SLOT(EndAsync);
#undef PROFILE_SLOT
        return written;
    }
}
