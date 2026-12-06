#include "MeshLoading.h"

namespace async_mesh
{
const char* BackendName() { return "ThreadManager"; }

static Result RunLoad(const Path& path, std::stop_token token, const Reader& reader, const Decoder& decoder)
{
    try
    {
        if (token.stop_requested()) return Stopped{};
        auto bytes = reader(path);
        if (token.stop_requested()) return Stopped{};
        auto mesh = decoder(path, bytes);
        if (token.stop_requested()) return Stopped{};
        return mesh;
    }
    catch (...)
    {
        return DescribeError(path, std::current_exception());
    }
}

void Loader::LoadMeshAsync(Path path, std::stop_token token, Observer observer)
{
    queues.Post(Lane::Workers, [path = std::move(path), token, reader = reader,
                              decoder = decoder, observer = std::move(observer)] {
        observer(RunLoad(path, token, reader, decoder));
    });
}

void Loader::ContinueOn(Lane lane, std::function<void()> work)
{
    queues.Post(lane, std::move(work));
}
}
