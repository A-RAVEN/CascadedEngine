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
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterTable.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterTable.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <vector>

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

struct QueryHit
{
    uint32_t bodyId;
    uint32_t objectLayer;
    float fraction;
    float distance;
    float pointX, pointY, pointZ;
    float normalX, normalY, normalZ;
};

struct OverlapHit
{
    uint32_t bodyId;
    uint32_t objectLayer;
};

class LayerMaskFilter final : public JPH::ObjectLayerFilter
{
    uint32_t m_Mask;
public:
    explicit LayerMaskFilter(uint32_t mask) : m_Mask(mask) {}
    bool ShouldCollide(JPH::ObjectLayer inLayer) const override
    {
        return inLayer < kMaxObjectLayers && ((m_Mask & (1u << inLayer)) != 0u);
    }
};

class IgnoreSingleBodyFilter final : public JPH::BodyFilter
{
    JPH::BodyID m_Ignore;
public:
    explicit IgnoreSingleBodyFilter(uint32_t ignoreRaw)
        : m_Ignore(ignoreRaw == JPH::BodyID::cInvalidBodyID ? JPH::BodyID() : JPH::BodyID(ignoreRaw)) {}
    bool ShouldCollide(const JPH::BodyID& inBodyID) const override
    {
        return m_Ignore.IsInvalid() || inBodyID != m_Ignore;
    }
    bool ShouldCollideLocked(const JPH::Body& inBody) const override
    {
        return m_Ignore.IsInvalid() || inBody.GetID() != m_Ignore;
    }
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
            shape = d.dimX == 0.0f
                ? JPH::ShapeRefC(new JPH::SphereShape(d.dimY))
                : JPH::ShapeRefC(new JPH::CapsuleShape(d.dimX, d.dimY));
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

    bool Raycast(float ox, float oy, float oz, float dx, float dy, float dz, float maxDistance,
        uint32_t layerMask, uint32_t ignoreBodyId, QueryHit* outHit) const
    {
        if (!outHit || !Finite(ox) || !Finite(oy) || !Finite(oz) ||
            !Finite(dx) || !Finite(dy) || !Finite(dz) || !Finite(maxDistance) || maxDistance <= 0.0f)
            return false;
        float lenSq = dx * dx + dy * dy + dz * dz;
        if (!Finite(lenSq) || lenSq < 1e-12f) return false;
        float invLen = 1.0f / std::sqrt(lenSq);
        JPH::Vec3 unitDir(dx * invLen, dy * invLen, dz * invLen);
        JPH::RRayCast ray(JPH::RVec3(ox, oy, oz), unitDir * maxDistance);
        JPH::RayCastSettings settings;
        JPH::ClosestHitCollisionCollector<JPH::CastRayCollector> collector;
        JPH::BroadPhaseLayerFilter bpFilter;
        LayerMaskFilter layerFilter(layerMask);
        IgnoreSingleBodyFilter bodyFilter(ignoreBodyId);
        physics.GetNarrowPhaseQuery().CastRay(ray, settings, collector, bpFilter, layerFilter, bodyFilter);
        if (!collector.HadHit()) return false;

        const auto& hit = collector.mHit;
        JPH::BodyLockRead lock(physics.GetBodyLockInterface(), hit.mBodyID);
        if (!lock.Succeeded()) return false;
        JPH::RVec3 point = ray.GetPointOnRay(hit.mFraction);
        JPH::Vec3 normal = lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, point);
        float nLenSq = normal.LengthSq();
        if (nLenSq > 1e-12f) normal /= std::sqrt(nLenSq);
        else normal = -unitDir;

        outHit->bodyId = hit.mBodyID.GetIndexAndSequenceNumber();
        outHit->objectLayer = static_cast<uint32_t>(lock.GetBody().GetObjectLayer());
        outHit->fraction = hit.mFraction;
        outHit->distance = hit.mFraction * maxDistance;
        outHit->pointX = static_cast<float>(point.GetX());
        outHit->pointY = static_cast<float>(point.GetY());
        outHit->pointZ = static_cast<float>(point.GetZ());
        outHit->normalX = normal.GetX();
        outHit->normalY = normal.GetY();
        outHit->normalZ = normal.GetZ();
        return true;
    }

    uint32_t RaycastAll(float ox, float oy, float oz, float dx, float dy, float dz, float maxDistance,
        uint32_t layerMask, uint32_t ignoreBodyId, QueryHit* outHits, uint32_t maxHits) const
    {
        if (!outHits || maxHits == 0 || !Finite(ox) || !Finite(oy) || !Finite(oz) ||
            !Finite(dx) || !Finite(dy) || !Finite(dz) || !Finite(maxDistance) || maxDistance <= 0.0f)
            return 0;
        float lenSq = dx * dx + dy * dy + dz * dz;
        if (!Finite(lenSq) || lenSq < 1e-12f) return 0;
        float invLen = 1.0f / std::sqrt(lenSq);
        JPH::Vec3 unitDir(dx * invLen, dy * invLen, dz * invLen);
        JPH::RRayCast ray(JPH::RVec3(ox, oy, oz), unitDir * maxDistance);
        JPH::RayCastSettings settings;
        JPH::AllHitCollisionCollector<JPH::CastRayCollector> collector;
        JPH::BroadPhaseLayerFilter bpFilter;
        LayerMaskFilter layerFilter(layerMask);
        IgnoreSingleBodyFilter bodyFilter(ignoreBodyId);
        physics.GetNarrowPhaseQuery().CastRay(ray, settings, collector, bpFilter, layerFilter, bodyFilter);
        if (!collector.HadHit()) return 0;

        collector.Sort();
        uint32_t written = 0;
        for (const auto& hit : collector.mHits)
        {
            if (written >= maxHits) break;
            JPH::BodyLockRead lock(physics.GetBodyLockInterface(), hit.mBodyID);
            if (!lock.Succeeded()) continue;
            JPH::RVec3 point = ray.GetPointOnRay(hit.mFraction);
            JPH::Vec3 normal = lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, point);
            float nLenSq = normal.LengthSq();
            if (nLenSq > 1e-12f) normal /= std::sqrt(nLenSq);
            else normal = -unitDir;

            QueryHit& dst = outHits[written++];
            dst.bodyId = hit.mBodyID.GetIndexAndSequenceNumber();
            dst.objectLayer = static_cast<uint32_t>(lock.GetBody().GetObjectLayer());
            dst.fraction = hit.mFraction;
            dst.distance = hit.mFraction * maxDistance;
            dst.pointX = static_cast<float>(point.GetX());
            dst.pointY = static_cast<float>(point.GetY());
            dst.pointZ = static_cast<float>(point.GetZ());
            dst.normalX = normal.GetX();
            dst.normalY = normal.GetY();
            dst.normalZ = normal.GetZ();
        }
        return written;
    }

    bool SweepShape(const JPH::Shape* shape,
        float px, float py, float pz, float rx, float ry, float rz, float rw,
        float dispX, float dispY, float dispZ,
        uint32_t layerMask, uint32_t ignoreBodyId, QueryHit* outHit) const
    {
        if (!shape || !outHit ||
            !Finite(px) || !Finite(py) || !Finite(pz) ||
            !Finite(rx) || !Finite(ry) || !Finite(rz) || !Finite(rw) ||
            !Finite(dispX) || !Finite(dispY) || !Finite(dispZ))
            return false;
        float qLenSq = rx * rx + ry * ry + rz * rz + rw * rw;
        float dLenSq = dispX * dispX + dispY * dispY + dispZ * dispZ;
        if (!Finite(qLenSq) || qLenSq < 1e-12f || !Finite(dLenSq) || dLenSq < 1e-12f)
            return false;

        float qInv = 1.0f / std::sqrt(qLenSq);
        JPH::Quat rot(rx * qInv, ry * qInv, rz * qInv, rw * qInv);
        float dispLen = std::sqrt(dLenSq);
        JPH::Vec3 disp(dispX, dispY, dispZ);

        JPH::RMat44 startTransform = JPH::RMat44::sRotationTranslation(rot, JPH::RVec3(px, py, pz));
        JPH::RShapeCast shapeCast = JPH::RShapeCast::sFromWorldTransform(
            shape, JPH::Vec3::sReplicate(1.0f), startTransform, disp);
        JPH::ShapeCastSettings settings;
        settings.mBackFaceModeTriangles = JPH::EBackFaceMode::IgnoreBackFaces;
        settings.mBackFaceModeConvex = JPH::EBackFaceMode::IgnoreBackFaces;

        JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> collector;
        JPH::BroadPhaseLayerFilter bpFilter;
        LayerMaskFilter layerFilter(layerMask);
        IgnoreSingleBodyFilter bodyFilter(ignoreBodyId);
        physics.GetNarrowPhaseQuery().CastShape(shapeCast, settings, JPH::RVec3::sZero(), collector, bpFilter, layerFilter, bodyFilter);
        if (!collector.HadHit()) return false;

        const auto& hit = collector.mHit;
        JPH::BodyLockRead lock(physics.GetBodyLockInterface(), hit.mBodyID2);
        if (!lock.Succeeded()) return false;

        // Per Jolt CollideShapeResult: -mPenetrationAxis.Normalized() is the outward surface normal on shape 2.
        JPH::Vec3 normal = -hit.mPenetrationAxis;
        float nLenSq = normal.LengthSq();
        if (nLenSq > 1e-12f) normal /= std::sqrt(nLenSq);
        else normal = -(disp / dispLen);

        outHit->bodyId = hit.mBodyID2.GetIndexAndSequenceNumber();
        outHit->objectLayer = static_cast<uint32_t>(lock.GetBody().GetObjectLayer());
        outHit->fraction = hit.mFraction;
        outHit->distance = hit.mFraction * dispLen;
        outHit->pointX = hit.mContactPointOn2.GetX();
        outHit->pointY = hit.mContactPointOn2.GetY();
        outHit->pointZ = hit.mContactPointOn2.GetZ();
        outHit->normalX = normal.GetX();
        outHit->normalY = normal.GetY();
        outHit->normalZ = normal.GetZ();
        return true;
    }

    uint32_t OverlapSphere(float cx, float cy, float cz, float radius,
        uint32_t layerMask, uint32_t ignoreBodyId, OverlapHit* outHits, uint32_t maxHits) const
    {
        if (!outHits || maxHits == 0 || !Finite(cx) || !Finite(cy) || !Finite(cz) || !Finite(radius) || radius <= 0.0f)
            return 0;
        JPH::ShapeRefC sphere = new JPH::SphereShape(radius);
        JPH::RMat44 transform = JPH::RMat44::sTranslation(JPH::RVec3(cx, cy, cz));
        JPH::CollideShapeSettings settings;
        JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
        JPH::BroadPhaseLayerFilter bpFilter;
        LayerMaskFilter layerFilter(layerMask);
        IgnoreSingleBodyFilter bodyFilter(ignoreBodyId);
        physics.GetNarrowPhaseQuery().CollideShape(sphere, JPH::Vec3::sReplicate(1.0f), transform, settings,
            JPH::RVec3::sZero(), collector, bpFilter, layerFilter, bodyFilter);
        if (!collector.HadHit()) return 0;

        std::vector<OverlapHit> unique;
        unique.reserve(collector.mHits.size());
        for (const auto& hit : collector.mHits)
        {
            uint32_t rawId = hit.mBodyID2.GetIndexAndSequenceNumber();
            bool dup = false;
            for (const auto& existing : unique)
                if (existing.bodyId == rawId) { dup = true; break; }
            if (dup) continue;
            JPH::BodyLockRead lock(physics.GetBodyLockInterface(), hit.mBodyID2);
            if (!lock.Succeeded()) continue;
            unique.push_back({rawId, static_cast<uint32_t>(lock.GetBody().GetObjectLayer())});
        }
        std::sort(unique.begin(), unique.end(),
            [](const OverlapHit& a, const OverlapHit& b) { return a.bodyId < b.bodyId; });

        uint32_t count = (std::min)(static_cast<uint32_t>(unique.size()), maxHits);
        for (uint32_t i = 0; i < count; ++i)
            outHits[i] = unique[i];
        return count;
    }
};
}
