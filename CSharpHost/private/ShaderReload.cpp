// The editor holds the render gate on the host thread for this entire operation.
// Native shared_ptr leases and commit locks never cross the managed ABI.
#include <CRenderBackend.h>
#include <ShaderLibraryMount.h>
#include <cstdio>

namespace
{
    using namespace graphics_backend;
    thread_local char errorText[4096];

    char const* Guard(auto operation) noexcept
    {
        try { operation(); return nullptr; }
        catch (std::exception const& e) { std::snprintf(errorText, sizeof errorText, "%s", e.what()); }
        catch (...) { std::snprintf(errorText, sizeof errorText, "Unknown shader library error"); }
        return errorText;
    }

    IShaderLibraryMounts& Owner(CRenderBackend* backend)
    {
        if (auto* owner = dynamic_cast<IShaderLibraryMounts*>(backend)) return *owner;
        throw std::runtime_error("No shader library owner");
    }
}

extern "C" __declspec(dllexport) char const* ShaderReloadRead(CRenderBackend* backend,
    char const** target, uint64_t* id) noexcept
{
    return Guard([&] {
        auto& owner = Owner(backend);
        *target = owner.ShaderBackend().c_str();
        auto active = owner.AcquireShaderLibrary("Project");
        *id = active ? active->id : 0;
    });
}

extern "C" __declspec(dllexport) char const* ShaderReloadPrepare(ShaderLibraryBatch** batch,
    CRenderBackend* backend, uint64_t expected, wchar_t const* file, char const* digest) noexcept
{
    return Guard([&] {
        auto& owner = Owner(backend);
        auto active = owner.AcquireShaderLibrary("Project");
        if (expected != (active ? active->id : 0))
            throw std::runtime_error("Project shader version changed during build");
        if (!*batch) *batch = new ShaderLibraryBatch;
        if (active && active->digest == digest)
            (*batch)->Expect(owner, "Project", active);
        else
        {
            auto version = (*batch)->Add(owner, "Project", active, file, ShaderManifestPath(file));
            if (version->digest != digest) throw std::runtime_error("Project shader candidate changed");
        }
    });
}

extern "C" __declspec(dllexport) char const* ShaderReloadEnter(ShaderLibraryBatch* batch) noexcept
{
    return Guard([&] { batch->Enter(); });
}

extern "C" __declspec(dllexport) char const* ShaderReloadLock(ShaderLibraryBatch* batch) noexcept
{
    return Guard([&] { batch->Lock(); });
}

extern "C" __declspec(dllexport) void ShaderReloadCommit(ShaderLibraryBatch* batch) noexcept
{
    batch->Commit();
}

extern "C" __declspec(dllexport) void ShaderReloadDispose(ShaderLibraryBatch* batch) noexcept
{
    delete batch;
}
