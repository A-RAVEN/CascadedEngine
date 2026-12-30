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
        TestSameFrameMaxInstancesAndCooldownRollback();
        TestAudioSceneWorldPartialStartupAndSnapshotPreservation();
        TestDeviceLifecycleAndRepeatedDispose();
        TestSamplePhysicsSandboxCuesDecodeAndAudible();
        TestAudioAutoReimportAndHotReload();
        Console.WriteLine("PASS: AudioPackageTests (CAAU importer & .meta, SoundCue rules, same-frame MaxInstances, partial startup survival, Snapshot preservation, 3D-08 move tracking, 3D-09 sub-scene audio, Play/Pause/Stop isolation, PhysicsSandbox3D real .cue decode & audible level, AudioAutoReimporter + AssetHotReloadHub)");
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

    private static void TestSameFrameMaxInstancesAndCooldownRollback()
    {
        string root = TempDir();
        try
        {
            string content = Path.Combine(root, "CAResources");
            string products = Path.Combine(root, "CAAssets");
            Directory.CreateDirectory(content);
            Directory.CreateDirectory(products);

            WriteWav(Path.Combine(content, "Audio", "Ping.wav"), 48000, 1, 24000, 880f, 0.5f);

            var sameFrameCue = new SoundCueAsset
            {
                Clips = new[] { "Audio/Ping.wav" },
                Bus = AudioBus.Sfx,
                CooldownSeconds = 0.0f,
                MaxInstances = 1,
                Spatial = false
            };

            using var rt = new AudioEngineRuntime(AudioDeviceMode.Offline, randomSeed: 7);
            uint v1 = rt.PlayCue("Audio/Ping.cue", sameFrameCue, content, products);
            uint v2SameFrame = rt.PlayCue("Audio/Ping.cue", sameFrameCue, content, products);
            Require(v1 != 0 && v2SameFrame == 0,
                $"Same-frame rapid PlayCue violated MaxInstances=1 (v1={v1}, v2={v2SameFrame})");

            // Explicitly stopping v1 must immediately release the MaxInstances slot
            rt.StopVoice(v1);
            uint v3AfterStop = rt.PlayCue("Audio/Ping.cue", sameFrameCue, content, products);
            Require(v3AfterStop != 0, "PlayCue after StopVoice should succeed when MaxInstances=1");

            // Failure must NOT poison cooldown timer: trigger missing clip with 10s cooldown, then provide file and retry immediately.
            var missingCue = new SoundCueAsset
            {
                Clips = new[] { "Audio/LateCreated.wav" },
                Bus = AudioBus.Sfx,
                CooldownSeconds = 10.0f,
                MaxInstances = 2,
                Spatial = false
            };
            bool threw = false;
            try { rt.PlayCue("Audio/Late.cue", missingCue, content, products); }
            catch (FileNotFoundException) { threw = true; }
            Require(threw, "Missing WAV clip in PlayCue must throw FileNotFoundException");

            WriteWav(Path.Combine(content, "Audio", "LateCreated.wav"), 48000, 1, 12000, 660f, 0.5f);
            uint vRecovered = rt.PlayCue("Audio/Late.cue", missingCue, content, products);
            Require(vRecovered != 0, "Failed PlayCue poisoned CooldownSeconds and blocked subsequent valid trigger");

            // UnloadClip wrapper must evict cached clip and allow reload cleanly
            uint cId = rt.LoadOrImportClip(content, products, "Audio/Ping.wav");
            rt.UnloadClip(cId);
            float[] buf = new float[512 * 2];
            rt.RenderOffline(buf);
            uint cIdReloaded = rt.LoadOrImportClip(content, products, "Audio/Ping.wav");
            Require(cIdReloaded != 0 && cIdReloaded != cId, "UnloadClip did not evict clip cache for clean reload");
        }
        finally
        {
            Directory.Delete(root, true);
        }
    }

    private static void TestAudioSceneWorldPartialStartupAndSnapshotPreservation()
    {
        string root = TempDir();
        try
        {
            string content = Path.Combine(root, "CAResources");
            string products = Path.Combine(root, "CAAssets");
            Directory.CreateDirectory(Path.Combine(content, "Audio"));
            Directory.CreateDirectory(products);

            WriteWav(Path.Combine(content, "Audio", "HiTone.wav"), 48000, 1, 24000, 4000f, 0.6f);
            var validCue = new SoundCueAsset
            {
                Clips = new[] { "Audio/HiTone.wav" },
                Bus = AudioBus.Sfx,
                Loop = true,
                Spatial = false,
                Volume = 0.8f
            };
            string validCueGuid = AssetMeta.NewGuid();
            File.WriteAllBytes(Path.Combine(content, "Audio", "HiTone.cue"),
                SoundCueAsset.GeneratedCodec.Encode(validCue, validCueGuid));

            var registry = new SceneComponentRegistry();
            AudioSceneComponents.Register(registry);

            var scene = SceneModel.Create("ResilienceScene");
            scene.AssetGuid = AssetMeta.NewGuid();
            var listener = scene.AddEntity("Listener");
            listener.AddComponent(new AudioListenerComponent { Active = true, MasterGain = 1.0f }, registry);

            // Entity 1 references a MISSING cue (must be isolated into StartupErrors without breaking Entity 2)
            var broken = scene.AddEntity("BrokenSource");
            broken.AddComponent(new AudioSourceComponent
            {
                Cue = AssetRef<SoundCueAsset>.FromKey("Audio/DoesNotExist.cue"),
                PlayOnStart = true,
                Loop = true
            }, registry);

            // Entity 2 references a valid 4kHz cue
            var valid = scene.AddEntity("ValidSource");
            valid.AddComponent(new AudioSourceComponent
            {
                Cue = AssetRef<SoundCueAsset>.FromKeyAndGuid("Audio/HiTone.cue", validCueGuid),
                PlayOnStart = true,
                Loop = true,
                Spatial = false
            }, registry);

            using var rt = new AudioEngineRuntime(AudioDeviceMode.Offline);
            using var world = new AudioSceneWorld(rt, scene, registry, content, products);
            Require(world.StartupErrors.Count == 1 && world.StartupErrors[0].Contains("BrokenSource"),
                $"Expected 1 isolated startup error for BrokenSource, got {world.StartupErrors.Count}");

            world.Update(0.016, paused: false);
            float[] buf = new float[2048 * 2];
            rt.RenderOffline(buf);
            var openRms = StereoRms(buf, 512);
            Require(openRms.L > 0.15f, $"Valid sibling entity failed to start after broken entity (L={openRms.L})");

            // Apply low-pass snapshot, then run world.Update() multiple times -> Master low-pass filter must NOT be wiped!
            rt.ApplySnapshot(new AudioMixerSnapshotAsset { MasterGain = 1.0f, SfxGain = 1.0f, MasterLowPassHz = 400.0f });
            for (int i = 0; i < 3; ++i)
            {
                world.Update(0.016, paused: false);
                rt.RenderOffline(buf);
            }
            var filteredRms = StereoRms(buf, 512);
            Require(filteredRms.L < openRms.L * 0.25f,
                $"AudioSceneWorld.Update() clobbered AudioMixerSnapshotAsset MasterLowPassHz (open={openRms.L}, filtered={filteredRms.L})");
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

    private static void TestSamplePhysicsSandboxCuesDecodeAndAudible()
    {
        string repoRoot = Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "..", "..", "..", "..", "..", ".."));
        string sampleSources = Path.Combine(repoRoot, "Samples", "PhysicsSandbox3D", "CAResources");
        string sampleAssets = Path.Combine(repoRoot, "Samples", "PhysicsSandbox3D", "CAAssets");
        string audioDir = Path.Combine(sampleAssets, "Audio");
        if (!Directory.Exists(audioDir)) return;

        string tempProducts = TempDir();
        try
        {
            string[] cues = Directory.GetFiles(audioDir, "*.cue", SearchOption.TopDirectoryOnly);
            Require(cues.Length >= 3, $"Expected >= 3 sample .cue files in {audioDir}, got {cues.Length}");

            using var rt = new AudioEngineRuntime(AudioDeviceMode.Offline);
            rt.SetListener(new Vector3(0f, 4.3f, 6.8f), Vector3.Normalize(new Vector3(0f, -3.4f, -6.8f)), Vector3.UnitY);

            foreach (string cueFull in cues)
            {
                string rel = Path.GetRelativePath(sampleAssets, cueFull).Replace('\\', '/');
                var cue = AudioEngineRuntime.LoadCueFile(sampleAssets, rel);
                foreach (string clip in cue.Clips)
                    Require(clip.EndsWith(".aud", StringComparison.OrdinalIgnoreCase),
                        $"Sample cue '{rel}' must reference runtime .aud asset, got '{clip}'");
                // Dev auto-import from CAResources -> tempProducts
                uint vh = rt.PlayCue(rel, cue, sampleSources, tempProducts, new Vector3(0f, 1.0f, 0f));
                Require(vh != 0, $"Sample cue '{rel}' failed to start voice");
                float[] buf = new float[8192 * 2];
                rt.RenderOffline(buf);
                float peak = 0f;
                for (int i = 0; i < buf.Length; ++i) peak = MathF.Max(peak, MathF.Abs(buf[i]));
                Require(peak > 0.10f, $"Sample cue '{rel}' too quiet at third-person camera distance (peak={peak:F4})");
                rt.StopAll();
                rt.AdvanceClock(1.0);
            }

            // Now verify pure sourceless playback: copy .cue files into tempProducts (which has ONLY .cue + .aud, ZERO .wav / ZERO CAResources!)
            Directory.CreateDirectory(Path.Combine(tempProducts, "Audio"));
            foreach (string cueFull in cues)
                File.Copy(cueFull, Path.Combine(tempProducts, "Audio", Path.GetFileName(cueFull)), overwrite: true);

            using var sourcelessRt = new AudioEngineRuntime(AudioDeviceMode.Offline);
            var emptyScene = SceneModel.Create("SourcelessAudio");
            using var world = new AudioSceneWorld(sourcelessRt, emptyScene, null, contentRoot: null, productRoot: tempProducts);
            sourcelessRt.SetListener(new Vector3(0f, 4.3f, 6.8f), Vector3.Normalize(new Vector3(0f, -3.4f, -6.8f)), Vector3.UnitY);
            uint svh = world.PlayCueAt("Audio/Jump.cue", new Vector3(0f, 1.0f, 0f));
            Require(svh != 0, "Sourceless CAAssets-only PlayCueAt failed with null contentRoot");
            float[] sbuf = new float[8192 * 2];
            sourcelessRt.RenderOffline(sbuf);
            float speak = 0f;
            for (int i = 0; i < sbuf.Length; ++i) speak = MathF.Max(speak, MathF.Abs(sbuf[i]));
            Require(speak > 0.10f, $"Sourceless CAAssets-only Jump.cue produced silent output (peak={speak:F4})");
        }
        finally
        {
            Directory.Delete(tempProducts, true);
        }
    }

    private static void TestAudioAutoReimportAndHotReload()
    {
        string root = TempDir();
        string srcRoot = Path.Combine(root, "CAResources");
        string assetRoot = Path.Combine(root, "CAAssets");
        Directory.CreateDirectory(srcRoot);
        Directory.CreateDirectory(assetRoot);
        try
        {
            AudioAutoReimporter.Register();
            var reimp = AssetTypeCapabilities.FindReimporterForExtension(".wav");
            Require(reimp != null && reimp.ImporterId == AudioAutoReimporter.Id, "AudioAutoReimporter not registered");

            using var watcher = new Scripting.Managed.Editor.EditorAssetReimporter(srcRoot, assetRoot, debounceMsOverride: 40);
            string wavPath = Path.Combine(srcRoot, "Audio", "Ping.wav");
            string audPath = Path.Combine(assetRoot, "Audio", "Ping.aud");
            WriteWav(wavPath, 48000, 2, 4800, 880f);

            void PumpUntil(Func<bool> pred, int timeoutMs = 6000)
            {
                long dl = Environment.TickCount64 + timeoutMs;
                while (Environment.TickCount64 < dl)
                {
                    watcher.FlushMainThread(playBusy: false);
                    if (pred()) return;
                    System.Threading.Thread.Sleep(20);
                }
            }

            PumpUntil(() => watcher.ReimportCount >= 1 && File.Exists(audPath));
            Require(File.Exists(audPath), "AudioAutoReimporter did not produce Ping.aud");
            var hdrStereo = AudioSourceImporter.ReadHeader(audPath);
            Require(hdrStereo.Channels == 2, $"Expected stereo channels=2, got {hdrStereo.Channels}");
            byte[] stereoBytes = File.ReadAllBytes(audPath);

            // Corrupt WAV must NOT damage existing Ping.aud (atomic temp write!)
            File.WriteAllBytes(wavPath, new byte[] { 0x01, 0x02, 0x03, 0x04 });
            PumpUntil(() => watcher.ErrorCount >= 1);
            Require(File.ReadAllBytes(audPath).AsSpan().SequenceEqual(stereoBytes), "Corrupt WAV damaged existing Ping.aud");

            // Restore stereo WAV + write .meta with forceMono:true -> reimports as mono (channels=1)!
            WriteWav(wavPath, 48000, 2, 4800, 880f);
            File.WriteAllText(AssetMeta.MetaPathFor(wavPath),
                JsonSerializer.Serialize(new
                {
                    formatVersion = 1,
                    guid = AssetMeta.NewGuid(),
                    import = new { loadMode = "preload", forceMono = true, targetSampleRate = 48000 }
                }));
            PumpUntil(() => watcher.ReimportCount >= 2 && AudioSourceImporter.ReadHeader(audPath).Channels == 1);
            Require(AudioSourceImporter.ReadHeader(audPath).Channels == 1, "Editing Ping.wav.meta forceMono did not reimport as mono");
            byte[] monoBytes = File.ReadAllBytes(audPath);

            // Corrupt .meta JSON must surface an error and preserve existing mono Ping.aud intact!
            long errBeforeBadMeta = watcher.ErrorCount;
            File.WriteAllText(AssetMeta.MetaPathFor(wavPath), "{corrupt meta json");
            PumpUntil(() => watcher.ErrorCount > errBeforeBadMeta);
            Require(watcher.ErrorCount > errBeforeBadMeta, "Corrupt Ping.wav.meta should increment ErrorCount");
            Require(File.ReadAllBytes(audPath).AsSpan().SequenceEqual(monoBytes), "Corrupt Ping.wav.meta damaged existing Ping.aud");

            // Deleting corrupt .meta recovers cleanly back to default stereo!
            File.Delete(AssetMeta.MetaPathFor(wavPath));
            PumpUntil(() => AudioSourceImporter.ReadHeader(audPath).Channels == 2);
            Require(AudioSourceImporter.ReadHeader(audPath).Channels == 2, "Deleting corrupt .meta did not recover stereo Ping.aud");

            // Verify AudioEngineRuntime + AudioSceneWorld clip invalidation on AssetHotReloadHub push
            using var rt = new AudioEngineRuntime(AudioDeviceMode.Offline);
            uint clip1 = rt.LoadClipFromCaau(audPath);
            Require(clip1 != 0, "LoadClipFromCaau failed");
            var emptyScene = SceneModel.Create("HotReloadAudio");
            using var world = new AudioSceneWorld(rt, emptyScene, null, srcRoot, assetRoot);
            AssetHotReloadHub.PublishOnMainThread(new[] { "Audio/Ping.aud" }, Array.Empty<string>());
            uint clip2 = rt.LoadClipFromCaau(audPath);
            Require(clip2 != 0 && clip2 != clip1, $"AudioSceneWorld did not invalidate cached clip on AssetHotReloadHub push (clip1={clip1}, clip2={clip2})");
        }
        finally
        {
            AudioAutoReimporter.Unregister();
            Directory.Delete(root, true);
        }
    }
}
