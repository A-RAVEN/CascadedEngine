#pragma once

#include <cstdint>
#include <exception>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <stop_token>
#include <variant>
#include <vector>

namespace thread_management { class CThreadManager; class ExecutionScheduler; }

namespace async_mesh
{
using Bytes = std::vector<uint8_t>;
using Path = std::filesystem::path;

struct Mesh
{
    uint32_t vertexCount;
    uint32_t indexCount;
    Bytes vertices;
    Bytes indices;
};
using MeshHandle = std::shared_ptr<const Mesh>;

enum class Stage { Read, Decode, Execution };
struct LoadError : std::runtime_error
{
    LoadError(Path source, Stage where, const char* reason)
        : std::runtime_error(reason), path(std::move(source)), stage(where) {}
    Path path;
    Stage stage;
};
struct Stopped {};
using Result = std::variant<MeshHandle, LoadError, Stopped>;
using Observer = std::function<void(Result)>;
using Reader = std::function<Bytes(const Path&)>;
using Decoder = std::function<MeshHandle(const Path&, const Bytes&)>;
Bytes ReadFile(const Path& path);
MeshHandle Decode(const Path& path, const Bytes& bytes);
LoadError DescribeError(const Path& path, std::exception_ptr error);

enum class Lane { Workers, First, Second };
class EngineQueues
{
public:
    explicit EngineQueues(thread_management::CThreadManager& manager);
    ~EngineQueues();
    void Post(Lane lane, std::function<void()> work);
#if CA_MESH_STDEXEC
    thread_management::ExecutionScheduler Scheduler(Lane lane) const;
#endif
    // Join after producers finish submitting. Workers continue independently until then.
    void Join();
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

const char* BackendName();
class Loader
{
public:
    explicit Loader(EngineQueues& queues, Reader reader = ReadFile, Decoder decoder = Decode)
        : queues(queues), reader(std::move(reader)), decoder(std::move(decoder)) {}
    // Eager start. Each observer must return normally and may run on a worker.
    void LoadMeshAsync(Path path, std::stop_token token, Observer observer);
    // Place a continuation that returns normally on the requested engine queue.
    void ContinueOn(Lane lane, std::function<void()> work);
private:
    EngineQueues& queues;
    Reader reader;
    Decoder decoder;
};

// Each consumer owns one mesh slot. Queued consumers hold a weak reference.
class SceneSlot
{
public:
    std::stop_token Token() const { return stop.get_token(); }
    bool TryStore(MeshHandle value);
    MeshHandle Snapshot() const;
    void Close();
private:
    std::stop_source stop;
    mutable std::mutex mutex;
    bool open = true;
    MeshHandle mesh;
};

void ConsumeMeshAsync(Loader& loader, Lane lane, std::weak_ptr<SceneSlot> slot,
                      MeshHandle mesh, Observer observer);
}
