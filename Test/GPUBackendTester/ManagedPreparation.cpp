#include "DrawPreparation.h"
#include <Windows.h>
#include <nethost.h>
#include <hostfxr.h>
#include <coreclr_delegates.h>
#include <filesystem>
#include <stdexcept>

namespace draw_preparation
{
    namespace
    {
        template<class T>
        T Export(HMODULE module, const char* name)
        {
            auto proc = GetProcAddress(module, name);
            if (!proc) throw std::runtime_error(name);
            return reinterpret_cast<T>(proc);
        }

        // Standalone test only. Borrow the application's ThreadManager, never a second pool.
        void* Resolve()
        {
            wchar_t path[4096]{};
            auto size = GetEnvironmentVariableW(L"CA_DRAW_ASSEMBLY", path, static_cast<DWORD>(std::size(path)));
            if (!size || size >= std::size(path)) throw std::runtime_error("Set CA_DRAW_ASSEMBLY to ThreadManagedBench.dll");
            auto assembly = std::filesystem::absolute(path);
            auto config = assembly;
            config.replace_extension(".runtimeconfig.json");

            wchar_t file[4096]{};
            size_t length = std::size(file);
            if (get_hostfxr_path(file, &length, nullptr)) throw std::runtime_error("Missing hostfxr");
            static HMODULE module = LoadLibraryW(file);
            if (!module) throw std::runtime_error("Could not load hostfxr");
            auto init = Export<hostfxr_initialize_for_runtime_config_fn>(module, "hostfxr_initialize_for_runtime_config");
            auto get = Export<hostfxr_get_runtime_delegate_fn>(module, "hostfxr_get_runtime_delegate");
            auto close = Export<hostfxr_close_fn>(module, "hostfxr_close");
            hostfxr_handle context = nullptr;
            if (init(config.c_str(), nullptr, &context) < 0 || !context)
                throw std::runtime_error("Invalid ThreadManagedBench runtime configuration");
            void* loader = nullptr;
            auto rc = get(context, hdt_load_assembly_and_get_function_pointer, &loader);
            close(context);
            if (rc || !loader) throw std::runtime_error("Missing .NET loader");
            void* entry = nullptr;
            auto load = reinterpret_cast<load_assembly_and_get_function_pointer_fn>(loader);
            rc = load(assembly.c_str(), L"ThreadManagedBench.DrawPreparation, ThreadManagedBench", L"Invoke",
                      UNMANAGEDCALLERSONLY_METHOD, nullptr, &entry);
            if (rc || !entry) throw std::runtime_error("Missing managed preparation entry");
            return entry;
        }
    }

    Managed::Managed(thread_management::CThreadManager& pool) : entry(reinterpret_cast<Entry>(Resolve()))
    {
        if (entry(0, &pool, 0, 0, nullptr, nullptr) != 1)
            throw std::runtime_error("Failed to start draw preparation scope");
    }

    bool Managed::Prepare(bool parallel, uint32_t count, int mode, Packet* output, Stats& stats) const
    {
        auto result = entry(parallel ? 2 : 1, nullptr, static_cast<int>(count), mode, output, &stats);
        if (result < 0) throw std::runtime_error("Managed draw preparation failed");
        return result == 1;
    }

    void Managed::LoadVisibility(Instance* output, uint32_t count) const
    {
        if (entry(4, output, static_cast<int>(count), sizeof(Instance), nullptr, nullptr) != 1)
            throw std::runtime_error("Failed to load the visibility scene");
    }

    bool Managed::PrepareVisibility(bool parallel, int frame, uint32_t count, int mode,
        std::vector<Packet>& output, Stats& stats, bool compact) const
    {
        // The test bridge borrows the owner only for this synchronous call. Never
        // expose the vector itself to managed code or resize the caller on failure.
        struct Request
        {
            DWORD owner;
            uint32_t limit;
            int calls = 0;
            std::vector<Packet> result;
        } request{GetCurrentThreadId(), count};
        struct Sink
        {
            Request* context;
            Packet* (*resize)(Request*, int) noexcept;
        } sink{&request, [](Request* self, int size) noexcept -> Packet* {
            if (GetCurrentThreadId() != self->owner || ++self->calls != 1 ||
                size < 0 || static_cast<uint32_t>(size) > self->limit) return nullptr;
            try
            {
                self->result.resize(size);
                return self->result.data();
            }
            catch (...) { return nullptr; }
        }};
        if (!compact && output.size() != count) throw std::invalid_argument("Invalid visibility output length");
        int op = (compact ? 7 : 5) + (parallel ? 1 : 0);
        auto result = entry(op, reinterpret_cast<void*>(static_cast<uintptr_t>(frame)),
            static_cast<int>(count), mode, compact ? static_cast<void*>(&sink) : output.data(), &stats);
        if (result < 0 || (compact && request.calls != result))
            throw std::runtime_error("Managed visibility preparation failed");
        if (compact && result == 1) output.swap(request.result);
        return result == 1;
    }

    void Managed::Close()
    {
        auto run = entry;
        entry = nullptr;
        if (run && run(3, nullptr, 0, 0, nullptr, nullptr) != 1)
            throw std::runtime_error("Leaked managed draw preparation state");
    }

    Managed::~Managed()
    {
        if (entry) entry(3, nullptr, 0, 0, nullptr, nullptr);
    }
}
