#include "HostProfiler.h"
#include <Windows.h>
#include <Psapi.h>
#include <TlHelp32.h>

namespace
{
    unsigned threadCount()
    {
        auto list = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        THREADENTRY32 row{sizeof(row)};
        unsigned count = 0;
        if (Thread32First(list, &row))
            do { count += row.th32OwnerProcessID == GetCurrentProcessId(); } while (Thread32Next(list, &row));
        CloseHandle(list);
        return count;
    }

    __declspec(noinline) unsigned work(unsigned i)
    {
        CA_PROFILE_SCOPE("Trace.Work");
        return (i * 12347u) ^ (i >> 2);
    }
}

int main()
{
    HostProfiler client;
    cacore::CAModuleManager modules;
    HostProfiler::StopBeforeModules stop;
    if (!client.Prepare(&modules)) return 2;
    modules.LinkModules();
    if (!client.Connect(&modules)) return 3;
    auto* runtime = caprof::Get();
    if (runtime->Capabilities() & caprof::Async) return 4;
    {
        CA_PROFILE_SCOPE("Trace.Root");
        CA_PROFILE_MARK("Trace.Message");
        CA_PROFILE_COUNTER("Trace.Count", 42);
        std::thread worker([] {
            CA_PROFILE_THREAD("Trace Worker");
            CA_PROFILE_SCOPE("Trace.Worker");
            CA_PROFILE_SCOPE("Trace.Child");
            CA_PROFILE_MARK("Trace.WorkerReady");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        });
        worker.join();
        CA_PROFILE_FRAME("Trace.Frame");
    }
    if (const char* path = std::getenv("CASCADED_TRACY_TEST_SOURCE"))
    {
        caprof::Scope probe(runtime, runtime->RegisterMarker({"Trace.Source", "test", "Probe", path, 42}));
    }
    unsigned result = 0;
    for (int batch = 0; batch <= 16; ++batch)
    {
        const auto start = std::chrono::steady_clock::now();
        for (unsigned i = 0; i < 1024; ++i) result += work(i);
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start);
        if (batch) std::printf("TRACE ns=%lld\n", ns.count());
    }
    PROCESS_MEMORY_COUNTERS_EX mem{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem), sizeof(mem))) return 5;
    bool connected = false;
#ifdef CA_WITH_TRACY
    connected = caprof::TracyConnected();
    if (std::getenv("CASCADED_TRACY_DISCONNECT"))
    {
        if (!connected) return 6;
        {
            CA_PROFILE_SCOPE("Trace.Disconnect");
            auto until = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (caprof::TracyConnected() && std::chrono::steady_clock::now() < until)
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (caprof::TracyConnected()) return 7;
        std::puts("TRACE disconnected");
    }
#endif
    runtime->Stop();
    if (runtime->Drain(100)) return 8;
    std::printf("TRACE checksum=%u bytes=%zu threads=%u selected=%d connected=%d\n",
        result, mem.PrivateUsage, threadCount(), client.selected, connected);
    return 0;
}
