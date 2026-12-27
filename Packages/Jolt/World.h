#pragma once
#include "EngineJobs.h"
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterTable.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterTable.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>

namespace cascaded_jolt
{
static constexpr JPH::uint kMaxObjectLayers = 16;
static constexpr JPH::uint kBroadPhaseLayers = 2;

struct BodyCreateDesc
{
    uint32_t shapeType;     // 0 = Box, 1 = Sphere, 2 = Capsule
    uint32_t motionType;    // 0 = Static, 1 = Kinematic, 2 = Dynamic
    uint32_t objectLayer;   // 0..15
    uint32_t allowSleeping; // 0 or 1
    float posX, posY, posZ;
    float rotX, rotY, rotZ, rotW;
    float dimX, dimY, dimZ; // Box: halfExtents; Sphere: dimX=radius; Capsule: dimX=halfHeight, dimY=radius
    float mass;             // > 0 overrides mass for Dynamic; <= 0 uses default density
    float friction;
    float restitution;
    float linearDamping;
    float angularDamping;
    float gravityFactor;
    uint64_t userData;
};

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
    JPH::BroadPhaseLayerInterfaceTable layers{kMaxObjectLayers, kBroadPhaseLayers};
    JPH::ObjectLayerPairFilterTable pairs{kMaxObjectLayers};
    JPH::ObjectVsBroadPhaseLayerFilterTable filter;
    JPH::PhysicsSystem physics;

    World() : filter(ConfigureLayers(), kMaxObjectLayers, pairs, kBroadPhaseLayers)
    {
        physics.Init(8192, 0, 32768, 16384, layers, filter, pairs);
    }

    const JPH::BroadPhaseLayerInterface& ConfigureLayers()
    {
        layers.MapObjectToBroadPhaseLayer(0, JPH::BroadPhaseLayer(0));
        for (JPH::ObjectLayer layer = 1; layer < kMaxObjectLayers; ++layer)
            layers.MapObjectToBroadPhaseLayer(layer, JPH::BroadPhaseLayer(1));

        for (JPH::ObjectLayer moving = 1; moving < kMaxObjectLayers; ++moving)
        {
            pairs.EnableCollision(0, moving);
            for (JPH::ObjectLayer other = moving; other < kMaxObjectLayers; ++other)
                pairs.EnableCollision(moving, other);
        }
        return layers;
    }

    static bool Finite(float v) { return std::isfinite(v); }

    JPH::BodyID Box(JPH::Vec3 position, JPH::Vec3 extent, bool moving, bool sleep = true)
    {
        JPH::BodyCreationSettings settings(new JPH::BoxShape(extent, 0.0f), position, JPH::Quat::sIdentity(),
            moving ? JPH::EMotionType::Dynamic : JPH::EMotionType::Static, moving ? 1 : 0);
        settings.mAllowSleeping = sleep;
        return physics.GetBodyInterface().CreateAndAddBody(settings,
            moving ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
    }

    JPH::BodyID CreateBody(const BodyCreateDesc& d)
    {
        if (d.shapeType > 2 || d.motionType > 2 || d.objectLayer >= kMaxObjectLayers)
            return JPH::BodyID();
        if (!Finite(d.posX) || !Finite(d.posY) || !Finite(d.posZ) ||
            !Finite(d.rotX) || !Finite(d.rotY) || !Finite(d.rotZ) || !Finite(d.rotW) ||
            !Finite(d.dimX) || !Finite(d.dimY) || !Finite(d.dimZ) ||
            !Finite(d.mass) || !Finite(d.friction) || !Finite(d.restitution) ||
            !Finite(d.linearDamping) || !Finite(d.angularDamping) || !Finite(d.gravityFactor))
            return JPH::BodyID();
        if (d.friction < 0.0f || d.restitution < 0.0f || d.linearDamping < 0.0f || d.angularDamping < 0.0f)
            return JPH::BodyID();

        float qLenSq = d.rotX * d.rotX + d.rotY * d.rotY + d.rotZ * d.rotZ + d.rotW * d.rotW;
        if (!Finite(qLenSq) || qLenSq < 1e-12f)
            return JPH::BodyID();
        float invLen = 1.0f / std::sqrt(qLenSq);
        JPH::Quat rot(d.rotX * invLen, d.rotY * invLen, d.rotZ * invLen, d.rotW * invLen);

        JPH::ShapeRefC shape;
        if (d.shapeType == 0)
        {
            if (d.dimX <= 0.0f || d.dimY <= 0.0f || d.dimZ <= 0.0f) return JPH::BodyID();
            float minHalf = (std::min)({d.dimX, d.dimY, d.dimZ});
            float convexRadius = (std::min)(0.05f, minHalf * 0.5f);
            shape = new JPH::BoxShape(JPH::Vec3(d.dimX, d.dimY, d.dimZ), convexRadius);
        }
        else if (d.shapeType == 1)
        {
            if (d.dimX <= 0.0f) return JPH::BodyID();
            shape = new JPH::SphereShape(d.dimX);
        }
        else
        {
            if (d.dimX < 0.0f || d.dimY <= 0.0f) return JPH::BodyID();
            shape = new JPH::CapsuleShape(d.dimX, d.dimY);
        }

        JPH::EMotionType motion = d.motionType == 0 ? JPH::EMotionType::Static
                                : d.motionType == 1 ? JPH::EMotionType::Kinematic
                                                    : JPH::EMotionType::Dynamic;
        JPH::BodyCreationSettings settings(shape, JPH::RVec3(d.posX, d.posY, d.posZ), rot,
            motion, static_cast<JPH::ObjectLayer>(d.objectLayer));
        settings.mFriction = d.friction;
        settings.mRestitution = d.restitution;
        settings.mLinearDamping = d.linearDamping;
        settings.mAngularDamping = d.angularDamping;
        settings.mGravityFactor = d.gravityFactor;
        settings.mAllowSleeping = d.allowSleeping != 0;
        settings.mUserData = d.userData;
        if (motion == JPH::EMotionType::Dynamic && d.mass > 0.0f)
        {
            settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
            settings.mMassPropertiesOverride.mMass = d.mass;
        }
        return physics.GetBodyInterface().CreateAndAddBody(settings,
            motion == JPH::EMotionType::Static ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
    }
};
}
