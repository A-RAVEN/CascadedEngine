#include "DrawPreparation.h"
#include <ExecutionScheduler.h>
#include <ThreadManager.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <memory>
#include <set>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace draw_preparation
{
    namespace ex = stdexec;
    using namespace thread_management;

    namespace
    {
        using Clock = std::chrono::steady_clock;

        enum class Method { Serial, Graph, Parallel, Execution };
        enum class Outcome { Pending, Value, Failed, Canceled };

        struct InjectedFailure {};

        struct Block
        {
            std::atomic<bool> started{};
            std::atomic<Outcome> outcome{Outcome::Pending};
            Clock::time_point finished{};
            std::thread::id thread;
            bool worker = false;
        };

        struct Completion
        {
            Outcome outcome = Outcome::Pending;
            std::exception_ptr error;
            void* next = nullptr;
            void (*startNext)(void*) noexcept = nullptr;
        };

        struct Receiver
        {
            using receiver_concept = ex::receiver_tag;

            Completion* completion;
            auto get_env() const noexcept { return ex::prop{ex::get_stop_token, ex::inplace_stop_token{}}; }
            void set_value() && noexcept
            {
                completion->outcome = Outcome::Value;
                if (completion->next) completion->startNext(completion->next);
            }
            void set_error(std::exception_ptr error) && noexcept
            {
                completion->error = std::move(error);
                completion->outcome = Outcome::Failed;
            }
            void set_stopped() && noexcept { completion->outcome = Outcome::Canceled; }
        };

        Method ParseMethod(std::string_view variant)
        {
            if (variant == "serial") return Method::Serial;
            if (variant == "graph") return Method::Graph;
            if (variant == "parallel") return Method::Parallel;
            if (variant == "execution") return Method::Execution;
            throw std::invalid_argument("Unknown draw preparation path");
        }

        Packet MakePacket(uint32_t ordinal)
        {
            const float x = (ordinal & 1) ? 0.5f : -0.5f;
            const float y = (ordinal & 2) ? 0.5f : -0.5f;
            const float r = ordinal % 3 == 0 ? 1.0f : 0.0f;
            const float g = ordinal % 3 == 1 ? 1.0f : 0.0f;
            const float b = ordinal % 3 == 2 ? 1.0f : 0.0f;
            return {ordinal, (ordinal / 2) % 7,
                {x - 0.375f, y - 0.375f, 0.5f, x + 0.375f, y - 0.375f, 0.5f, x, y + 0.375f, 0.5f},
                {r, g, b, r, g, b, r, g, b}};
        }

        Packet VisiblePacket(const Instance& item, uint32_t ordinal, int frame)
        {
            constexpr Packet hidden{0, UINT32_MAX, {}, {}};
            if (item.material >= 3 || item.material == static_cast<uint32_t>((frame / 4) % 3)) return hidden;

            Packet p{};
            unsigned outside = 63;
            for (int i = 0; i < 9; i += 3)
            {
                float x = p.positions[i] = item.positions[i] - (frame - 12) / 32.f;
                float y = p.positions[i + 1] = item.positions[i + 1] - (frame * 3 % 17 - 8) / 32.f;
                float z = p.positions[i + 2] = item.positions[i + 2];
                outside &= (x < -1) | ((x > 1) << 1) | ((y < -1) << 2) |
                    ((y > 1) << 3) | ((z < 0) << 4) | ((z > 1) << 5);
            }
            if (outside) return hidden;
            p.ordinal = ordinal;
            p.key = 7 - static_cast<uint32_t>(p.positions[2] * 8);
            for (int i = 0; i < 9; ++i) p.colors[i] = item.colors[i % 3];
            return p;
        }

        uint64_t Elapsed(Clock::time_point begin, Clock::time_point end)
        {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin).count();
        }

        void Finish(TaskScheduler& scope)
        {
            scope.WaitAll();
            scope.RethrowIfFailed();
        }

        template<class Work>
        void RunGraph(TaskScheduler& scope, uint32_t count, int mode, Work work)
        {
            scope.NewTaskGraph()->Name("Draw preparation")->Func([count, mode, work](TaskScheduler* graph) {
                std::vector<CTask*> nodes;
                nodes.reserve(count);
                for (uint32_t i = 0; i < count; ++i)
                    nodes.push_back(graph->NewTask()->Name("Prepare draw block")->Functor([work, i] { work(i); }));
                for (uint32_t i = 1; i < count; ++i)
                {
                    if (mode == 1) nodes[i - 1]->DependsOn(nodes[i]);
                    if (mode >= 2) nodes.back()->DependsOn(nodes[i - 1]);
                }
            });
            Finish(scope);
        }

        template<class Work>
        void RunParallel(TaskScheduler& scope, uint32_t count, int mode, Work work)
        {
            if (mode == 1)
            {
                TaskParallelFor* previous = nullptr;
                for (auto index = count; index > 0; --index)
                {
                    auto* next = scope.NewTaskParallelFor()->Name("Prepare draw block")->JobCount(1)
                        ->Functor([work, i = index - 1](uint32_t) { work(i); });
                    if (previous) next->DependsOn(previous);
                    previous = next;
                }
            }
            else if (mode >= 2)
            {
                auto* done = scope.NewTaskParallelFor()->Name("Prepare draw blocks")->JobCount(count - 1)->Functor(work);
                scope.NewTaskParallelFor()->Name("Interrupt draw preparation")->JobCount(1)->DependsOn(done)
                    ->Functor([work, count](uint32_t) { work(count - 1); });
            }
            else
                scope.NewTaskParallelFor()->Name("Prepare draw blocks")->JobCount(count)->Functor(work);
            Finish(scope);
        }

        template<class Work>
        void RunExecution(const castl::shared_ptr<TaskScheduler>& scope, uint32_t count, int mode, Work work)
        {
            const ExecutionScheduler scheduler{scope, ExecutionTarget::Named(CThreadManager::CommonTaskName())};
            const auto sender = [&](uint32_t i) {
                return ex::schedule(scheduler) | ex::then([work, i] { work(i); });
            };
            using Operation = ex::connect_result_t<decltype(sender(0)), Receiver>;
            std::vector<Completion> completions(count);
            std::vector<std::unique_ptr<Operation>> operations;
            operations.reserve(count);
            for (uint32_t i = 0; i < count; ++i)
                operations.emplace_back(new Operation(ex::connect(sender(i), Receiver{&completions[i]})));

            if (mode == 1)
            {
                // Each successful completion starts its predecessor's sender.
                // The scope remains pending until the successor is published.
                for (uint32_t i = 1; i < count; ++i)
                {
                    completions[i].next = operations[i - 1].get();
                    completions[i].startNext = [](void* node) noexcept { ex::start(*static_cast<Operation*>(node)); };
                }
                ex::start(*operations.back());
            }
            else
            {
                const auto firstBatch = mode >= 2 ? count - 1 : count;
                for (uint32_t i = 0; i < firstBatch; ++i) ex::start(*operations[i]);
                if (mode >= 2)
                {
                    Finish(*scope);
                    // Cancel before starting the last sender so it returns set_stopped.
                    if (mode == 3) work(count - 1);
                    ex::start(*operations.back());
                }
            }
            Finish(*scope);
            for (uint32_t i = 0; i < count; ++i)
            {
                const auto& completion = completions[i];
                if (completion.error) std::rethrow_exception(completion.error);
                const auto expected = mode == 3 && i == count - 1 ? Outcome::Canceled : Outcome::Value;
                if (completion.outcome != expected)
                    throw std::logic_error("A draw sender did not reach the expected completion");
            }
        }
    }

    bool PrepareNative(CThreadManager& pool, std::string_view variant, uint32_t count,
        int mode, std::vector<Packet>& output, Stats& stats, const Instance* scene, int frame, bool compact)
    {
        const uint32_t blockSize = scene ? 1024 : 8;
        const auto method = ParseMethod(variant);
        if (mode < 0 || mode > 3 || (compact ? !scene : output.size() != count))
            throw std::invalid_argument("Invalid draw preparation arguments");
        stats = {};
        if (!count) return mode < 2;

        const auto owner = std::this_thread::get_id();
        const auto begin = Clock::now();
        const auto blockCount = static_cast<uint32_t>((uint64_t(count) + blockSize - 1) / blockSize);
        std::vector<Packet> packets(compact ? 0 : count);
        std::vector<std::vector<Packet>> visible(compact ? blockCount : 0);
        std::vector<Block> blocks(blockCount);
        std::atomic<uint32_t> reverseRemaining{blockCount};
        bool serialCanceled = false;
        castl::shared_ptr<TaskScheduler> scope;
        if (method != Method::Serial) scope = pool.NewScheduler();

        const auto work = [&](uint32_t i) {
            if (i >= blockCount || blocks[i].started.exchange(true, std::memory_order_relaxed))
                throw std::logic_error("Draw preparation ran an invalid block or ran it twice");
            auto& block = blocks[i];
            block.thread = std::this_thread::get_id();
            block.worker = pool.IsCurrentWorker();
            if (mode >= 2 && i == blockCount - 1)
            {
                // All other blocks must have finished before the fault is injected.
                for (uint32_t j = 0; j < i; ++j)
                    if (blocks[j].outcome.load(std::memory_order_acquire) != Outcome::Value)
                        throw std::logic_error("Draw interrupted before successful blocks completed");
                block.finished = Clock::now();
                block.outcome.store(mode == 2 ? Outcome::Failed : Outcome::Canceled, std::memory_order_release);
                if (mode == 2) throw InjectedFailure{};
                if (scope) scope->RequestCancel();
                else serialCanceled = true;
                return;
            }
            const auto first = i * blockSize;
            const auto end = first + (std::min)(blockSize, count - first);
            if (compact)
            {
                auto& result = visible[i];
                for (auto ordinal = first; ordinal < end; ++ordinal)
                {
                    auto packet = VisiblePacket(scene[ordinal], ordinal, frame);
                    if (packet.key != UINT32_MAX) result.push_back(packet);
                }
            }
            else
            {
                for (auto ordinal = first; ordinal < end; ++ordinal)
                    packets[ordinal] = scene ? VisiblePacket(scene[ordinal], ordinal, frame) : MakePacket(ordinal);
            }
            block.finished = Clock::now();
            block.outcome.store(Outcome::Value, std::memory_order_release);
            if (mode == 1 && reverseRemaining.fetch_sub(1, std::memory_order_relaxed) != i + 1)
                throw std::logic_error("Draw blocks did not finish in reverse order");
        };

        bool injectedFailure = false;
        try
        {
            switch (method)
            {
            case Method::Serial:
                for (uint32_t i = 0; i < blockCount; ++i) work(mode == 1 ? blockCount - 1 - i : i);
                break;
            case Method::Graph:
                RunGraph(*scope, blockCount, mode, work);
                break;
            case Method::Parallel:
                RunParallel(*scope, blockCount, mode, work);
                break;
            case Method::Execution:
                RunExecution(scope, blockCount, mode, work);
                break;
            }
        }
        catch (const InjectedFailure&)
        {
            injectedFailure = true;
        }

        if (injectedFailure != (mode == 2) ||
            (scope ? scope->CancellationRequested() : serialCanceled) != (mode == 3))
            throw std::logic_error("Draw preparation did not observe its expected terminal state");

        auto lastFinished = begin;
        for (uint32_t i = 0; i < blockCount; ++i)
        {
            const auto& block = blocks[i];
            const auto expected = i == blockCount - 1 && mode >= 2
                ? (mode == 2 ? Outcome::Failed : Outcome::Canceled) : Outcome::Value;
            if (block.outcome.load(std::memory_order_acquire) != expected || block.finished < begin)
                throw std::logic_error("Draw preparation did not settle every block");
            if (method == Method::Serial ? block.thread != owner : block.thread != owner && !block.worker)
                throw std::logic_error("Draw preparation ran outside the permitted threads");
            lastFinished = (std::max)(lastFinished, block.finished);
        }
        if (mode < 2 && compact)
        {
            size_t total = 0;
            for (auto const& block : visible) total += block.size();
            packets.reserve(total);
            for (auto const& block : visible) packets.insert(packets.end(), block.begin(), block.end());
            output.swap(packets);
        }
        else if (mode < 2) std::copy(packets.begin(), packets.end(), output.begin());
        const auto transferred = Clock::now();
        stats.prepareNs = Elapsed(begin, lastFinished);
        stats.joinNs = mode < 2 ? Elapsed(lastFinished, transferred) : 0;
        std::set<std::thread::id> participants;
        for (const auto& block : blocks)
            if (block.outcome.load(std::memory_order_relaxed) == Outcome::Value) participants.insert(block.thread);
        stats.participants = participants.size();
        return mode < 2;
    }
}
