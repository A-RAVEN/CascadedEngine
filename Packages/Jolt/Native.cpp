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
    if (!world) return JPH::BodyID::cInvalidBodyID;
    try { return world->Box({x, y, z}, {hx, hy, hz}, moving != 0).GetIndexAndSequenceNumber(); }
    catch (...) { return JPH::BodyID::cInvalidBodyID; }
}

JOLT_API uint32_t AddBody(World* world, const BodyCreateDesc* desc) noexcept
{
    if (!world || !desc) return JPH::BodyID::cInvalidBodyID;
    try
    {
        auto id = world->CreateBody(*desc);
        return id.IsInvalid() ? JPH::BodyID::cInvalidBodyID : id.GetIndexAndSequenceNumber();
    }
    catch (...) { return JPH::BodyID::cInvalidBodyID; }
}

JOLT_API int RemoveBody(World* world, uint32_t body) noexcept
{
    if (!world || body == JPH::BodyID::cInvalidBodyID) return 0;
    try
    {
        auto& iface = world->physics.GetBodyInterface();
        JPH::BodyID id(body);
        if (!iface.IsAdded(id)) return 0;
        iface.RemoveBody(id);
        iface.DestroyBody(id);
        return 1;
    }
    catch (...) { return 0; }
}

JOLT_API int SetBodyPose(World* world, uint32_t body,
    float px, float py, float pz, float rx, float ry, float rz, float rw, int activate) noexcept
{
    if (!world || body == JPH::BodyID::cInvalidBodyID) return 0;
    if (!World::Finite(px) || !World::Finite(py) || !World::Finite(pz) ||
        !World::Finite(rx) || !World::Finite(ry) || !World::Finite(rz) || !World::Finite(rw))
        return 0;
    float qLenSq = rx * rx + ry * ry + rz * rz + rw * rw;
    if (!World::Finite(qLenSq) || qLenSq < 1e-12f) return 0;
    float inv = 1.0f / std::sqrt(qLenSq);
    try
    {
        auto& iface = world->physics.GetBodyInterface();
        JPH::BodyID id(body);
        if (!iface.IsAdded(id)) return 0;
        iface.SetPositionAndRotation(id, JPH::RVec3(px, py, pz),
            JPH::Quat(rx * inv, ry * inv, rz * inv, rw * inv),
            activate ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
        return 1;
    }
    catch (...) { return 0; }
}

JOLT_API int SetLinearVelocity(World* world, uint32_t body, float vx, float vy, float vz) noexcept
{
    if (!world || body == JPH::BodyID::cInvalidBodyID) return 0;
    if (!World::Finite(vx) || !World::Finite(vy) || !World::Finite(vz)) return 0;
    try
    {
        auto& iface = world->physics.GetBodyInterface();
        JPH::BodyID id(body);
        if (!iface.IsAdded(id)) return 0;
        iface.SetLinearVelocity(id, JPH::Vec3(vx, vy, vz));
        return 1;
    }
    catch (...) { return 0; }
}

JOLT_API int GetLinearVelocity(World* world, uint32_t body, float* out3) noexcept
{
    if (!world || !out3 || body == JPH::BodyID::cInvalidBodyID) return 0;
    try
    {
        auto& iface = world->physics.GetBodyInterface();
        JPH::BodyID id(body);
        if (!iface.IsAdded(id)) return 0;
        auto v = iface.GetLinearVelocity(id);
        out3[0] = v.GetX();
        out3[1] = v.GetY();
        out3[2] = v.GetZ();
        return 1;
    }
    catch (...) { return 0; }
}

JOLT_API int AddImpulse(World* world, uint32_t body, float ix, float iy, float iz) noexcept
{
    if (!world || body == JPH::BodyID::cInvalidBodyID) return 0;
    if (!World::Finite(ix) || !World::Finite(iy) || !World::Finite(iz)) return 0;
    try
    {
        auto& iface = world->physics.GetBodyInterface();
        JPH::BodyID id(body);
        if (!iface.IsAdded(id)) return 0;
        iface.AddImpulse(id, JPH::Vec3(ix, iy, iz));
        return 1;
    }
    catch (...) { return 0; }
}

JOLT_API int AddImpulseAtPosition(World* world, uint32_t body,
    float ix, float iy, float iz, float px, float py, float pz) noexcept
{
    if (!world || body == JPH::BodyID::cInvalidBodyID) return 0;
    if (!World::Finite(ix) || !World::Finite(iy) || !World::Finite(iz) ||
        !World::Finite(px) || !World::Finite(py) || !World::Finite(pz)) return 0;
    try
    {
        auto& iface = world->physics.GetBodyInterface();
        JPH::BodyID id(body);
        if (!iface.IsAdded(id)) return 0;
        iface.AddImpulse(id, JPH::Vec3(ix, iy, iz), JPH::RVec3(px, py, pz));
        return 1;
    }
    catch (...) { return 0; }
}

JOLT_API int IsBodyActive(World* world, uint32_t body) noexcept
{
    if (!world || body == JPH::BodyID::cInvalidBodyID) return 0;
    try
    {
        auto& iface = world->physics.GetBodyInterface();
        JPH::BodyID id(body);
        return (iface.IsAdded(id) && iface.IsActive(id)) ? 1 : 0;
    }
    catch (...) { return 0; }
}

JOLT_API uint32_t GetBodyCount(World* world) noexcept
{
    if (!world) return 0;
    try { return world->physics.GetNumBodies(); }
    catch (...) { return 0; }
}

JOLT_API void OptimizeBroadPhase(World* world) noexcept
{
    if (!world) return;
    try { world->physics.OptimizeBroadPhase(); }
    catch (...) {}
}

JOLT_API int Step(Runtime* runtime, World* world, float dt) noexcept
{
    if (!runtime || !world) return -1;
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
