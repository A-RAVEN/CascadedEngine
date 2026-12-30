using System;
using System.Collections.Generic;

namespace Scripting.Managed.Scene
{
    /// <summary>子场景实例覆盖键规范（维度无关，2D/3D 共用）。</summary>
    public static class SceneInstanceOverrides
    {
        public const string Name = "name";
        public const string TransformPosition = "transform.position";
        public const string TransformRotation = "transform.rotation";
        public const string TransformScale = "transform.scale";
        public const string MeshRenderer = "meshRenderer";
        public const string Camera = "camera";
        public const string ComponentPrefix = "component:";
        public const string ComponentRemovedPrefix = "component-removed:";
        public const string ScriptPrefix = "script:";
        public const string ScriptRemovedPrefix = "script-removed:";

        public static string Component(string componentId)
        {
            if (string.IsNullOrWhiteSpace(componentId))
                throw new ArgumentException("Component id cannot be empty.", nameof(componentId));
            return ComponentPrefix + componentId;
        }

        public static string ComponentRemoved(string componentId)
        {
            if (string.IsNullOrWhiteSpace(componentId))
                throw new ArgumentException("Component id cannot be empty.", nameof(componentId));
            return ComponentRemovedPrefix + componentId;
        }

        public static string Script(string scriptId)
        {
            if (string.IsNullOrWhiteSpace(scriptId))
                throw new ArgumentException("Script id cannot be empty.", nameof(scriptId));
            return ScriptPrefix + scriptId;
        }

        public static string ScriptRemoved(string scriptId)
        {
            if (string.IsNullOrWhiteSpace(scriptId))
                throw new ArgumentException("Script id cannot be empty.", nameof(scriptId));
            return ScriptRemovedPrefix + scriptId;
        }
    }

    /// <summary>
    /// 统一 .scene 实体集合模型下的子场景实例关联（3D-09）：
    /// 记录来源 .scene 的双写稳定身份（GUID + 内容根相对路径）、同次实例化共享的 InstanceId、
    /// 对应的源实体 Entity.Id，以及本实例相对源模板的字段覆盖清单。
    /// </summary>
    public sealed class SceneInstanceLink
    {
        public string SourceSceneGuid;
        public string SourceScenePath = string.Empty;
        public string InstanceId = string.Empty;
        public string SourceEntityId = string.Empty;
        public List<string> Overrides = new List<string>();

        public SceneInstanceLink Snapshot()
        {
            return new SceneInstanceLink
            {
                SourceSceneGuid = SourceSceneGuid,
                SourceScenePath = SourceScenePath,
                InstanceId = InstanceId,
                SourceEntityId = SourceEntityId,
                Overrides = Overrides != null ? new List<string>(Overrides) : new List<string>()
            };
        }

        public bool HasOverride(string key)
        {
            if (string.IsNullOrEmpty(key) || Overrides == null) return false;
            foreach (string item in Overrides)
                if (string.Equals(item, key, StringComparison.Ordinal)) return true;
            return false;
        }

        public bool AddOverride(string key)
        {
            if (string.IsNullOrWhiteSpace(key)) return false;
            Overrides ??= new List<string>();
            if (HasOverride(key)) return false;
            Overrides.Add(key);
            Overrides.Sort(StringComparer.Ordinal);
            return true;
        }

        public bool RemoveOverride(string key)
        {
            if (string.IsNullOrEmpty(key) || Overrides == null) return false;
            return Overrides.RemoveAll(item => string.Equals(item, key, StringComparison.Ordinal)) > 0;
        }

        internal List<string> NormalizedOverrides()
        {
            var set = new SortedSet<string>(StringComparer.Ordinal);
            if (Overrides != null)
            {
                foreach (string item in Overrides)
                    if (!string.IsNullOrWhiteSpace(item)) set.Add(item);
            }
            return new List<string>(set);
        }
    }
}
