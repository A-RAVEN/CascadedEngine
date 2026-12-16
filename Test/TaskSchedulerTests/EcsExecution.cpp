#include "pch.h"
#include "ThreadManager_Impl.h"
#include <ExecutionScheduler.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <exception>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ex = stdexec;
using namespace thread_management;

namespace
{
    using Clock = std::chrono::steady_clock;
    constexpr std::size_t stableCount = 24;
    constexpr std::size_t warmupCount = 3;
    constexpr std::uint32_t blockSize = 256;
    constexpr float tolerance = 1e-5f;
    constexpr float timestep = 1.0f / 64.0f;
    static_assert(std::endian::native == std::endian::little && sizeof(float) == 4);

    enum class Method { Serial, Graph, Parallel, Execution };
    constexpr std::array<std::string_view, 4> methodNames{"serial", "graph", "parallel", "execution"};

    using Vec3 = std::array<float, 3>;

    struct Entity
    {
        std::int64_t world;
        std::int32_t slot;
        std::uint32_t generation;
        bool operator==(const Entity&) const = default;
    };

    struct Row
    {
        Entity entity;
        Vec3 position;
        Vec3 velocity;
    };

    struct Snapshot
    {
        std::uint64_t revision;
        std::uint64_t importNs;
        std::uint64_t exportNs;
        std::vector<Row> rows;
        std::vector<Vec3> expected;
    };

    std::uint64_t Elapsed(Clock::time_point begin, Clock::time_point end)
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin).count();
    }

    template<class T>
    T Read(std::istream& file)
    {
        T value{};
        if (!file.read(reinterpret_cast<char*>(&value), sizeof(value)))
            throw std::runtime_error("Truncated ECS snapshot");
        return value;
    }

    Vec3 ReadVec3(std::istream& file)
    {
        return {Read<float>(file), Read<float>(file), Read<float>(file)};
    }

    Snapshot Import(std::istream& file, std::uint32_t expectedCount)
    {
        const auto begin = Clock::now();
        if (Read<std::uint32_t>(file) != expectedCount)
            throw std::runtime_error("Unexpected ECS snapshot group size");
        Snapshot snapshot{};
        snapshot.revision = Read<std::uint64_t>(file);
        snapshot.exportNs = Read<std::uint64_t>(file);
        snapshot.rows.reserve(expectedCount);
        snapshot.expected.reserve(expectedCount);
        for (std::uint32_t i = 0; i < expectedCount; ++i)
        {
            const Entity id{Read<std::int64_t>(file), Read<std::int32_t>(file), Read<std::uint32_t>(file)};
            const auto position = ReadVec3(file);
            const auto velocity = ReadVec3(file);
            snapshot.rows.push_back({id, position, velocity});
            snapshot.expected.push_back(ReadVec3(file));
        }
        snapshot.importNs = Elapsed(begin, Clock::now());

        std::set<std::int32_t> slots;
        for (const auto& row : snapshot.rows)
        {
            if (row.entity.world != snapshot.rows.front().entity.world || row.entity.slot < 0 ||
                !slots.insert(row.entity.slot).second)
                throw std::runtime_error("Invalid or repeated entity identity in ECS snapshot");
        }
        return snapshot;
    }

    void Advance(Row& row, bool heavy)
    {
        const unsigned steps = heavy ? 128 : 1;
        const float step = heavy ? timestep / 128.0f : timestep;
        for (unsigned iter = 0; iter < steps; ++iter)
            for (std::size_t axis = 0; axis < row.position.size(); ++axis)
                row.position[axis] += row.velocity[axis] * step;
    }

    struct Completion
    {
        bool value = false;
        std::exception_ptr error;
    };

    struct Receiver
    {
        using receiver_concept = ex::receiver_tag;

        Completion* completion;
        auto get_env() const noexcept { return ex::prop{ex::get_stop_token, ex::inplace_stop_token{}}; }
        void set_value() && noexcept { completion->value = true; }
        void set_error(std::exception_ptr error) && noexcept { completion->error = std::move(error); }
        void set_stopped() && noexcept {}
    };

    template<class Item>
    void Execute(ThreadManager_Impl& pool, Method method, std::uint32_t count, Item item)
    {
        if (method == Method::Serial)
        {
            for (std::uint32_t i = 0; i < count; ++i) item(i);
            return;
        }

        auto scope = pool.NewScheduler();
        const auto runBlock = [item, count](std::uint32_t begin) {
            const auto end = (std::min)(begin + blockSize, count);
            for (auto i = begin; i < end; ++i) item(i);
        };
        if (method == Method::Execution)
        {
            // Match the graph's eligible workers and fixed ranges. An explicit
            // operation per range exercises the T3b sender and receiver boundary.
            const ExecutionScheduler scheduler{scope, ExecutionTarget::Named(CThreadManager::CommonTaskName())};
            const auto sender = [&](std::uint32_t begin) {
                return ex::schedule(scheduler) | ex::then([runBlock, begin] { runBlock(begin); });
            };
            using Operation = ex::connect_result_t<decltype(sender(0)), Receiver>;
            const auto blocks = (count + blockSize - 1) / blockSize;
            std::vector<Completion> completions(blocks);
            std::vector<std::unique_ptr<Operation>> operations;
            operations.reserve(blocks);
            for (std::uint32_t b = 0; b < blocks; ++b)
                operations.emplace_back(new Operation(ex::connect(sender(b * blockSize), Receiver{&completions[b]})));
            for (auto& operation : operations) ex::start(*operation);
            scope->WaitAll();
            scope->RethrowIfFailed();
            for (const auto& result : completions)
            {
                if (result.error) std::rethrow_exception(result.error);
                if (!result.value) throw std::runtime_error("ECS execution sender stopped without a value");
            }
            return;
        }
        if (method == Method::Parallel)
            scope->NewTaskParallelFor()->Name("ECS index")->JobCount(count)->Functor(item);
        else
            scope->NewTaskGraph()->Name("ECS graph")->Func([runBlock, count](TaskScheduler* graph) {
                for (std::uint32_t begin = 0; begin < count; begin += blockSize)
                    graph->NewTask()->Name("ECS block")->Functor([runBlock, begin] { runBlock(begin); });
            });
        scope->WaitAll();
        scope->RethrowIfFailed();
    }

    void CheckCoverage(ThreadManager_Impl& pool, Method method, std::uint32_t count)
    {
        std::vector<std::atomic<unsigned>> hits(count);
        std::atomic<bool> invalid = false;
        Execute(pool, method, count, [&](std::uint32_t i) {
            if (i >= count || hits[i].fetch_add(1, std::memory_order_relaxed) != 0)
                invalid.store(true, std::memory_order_relaxed);
        });
        if (invalid || std::any_of(hits.begin(), hits.end(), [](const auto& hit) { return hit.load() != 1; }))
            throw std::runtime_error("ECS path skipped or repeated an index");
    }

    struct Observation
    {
        DWORD thread = 0;
        bool worker = false;
    };

    Observation CurrentThread(const ThreadManager_Impl& pool)
    {
        // Each process uses a single manager for all four snapshots.
        static thread_local const Observation here{GetCurrentThreadId(), pool.IsCurrentWorker()};
        return here;
    }

    std::uint32_t AccumulateHash(std::uint32_t hash, std::int32_t slot, const Vec3& position)
    {
        hash = (hash ^ static_cast<std::uint32_t>(slot)) * 16777619u;
        for (float value : position)
            hash = (hash ^ std::bit_cast<std::uint32_t>(value)) * 16777619u;
        return hash;
    }

    std::uint32_t Verify(const Snapshot& snapshot, const std::vector<Row>& merged,
        const std::vector<Observation>& threads, DWORD mainThread, Method method, std::set<DWORD>& participants)
    {
        if (merged.size() != snapshot.rows.size())
            throw std::runtime_error("ECS merge changed the row count");
        std::uint32_t hash = 2166136261u;
        for (std::size_t i = 0; i < merged.size(); ++i)
        {
            const auto& row = merged[i];
            const auto& input = snapshot.rows[i];
            if (row.entity != input.entity || row.velocity != input.velocity)
                throw std::runtime_error("ECS identity, order or velocity differs at row " + std::to_string(i));
            for (std::size_t axis = 0; axis < row.position.size(); ++axis)
            {
                if (!(std::abs(row.position[axis] - snapshot.expected[i][axis]) <= tolerance))
                    throw std::runtime_error("ECS position differs at row " + std::to_string(i));
            }
            const auto& observed = threads[i];
            const bool permitted = observed.thread == mainThread
                ? !observed.worker : method != Method::Serial && observed.worker;
            if (observed.thread == 0 || !permitted)
                throw std::runtime_error("ECS work missing or ran on an unauthorized thread at row " + std::to_string(i));
            participants.insert(observed.thread);
            hash = AccumulateHash(hash, row.entity.slot, row.position);
        }
        return hash;
    }

    void PrintMetric(std::string_view name, const std::array<std::uint64_t, stableCount>& samples)
    {
        std::cout << '"' << name << "\":[" << samples.front();
        for (std::size_t i = 1; i < samples.size(); ++i) std::cout << ',' << samples[i];
        std::cout << "],";
    }

    void Measure(ThreadManager_Impl& pool, Method method, const Snapshot& snapshot, bool skewed)
    {
        const auto count = static_cast<std::uint32_t>(snapshot.rows.size());
        const auto mainThread = GetCurrentThreadId();
        const auto workers = pool.BackgroundWorkerCount();
        const auto name = skewed ? "skew" : "uniform";
        std::cerr << "stage " << name << " rows=" << count << '\n';
        CheckCoverage(pool, method, count);

        std::uint32_t expectedHash = 2166136261u;
        for (std::size_t i = 0; i < snapshot.rows.size(); ++i)
            expectedHash = AccumulateHash(expectedHash, snapshot.rows[i].entity.slot, snapshot.expected[i]);

        std::array<std::uint64_t, stableCount> total{}, copy{}, compute{}, merge{};
        std::vector<Observation> observed(count);
        std::set<DWORD> participants;
        std::uint32_t checksum = 0;
        for (std::size_t round = 0; round < warmupCount + stableCount; ++round)
        {
            std::fill(observed.begin(), observed.end(), Observation{});
            const auto begin = Clock::now();
            auto working = snapshot.rows;
            const auto copied = Clock::now();
            Execute(pool, method, count, [&](std::uint32_t i) {
                if (i >= count) throw std::runtime_error("Index outside ECS snapshot");
                Advance(working[i], skewed && i % 16 == 0);
                observed[i] = CurrentThread(pool);
            });
            const auto computed = Clock::now();
            // Each index writes its own slot. The merge copies those slots in input order.
            const auto merged = working;
            const auto end = Clock::now();

            std::set<DWORD> sampleThreads;
            checksum = Verify(snapshot, merged, observed, mainThread, method, sampleThreads);
            if (checksum != expectedHash)
                throw std::runtime_error("ECS result checksum differs from exported reference");
            if (round < warmupCount) continue;
            const auto i = round - warmupCount;
            total[i] = Elapsed(begin, end);
            copy[i] = Elapsed(begin, copied);
            compute[i] = Elapsed(copied, computed);
            merge[i] = Elapsed(computed, end);
            participants.insert(sampleThreads.begin(), sampleThreads.end());
        }
        if (participants.size() > workers + 1)
            throw std::runtime_error("ECS work used more threads than permitted");

        std::cout << "EXEC_RESULT {\"case\":\"" << name << "\",\"variant\":\"" << methodNames[static_cast<int>(method)]
                  << "\",\"workers\":" << workers << ",\"participants\":" << participants.size()
                  << ",\"main_participated\":" << participants.contains(mainThread) << ",\"n\":" << count
                  << ",\"revision\":" << snapshot.revision
                  << ",\"checksum\":\"" << std::hex << std::setw(8) << std::setfill('0') << checksum << std::dec
                  << "\",\"metrics\":{";
        PrintMetric("total_ns", total);
        PrintMetric("copy_ns", copy);
        PrintMetric("compute_ns", compute);
        PrintMetric("merge_ns", merge);
        std::cout << "\"first_import_ns\":[" << snapshot.importNs << "],\"first_export_ns\":[" << snapshot.exportNs
                  << "]},\"checks\":{\"verified\":1,\"coverage\":1,\"thread_affinity\":1,\"covered\":" << count
                  << ",\"unchanged_velocities\":" << count << ",\"stable\":" << stableCount << "},\"threads\":[";
        const char* separator = "";
        for (auto thread : participants)
        {
            std::cout << separator << thread;
            separator = ",";
        }
        std::cout << "]}\n";
    }
}

int main(int argc, char** argv)
{
    if (argc != 4)
    {
        std::cerr << "Usage: EcsExecution <1|4> <serial|graph|parallel|execution> <snapshot.bin>\n";
        return 2;
    }
    const std::string_view budget = argv[1];
    const std::string_view variant = argv[2];
    const auto method = std::find(methodNames.begin(), methodNames.end(), variant);
    if ((budget != "1" && budget != "4") || method == methodNames.end())
    {
        std::cerr << "Invalid worker budget or ECS execution variant\n";
        return 2;
    }

    try
    {
        std::ifstream file(argv[3], std::ios::binary);
        if (!file) throw std::runtime_error("Could not open ECS snapshot");
        if (Read<std::array<char, 4>>(file) != std::array{'E', 'C', 'S', '1'})
            throw std::runtime_error("Unexpected ECS snapshot signature");

        auto empty = Import(file, 0);
        auto tail = Import(file, 1025);
        auto full = Import(file, 16384);
        auto skew = Import(file, 16385);
        if (file.peek() != std::char_traits<char>::eof())
            throw std::runtime_error("Unexpected data after the last ECS snapshot group");

        ThreadManager_Impl pool;
        pool.InitializeThreadCount(nullptr, budget == "1" ? 2 : 5);
        const auto path = static_cast<Method>(method - methodNames.begin());
        Measure(pool, path, empty, false);
        Measure(pool, path, tail, false);
        Measure(pool, path, full, false);
        Measure(pool, path, skew, true);
    }
    catch (const std::exception& error)
    {
        std::cerr << "EcsExecution: " << error.what() << '\n';
        return 1;
    }
}
