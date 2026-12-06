#include "MeshLoading.h"
#include <algorithm>
#include <fstream>
#include <limits>

namespace async_mesh
{
LoadError DescribeError(const Path& path, std::exception_ptr error)
{
    try { std::rethrow_exception(error); }
    catch (const LoadError& failure) { return failure; }
    catch (const std::exception& failure) { return {path, Stage::Execution, failure.what()}; }
    catch (...) { return {path, Stage::Execution, "unknown execution error"}; }
}

Bytes ReadFile(const Path& path)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open())
        throw LoadError(path, Stage::Read, "cannot open mesh file");
    const std::streamoff size = file.tellg();
    // AssetDatabase.Load accepts files whose length fits Int32.
    if (size < 0 || size > std::numeric_limits<int32_t>::max())
        throw LoadError(path, Stage::Read, "invalid or unsupported file size");
    Bytes bytes(static_cast<size_t>(size));
    file.seekg(0);
    if (!file || (size && !file.read(reinterpret_cast<char*>(bytes.data()), size)))
        throw LoadError(path, Stage::Read, "incomplete mesh file read");
    return bytes;
}

MeshHandle Decode(const Path& path, const Bytes& bytes)
{
    constexpr size_t headerSize = 32;
    if (bytes.size() < headerSize || !std::equal(bytes.begin(), bytes.begin() + 4, "CAMH"))
        throw LoadError(path, Stage::Decode, "invalid CAMH header");
    auto littleEndian = [&](size_t offset, size_t width) {
        uint64_t value = 0;
        for (size_t i = 0; i < width; ++i)
            value |= uint64_t(bytes[offset + i]) << (i * 8);
        return value;
    };
    if (littleEndian(4, 4) != 1)
        throw LoadError(path, Stage::Decode, "unsupported CAMH version");
    const auto vertices = littleEndian(8, 4);
    const auto indices = littleEndian(12, 4);
    const auto vertexBytes = littleEndian(16, 8);
    const auto indexBytes = littleEndian(24, 8);
    if (vertices > INT32_MAX || indices > INT32_MAX || vertexBytes != vertices * 24 ||
        indexBytes != indices * 4 || vertexBytes + indexBytes != bytes.size() - headerSize)
        throw LoadError(path, Stage::Decode, "CAMH count or payload length mismatch");
    auto first = bytes.begin() + headerSize;
    auto split = first + static_cast<std::ptrdiff_t>(vertexBytes);
    return std::make_shared<const Mesh>(Mesh{static_cast<uint32_t>(vertices),
        static_cast<uint32_t>(indices), Bytes(first, split), Bytes(split, bytes.end())});
}

bool SceneSlot::TryStore(MeshHandle value)
{
    std::lock_guard guard(mutex);
    if (!open)
        return false;
    mesh.swap(value);
    return true;
}

MeshHandle SceneSlot::Snapshot() const
{
    std::lock_guard guard(mutex);
    return mesh;
}

void SceneSlot::Close()
{
    MeshHandle released;
    {
        std::lock_guard guard(mutex);
        open = false;
        released.swap(mesh);
    }
    stop.request_stop();
}

void ConsumeMeshAsync(Loader& loader, Lane lane, std::weak_ptr<SceneSlot> slot,
                      MeshHandle mesh, Observer observer)
{
    loader.ContinueOn(lane, [slot = std::move(slot), mesh = std::move(mesh),
                             observer = std::move(observer)] {
        Result outcome = Stopped{};
        if (auto live = slot.lock(); live && live->TryStore(mesh))
            outcome = mesh;
        observer(std::move(outcome));
    });
}
}
