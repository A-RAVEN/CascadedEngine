#pragma once
#include "Backend.h"
#include <atomic>

#ifndef CA_PROFILE_ENABLED
#define CA_PROFILE_ENABLED 1
#endif

namespace caprof
{
    // One non-owning slot per linked image. Bind before starting workers, clear after joining.
    inline std::atomic<IRuntime*> binding{nullptr};
    inline void Bind(IRuntime* runtime) noexcept { binding.store(runtime, std::memory_order_release); }
    inline IRuntime* Get() noexcept { return binding.load(std::memory_order_acquire); }
    inline IRuntime* Active() noexcept
    {
        auto* r = Get();
        return r && r->Generation() ? r : nullptr;
    }
    struct Site
    {
        std::atomic<MarkerId> cached{};
        template<class Describe>
        MarkerId Resolve(IRuntime& r, Describe&& describe)
        {
            auto id = cached.load(std::memory_order_relaxed);
            if (id && uint32_t(id >> 32) == r.Generation()) return id;
            id = r.RegisterMarker(describe());
            if (id) cached.store(id, std::memory_order_relaxed);
            return id;
        }
    };
    class Scope
    {
        IRuntime* runtime = nullptr;
        Token token = 0;
    public:
        Scope() = default;
        template<class Resolve>
        Scope(IRuntime* r, Resolve resolve, const char* function) : runtime(r)
        {
            if (r && r->Generation())
                if (auto id = resolve(*r, function)) token = r->BeginScope(id);
        }
        Scope(IRuntime* r, MarkerId id) : runtime(r), token(r && id ? r->BeginScope(id) : 0) {}
        ~Scope() { if (token) runtime->EndScope(token); }
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;
    };
}

#define CA_PROF_JOIN_INNER(a,b) a##b
#define CA_PROF_JOIN(a,b) CA_PROF_JOIN_INNER(a,b)
#if CA_PROFILE_ENABLED
// Each lambda owns a distinct cache. Evaluate the label only on registration.
// Pass the enclosing function explicitly: __FUNCTION__ inside a lambda names operator().
#define CA_PROF_SITE(label) [&](const char* caProfFunction) { \
    static caprof::Site site; \
    return site.Resolve(*caProfRuntime, [&] { return caprof::Marker{label, "", caProfFunction, __FILE__, __LINE__}; }); \
}(__FUNCTION__)
#define CA_PROF_SCOPE_IMPL(label) caprof::Scope CA_PROF_JOIN(caProfScope_, __COUNTER__)(caprof::Get(), \
    [&](caprof::IRuntime& caProfTarget, const char* caProfFunction) { \
        static caprof::Site site; \
        return site.Resolve(caProfTarget, [&] { return caprof::Marker{label, "", caProfFunction, __FILE__, __LINE__}; }); \
    }, __FUNCTION__)
#define CA_PROFILE_SCOPE(label) CA_PROF_SCOPE_IMPL(label)
#define CA_PROFILE_FUNCTION() CA_PROF_SCOPE_IMPL(caProfFunction)
#define CA_PROFILE_MARK(label) do { if (auto* caProfRuntime = caprof::Active()) caProfRuntime->Mark(CA_PROF_SITE(label)); } while (0)
#define CA_PROFILE_COUNTER(label, value) do { if (auto* caProfRuntime = caprof::Active()) caProfRuntime->Counter(CA_PROF_SITE(label), value); } while (0)
#define CA_PROFILE_THREAD(name) do { if (auto* caProfRuntime = caprof::Active()) caProfRuntime->ThreadName(name); } while (0)
#define CA_PROFILE_FRAME(label) do { if (auto* caProfRuntime = caprof::Active()) caProfRuntime->FrameMark(CA_PROF_SITE(label)); } while (0)
#else
#define CA_PROFILE_SCOPE(...) ((void)0)
#define CA_PROFILE_FUNCTION() ((void)0)
#define CA_PROFILE_MARK(...) ((void)0)
#define CA_PROFILE_COUNTER(...) ((void)0)
#define CA_PROFILE_THREAD(...) ((void)0)
#define CA_PROFILE_FRAME(...) ((void)0)
#endif
