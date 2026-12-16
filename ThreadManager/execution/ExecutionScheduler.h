#pragma once

#include <ThreadManager.h>
#include <stdexec/execution.hpp>
#include <exception>
#include <memory>
#include <stdexcept>
#include <utility>

namespace thread_management
{
    class DispatchError final : public std::exception
    {
    public:
        explicit DispatchError(PostResult reason) noexcept : result(reason) {}
        const char* what() const noexcept override
        {
            switch (result)
            {
            case PostResult::InvalidTarget: return "Unknown execution target";
            case PostResult::NoWorkers: return "No background workers";
            default: return "Execution dispatch failed";
            }
        }
        PostResult result;
    };

    // The host owns the pool and must drain scopes before unloading ThreadManager.
    class ExecutionScheduler
    {
        struct State
        {
            castl::shared_ptr<TaskScheduler> scope;
            ExecutionTarget target;
        };
        std::shared_ptr<const State> state;

        template<class Receiver>
        struct Operation
        {
            std::shared_ptr<const State> state;
            Receiver receiver;

            Operation(std::shared_ptr<const State> s, Receiver&& r)
                : state(std::move(s)), receiver(std::move(r)) {}
            Operation(const Operation&) = delete;

            bool stopped() const noexcept
            {
                return state->scope->CancellationRequested() ||
                    stdexec::get_stop_token(stdexec::get_env(receiver)).stop_requested();
            }

            void start() noexcept
            {
                if (stopped())
                    return stdexec::set_stopped(std::move(receiver));

                // A terminal signal may destroy this operation even before TryPost
                // returns. Keep the dispatch arguments alive independently of it.
                auto keep = state;
                PostResult result;
                try
                {
                    result = keep->scope->TryPost(keep->target, [this]() noexcept {
                        if (stopped()) stdexec::set_stopped(std::move(receiver));
                        else stdexec::set_value(std::move(receiver));
                    });
                }
                catch (...)
                {
                    return stdexec::set_error(std::move(receiver), std::current_exception());
                }
                // Rejection guarantees no callback, so only this path still owns the receiver.
                if (result == PostResult::Accepted) return;
                if (result == PostResult::Closed)
                    return stdexec::set_stopped(std::move(receiver));
                stdexec::set_error(std::move(receiver), std::make_exception_ptr(DispatchError(result)));
            }
        };

        struct Sender;
    public:
        using scheduler_concept = stdexec::scheduler_tag;

        ExecutionScheduler(castl::shared_ptr<TaskScheduler> scope, const ExecutionTarget& target)
        {
            if (!scope) throw std::invalid_argument("Execution scheduler requires a task scope");
            state = std::make_shared<State>(State{std::move(scope), target});
        }

        bool operator==(const ExecutionScheduler& other) const noexcept
        {
            if (state == other.state) return true;
            if (!state || !other.state || state->scope != other.state->scope) return false;
            const auto& a = state->target;
            const auto& b = other.state->target;
            return a.kind == b.kind && (a.kind != ExecutionTarget::Kind::Named ||
                (a.name.Valid() == b.name.Valid() && a.name == b.name));
        }

        [[nodiscard]] Sender schedule() const noexcept;
    };

    struct ExecutionScheduler::Sender
    {
        using sender_concept = stdexec::sender_tag;
        using completion_signatures = stdexec::completion_signatures<
            stdexec::set_value_t(), stdexec::set_error_t(std::exception_ptr), stdexec::set_stopped_t()>;

        ExecutionScheduler scheduler;

        template<class Receiver>
        auto connect(Receiver receiver) const
        {
            return Operation<Receiver>{scheduler.state, std::move(receiver)};
        }

        auto get_env() const noexcept
        {
            return stdexec::prop{stdexec::get_completion_scheduler<stdexec::set_value_t>, scheduler};
        }
    };

    inline ExecutionScheduler::Sender ExecutionScheduler::schedule() const noexcept
    {
        return {*this};
    }

    static_assert(stdexec::scheduler<ExecutionScheduler>);
}
