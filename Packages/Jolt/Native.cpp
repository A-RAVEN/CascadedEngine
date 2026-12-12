#include "World.h"

using namespace cascaded_jolt;
#define JOLT_API extern "C" __declspec(dllexport)

JOLT_API Runtime* CreateRuntime(const CaWorkerApi* api, void* scope) noexcept
{
    if (!scope || !api || api->version != 1 || api->size < sizeof(CaWorkerApi) ||
        !api->capacity || !api->post || !api->close_and_join || !api->is_current_worker ||
        !api->capacity(scope)) return nullptr;
    try { return new Runtime(*api, scope); }
    catch (...) { return nullptr; }
}

JOLT_API void JoinRuntime(Runtime* runtime) noexcept { runtime->jobs.Join(); }
JOLT_API void DestroyRuntime(Runtime* runtime) noexcept { delete runtime; }

JOLT_API World* CreateWorld() noexcept
{
    try { return new World(); }
    catch (...) { return nullptr; }
}

JOLT_API void DestroyWorld(World* world) noexcept { delete world; }

JOLT_API uint32_t AddBox(World* world, float x, float y, float z, float hx, float hy, float hz, int moving) noexcept
{
    try { return world->Box({x, y, z}, {hx, hy, hz}, moving != 0).GetIndexAndSequenceNumber(); }
    catch (...) { return JPH::BodyID::cInvalidBodyID; }
}

JOLT_API int Step(Runtime* runtime, World* world, float dt) noexcept
{
    try
    {
        runtime->jobs.BeginStep();
        return static_cast<int>(world->physics.Update(dt, 1, &runtime->temp, &runtime->jobs));
    }
    catch (...) { return -1; }
}

JOLT_API void ReadPose(World* world, uint32_t body, float* result) noexcept
{
    JPH::RVec3 position;
    JPH::Quat rotation;
    world->physics.GetBodyInterface().GetPositionAndRotation(JPH::BodyID(body), position, rotation);
    result[0] = position.GetX();
    result[1] = position.GetY();
    result[2] = position.GetZ();
    result[3] = rotation.GetX();
    result[4] = rotation.GetY();
    result[5] = rotation.GetZ();
    result[6] = rotation.GetW();
}
