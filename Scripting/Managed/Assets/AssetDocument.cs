using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text.Json;
using Scripting.Generated.Bindings.ResourceManagement;

namespace Scripting.Managed.Assets;

internal interface IAssetInspectorDocument
{
    string Root { get; }
    string Key { get; }
    string TypeId { get; }
    bool Dirty { get; }
    long Revision { get; }
    int UndoCount { get; }
    int RedoCount { get; }
    string ContinuousField { get; }
    GeneratedAssetCodec Codec { get; }
    JsonElement Data { get; }
    bool SetField(string field, JsonElement value);
    void PreviewField(string field, JsonElement value);
    void EndContinuous(bool cancel);
    bool Undo();
    bool Redo();
    bool Restore();
    void Save();
    void Close(bool discard = false);
    void ReleaseForExternalReload();
}

public sealed partial class AssetDatabase
{
    // Opening an unregistered source is a read operation. Only a successful edit starts publication.
    public AssetDocument OpenDocument(string contentRoot, string key)
    {
        lock (SceneIO)
        {
            string root = Path.GetFullPath(contentRoot);
            byte[] source = ReadAllBytes(key, AuthoringPath(root, key));
            var value = GeneratedAssetCodec.Decode(source, key, out var codec);
            if (codec.Extension == null || !key.EndsWith(codec.Extension, StringComparison.OrdinalIgnoreCase))
                throw new AssetFormatException(key, "文件后缀与类型不匹配");
            var document = new AssetDocument(this, root, key, codec.Id, source, value.Serialize());
            OpenDocuments.Add(document, m_registry);
            return document;
        }
    }

    private (GameResourceSlot Slot, ulong Id) RegisteredValue(string key)
    {
        var entries = GameResourceReload.Entries.GetOrCreateValue(m_registry);
        if (!entries.TryGetValue(key, out var entry) || !entry.Slot.TryGetTarget(out var slot)) return default;
        ulong id = m_registry.ResourceRegistration(key, IResourceBindings.GetBorrowHandle(slot));
        return id == 0 ? default : (slot, id);
    }

    public long ContentRevision(string key) => RegisteredValue(key).Slot?.Revision ?? 0;

    public sealed partial class AssetDocument : IAssetInspectorDocument
    {
        private readonly AssetDatabase db;
        private readonly string products;
        private byte[] sourceBytes, productBytes, baseline, current;
        private ulong registration;
        private bool closed, ownsWrites;
        public string Root { get; }
        public string Key { get; }
        public string TypeId { get; }
        public bool Dirty => !baseline.AsSpan().SequenceEqual(current);
        public long Revision { get; private set; }
        public GeneratedAssetCodec Codec => GeneratedAssetCodec.Find(TypeId) ??
            throw new AssetFormatException(Key, "缺少当前资产类型");
        public JsonElement Data { get; private set; }

        private string Source => AuthoringPath(Root, Key);
        private string Product => AuthoringPath(products, Key);

        internal AssetDocument(AssetDatabase db, string root, string key, string typeId, byte[] source, byte[] value)
        {
            this.db = db;
            Root = root;
            Key = key;
            TypeId = typeId;
            products = Path.GetFullPath(db.m_registry.GetResourceRootPath());
            sourceBytes = source;
            productBytes = File.Exists(Product) ? ReadAllBytes(key, Product) : null;
            current = baseline = value;
            Data = ReadData(value);
            registration = db.RegisteredValue(key).Id;
        }

        private static JsonElement ReadData(byte[] bytes)
        {
            using var document = JsonDocument.Parse(bytes);
            return document.RootElement.GetProperty("data").Clone();
        }

        public byte[] Snapshot() => (byte[])current.Clone();

        private GameResourceSlot CheckedSlot()
        {
            if (closed) throw new ObjectDisposedException(Key);
            if (GameResourceReload.Current != null) throw new InvalidOperationException("脚本正在切换");
            if (!string.Equals(products, Path.GetFullPath(db.m_registry.GetResourceRootPath()), StringComparison.Ordinal))
                throw new InvalidOperationException("项目已切换");
            var (slot, id) = db.RegisteredValue(Key);
            // A reader may have prepared a previously unregistered source while it was selected.
            if (!ownsWrites && registration == 0 && slot != null && slot.Editor == null &&
                slot.Payload.Serialize().AsSpan().SequenceEqual(current))
                registration = id;
            if (id != registration || (id == 0 && db.m_registry.HasResource(Key)) ||
                (slot?.Editor != null && slot.Editor != this) || (ownsWrites && slot?.Editor != this))
                throw new InvalidOperationException($"登记已更改 {Key}");
            return slot;
        }

        public bool SetField(string field, JsonElement value)
        {
            lock (SceneIO) return Edit(field, Codec.WithField(current, field, value));
        }

        public bool Restore()
        {
            lock (SceneIO) return Edit(null, baseline);
        }

        private bool Publish(byte[] candidate)
        {
            var slot = CheckedSlot();
            if (candidate.AsSpan().SequenceEqual(current)) return false;
            var value = GeneratedAssetCodec.Decode(candidate, Key, out var codec);
            if (codec.Id != TypeId || !value.Serialize().AsSpan().SequenceEqual(candidate))
                throw new AssetFormatException(Key, "候选值无法稳定往返");
            var data = ReadData(candidate);
            if (slot != null && !slot.Payload.Serialize().AsSpan().SequenceEqual(current))
                throw new InvalidOperationException("资产值已由其他使用者修改");
            if (!ownsWrites)
            {
                if (slot == null)
                {
                    var original = GeneratedAssetCodec.Decode(baseline, Key);
                    db.EnsureFactory(TypeId);
                    AssetFactoryBase.WithPrepared(TypeId, original, () => db.CreateRegistered(TypeId, Key));
                    (slot, registration) = db.RegisteredValue(Key);
                }
                if (slot == null || !db.m_registry.SetAutomaticSerialization(Key, registration, false))
                    throw new InvalidOperationException($"无法取得写入权 {Key}");
                slot.Editor = this;
                ownsWrites = true;
            }
            current = candidate;
            Data = data;
            slot.Payload = value;
            ++slot.Revision;
            ++Revision;
            return true;
        }

        public void Save()
        {
            lock (SceneIO)
            {
                RequireSettled();
                var slot = CheckedSlot();
                if (!Dirty) return;
                if (slot == null || !slot.Payload.Serialize().AsSpan().SequenceEqual(current))
                    throw new InvalidOperationException("预览已过期");
                ReplaceFiles(Source, Product, sourceBytes, productBytes, current);
                sourceBytes = productBytes = baseline = current;
            }
        }

        private byte[] ValueOnClose()
        {
            // A conflict must not put the old baseline back into a live handle or the next bulk save.
            byte[] source = ReadAllBytes(Key, Source);
            byte[] product = File.Exists(Product) ? ReadAllBytes(Key, Product) : null;
            if (source.AsSpan().SequenceEqual(sourceBytes) && (product == null) == (productBytes == null) &&
                product.AsSpan().SequenceEqual(productBytes) && !Directory.Exists(Product))
                return baseline;

            var value = GeneratedAssetCodec.Decode(source, Key, out var codec);
            if (codec.Id != TypeId || product == null || !value.Serialize().AsSpan().SequenceEqual(product))
                throw new IOException("外部源和产物不一致，请先恢复原文件或提供同一类型的配套版本");
            return product;
        }

        public void Close(bool discard = false)
        {
            lock (SceneIO)
            {
                if (closed) return;
                if (drag != null && !discard) RequireSettled();
                if (Dirty && !discard) throw new InvalidOperationException("资产有未保存的修改");
                if (ownsWrites)
                {
                    var slot = CheckedSlot();
                    if (!slot.Payload.Serialize().AsSpan().SequenceEqual(current))
                        throw new InvalidOperationException("资产值已由其他使用者修改");
                    var restored = ValueOnClose();
                    Publish(restored);
                    drag = null;
                    if (!db.m_registry.SetAutomaticSerialization(Key, registration, true))
                        throw new InvalidOperationException("无法归还写入权");
                    slot.Editor = null;
                }
                closed = true;
                OpenDocuments.Remove(this);
            }
        }

        /// <summary>
        /// 外部磁盘已合法改写干净文档时安全解除编辑占用：归还自动序列化权并清零 slot.Editor，
        /// 不执行 ValueOnClose 的旧磁盘字节比对（避免外部合法格式化 JSON 触发 IOException）。
        /// </summary>
        public void ReleaseForExternalReload() => ReleaseForExternalReloadCore();

        internal void ReleaseForExternalReloadCore()
        {
            lock (SceneIO)
            {
                if (closed) return;
                if (Dirty || drag != null)
                    throw new InvalidOperationException("不能对存在未保存修改的文档执行外部重载释放");
                if (ownsWrites)
                {
                    var slot = CheckedSlot();
                    if (slot != null && !db.m_registry.SetAutomaticSerialization(Key, registration, true))
                        throw new InvalidOperationException("无法归还写入权");
                    if (slot != null)
                        slot.Editor = null;
                    ownsWrites = false;
                }
                drag = null;
                closed = true;
                OpenDocuments.Remove(this);
            }
        }
    }

    private static void ReplaceFiles(string source, string product, byte[] oldSource, byte[] oldProduct, byte[] bytes)
    {
        var staged = new List<(string Path, string Temp, string Backup, byte[] Expected)>();
        int committed = 0;
        void Check(string path, byte[] expected)
        {
            if (expected == null ? File.Exists(path) || Directory.Exists(path) :
                !File.Exists(path) || !ReadAllBytes(path, path).AsSpan().SequenceEqual(expected))
                throw new IOException("文件已被外部修改 " + path);
        }
        void Stage(string path, byte[] expected)
        {
            Check(path, expected);
            Directory.CreateDirectory(Path.GetDirectoryName(path));
            string temp = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
            using var stream = new FileStream(temp, FileMode.CreateNew, FileAccess.Write, FileShare.None);
            staged.Add((path, temp, expected == null ? null : temp + ".old", expected));
            stream.Write(bytes);
        }
        try
        {
            Stage(source, oldSource);
            if (!string.Equals(product, source, OperatingSystem.IsWindows() ?
                    StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal)) Stage(product, oldProduct);
            foreach (var f in staged)
            {
                Check(f.Path, f.Expected);
                if (f.Backup == null) File.Move(f.Temp, f.Path);
                else File.Replace(f.Temp, f.Path, f.Backup);
                ++committed;
            }
        }
        catch (Exception ex)
        {
            var errors = new List<Exception> { ex };
            for (int i = committed - 1; i >= 0; --i)
            {
                var f = staged[i];
                try
                {
                    if (f.Backup == null) File.Delete(f.Path);
                    else File.Move(f.Backup, f.Path, true);
                }
                catch (Exception rollback) { errors.Add(rollback); }
            }
            if (errors.Count > 1) throw new AggregateException(errors);
            throw new IOException($"保存失败，已回滚 {committed} 项。{ex.Message}", ex);
        }
        finally
        {
            foreach (var f in staged)
            {
                try { File.Delete(f.Temp); } catch (IOException) { } catch (UnauthorizedAccessException) { }
                if (committed == staged.Count && f.Backup != null)
                    try { File.Delete(f.Backup); } catch (IOException) { } catch (UnauthorizedAccessException) { }
            }
        }
    }
}
