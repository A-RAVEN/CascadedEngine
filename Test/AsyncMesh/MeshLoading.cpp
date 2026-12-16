#include "MeshLoading.h"

namespace async_mesh
{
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
