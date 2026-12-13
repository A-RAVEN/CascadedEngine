// Benchmark-only prototypes. Time stock allocators, then replay once with a
// counting allocator scoped to the table (not strings or layout attributes).
#include <algorithm>
#include <memory>
#include <vector>

#if !USING_EASTL
namespace binding_benchmark
{
    using namespace graphics_backend;
    using Key = cacore::NameHash;
    using Layout = cacore::HashObj<VertexInputsDescriptor>;
    using Parameter = ShaderStructDic::mapped_type;

    struct Counts
    {
        uint64_t allocations{}, bytes{}, live{}, peak{};
    };
    thread_local Counts counts;

    template<class T>
    struct CountAllocator
    {
        using value_type = T;
        CountAllocator() = default;
        template<class U> CountAllocator(CountAllocator<U> const&) noexcept {}
        template<class U> bool operator==(CountAllocator<U> const&) const noexcept { return true; }

        T* allocate(size_t n)
        {
            auto p = std::allocator<T>{}.allocate(n);
            ++counts.allocations;
            counts.bytes += n * sizeof(T);
            counts.live += n * sizeof(T);
            counts.peak = (std::max)(counts.live, counts.peak);
            return p;
        }
        void deallocate(T* p, size_t n) noexcept
        {
            counts.live -= n * sizeof(T);
            std::allocator<T>{}.deallocate(p, n);
        }
    };

    template<class V, template<class> class Alloc>
    struct Map
    {
        castl::unordered_map<Key, V, cacore::hash<Key>, castl::equal_to<Key>,
                             Alloc<std::pair<const Key, V>>> values;
        void put(Key const& k, V const& v, bool assign)
        {
            if (assign) values.insert_or_assign(k, v);
            else values[k] = v;
        }
        V const& get(Key const& k) const { return values.at(k); }
    };

    template<class V, template<class> class Alloc, bool Inline>
    struct Flat
    {
        using Pair = std::pair<Key, V>;
        struct Empty {};
        [[msvc::no_unique_address]] std::conditional_t<Inline, std::optional<Pair>, Empty> first;
        std::vector<Pair, Alloc<Pair>> rest;
        void put(Key const& k, V const& v, bool)
        {
            if constexpr (Inline)
            {
                if (!first) { first.emplace(k, v); return; }
                if (first->first == k) { first->second = v; return; }
            }
            for (auto& item : rest)
                if (item.first == k) { item.second = v; return; }
            rest.emplace_back(k, v);
        }
        V const& get(Key const& k) const
        {
            if constexpr (Inline)
                if (first && first->first == k) return first->second;
            for (auto const& item : rest)
                if (item.first == k) return item.second;
            throw std::out_of_range("missing binding");
        }
    };

    // Preallocate outer storage. Timers cover table creation, insertions,
    // successful lookups on the copies, and destruction of both generations.
    template<class Table, class V>
    void run(uint32_t n, bool assign, std::vector<Key> const& keys, V const& value, uint64_t* out)
    {
        using namespace std::chrono;
        std::vector<Table> tables, copies;
        tables.reserve(n);
        copies.reserve(n);
        counts = {};
        const auto start = steady_clock::now();
        for (uint32_t i = 0; i < n; ++i) tables.emplace_back();
        const auto built = steady_clock::now();
        for (auto& table : tables)
            for (auto const& k : keys) table.put(k, value, assign);
        const auto written = steady_clock::now();
        for (auto const& table : tables) copies.emplace_back(table);
        const auto copied = steady_clock::now();
        uintptr_t checksum = 0;
        for (auto const& table : copies)
            for (auto const& k : keys) checksum += reinterpret_cast<uintptr_t>(&table.get(k));
        const auto read = steady_clock::now();
        copies.clear();
        tables.clear();
        const auto done = steady_clock::now();
        if (counts.live) throw std::logic_error("unbalanced table allocations");
        out[0] = sizeof(Table);
        out[1] = duration_cast<nanoseconds>(built - start).count();
        out[2] = duration_cast<nanoseconds>(written - built).count();
        out[3] = duration_cast<nanoseconds>(copied - written).count();
        out[4] = duration_cast<nanoseconds>(read - copied).count();
        out[5] = duration_cast<nanoseconds>(done - read).count();
        out[6] = counts.allocations;
        out[7] = counts.bytes;
        out[8] = counts.peak;
        out[9] = checksum;
    }

    template<template<class> class Alloc, class V>
    void measure(int route, uint32_t n, std::vector<Key> const& keys, V const& value, uint64_t* out)
    {
        if (route <= 1) run<Map<V, Alloc>>(n, route == 1, keys, value, out);
        else if (route == 2) run<Flat<V, Alloc, false>>(n, false, keys, value, out);
        else run<Flat<V, Alloc, true>>(n, false, keys, value, out);
    }
}

// out points to ten uint64_t cells. No graph, device, or managed runtime required.
extern "C" __declspec(dllexport) int GraphBenchmarkBindings(
    int table, int route, uint32_t entries, uint32_t n, int count, uint64_t* out) noexcept
{
    using namespace binding_benchmark;
    if (!out || table < 0 || table > 2 || route < 0 || route > 3 ||
        entries > 64 || !n || n > 65536 / (entries + 1)) return 1;
    try
    {
        std::vector<Key> keys;
        for (uint32_t i = 0; i < entries; ++i) keys.emplace_back("stream" + std::to_string(i));
        auto sample = [&](auto const& v) {
            if (count) measure<CountAllocator>(route, n, keys, v, out);
            else measure<std::allocator>(route, n, keys, v, out);
        };
        if (table == 0) sample(BufferHandle(Key("vertices")));
        // Alias an owner to exercise shared ownership without a shader device.
        else if (table == 1) sample(Parameter(std::make_shared<int>(0), nullptr));
        else sample(Layout(VertexInputsDescriptor::Create(12, {
            VertexAttribute::Create(0, VertexInputFormat::eR32G32B32_SFloat, Key("POSITION"))})));
        return 0;
    }
    catch (...) { return 2; }
}
#endif
