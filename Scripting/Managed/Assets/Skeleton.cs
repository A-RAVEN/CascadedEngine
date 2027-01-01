using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.Numerics;
using System.Text;
using Scripting.Generated.Bindings.ResourceManagement;

namespace Scripting.Managed.Assets
{
    /// <summary>
    /// 骨骼层级与逆绑定姿态资产（ANIM-01 CASK v1）：
    /// - 拓扑有序（对所有关节 i 满足 ParentIndices[i] &lt; i，根关节为 -1），支持无递归单趟 FK；
    /// - InverseBindMatrices 按行向量约定（与 SceneTransformMath.cs Local * ParentWorld 一致）存储，
    ///   使 v_skinned = v_local * InverseBindMatrices[j] * worldM[j] 精确成立。
    /// </summary>
    public sealed class Skeleton : ResourceBase
    {
        public const int FormatVersion = 1;
        public static readonly byte[] Magic = { (byte)'C', (byte)'A', (byte)'S', (byte)'K' };
        public const int HeaderSize = 12; // 4B magic + 4B version + 4B jointCount

        public int JointCount => JointNames?.Length ?? 0;
        public int[] ParentIndices { get; set; } = Array.Empty<int>();
        public string[] JointNames { get; set; } = Array.Empty<string>();
        public Vector3[] BindLocalTranslations { get; set; } = Array.Empty<Vector3>();
        public Quaternion[] BindLocalRotations { get; set; } = Array.Empty<Quaternion>();
        public Vector3[] BindLocalScales { get; set; } = Array.Empty<Vector3>();
        public Matrix4x4[] InverseBindMatrices { get; set; } = Array.Empty<Matrix4x4>();

        private Dictionary<string, int> m_jointLookup;
        private string[] m_jointLookupSource;

        public int FindJointIndex(string jointName)
        {
            if (string.IsNullOrEmpty(jointName) || JointNames == null || JointNames.Length == 0)
                return -1;
            var map = m_jointLookup;
            if (map == null || !ReferenceEquals(m_jointLookupSource, JointNames))
            {
                map = new Dictionary<string, int>(JointNames.Length, StringComparer.Ordinal);
                for (int i = 0; i < JointNames.Length; ++i)
                {
                    if (!string.IsNullOrEmpty(JointNames[i]) && !map.ContainsKey(JointNames[i]))
                        map[JointNames[i]] = i;
                }
                m_jointLookup = map;
                m_jointLookupSource = JointNames;
            }
            return map.TryGetValue(jointName, out int index) ? index : -1;
        }

        public void InvalidateLookupCache()
        {
            m_jointLookup = null;
            m_jointLookupSource = null;
        }

        public void Validate(string sourcePath = "Skeleton")
        {
            int n = JointNames?.Length ?? 0;
            if (ParentIndices == null || ParentIndices.Length != n ||
                BindLocalTranslations == null || BindLocalTranslations.Length != n ||
                BindLocalRotations == null || BindLocalRotations.Length != n ||
                BindLocalScales == null || BindLocalScales.Length != n ||
                InverseBindMatrices == null || InverseBindMatrices.Length != n)
            {
                throw new AssetFormatException(sourcePath, $"骨骼数组长度不一致（JointCount={n}）");
            }
            for (int i = 0; i < n; ++i)
            {
                int p = ParentIndices[i];
                if (p < -1 || p >= i)
                {
                    throw new AssetFormatException(sourcePath,
                        $"关节[{i}] '{JointNames[i]}' 的父索引 {p} 违反拓扑序约束（要求 -1 <= parent < {i}）");
                }
                if (!IsFinite(BindLocalTranslations[i]) || !IsFinite(BindLocalRotations[i]) ||
                    !IsFinite(BindLocalScales[i]) || !IsFinite(InverseBindMatrices[i]))
                {
                    throw new AssetFormatException(sourcePath,
                        $"关节[{i}] '{JointNames[i]}' 包含非有限变换数值");
                }
            }
        }

        public override byte[] Serialize()
        {
            Validate();
            int n = JointCount;
            var nameBytes = new byte[n][];
            int namesTotal = 0;
            for (int i = 0; i < n; ++i)
            {
                nameBytes[i] = Encoding.UTF8.GetBytes(JointNames[i] ?? string.Empty);
                namesTotal += 4 + nameBytes[i].Length;
            }

            // Header(12) + Parents(4*n) + Names(namesTotal) + T(12*n) + R(16*n) + S(12*n) + IBM(64*n)
            int totalBytes = HeaderSize + n * (4 + 12 + 16 + 12 + 64) + namesTotal;
            byte[] buf = new byte[totalBytes];
            Span<byte> span = buf;
            Magic.CopyTo(buf, 0);
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(4), (uint)FormatVersion);
            BinaryPrimitives.WriteInt32LittleEndian(span.Slice(8), n);
            int offset = HeaderSize;

            for (int i = 0; i < n; ++i)
            {
                BinaryPrimitives.WriteInt32LittleEndian(span.Slice(offset), ParentIndices[i]);
                offset += 4;
            }
            for (int i = 0; i < n; ++i)
            {
                byte[] nb = nameBytes[i];
                BinaryPrimitives.WriteInt32LittleEndian(span.Slice(offset), nb.Length);
                offset += 4;
                nb.CopyTo(buf, offset);
                offset += nb.Length;
            }
            for (int i = 0; i < n; ++i)
            {
                WriteVector3(span, ref offset, BindLocalTranslations[i]);
            }
            for (int i = 0; i < n; ++i)
            {
                WriteQuaternion(span, ref offset, BindLocalRotations[i]);
            }
            for (int i = 0; i < n; ++i)
            {
                WriteVector3(span, ref offset, BindLocalScales[i]);
            }
            for (int i = 0; i < n; ++i)
            {
                WriteMatrix4x4(span, ref offset, InverseBindMatrices[i]);
            }
            return buf;
        }

        public static Skeleton Parse(byte[] bytes, string sourcePath)
        {
            if (bytes == null || bytes.Length < HeaderSize)
                throw new AssetFormatException(sourcePath, $"骨骼文件过短（{bytes?.Length ?? 0} 字节），不足头部 {HeaderSize} 字节");
            for (int i = 0; i < Magic.Length; ++i)
            {
                if (bytes[i] != Magic[i])
                    throw new AssetFormatException(sourcePath, "魔数不是 CASK（骨骼文件头不符）");
            }
            ReadOnlySpan<byte> span = bytes;
            uint version = BinaryPrimitives.ReadUInt32LittleEndian(span.Slice(4));
            if (version != FormatVersion)
                throw new AssetFormatException(sourcePath, $"不支持的 CASK 版本 {version}（仅支持 {FormatVersion}）");
            int n = BinaryPrimitives.ReadInt32LittleEndian(span.Slice(8));
            if (n < 0 || n > 65536)
                throw new AssetFormatException(sourcePath, $"骨骼关节数非法：{n}");

            int offset = HeaderSize;
            int minFixed = n * (4 + 4 + 12 + 16 + 12 + 64);
            if (bytes.Length - offset < minFixed)
                throw new AssetFormatException(sourcePath, $"骨骼文件截断：关节数 {n} 至少需要 {HeaderSize + minFixed} 字节");

            var parents = new int[n];
            for (int i = 0; i < n; ++i)
            {
                parents[i] = BinaryPrimitives.ReadInt32LittleEndian(span.Slice(offset));
                offset += 4;
            }
            var names = new string[n];
            for (int i = 0; i < n; ++i)
            {
                if (bytes.Length - offset < 4)
                    throw new AssetFormatException(sourcePath, $"关节[{i}]名称长度截断");
                int len = BinaryPrimitives.ReadInt32LittleEndian(span.Slice(offset));
                offset += 4;
                if (len < 0 || len > bytes.Length - offset)
                    throw new AssetFormatException(sourcePath, $"关节[{i}]名称长度非法：{len}");
                names[i] = Encoding.UTF8.GetString(span.Slice(offset, len));
                offset += len;
            }

            long remainingExpected = (long)n * (12 + 16 + 12 + 64);
            if (bytes.Length - offset != remainingExpected)
                throw new AssetFormatException(sourcePath, $"骨骼文件尾部长度不符：剩余 {bytes.Length - offset} 字节，期望 {remainingExpected} 字节");

            var translations = new Vector3[n];
            for (int i = 0; i < n; ++i) translations[i] = ReadVector3(span, ref offset);
            var rotations = new Quaternion[n];
            for (int i = 0; i < n; ++i) rotations[i] = ReadQuaternion(span, ref offset);
            var scales = new Vector3[n];
            for (int i = 0; i < n; ++i) scales[i] = ReadVector3(span, ref offset);
            var ibms = new Matrix4x4[n];
            for (int i = 0; i < n; ++i) ibms[i] = ReadMatrix4x4(span, ref offset);

            var skel = new Skeleton
            {
                ParentIndices = parents,
                JointNames = names,
                BindLocalTranslations = translations,
                BindLocalRotations = rotations,
                BindLocalScales = scales,
                InverseBindMatrices = ibms,
            };
            skel.Validate(sourcePath);
            return skel;
        }

        private static bool IsFinite(Vector3 v) => float.IsFinite(v.X) && float.IsFinite(v.Y) && float.IsFinite(v.Z);
        private static bool IsFinite(Quaternion q) => float.IsFinite(q.X) && float.IsFinite(q.Y) && float.IsFinite(q.Z) && float.IsFinite(q.W);
        private static bool IsFinite(Matrix4x4 m) =>
            float.IsFinite(m.M11) && float.IsFinite(m.M12) && float.IsFinite(m.M13) && float.IsFinite(m.M14) &&
            float.IsFinite(m.M21) && float.IsFinite(m.M22) && float.IsFinite(m.M23) && float.IsFinite(m.M24) &&
            float.IsFinite(m.M31) && float.IsFinite(m.M32) && float.IsFinite(m.M33) && float.IsFinite(m.M34) &&
            float.IsFinite(m.M41) && float.IsFinite(m.M42) && float.IsFinite(m.M43) && float.IsFinite(m.M44);

        private static void WriteVector3(Span<byte> dst, ref int offset, Vector3 v)
        {
            BinaryPrimitives.WriteSingleLittleEndian(dst.Slice(offset), v.X); offset += 4;
            BinaryPrimitives.WriteSingleLittleEndian(dst.Slice(offset), v.Y); offset += 4;
            BinaryPrimitives.WriteSingleLittleEndian(dst.Slice(offset), v.Z); offset += 4;
        }

        private static Vector3 ReadVector3(ReadOnlySpan<byte> src, ref int offset)
        {
            float x = BinaryPrimitives.ReadSingleLittleEndian(src.Slice(offset)); offset += 4;
            float y = BinaryPrimitives.ReadSingleLittleEndian(src.Slice(offset)); offset += 4;
            float z = BinaryPrimitives.ReadSingleLittleEndian(src.Slice(offset)); offset += 4;
            return new Vector3(x, y, z);
        }

        private static void WriteQuaternion(Span<byte> dst, ref int offset, Quaternion q)
        {
            BinaryPrimitives.WriteSingleLittleEndian(dst.Slice(offset), q.X); offset += 4;
            BinaryPrimitives.WriteSingleLittleEndian(dst.Slice(offset), q.Y); offset += 4;
            BinaryPrimitives.WriteSingleLittleEndian(dst.Slice(offset), q.Z); offset += 4;
            BinaryPrimitives.WriteSingleLittleEndian(dst.Slice(offset), q.W); offset += 4;
        }

        private static Quaternion ReadQuaternion(ReadOnlySpan<byte> src, ref int offset)
        {
            float x = BinaryPrimitives.ReadSingleLittleEndian(src.Slice(offset)); offset += 4;
            float y = BinaryPrimitives.ReadSingleLittleEndian(src.Slice(offset)); offset += 4;
            float z = BinaryPrimitives.ReadSingleLittleEndian(src.Slice(offset)); offset += 4;
            float w = BinaryPrimitives.ReadSingleLittleEndian(src.Slice(offset)); offset += 4;
            return new Quaternion(x, y, z, w);
        }

        private static void WriteMatrix4x4(Span<byte> dst, ref int offset, Matrix4x4 m)
        {
            BinaryPrimitives.WriteSingleLittleEndian(dst.Slice(offset), m.M11); offset += 4;
            BinaryPrimitives.WriteSingleLittleEndian(dst.Slice(offset), m.M12); offset += 4;
            BinaryPrimitives.WriteSingleLittleEndian(dst.Slice(offset), m.M13); offset += 4;
            BinaryPrimitives.WriteSingleLittleEndian(dst.Slice(offset), m.M14); offset += 4;
            BinaryPrimitives.WriteSingleLittleEndian(dst.Slice(offset), m.M21); offset += 4;
            BinaryPrimitives.WriteSingleLittleEndian(dst.Slice(offset), m.M22); offset += 4;
            BinaryPrimitives.WriteSingleLittleEndian(dst.Slice(offset), m.M23); offset += 4;
            BinaryPrimitives.WriteSingleLittleEndian(dst.Slice(offset), m.M24); offset += 4;
            BinaryPrimitives.WriteSingleLittleEndian(dst.Slice(offset), m.M31); offset += 4;
            BinaryPrimitives.WriteSingleLittleEndian(dst.Slice(offset), m.M32); offset += 4;
            BinaryPrimitives.WriteSingleLittleEndian(dst.Slice(offset), m.M33); offset += 4;
            BinaryPrimitives.WriteSingleLittleEndian(dst.Slice(offset), m.M34); offset += 4;
            BinaryPrimitives.WriteSingleLittleEndian(dst.Slice(offset), m.M41); offset += 4;
            BinaryPrimitives.WriteSingleLittleEndian(dst.Slice(offset), m.M42); offset += 4;
            BinaryPrimitives.WriteSingleLittleEndian(dst.Slice(offset), m.M43); offset += 4;
            BinaryPrimitives.WriteSingleLittleEndian(dst.Slice(offset), m.M44); offset += 4;
        }

        private static Matrix4x4 ReadMatrix4x4(ReadOnlySpan<byte> src, ref int offset)
        {
            float m11 = BinaryPrimitives.ReadSingleLittleEndian(src.Slice(offset)); offset += 4;
            float m12 = BinaryPrimitives.ReadSingleLittleEndian(src.Slice(offset)); offset += 4;
            float m13 = BinaryPrimitives.ReadSingleLittleEndian(src.Slice(offset)); offset += 4;
            float m14 = BinaryPrimitives.ReadSingleLittleEndian(src.Slice(offset)); offset += 4;
            float m21 = BinaryPrimitives.ReadSingleLittleEndian(src.Slice(offset)); offset += 4;
            float m22 = BinaryPrimitives.ReadSingleLittleEndian(src.Slice(offset)); offset += 4;
            float m23 = BinaryPrimitives.ReadSingleLittleEndian(src.Slice(offset)); offset += 4;
            float m24 = BinaryPrimitives.ReadSingleLittleEndian(src.Slice(offset)); offset += 4;
            float m31 = BinaryPrimitives.ReadSingleLittleEndian(src.Slice(offset)); offset += 4;
            float m32 = BinaryPrimitives.ReadSingleLittleEndian(src.Slice(offset)); offset += 4;
            float m33 = BinaryPrimitives.ReadSingleLittleEndian(src.Slice(offset)); offset += 4;
            float m34 = BinaryPrimitives.ReadSingleLittleEndian(src.Slice(offset)); offset += 4;
            float m41 = BinaryPrimitives.ReadSingleLittleEndian(src.Slice(offset)); offset += 4;
            float m42 = BinaryPrimitives.ReadSingleLittleEndian(src.Slice(offset)); offset += 4;
            float m43 = BinaryPrimitives.ReadSingleLittleEndian(src.Slice(offset)); offset += 4;
            float m44 = BinaryPrimitives.ReadSingleLittleEndian(src.Slice(offset)); offset += 4;
            return new Matrix4x4(m11, m12, m13, m14, m21, m22, m23, m24, m31, m32, m33, m34, m41, m42, m43, m44);
        }
    }

    public sealed class SkeletonFactory : AssetFactoryBase
    {
        public const string TypeName = "Skeleton";
        public override string GetResourceType() => TypeName;
        public override ResourceBase Create()
        {
            var skeleton = new Skeleton();
            Enqueue(skeleton);
            return skeleton;
        }
    }
}
