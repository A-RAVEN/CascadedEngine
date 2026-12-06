#include "MeshLoading.h"
#include <exec/create.hpp>
#include <exec/start_detached.hpp>
#include <exec/variant_sender.hpp>

namespace async_mesh
{
namespace ex = stdexec;
const char* BackendName() { return "stdexec"; }

// Bridge one engine queue submission to the sender completion protocol.
// The connected operation owns the receiver through its single terminal signal.
static auto Schedule(EngineQueues& queues, Lane lane, std::stop_token token = {})
{
    return exec::create<ex::set_value_t(), ex::set_stopped_t(), ex::set_error_t(std::exception_ptr)>(
        [&queues, lane, token](auto& context) noexcept {
            try
            {
                queues.Post(lane, [&context, token] {
                    if (token.stop_requested())
                        ex::set_stopped(std::move(context.receiver));
                    else
                        ex::set_value(std::move(context.receiver));
                });
            }
            catch (...)
            {
                ex::set_error(std::move(context.receiver), std::current_exception());
            }
        });
}

template<class T>
static auto WhileRunning(std::stop_token token, T& value)
{
    using Choice = exec::variant_sender<decltype(ex::just(std::move(value))), decltype(ex::just_stopped())>;
    if (token.stop_requested())
        return Choice{ex::just_stopped()};
    return Choice{ex::just(std::move(value))};
}

void Loader::LoadMeshAsync(Path path, std::stop_token token, Observer observer)
{
    auto load = Schedule(queues, Lane::Workers, token)
        | ex::then([path, reader = reader] { return reader(path); })
        | ex::let_value([token](Bytes& bytes) { return WhileRunning(token, bytes); })
        | ex::then([path, decoder = decoder](const Bytes& bytes) { return decoder(path, bytes); })
        | ex::let_value([token](MeshHandle& mesh) { return WhileRunning(token, mesh); })
        | ex::then([](MeshHandle mesh) -> Result { return mesh; })
        | ex::upon_error([path](std::exception_ptr error) -> Result { return DescribeError(path, error); })
        | ex::upon_stopped([]() -> Result { return Stopped{}; })
        | ex::then([observer = std::move(observer)](Result result) noexcept { observer(std::move(result)); });
    exec::start_detached(std::move(load));
}

void Loader::ContinueOn(Lane lane, std::function<void()> work)
{
    exec::start_detached(Schedule(queues, lane) | ex::then(std::move(work)));
}
}
