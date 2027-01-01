using System;
using System.IO;
using System.Collections.Generic;
using System.Runtime.CompilerServices;
using Scripting.Generated.Bindings.CsScript;
using Scripting.Generated.Bindings.ResourceManagement;

namespace Scripting.Managed.Assets
{
    /// <summary>
    /// C# 资产库助手（csharp-resource-asset-foundation design D6）：新建 / 自读加载 / 落盘。
    ///
    /// 加载顺序是**先读文件与解析、成功后才释放旧条目**（design D6 / tasks 3.3）：
    /// 解析失败时旧资产必须保持不动 —— 与导入器管线「先产出、产出失败旧条目不动、成功后才释放注册」
    /// 同构（`ResourceImportingSystem.cpp` L80-92）。MUST NOT 先释放再读文件：那会让损坏 / 缺失文件
    /// 静默毁掉旧资产。
    ///
    /// 加载**不走**引擎 `GetOrLoadResource` / `Deserialize`（反向读仍是显式排除）；
    /// 读文件用 C# IO，解析按魔数分派，新建走门面 `CreateResource`，数据由工厂队列取回后填。
    /// </summary>
    public sealed partial class AssetDatabase
    {
        /// <summary>Game-side database for the active host resource registry.</summary>
        public static AssetDatabase Current => Host.GameAssets();

        internal static bool TryGetCurrent(out AssetDatabase db) => Host.TryGetGameAssets(out db);

        private readonly IResourceRegistry m_registry;
        private readonly bool installLegacyFactories;
        private static readonly ConditionalWeakTable<IResourceRegistry, Dictionary<string, ulong>> Installed = new();
        internal static bool IsRegistered(GameResourceSlot slot) =>
            IResourceBindings.Resolve(IResourceBindings.GetBorrowHandle(slot)) != IntPtr.Zero;

        internal (ulong Factory, ulong Resource) GetGameResourceHandles(string path)
        {
            var entries = GameResourceReload.Entries.GetOrCreateValue(m_registry);
            if (!entries.TryGetValue(path, out var entry) || !entry.Slot.TryGetTarget(out var slot)) return default;
            return (Installed.GetOrCreateValue(m_registry).GetValueOrDefault(entry.Type), IResourceBindings.GetBorrowHandle(slot));
        }

        internal static void ValidateFactories(IResourceRegistry host, IEnumerable<string> ids)
        {
            Installed.GetOrCreateValue(host);
            foreach (var (registry, installed) in Installed)
                foreach (var id in ids)
                    if (registry.HasFactory(id) && (!installed.TryGetValue(id, out var handle) ||
                        IResourceFactoryBindings.Resolve(handle) == IntPtr.Zero))
                        throw new InvalidOperationException($"Resource factory '{id}' already exists.");
        }

        internal static void RemoveGameFactories(string id, GameResourceReload transaction)
        {
            foreach (var (registry, installed) in Installed)
                if (installed.TryGetValue(id, out var handle) && IResourceFactoryBindings.Resolve(handle) != IntPtr.Zero)
                {
                    registry.UnregisterFactory(id);
                    installed.Remove(id);
                    transaction.Record(() => installed[id] = handle);
                }
        }

        private void EnsureFactory(string id)
        {
            var codec = GeneratedAssetCodec.Find(id);
            bool legacy = id == MeshFactory.TypeName || id == Texture2DFactory.TypeName ||
                id == SkeletonFactory.TypeName || id == AnimationClipFactory.TypeName;
            bool scene = id == SceneAsset.TypeName;
            if (codec == null && !scene && !(installLegacyFactories && legacy)) return;
            var installed = Installed.GetOrCreateValue(m_registry);
            lock (installed)
            {
                if (m_registry.HasFactory(id))
                {
                    if (legacy || (installed.TryGetValue(id, out var existing) &&
                        IResourceFactoryBindings.Resolve(existing) != IntPtr.Zero)) return;
                    throw new InvalidOperationException($"Resource factory '{id}' already exists.");
                }
                AssetFactoryBase factory = id switch
                {
                    SceneAsset.TypeName => new SceneAssetFactory(),
                    MeshFactory.TypeName => new MeshFactory(),
                    Texture2DFactory.TypeName => new Texture2DFactory(),
                    SkeletonFactory.TypeName => new SkeletonFactory(),
                    AnimationClipFactory.TypeName => new AnimationClipFactory(),
                    _ => new GameResourceFactory(id)
                };
                ulong handle = IResourceFactoryBindings.Create(factory);
                try { m_registry.RegisterFactory(id, handle); }
                catch { IResourceFactoryBindings.Release(handle); throw; }
                if (GameResourceReload.Current is { } reload)
                {
                    bool hadPrevious = installed.TryGetValue(id, out var previous);
                    reload.Record(() => { if (hadPrevious) installed[id] = previous; else installed.Remove(id); });
                }
                installed[id] = handle;
            }
        }

        public AssetDatabase(IResourceRegistry registry) : this(registry, false) { }

        internal AssetDatabase(IResourceRegistry registry, bool installLegacyFactories)
        {
            m_registry = registry ?? throw new ArgumentNullException(nameof(registry));
            this.installLegacyFactories = installLegacyFactories;
        }

        /// <summary>门面表面（测试要读 `HasResource` 等读数时用）。</summary>
        public IResourceRegistry Registry => m_registry;

        /// <summary>新建：门面 `CreateResource`（注册表查工厂 → Create → 注册）→ 从工厂队列取出对象。</summary>
        public ResourceBase Create(string typeName, string path)
        {
            if (typeName == SceneAsset.TypeName)
            {
                lock (SceneIO)
                {
                    ScenePath(m_registry.GetResourceRootPath(), path);
                    EnsureFactory(typeName);
                    return CreateRegistered(typeName, path);
                }
            }
            EnsureFactory(typeName);
            return CreateRegistered(typeName, path);
        }

        private ResourceBase CreateRegistered(string typeName, string path)
        {
            var resource = GameResourceFactory.CreateRegistered(m_registry, typeName, path);
            if (resource is not GameResourceSlot slot) return resource;
            slot.Path = path;
            var entries = GameResourceReload.Entries.GetOrCreateValue(m_registry);
            if (GameResourceReload.Current is { } transaction)
            {
                var previous = entries.GetValueOrDefault(path);
                transaction.Record(() => { if (previous == null) entries.Remove(path); else entries[path] = previous; });
            }
            entries[path] = new(typeName, new(slot));
            return slot.Current;
        }

        /// <summary>取得已经登记的游戏数据资源，包括尚未保存的字段。</summary>
        public ResourceBase GetLoadedGameResource(string path)
        {
            var entries = GameResourceReload.Entries.GetOrCreateValue(m_registry);
            if (entries.TryGetValue(path, out var entry) && entry.Slot.TryGetTarget(out var slot) &&
                m_registry.ResourceRegistration(path, IResourceBindings.GetBorrowHandle(slot)) != 0) return slot.Current;
            throw new KeyNotFoundException(path);
        }

        /// <summary>全量落盘：门面 `SerializeAll`（由编辑文档接管的登记仅允许单独保存）。</summary>
        public void SaveAll()
        {
            lock (SceneIO) m_registry.SerializeAll();
        }

        /// <summary>
        /// 自读加载（design D6）：`GetResourceFullPath` → C# 读文件 → 按魔数解析；
        /// 全部成功后才释放旧条目（若有）→ `CreateResource` → 出队 → 填数据。
        /// 文件缺失 / IO 错误 / 魔数或版本或长度不符一律抛 `AssetFormatException` 并点名路径与原因。
        /// </summary>
        public ResourceBase Load(string path)
        {
            if (IsSceneKey(path))
            {
                lock (SceneIO)
                {
                    string assetRoot = m_registry.GetResourceRootPath();
                    string resolveRoot = ResolveGuidLookupRoot(assetRoot);
                    var asset = SceneAsset.Parse(ReadAllBytes(path, ScenePath(assetRoot, path)), path, resolveRoot);
                    return PublishScene(path, asset);
                }
            }
            string fullPath = m_registry.GetResourceFullPath(path);
            byte[] bytes = ReadAllBytes(path, fullPath);
            if (bytes.AsSpan().StartsWith(Texture2D.Magic))
            {
                var data = Texture2D.Parse(bytes, path);
                var texture = (Texture2D)Replace(Texture2DFactory.TypeName, path);
                texture.Width = data.Width;
                texture.Height = data.Height;
                texture.Format = data.Format;
                texture.Pixels = data.Pixels;
                return texture;
            }
            if (bytes.AsSpan().StartsWith(Mesh.Magic))
            {
                var data = Mesh.Parse(bytes, path);
                var mesh = (Mesh)Replace(MeshFactory.TypeName, path);
                mesh.ApplyPayload(data);
                return mesh;
            }
            if (bytes.AsSpan().StartsWith(Skeleton.Magic))
            {
                var parsed = Skeleton.Parse(bytes, path);
                var skeleton = (Skeleton)Replace(SkeletonFactory.TypeName, path);
                skeleton.ParentIndices = parsed.ParentIndices;
                skeleton.JointNames = parsed.JointNames;
                skeleton.BindLocalTranslations = parsed.BindLocalTranslations;
                skeleton.BindLocalRotations = parsed.BindLocalRotations;
                skeleton.BindLocalScales = parsed.BindLocalScales;
                skeleton.InverseBindMatrices = parsed.InverseBindMatrices;
                skeleton.InvalidateLookupCache();
                return skeleton;
            }
            if (bytes.AsSpan().StartsWith(AnimationClip.Magic))
            {
                var parsed = AnimationClip.Parse(bytes, path);
                var clip = (AnimationClip)Replace(AnimationClipFactory.TypeName, path);
                clip.Duration = parsed.Duration;
                clip.DefaultLoop = parsed.DefaultLoop;
                clip.TargetSkeletonGuid = parsed.TargetSkeletonGuid;
                clip.Tracks = parsed.Tracks;
                clip.Events = parsed.Events;
                return clip;
            }
            var prefix = ((ReadOnlySpan<byte>)bytes).TrimStart(" \t\r\n"u8);
            if (prefix.IsEmpty || prefix[0] != (byte)'{')
                throw new AssetFormatException(path, "无法识别资产文件头：期望 CATX/CAMH/CASK/CAAN 魔数或 JSON 对象");
            var value = GeneratedAssetCodec.Decode(bytes, path, out var codec);
            PrepareReplacement(codec.Id, path);
            return AssetFactoryBase.WithPrepared(codec.Id, value, () => CreateRegistered(codec.Id, path));
        }

        /// <summary>在关闭干净编辑文档前预校验外部磁盘上的 [GameAsset] 文件是否可正常解码。</summary>
        internal static bool TryValidateExternalGameAssetFile(string fullPath, string key, string expectedTypeId, out string error)
        {
            error = null;
            try
            {
                byte[] bytes = ReadAllBytes(key, fullPath);
                GeneratedAssetCodec.Decode(bytes, key, out var codec);
                if (!string.IsNullOrEmpty(expectedTypeId) &&
                    !string.Equals(codec.Id, expectedTypeId, StringComparison.Ordinal))
                {
                    error = $"资产类型变更（期望 {expectedTypeId}，实际 {codec.Id}）";
                    return false;
                }
                return true;
            }
            catch (Exception ex)
            {
                error = ex.Message;
                return false;
            }
        }

        /// <summary>原地更新单个 GameResourceSlot 的载荷与 Revision（保活 AssetHandle；失败时旧载荷不变）。</summary>
        internal static bool TryReloadSlotInPlace(GameResourceSlot slot, string expectedType, string path, string fullPath, out string error)
        {
            error = null;
            if (slot == null) return false;
            if (slot.Editor != null)
            {
                error = $"资产正由编辑文档管理：{path}";
                return false;
            }
            try
            {
                byte[] bytes = ReadAllBytes(path, fullPath);
                var decoded = GeneratedAssetCodec.Decode(bytes, path, out var codec);
                if (!string.Equals(expectedType, codec.Id, StringComparison.Ordinal))
                {
                    error = $"资产类型不匹配（期望 {expectedType}，实际 {codec.Id}）";
                    return false;
                }
                slot.Payload = decoded;
                System.Threading.Interlocked.Increment(ref slot.Revision);
                return true;
            }
            catch (Exception ex)
            {
                error = ex.Message;
                return false;
            }
        }

        // Scene consumers borrow disk data without replacing a shared registry entry.
        /// <summary>原地热重载已登记的 [GameAsset]（保活 GameResourceSlot 与 AssetHandle 句柄）；若文件未登记则跳过。</summary>
        internal bool TryReloadGameAssetInPlace(string path, out string error)
        {
            error = null;
            if (string.IsNullOrWhiteSpace(path) || !m_registry.HasResource(path))
                return false;
            lock (SceneIO)
            {
                var entries = GameResourceReload.Entries.GetOrCreateValue(m_registry);
                if (!entries.TryGetValue(path, out var entry) || !entry.Slot.TryGetTarget(out var slot))
                    return false;
                if (slot.Editor != null)
                {
                    error = $"资产正由编辑文档管理：{path}";
                    return false;
                }
                try
                {
                    string fullPath = m_registry.GetResourceFullPath(path);
                    byte[] bytes = ReadAllBytes(path, fullPath);
                    var decoded = GeneratedAssetCodec.Decode(bytes, path, out var codec);
                    if (string.Equals(entry.Type, codec.Id, StringComparison.Ordinal))
                    {
                        slot.Payload = decoded;
                        System.Threading.Interlocked.Increment(ref slot.Revision);
                        return true;
                    }
                    PrepareReplacement(codec.Id, path);
                    AssetFactoryBase.WithPrepared(codec.Id, decoded, () => CreateRegistered(codec.Id, path));
                    return true;
                }
                catch (Exception ex)
                {
                    error = ex.Message;
                    return false;
                }
            }
        }

        /// <summary>读取 CAMH 网格的交错位置、颜色与三角形索引，保留顶点复用关系。</summary>
        public (float[] Vertices, uint[] Indices) ReadIndexedMesh(string path)
        {
            byte[] bytes = ReadAllBytes(path, m_registry.GetResourceFullPath(path));
            return Mesh.ReadIndexed(Mesh.Parse(bytes, path), path);
        }

        public float[] ReadMeshTriangles(string path)
        {
            byte[] bytes = ReadAllBytes(path, m_registry.GetResourceFullPath(path));
            var mesh = Mesh.Parse(bytes, path);
            return Mesh.ExpandTriangles(mesh, path);
        }

        private ResourceBase Replace(string id, string path)
        {
            PrepareReplacement(id, path);
            return CreateRegistered(id, path);
        }

        private void PrepareReplacement(string id, string path)
        {
            EnsureFactory(id);
            if (!m_registry.HasResource(path)) return;
            if (RegisteredValue(path).Slot?.Editor != null)
                throw new InvalidOperationException($"资产由编辑文档管理 {path}");
            if (!m_registry.ReleaseResource(path))
                throw new InvalidOperationException($"无法替换被占用的资产 {path}");
        }

        private static byte[] ReadAllBytes(string path, string fullPath)
        {
            try
            {
                using var stream = new FileStream(fullPath, FileMode.Open, FileAccess.Read,
                                                  FileShare.ReadWrite);
                if (stream.Length > int.MaxValue)
                {
                    throw new IOException($"文件过大：{stream.Length} 字节（资产文件不可能是这个量级）");
                }
                byte[] bytes = new byte[(int)stream.Length];
                int read = 0;
                while (read < bytes.Length)
                {
                    int count = stream.Read(bytes, read, bytes.Length - read);
                    if (count == 0)
                    {
                        break;
                    }
                    read += count;
                }
                if (read != bytes.Length)
                {
                    throw new IOException($"读取不完整：期望 {bytes.Length} 字节，实际 {read} 字节");
                }
                return bytes;
            }
            catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException)
            {
                // 文件缺失 / 权限 / 设备错误都包装成资产格式错误：裸抛 FileNotFoundException 会让
                // "异常类型必须是 AssetFormatException" 这条判据被喂绿（tasks 3.4 修订记录）。
                throw new AssetFormatException(path, "读取文件失败：" + ex.Message, ex);
            }
        }

    }
}
