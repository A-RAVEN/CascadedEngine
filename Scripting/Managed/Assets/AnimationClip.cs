using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.IO;
using System.Numerics;
using System.Text;
using Scripting.Generated.Bindings.ResourceManagement;

namespace Scripting.Managed.Assets
{
    public enum AnimationInterpolation : byte
    {
        Step = 0,
        Linear = 1,
        CubicSpline = 2,
    }

    public readonly record struct AnimationEvent(float Time, string Name);

    /// <summary>
    /// 单个关节的 SoA 动画轨道（CAAN v1）：
    /// - Step / Linear：Values 长度等于 Times 长度；
    /// - CubicSpline：按 glTF 2.0 规范每关键帧紧凑存 (inTangent, value, outTangent) 三元组，
    ///   Values 长度等于 3 * Times.Length。
    /// </summary>
    public sealed class AnimationJointTrack
    {
        public string JointName { get; set; } = string.Empty;
        public int JointIndex { get; set; } = -1;

        public AnimationInterpolation TranslationInterpolation { get; set; } = AnimationInterpolation.Linear;
        public float[] TranslationTimes { get; set; } = Array.Empty<float>();
        public Vector3[] TranslationValues { get; set; } = Array.Empty<Vector3>();

        public AnimationInterpolation RotationInterpolation { get; set; } = AnimationInterpolation.Linear;
        public float[] RotationTimes { get; set; } = Array.Empty<float>();
        public Quaternion[] RotationValues { get; set; } = Array.Empty<Quaternion>();

        public AnimationInterpolation ScaleInterpolation { get; set; } = AnimationInterpolation.Linear;
        public float[] ScaleTimes { get; set; } = Array.Empty<float>();
        public Vector3[] ScaleValues { get; set; } = Array.Empty<Vector3>();
    }

    /// <summary>
    /// 骨骼动画剪辑资产（ANIM-01 CAAN v1）。
    /// </summary>
    public sealed class AnimationClip : ResourceBase
    {
        public const int FormatVersion = 1;
        public static readonly byte[] Magic = { (byte)'C', (byte)'A', (byte)'A', (byte)'N' };
        public const int HeaderMinSize = 21;

        public float Duration { get; set; }
        public bool DefaultLoop { get; set; } = true;
        public string TargetSkeletonGuid { get; set; } = string.Empty;
        public AnimationJointTrack[] Tracks { get; set; } = Array.Empty<AnimationJointTrack>();
        public AnimationEvent[] Events { get; set; } = Array.Empty<AnimationEvent>();

        public void Validate(string sourcePath = "AnimationClip")
        {
            if (!float.IsFinite(Duration) || Duration < 0f)
                throw new AssetFormatException(sourcePath, $"动画时长非法：{Duration}");
            if (!string.IsNullOrEmpty(TargetSkeletonGuid) && !AssetMeta.TryNormalizeGuid(TargetSkeletonGuid, out _))
                throw new AssetFormatException(sourcePath, $"TargetSkeletonGuid 非法：{TargetSkeletonGuid}");
            if (Tracks == null)
                throw new AssetFormatException(sourcePath, "Tracks 不能为空");
            for (int i = 0; i < Tracks.Length; ++i)
            {
                var tr = Tracks[i] ?? throw new AssetFormatException(sourcePath, $"Tracks[{i}] 为空");
                ValidateChannel(tr.TranslationTimes, tr.TranslationValues, tr.TranslationInterpolation, sourcePath, $"Tracks[{i}].Translation");
                ValidateChannel(tr.RotationTimes, tr.RotationValues, tr.RotationInterpolation, sourcePath, $"Tracks[{i}].Rotation");
                ValidateChannel(tr.ScaleTimes, tr.ScaleValues, tr.ScaleInterpolation, sourcePath, $"Tracks[{i}].Scale");
            }
            if (Events != null)
            {
                for (int i = 0; i < Events.Length; ++i)
                {
                    if (!float.IsFinite(Events[i].Time) || Events[i].Time < 0f)
                        throw new AssetFormatException(sourcePath, $"Events[{i}].Time 非法：{Events[i].Time}");
                }
            }
        }

        private static void ValidateChannel<T>(float[] times, T[] values, AnimationInterpolation interp, string sourcePath, string label)
        {
            if (!Enum.IsDefined(interp))
                throw new AssetFormatException(sourcePath, $"{label} 插值模式非法：{(byte)interp}");
            int tLen = times?.Length ?? 0;
            int vLen = values?.Length ?? 0;
            int expected = interp == AnimationInterpolation.CubicSpline ? tLen * 3 : tLen;
            if (vLen != expected)
                throw new AssetFormatException(sourcePath, $"{label} 值数组长度 {vLen} 与关键帧数 {tLen}（模式 {interp} 期望 {expected}）不符");
            for (int i = 0; i < tLen; ++i)
            {
                if (!float.IsFinite(times[i]))
                    throw new AssetFormatException(sourcePath, $"{label}.Times[{i}] 非有限数");
                if (i > 0 && times[i] < times[i - 1])
                    throw new AssetFormatException(sourcePath, $"{label}.Times 非单调递增（[{i - 1}]={times[i - 1]} > [{i}]={times[i]}）");
            }
            if (values is Vector3[] vecs)
            {
                for (int i = 0; i < vecs.Length; ++i)
                    if (!float.IsFinite(vecs[i].X) || !float.IsFinite(vecs[i].Y) || !float.IsFinite(vecs[i].Z))
                        throw new AssetFormatException(sourcePath, $"{label}.Values[{i}] 包含非有限值");
            }
            else if (values is Quaternion[] quats)
            {
                for (int i = 0; i < quats.Length; ++i)
                    if (!float.IsFinite(quats[i].X) || !float.IsFinite(quats[i].Y) || !float.IsFinite(quats[i].Z) || !float.IsFinite(quats[i].W))
                        throw new AssetFormatException(sourcePath, $"{label}.Values[{i}] 包含非有限值");
            }
        }

        public override byte[] Serialize()
        {
            Validate();
            using var ms = new MemoryStream();
            using var bw = new BinaryWriter(ms, Encoding.UTF8, leaveOpen: true);
            bw.Write(Magic);
            bw.Write((uint)FormatVersion);
            bw.Write(Duration);
            bw.Write((byte)(DefaultLoop ? 1 : 0));
            WriteString(bw, TargetSkeletonGuid ?? string.Empty);

            var tracks = Tracks ?? Array.Empty<AnimationJointTrack>();
            bw.Write(tracks.Length);
            foreach (var tr in tracks)
            {
                WriteString(bw, tr.JointName ?? string.Empty);
                bw.Write(tr.JointIndex);
                WriteVec3Channel(bw, tr.TranslationInterpolation, tr.TranslationTimes, tr.TranslationValues);
                WriteQuatChannel(bw, tr.RotationInterpolation, tr.RotationTimes, tr.RotationValues);
                WriteVec3Channel(bw, tr.ScaleInterpolation, tr.ScaleTimes, tr.ScaleValues);
            }

            var events = Events ?? Array.Empty<AnimationEvent>();
            bw.Write(events.Length);
            foreach (var ev in events)
            {
                bw.Write(ev.Time);
                WriteString(bw, ev.Name ?? string.Empty);
            }
            bw.Flush();
            return ms.ToArray();
        }

        public static AnimationClip Parse(byte[] bytes, string sourcePath)
        {
            if (bytes == null || bytes.Length < HeaderMinSize)
                throw new AssetFormatException(sourcePath, $"动画文件过短（{bytes?.Length ?? 0} 字节）");
            for (int i = 0; i < Magic.Length; ++i)
                if (bytes[i] != Magic[i])
                    throw new AssetFormatException(sourcePath, "魔数不是 CAAN（动画文件头不符）");

            ReadOnlySpan<byte> span = bytes;
            int offset = 4;
            uint version = ReadUInt32(span, ref offset, sourcePath);
            if (version != FormatVersion)
                throw new AssetFormatException(sourcePath, $"不支持的 CAAN 版本 {version}（仅支持 {FormatVersion}）");

            float duration = ReadSingle(span, ref offset, sourcePath);
            byte loopByte = ReadByte(span, ref offset, sourcePath);
            string targetSkelGuid = ReadString(span, ref offset, sourcePath);
            int trackCount = ReadInt32(span, ref offset, sourcePath);
            if (trackCount < 0 || trackCount > 65536)
                throw new AssetFormatException(sourcePath, $"动画轨道数非法：{trackCount}");

            var tracks = new AnimationJointTrack[trackCount];
            for (int i = 0; i < trackCount; ++i)
            {
                string jointName = ReadString(span, ref offset, sourcePath);
                int jointIndex = ReadInt32(span, ref offset, sourcePath);
                var (tInterp, tTimes, tVals) = ReadVec3Channel(span, ref offset, sourcePath);
                var (rInterp, rTimes, rVals) = ReadQuatChannel(span, ref offset, sourcePath);
                var (sInterp, sTimes, sVals) = ReadVec3Channel(span, ref offset, sourcePath);
                tracks[i] = new AnimationJointTrack
                {
                    JointName = jointName,
                    JointIndex = jointIndex,
                    TranslationInterpolation = tInterp,
                    TranslationTimes = tTimes,
                    TranslationValues = tVals,
                    RotationInterpolation = rInterp,
                    RotationTimes = rTimes,
                    RotationValues = rVals,
                    ScaleInterpolation = sInterp,
                    ScaleTimes = sTimes,
                    ScaleValues = sVals,
                };
            }

            int eventCount = ReadInt32(span, ref offset, sourcePath);
            if (eventCount < 0 || eventCount > 65536)
                throw new AssetFormatException(sourcePath, $"动画事件数非法：{eventCount}");
            var events = new AnimationEvent[eventCount];
            for (int i = 0; i < eventCount; ++i)
            {
                float t = ReadSingle(span, ref offset, sourcePath);
                string name = ReadString(span, ref offset, sourcePath);
                events[i] = new AnimationEvent(t, name);
            }

            if (offset != bytes.Length)
                throw new AssetFormatException(sourcePath, $"动画文件含多余尾部字节（已读 {offset}，总长 {bytes.Length}）");

            var clip = new AnimationClip
            {
                Duration = duration,
                DefaultLoop = loopByte != 0,
                TargetSkeletonGuid = targetSkelGuid,
                Tracks = tracks,
                Events = events,
            };
            clip.Validate(sourcePath);
            return clip;
        }

        private static void WriteString(BinaryWriter bw, string value)
        {
            byte[] utf8 = Encoding.UTF8.GetBytes(value ?? string.Empty);
            bw.Write(utf8.Length);
            bw.Write(utf8);
        }

        private static void WriteVec3Channel(BinaryWriter bw, AnimationInterpolation interp, float[] times, Vector3[] values)
        {
            times ??= Array.Empty<float>();
            values ??= Array.Empty<Vector3>();
            bw.Write((byte)interp);
            bw.Write(times.Length);
            for (int i = 0; i < times.Length; ++i) bw.Write(times[i]);
            bw.Write(values.Length);
            for (int i = 0; i < values.Length; ++i)
            {
                bw.Write(values[i].X);
                bw.Write(values[i].Y);
                bw.Write(values[i].Z);
            }
        }

        private static void WriteQuatChannel(BinaryWriter bw, AnimationInterpolation interp, float[] times, Quaternion[] values)
        {
            times ??= Array.Empty<float>();
            values ??= Array.Empty<Quaternion>();
            bw.Write((byte)interp);
            bw.Write(times.Length);
            for (int i = 0; i < times.Length; ++i) bw.Write(times[i]);
            bw.Write(values.Length);
            for (int i = 0; i < values.Length; ++i)
            {
                bw.Write(values[i].X);
                bw.Write(values[i].Y);
                bw.Write(values[i].Z);
                bw.Write(values[i].W);
            }
        }

        private static byte ReadByte(ReadOnlySpan<byte> src, ref int offset, string path)
        {
            if (src.Length - offset < 1) throw new AssetFormatException(path, "CAAN 文件意外截断");
            return src[offset++];
        }

        private static int ReadInt32(ReadOnlySpan<byte> src, ref int offset, string path)
        {
            if (src.Length - offset < 4) throw new AssetFormatException(path, "CAAN 文件意外截断");
            int v = BinaryPrimitives.ReadInt32LittleEndian(src.Slice(offset));
            offset += 4;
            return v;
        }

        private static uint ReadUInt32(ReadOnlySpan<byte> src, ref int offset, string path)
        {
            if (src.Length - offset < 4) throw new AssetFormatException(path, "CAAN 文件意外截断");
            uint v = BinaryPrimitives.ReadUInt32LittleEndian(src.Slice(offset));
            offset += 4;
            return v;
        }

        private static float ReadSingle(ReadOnlySpan<byte> src, ref int offset, string path)
        {
            if (src.Length - offset < 4) throw new AssetFormatException(path, "CAAN 文件意外截断");
            float v = BinaryPrimitives.ReadSingleLittleEndian(src.Slice(offset));
            offset += 4;
            return v;
        }

        private static string ReadString(ReadOnlySpan<byte> src, ref int offset, string path)
        {
            int len = ReadInt32(src, ref offset, path);
            if (len < 0 || len > src.Length - offset)
                throw new AssetFormatException(path, $"CAAN 字符串长度非法：{len}");
            string s = Encoding.UTF8.GetString(src.Slice(offset, len));
            offset += len;
            return s;
        }

        private static (AnimationInterpolation, float[], Vector3[]) ReadVec3Channel(ReadOnlySpan<byte> src, ref int offset, string path)
        {
            var interp = (AnimationInterpolation)ReadByte(src, ref offset, path);
            int tLen = ReadInt32(src, ref offset, path);
            if (tLen < 0 || (long)tLen * 4 > src.Length - offset)
                throw new AssetFormatException(path, $"CAAN 时间戳数非法：{tLen}");
            var times = new float[tLen];
            for (int i = 0; i < tLen; ++i) times[i] = ReadSingle(src, ref offset, path);

            int vLen = ReadInt32(src, ref offset, path);
            if (vLen < 0 || (long)vLen * 12 > src.Length - offset)
                throw new AssetFormatException(path, $"CAAN Vector3 值数非法：{vLen}");
            var vals = new Vector3[vLen];
            for (int i = 0; i < vLen; ++i)
            {
                float x = ReadSingle(src, ref offset, path);
                float y = ReadSingle(src, ref offset, path);
                float z = ReadSingle(src, ref offset, path);
                vals[i] = new Vector3(x, y, z);
            }
            return (interp, times, vals);
        }

        private static (AnimationInterpolation, float[], Quaternion[]) ReadQuatChannel(ReadOnlySpan<byte> src, ref int offset, string path)
        {
            var interp = (AnimationInterpolation)ReadByte(src, ref offset, path);
            int tLen = ReadInt32(src, ref offset, path);
            if (tLen < 0 || (long)tLen * 4 > src.Length - offset)
                throw new AssetFormatException(path, $"CAAN 时间戳数非法：{tLen}");
            var times = new float[tLen];
            for (int i = 0; i < tLen; ++i) times[i] = ReadSingle(src, ref offset, path);

            int vLen = ReadInt32(src, ref offset, path);
            if (vLen < 0 || (long)vLen * 16 > src.Length - offset)
                throw new AssetFormatException(path, $"CAAN Quaternion 值数非法：{vLen}");
            var vals = new Quaternion[vLen];
            for (int i = 0; i < vLen; ++i)
            {
                float x = ReadSingle(src, ref offset, path);
                float y = ReadSingle(src, ref offset, path);
                float z = ReadSingle(src, ref offset, path);
                float w = ReadSingle(src, ref offset, path);
                vals[i] = new Quaternion(x, y, z, w);
            }
            return (interp, times, vals);
        }
    }

    public sealed class AnimationClipFactory : AssetFactoryBase
    {
        public const string TypeName = "AnimationClip";
        public override string GetResourceType() => TypeName;
        public override ResourceBase Create()
        {
            var clip = new AnimationClip();
            Enqueue(clip);
            return clip;
        }
    }
}
