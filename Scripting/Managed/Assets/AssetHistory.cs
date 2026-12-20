using System;
using System.Collections.Generic;
using System.Runtime.CompilerServices;
using System.Text.Json;
using Scripting.Generated.Bindings.CsScript;

namespace Scripting.Managed.Assets;

public sealed partial class AssetDatabase
{
    // Includes selected sources that have never had a registry slot. A forgotten viewer cannot pin its project.
    internal static readonly ConditionalWeakTable<AssetDocument, IResourceRegistry> OpenDocuments = new();

    public sealed partial class AssetDocument
    {
        private sealed record EditStep(string Field, byte[] Before, byte[] After);
        private sealed record Gesture(string Field, byte[] Before, JsonElement Data);

        private readonly List<EditStep> history = new();
        private int cursor;
        private Gesture drag;
        public int UndoCount => cursor;
        public int RedoCount => history.Count - cursor;
        public string ContinuousField => drag?.Field;

        private void RequireSettled()
        {
            if (drag != null) throw new InvalidOperationException("请先完成当前调整");
        }

        private void Record(string field, byte[] before)
        {
            if (before.AsSpan().SequenceEqual(current)) return;
            history.RemoveRange(cursor, RedoCount);
            history.Add(new EditStep(field, before, current));
            ++cursor;
        }

        private bool Edit(string field, byte[] candidate)
        {
            RequireSettled();
            var before = current;
            if (!Publish(candidate)) return false;
            Record(field, before);
            return true;
        }

        public bool Undo()
        {
            lock (SceneIO)
            {
                RequireSettled();
                if (cursor == 0 || !Publish(history[cursor - 1].Before)) return false;
                --cursor;
                return true;
            }
        }

        public bool Redo()
        {
            lock (SceneIO)
            {
                RequireSettled();
                if (RedoCount == 0 || !Publish(history[cursor].After)) return false;
                ++cursor;
                return true;
            }
        }

        public void PreviewField(string field, JsonElement value)
        {
            lock (SceneIO)
            {
                if (drag != null && drag.Field != field) RequireSettled();
                var start = drag ?? new Gesture(field, current, Data);
                if (Publish(Codec.WithField(current, field, value))) drag = start;
            }
        }

        public void EndContinuous(bool cancel)
        {
            lock (SceneIO)
            {
                if (drag == null) return;
                if (cancel) Publish(drag.Before);
                else Record(drag.Field, drag.Before);
                drag = null;
            }
        }

        internal void ValidateForReload()
        {
            var validated = new HashSet<byte[]>();
            void Check(byte[] bytes, string location)
            {
                if (!validated.Add(bytes)) return;
                try
                {
                    var next = GeneratedAssetCodec.Decode(bytes, Key, out var codec);
                    if (codec.Extension == null || !Key.EndsWith(codec.Extension, StringComparison.OrdinalIgnoreCase))
                        throw new InvalidOperationException("候选版本的后缀不兼容");
                    if (!next.Serialize().AsSpan().SequenceEqual(bytes))
                        throw new InvalidOperationException("候选版本无法稳定往返");
                }
                catch (Exception ex) { throw new AssetFormatException(Key, location + " " + ex.Message, ex); }
            }

            Check(current, registration == 0 ? "未登记的文档" : "当前值");
            Check(baseline, "保存点");
            if (drag != null) Check(drag.Before, "调整起点");
            for (int i = 0; i < history.Count; ++i)
            {
                var step = history[i];
                string location = (i < cursor ? "undo" : "redo") + "[" + i + "] " + (step.Field ?? "恢复");
                Check(step.Before, location);
                Check(step.After, location);
            }
        }

        internal byte[] ReloadValue => drag?.Before ?? current;
        internal void CheckPreview(byte[] actual)
        {
            if (!actual.AsSpan().SequenceEqual(current))
                throw new AssetFormatException(Key, "编辑预览已由其他使用者修改");
        }

        internal void CheckPrepared(GameResourceSlot slot, byte[] prepared)
        {
            CheckPreview(slot.Payload.Serialize());
            var state = db.RegisteredValue(Key);
            if (state.Id != registration || state.Slot != slot || !prepared.AsSpan().SequenceEqual(ReloadValue))
                throw new AssetFormatException(Key, "候选脚本改变了编辑中的登记或内容");
        }

        internal void OnPublished(GameResourceSlot slot)
        {
            if (drag == null) return;
            if (!current.AsSpan().SequenceEqual(drag.Before))
            {
                ++Revision;
                ++slot.Revision;
            }
            current = drag.Before;
            Data = drag.Data;
            drag = null;
        }
    }
}
