#include <Profiler/Profiler.h>
#include <array>
#include <chrono>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <tuple>
#define CA_IMPLEMENT_MODULE 1
#include <CACore/CAModuleImplementation.h>

namespace caprof
{
    namespace
    {
        // All callers reach this TU through the host runtime, including calls from plugins.
        std::atomic<uint32_t> nextGeneration{1};
        std::atomic<Token> nextToken{1};
        thread_local bool emitting = false;
        struct Dispatch
        {
            Dispatch() { emitting = true; }
            ~Dispatch() { emitting = false; }
        };
        struct Entry { IRuntime* owner; Token token; };
        thread_local struct Stack
        {
            std::array<Entry, 256> entries;
            size_t depth = 0;
        } stack{};

        struct Descriptor
        {
            std::array<std::string, 4> fields;
            uint32_t line;
            auto operator<=>(const Descriptor&) const = default;
        };
    }

    class Runtime final : public IRuntime
    {
        // High word is the open generation, low word counts admitted calls and live tokens.
        // A single CAS prevents a late entrant from retaining a backend after Stop + Drain.
        // Preallocated fixed-capacity lock-free async activity slot table (P4 D2):
        // zero heap allocation and zero global blocking mutex on BeginAsync / EndAsync.
        static constexpr uint32_t kAsyncSlotCount = 8192u;
        static constexpr uint32_t kAsyncSlotMask = kAsyncSlotCount - 1u;
        static constexpr uint64_t kAsyncSlotIndexMask = 0xFFFFull;

        std::atomic<uint64_t> gate{0};
        std::atomic<uint32_t> capabilities{0}, markerCount{0};
        std::atomic<uint32_t> asyncCursor{0};
        std::array<std::atomic<uint64_t>, kAsyncSlotCount> asyncSlots{};
        std::mutex control, registration;
        std::map<Descriptor, MarkerId> markers;
        size_t bytes = 0;
        IBackend* backend = nullptr;
        StateCallback observer = nullptr;
        void* context = nullptr;

        bool enter(uint32_t generation)
        {
            if (!generation || emitting) return false;
            auto state = gate.load();
            while (uint32_t(state >> 32) == generation && uint32_t(state) != UINT32_MAX)
                if (gate.compare_exchange_weak(state, state + 1)) return true;
            return false;
        }
        struct Lease
        {
            Runtime& owner;
            bool held;
            Lease(Runtime& r, uint32_t gen) : owner(r), held(r.enter(gen)) {}
            ~Lease() { if (held) owner.gate.fetch_sub(1); }
            bool valid(MarkerId id, uint32_t feature) const
            {
                const auto index = uint32_t(id);
                return held && index && index <= owner.markerCount.load() && (owner.capabilities.load() & feature);
            }
        };
        template<class F>
        void send(MarkerId id, uint32_t feature, F fn)
        {
            Lease lease(*this, uint32_t(id >> 32));
            if (!lease.valid(id, feature)) return;
            Dispatch guard;
            fn();
        }
        void notify()
        {
            if (observer) observer(context, Generation(), Capabilities());
        }
    public:
        Runtime() : IRuntime(gate) {}
        ~Runtime() override
        {
            Stop();
            while (Drain(1000)) std::fputs("ProfilerRuntime: waiting for outstanding tokens\n", stderr);
            if (Get() == this) Bind(nullptr);
        }
        bool Start(std::string_view name, std::span<IBackend* const> choices) override
        {
            if (emitting) return false;
            std::lock_guard lock(control);
            if (gate.load()) return false;
            if (name.empty()) return true;
            IBackend* selected = nullptr;
            for (auto* b : choices)
            {
                if (!b || b->Name() != name) continue;
                if (selected)
                {
                    std::fprintf(stderr, "ProfilerRuntime: ambiguous backend %.*s\n", int(name.size()), name.data());
                    return false;
                }
                selected = b;
            }
            if (!selected)
            {
                std::fprintf(stderr, "ProfilerRuntime: unknown backend %.*s\n", int(name.size()), name.data());
                return false;
            }
            markers.clear();
            markerCount = 0;
            bytes = 0;
            asyncCursor.store(0, std::memory_order_relaxed);
            for (auto& slot : asyncSlots)
                slot.store(0, std::memory_order_relaxed);
            backend = selected;
            capabilities = backend->Capabilities();
            gate = uint64_t(nextGeneration.fetch_add(1)) << 32;
            notify();
            return true;
        }
        void Stop() override
        {
            if (emitting) return;
            std::lock_guard lock(control);
            if (gate.fetch_and(UINT32_MAX) >> 32) notify();
        }
        uint32_t Drain(uint32_t timeoutMs) override
        {
            auto remaining = [&] { return uint32_t(gate.load()); };
            if (emitting || !timeoutMs) return remaining();
            for (size_t i = 0; i < stack.depth; ++i)
                if (stack.entries[i].owner == this) return remaining();
            auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
            while (remaining() && std::chrono::steady_clock::now() < until)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return remaining();
        }
        bool Observe(StateCallback cb, void* ctx) override
        {
            if (emitting) return false;
            std::lock_guard lock(control);
            if (observer && cb) return false;
            observer = cb;
            context = ctx;
            notify();
            return true;
        }
        uint32_t Capabilities() const noexcept override { return Generation() ? capabilities.load() : 0; }

        MarkerId RegisterMarker(const Marker& m) override
        {
            auto gen = Generation();
            Lease lease(*this, gen);
            if (!lease.held || !m.name || !*m.name) return 0;
            Dispatch guard;
            Descriptor d{{}, m.line};
            const char* text[]{m.name, m.category, m.function, m.file};
            size_t size = 0;
            for (unsigned i = 0; i < 4; ++i)
            {
                auto n = text[i] ? strnlen(text[i], 1025) : 0;
                if (n > 1024) return 0;
                if (n) d.fields[i].assign(text[i], n);
                size += n + 1;
            }
            std::lock_guard lock(registration);
            if (auto found = markers.find(d); found != markers.end()) return found->second;
            if (markers.size() >= 8192 || bytes + size > (1u << 20)) return 0;
            const auto id = (uint64_t(gen) << 32) | (markers.size() + 1);
            auto it = markers.emplace(std::move(d), id).first;
            const auto& f = it->first.fields;
            if (!backend->Register(id, {f[0].c_str(), f[1].c_str(), f[2].c_str(), f[3].c_str(), m.line}))
            {
                markers.erase(it);
                return 0;
            }
            bytes += size;
            markerCount = uint32_t(markers.size());
            return id;
        }
        Token BeginScope(MarkerId id) override
        {
            Lease lease(*this, uint32_t(id >> 32));
            if (!lease.valid(id, Zones) || stack.depth == stack.entries.size()) return 0;
            Dispatch guard;
            if (!backend->Begin(id)) return 0;
            const auto token = nextToken.fetch_add(1);
            stack.entries[stack.depth++] = {this, token};
            lease.held = false;
            return token;
        }
        bool EndScope(Token token) override
        {
            if (!token || emitting || !stack.depth) return false;
            const auto& top = stack.entries[stack.depth - 1];
            if (top.owner != this || top.token != token) return false;
            --stack.depth;
            Dispatch guard;
            backend->End();
            gate.fetch_sub(1);
            return true;
        }
        void Mark(MarkerId id) override { send(id, Marks, [&] { backend->Mark(id); }); }
        void Counter(MarkerId id, double v) override { send(id, Counters, [&] { backend->Counter(id, v); }); }
        void FrameMark(MarkerId id) override { send(id, Frames, [&] { backend->FrameMark(id); }); }
        void ThreadName(const char* name) override
        {
            Lease lease(*this, Generation());
            if (!lease.held || !name || !(capabilities.load() & Threads)) return;
            Dispatch guard;
            backend->ThreadName(name);
        }
        Token BeginAsync(MarkerId id) override
        {
            Lease lease(*this, uint32_t(id >> 32));
            if (!lease.valid(id, Async)) return 0;
            Dispatch guard;
            const uint32_t start = asyncCursor.fetch_add(1, std::memory_order_relaxed) & kAsyncSlotMask;
            const uint64_t seq = nextToken.fetch_add(1, std::memory_order_relaxed);
            for (uint32_t probe = 0; probe < kAsyncSlotCount; ++probe)
            {
                const uint32_t idx = (start + probe) & kAsyncSlotMask;
                const Token token = (seq << 16) | uint64_t(idx + 1u);
                uint64_t expected = 0;
                if (asyncSlots[idx].compare_exchange_strong(
                        expected, token, std::memory_order_acq_rel, std::memory_order_relaxed))
                {
                    if (!backend->BeginAsync(id, token))
                    {
                        asyncSlots[idx].store(0, std::memory_order_release);
                        return 0;
                    }
                    lease.held = false;
                    return token;
                }
            }
            return 0;
        }
        bool EndAsync(Token token) override
        {
            if (!token || emitting) return false;
            const uint64_t encodedSlot = token & kAsyncSlotIndexMask;
            if (encodedSlot == 0 || encodedSlot > kAsyncSlotCount) return false;
            const uint32_t idx = static_cast<uint32_t>(encodedSlot - 1u);
            uint64_t expected = token;
            if (!asyncSlots[idx].compare_exchange_strong(
                    expected, 0, std::memory_order_acq_rel, std::memory_order_relaxed))
            {
                return false;
            }
            Dispatch guard;
            backend->EndAsync(token);
            gate.fetch_sub(1);
            return true;
        }
    };
}
CA_MODULE_INSTANCE(caprof::IRuntime, caprof::Runtime, ProfilerRuntime);
