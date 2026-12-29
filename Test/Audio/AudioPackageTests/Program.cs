using System;
using System.IO;
using System.Numerics;
using System.Text.Json;
using Cascaded.Audio;
using Scripting.Managed.Assets;
using Scripting.Managed.Scene;
using SceneModel = Scripting.Managed.Scene.Scene;

internal static class Program
{
    private static void Require(bool cond, string msg)
    {
        if (!cond) throw new InvalidOperationException("AudioPackageTests: " + msg);
    }

    private static string TempDir()
    {
        string d = Path.Combine(Path.GetTempPath(), "cascaded-audio-pkg-tests-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(d);
        return d;
    }

    private static void WriteWav(string path, int sampleRate, int channels, int frames, float freqHz, float amp = 0.5f)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(path));
        using var fs = new FileStream(path, FileMode.Create, FileAccess.Write, FileShare.None);
        using var bw = new BinaryWriter(fs);
        int dataBytes = frames * channels * 2;
        bw.Write(System.Text.Encoding.ASCII.GetBytes("RIFF"));
        bw.Write(36 + dataBytes);
        bw.Write(System.Text.Encoding.ASCII.GetBytes("WAVE"));
        bw.Write(System.Text.Encoding.ASCII.GetBytes("fmt "));
        bw.Write(16);
        bw.Write((short)1);
        bw.Write((short)channels);
        bw.Write(sampleRate);
        bw.Write(sampleRate * channels * 2);
        bw.Write((short)(channels * 2));
        bw.Write((short)16);
        bw.Write(System.Text.Encoding.ASCII.GetBytes("data"));
        bw.Write(dataBytes);
        for (int i = 0; i < frames; ++i)
        {
            float s = amp * MathF.Sin(2f * MathF.PI * freqHz * i / sampleRate);
            short q = (short)Math.Clamp(s * 32767f, -32767f, 32767f);
            for (int c = 0; c < channels; ++c) bw.Write(q);
        }
    }

    private static (float L, float R) StereoRms(float[] buf, int startFrame = 0)
    {
        int total = buf.Length / 2;
        double sumL = 0, sumR = 0;
        int n = Math.Max(1, total - startFrame);
        for (int i = startFrame; i < total; ++i)
        {
            sumL += buf[i * 2] * buf[i * 2];
            sumR += buf[i * 2 + 1] * buf[i * 2 + 1];
        }
        return ((float)Math.Sqrt(sumL / n), (float)Math.Sqrt(sumR / n));
    }

    private static void Main()
    {
        TestImporterAndMetaSettings();
        TestSoundCueCooldownMaxInstancesAndSnapshot();
        TestMoveTrackingNestedSubSceneAndPlayIsolation();
        TestDeviceLifecycleAndRepeatedDispose();
        Console.WriteLine("PASS: AudioPackageTests (CAAU importer & .meta, SoundCue rules, Snapshot DSP, 3D-08 move tracking, 3D-09 sub-scene audio, Play/Pause/Stop isolation)");
    }

    private static void TestImporterAndMetaSettings()
    {
        string root = TempDir();
        try
        {
            string content = Path.Combine(root, "CAResources");
            string products = Path.Combine(root, "CAAssets");
            Directory.CreateDirectory(content);
            Directory.CreateDirectory(products);

            string shortWav = Path.Combine(content, "Audio", "Step.wav");
            string longWav = Path.Combine(content, "Audio", "Theme.wav");
            WriteWav(shortWav, 22050, 2, 11025, 440f);
            WriteWav(longWav, 24000, 1, 24000 * 6, 220f);

            // Without .meta: ReadImportSettings must NOT write a .meta file to disk.
            var defSettings = AudioSourceImporter.ReadImportSettings(shortWav);
            Require(defSettings.LoadMode == AudioLoadMode.Auto && !File.Exists(AssetMeta.MetaPathFor(shortWav)),
                "ReadImportSettings must stay strictly read-only when .meta is absent");

            // Write .meta with import section (3D-08 compatible) forcing mono + 48kHz Preload
            string guid = AssetMeta.NewGuid();
            File.WriteAllText(AssetMeta.MetaPathFor(shortWav), JsonSerializer.Serialize(new
            {
                formatVersion = 1,
                guid,
                import = new { loadMode = "preload", forceMono = true, targetSampleRate = 48000 }
            }));

            string stepAud = AudioSourceImporter.EnsureImported(content, products, "Audio/Step.wav");
            string themeAud = AudioSourceImporter.EnsureImported(content, products, "Audio/Theme.wav");
            Require(stepAud == "Audio/Step.aud" && themeAud == "Audio/Theme.aud", "Mirror .aud path mismatch");

            var stepHdr = AudioSourceImporter.ReadHeader(Path.Combine(products, "Audio", "Step.aud"));
            Require(stepHdr.FormatVersion == 1 && stepHdr.LoadMode == (byte)AudioLoadMode.Preload &&
                    stepHdr.SampleRate == 48000 && stepHdr.Channels == 1 && stepHdr.Encoding == (byte)AudioEncoding.PcmFloat32,
                "Step.aud header did not honor .meta import settings");

            var themeHdr = AudioSourceImporter.ReadHeader(Path.Combine(products, "Audio", "Theme.aud"));
            Require(themeHdr.LoadMode == (byte)AudioLoadMode.Stream && themeHdr.TotalFrames == 24000UL * 6UL,
                "Long Theme.wav should auto-select Stream load mode");

            // Corrupt WAV must throw InvalidDataException with path info
            string corrupt = Path.Combine(content, "Audio", "Bad.wav");
            File.WriteAllText(corrupt, "not a wav file");
            bool threw = false;
            try { AudioSourceImporter.ImportFile(content, products, "Audio/Bad.wav"); }
            catch (InvalidDataException ex) when (ex.Message.Contains("Bad.wav")) { threw = true; }
            Require(threw, "Corrupt WAV import must throw InvalidDataException naming file");
        }
        finally
        {
            Directory.Delete(root, true);
        }
    }

    private static void TestSoundCueCooldownMaxInstancesAndSnapshot()
    {
        string root = TempDir();
        try
        {
            string content = Path.Combine(root, "CAResources");
            string products = Path.Combine(root, "CAAssets");
            Directory.CreateDirectory(content);
            Directory.CreateDirectory(products);

            WriteWav(Path.Combine(content, "Audio", "HitA.wav"), 48000, 1, 24000, 4000f, 0.5f);
            WriteWav(Path.Combine(content, "Audio", "HitB.wav"), 48000, 1, 24000, 4000f, 0.5f);

            var cue = new SoundCueAsset
            {
                Clips = new[] { "Audio/HitA.wav", "Audio/HitB.wav" },
                Bus = AudioBus.Sfx,
                Volume = 0.8f,
                VolumeJitter = 0.05f,
                Pitch = 1.0f,
                PitchJitter = 0.05f,
                Spatial = false,
                CooldownSeconds = 0.20f,
                MaxInstances = 2
            };
            // Verify AssetGenerator codec round-trip + 3D-08 assetGuid header compatibility
            string cueGuid = AssetMeta.NewGuid();
            byte[] encoded = SoundCueAsset.GeneratedCodec.Encode(cue, cueGuid);
            var decoded = (SoundCueAsset)GeneratedAssetCodec.Decode(encoded, "Hit.cue");
            Require(decoded.Clips.Length == 2 && Math.Abs(decoded.CooldownSeconds - 0.20f) < 1e-4f && decoded.MaxInstances == 2,
                "SoundCueAsset GeneratedCodec round-trip mismatch");

            using var rt = new AudioEngineRuntime(AudioDeviceMode.Offline, randomSeed: 42);
            uint v1 = rt.PlayCue("Audio/Hit.cue", decoded, content, products);
            uint vBlockedCooldown = rt.PlayCue("Audio/Hit.cue", decoded, content, products);
            Require(v1 != 0 && vBlockedCooldown == 0, "Immediate second trigger within 0.20s cooldown must be blocked");

            float[] buf = new float[2048 * 2];
            rt.RenderOffline(buf); // ~42ms
            rt.AdvanceClock(0.25); // past cooldown
            uint v2 = rt.PlayCue("Audio/Hit.cue", decoded, content, products);
            Require(v2 != 0, "Trigger after cooldown must succeed");
            rt.RenderOffline(buf);

            rt.AdvanceClock(0.25); // past cooldown, but 2 active instances already playing -> MaxInstances=2 must block 3rd!
            uint vBlockedMax = rt.PlayCue("Audio/Hit.cue", decoded, content, products);
            Require(vBlockedMax == 0, "Third concurrent trigger must be blocked by MaxInstances=2");

            // Mixer snapshot with aggressive MasterLowPassHz must attenuate 4kHz signal
            var openRms = StereoRms(buf, 256);
            var muffled = new AudioMixerSnapshotAsset { MasterGain = 1.0f, SfxGain = 1.0f, MasterLowPassHz = 400.0f };
            byte[] snapBytes = AudioMixerSnapshotAsset.GeneratedCodec.Encode(muffled);
            var decodedSnap = (AudioMixerSnapshotAsset)GeneratedAssetCodec.Decode(snapBytes, "Muffled.mix");
            rt.ApplySnapshot(decodedSnap);
            rt.RenderOffline(buf);
            rt.RenderOffline(buf);
            var muffledRms = StereoRms(buf, 256);
            Require(openRms.L > 0.1f && muffledRms.L < openRms.L * 0.2f,
                $"MixerSnapshot MasterLowPassHz=400Hz did not attenuate 4kHz tone (open={openRms.L}, muffled={muffledRms.L})");
        }
        finally
        {
            Directory.Delete(root, true);
        }
    }

    private static void TestMoveTrackingNestedSubSceneAndPlayIsolation()
    {
        string root = TempDir();
        try
        {
            string content = Path.Combine(root, "CAResources");
            string products = Path.Combine(root, "CAAssets");
            Directory.CreateDirectory(Path.Combine(content, "Audio"));
            Directory.CreateDirectory(Path.Combine(content, "AudioMoved"));
            Directory.CreateDirectory(Path.Combine(content, "Prefabs"));
            Directory.CreateDirectory(products);

            WriteWav(Path.Combine(content, "Audio", "Hum.wav"), 48000, 1, 24000, 440f, 0.5f);
            string cueRel = "Audio/Hum.cue";
            string cueGuid = AssetMeta.NewGuid();
            var cue = new SoundCueAsset { Clips = new[] { "Audio/Hum.wav" }, Bus = AudioBus.Sfx, Loop = true, Spatial = true };
            File.WriteAllBytes(Path.Combine(content, "Audio", "Hum.cue"), SoundCueAsset.GeneratedCodec.Encode(cue, cueGuid));

            var registry = new SceneComponentRegistry();
            AudioSceneComponents.Register(registry);

            // Build reusable sub-scene Prefabs/Speaker.scene with audio.source referencing Hum.cue by dual-write GUID+path
            var speakerScene = SceneModel.Create("Speaker");
            speakerScene.AssetGuid = AssetMeta.NewGuid();
            var spk = speakerScene.AddEntity("Speaker");
            spk.AddComponent(new AudioSourceComponent
            {
                Cue = AssetRef<SoundCueAsset>.FromKeyAndGuid(cueRel, cueGuid),
                PlayOnStart = true,
                Loop = true,
                Spatial = true,
                Volume = 0.8f
            }, registry);
            SceneCodec.Save(speakerScene, Path.Combine(content, "Prefabs", "Speaker.scene"));

            // Move & rename Hum.cue -> AudioMoved/HumV2.cue on disk (3D-08 stable GUID tracking!)
            File.Move(Path.Combine(content, "Audio", "Hum.cue"), Path.Combine(content, "AudioMoved", "HumV2.cue"));

            // Instantiate Speaker.scene into Level.scene (3D-09 unified .scene instancing!)
            var editorDoc = SceneModel.Create("Level");
            editorDoc.AssetGuid = AssetMeta.NewGuid();
            var cam = editorDoc.AddEntity("Listener");
            cam.AddComponent(new AudioListenerComponent { Active = true, MasterGain = 1.0f }, registry);
            SceneInstancing.Instantiate(editorDoc, speakerScene, "Prefabs/Speaker.scene", SceneValues.Vec(4, 0, 0), content);

            // Snapshot for Play isolation (just like EditorScenePlay)
            string docPath = Path.Combine(root, "Level.scene");
            SceneCodec.Save(editorDoc, docPath);
            byte[] docBytesBefore = File.ReadAllBytes(docPath);
            var playCopy = SceneCodec.Load(docPath);

            using var rt = new AudioEngineRuntime(AudioDeviceMode.Offline);
            using (var world = new AudioSceneWorld(rt, playCopy, registry, content, products))
            {
                world.Update(0.016, paused: false);
                float[] buf = new float[2048 * 2];
                rt.RenderOffline(buf);
                var (rmsL, rmsR) = StereoRms(buf, 512);
                Require(rmsR > rmsL * 3.0f && rmsR > 0.05f,
                    $"Sub-scene speaker at (+4,0,0) via moved GUID cue must pan right (L={rmsL}, R={rmsR})");

                // Pause -> silence
                world.Update(0.016, paused: true);
                rt.RenderOffline(buf);
                rt.RenderOffline(buf);
                var (pL, pR) = StereoRms(buf, 512);
                Require(pL < 1e-4f && pR < 1e-4f, "Paused AudioSceneWorld must silence output");
            }
            // After AudioSceneWorld.Dispose() (Play Stop): voices must fade out & release cleanly; editorDoc untouched!
            float[] afterStop = new float[2048 * 2];
            rt.RenderOffline(afterStop);
            rt.RenderOffline(afterStop);
            var st = rt.GetStats();
            Require(st.ActiveVoices == 0 && st.VirtualVoices == 0, $"Active voices leaked after Stop: {st.ActiveVoices}");
            string docPathAfter = Path.Combine(root, "LevelAfter.scene");
            SceneCodec.Save(editorDoc, docPathAfter);
            byte[] docBytesAfter = File.ReadAllBytes(docPathAfter);
            Require(docBytesBefore.AsSpan().SequenceEqual(docBytesAfter), "Play audio session mutated editor scene document!");
        }
        finally
        {
            Directory.Delete(root, true);
        }
    }

    private static void TestDeviceLifecycleAndRepeatedDispose()
    {
        for (int i = 0; i < 4; ++i)
        {
            using var nullRt = new AudioEngineRuntime(AudioDeviceMode.Null);
            Require(nullRt.ActualDeviceMode == AudioDeviceMode.Null, "NullDevice mode mismatch");
            using var offRt = new AudioEngineRuntime(AudioDeviceMode.Offline);
            Require(offRt.ActualDeviceMode == AudioDeviceMode.Offline, "Offline mode mismatch");
        }
    }
}
