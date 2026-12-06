#include "MeshLoading.h"
#include <CACore/CAModuleManager.h>
#include <ThreadManager.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <future>
#include <thread>

using namespace async_mesh;
using namespace std::chrono_literals;

namespace
{
void Check(bool ok, const char* reason)
{
    if (!ok)
    {
        std::fprintf(stderr, "FAIL %s\n", reason);
        std::fflush(stderr);
        std::quick_exit(1); // a stalled worker must not hang module destructors
    }
}

template<class T>
T Await(std::future<T>& future)
{
    Check(future.wait_for(5s) == std::future_status::ready, "timeout awaiting completion");
    return future.get();
}

struct Gate
{
    std::promise<void> entered, release;
    void Pause()
    {
        auto ready = release.get_future();
        entered.set_value();
        Await(ready);
    }
    void WaitForEntry()
    {
        auto ready = entered.get_future();
        Await(ready);
    }
};

template<class T>
struct Observation
{
    std::atomic<int> calls = 0;
    std::promise<T> promise;
    std::future<T> future = promise.get_future();

    void Complete(T value)
    {
        Check(++calls == 1, "duplicate completion");
        promise.set_value(std::move(value));
    }
};

std::future<DWORD> On(Loader& loader, Lane lane, std::function<void()> action)
{
    auto done = std::make_shared<std::promise<DWORD>>();
    auto future = done->get_future();
    loader.ContinueOn(lane, [action = std::move(action), done] {
        action();
        done->set_value(GetCurrentThreadId());
    });
    return future;
}

Bytes FromHex(const std::string& text)
{
    Bytes bytes;
    Check(text.size() % 2 == 0, "malformed fixture oracle");
    for (size_t i = 0; i < text.size(); i += 2)
        bytes.push_back(static_cast<uint8_t>(std::stoul(text.substr(i, 2), nullptr, 16)));
    return bytes;
}

Mesh Expected(const Path& root)
{
    Mesh mesh{};
    std::string vertices, indices;
    std::ifstream file(root / "expected.txt");
    Check(bool(file >> mesh.vertexCount >> mesh.indexCount >> vertices >> indices), "missing fixture oracle");
    mesh.vertices = FromHex(vertices);
    mesh.indices = FromHex(indices);
    return mesh;
}

void Compare(const MeshHandle& result, const Mesh& expected)
{
    Check(result && result->vertexCount == expected.vertexCount && result->indexCount == expected.indexCount &&
          result->vertices == expected.vertices && result->indices == expected.indices, "managed mesh mismatch");
}

DWORD VerifyLane(unsigned number)
{
    PWSTR description = nullptr;
    Check(SUCCEEDED(GetThreadDescription(GetCurrentThread(), &description)) && description, "worker description");
    const bool matches = std::wstring(description) == L"General Thread " + std::to_wstring(number);
    LocalFree(description);
    Check(matches, "wrong engine executor");
    return GetCurrentThreadId();
}

void RunCases(EngineQueues& queues, const Path& root, const Mesh& expected)
{
    const Path path = root / "triangle.mesh";
    const auto caller = GetCurrentThreadId();
    Loader loader(queues);
    auto firstWorker = On(loader, Lane::First, [] { VerifyLane(1); });
    auto secondWorker = On(loader, Lane::Second, [] { VerifyLane(2); });
    const auto firstId = Await(firstWorker), secondId = Await(secondWorker);
    auto otherLane = [&](DWORD busy) {
        Check(busy == firstId || busy == secondId, "load outside worker pool");
        return busy == firstId ? Lane::Second : Lane::First;
    };
    Gate readGate;
    DWORD readThread = 0, decodeThread = 0;
    Loader gated(queues, [&](const Path& source) {
        readThread = GetCurrentThreadId();
        readGate.Pause();
        return ReadFile(source);
    }, [&](const Path& source, const Bytes& bytes) {
        decodeThread = GetCurrentThreadId();
        return Decode(source, bytes);
    });
    Observation<Result> success;
    gated.LoadMeshAsync(path, {}, [&](Result r) { success.Complete(std::move(r)); });
    readGate.WaitForEntry();
    auto opener = On(loader, otherLane(readThread), [&] { readGate.release.set_value(); });
    auto loaded = Await(success.future);
    Await(opener);
    auto mesh = std::get<MeshHandle>(loaded);
    Compare(mesh, expected);
    Check(readThread != caller && decodeThread == readThread, "load placement");
    auto first = On(loader, Lane::First, [&, mesh] { VerifyLane(1); Compare(mesh, expected); });
    auto second = On(loader, Lane::Second, [&, mesh] { VerifyLane(2); Compare(mesh, expected); });
    const auto a = Await(first), b = Await(second);
    Check(a == firstId && b == secondId && a != b && a != caller && b != caller, "consumer placement");
    std::printf("PASS load caller=%lu read=%lu decode=%lu consumer1=%lu consumer2=%lu\n",
                caller, readThread, decodeThread, a, b);

    auto slot = std::make_shared<SceneSlot>();
    Check(slot->TryStore(mesh), "initial scene value");
    for (bool missing : {true, false})
    {
        Path source = root / (missing ? "missing.mesh" : "truncated.mesh");
        Observation<Result> failure;
        loader.LoadMeshAsync(source, {}, [&](Result r) { failure.Complete(std::move(r)); });
        auto error = std::get<LoadError>(Await(failure.future));
        Check(error.path == source && error.stage == (missing ? Stage::Read : Stage::Decode) &&
              std::string_view(error.what()).find(missing ? "open" : "length") != std::string_view::npos,
              "wrong error path, stage or reason");
        Compare(slot->Snapshot(), expected);
        std::printf("PASS %s path=%s reason=%s\n", missing ? "read-error" : "decode-error",
                    source.filename().string().c_str(), error.what());
    }

    Gate cancelGate;
    DWORD cancelReadThread = 0;
    std::atomic<int> decodes = 0;
    Loader cancelable(queues, [&](const Path& source) {
        cancelReadThread = GetCurrentThreadId();
        cancelGate.Pause();
        return ReadFile(source);
    }, [&](const Path& source, const Bytes& bytes) {
        ++decodes;
        return Decode(source, bytes);
    });
    Observation<Result> canceled;
    auto owned = std::make_shared<SceneSlot>();
    auto tracker = std::make_shared<int>(0);
    std::weak_ptr<int> outstanding = tracker;
    cancelable.LoadMeshAsync(path, owned->Token(), [&, tracker](Result r) { canceled.Complete(std::move(r)); });
    tracker.reset();
    cancelGate.WaitForEntry();
    auto close = On(loader, otherLane(cancelReadThread), [&] {
        owned->Close();
        owned.reset();
        cancelGate.release.set_value();
    });
    Check(std::holds_alternative<Stopped>(Await(canceled.future)), "owned request must stop");
    Await(close);
    queues.Join();
    Check(decodes == 0 && outstanding.expired(), "canceled operation retained data or decoded");
    std::puts("PASS close-during-read stopped=1 outstanding=0");

    for (bool closeFirst : {true, false})
    {
        Gate consumerGate;
        auto scene = std::make_shared<SceneSlot>();
        std::weak_ptr<SceneSlot> weak = scene;
        auto blocked = On(loader, Lane::First, [&] { consumerGate.Pause(); });
        consumerGate.WaitForEntry();
        std::atomic<int> writes = 0;
        Observation<Result> applied;
        ConsumeMeshAsync(loader, Lane::First, weak, mesh, [&](Result value) {
            VerifyLane(1);
            if (std::holds_alternative<MeshHandle>(value)) ++writes;
            applied.Complete(std::move(value));
        });
        auto closeScene = [&] {
            auto closed = On(loader, Lane::Second, [&] {
                scene->Close();
                Check(!scene->TryStore(mesh) && !scene->Snapshot(), "closed slot accepted a write");
                scene.reset();
            });
            Check(Await(closed) == b && weak.expired(), "scene lifetime or close placement");
        };
        if (closeFirst) closeScene();
        consumerGate.release.set_value();
        Check(Await(blocked) == a, "scene consumer placement");
        auto outcome = Await(applied.future);
        Check((closeFirst ? std::holds_alternative<Stopped>(outcome)
                          : std::holds_alternative<MeshHandle>(outcome)) &&
              writes == int(!closeFirst), "scene commit order");
        if (!closeFirst)
        {
            Compare(scene->Snapshot(), expected);
            closeScene();
        }
        Compare(mesh, expected);
        std::printf("PASS %s writes=%d independent-mesh=valid\n",
                    closeFirst ? "close-before-consume" : "consume-before-close", writes.load());
    }
    queues.Join();
}
}

int main(int argc, char** argv)
{
    if (argc != 2) return 2;
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    Path root = argv[1];
    Mesh expected = Expected(root);
    cacore::CAModuleManager modules;
    cacore::IModuleManager* registry = &modules;
    CA_ADD_MODULE(registry, TimerSystem_Impl);
    CA_ADD_MODULE(registry, ThreadManager);
    registry->LinkModules();
    auto manager = registry->GetInstance<thread_management::CThreadManager>();
    Check(manager != nullptr, "thread manager unavailable");
    EngineQueues queues(*manager);
    std::printf("backend=%s workers=1,2\n", BackendName());
    // The engine entry thread never pumps. An unregistered caller can only wait passively.
    auto cases = std::async(std::launch::async, [&] { RunCases(queues, root, expected); });
    Await(cases);
    return 0;
}
