using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.Text;

namespace Scripting.Managed.Assets
{
    internal static class ShaderLibrarySources
    {
        /// <summary>
        /// 读 shLib 字节、提取实际编译进库的源路径（D2 / 溯源-004）：`m_ShaderFiles` 是 ShaderLibrary 的
        /// 第一个字段 —— 文件开头是 map 条数（uint64），紧随第一条目的键（PathHash 序列化成
        /// 「uint64 长度 + ASCII 字节」，见 CACore/header/HashKeys.h 与 CodeGenSerialization.h 的字节契约）。
        /// 之后逐条扫「长度前缀 + 可打印 ASCII」的字符串，取与首条键**同目录前缀**的相对路径并去重
        ///（键 / 每个源文件的 path 字段 / 根结构表的键都按同一序列化写入，去重后就是键集合）。
        /// 提取条数与开头声明的 map 条数不符 ⇒ 序列化格式已变，显式报错（不静默少给/多给）。
        /// </summary>
        internal static bool TryRead(ReadOnlySpan<byte> bytes, out List<string> sourcePaths,
            out string errorMessage)
        {
            sourcePaths = new List<string>();
            errorMessage = string.Empty;
            const int lengthPrefixSize = sizeof(ulong);
            if (bytes.Length < lengthPrefixSize * 3)
            {
                errorMessage = "shLib 字节过短（" + bytes.Length +
                               " 字节），读不出 m_ShaderFiles 条数与首条源路径";
                return false;
            }
            // The v4 membership tables follow the complete v3 layout footer.
            if (bytes.EndsWith("CAEU0001"u8))
            {
                const int footerSize = 16;
                ulong length = BinaryPrimitives.ReadUInt64LittleEndian(bytes[^footerSize..]);
                if (bytes.Length < footerSize + 24 || length > (ulong)(bytes.Length - footerSize - 24))
                {
                    errorMessage = "shLib-v4 入口集合段长度无效";
                    return false;
                }
                bytes = bytes[..(bytes.Length - footerSize - (int)length)];
                if (!bytes.EndsWith("CALT0001"u8))
                {
                    errorMessage = "shLib-v4 缺少目标布局";
                    return false;
                }
            }
            // shLib-v3 保留旧表前缀。CALT0001 载荷中的模块名带 .slang，不能当作旧表里的源键。
            if (bytes.EndsWith("CALT0001"u8))
            {
                const int footerSize = 16;
                ulong payload = BinaryPrimitives.ReadUInt64LittleEndian(bytes[^footerSize..]);
                if (payload < sizeof(ulong) || payload > (ulong)(bytes.Length - footerSize - sizeof(ulong)))
                {
                    errorMessage = "shLib-v3 布局段长度无效";
                    return false;
                }
                int boundary = bytes.Length - footerSize - (int)payload;
                if (BinaryPrimitives.ReadUInt64LittleEndian(bytes[boundary..]) != BinaryPrimitives.ReadUInt64LittleEndian(bytes))
                {
                    errorMessage = "shLib-v3 布局段与源表条数不符";
                    return false;
                }
                bytes = bytes[..boundary];
            }
            int position = 0;
            ulong declaredCount = 0;
            if (!TryReadUInt64(bytes, ref position, out declaredCount))
            {
                errorMessage = "shLib 开头不是 m_ShaderFiles 条数（格式可能已变）";
                return false;
            }
            if (declaredCount == 0)
            {
                return true; // 合法空库：0 条源路径
            }
            string firstPath;
            if (!TryReadLengthPrefixedAscii(bytes, ref position, out firstPath) || !IsRelativeSourcePath(firstPath))
            {
                errorMessage = "shLib 的 m_ShaderFiles 首条键不是合法的相对源路径（格式可能已变）";
                return false;
            }
            string prefix = DirectoryPrefixOf(firstPath);
            var seen = new HashSet<string>(StringComparer.Ordinal);
            var found = new List<string>();
            for (int offset = 0; offset + lengthPrefixSize <= bytes.Length; ++offset)
            {
                int probe = offset;
                if (!TryReadLengthPrefixedAscii(bytes, ref probe, out string candidate))
                {
                    continue;
                }
                if (!IsRelativeSourcePath(candidate))
                {
                    continue;
                }
                if (prefix.Length != 0 && !candidate.StartsWith(prefix, StringComparison.Ordinal))
                {
                    continue;
                }
                if (seen.Add(candidate))
                {
                    found.Add(candidate);
                }
            }
            if ((ulong)found.Count != declaredCount)
            {
                errorMessage = "shLib 源路径提取失败：m_ShaderFiles 声明 " + declaredCount + " 条、按字节提取 " +
                               found.Count + " 条（序列化格式可能已变，源映射需要同步）";
                return false;
            }
            found.Sort(StringComparer.Ordinal);
            sourcePaths = found;
            return true;
        }

        /// <summary>读一个 uint64（小端字节序）。</summary>
        private static bool TryReadUInt64(ReadOnlySpan<byte> bytes, ref int position, out ulong value)
        {
            value = 0;
            if (position < 0 || position + sizeof(ulong) > bytes.Length)
            {
                return false;
            }
            value = BinaryPrimitives.ReadUInt64LittleEndian(bytes[position..]);
            position += sizeof(ulong);
            return true;
        }

        /// <summary>读一个「uint64 长度 + 可打印 ASCII 字节」的字符串（CodeGen 的字符串字节契约）。</summary>
        private static bool TryReadLengthPrefixedAscii(ReadOnlySpan<byte> bytes, ref int position, out string text)
        {
            text = string.Empty;
            int start = position;
            if (!TryReadUInt64(bytes, ref position, out ulong length))
            {
                position = start;
                return false;
            }
            if (length == 0 || length > (ulong)(bytes.Length - position))
            {
                position = start;
                return false;
            }
            int charStart = position;
            int charCount = (int)length;
            for (int index = 0; index < charCount; ++index)
            {
                byte value = bytes[charStart + index];
                if (value < 0x20 || value > 0x7E)
                {
                    position = start;
                    return false;
                }
            }
            text = Encoding.ASCII.GetString(bytes.Slice(charStart, charCount));
            position = charStart + charCount;
            return true;
        }

        /// <summary>源路径形状：相对路径（无盘符 / 反斜杠 / 前导斜杠）、可打印 ASCII、无空段与 `.`/`..` 段。</summary>
        private static bool IsRelativeSourcePath(string text)
        {
            if (string.IsNullOrEmpty(text) || text[0] == '/' || text.IndexOf(':') >= 0 || text.IndexOf('\\') >= 0)
            {
                return false;
            }
            foreach (char ch in text)
            {
                if (ch < 0x20 || ch > 0x7E)
                {
                    return false;
                }
            }
            string[] segments = text.Split('/');
            foreach (string segment in segments)
            {
                if (segment.Length == 0 || segment == "." || segment == "..")
                {
                    return false;
                }
            }
            return true;
        }

        /// <summary>首条源路径的目录前缀（到最后一个 `/` 为止，含）；没有目录时为空串。</summary>
        private static string DirectoryPrefixOf(string path)
        {
            int slash = path.LastIndexOf('/');
            return slash < 0 ? string.Empty : path.Substring(0, slash + 1);
        }
    }
}
