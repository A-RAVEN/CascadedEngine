using System;
using System.Buffers;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text.Json;
using Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Managed.Assets;

namespace Scripting.Managed.Scene
{
    public enum SceneSyncDiagnosticKind
    {
        MissingSource,
        CycleDetected,
        MissingSourceEntity,
        GuidConflict,
        PathFallback,
        UnportableExternalReference
    }

    public sealed record SceneSyncDiagnostic(
        SceneSyncDiagnosticKind Kind,
        string InstanceId,
        string SourceSceneGuid,
        string SourceScenePath,
        string Message);

    public sealed class SceneSyncResult
    {
        public int UpdatedEntities { get; internal set; }
        public int UpdatedFields { get; internal set; }
        public int ResolvedSources { get; internal set; }
        public List<SceneSyncDiagnostic> Diagnostics { get; } = new List<SceneSyncDiagnostic>();

        public bool HasErrors => Diagnostics.Exists(d =>
            d.Kind is SceneSyncDiagnosticKind.MissingSource
                or SceneSyncDiagnosticKind.CycleDetected
                or SceneSyncDiagnosticKind.GuidConflict);
    }

    /// <summary>
    /// 统一 .scene 实体集合实例化、递归嵌套、循环拦截与覆盖同步引擎（3D-09，维度无关）。
    /// 不引入第二套 .prefab 格式，也不硬编码任何 2D/3D 组件名：内部实体引用重映射严格基于
    /// 组件 JSON 字符串值精确匹配源实体 ID。
    /// </summary>
    public static class SceneInstancing
    {
        public const int MaxNestingDepth = 16;

        /// <summary>
        /// 统一计算子场景提取闭包（包含所有组件 JSON 与脚本字段递归引用链），供提取、撤销快照与失败回滚共用。
        /// </summary>
        public static HashSet<string> CollectExtractSubtreeIds(Scene source, IEnumerable<string> rootEntityIds)
        {
            ArgumentNullException.ThrowIfNull(source);
            ArgumentNullException.ThrowIfNull(rootEntityIds);

            var selectedIds = new HashSet<string>(
                rootEntityIds.Where(id => !string.IsNullOrWhiteSpace(id)),
                StringComparer.Ordinal);
            if (selectedIds.Count == 0)
                throw new ArgumentException("至少需要选择一个实体以提取子场景。", nameof(rootEntityIds));

            var byId = new Dictionary<string, Entity>(StringComparer.Ordinal);
            foreach (var e in source.Entities)
                if (e != null && !string.IsNullOrEmpty(e.Id)) byId[e.Id] = e;

            var collected = new HashSet<string>(StringComparer.Ordinal);
            foreach (string id in selectedIds)
            {
                if (byId.ContainsKey(id)) collected.Add(id);
            }
            if (collected.Count == 0)
                throw new ArgumentException("未在当前场景中找到指定的实体 ID。", nameof(rootEntityIds));

            // Transitively include any entity whose component or script JSON references an already-collected entity ID
            // (generic & dimension-agnostic: covers transform.parent and any custom hierarchy/constraint/script link).
            bool expanded;
            do
            {
                expanded = false;
                foreach (var entity in source.Entities)
                {
                    if (entity == null || string.IsNullOrEmpty(entity.Id) || collected.Contains(entity.Id))
                        continue;
                    if (ReferencesAnyId(entity, collected, entity.Id))
                    {
                        collected.Add(entity.Id);
                        expanded = true;
                    }
                }
            } while (expanded);

            return collected;
        }

        /// <summary>在子场景成功原子落盘后，将源场景中已提取的实体集合关联到该子场景模板。</summary>
        public static void LinkExtractedSourceEntities(
            Scene source,
            IReadOnlyCollection<string> collectedIds,
            string savedAssetGuid,
            string savedRelativePath)
        {
            ArgumentNullException.ThrowIfNull(source);
            ArgumentNullException.ThrowIfNull(collectedIds);
            if (string.IsNullOrWhiteSpace(savedRelativePath))
                throw new ArgumentException("关联源实体时必须提供 savedRelativePath。", nameof(savedRelativePath));

            string assetGuid = AssetMeta.NormalizeGuid(savedAssetGuid);
            string normSavedPath = NormalizeRelativePath(savedRelativePath);
            var sourceOrderEntities = new List<Entity>();
            foreach (var entity in source.Entities)
            {
                if (entity != null && collectedIds.Contains(entity.Id))
                    sourceOrderEntities.Add(entity);
            }
            if (sourceOrderEntities.Count == 0) return;

            string instanceId = AssetMeta.NewGuid();
            var topLevelRoots = FindTopLevelRoots(sourceOrderEntities);
            foreach (var orig in sourceOrderEntities)
            {
                var link = new SceneInstanceLink
                {
                    SourceSceneGuid = assetGuid,
                    SourceScenePath = normSavedPath,
                    InstanceId = instanceId,
                    SourceEntityId = orig.Id
                };
                if (topLevelRoots.Contains(orig.Id))
                    link.AddOverride(SceneInstanceOverrides.TransformPosition);
                orig.SceneInstance = link;
            }
        }

        /// <summary>
        /// 从现有场景中提取选定实体（及所有在组件/脚本字符串中引用已收集实体的传递子树）为独立可复用 .scene。
        /// </summary>
        public static Scene ExtractSubScene(
            Scene source,
            IEnumerable<string> rootEntityIds,
            string sceneName = null,
            bool linkSourceEntities = false,
            string savedRelativePath = null,
            string savedAssetGuid = null)
        {
            ArgumentNullException.ThrowIfNull(source);
            ArgumentNullException.ThrowIfNull(rootEntityIds);

            var selectedIds = new HashSet<string>(
                rootEntityIds.Where(id => !string.IsNullOrWhiteSpace(id)),
                StringComparer.Ordinal);
            var collected = CollectExtractSubtreeIds(source, selectedIds);

            string assetGuid = !string.IsNullOrEmpty(savedAssetGuid)
                ? AssetMeta.NormalizeGuid(savedAssetGuid)
                : AssetMeta.NewGuid();
            string normSavedPath = string.IsNullOrWhiteSpace(savedRelativePath)
                ? null
                : NormalizeRelativePath(savedRelativePath);

            var extracted = new Scene
            {
                Name = !string.IsNullOrWhiteSpace(sceneName)
                    ? sceneName
                    : (source.Entities.FirstOrDefault(e => e != null && selectedIds.Contains(e.Id))?.Name ?? "SubScene"),
                AssetGuid = assetGuid
            };

            foreach (var entity in source.Entities)
            {
                if (entity == null || !collected.Contains(entity.Id)) continue;
                var clone = entity.Snapshot();
                // Avoid self-nesting if overwriting an existing template link pointing to the same scene.
                if (clone.SceneInstance != null &&
                    ((!string.IsNullOrEmpty(clone.SceneInstance.SourceSceneGuid) &&
                      string.Equals(clone.SceneInstance.SourceSceneGuid, assetGuid, StringComparison.OrdinalIgnoreCase)) ||
                     (normSavedPath != null &&
                      string.Equals(NormalizeRelativePath(clone.SceneInstance.SourceScenePath), normSavedPath, StringComparison.OrdinalIgnoreCase))))
                {
                    clone.SceneInstance = null;
                }
                extracted.Entities.Add(clone);
            }

            if (linkSourceEntities)
            {
                if (string.IsNullOrWhiteSpace(normSavedPath))
                    throw new ArgumentException("启用 linkSourceEntities 时必须提供 savedRelativePath。", nameof(savedRelativePath));
                LinkExtractedSourceEntities(source, collected, assetGuid, normSavedPath);
            }

            return extracted;
        }

        /// <summary>
        /// 将源 .scene 实例化进目标场景：分配全新 Entity.Id 与共享 InstanceId、通用重映射内部组件引用、
        /// 检测直接/间接循环引用与深度上限、并对顶层根实体施加可选偏移及默认位置覆盖。
        /// </summary>
        public static IReadOnlyList<Entity> Instantiate(
            Scene targetScene,
            Scene sourceScene,
            string sourceScenePath,
            float3? rootOffset = null,
            string contentRoot = null,
            AssetIdentityIndex index = null,
            string targetScenePath = null)
        {
            ArgumentNullException.ThrowIfNull(targetScene);
            ArgumentNullException.ThrowIfNull(sourceScene);
            if (string.IsNullOrWhiteSpace(sourceScenePath) || !MeshRenderer.ValidMeshPath(sourceScenePath))
                throw new ArgumentException("源子场景路径必须是合法的相对路径。", nameof(sourceScenePath));

            string normSourcePath = NormalizeRelativePath(sourceScenePath);
            string normTargetPath = string.IsNullOrWhiteSpace(targetScenePath)
                ? null
                : NormalizeRelativePath(targetScenePath);

            var visitedGuids = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            var visitedPaths = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            var chain = new List<string>();

            if (!string.IsNullOrEmpty(targetScene.AssetGuid) &&
                AssetMeta.TryNormalizeGuid(targetScene.AssetGuid, out string normTargetGuid))
                visitedGuids.Add(normTargetGuid);
            if (normTargetPath != null)
            {
                visitedPaths.Add(normTargetPath);
                chain.Add(normTargetPath);
            }
            else
            {
                chain.Add(string.IsNullOrWhiteSpace(targetScene.Name) ? "<TargetScene>" : targetScene.Name);
            }

            string sourceGuid = !string.IsNullOrEmpty(sourceScene.AssetGuid) &&
                                AssetMeta.TryNormalizeGuid(sourceScene.AssetGuid, out string normSrcGuid)
                ? normSrcGuid
                : null;

            if ((sourceGuid != null && visitedGuids.Contains(sourceGuid)) ||
                visitedPaths.Contains(normSourcePath))
            {
                chain.Add(normSourcePath);
                throw new InvalidOperationException($"检测到循环子场景引用：{string.Join(" -> ", chain)}");
            }

            // Prepare working snapshot of sourceScene and validate/sync any nested sub-scenes inside it
            // BEFORE mutating targetScene (atomic rejection on cycle or depth overflow).
            var resolvedSource = sourceScene.Snapshot();
            if (!string.IsNullOrWhiteSpace(contentRoot) && Directory.Exists(contentRoot))
            {
                index ??= AssetIdentityIndex.Build(contentRoot);
                if (sourceGuid == null && index.TryGetGuid(normSourcePath, out string indexedGuid))
                {
                    sourceGuid = indexedGuid;
                    resolvedSource.AssetGuid = indexedGuid;
                    if (visitedGuids.Contains(sourceGuid))
                    {
                        chain.Add(normSourcePath);
                        throw new InvalidOperationException($"检测到循环子场景引用：{string.Join(" -> ", chain)}");
                    }
                }

                if (sourceGuid != null) visitedGuids.Add(sourceGuid);
                visitedPaths.Add(normSourcePath);
                chain.Add(normSourcePath);

                var cache = new Dictionary<string, Scene>(StringComparer.OrdinalIgnoreCase);
                var nestedResult = new SceneSyncResult();
                SyncSceneInternal(resolvedSource, contentRoot, index, visitedGuids, visitedPaths, chain, 1, cache, nestedResult);
                var cycleDiag = nestedResult.Diagnostics.FirstOrDefault(d => d.Kind == SceneSyncDiagnosticKind.CycleDetected);
                if (cycleDiag != null)
                    throw new InvalidOperationException(cycleDiag.Message);
            }

            if (resolvedSource.Entities.Count == 0)
                return Array.Empty<Entity>();

            string instanceId = AssetMeta.NewGuid();
            var srcToRuntime = new Dictionary<string, string>(StringComparer.Ordinal);
            foreach (var srcEntity in resolvedSource.Entities)
            {
                if (srcEntity == null || string.IsNullOrEmpty(srcEntity.Id)) continue;
                srcToRuntime[srcEntity.Id] = AssetMeta.NewGuid();
            }

            var topLevelRoots = FindTopLevelRoots(resolvedSource.Entities);
            var created = new List<Entity>(resolvedSource.Entities.Count);
            foreach (var srcEntity in resolvedSource.Entities)
            {
                if (srcEntity == null || string.IsNullOrEmpty(srcEntity.Id)) continue;
                var clone = srcEntity.Snapshot();
                clone.Id = srcToRuntime[srcEntity.Id];
                clone.InitializeComponents(RemapComponents(clone.Components, srcToRuntime));
                clone.InitializeScripts(RemapScripts(clone.Scripts, srcToRuntime));

                bool isRoot = topLevelRoots.Contains(srcEntity.Id);
                if (isRoot && rootOffset.HasValue)
                {
                    var p = clone.Transform.Position;
                    clone.Transform.Position = SceneValues.Vec(
                        p.x + rootOffset.Value.x,
                        p.y + rootOffset.Value.y,
                        p.z + rootOffset.Value.z);
                }

                var link = new SceneInstanceLink
                {
                    SourceSceneGuid = sourceGuid,
                    SourceScenePath = normSourcePath,
                    InstanceId = instanceId,
                    SourceEntityId = srcEntity.Id
                };
                if (isRoot)
                    link.AddOverride(SceneInstanceOverrides.TransformPosition);
                clone.SceneInstance = link;
                created.Add(clone);
            }

            foreach (var entity in created)
                targetScene.Entities.Add(entity);

            return created;
        }

        /// <summary>
        /// 按 3D-08 稳定身份递归同步场景中的全部子场景实例，仅更新未覆盖字段，保留实例 Overrides；
        /// 源缺失或循环引用时完好保留现有实体并返回显式诊断。
        /// </summary>
        public static SceneSyncResult SyncScene(
            Scene scene,
            string contentRoot,
            AssetIdentityIndex index = null,
            string currentScenePath = null)
        {
            ArgumentNullException.ThrowIfNull(scene);
            var result = new SceneSyncResult();
            if (string.IsNullOrWhiteSpace(contentRoot) || !Directory.Exists(contentRoot))
                return result;

            bool hasAnyInstance = scene.Entities.Exists(e => e?.SceneInstance != null);
            if (!hasAnyInstance) return result;

            index ??= AssetIdentityIndex.Build(contentRoot);
            var visitedGuids = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            var visitedPaths = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            var chain = new List<string>();

            if (!string.IsNullOrEmpty(scene.AssetGuid) &&
                AssetMeta.TryNormalizeGuid(scene.AssetGuid, out string normGuid))
                visitedGuids.Add(normGuid);

            string normCurrent = string.IsNullOrWhiteSpace(currentScenePath)
                ? null
                : NormalizeRelativePath(currentScenePath);
            if (normCurrent != null)
            {
                visitedPaths.Add(normCurrent);
                chain.Add(normCurrent);
            }
            else
            {
                chain.Add(string.IsNullOrWhiteSpace(scene.Name) ? "<Scene>" : scene.Name);
            }

            var cache = new Dictionary<string, Scene>(StringComparer.OrdinalIgnoreCase);
            SyncSceneInternal(scene, contentRoot, index, visitedGuids, visitedPaths, chain, 0, cache, result);
            return result;
        }

        private static void SyncSceneInternal(
            Scene scene,
            string contentRoot,
            AssetIdentityIndex index,
            HashSet<string> visitedGuids,
            HashSet<string> visitedPaths,
            List<string> chain,
            int depth,
            Dictionary<string, Scene> syncedSourceCache,
            SceneSyncResult result)
        {
            var groups = new Dictionary<string, List<Entity>>(StringComparer.Ordinal);
            foreach (var entity in scene.Entities)
            {
                if (entity?.SceneInstance == null) continue;
                string instId = entity.SceneInstance.InstanceId;
                if (string.IsNullOrEmpty(instId)) continue;
                if (!groups.TryGetValue(instId, out var list))
                    groups[instId] = list = new List<Entity>();
                list.Add(entity);
            }
            if (groups.Count == 0) return;

            foreach (var (instanceId, members) in groups)
            {
                var firstLink = members[0].SceneInstance;
                string srcGuid = firstLink.SourceSceneGuid;
                string srcPath = firstLink.SourceScenePath;

                var resolution = index.Resolve(srcGuid, srcPath);
                if (resolution.Kind == AssetReferenceResolutionKind.Conflict)
                {
                    result.Diagnostics.Add(new SceneSyncDiagnostic(
                        SceneSyncDiagnosticKind.GuidConflict,
                        instanceId,
                        srcGuid,
                        srcPath,
                        resolution.Diagnostic));
                    continue;
                }
                if (resolution.Kind == AssetReferenceResolutionKind.Missing ||
                    string.IsNullOrEmpty(resolution.ResolvedPath))
                {
                    result.Diagnostics.Add(new SceneSyncDiagnostic(
                        SceneSyncDiagnosticKind.MissingSource,
                        instanceId,
                        srcGuid,
                        srcPath,
                        $"子场景源缺失：path='{srcPath}', guid='{srcGuid ?? "-"}'（{resolution.Diagnostic ?? "文件不存在"}），已保留现有实体。"));
                    continue;
                }

                string resolvedPath = NormalizeRelativePath(resolution.ResolvedPath);
                if (resolution.Kind == AssetReferenceResolutionKind.ResolvedByPathFallback)
                {
                    result.Diagnostics.Add(new SceneSyncDiagnostic(
                        SceneSyncDiagnosticKind.PathFallback,
                        instanceId,
                        srcGuid,
                        resolvedPath,
                        resolution.Diagnostic ?? $"子场景通过路径回退解析：{resolvedPath}"));
                }

                string resolvedGuid = !string.IsNullOrEmpty(resolution.Guid)
                    ? resolution.Guid
                    : (index.TryGetGuid(resolvedPath, out string g) ? g : srcGuid);

                bool isCycle = visitedPaths.Contains(resolvedPath) ||
                               (!string.IsNullOrEmpty(resolvedGuid) && visitedGuids.Contains(resolvedGuid));
                if (isCycle || depth >= MaxNestingDepth)
                {
                    string reason = isCycle
                        ? $"检测到循环子场景引用：{string.Join(" -> ", chain)} -> {resolvedPath}"
                        : $"子场景嵌套深度超过上限 {MaxNestingDepth}：{string.Join(" -> ", chain)} -> {resolvedPath}";
                    result.Diagnostics.Add(new SceneSyncDiagnostic(
                        SceneSyncDiagnosticKind.CycleDetected,
                        instanceId,
                        resolvedGuid ?? srcGuid,
                        resolvedPath,
                        reason));
                    continue;
                }

                Scene loadedSource;
                if (!syncedSourceCache.TryGetValue(resolvedPath, out loadedSource))
                {
                    string fullSourcePath;
                    try
                    {
                        fullSourcePath = AssetDatabase.ContentPath(contentRoot, resolvedPath);
                    }
                    catch (Exception ex)
                    {
                        result.Diagnostics.Add(new SceneSyncDiagnostic(
                            SceneSyncDiagnosticKind.MissingSource,
                            instanceId,
                            resolvedGuid ?? srcGuid,
                            resolvedPath,
                            $"子场景路径非法：{resolvedPath}（{ex.Message}）"));
                        continue;
                    }
                    if (!File.Exists(fullSourcePath))
                    {
                        result.Diagnostics.Add(new SceneSyncDiagnostic(
                            SceneSyncDiagnosticKind.MissingSource,
                            instanceId,
                            resolvedGuid ?? srcGuid,
                            resolvedPath,
                            $"子场景源缺失：path='{resolvedPath}', guid='{resolvedGuid ?? "-"}'，已保留现有实体。"));
                        continue;
                    }

                    try
                    {
                        loadedSource = SceneCodec.Load(fullSourcePath);
                    }
                    catch (Exception ex)
                    {
                        result.Diagnostics.Add(new SceneSyncDiagnostic(
                            SceneSyncDiagnosticKind.MissingSource,
                            instanceId,
                            resolvedGuid ?? srcGuid,
                            resolvedPath,
                            $"读取子场景失败：{resolvedPath}（{ex.Message}）"));
                        continue;
                    }

                    if (!string.IsNullOrEmpty(loadedSource.AssetGuid) &&
                        visitedGuids.Contains(loadedSource.AssetGuid))
                    {
                        result.Diagnostics.Add(new SceneSyncDiagnostic(
                            SceneSyncDiagnosticKind.CycleDetected,
                            instanceId,
                            loadedSource.AssetGuid,
                            resolvedPath,
                            $"检测到循环子场景引用：{string.Join(" -> ", chain)} -> {resolvedPath}"));
                        continue;
                    }

                    // Recursively sync nested sub-scenes inside loadedSource first.
                    // Keep diagnostics from nested sync, while UpdatedEntities/UpdatedFields count only the target scene itself.
                    bool addedGuid = !string.IsNullOrEmpty(loadedSource.AssetGuid) && visitedGuids.Add(loadedSource.AssetGuid);
                    bool addedPath = visitedPaths.Add(resolvedPath);
                    chain.Add(resolvedPath);
                    var nestedResult = new SceneSyncResult();
                    try
                    {
                        SyncSceneInternal(loadedSource, contentRoot, index, visitedGuids, visitedPaths, chain, depth + 1, syncedSourceCache, nestedResult);
                    }
                    finally
                    {
                        chain.RemoveAt(chain.Count - 1);
                        if (addedPath) visitedPaths.Remove(resolvedPath);
                        if (addedGuid) visitedGuids.Remove(loadedSource.AssetGuid);
                    }
                    result.Diagnostics.AddRange(nestedResult.Diagnostics);

                    syncedSourceCache[resolvedPath] = loadedSource;
                }

                result.ResolvedSources++;
                string effectiveGuid = loadedSource.AssetGuid ?? resolvedGuid ?? srcGuid;

                var srcById = new Dictionary<string, Entity>(StringComparer.Ordinal);
                foreach (var srcE in loadedSource.Entities)
                    if (srcE != null && !string.IsNullOrEmpty(srcE.Id)) srcById[srcE.Id] = srcE;

                var srcToRuntime = new Dictionary<string, string>(StringComparer.Ordinal);
                foreach (var member in members)
                {
                    if (!string.IsNullOrEmpty(member.SceneInstance.SourceEntityId))
                        srcToRuntime[member.SceneInstance.SourceEntityId] = member.Id;
                }

                foreach (var member in members)
                {
                    var link = member.SceneInstance;
                    bool linkUpdated = false;
                    if (!string.Equals(link.SourceScenePath, resolvedPath, StringComparison.Ordinal))
                    {
                        link.SourceScenePath = resolvedPath;
                        linkUpdated = true;
                    }
                    if (!string.IsNullOrEmpty(effectiveGuid) &&
                        !string.Equals(link.SourceSceneGuid, effectiveGuid, StringComparison.OrdinalIgnoreCase))
                    {
                        link.SourceSceneGuid = effectiveGuid;
                        linkUpdated = true;
                    }

                    if (!srcById.TryGetValue(link.SourceEntityId, out var srcEntity))
                    {
                        result.Diagnostics.Add(new SceneSyncDiagnostic(
                            SceneSyncDiagnosticKind.MissingSourceEntity,
                            instanceId,
                            effectiveGuid,
                            resolvedPath,
                            $"源子场景 {resolvedPath} 中已不存在源实体 {link.SourceEntityId}，保留本地实体 {member.Name}。"));
                        continue;
                    }

                    int changedFields = SyncEntityFromSource(member, srcEntity, link, srcToRuntime);
                    if (changedFields > 0 || linkUpdated)
                    {
                        result.UpdatedEntities++;
                        result.UpdatedFields += changedFields;
                    }
                }
            }
        }

        public static bool MarkOverride(Entity entity, string overrideKey)
        {
            var link = entity?.SceneInstance;
            if (link == null || string.IsNullOrWhiteSpace(overrideKey)) return false;
            if (overrideKey.StartsWith(SceneInstanceOverrides.ComponentPrefix, StringComparison.Ordinal))
            {
                string compId = overrideKey[SceneInstanceOverrides.ComponentPrefix.Length..];
                link.RemoveOverride(SceneInstanceOverrides.ComponentRemoved(compId));
            }
            else if (overrideKey.StartsWith(SceneInstanceOverrides.ComponentRemovedPrefix, StringComparison.Ordinal))
            {
                string compId = overrideKey[SceneInstanceOverrides.ComponentRemovedPrefix.Length..];
                link.RemoveOverride(SceneInstanceOverrides.Component(compId));
            }
            else if (overrideKey.StartsWith(SceneInstanceOverrides.ScriptPrefix, StringComparison.Ordinal))
            {
                string scriptId = overrideKey[SceneInstanceOverrides.ScriptPrefix.Length..];
                link.RemoveOverride(SceneInstanceOverrides.ScriptRemoved(scriptId));
            }
            else if (overrideKey.StartsWith(SceneInstanceOverrides.ScriptRemovedPrefix, StringComparison.Ordinal))
            {
                string scriptId = overrideKey[SceneInstanceOverrides.ScriptRemovedPrefix.Length..];
                link.RemoveOverride(SceneInstanceOverrides.Script(scriptId));
            }
            return link.AddOverride(overrideKey);
        }

        public static SceneSyncResult RevertOverride(
            Scene scene,
            Entity entity,
            string overrideKey,
            string contentRoot,
            AssetIdentityIndex index = null,
            string currentScenePath = null)
        {
            ArgumentNullException.ThrowIfNull(scene);
            ArgumentNullException.ThrowIfNull(entity);
            entity.SceneInstance?.RemoveOverride(overrideKey);
            return SyncScene(scene, contentRoot, index, currentScenePath);
        }

        public static SceneSyncResult RevertAllOverrides(
            Scene scene,
            string instanceId,
            string contentRoot,
            AssetIdentityIndex index = null,
            bool keepRootPosition = true,
            string currentScenePath = null)
        {
            ArgumentNullException.ThrowIfNull(scene);
            if (string.IsNullOrWhiteSpace(instanceId))
                throw new ArgumentException("instanceId 不能为空。", nameof(instanceId));

            var members = scene.Entities
                .Where(e => e?.SceneInstance != null && string.Equals(e.SceneInstance.InstanceId, instanceId, StringComparison.Ordinal))
                .ToList();
            if (members.Count == 0) return new SceneSyncResult();

            var topRoots = FindTopLevelRoots(members);
            foreach (var member in members)
            {
                bool preservePos = keepRootPosition &&
                                   topRoots.Contains(member.Id) &&
                                   member.SceneInstance.HasOverride(SceneInstanceOverrides.TransformPosition);
                member.SceneInstance.Overrides.Clear();
                if (preservePos)
                    member.SceneInstance.AddOverride(SceneInstanceOverrides.TransformPosition);
            }
            return SyncScene(scene, contentRoot, index, currentScenePath);
        }

        /// <summary>
        /// 将指定 InstanceId 组内的实例覆盖回写到源 .scene 文件（反向重映射内部实体引用），
        /// 清除已回写的覆盖键，并对当前场景中其余同源实例触发增量同步。
        /// </summary>
        public static SceneSyncResult ApplyToSourceScene(
            Scene scene,
            string instanceId,
            string contentRoot,
            AssetIdentityIndex index = null,
            bool applyRootPosition = false,
            string currentScenePath = null)
        {
            ArgumentNullException.ThrowIfNull(scene);
            if (string.IsNullOrWhiteSpace(instanceId))
                throw new ArgumentException("instanceId 不能为空。", nameof(instanceId));
            if (string.IsNullOrWhiteSpace(contentRoot) || !Directory.Exists(contentRoot))
                throw new DirectoryNotFoundException($"内容根不存在：{contentRoot}");

            var members = scene.Entities
                .Where(e => e?.SceneInstance != null && string.Equals(e.SceneInstance.InstanceId, instanceId, StringComparison.Ordinal))
                .ToList();
            if (members.Count == 0)
                throw new InvalidOperationException($"未找到子场景实例：{instanceId}");

            index ??= AssetIdentityIndex.Build(contentRoot);
            var firstLink = members[0].SceneInstance;
            var res = index.Resolve(firstLink.SourceSceneGuid, firstLink.SourceScenePath);
            if (res.Kind == AssetReferenceResolutionKind.Conflict)
                throw new InvalidOperationException(res.Diagnostic);
            if (res.Kind == AssetReferenceResolutionKind.Missing || string.IsNullOrEmpty(res.ResolvedPath))
                throw new FileNotFoundException($"源子场景缺失，无法应用覆盖：{firstLink.SourceScenePath}", firstLink.SourceScenePath);

            string resolvedRel = NormalizeRelativePath(res.ResolvedPath);
            string fullPath = AssetDatabase.ContentPath(contentRoot, resolvedRel);
            Scene sourceScene = SceneCodec.Load(fullPath);
            if (string.IsNullOrEmpty(sourceScene.AssetGuid))
                sourceScene.AssetGuid = !string.IsNullOrEmpty(firstLink.SourceSceneGuid)
                    ? AssetMeta.NormalizeGuid(firstLink.SourceSceneGuid)
                    : AssetMeta.NewGuid();

            var srcById = new Dictionary<string, Entity>(StringComparer.Ordinal);
            foreach (var srcE in sourceScene.Entities)
                if (srcE != null && !string.IsNullOrEmpty(srcE.Id)) srcById[srcE.Id] = srcE;

            var runtimeToSrc = new Dictionary<string, string>(StringComparer.Ordinal);
            foreach (var member in members)
                runtimeToSrc[member.Id] = member.SceneInstance.SourceEntityId;

            var topRoots = FindTopLevelRoots(members);
            var applyDiagnostics = new List<SceneSyncDiagnostic>();
            foreach (var member in members)
            {
                var link = member.SceneInstance;
                if (!srcById.TryGetValue(link.SourceEntityId, out var srcEntity)) continue;

                bool isRoot = topRoots.Contains(member.Id);
                var overrides = link.NormalizedOverrides();
                string parentCompKey = SceneInstanceOverrides.Component(SceneParentLinks.ComponentId);
                bool hasUnportableParent = false;
                string unportableReason = null;
                foreach (string k in overrides)
                {
                    if (!string.Equals(k, parentCompKey, StringComparison.Ordinal)) continue;
                    if (!SceneParentLinks.TryReadParentId(member, out string extParent, out string conflict))
                    {
                        hasUnportableParent = true;
                        unportableReason = $"已跳过回写实体 '{member.Name}' 的异常父引用与关联本地变换：{conflict}";
                    }
                    else if (!string.IsNullOrEmpty(extParent) && !runtimeToSrc.ContainsKey(extParent))
                    {
                        hasUnportableParent = true;
                        unportableReason = $"已跳过回写实体 '{member.Name}' 的外部父引用 '{extParent}' 及关联本地变换：目标父实体不属于同一子场景实例，保留为当前实例级覆盖以避免污染源模板。";
                    }
                    break;
                }
                if (hasUnportableParent)
                {
                    applyDiagnostics.Add(new SceneSyncDiagnostic(
                        SceneSyncDiagnosticKind.UnportableExternalReference,
                        instanceId,
                        sourceScene.AssetGuid,
                        resolvedRel,
                        unportableReason));
                }

                var remainingOverrides = new List<string>();
                foreach (string key in overrides)
                {
                    if (key == SceneInstanceOverrides.TransformPosition && isRoot && !applyRootPosition)
                    {
                        remainingOverrides.Add(key);
                        continue;
                    }
                    // Guard B5: When an entity is reparented to an external parent (or has a conflicting parent record),
                    // skip writing back both transform.parent AND its external-parent-space local transform overrides.
                    if (hasUnportableParent &&
                        (string.Equals(key, parentCompKey, StringComparison.Ordinal) ||
                         key == SceneInstanceOverrides.TransformPosition ||
                         key == SceneInstanceOverrides.TransformRotation ||
                         key == SceneInstanceOverrides.TransformScale))
                    {
                        remainingOverrides.Add(key);
                        continue;
                    }
                    ApplySingleOverrideToSource(member, srcEntity, key, runtimeToSrc);
                }

                link.SourceSceneGuid = sourceScene.AssetGuid;
                link.SourceScenePath = resolvedRel;
                link.Overrides = remainingOverrides;
            }

            byte[] encoded = SceneCodec.Encode(sourceScene);
            AssetMeta.WriteBytesAtomic(fullPath, encoded);

            // Re-sync sibling instances in current scene against updated source.
            var syncRes = SyncScene(scene, contentRoot, AssetIdentityIndex.Build(contentRoot), currentScenePath);
            if (applyDiagnostics.Count > 0)
                syncRes.Diagnostics.InsertRange(0, applyDiagnostics);
            return syncRes;
        }

        /// <summary>解包指定 InstanceId 组：清除 SceneInstanceLink，转为完全独立的普通场景实体。</summary>
        public static int UnpackInstance(Scene scene, string instanceId)
        {
            ArgumentNullException.ThrowIfNull(scene);
            if (string.IsNullOrWhiteSpace(instanceId)) return 0;
            int count = 0;
            foreach (var entity in scene.Entities)
            {
                if (entity?.SceneInstance != null &&
                    string.Equals(entity.SceneInstance.InstanceId, instanceId, StringComparison.Ordinal))
                {
                    entity.SceneInstance = null;
                    ++count;
                }
            }
            return count;
        }

        private static int SyncEntityFromSource(
            Entity target,
            Entity source,
            SceneInstanceLink link,
            IReadOnlyDictionary<string, string> srcToRuntime)
        {
            int changed = 0;
            if (!link.HasOverride(SceneInstanceOverrides.Name) &&
                !string.Equals(target.Name, source.Name, StringComparison.Ordinal))
            {
                target.Name = source.Name;
                ++changed;
            }
            target.Transform ??= Transform.Identity();
            var srcT = source.Transform ?? Transform.Identity();
            if (!link.HasOverride(SceneInstanceOverrides.TransformPosition) && !Float3Equal(target.Transform.Position, srcT.Position))
            {
                target.Transform.Position = srcT.Position;
                ++changed;
            }
            if (!link.HasOverride(SceneInstanceOverrides.TransformRotation) && !Float3Equal(target.Transform.Rotation, srcT.Rotation))
            {
                target.Transform.Rotation = srcT.Rotation;
                ++changed;
            }
            if (!link.HasOverride(SceneInstanceOverrides.TransformScale) && !Float3Equal(target.Transform.Scale, srcT.Scale))
            {
                target.Transform.Scale = srcT.Scale;
                ++changed;
            }
            if (!link.HasOverride(SceneInstanceOverrides.MeshRenderer) && !MeshRendererEqual(target.MeshRenderer, source.MeshRenderer))
            {
                target.MeshRenderer = source.MeshRenderer?.Snapshot();
                ++changed;
            }
            if (!link.HasOverride(SceneInstanceOverrides.Camera) && !CameraEqual(target.Camera, source.Camera))
            {
                target.Camera = source.Camera?.Snapshot();
                ++changed;
            }

            // Components merge
            var nextComponents = new List<SceneComponentData>();
            var srcCompMap = new Dictionary<string, SceneComponentData>(StringComparer.Ordinal);
            foreach (var c in source.Components) srcCompMap[c.Id] = c;
            var targetCompMap = new Dictionary<string, SceneComponentData>(StringComparer.Ordinal);
            foreach (var c in target.Components) targetCompMap[c.Id] = c;

            bool compsChanged = false;
            foreach (var srcComp in source.Components)
            {
                if (link.HasOverride(SceneInstanceOverrides.ComponentRemoved(srcComp.Id)))
                {
                    if (targetCompMap.ContainsKey(srcComp.Id)) compsChanged = true;
                    continue;
                }
                if (link.HasOverride(SceneInstanceOverrides.Component(srcComp.Id)) &&
                    targetCompMap.TryGetValue(srcComp.Id, out var overriddenComp))
                {
                    nextComponents.Add(overriddenComp);
                    continue;
                }
                var remapped = RemapSingleComponent(srcComp, srcToRuntime);
                nextComponents.Add(remapped);
                if (!targetCompMap.TryGetValue(srcComp.Id, out var existing) || !ComponentEqual(existing, remapped))
                    compsChanged = true;
            }
            foreach (var targetComp in target.Components)
            {
                if (srcCompMap.ContainsKey(targetComp.Id)) continue;
                if (link.HasOverride(SceneInstanceOverrides.Component(targetComp.Id)))
                {
                    nextComponents.Add(targetComp);
                }
                else
                {
                    compsChanged = true;
                }
            }

            if (compsChanged)
            {
                target.InitializeComponents(nextComponents);
                ++changed;
            }

            // Scripts merge (mirrors component override semantics)
            var nextScripts = new List<EntityScriptData>();
            var srcScriptMap = new Dictionary<string, EntityScriptData>(StringComparer.Ordinal);
            foreach (var s in source.Scripts) srcScriptMap[s.Id] = s;
            var targetScriptMap = new Dictionary<string, EntityScriptData>(StringComparer.Ordinal);
            foreach (var s in target.Scripts) targetScriptMap[s.Id] = s;

            bool scriptsChanged = false;
            foreach (var srcScript in source.Scripts)
            {
                if (link.HasOverride(SceneInstanceOverrides.ScriptRemoved(srcScript.Id)))
                {
                    if (targetScriptMap.ContainsKey(srcScript.Id)) scriptsChanged = true;
                    continue;
                }
                if (link.HasOverride(SceneInstanceOverrides.Script(srcScript.Id)) &&
                    targetScriptMap.TryGetValue(srcScript.Id, out var overriddenScript))
                {
                    nextScripts.Add(overriddenScript);
                    continue;
                }
                var remapped = RemapSingleScript(srcScript, srcToRuntime);
                nextScripts.Add(remapped);
                if (!targetScriptMap.TryGetValue(srcScript.Id, out var existing) || !ScriptEqual(existing, remapped))
                    scriptsChanged = true;
            }
            foreach (var targetScript in target.Scripts)
            {
                if (srcScriptMap.ContainsKey(targetScript.Id)) continue;
                if (link.HasOverride(SceneInstanceOverrides.Script(targetScript.Id)))
                {
                    nextScripts.Add(targetScript);
                }
                else
                {
                    scriptsChanged = true;
                }
            }

            if (scriptsChanged)
            {
                target.InitializeScripts(nextScripts);
                ++changed;
            }
            return changed;
        }

        private static void ApplySingleOverrideToSource(
            Entity inst,
            Entity src,
            string key,
            IReadOnlyDictionary<string, string> runtimeToSrc)
        {
            bool applied = false;
            if (key == SceneInstanceOverrides.Name)
            {
                src.Name = inst.Name;
                applied = true;
            }
            else
            {
                src.Transform ??= Transform.Identity();
                var instT = inst.Transform ?? Transform.Identity();
                if (key == SceneInstanceOverrides.TransformPosition) { src.Transform.Position = instT.Position; applied = true; }
                else if (key == SceneInstanceOverrides.TransformRotation) { src.Transform.Rotation = instT.Rotation; applied = true; }
                else if (key == SceneInstanceOverrides.TransformScale) { src.Transform.Scale = instT.Scale; applied = true; }
                else if (key == SceneInstanceOverrides.MeshRenderer) { src.MeshRenderer = inst.MeshRenderer?.Snapshot(); applied = true; }
                else if (key == SceneInstanceOverrides.Camera) { src.Camera = inst.Camera?.Snapshot(); applied = true; }
                else if (key.StartsWith(SceneInstanceOverrides.ComponentPrefix, StringComparison.Ordinal))
                {
                    string compId = key[SceneInstanceOverrides.ComponentPrefix.Length..];
                    var instComp = inst.FindComponent(compId);
                    if (instComp != null)
                    {
                        var remapped = RemapSingleComponent(instComp, runtimeToSrc);
                        var updated = src.Components.Where(c => !string.Equals(c.Id, compId, StringComparison.Ordinal)).Append(remapped);
                        src.InitializeComponents(updated);
                        applied = true;
                    }
                }
                else if (key.StartsWith(SceneInstanceOverrides.ComponentRemovedPrefix, StringComparison.Ordinal))
                {
                    string compId = key[SceneInstanceOverrides.ComponentRemovedPrefix.Length..];
                    var updated = src.Components.Where(c => !string.Equals(c.Id, compId, StringComparison.Ordinal));
                    src.InitializeComponents(updated);
                    applied = true;
                }
                else if (key.StartsWith(SceneInstanceOverrides.ScriptPrefix, StringComparison.Ordinal))
                {
                    string scriptId = key[SceneInstanceOverrides.ScriptPrefix.Length..];
                    var instScript = inst.FindScript(scriptId);
                    if (instScript != null)
                    {
                        var remapped = RemapSingleScript(instScript, runtimeToSrc);
                        src.SetRawScript(scriptId, remapped);
                        applied = true;
                    }
                }
                else if (key.StartsWith(SceneInstanceOverrides.ScriptRemovedPrefix, StringComparison.Ordinal))
                {
                    string scriptId = key[SceneInstanceOverrides.ScriptRemovedPrefix.Length..];
                    src.SetRawScript(scriptId, null);
                    applied = true;
                }
            }
            // If the target source entity is itself a nested sub-scene instance (e.g. Level -> Room -> Crate),
            // preserve the applied override on the intermediate template so subsequent recursive SyncScene
            // does not overwrite it back from the upstream source.
            if (applied && src.SceneInstance != null)
                MarkOverride(src, key);
        }

        private static HashSet<string> FindTopLevelRoots(IReadOnlyList<Entity> entities)
        {
            var idSet = new HashSet<string>(StringComparer.Ordinal);
            foreach (var e in entities)
                if (e != null && !string.IsNullOrEmpty(e.Id)) idSet.Add(e.Id);

            var roots = new HashSet<string>(StringComparer.Ordinal);
            foreach (var e in entities)
            {
                if (e == null || string.IsNullOrEmpty(e.Id)) continue;
                if (!ReferencesAnyId(e, idSet, e.Id))
                    roots.Add(e.Id);
            }
            if (roots.Count == 0 && entities.Count > 0 && entities[0] != null && !string.IsNullOrEmpty(entities[0].Id))
                roots.Add(entities[0].Id);
            return roots;
        }

        private static bool ReferencesAnyId(Entity entity, HashSet<string> candidateIds, string selfId)
        {
            foreach (var comp in entity.Components)
            {
                if (JsonContainsAnyId(comp.Data, candidateIds, selfId))
                    return true;
            }
            foreach (var script in entity.Scripts)
            {
                if (JsonContainsAnyId(script.Fields, candidateIds, selfId))
                    return true;
            }
            return false;
        }

        private static bool JsonContainsAnyId(JsonElement element, HashSet<string> candidateIds, string selfId)
        {
            switch (element.ValueKind)
            {
                case JsonValueKind.String:
                    string s = element.GetString();
                    return !string.IsNullOrEmpty(s) && !string.Equals(s, selfId, StringComparison.Ordinal) && candidateIds.Contains(s);
                case JsonValueKind.Object:
                    foreach (var prop in element.EnumerateObject())
                        if (JsonContainsAnyId(prop.Value, candidateIds, selfId)) return true;
                    return false;
                case JsonValueKind.Array:
                    foreach (var item in element.EnumerateArray())
                        if (JsonContainsAnyId(item, candidateIds, selfId)) return true;
                    return false;
                default:
                    return false;
            }
        }

        private static IEnumerable<SceneComponentData> RemapComponents(
            IReadOnlyList<SceneComponentData> components,
            IReadOnlyDictionary<string, string> idMap)
        {
            foreach (var comp in components)
                yield return RemapSingleComponent(comp, idMap);
        }

        private static SceneComponentData RemapSingleComponent(
            SceneComponentData comp,
            IReadOnlyDictionary<string, string> idMap)
        {
            if (idMap.Count == 0) return comp;
            bool changed = false;
            var buffer = new ArrayBufferWriter<byte>();
            using (var writer = new Utf8JsonWriter(buffer))
            {
                WriteRemappedJson(writer, comp.Data, idMap, ref changed);
            }
            if (!changed) return comp;
            using var doc = JsonDocument.Parse(buffer.WrittenMemory);
            return new SceneComponentData(comp.Id, comp.Version, doc.RootElement);
        }

        private static void WriteRemappedJson(
            Utf8JsonWriter writer,
            JsonElement element,
            IReadOnlyDictionary<string, string> idMap,
            ref bool changed)
        {
            switch (element.ValueKind)
            {
                case JsonValueKind.String:
                    string raw = element.GetString();
                    if (raw != null && idMap.TryGetValue(raw, out string mapped))
                    {
                        writer.WriteStringValue(mapped);
                        if (!string.Equals(raw, mapped, StringComparison.Ordinal)) changed = true;
                    }
                    else
                    {
                        writer.WriteStringValue(raw);
                    }
                    break;
                case JsonValueKind.Object:
                    writer.WriteStartObject();
                    foreach (var prop in element.EnumerateObject())
                    {
                        writer.WritePropertyName(prop.Name);
                        WriteRemappedJson(writer, prop.Value, idMap, ref changed);
                    }
                    writer.WriteEndObject();
                    break;
                case JsonValueKind.Array:
                    writer.WriteStartArray();
                    foreach (var item in element.EnumerateArray())
                        WriteRemappedJson(writer, item, idMap, ref changed);
                    writer.WriteEndArray();
                    break;
                default:
                    element.WriteTo(writer);
                    break;
            }
        }

        private static string NormalizeRelativePath(string path) =>
            (path ?? string.Empty).Trim().Replace('\\', '/').TrimStart('/');

        private static bool Float3Equal(float3 a, float3 b) =>
            BitConverter.SingleToInt32Bits(a.x) == BitConverter.SingleToInt32Bits(b.x) &&
            BitConverter.SingleToInt32Bits(a.y) == BitConverter.SingleToInt32Bits(b.y) &&
            BitConverter.SingleToInt32Bits(a.z) == BitConverter.SingleToInt32Bits(b.z);

        private static bool CameraEqual(Camera a, Camera b)
        {
            if (ReferenceEquals(a, b)) return true;
            if (a == null || b == null) return false;
            return BitConverter.SingleToInt32Bits(a.VerticalFovDegrees) == BitConverter.SingleToInt32Bits(b.VerticalFovDegrees) &&
                   BitConverter.SingleToInt32Bits(a.NearClip) == BitConverter.SingleToInt32Bits(b.NearClip) &&
                   BitConverter.SingleToInt32Bits(a.FarClip) == BitConverter.SingleToInt32Bits(b.FarClip);
        }

        private static bool MeshRendererEqual(MeshRenderer a, MeshRenderer b)
        {
            if (ReferenceEquals(a, b)) return true;
            if (a == null || b == null) return false;
            if (!string.Equals(a.ShaderPath, b.ShaderPath, StringComparison.Ordinal) ||
                !string.Equals(a.ShaderGuid, b.ShaderGuid, StringComparison.Ordinal) ||
                !string.Equals(a.MeshPath, b.MeshPath, StringComparison.Ordinal) ||
                !string.Equals(a.MeshGuid, b.MeshGuid, StringComparison.Ordinal) ||
                !Float3Equal(a.Color, b.Color))
                return false;
            if (a.Vertices == null && b.Vertices == null) return true;
            if (a.Vertices == null || b.Vertices == null || a.Vertices.Length != b.Vertices.Length) return false;
            for (int i = 0; i < a.Vertices.Length; ++i)
                if (BitConverter.SingleToInt32Bits(a.Vertices[i]) != BitConverter.SingleToInt32Bits(b.Vertices[i]))
                    return false;
            return true;
        }

        private static IEnumerable<EntityScriptData> RemapScripts(
            IReadOnlyList<EntityScriptData> scripts,
            IReadOnlyDictionary<string, string> idMap)
        {
            foreach (var script in scripts)
                yield return RemapSingleScript(script, idMap);
        }

        private static EntityScriptData RemapSingleScript(
            EntityScriptData script,
            IReadOnlyDictionary<string, string> idMap)
        {
            if (idMap.Count == 0) return script;
            bool changed = false;
            var buffer = new ArrayBufferWriter<byte>();
            using (var writer = new Utf8JsonWriter(buffer))
            {
                WriteRemappedJson(writer, script.Fields, idMap, ref changed);
            }
            if (!changed) return script;
            using var doc = JsonDocument.Parse(buffer.WrittenMemory);
            return new EntityScriptData(script.Id, script.Enabled, doc.RootElement);
        }

        private static bool ComponentEqual(SceneComponentData a, SceneComponentData b) =>
            a.Version == b.Version &&
            string.Equals(a.Id, b.Id, StringComparison.Ordinal) &&
            string.Equals(a.Data.GetRawText(), b.Data.GetRawText(), StringComparison.Ordinal);

        private static bool ScriptEqual(EntityScriptData a, EntityScriptData b) =>
            a.Enabled == b.Enabled &&
            string.Equals(a.Id, b.Id, StringComparison.Ordinal) &&
            string.Equals(a.Fields.GetRawText(), b.Fields.GetRawText(), StringComparison.Ordinal);
    }
}
