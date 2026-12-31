#include <CACore/CAModuleManager.h>
#include <Profiler/BuiltinHost.h>
#include <Profiler/Profiler.h>

#include <Windows.h>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <latch>
#include <malloc.h>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

int ClippedProfilerArgumentEvaluations();

namespace
{
    thread_local bool countAllocations = false;
    thread_local size_t allocations = 0;

    void* Allocate(size_t size, size_t alignment = 0)
    {
        if (countAllocations)
            ++allocations;
        size = size ? size : 1;
        void* result = alignment ? _aligned_malloc(size, alignment) : std::malloc(size);
        if (!result)
            throw std::bad_alloc();
        return result;
    }
}

void* operator new(size_t size) { return Allocate(size); }
void* operator new[](size_t size) { return Allocate(size); }
void* operator new(size_t size, std::align_val_t alignment) { return Allocate(size, size_t(alignment)); }
void* operator new[](size_t size, std::align_val_t alignment) { return Allocate(size, size_t(alignment)); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, size_t) noexcept { std::free(memory); }
void operator delete(void* memory, std::align_val_t) noexcept { _aligned_free(memory); }
void operator delete[](void* memory, std::align_val_t) noexcept { _aligned_free(memory); }
void operator delete(void* memory, size_t, std::align_val_t) noexcept { _aligned_free(memory); }
void operator delete[](void* memory, size_t, std::align_val_t) noexcept { _aligned_free(memory); }

#define REQUIRE(...) do { if (!(__VA_ARGS__)) { \
    std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::abort(); \
} } while (0)

namespace
{
    using namespace caprof;
    constexpr auto basicCapabilities = Zones | Marks | Counters | Threads | Frames;

    enum class EventKind { Begin, End, Mark, Counter, Thread, Frame, BeginAsync, EndAsync };

    struct Event
    {
        EventKind kind;
        MarkerId id;
        Token token;
        std::thread::id thread;
        uint64_t time;
        double value;
        std::string text;
    };

    struct Registration
    {
        MarkerId id;
        Marker text;
    };

    class Recorder final : public IBackend
    {
        std::string_view name;
        uint32_t capabilities;
        std::mutex mutex;
        std::unordered_map<std::thread::id, std::vector<MarkerId>> stacks;

        void Record(EventKind kind, MarkerId id = 0, Token token = 0, double value = 0, const char* text = "")
        {
            events.push_back({kind, id, token, std::this_thread::get_id(), ++clockReads, value, text});
        }

        void ProbeReentry()
        {
            static thread_local bool probing = false;
            if (!reenter || probing)
                return;
            probing = true;
            ++reentryProbes;
            CA_PROFILE_MARK("backend instrumentation");
            probing = false;
        }

    public:
        explicit Recorder(std::string_view name = "record", uint32_t capabilities = basicCapabilities)
            : name(name), capabilities(capabilities) {}

        std::vector<Event> events;
        std::vector<Registration> registrations;
        uint64_t clockReads = 0;
        bool reenter = false;
        bool acceptRegistration = true;
        bool acceptScope = true;
        bool acceptActivity = true;
        std::atomic<unsigned> reentryProbes = 0;

        std::string_view Name() const noexcept override { return name; }
        uint32_t Capabilities() const noexcept override { return capabilities; }

        bool Register(MarkerId id, const Marker& marker) noexcept override
        {
            ProbeReentry();
            if (!acceptRegistration)
                return false;
            std::scoped_lock lock(mutex);
            registrations.push_back({id, marker});
            return true;
        }

        bool Begin(MarkerId id) noexcept override
        {
            ProbeReentry();
            if (!acceptScope)
                return false;
            std::scoped_lock lock(mutex);
            stacks[std::this_thread::get_id()].push_back(id);
            Record(EventKind::Begin, id);
            return true;
        }

        void End() noexcept override
        {
            ProbeReentry();
            std::scoped_lock lock(mutex);
            auto& stack = stacks[std::this_thread::get_id()];
            REQUIRE(!stack.empty());
            Record(EventKind::End, stack.back());
            stack.pop_back();
        }

        void Mark(MarkerId id) noexcept override
        {
            std::scoped_lock lock(mutex);
            Record(EventKind::Mark, id);
        }

        void Counter(MarkerId id, double value) noexcept override
        {
            std::scoped_lock lock(mutex);
            Record(EventKind::Counter, id, 0, value);
        }

        void ThreadName(const char* name) noexcept override
        {
            std::scoped_lock lock(mutex);
            Record(EventKind::Thread, 0, 0, 0, name);
        }

        void FrameMark(MarkerId id) noexcept override
        {
            std::scoped_lock lock(mutex);
            Record(EventKind::Frame, id);
        }

        bool BeginAsync(MarkerId id, Token token) noexcept override
        {
            if (!acceptActivity)
                return false;
            std::scoped_lock lock(mutex);
            Record(EventKind::BeginAsync, id, token);
            return true;
        }

        void EndAsync(Token token) noexcept override
        {
            std::scoped_lock lock(mutex);
            Record(EventKind::EndAsync, 0, token);
        }

        const Marker& Description(MarkerId id) const
        {
            for (const auto& registration : registrations)
                if (registration.id == id)
                    return registration.text;
            REQUIRE(false);
            std::abort();
        }
    };

    // Observe registrations at the public boundary, before runtime deduplication.
    class RegistrationProbe final : public IRuntime
    {
        IRuntime& runtime;
    public:
        explicit RegistrationProbe(IRuntime& runtime) : IRuntime(runtime.admission), runtime(runtime) {}
        std::atomic<unsigned> registrations = 0;

        bool Start(std::string_view name, std::span<IBackend* const> choices) override { return runtime.Start(name, choices); }
        void Stop() override { runtime.Stop(); }
        uint32_t Drain(uint32_t timeoutMs) override { return runtime.Drain(timeoutMs); }
        bool Observe(StateCallback callback, void* context) override { return runtime.Observe(callback, context); }
        uint32_t Capabilities() const noexcept override { return runtime.Capabilities(); }
        MarkerId RegisterMarker(const Marker& marker) override { ++registrations; return runtime.RegisterMarker(marker); }
        Token BeginScope(MarkerId id) override { return runtime.BeginScope(id); }
        bool EndScope(Token token) override { return runtime.EndScope(token); }
        void Mark(MarkerId id) override { runtime.Mark(id); }
        void Counter(MarkerId id, double value) override { runtime.Counter(id, value); }
        void ThreadName(const char* name) override { runtime.ThreadName(name); }
        void FrameMark(MarkerId id) override { runtime.FrameMark(id); }
        Token BeginAsync(MarkerId id) override { return runtime.BeginAsync(id); }
        bool EndAsync(Token token) override { return runtime.EndAsync(token); }
    };

    void Start(IRuntime& runtime, Recorder& backend)
    {
        IBackend* choices[] = {&backend};
        REQUIRE(runtime.Start(backend.Name(), choices));
        Bind(&runtime);
    }

    void Finish(IRuntime& runtime)
    {
        runtime.Stop();
        REQUIRE(runtime.Drain(0) == 0);
        Bind(nullptr);
    }

    void ExerciseMacros(int& evaluated)
    {
        const auto label = [&](const char* text) { ++evaluated; return text; };
        const auto value = [&]() { ++evaluated; return 6.5; };
        CA_PROFILE_SCOPE(label("outer")); CA_PROFILE_SCOPE(label("inner"));
        CA_PROFILE_FUNCTION();
        CA_PROFILE_MARK(label("marker"));
        CA_PROFILE_COUNTER(label("counter"), value());
        CA_PROFILE_THREAD(label("profiler test thread"));
        CA_PROFILE_FRAME(label("boundary"));
    }

    void CheckMacroEvents(const Recorder& backend)
    {
        const auto& events = backend.events;
        constexpr EventKind sequence[] = {EventKind::Begin, EventKind::Begin, EventKind::Begin, EventKind::Mark,
            EventKind::Counter, EventKind::Thread, EventKind::Frame, EventKind::End, EventKind::End, EventKind::End};
        REQUIRE(events.size() == std::size(sequence));
        REQUIRE(backend.clockReads == events.size());
        for (size_t i = 0; i < events.size(); ++i)
        {
            REQUIRE(events[i].kind == sequence[i]);
            REQUIRE(events[i].time == i + 1);
            REQUIRE(events[i].thread == std::this_thread::get_id());
        }
        REQUIRE(events[0].id == events[9].id && events[1].id == events[8].id && events[2].id == events[7].id);
        REQUIRE(std::string_view(backend.Description(events[0].id).name) == "outer");
        REQUIRE(std::string_view(backend.Description(events[1].id).name) == "inner");
        REQUIRE(std::string_view(backend.Description(events[2].id).name).ends_with("ExerciseMacros"));
        REQUIRE(std::string_view(backend.Description(events[3].id).name) == "marker");
        REQUIRE(std::string_view(backend.Description(events[4].id).name) == "counter" && events[4].value == 6.5);
        REQUIRE(events[5].text == "profiler test thread");
        REQUIRE(std::string_view(backend.Description(events[6].id).name) == "boundary");
    }

    struct ObservedState { uint32_t generation; uint32_t capabilities; };

    void StoreState(void* context, uint32_t generation, uint32_t capabilities)
    {
        static_cast<std::vector<ObservedState>*>(context)->push_back({generation, capabilities});
    }

    void SelectionAndOverhead(IRuntime& runtime)
    {
        Recorder selected;
        Recorder wrong("earlier");
        Recorder duplicate;
        IBackend* choices[] = {&wrong, &selected};
        IBackend* conflicts[] = {&selected, &duplicate};
        REQUIRE(runtime.Start("", choices));
        REQUIRE(!runtime.Start("missing", choices));
        REQUIRE(!runtime.Start("record", {}));
        REQUIRE(!runtime.Start("record", conflicts));
        REQUIRE(runtime.Generation() == 0 && runtime.Capabilities() == 0);
        REQUIRE(runtime.RegisterMarker({"disabled"}) == 0);

        std::vector<ObservedState> states;
        REQUIRE(runtime.Observe(StoreState, &states));
        REQUIRE(!runtime.Observe(StoreState, &states));
        REQUIRE(states.size() == 1 && states[0].generation == 0 && states[0].capabilities == 0);
        REQUIRE(runtime.Start("record", choices));
        const uint32_t generation = runtime.Generation();
        REQUIRE(generation != 0 && runtime.Capabilities() == basicCapabilities);
        REQUIRE(states.size() == 2 && states[1].generation == generation && states[1].capabilities == basicCapabilities);
        REQUIRE(!runtime.Start("earlier", choices));

        RegistrationProbe probe(runtime);
        Bind(&probe);
        REQUIRE(ClippedProfilerArgumentEvaluations() == 0);
        REQUIRE(probe.registrations == 0 && selected.clockReads == 0);
        int evaluated = 0;
        ExerciseMacros(evaluated);
        REQUIRE(evaluated == 7);
        CheckMacroEvents(selected);
        REQUIRE(probe.registrations == 6 && selected.registrations.size() == 6);
        ExerciseMacros(evaluated);
        REQUIRE(evaluated == 9);
        REQUIRE(probe.registrations == 6 && selected.registrations.size() == 6);
        REQUIRE(wrong.clockReads == 0 && duplicate.clockReads == 0);
        REQUIRE(wrong.registrations.empty() && duplicate.registrations.empty());

        runtime.Stop();
        REQUIRE(runtime.Drain(0) == 0);
        REQUIRE(states.size() == 3 && states[2].generation == 0 && states[2].capabilities == 0);
        REQUIRE(runtime.Observe(nullptr, nullptr));

        const uint64_t reads = selected.clockReads;
        allocations = 0;
        countAllocations = true;
        for (unsigned i = 0; i < 1000; ++i)
            ExerciseMacros(evaluated);
        countAllocations = false;
        REQUIRE(allocations == 0 && evaluated == 9);
        REQUIRE(probe.registrations == 6 && selected.registrations.size() == 6);
        REQUIRE(selected.clockReads == reads && selected.events.size() == reads);
        Bind(nullptr);
    }

    void MarkerMetadata(IRuntime& runtime)
    {
        Recorder backend;
        Start(runtime, backend);
        char name[] = "copied name";
        char category[] = "test category";
        char function[] = "test function";
        char file[] = "test file";
        const Marker marker{name, category, function, file, 32};
        const auto id = runtime.RegisterMarker(marker);
        REQUIRE(id != 0 && runtime.RegisterMarker(marker) == id);
        name[0] = category[0] = function[0] = file[0] = '_';
        const auto& stored = backend.Description(id);
        REQUIRE(std::string_view(stored.name) == "copied name");
        REQUIRE(std::string_view(stored.category) == "test category");
        REQUIRE(std::string_view(stored.function) == "test function");
        REQUIRE(std::string_view(stored.file) == "test file" && stored.line == 32);
        REQUIRE(runtime.RegisterMarker({"copied name", "test category", "test function", "test file", 32}) == id);
        REQUIRE(runtime.RegisterMarker({"renamed", "test category", "test function", "test file", 32}) != id);
        REQUIRE(runtime.RegisterMarker({"copied name", "other", "test function", "test file", 32}) != id);
        REQUIRE(runtime.RegisterMarker({"copied name", "test category", "other", "test file", 32}) != id);
        REQUIRE(runtime.RegisterMarker({"copied name", "test category", "test function", "other", 32}) != id);
        REQUIRE(runtime.RegisterMarker({"copied name", "test category", "test function", "test file", 33}) != id);
        REQUIRE(backend.registrations.size() == 6);
        REQUIRE(runtime.RegisterMarker({""}) == 0);
        REQUIRE(runtime.RegisterMarker({nullptr}) == 0);
        const std::string overlong(1025, 'x');
        REQUIRE(runtime.RegisterMarker({overlong.c_str()}) == 0);
        REQUIRE(runtime.RegisterMarker({"name", overlong.c_str()}) == 0);
        const std::string longest(1024, 'x');
        REQUIRE(runtime.RegisterMarker({longest.c_str()}) != 0);
        REQUIRE(backend.registrations.size() == 7);
        const MarkerId invalid = (MarkerId(runtime.Generation()) << 32) | 8193;
        REQUIRE(runtime.BeginScope(invalid) == 0 && runtime.BeginAsync(invalid) == 0);
        runtime.Mark(invalid);
        runtime.Counter(invalid, 0);
        runtime.FrameMark(invalid);
        REQUIRE(backend.events.empty());
        Finish(runtime);

        Recorder countLimited;
        Start(runtime, countLimited);
        const auto first = runtime.RegisterMarker({"count", "", "", "", 1});
        REQUIRE(first != 0);
        for (uint32_t line = 2; line <= 8192; ++line)
            REQUIRE(runtime.RegisterMarker({"count", "", "", "", line}) != 0);
        REQUIRE(runtime.RegisterMarker({"count", "", "", "", 8193}) == 0);
        REQUIRE(runtime.RegisterMarker({"count", "", "", "", 1}) == first);
        REQUIRE(countLimited.registrations.size() == 8192);
        Finish(runtime);

        Recorder byteLimited;
        Start(runtime, byteLimited);
        const std::string payload(1000, 'a');
        constexpr uint32_t byteCapacity = (1u << 20) / (1000 + 4);
        for (uint32_t line = 1; line <= byteCapacity; ++line)
            REQUIRE(runtime.RegisterMarker({payload.c_str(), "", "", "", line}) != 0);
        REQUIRE(runtime.RegisterMarker({payload.c_str(), "", "", "", byteCapacity + 1}) == 0);
        REQUIRE(byteLimited.registrations.size() == byteCapacity);
        REQUIRE(runtime.RegisterMarker({payload.c_str(), "", "", "", 1}) == byteLimited.registrations.front().id);
        REQUIRE(runtime.RegisterMarker({"fits in the remaining bytes"}) != 0);
        Finish(runtime);
    }

    void ConcurrentSite()
    {
        CA_PROFILE_SCOPE("worker zone");
        CA_PROFILE_MARK("worker instant");
    }

    void ParallelGeneration(IRuntime& runtime)
    {
        constexpr size_t workerCount = 4;
        constexpr size_t iterations = 40;
        Recorder first;
        Recorder second;
        MarkerId oldId = 0;
        for (Recorder* backend : {&first, &second})
        {
            Start(runtime, *backend);
            RegistrationProbe probe(runtime);
            Bind(&probe);
            std::latch ready(workerCount);
            std::latch go(1);
            std::array<std::thread, workerCount> workers;
            for (auto& worker : workers)
                worker = std::thread([&] {
                    ready.count_down();
                    go.wait();
                    for (size_t i = 0; i < iterations; ++i)
                        ConcurrentSite();
                });
            ready.wait();
            go.count_down();
            for (auto& worker : workers)
                worker.join();
            REQUIRE(backend->registrations.size() == 2);
            REQUIRE(probe.registrations >= 2 && probe.registrations <= 2 * workerCount);
            REQUIRE(backend->events.size() == 3 * workerCount * iterations);

            std::unordered_map<std::thread::id, size_t> steps;
            constexpr EventKind sequence[] = {EventKind::Begin, EventKind::Mark, EventKind::End};
            MarkerId zone = 0;
            for (const auto& event : backend->events)
            {
                REQUIRE(event.kind == sequence[steps[event.thread]++ % std::size(sequence)]);
                REQUIRE(uint32_t(event.id >> 32) == runtime.Generation());
                if (event.kind == EventKind::Begin || event.kind == EventKind::End)
                {
                    if (!zone)
                        zone = event.id;
                    REQUIRE(event.id == zone);
                }
            }
            REQUIRE(steps.size() == workerCount);
            for (const auto& [thread, count] : steps)
                REQUIRE(count == 3 * iterations);
            if (oldId)
            {
                REQUIRE(zone != oldId && runtime.BeginScope(oldId) == 0);
                runtime.Mark(oldId);
                REQUIRE(backend->events.size() == 3 * workerCount * iterations);
            }
            oldId = zone;
            Finish(runtime);
        }
    }

    void BackendReentry(IRuntime& runtime)
    {
        Recorder backend;
        backend.reenter = true;
        Start(runtime, backend);
        {
            CA_PROFILE_SCOPE("instrumented backend");
        }
        REQUIRE(backend.registrations.size() == 1);
        REQUIRE(backend.reentryProbes == 3);
        REQUIRE(backend.events.size() == 2);
        REQUIRE(backend.events[0].kind == EventKind::Begin && backend.events[1].kind == EventKind::End);
        REQUIRE(backend.events[0].id == backend.events[1].id);
        const auto id = backend.events[0].id;
        REQUIRE(runtime.BeginAsync(id) == 0 && !runtime.EndAsync(1));
        REQUIRE(backend.events.size() == 2);
        Finish(runtime);
    }

    void BackendRejection(IRuntime& runtime)
    {
        Recorder backend("rejecting", Zones | Async);
        backend.acceptRegistration = backend.acceptScope = backend.acceptActivity = false;
        Start(runtime, backend);
        REQUIRE(runtime.RegisterMarker({"may be accepted on retry"}) == 0);
        backend.acceptRegistration = true;
        const auto id = runtime.RegisterMarker({"may be accepted on retry"});
        REQUIRE(id != 0 && backend.registrations.size() == 1);
        REQUIRE(runtime.BeginScope(id) == 0 && runtime.BeginAsync(id) == 0);
        runtime.Mark(id);
        runtime.Counter(id, 1);
        runtime.ThreadName("unsupported");
        runtime.FrameMark(id);
        REQUIRE(backend.events.empty() && runtime.Drain(0) == 0);
        backend.acceptScope = backend.acceptActivity = true;
        const auto zone = runtime.BeginScope(id);
        const auto activity = runtime.BeginAsync(id);
        REQUIRE(zone != 0 && activity != 0);
        REQUIRE(runtime.EndScope(zone) && runtime.EndAsync(activity));
        REQUIRE(backend.events.size() == 4);
        Finish(runtime);
    }

    void StopAndDrain(IRuntime& runtime)
    {
        Recorder backend("async", basicCapabilities | Async);
        Recorder next;
        Start(runtime, backend);
        const auto generation = runtime.Generation();
        const auto firstId = runtime.RegisterMarker({"outer sync"});
        const auto secondId = runtime.RegisterMarker({"inner sync"});
        const auto asyncId = runtime.RegisterMarker({"cross-thread async"});
        std::latch acquired(1);
        std::latch release(1);
        Token outer = 0;
        Token inner = 0;
        Token async = 0;
        std::thread worker([&] {
            outer = runtime.BeginScope(firstId);
            inner = runtime.BeginScope(secondId);
            async = runtime.BeginAsync(asyncId);
            REQUIRE(outer && inner && async && outer != inner && inner != async && outer != async);
            REQUIRE(!runtime.EndScope(outer));
            REQUIRE(!runtime.EndScope(async));
            REQUIRE(!runtime.EndAsync(inner));
            acquired.count_down();
            release.wait();
            REQUIRE(runtime.EndScope(inner));
            REQUIRE(!runtime.EndScope(inner));
            REQUIRE(runtime.EndScope(outer));
            REQUIRE(!runtime.EndScope(outer));
        });
        acquired.wait();
        REQUIRE(!runtime.EndScope(inner));
        REQUIRE(!runtime.EndScope(0));
        runtime.Stop();
        REQUIRE(runtime.Generation() == 0 && runtime.Capabilities() == 0);
        REQUIRE(runtime.Drain(1) == 3);
        IBackend* choices[] = {&next};
        REQUIRE(!runtime.Start("record", choices));
        REQUIRE(runtime.BeginScope(firstId) == 0);
        REQUIRE(runtime.BeginAsync(asyncId) == 0);
        REQUIRE(runtime.RegisterMarker({"after stop"}) == 0);
        runtime.Mark(firstId);
        REQUIRE(backend.events.size() == 3);
        REQUIRE(runtime.EndAsync(async));
        REQUIRE(!runtime.EndAsync(async));
        REQUIRE(runtime.Drain(0) == 2);
        REQUIRE(!runtime.Start("record", choices));
        release.count_down();
        worker.join();
        REQUIRE(runtime.Drain(0) == 0);

        const auto& events = backend.events;
        REQUIRE(events.size() == 6);
        REQUIRE(events[0].kind == EventKind::Begin && events[0].id == firstId);
        REQUIRE(events[1].kind == EventKind::Begin && events[1].id == secondId);
        REQUIRE(events[2].kind == EventKind::BeginAsync && events[2].id == asyncId && events[2].token == async);
        REQUIRE(events[3].kind == EventKind::EndAsync && events[3].token == async);
        REQUIRE(events[3].thread == std::this_thread::get_id() && events[2].thread != events[3].thread);
        REQUIRE(events[4].kind == EventKind::End && events[4].id == secondId);
        REQUIRE(events[5].kind == EventKind::End && events[5].id == firstId);
        REQUIRE(events[0].thread == events[5].thread && events[1].thread == events[4].thread);

        Start(runtime, next);
        REQUIRE(runtime.Generation() != generation);
        REQUIRE(runtime.BeginScope(firstId) == 0);
        const auto freshId = runtime.RegisterMarker({"outer sync"});
        REQUIRE(freshId && freshId != firstId);
        const auto fresh = runtime.BeginScope(freshId);
        REQUIRE(fresh && fresh != outer && fresh != inner && fresh != async);
        REQUIRE(!runtime.EndScope(outer) && !runtime.EndScope(inner) && !runtime.EndAsync(async));
        REQUIRE(runtime.EndScope(fresh));
        REQUIRE(next.events.size() == 2);
        Finish(runtime);
    }

    using Callback = void (*)();

    class Plugin
    {
        std::filesystem::path path;
        HMODULE module;

        template<class T> T Export(const char* name) const
        {
            auto address = GetProcAddress(module, name);
            REQUIRE(address);
            return reinterpret_cast<T>(address);
        }

    public:
        void (*BindRuntime)(IRuntime*);
        IRuntime* (*Binding)();
        void (*Run)(Callback);

        explicit Plugin(std::filesystem::path path) : path(std::move(path)), module(LoadLibraryW(this->path.c_str()))
        {
            if (!module)
                std::fprintf(stderr, "LoadLibraryW failed with error %lu\n", GetLastError());
            REQUIRE(module);
            BindRuntime = Export<decltype(BindRuntime)>("ProfilerPluginBind");
            Binding = Export<decltype(Binding)>("ProfilerPluginBinding");
            Run = Export<decltype(Run)>("ProfilerPluginRun");
        }

        void Unload()
        {
            REQUIRE(Binding() == nullptr);
            REQUIRE(FreeLibrary(module));
            REQUIRE(GetModuleHandleW(path.filename().c_str()) == nullptr);
        }
    };

    Plugin* nestedPlugin = nullptr;

    void RunNestedPlugin()
    {
        nestedPlugin->Run(nullptr);
    }

    void RunDllScopes(const Plugin& first, Plugin& second)
    {
        CA_PROFILE_SCOPE("host scope");
        nestedPlugin = &second;
        first.Run(RunNestedPlugin);
        nestedPlugin = nullptr;
    }

    bool HasUnifiedTrace(const Recorder& recorder)
    {
        const auto& events = recorder.events;
        if (events.size() != 6 || recorder.registrations.size() != 3)
            return false;
        for (size_t i = 0; i < 3; ++i)
        {
            if (events[i].kind != EventKind::Begin || events[5 - i].kind != EventKind::End ||
                events[i].id != events[5 - i].id || events[i].thread != std::this_thread::get_id() ||
                events[5 - i].thread != events[i].thread)
                return false;
        }
        const auto& host = recorder.Description(events[0].id);
        const auto& a = recorder.Description(events[1].id);
        const auto& b = recorder.Description(events[2].id);
        return std::string_view(host.name) == "host scope" && std::string_view(a.name) == "PluginScope" &&
            std::string_view(b.name) == "PluginScope" && std::string_view(a.function).ends_with("ProfilePluginA") &&
            std::string_view(b.function).ends_with("ProfilePluginB") && events[1].id != events[2].id;
    }

    void DllIsolation(IRuntime& runtime, IRuntime& separate)
    {
        std::array<wchar_t, 32768> exePath;
        const DWORD length = GetModuleFileNameW(nullptr, exePath.data(), static_cast<DWORD>(exePath.size()));
        REQUIRE(length > 0 && length < exePath.size());
        const auto directory = std::filesystem::path(exePath.data()).parent_path();
        Plugin first(directory / L"ProfilerTestPluginA.dll");
        Plugin second(directory / L"ProfilerTestPluginB.dll");
        REQUIRE(first.Binding() == nullptr && second.Binding() == nullptr);

        Recorder splitHost;
        Recorder splitGuest;
        Start(separate, splitGuest);
        Start(runtime, splitHost);
        REQUIRE(runtime.Generation() != separate.Generation());
        first.Run(nullptr);
        second.Run(nullptr);
        REQUIRE(splitHost.events.empty() && splitGuest.events.empty());
        first.BindRuntime(&runtime);
        REQUIRE(first.Binding() == &runtime && second.Binding() == nullptr);
        second.BindRuntime(&separate);
        REQUIRE(second.Binding() == &separate && Get() == &runtime);
        RunDllScopes(first, second);
        REQUIRE(splitHost.events.size() == 4 && splitGuest.events.size() == 2);
        REQUIRE(!HasUnifiedTrace(splitHost) && !HasUnifiedTrace(splitGuest));
        REQUIRE(runtime.BeginScope(splitGuest.events[0].id) == 0);
        REQUIRE(separate.BeginScope(splitHost.events[0].id) == 0);
        Finish(runtime);
        Finish(separate);

        Recorder shared;
        Start(runtime, shared);
        second.BindRuntime(&runtime);
        REQUIRE(first.Binding() == &runtime && second.Binding() == &runtime && Get() == &runtime);
        RunDllScopes(first, second);
        REQUIRE(HasUnifiedTrace(shared));
        Finish(runtime);
        second.BindRuntime(nullptr);
        first.BindRuntime(nullptr);
        second.Unload();
        first.Unload();
        REQUIRE(HasUnifiedTrace(shared));
        REQUIRE(std::string_view(shared.Description(shared.events[1].id).file).ends_with("Plugin.cpp"));
        REQUIRE(std::string_view(shared.Description(shared.events[2].id).file).ends_with("Plugin.cpp"));
    }

    std::filesystem::path BuiltinDllBesideExe()
    {
        wchar_t buf[MAX_PATH]{};
        DWORD len = ::GetModuleFileNameW(nullptr, buf, MAX_PATH);
        REQUIRE(len > 0 && len < MAX_PATH);
        return BuiltinProfilerHost::DefaultDllPath(std::filesystem::path(buf, buf + len).parent_path());
    }

    void BuiltinProfilerLifecycleStressAndTimeout(IRuntime& runtime, IRuntime& separate)
    {
        auto dllPath = BuiltinDllBesideExe();
        REQUIRE(BuiltinProfilerHost::IsDllAvailable(dllPath));
        REQUIRE(::GetModuleHandleW(L"Profiler_Builtin.dll") == nullptr);

        auto tmpDir = std::filesystem::temp_directory_path() / ("cascaded-builtin-prof-test-" + std::to_string(::GetCurrentProcessId()));
        std::filesystem::create_directories(tmpDir);
        auto p1 = (tmpDir / "session1.capf").string();
        auto p2 = (tmpDir / "session2.capf").string();
        auto pStress = (tmpDir / "stress.capf").string();
        auto pTimeout = (tmpDir / "timeout.capf").string();

        // A. Repeated Load -> mixed sync/async + zero-alloc hot path -> Stop/Drain -> Seal -> FreeLibrary
        BuiltinProfilerHost host;
        CAProfilerBuiltinBudget budget{};
        budget.structSize = sizeof(budget);
        budget.maxBytes = 2ull * 1024ull * 1024ull;
        std::string err;
        REQUIRE(host.Start(&runtime, dllPath, &budget, err));
        REQUIRE(::GetModuleHandleW(L"Profiler_Builtin.dll") != nullptr);
        Bind(&runtime);

        runtime.ThreadName("TestMain");
        auto mParent = runtime.RegisterMarker({"ParentZone", "C++", "BuiltinTest", __FILE__, __LINE__});
        auto mChild = runtime.RegisterMarker({"ChildZone", "C++", "BuiltinTest", __FILE__, __LINE__});
        auto mMark = runtime.RegisterMarker({"TestMark", "C++", "BuiltinTest", __FILE__, __LINE__});
        auto mCounter = runtime.RegisterMarker({"TestCounter", "Metric", "BuiltinTest", __FILE__, __LINE__});
        auto mAsync = runtime.RegisterMarker({"CrossAsync", "IO", "BuiltinTest", __FILE__, __LINE__});
        REQUIRE(mParent && mChild && mMark && mCounter && mAsync);

        // Warm up thread-local slot binding, then assert ZERO heap allocations on steady-state IRuntime sync+async paths!
        {
            auto t0 = runtime.BeginScope(mParent);
            REQUIRE(t0 != 0);
            REQUIRE(runtime.EndScope(t0));
            auto a0 = runtime.BeginAsync(mAsync);
            REQUIRE(a0 != 0);
            REQUIRE(runtime.EndAsync(a0));
        }

        allocations = 0;
        countAllocations = true;
        for (int i = 0; i < 64; ++i)
        {
            auto tp = runtime.BeginScope(mParent);
            auto tc = runtime.BeginScope(mChild);
            runtime.Mark(mMark);
            runtime.Counter(mCounter, double(i));
            REQUIRE(runtime.EndScope(tc));
            REQUIRE(runtime.EndScope(tp));
            auto ta = runtime.BeginAsync(mAsync);
            REQUIRE(ta != 0);
            REQUIRE(runtime.EndAsync(ta));
        }
        countAllocations = false;
        REQUIRE(allocations == 0);

        // Cross-thread async activity + short-lived worker thread exiting BEFORE Stop
        auto crossTok = runtime.BeginAsync(mAsync);
        REQUIRE(crossTok != 0);
        {
            std::thread shortWorker([&]() {
                runtime.ThreadName("ShortLivedWorker");
                auto s = runtime.BeginScope(mChild);
                REQUIRE(s != 0);
                REQUIRE(runtime.EndScope(s));
                REQUIRE(runtime.EndAsync(crossTok));
            });
            shortWorker.join();
        }

        CAProfilerBuiltinStats stats1{};
        REQUIRE(host.StopAndUnload(p1, 2000u, &stats1, err));
        REQUIRE(stats1.drainedCleanly == 1u && stats1.outstandingAtStop == 0u);
        REQUIRE(stats1.zoneCount >= 129u && stats1.markCount >= 64u && stats1.counterCount >= 64u && stats1.asyncCount >= 66u);
        REQUIRE(stats1.usedBytes <= budget.maxBytes);
        REQUIRE(::GetModuleHandleW(L"Profiler_Builtin.dll") == nullptr);

        // Reload second session and verify distinct sessionId + isolated data + clean unload
        REQUIRE(host.Start(&runtime, dllPath, &budget, err));
        auto m2 = runtime.RegisterMarker({"SecondSessionZone", "C++", "BuiltinTest", __FILE__, __LINE__});
        REQUIRE(m2 != 0);
        auto t2 = runtime.BeginScope(m2);
        REQUIRE(t2 != 0 && runtime.EndScope(t2));
        CAProfilerBuiltinStats stats2{};
        REQUIRE(host.StopAndUnload(p2, 2000u, &stats2, err));
        REQUIRE(stats2.drainedCleanly == 1u && stats2.sessionId != stats1.sessionId && stats2.zoneCount == 1u);
        REQUIRE(::GetModuleHandleW(L"Profiler_Builtin.dll") == nullptr);

        // B. Multi-thread no-FrameMark stress with tight budget + drop accounting + exited thread retention
        CAProfilerBuiltinBudget tight{};
        tight.structSize = sizeof(tight);
        tight.maxBytes = 96ull * 1024ull;
        tight.maxThreads = 4u;
        tight.maxStackDepth = 6u;
        tight.maxMarkers = 24u;
        tight.maxAsyncActivities = 8u;
        REQUIRE(host.Start(&runtime, dllPath, &tight, err));

        auto mStress = runtime.RegisterMarker({"StressZone", "C++", "Stress", __FILE__, __LINE__});
        auto mStressAsync = runtime.RegisterMarker({"StressAsync", "IO", "Stress", __FILE__, __LINE__});
        REQUIRE(mStress && mStressAsync);

        // Trigger MarkerBudget drops
        for (int i = 0; i < 40; ++i)
        {
            std::string dynName = "DynMarker_" + std::to_string(i);
            (void)runtime.RegisterMarker({dynName.c_str(), "Dyn", "Stress", __FILE__, __LINE__});
        }
        // Trigger AsyncBudget drops
        std::vector<Token> liveAsync;
        for (int i = 0; i < 20; ++i)
        {
            Token tok = runtime.BeginAsync(mStressAsync);
            if (tok) liveAsync.push_back(tok);
        }
        for (Token tok : liveAsync) REQUIRE(runtime.EndAsync(tok));

        // 6 worker threads (> maxThreads=4), deep nesting (> maxStackDepth=6), many zones (> buffer), NO FrameMark
        std::vector<std::thread> workers;
        for (int w = 0; w < 6; ++w)
        {
            workers.emplace_back([&, w]() {
                std::string tname = "StressW" + std::to_string(w);
                runtime.ThreadName(tname.c_str());
                // Deep nesting to hit StackOverflow
                std::vector<Token> nested;
                for (int d = 0; d < 10; ++d)
                {
                    Token tok = runtime.BeginScope(mStress);
                    if (tok) nested.push_back(tok);
                }
                while (!nested.empty())
                {
                    REQUIRE(runtime.EndScope(nested.back()));
                    nested.pop_back();
                }
                // Flood zones to hit BufferFull
                for (int iter = 0; iter < 1200; ++iter)
                {
                    Token tok = runtime.BeginScope(mStress);
                    if (tok) REQUIRE(runtime.EndScope(tok));
                }
            });
        }
        for (auto& th : workers) th.join();

        CAProfilerBuiltinStats stressStats{};
        REQUIRE(host.StopAndUnload(pStress, 2000u, &stressStats, err));
        REQUIRE(stressStats.drainedCleanly == 1u);
        REQUIRE(stressStats.usedBytes <= tight.maxBytes);
        REQUIRE(stressStats.zoneCount > 0u);
        REQUIRE(stressStats.dropThreadBudget > 0u);
        REQUIRE(stressStats.dropStackOverflow > 0u);
        REQUIRE(stressStats.dropBufferFull > 0u);
        REQUIRE(stressStats.dropMarkerBudget > 0u);
        REQUIRE(stressStats.dropAsyncBudget > 0u);
        REQUIRE(::GetModuleHandleW(L"Profiler_Builtin.dll") == nullptr);

        // C. Drain-timeout safety retention: worker holds open parent past Drain(30ms) with a completed child inside it.
        {
            BuiltinProfilerHost timeoutHost;
            REQUIRE(timeoutHost.Start(&separate, dllPath, &budget, err));
            auto mHold = separate.RegisterMarker({"HeldParentScope", "C++", "TimeoutTest", __FILE__, __LINE__});
            auto mChildDone = separate.RegisterMarker({"CompletedChildInHeldParent", "C++", "TimeoutTest", __FILE__, __LINE__});
            REQUIRE(mHold != 0 && mChildDone != 0);
            std::latch entered(1);
            std::latch release(1);
            std::thread holder([&]() {
                Token tok = separate.BeginScope(mHold);
                REQUIRE(tok != 0);
                Token child = separate.BeginScope(mChildDone);
                REQUIRE(child != 0 && separate.EndScope(child));
                entered.count_down();
                release.wait();
                REQUIRE(separate.EndScope(tok));
            });
            entered.wait();
            std::string timeoutOut = pTimeout;
            if (const char* envTimeout = std::getenv("CASCADED_PROF_TIMEOUT_OUT"); envTimeout && *envTimeout)
            {
                timeoutOut = envTimeout;
            }
            CAProfilerBuiltinStats tStats{};
            bool ok = timeoutHost.StopAndUnload(timeoutOut, 30u, &tStats, err);
            REQUIRE(!ok);
            REQUIRE(tStats.drainedCleanly == 0u && tStats.outstandingAtStop >= 1u);
            REQUIRE(tStats.zoneCount >= 1u && tStats.dropIncompleteParent >= 1u);
            REQUIRE(timeoutHost.HasRetainedTimeoutSession());
            // DLL MUST remain loaded while worker still holds its scope!
            REQUIRE(::GetModuleHandleW(L"Profiler_Builtin.dll") != nullptr);
            release.count_down();
            holder.join();
            REQUIRE(separate.Drain(1000u) == 0u);
        }

        Bind(nullptr);
        std::error_code ec;
        std::filesystem::remove_all(tmpDir, ec);
    }

    void GpuCorrelationHostGatingAndBoundedStorage(IRuntime& runtime)
    {
        wchar_t exePath[MAX_PATH]{};
        DWORD len = ::GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        REQUIRE(len > 0);
        std::filesystem::path exeDir = std::filesystem::path(exePath).parent_path();
        std::filesystem::path dllPath = BuiltinProfilerHost::DefaultDllPath(exeDir);
        REQUIRE(BuiltinProfilerHost::IsDllAvailable(dllPath));

        std::filesystem::path tmpDir = std::filesystem::temp_directory_path() /
            ("cascaded_p5_proftest_" + std::to_string(::GetCurrentProcessId()));
        std::filesystem::create_directories(tmpDir);
        auto toUtf8 = [](const std::filesystem::path& p) {
            auto u8 = p.u8string();
            return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
        };

        Bind(&runtime);
        BuiltinProfilerHost host;
        CAProfilerBuiltinBudget budget{};
        budget.structSize = sizeof(budget);
        budget.maxBytes = 256ull * 1024ull;
        budget.maxThreads = 8u;
        budget.maxStackDepth = 32u;
        budget.maxMarkers = 128u;
        budget.maxAsyncActivities = 64u;

        std::string err;
        REQUIRE(host.Start(&runtime, dllPath, &budget, err));
        uint64_t const sid1 = host.ActiveSessionId();
        REQUIRE(sid1 != 0);

        // Record valid calibration sample
        CAProfilerGpuCalibrationInput cal{};
        cal.structSize = sizeof(cal);
        cal.backendGeneration = 7u;
        cal.sessionId = sid1;
        cal.backendInstanceId = 0xABCDEF01ull;
        cal.queueType = 1u; // Direct
        cal.valid = 1u;
        cal.cpuTimestampNs = 1000000ull;
        cal.gpuTimestampNs = 5000000ull;
        cal.maxDeviationNs = 25000ull;
        cal.validRangeBeginCpuNs = 500000ull;
        cal.validRangeEndCpuNs = 2000000ull;
        cal.backendNameUtf8 = "d3d12";
        cal.backendNameLen = 5u;
        REQUIRE(host.SubmitGpuCalibration(sid1, cal) == kCAProfilerGpuStatusOk);

        // Submit two executions in reverse order with duplicate pass names; destroy source buffers before seal.
        {
            std::string passName = "SharedPassName";
            CAProfilerGpuPassInput passes2[2]{};
            passes2[0] = { 0u, 1u, 1u, 0u, 5001000ull, 5004000ull, passName.c_str(), static_cast<uint32_t>(passName.size()), 0u };
            passes2[1] = { 1u, 0u, 2u, 0u, 5002000ull, 5006000ull, passName.c_str(), static_cast<uint32_t>(passName.size()), 0u };

            CAProfilerGpuExecutionInput ex2{};
            ex2.structSize = sizeof(ex2);
            ex2.backendGeneration = 7u;
            ex2.sessionId = sid1;
            ex2.correlationId = 202ull;
            ex2.backendInstanceId = 0xABCDEF01ull;
            ex2.submissionId = 2ull;
            ex2.cpuRequestNs = 1000100ull;
            ex2.cpuSubmitReturnNs = 1000300ull;
            ex2.cpuWaitBeginNs = 1000400ull;
            ex2.cpuWaitEndNs = 1000900ull;
            ex2.status = kCAProfilerGpuStatusOk;
            ex2.threadOsId = static_cast<uint32_t>(::GetCurrentThreadId());
            ex2.backendNameUtf8 = "d3d12";
            ex2.backendNameLen = 5u;
            ex2.passCount = 2u;
            ex2.passes = passes2;
            REQUIRE(host.SubmitGpuExecution(sid1, ex2) == kCAProfilerGpuStatusOk);

            // Duplicate submissionId rejected
            REQUIRE(host.SubmitGpuExecution(sid1, ex2) == kCAProfilerGpuStatusDuplicateSubmission);

            // Cross-session rejected without polluting session1 executions
            CAProfilerGpuExecutionInput foreign = ex2;
            foreign.sessionId = sid1 ^ 0x55AAull;
            foreign.submissionId = 99ull;
            REQUIRE(host.SubmitGpuExecution(foreign.sessionId, foreign) == kCAProfilerGpuStatusCrossSession);

            // Now submit execution 1 (reverse order)
            CAProfilerGpuPassInput passes1[1]{};
            passes1[0] = { 0u, 0u, 1u, 0u, 5000100ull, 5000900ull, passName.c_str(), static_cast<uint32_t>(passName.size()), 0u };
            CAProfilerGpuExecutionInput ex1 = ex2;
            ex1.correlationId = 201ull;
            ex1.submissionId = 1ull;
            ex1.passCount = 1u;
            ex1.passes = passes1;
            REQUIRE(host.SubmitGpuExecution(sid1, ex1) == kCAProfilerGpuStatusOk);

            // Overwrite stack string to prove deep-copy independence
            passName.assign(passName.size(), 'X');
        }

        CAProfilerGpuStats liveGpu{};
        REQUIRE(host.QueryLiveGpuStats(liveGpu));
        REQUIRE(liveGpu.executionCount == 2u && liveGpu.passCount == 3u && liveGpu.calibrationCount == 1u);
        REQUIRE(liveGpu.countOk == 2u && liveGpu.countDuplicateSubmission == 1u && liveGpu.countCrossSession == 1u);

        CAProfilerBuiltinStats stats1{};
        REQUIRE(host.StopAndUnload(toUtf8(tmpDir / "gpu_s1.capf"), 2000u, &stats1, err));
        REQUIRE(stats1.drainedCleanly == 1u && stats1.usedBytes <= budget.maxBytes);
        REQUIRE(::GetModuleHandleW(L"Profiler_Builtin.dll") == nullptr);

        // CRITICAL HOST-GATING TEST: submit late GPU execution AND foreign session AFTER FreeLibrary!
        // Host MUST distinguish stopped-by-this-host (LateAfterSessionStop) vs unknown foreign session (CrossSession).
        CAProfilerGpuExecutionInput late{};
        late.structSize = sizeof(late);
        late.sessionId = sid1;
        late.backendInstanceId = 0xABCDEF01ull;
        late.backendGeneration = 7u;
        late.submissionId = 3ull;
        REQUIRE(host.SubmitGpuExecution(sid1, late) == kCAProfilerGpuStatusLateAfterSessionStop);
        CAProfilerGpuExecutionInput foreignAfterStop = late;
        foreignAfterStop.sessionId = sid1 ^ 0xDEADBEEF12345678ull;
        REQUIRE(host.SubmitGpuExecution(foreignAfterStop.sessionId, foreignAfterStop) == kCAProfilerGpuStatusCrossSession);
        REQUIRE(host.HostGpuRejections().lateAfterSessionStop == 1u);
        REQUIRE(host.HostGpuRejections().crossSession == 2u);

        // Tight budget GPU overflow test
        CAProfilerBuiltinBudget tight{};
        tight.structSize = sizeof(tight);
        tight.maxBytes = 64ull * 1024ull;
        tight.maxThreads = 4u;
        tight.maxStackDepth = 8u;
        tight.maxMarkers = 16u;
        tight.maxAsyncActivities = 8u;
        REQUIRE(host.Start(&runtime, dllPath, &tight, err));
        uint64_t const sid2 = host.ActiveSessionId();
        REQUIRE(sid2 != 0 && sid2 != sid1);
        // Late submission from sid1 while sid2 is active -> CrossSession
        REQUIRE(host.SubmitGpuExecution(sid1, late) == kCAProfilerGpuStatusCrossSession);
        uint32_t dropped = 0;
        for (uint64_t i = 1; i <= 200; ++i)
        {
            CAProfilerGpuExecutionInput flood{};
            flood.structSize = sizeof(flood);
            flood.sessionId = sid2;
            flood.correlationId = i;
            flood.backendInstanceId = 0x1111ull;
            flood.backendGeneration = 1u;
            flood.submissionId = i;
            flood.cpuRequestNs = 100ull;
            flood.cpuSubmitReturnNs = 150ull;
            flood.cpuWaitBeginNs = 150ull;
            flood.cpuWaitEndNs = 200ull;
            flood.status = kCAProfilerGpuStatusOk;
            flood.backendNameUtf8 = "vulkan";
            flood.backendNameLen = 6u;
            if (host.SubmitGpuExecution(sid2, flood) == kCAProfilerGpuStatusBudgetDropped)
            {
                ++dropped;
            }
        }
        REQUIRE(dropped > 0u);
        CAProfilerGpuStats tightGpu{};
        REQUIRE(host.QueryLiveGpuStats(tightGpu));
        REQUIRE(tightGpu.countBudgetDropped == dropped && tightGpu.countCrossSession >= 1u);
        CAProfilerBuiltinStats stats2{};
        REQUIRE(host.StopAndUnload(toUtf8(tmpDir / "gpu_tight.capf"), 2000u, &stats2, err));
        REQUIRE(stats2.usedBytes <= tight.maxBytes);
        REQUIRE(::GetModuleHandleW(L"Profiler_Builtin.dll") == nullptr);

        Bind(nullptr);
        std::error_code ec;
        std::filesystem::remove_all(tmpDir, ec);
    }
}

int main()
{
#if defined(_WIN32)
    ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    ::_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    cacore::CAModuleManager modules;
    cacore::IModuleManager* registry = &modules;
    REQUIRE(registry->GetInstance<caprof::IRuntime>() == nullptr);
    int evaluated = 0;
    ExerciseMacros(evaluated);
    REQUIRE(evaluated == 0);

    CA_ADD_MODULE(registry, ProfilerRuntime);
    registry->LinkModules();
    auto* runtime = registry->GetInstance<caprof::IRuntime>();
    REQUIRE(runtime);

    cacore::CAModuleManager otherModules;
    cacore::IModuleManager* otherRegistry = &otherModules;
    CA_ADD_MODULE(otherRegistry, ProfilerRuntime);
    otherRegistry->LinkModules();
    auto* separate = otherRegistry->GetInstance<caprof::IRuntime>();
    REQUIRE(separate && separate != runtime);

    SelectionAndOverhead(*runtime);
    MarkerMetadata(*runtime);
    ParallelGeneration(*runtime);
    BackendReentry(*runtime);
    BackendRejection(*runtime);
    StopAndDrain(*runtime);
    DllIsolation(*runtime, *separate);
    GpuCorrelationHostGatingAndBoundedStorage(*runtime);
    BuiltinProfilerLifecycleStressAndTimeout(*runtime, *separate);
    std::puts("ProfilerTests PASS");
}
