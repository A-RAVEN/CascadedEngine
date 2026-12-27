using System;
using System.Numerics;

namespace Cascaded.Math3D;

/// <summary>
/// Scale-free rigid-body pose in the verified 3D space convention:
/// right-handed, +X right, +Y up, camera local forward -Z, 1 unit = 1 meter.
/// </summary>
public readonly record struct RigidPose3D(Vector3 Position, Quaternion Rotation)
{
    public static RigidPose3D Identity => new(Vector3.Zero, Quaternion.Identity);

    public static RigidPose3D FromEulerXyz(Vector3 position, Vector3 eulerRadians)
    {
        Space3D.ValidateFinite(position, nameof(position));
        return new(position, Space3D.EulerXyzToQuaternion(eulerRadians));
    }

    public RigidPose3D Normalized() =>
        new(Space3D.ValidateFinite(Position, nameof(Position)), Space3D.ValidateRotation(Rotation, nameof(Rotation)));

    public Matrix4x4 ToMatrix() => Space3D.CreatePoseMatrix(this);

    public Matrix4x4 ToInverseMatrix() => CameraProjection3D.CreateViewMatrix(this);

    public Vector3 TransformPoint(Vector3 point)
    {
        var valid = Normalized();
        return Vector3.Transform(Space3D.ValidateFinite(point, nameof(point)), valid.Rotation) + valid.Position;
    }

    public Vector3 TransformDirection(Vector3 direction)
    {
        var valid = Normalized();
        return Vector3.Transform(Space3D.ValidateFinite(direction, nameof(direction)), valid.Rotation);
    }
}

/// <summary>
/// Verified 3D math conventions shared by Mesh3D, optional Jolt physics, SceneView camera,
/// transform hierarchy, and viewport picking:
/// - Right-handed coordinate system: +X right, +Y up, camera local forward -Z, 1 unit = 1 meter.
/// - Row-vector matrices (System.Numerics.Matrix4x4): points use Vector3.Transform, directions use Vector3.TransformNormal.
/// - Model TRS order: Scale * Rx(rx) * Ry(ry) * Rz(rz) * Translation (Euler angles in radians).
/// - Camera view matrix is the inverse of the scale-free rigid pose.
/// - Projection maps camera -near to NDC z=0 and -far to NDC z=1, vertical FOV in degrees.
/// - Generated shader upload boundaries transpose CPU row-vector matrices once into column-vector Slang mul(M, v).
/// </summary>
public static class Space3D
{
    public static readonly Vector3 Right = Vector3.UnitX;
    public static readonly Vector3 Up = Vector3.UnitY;
    public static readonly Vector3 CameraForward = -Vector3.UnitZ;
    public const float MetersPerUnit = 1f;
    private const float MinQuaternionLengthSquared = 1e-12f;
    private const double GimbalLockCosThreshold = 1e-6;

    public static bool IsFinite(Vector3 value) =>
        float.IsFinite(value.X) && float.IsFinite(value.Y) && float.IsFinite(value.Z);

    public static bool IsFinite(Quaternion value) =>
        float.IsFinite(value.X) && float.IsFinite(value.Y) && float.IsFinite(value.Z) && float.IsFinite(value.W);

    public static Vector3 ValidateFinite(Vector3 value, string paramName)
    {
        if (!IsFinite(value))
            throw new ArgumentException($"Non-finite Vector3 value: {value}", paramName);
        return value;
    }

    public static Quaternion ValidateRotation(Quaternion rotation, string paramName)
    {
        if (!IsFinite(rotation))
            throw new ArgumentException($"Non-finite Quaternion value: {rotation}", paramName);
        float lenSq = rotation.LengthSquared();
        if (!float.IsFinite(lenSq) || lenSq < MinQuaternionLengthSquared)
            throw new ArgumentException($"Degenerate zero-length Quaternion: {rotation}", paramName);
        return Quaternion.Normalize(rotation);
    }

    /// <summary>
    /// Row-vector rotation matrix: Rx(rx) * Ry(ry) * Rz(rz), angles in radians.
    /// </summary>
    public static Matrix4x4 CreateRotationMatrix(Vector3 eulerRadians)
    {
        ValidateFinite(eulerRadians, nameof(eulerRadians));
        return Matrix4x4.CreateRotationX(eulerRadians.X)
             * Matrix4x4.CreateRotationY(eulerRadians.Y)
             * Matrix4x4.CreateRotationZ(eulerRadians.Z);
    }

    /// <summary>
    /// Scale-free rigid pose matrix: Rx(rx) * Ry(ry) * Rz(rz) * T(position).
    /// </summary>
    public static Matrix4x4 CreatePoseMatrix(Vector3 position, Vector3 eulerRadians)
    {
        ValidateFinite(position, nameof(position));
        return CreateRotationMatrix(eulerRadians) * Matrix4x4.CreateTranslation(position);
    }

    /// <summary>
    /// Scale-free rigid pose matrix from quaternion pose: R(q) * T(position).
    /// </summary>
    public static Matrix4x4 CreatePoseMatrix(RigidPose3D pose)
    {
        var pos = ValidateFinite(pose.Position, nameof(pose));
        var rot = ValidateRotation(pose.Rotation, nameof(pose));
        return Matrix4x4.CreateFromQuaternion(rot) * Matrix4x4.CreateTranslation(pos);
    }

    /// <summary>
    /// Full model matrix in row-vector convention: S(scale) * Rx(rx) * Ry(ry) * Rz(rz) * T(position).
    /// </summary>
    public static Matrix4x4 CreateModelMatrix(Vector3 position, Vector3 eulerRadians, Vector3 scale)
    {
        ValidateFinite(scale, nameof(scale));
        return Matrix4x4.CreateScale(scale) * CreatePoseMatrix(position, eulerRadians);
    }

    /// <summary>
    /// Full model matrix combining scale with a rigid pose: S(scale) * R(q) * T(position).
    /// </summary>
    public static Matrix4x4 CreateModelMatrix(RigidPose3D pose, Vector3 scale)
    {
        ValidateFinite(scale, nameof(scale));
        return Matrix4x4.CreateScale(scale) * CreatePoseMatrix(pose);
    }

    /// <summary>
    /// Converts XYZ intrinsic/row-vector Euler angles (Rx * Ry * Rz) to an equivalent unit quaternion.
    /// Because System.Numerics applies q1 then q2 via (q2 * q1), Rx * Ry * Rz maps to qz * qy * qx.
    /// </summary>
    public static Quaternion EulerXyzToQuaternion(Vector3 eulerRadians)
    {
        ValidateFinite(eulerRadians, nameof(eulerRadians));
        var qx = Quaternion.CreateFromAxisAngle(Vector3.UnitX, eulerRadians.X);
        var qy = Quaternion.CreateFromAxisAngle(Vector3.UnitY, eulerRadians.Y);
        var qz = Quaternion.CreateFromAxisAngle(Vector3.UnitZ, eulerRadians.Z);
        return Quaternion.Normalize(qz * qy * qx);
    }

    /// <summary>
    /// Extracts row-vector XYZ Euler angles (Rx * Ry * Rz) from a valid quaternion.
    /// Both q and -q produce identical rotation matrices and identical extracted angles.
    /// At gimbal lock (|sin(ry)| >= 1 - 1e-6), canonical gauge fixes rz = 0.
    /// </summary>
    public static Vector3 QuaternionToEulerXyz(Quaternion rotation)
    {
        var q = ValidateRotation(rotation, nameof(rotation));
        double qx = q.X, qy = q.Y, qz = q.Z, qw = q.W;
        double invLen = 1.0 / Math.Sqrt(qx * qx + qy * qy + qz * qz + qw * qw);
        qx *= invLen; qy *= invLen; qz *= invLen; qw *= invLen;

        // Row-vector rotation matrix entries matching System.Numerics.Matrix4x4.CreateFromQuaternion(q):
        // M11 = cb*cc, M12 = cb*sc, M13 = -sb
        // M21 = -ca*sc + sa*sb*cc, M22 = ca*cc + sa*sb*sc, M23 = sa*cb
        // M33 = ca*cb
        double xx = qx * qx, yy = qy * qy, zz = qz * qz;
        double xy = qx * qy, xz = qx * qz, yz = qy * qz;
        double wx = qw * qx, wy = qw * qy, wz = qw * qz;

        double m11 = 1.0 - 2.0 * (yy + zz);
        double m12 = 2.0 * (xy + wz);
        double m13 = 2.0 * (xz - wy);
        double m21 = 2.0 * (xy - wz);
        double m22 = 1.0 - 2.0 * (xx + zz);
        double m23 = 2.0 * (yz + wx);
        double m33 = 1.0 - 2.0 * (xx + yy);

        double sinY = -m13;
        double cosY = Math.Sqrt(m11 * m11 + m12 * m12);
        double y = Math.Atan2(sinY, cosY);
        double x;
        double z;
        if (cosY > GimbalLockCosThreshold)
        {
            x = Math.Atan2(m23, m33);
            z = Math.Atan2(m12, m11);
        }
        else
        {
            z = 0.0;
            x = sinY > 0.0 ? Math.Atan2(m21, m22) : Math.Atan2(-m21, m22);
        }
        return new Vector3((float)x, (float)y, (float)z);
    }

    /// <summary>
    /// Atomically validates and writes a rigid pose back into Euler position/rotation fields,
    /// leaving target fields completely unmodified if the pose is invalid (NaN/Inf/zero quaternion).
    /// </summary>
    public static void ApplyRigidPose(RigidPose3D pose, ref Vector3 position, ref Vector3 eulerRadians)
    {
        var validPos = ValidateFinite(pose.Position, nameof(pose));
        var validEuler = QuaternionToEulerXyz(pose.Rotation);
        position = validPos;
        eulerRadians = validEuler;
    }

    public static Vector3 TransformPoint(Vector3 point, Matrix4x4 matrix) =>
        Vector3.Transform(ValidateFinite(point, nameof(point)), matrix);

    public static Vector3 TransformDirection(Vector3 direction, Matrix4x4 matrix) =>
        Vector3.TransformNormal(ValidateFinite(direction, nameof(direction)), matrix);
}

/// <summary>
/// Verified camera view and right-handed [0, 1] perspective projection helpers.
/// </summary>
public static class CameraProjection3D
{
    public static Matrix4x4 CreateViewMatrix(Vector3 position, Vector3 eulerRadians)
    {
        var pose = Space3D.CreatePoseMatrix(position, eulerRadians);
        if (!Matrix4x4.Invert(pose, out var view))
            throw new InvalidOperationException("Camera pose matrix is not invertible.");
        return view;
    }

    public static Matrix4x4 CreateViewMatrix(RigidPose3D pose)
    {
        var m = Space3D.CreatePoseMatrix(pose);
        if (!Matrix4x4.Invert(m, out var view))
            throw new InvalidOperationException("Camera pose matrix is not invertible.");
        return view;
    }

    public static Matrix4x4 CreatePerspective(float verticalFovDegrees, float aspect, float nearClip, float farClip)
    {
        if (!float.IsFinite(verticalFovDegrees) || verticalFovDegrees <= 0f || verticalFovDegrees >= 180f)
            throw new ArgumentOutOfRangeException(nameof(verticalFovDegrees), verticalFovDegrees, "FOV must be in (0, 180) degrees.");
        if (!float.IsFinite(aspect) || aspect <= 0f)
            throw new ArgumentOutOfRangeException(nameof(aspect), aspect, "Aspect ratio must be positive and finite.");
        if (!float.IsFinite(nearClip) || nearClip <= 0f)
            throw new ArgumentOutOfRangeException(nameof(nearClip), nearClip, "Near clip must be positive and finite.");
        if (!float.IsFinite(farClip) || farClip <= nearClip)
            throw new ArgumentOutOfRangeException(nameof(farClip), farClip, "Far clip must exceed near clip and be finite.");
        return Matrix4x4.CreatePerspectiveFieldOfView(verticalFovDegrees * (MathF.PI / 180f), aspect, nearClip, farClip);
    }

    public static Matrix4x4 CreateViewProjection(Matrix4x4 view, float verticalFovDegrees,
        uint width, uint height, float nearClip, float farClip)
    {
        if (width == 0 || height == 0)
            throw new ArgumentOutOfRangeException(width == 0 ? nameof(width) : nameof(height), "Viewport dimensions must be positive.");
        return view * CreatePerspective(verticalFovDegrees, (float)width / height, nearClip, farClip);
    }
}
