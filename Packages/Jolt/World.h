#pragma once
#include "EngineJobs.h"
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterTable.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterTable.h>
#include <mutex>

namespace cascaded_jolt
{
class Registration
{
    inline static std::mutex gate;
    inline static unsigned users = 0;
public:
    Registration(const Registration&) = delete;
    Registration()
    {
        std::lock_guard lock(gate);
        if (!users)
        {
            JPH::RegisterDefaultAllocator();
            JPH::Factory::sInstance = new JPH::Factory();
            try { JPH::RegisterTypes(); }
            catch (...)
            {
                delete JPH::Factory::sInstance;
                JPH::Factory::sInstance = nullptr;
                throw;
            }
        }
        ++users;
    }

    ~Registration()
    {
        std::lock_guard lock(gate);
        if (--users == 0)
        {
            JPH::UnregisterTypes();
            delete JPH::Factory::sInstance;
            JPH::Factory::sInstance = nullptr;
        }
    }
};

struct Runtime
{
    Registration registration;
    EngineJobs jobs;
    JPH::TempAllocatorImplWithMallocFallback temp{16 * 1024 * 1024};

    Runtime(const CaWorkerApi& api, void* scope) : jobs(api, scope) {}
};

struct World
{
    JPH::BroadPhaseLayerInterfaceTable layers{2, 2};
    JPH::ObjectLayerPairFilterTable pairs{2};
    JPH::ObjectVsBroadPhaseLayerFilterTable filter;
    JPH::PhysicsSystem physics;

    World() : filter(ConfigureLayers(), 2, pairs, 2)
    {
        physics.Init(8192, 0, 32768, 16384, layers, filter, pairs);
    }

    const JPH::BroadPhaseLayerInterface& ConfigureLayers()
    {
        layers.MapObjectToBroadPhaseLayer(1, JPH::BroadPhaseLayer(1));
        pairs.EnableCollision(0, 1);
        pairs.EnableCollision(1, 1);
        return layers;
    }

    JPH::BodyID Box(JPH::Vec3 position, JPH::Vec3 extent, bool moving, bool sleep = true)
    {
        JPH::BodyCreationSettings settings(new JPH::BoxShape(extent, 0.0f), position, JPH::Quat::sIdentity(),
            moving ? JPH::EMotionType::Dynamic : JPH::EMotionType::Static, moving ? 1 : 0);
        settings.mAllowSleeping = sleep;
        return physics.GetBodyInterface().CreateAndAddBody(settings,
            moving ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
    }
};
}
