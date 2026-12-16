#pragma once
#include <cstdint>
#include <string_view>
#include <vector>

namespace thread_management { class CThreadManager; }

namespace draw_preparation
{
    struct Packet
    {
        uint32_t ordinal, key;
        float positions[9], colors[9];
        bool operator==(const Packet&) const = default;
    };
    static_assert(sizeof(Packet) == 80);

    struct Instance
    {
        float positions[9], colors[3];
        uint32_t material;
    };
    static_assert(sizeof(Instance) == 52);

    struct Stats
    {
        uint64_t prepareNs{}, joinNs{}, participants{};
    };

    // 0 normal, 1 force reverse completion, 2 controlled failure, 3 cancellation.
    // Interruption returns false without publishing any packets.
    bool PrepareNative(thread_management::CThreadManager& pool, std::string_view variant,
        uint32_t count, int mode, std::vector<Packet>& output, Stats& stats,
        const Instance* scene = nullptr, int frame = 0, bool compact = false);

    class Managed
    {
    public:
        explicit Managed(thread_management::CThreadManager& pool);
        ~Managed();
        Managed(const Managed&) = delete;
        Managed& operator=(const Managed&) = delete;
        bool Prepare(bool parallel, uint32_t count, int mode, Packet* output, Stats& stats) const;
        void LoadVisibility(Instance* output, uint32_t count) const;
        bool PrepareVisibility(bool parallel, int frame, uint32_t count, int mode,
            std::vector<Packet>& output, Stats& stats, bool compact) const;
        void Close();
    private:
        using Entry = int (*)(int, void*, int, int, void*, Stats*);
        Entry entry = nullptr;
    };
}
