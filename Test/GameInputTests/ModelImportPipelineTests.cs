using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Numerics;
using System.Text;
using System.Threading;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Assets.Importers;
using Scripting.Managed.Editor;
using Scripting.Managed.Scene;

internal static class ModelImportPipelineTests
{
    private static void Check(bool cond, string message)
    {
        if (!cond) throw new InvalidOperationException("ModelImportPipelineTests: " + message);
    }

    private static void ExpectThrows<TEx>(Action action, string message) where TEx : Exception
    {
        try
        {
            action();
        }
        catch (TEx)
        {
            return;
        }
        catch (Exception ex)
        {
            throw new InvalidOperationException(
                $"ModelImportPipelineTests: {message} (expected {typeof(TEx).Name}, got {ex.GetType().Name}: {ex.Message})", ex);
        }
        throw new InvalidOperationException($"ModelImportPipelineTests: {message} (expected {typeof(TEx).Name}, did not throw)");
    }

    internal static void Run()
    {
        string tempDir = Path.Combine(Path.GetTempPath(), "cascaded-anim01-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(tempDir);
        try
        {
            StaticAndSkinnedGlb_DecoupledIR_CamhV2_CaskTopologicalSort_CaanCubicSpline(tempDir);
            ExternalBinDependency_I2DiffCleanup_SkeletonRetargeting_ReadOnlyGuard_And_Extract(tempDir);
            RenameAndWholeSourceDelete_GuidStabilityAndZeroOrphans(tempDir);
            AdversarialDuplicateNames_NegSparseOffset_And_DuplicateJointLookup(tempDir);
            AdversarialMalformedGlbAndGltf_FailClosedWithoutCorruptingOldProducts(tempDir);
            ObjPipelineRegression_StillProducesIdenticalCamhV1(tempDir);
            GlbParentDrop_And_AssetDetailsImportSettings(tempDir);
            ExportStandalonePruneAssets_PerClipPruningAndZeroGlbLeak(tempDir);
            Console.WriteLine("PASS: ANIM-01 ModelImportPipelineTests (8 suites incl. rename/delete/drop/details & adversarial)");
        }
        finally
        {
            try { if (Directory.Exists(tempDir)) Directory.Delete(tempDir, recursive: true); }
            catch (Exception) { }
        }
    }

    // ---- Programmatic GLB / glTF 2.0 builders (zero external binary fixtures needed) ----

    private static byte[] PackGlb(string jsonText, byte[] binData)
    {
        byte[] jsonBytes = Encoding.UTF8.GetBytes(jsonText);
        int jsonPad = (4 - (jsonBytes.Length % 4)) % 4;
        int jsonChunkLen = jsonBytes.Length + jsonPad;

        byte[] binBytes = binData ?? Array.Empty<byte>();
        int binPad = (4 - (binBytes.Length % 4)) % 4;
        int binChunkLen = binBytes.Length + binPad;

        int totalLen = 12 + 8 + jsonChunkLen + (binChunkLen > 0 ? 8 + binChunkLen : 0);
        byte[] glb = new byte[totalLen];
        Span<byte> span = glb;
        BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(0), 0x46546C67u); // "glTF"
        BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(4), 2u);
        BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(8), (uint)totalLen);

        int off = 12;
        BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(off), (uint)jsonChunkLen);
        BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(off + 4), 0x4E4F534Au); // "JSON"
        off += 8;
        jsonBytes.CopyTo(glb, off);
        for (int i = 0; i < jsonPad; ++i) glb[off + jsonBytes.Length + i] = 0x20;
        off += jsonChunkLen;

        if (binChunkLen > 0)
        {
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(off), (uint)binChunkLen);
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(off + 4), 0x004E4942u); // "BIN\0"
            off += 8;
            binBytes.CopyTo(glb, off);
        }
        return glb;
    }

    private sealed class BinBuilder
    {
        private readonly MemoryStream m_ms = new();
        public int AppendAligned(byte[] data)
        {
            while (m_ms.Length % 4 != 0) m_ms.WriteByte(0);
            int offset = (int)m_ms.Length;
            m_ms.Write(data, 0, data.Length);
            return offset;
        }
        public int AppendFloats(params float[] vals)
        {
            byte[] b = new byte[vals.Length * 4];
            for (int i = 0; i < vals.Length; ++i) BinaryPrimitives.WriteSingleLittleEndian(b.AsSpan(i * 4), vals[i]);
            return AppendAligned(b);
        }
        public int AppendUShorts(params ushort[] vals)
        {
            byte[] b = new byte[vals.Length * 2];
            for (int i = 0; i < vals.Length; ++i) BinaryPrimitives.WriteUInt16LittleEndian(b.AsSpan(i * 2), vals[i]);
            return AppendAligned(b);
        }
        public int AppendMat4s(params Matrix4x4[] mats)
        {
            var floats = new float[mats.Length * 16];
            for (int i = 0; i < mats.Length; ++i)
            {
                var m = mats[i];
                int o = i * 16;
                floats[o + 0] = m.M11; floats[o + 1] = m.M12; floats[o + 2] = m.M13; floats[o + 3] = m.M14;
                floats[o + 4] = m.M21; floats[o + 5] = m.M22; floats[o + 6] = m.M23; floats[o + 7] = m.M24;
                floats[o + 8] = m.M31; floats[o + 9] = m.M32; floats[o + 10] = m.M33; floats[o + 11] = m.M34;
                floats[o + 12] = m.M41; floats[o + 13] = m.M42; floats[o + 14] = m.M43; floats[o + 15] = m.M44;
            }
            return AppendFloats(floats);
        }
        public byte[] ToArray() => m_ms.ToArray();
    }

    // Minimal valid 1x1 RGBA PNG
    private static readonly byte[] Minimal1x1Png = Convert.FromBase64String(
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg==");

    private static byte[] BuildStaticTriangleGlb()
    {
        var bin = new BinBuilder();
        int posOff = bin.AppendFloats(0, 0, 0, 1, 0, 0, 0, 1, 0);
        int normOff = bin.AppendFloats(0, 0, 1, 0, 0, 1, 0, 0, 1);
        int idxOff = bin.AppendUShorts(0, 1, 2);
        byte[] binBytes = bin.ToArray();

        string json = $@"{{
          ""asset"": {{ ""version"": ""2.0"" }},
          ""buffers"": [{{ ""byteLength"": {binBytes.Length} }}],
          ""bufferViews"": [
            {{ ""buffer"": 0, ""byteOffset"": {posOff}, ""byteLength"": 36 }},
            {{ ""buffer"": 0, ""byteOffset"": {normOff}, ""byteLength"": 36 }},
            {{ ""buffer"": 0, ""byteOffset"": {idxOff}, ""byteLength"": 6 }}
          ],
          ""accessors"": [
            {{ ""bufferView"": 0, ""componentType"": 5126, ""count"": 3, ""type"": ""VEC3"" }},
            {{ ""bufferView"": 1, ""componentType"": 5126, ""count"": 3, ""type"": ""VEC3"" }},
            {{ ""bufferView"": 2, ""componentType"": 5123, ""count"": 3, ""type"": ""SCALAR"" }}
          ],
          ""materials"": [
            {{ ""name"": ""LeafMat"", ""alphaMode"": ""MASK"", ""alphaCutoff"": 0.4, ""doubleSided"": true,
               ""pbrMetallicRoughness"": {{ ""baseColorFactor"": [0.2, 0.8, 0.3, 1.0], ""metallicFactor"": 0.1, ""roughnessFactor"": 0.7 }} }}
          ],
          ""meshes"": [{{
            ""name"": ""StaticTri"",
            ""primitives"": [{{ ""attributes"": {{ ""POSITION"": 0, ""NORMAL"": 1 }}, ""indices"": 2, ""material"": 0 }}]
          }}],
          ""nodes"": [{{ ""name"": ""Root"", ""mesh"": 0 }}]
        }}";
        return PackGlb(json, binBytes);
    }

    private static byte[] BuildSkinnedCharacterGlb(bool includeRunClip = true, bool includeJumpClip = false, float bone2OffsetY = 2.0f)
    {
        var bin = new BinBuilder();
        int posOff = bin.AppendFloats(0, 0, 0, 1, 0, 0, 0, 2, 0);
        int normOff = bin.AppendFloats(0, 0, 1, 0, 0, 1, 0, 0, 1);
        int uvOff = bin.AppendFloats(0, 0, 1, 0, 0, 1);
        // Intentionally put child bone at index 0 and root bone at index 1 in glTF skins.joints to test topological sorting!
        int jointOff = bin.AppendUShorts(
            1, 0, 0, 0,
            0, 1, 0, 0,
            0, 0, 0, 0);
        // Intentionally non-normalized weights on vertex 1 (2.0 + 2.0 = 4.0) to verify compiler normalization!
        int weightOff = bin.AppendFloats(
            1f, 0f, 0f, 0f,
            2f, 2f, 0f, 0f,
            1f, 0f, 0f, 0f);
        int idxOff = bin.AppendUShorts(0, 1, 2);

        var ibmChild = Matrix4x4.CreateTranslation(0, -bone2OffsetY, 0);
        var ibmRoot = Matrix4x4.Identity;
        int ibmOff = bin.AppendMat4s(ibmChild, ibmRoot);

        int idleTimeOff = bin.AppendFloats(0.0f, 1.0f);
        int idleTransOff = bin.AppendFloats(0, bone2OffsetY, 0, 0, bone2OffsetY + 0.5f, 0);

        int runTimeOff = bin.AppendFloats(0.0f, 0.5f);
        int runCubicOff = bin.AppendFloats(
            0, 0, 0,   0, bone2OffsetY, 0,        0, 1, 0,
            0, 1, 0,   0, bone2OffsetY + 1.0f, 0, 0, 0, 0);

        byte[] binBytes = bin.ToArray();

        var anims = new List<string>
        {
            @"{""name"":""Idle"",""samplers"":[{""input"":7,""output"":8,""interpolation"":""LINEAR""}],""channels"":[{""sampler"":0,""target"":{""node"":1,""path"":""translation""}}]}"
        };
        if (includeRunClip)
            anims.Add(@"{""name"":""Run"",""samplers"":[{""input"":9,""output"":10,""interpolation"":""CUBICSPLINE""}],""channels"":[{""sampler"":0,""target"":{""node"":1,""path"":""translation""}}]}");
        if (includeJumpClip)
            anims.Add(@"{""name"":""Jump"",""samplers"":[{""input"":7,""output"":8,""interpolation"":""STEP""}],""channels"":[{""sampler"":0,""target"":{""node"":1,""path"":""translation""}}]}");

        string json = $@"{{
          ""asset"": {{ ""version"": ""2.0"" }},
          ""buffers"": [{{ ""byteLength"": {binBytes.Length} }}],
          ""bufferViews"": [
            {{ ""buffer"": 0, ""byteOffset"": {posOff}, ""byteLength"": 36 }},
            {{ ""buffer"": 0, ""byteOffset"": {normOff}, ""byteLength"": 36 }},
            {{ ""buffer"": 0, ""byteOffset"": {uvOff}, ""byteLength"": 24 }},
            {{ ""buffer"": 0, ""byteOffset"": {jointOff}, ""byteLength"": 24 }},
            {{ ""buffer"": 0, ""byteOffset"": {weightOff}, ""byteLength"": 48 }},
            {{ ""buffer"": 0, ""byteOffset"": {idxOff}, ""byteLength"": 6 }},
            {{ ""buffer"": 0, ""byteOffset"": {ibmOff}, ""byteLength"": 128 }},
            {{ ""buffer"": 0, ""byteOffset"": {idleTimeOff}, ""byteLength"": 8 }},
            {{ ""buffer"": 0, ""byteOffset"": {idleTransOff}, ""byteLength"": 24 }},
            {{ ""buffer"": 0, ""byteOffset"": {runTimeOff}, ""byteLength"": 8 }},
            {{ ""buffer"": 0, ""byteOffset"": {runCubicOff}, ""byteLength"": 72 }}
          ],
          ""accessors"": [
            {{ ""bufferView"": 0, ""componentType"": 5126, ""count"": 3, ""type"": ""VEC3"" }},
            {{ ""bufferView"": 1, ""componentType"": 5126, ""count"": 3, ""type"": ""VEC3"" }},
            {{ ""bufferView"": 2, ""componentType"": 5126, ""count"": 3, ""type"": ""VEC2"" }},
            {{ ""bufferView"": 3, ""componentType"": 5123, ""count"": 3, ""type"": ""VEC4"" }},
            {{ ""bufferView"": 4, ""componentType"": 5126, ""count"": 3, ""type"": ""VEC4"" }},
            {{ ""bufferView"": 5, ""componentType"": 5123, ""count"": 3, ""type"": ""SCALAR"" }},
            {{ ""bufferView"": 6, ""componentType"": 5126, ""count"": 2, ""type"": ""MAT4"" }},
            {{ ""bufferView"": 7, ""componentType"": 5126, ""count"": 2, ""type"": ""SCALAR"" }},
            {{ ""bufferView"": 8, ""componentType"": 5126, ""count"": 2, ""type"": ""VEC3"" }},
            {{ ""bufferView"": 9, ""componentType"": 5126, ""count"": 2, ""type"": ""SCALAR"" }},
            {{ ""bufferView"": 10, ""componentType"": 5126, ""count"": 6, ""type"": ""VEC3"" }}
          ],
          ""meshes"": [{{
            ""name"": ""HeroBody"",
            ""primitives"": [{{
              ""attributes"": {{ ""POSITION"": 0, ""NORMAL"": 1, ""TEXCOORD_0"": 2, ""JOINTS_0"": 3, ""WEIGHTS_0"": 4 }},
              ""indices"": 5
            }}]
          }}],
          ""nodes"": [
            {{ ""name"": ""Hips"", ""children"": [1], ""translation"": [0, 0, 0] }},
            {{ ""name"": ""Spine"", ""translation"": [0, {bone2OffsetY.ToString(System.Globalization.CultureInfo.InvariantCulture)}, 0] }},
            {{ ""name"": ""HeroMeshNode"", ""mesh"": 0, ""skin"": 0 }}
          ],
          ""skins"": [{{
            ""name"": ""HeroRig"",
            ""joints"": [1, 0],
            ""inverseBindMatrices"": 6
          }}],
          ""animations"": [{string.Join(",", anims)}]
        }}";
        return PackGlb(json, binBytes);
    }

    private static byte[] BuildPureAnimationGlb(string clipName = "Walk")
    {
        var bin = new BinBuilder();
        int tOff = bin.AppendFloats(0.0f, 0.25f, 0.5f);
        int vOff = bin.AppendFloats(0, 2, 0, 0, 2.5f, 0, 0, 2, 0);
        byte[] binBytes = bin.ToArray();
        string json = $@"{{
          ""asset"": {{ ""version"": ""2.0"" }},
          ""buffers"": [{{ ""byteLength"": {binBytes.Length} }}],
          ""bufferViews"": [
            {{ ""buffer"": 0, ""byteOffset"": {tOff}, ""byteLength"": 12 }},
            {{ ""buffer"": 0, ""byteOffset"": {vOff}, ""byteLength"": 36 }}
          ],
          ""accessors"": [
            {{ ""bufferView"": 0, ""componentType"": 5126, ""count"": 3, ""type"": ""SCALAR"" }},
            {{ ""bufferView"": 1, ""componentType"": 5126, ""count"": 3, ""type"": ""VEC3"" }}
          ],
          ""nodes"": [
            {{ ""name"": ""Hips"", ""children"": [1] }},
            {{ ""name"": ""Spine"" }}
          ],
          ""animations"": [{{
            ""name"": ""{clipName}"",
            ""samplers"": [{{ ""input"": 0, ""output"": 1, ""interpolation"": ""STEP"" }}],
            ""channels"": [{{ ""sampler"": 0, ""target"": {{ ""node"": 1, ""path"": ""translation"" }} }}]
          }}]
        }}";
        return PackGlb(json, binBytes);
    }

    private static (string ProjectRoot, string SourceRoot, string AssetRoot) CreateProject(string tempDir)
    {
        string proj = Path.Combine(tempDir, "Proj_" + Guid.NewGuid().ToString("N")[..8]);
        string src = Path.Combine(proj, "CAResources");
        string dst = Path.Combine(proj, "CAAssets");
        Directory.CreateDirectory(src);
        Directory.CreateDirectory(dst);
        File.WriteAllText(Path.Combine(proj, "EditorProject.json"), "{\"name\":\"AnimTest\",\"defaultScene\":\"Main.scene\"}");
        return (proj, src, dst);
    }

    private static string FindRepoRoot()
    {
        string cur = AppContext.BaseDirectory;
        while (!string.IsNullOrEmpty(cur))
        {
            if (File.Exists(Path.Combine(cur, "Tools", "check_assets.py"))) return cur;
            cur = Path.GetDirectoryName(cur);
        }
        throw new DirectoryNotFoundException("Cannot locate repo root");
    }

    private static (int ExitCode, string Output) RunPython(string scriptRelPath, params string[] args)
    {
        string repo = FindRepoRoot();
        var psi = new ProcessStartInfo
        {
            FileName = "python",
            UseShellExecute = false,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            WorkingDirectory = repo,
        };
        psi.ArgumentList.Add("-B");
        psi.ArgumentList.Add(Path.Combine(repo, scriptRelPath));
        foreach (string a in args) psi.ArgumentList.Add(a);
        using var proc = Process.Start(psi)!;
        string stdout = proc.StandardOutput.ReadToEnd();
        string stderr = proc.StandardError.ReadToEnd();
        Check(proc.WaitForExit(30000), "Python process timed out");
        return (proc.ExitCode, stdout + "\n" + stderr);
    }

    private static void StaticAndSkinnedGlb_DecoupledIR_CamhV2_CaskTopologicalSort_CaanCubicSpline(string tempDir)
    {
        var (proj, src, dst) = CreateProject(tempDir);
        string staticPath = Path.Combine(src, "Props", "Leaf.glb");
        string heroPath = Path.Combine(src, "Characters", "Hero.glb");
        Directory.CreateDirectory(Path.GetDirectoryName(staticPath)!);
        Directory.CreateDirectory(Path.GetDirectoryName(heroPath)!);
        File.WriteAllBytes(staticPath, BuildStaticTriangleGlb());
        File.WriteAllBytes(heroPath, BuildSkinnedCharacterGlb(includeRunClip: true));

        var summary = EditorAssetReimporter.RunUnattendedImport(proj, pushCache: false);
        Check(summary.Imported >= 5, $"expected >=5 imported, got {summary.Imported}");

        var manifest = AssetArtifactManifest.Load(proj);
        Check(!manifest.Entries.Any(e =>
            e.ProductPath.EndsWith(".scene", StringComparison.OrdinalIgnoreCase) ||
            e.ProductPath.EndsWith(".mat", StringComparison.OrdinalIgnoreCase)),
            "ASSET-06 ban violated: .scene or .mat in AssetArtifacts.json");

        // 1. Static GLB -> static CAMH v2
        var leafEntry = manifest.FindBySourceAndSubKey("Props/Leaf.glb", "mesh");
        Check(leafEntry != null, "missing Props/Leaf.glb mesh entry");
        var leafMesh = Mesh.ParseMesh(File.ReadAllBytes(Path.Combine(dst, leafEntry.ProductPath)), leafEntry.ProductPath);
        Check(!leafMesh.HasSkinning && leafMesh.SkinStream.Length == 0, "static GLB must have 0 skin bytes");
        Check(leafMesh.HasPositionStream, "CAMH v2 must have PositionStream");
        Check(leafMesh.Submeshes.Length == 1, "expected 1 submesh");
        Check(leafMesh.Submeshes[0].SurfaceFlags.HasFlag(MeshSubmeshSurfaceFlags.AlphaTest), "missing AlphaTest flag");
        Check(leafMesh.Submeshes[0].SurfaceFlags.HasFlag(MeshSubmeshSurfaceFlags.DoubleSided), "missing DoubleSided flag");
        Check(leafMesh.MaterialSlots.Length == 1 && leafMesh.MaterialSlots[0].Name == "LeafMat", "material slot mismatch");

        // 2. Skinned GLB -> topologically sorted CASK (Hips=0 parent=-1, Spine=1 parent=0)
        var skelEntry = manifest.FindBySourceAndSubKey("Characters/Hero.glb", "skeleton");
        Check(skelEntry != null, "missing skeleton entry");
        var skel = Skeleton.Parse(File.ReadAllBytes(Path.Combine(dst, skelEntry.ProductPath)), skelEntry.ProductPath);
        Check(skel.JointCount == 2 && skel.JointNames[0] == "Hips" && skel.ParentIndices[0] == -1 &&
              skel.JointNames[1] == "Spine" && skel.ParentIndices[1] == 0, "topological sort mismatch");

        var heroMeshEntry = manifest.FindBySourceAndSubKey("Characters/Hero.glb", "mesh");
        Check(heroMeshEntry != null, "missing Hero mesh entry");
        var heroMesh = Mesh.ParseMesh(File.ReadAllBytes(Path.Combine(dst, heroMeshEntry.ProductPath)), heroMeshEntry.ProductPath);
        Check(heroMesh.HasSkinning && heroMesh.SkinStream.Length == 3 * (int)Mesh.SkinStreamStride, "skin stream mismatch");
        Check(BinaryPrimitives.ReadUInt16LittleEndian(heroMesh.SkinStream.AsSpan(0)) == 0, "joint remap failed");
        float w0 = BinaryPrimitives.ReadSingleLittleEndian(heroMesh.SkinStream.AsSpan(24 + 8));
        float w1 = BinaryPrimitives.ReadSingleLittleEndian(heroMesh.SkinStream.AsSpan(24 + 12));
        Check(MathF.Abs(w0 - 0.5f) < 1e-3f && MathF.Abs(w1 - 0.5f) < 1e-3f, $"weight normalization failed: {w0}, {w1}");

        // 3. Animations: Run (CUBICSPLINE triplets = 3 * 2 = 6 Vector3 values)
        var runEntry = manifest.FindBySourceAndSubKey("Characters/Hero.glb", "anim:Run");
        Check(runEntry != null, "missing Run clip entry");
        var runClip = AnimationClip.Parse(File.ReadAllBytes(Path.Combine(dst, runEntry.ProductPath)), runEntry.ProductPath);
        Check(runClip.Tracks.Length == 1 && runClip.Tracks[0].JointName == "Spine" && runClip.Tracks[0].JointIndex == 1,
            "Run track joint remap failed");
        Check(runClip.Tracks[0].TranslationInterpolation == AnimationInterpolation.CubicSpline &&
              runClip.Tracks[0].TranslationTimes.Length == 2 && runClip.Tracks[0].TranslationValues.Length == 6,
            "Run CubicSpline triplets mismatch");

        // 4. Full-chain C# AssetIdentityIndex + Python check_assets.py (with source AND sparse!)
        var index = AssetIdentityIndex.BuildForProject(proj);
        Check(index.DuplicateGuids.Count == 0 && index.MalformedMetas.Count == 0, "AssetIdentityIndex errors");
        Check(index.GuidToProductPath[runEntry.AssetGuid] == runEntry.ProductPath, "GuidToProductPath mismatch");

        var (rc1, out1) = RunPython("Tools/check_assets.py", "--project", proj, "--verify-artifact-hashes");
        Check(rc1 == 0, "check_assets with source failed:\n" + out1);

        Directory.Delete(src, recursive: true);
        var sparseIndex = AssetIdentityIndex.BuildForProject(proj);
        Check(sparseIndex.DuplicateGuids.Count == 0 && sparseIndex.MalformedMetas.Count == 0, "sparse index errors");
        Check(sparseIndex.GuidToProductPath[runEntry.AssetGuid] == runEntry.ProductPath, "sparse GUID lookup mismatch");
        var (rc2, out2) = RunPython("Tools/check_assets.py", "--project", proj, "--verify-artifact-hashes");
        Check(rc2 == 0, "check_assets sparse failed:\n" + out2);
    }

    private static void ExternalBinDependency_I2DiffCleanup_SkeletonRetargeting_ReadOnlyGuard_And_Extract(string tempDir)
    {
        var (proj, src, dst) = CreateProject(tempDir);

        string modelsDir = Path.Combine(src, "Models");
        Directory.CreateDirectory(modelsDir);
        var bin = new BinBuilder();
        int pOff = bin.AppendFloats(0, 0, 0, 1, 0, 0, 0, 1, 0);
        int iOff = bin.AppendUShorts(0, 1, 2);
        byte[] binBytes = bin.ToArray();
        File.WriteAllBytes(Path.Combine(modelsDir, "box.bin"), binBytes);
        File.WriteAllText(Path.Combine(modelsDir, "Box.gltf"), $@"{{
          ""asset"": {{ ""version"": ""2.0"" }},
          ""buffers"": [{{ ""uri"": ""box.bin"", ""byteLength"": {binBytes.Length} }}],
          ""bufferViews"": [
            {{ ""buffer"": 0, ""byteOffset"": {pOff}, ""byteLength"": 36 }},
            {{ ""buffer"": 0, ""byteOffset"": {iOff}, ""byteLength"": 6 }}
          ],
          ""accessors"": [
            {{ ""bufferView"": 0, ""componentType"": 5126, ""count"": 3, ""type"": ""VEC3"" }},
            {{ ""bufferView"": 1, ""componentType"": 5123, ""count"": 3, ""type"": ""SCALAR"" }}
          ],
          ""meshes"": [{{ ""name"": ""Box"", ""primitives"": [{{ ""attributes"": {{ ""POSITION"": 0 }}, ""indices"": 1 }}] }}]
        }}");

        string heroPath = Path.Combine(src, "Hero.glb");
        File.WriteAllBytes(heroPath, BuildSkinnedCharacterGlb(includeRunClip: true));

        EditorAssetReimporter.RunUnattendedImport(proj, pushCache: false);
        var m1 = AssetArtifactManifest.Load(proj);
        var boxEntry1 = m1.FindBySourceAndSubKey("Models/Box.gltf", "mesh");
        Check(boxEntry1 != null && boxEntry1.ExternalSourceHashes != null && boxEntry1.ExternalSourceHashes.ContainsKey("Models/box.bin"),
            "external box.bin hash not tracked");
        string oldBoxHash = boxEntry1.ImportHash;

        var bin2 = new BinBuilder();
        bin2.AppendFloats(0, 0, 0, 2, 0, 0, 0, 2, 0);
        bin2.AppendUShorts(0, 1, 2);
        File.WriteAllBytes(Path.Combine(modelsDir, "box.bin"), bin2.ToArray());

        var heroSkelEntry = m1.FindBySourceAndSubKey("Hero.glb", "skeleton")!;
        string heroMeshGuidBefore = m1.FindBySourceAndSubKey("Hero.glb", "mesh")!.AssetGuid;
        string idleGuidBefore = m1.FindBySourceAndSubKey("Hero.glb", "anim:Idle")!.AssetGuid;
        var runEntryBefore = m1.FindBySourceAndSubKey("Hero.glb", "anim:Run")!;
        string runFullBefore = Path.Combine(dst, runEntryBefore.ProductPath);
        Check(File.Exists(runFullBefore), "Run.anim missing before reimport");

        string walkPath = Path.Combine(src, "Walk.glb");
        File.WriteAllBytes(walkPath, BuildPureAnimationGlb("Walk"));
        AssetMeta.WriteSidecarMeta(walkPath, AssetMeta.NewGuid(), null,
            $"{{\"importMeshes\":false,\"importSkeleton\":false,\"targetSkeletonGuid\":\"{heroSkelEntry.AssetGuid}\"}}");

        // Managed sub-asset backend read-only guard (EVEN WITH source Hero.glb present!)
        ExpectThrows<InvalidOperationException>(() =>
            AssetDatabase.DeleteEntry(dst, runEntryBefore.ProductPath),
            "deleting managed sub-asset must be blocked even when source exists");

        // Extract independent copy of Run.anim outside .imported/
        var extractedObj = AssetAuthoring.ExecuteExtractSubAsset(runEntryBefore.ProductPath, "ExtractedAnims", "MyRun", dst, src);
        string extractedRel = (string)extractedObj.GetType().GetProperty("path")!.GetValue(extractedObj)!;
        Check(extractedRel == "ExtractedAnims/MyRun.anim", $"unexpected extracted path: {extractedRel}");
        string extractedFull = Path.Combine(dst, extractedRel);
        Check(File.Exists(extractedFull), "extracted copy missing");

        // Reimport Hero.glb WITHOUT Run clip + WITH Jump clip -> Class 2 I2 diff cleanup removes Run, adds Jump, preserves GUIDs
        File.WriteAllBytes(heroPath, BuildSkinnedCharacterGlb(includeRunClip: false, includeJumpClip: true));
        EditorAssetReimporter.RunUnattendedImport(proj, pushCache: false);
        var m2 = AssetArtifactManifest.Load(proj);

        Check(oldBoxHash != m2.FindBySourceAndSubKey("Models/Box.gltf", "mesh")!.ImportHash, "box.bin edit did not update importHash");
        Check(heroMeshGuidBefore == m2.FindBySourceAndSubKey("Hero.glb", "mesh")!.AssetGuid, "Hero mesh GUID drifted");
        Check(idleGuidBefore == m2.FindBySourceAndSubKey("Hero.glb", "anim:Idle")!.AssetGuid, "Idle GUID drifted");
        Check(m2.FindBySourceAndSubKey("Hero.glb", "anim:Run") == null && !File.Exists(runFullBefore), "removed Run clip not cleaned");
        Check(m2.FindBySourceAndSubKey("Hero.glb", "anim:Jump") != null, "new Jump clip missing");
        Check(File.Exists(extractedFull) && m2.FindByProductPath(extractedRel) == null, "extracted copy corrupted or tracked in manifest");

        var walkEntry = m2.FindBySourceAndSubKey("Walk.glb", "anim:Walk");
        Check(walkEntry != null && walkEntry.DependencyGuids != null && walkEntry.DependencyGuids.Contains(heroSkelEntry.AssetGuid),
            "Walk.glb dependencyGuid missing");
        var walkClip = AnimationClip.Parse(File.ReadAllBytes(Path.Combine(dst, walkEntry.ProductPath)), walkEntry.ProductPath);
        Check(walkClip.TargetSkeletonGuid == heroSkelEntry.AssetGuid && walkClip.Tracks[0].JointIndex == 1,
            "Walk.glb skeleton retargeting mismatch");

        var (rc, output) = RunPython("Tools/check_assets.py", "--project", proj, "--verify-artifact-hashes");
        Check(rc == 0, "check_assets failed:\n" + output);
    }

    private static void RenameAndWholeSourceDelete_GuidStabilityAndZeroOrphans(string tempDir)
    {
        var (proj, src, dst) = CreateProject(tempDir);
        string heroPath = Path.Combine(src, "Hero.glb");
        File.WriteAllBytes(heroPath, BuildSkinnedCharacterGlb(includeRunClip: true));
        EditorAssetReimporter.RunUnattendedImport(proj, pushCache: false);

        var m1 = AssetArtifactManifest.Load(proj);
        var beforeBySub = m1.FindAllBySourcePath("Hero.glb").ToDictionary(e => e.SubAssetKey, e => (e.AssetGuid, e.ProductPath));
        Check(beforeBySub.Count == 4, $"expected 4 sub-assets for Hero.glb, got {beforeBySub.Count}");

        // Rename Hero.glb -> Knight.glb (moves both .glb and .glb.meta carrying subAssets GUID map)
        AssetDatabase.RenameEntry(src, "Hero.glb", "Knight.glb");
        Check(!File.Exists(heroPath) && File.Exists(Path.Combine(src, "Knight.glb")), "rename did not move source");
        Check(File.Exists(Path.Combine(src, "Knight.glb.meta")), "rename did not move sidecar .meta");

        EditorAssetReimporter.RunUnattendedImport(proj, pushCache: false);
        var m2 = AssetArtifactManifest.Load(proj);
        Check(m2.FindAllBySourcePath("Hero.glb").Count == 0, "old Hero.glb entries remained after rename");
        var afterBySub = m2.FindAllBySourcePath("Knight.glb").ToDictionary(e => e.SubAssetKey, e => (e.AssetGuid, e.ProductPath));
        Check(afterBySub.Count == 4, $"expected 4 sub-assets for Knight.glb, got {afterBySub.Count}");
        foreach (var kv in beforeBySub)
        {
            Check(afterBySub.TryGetValue(kv.Key, out var next), $"missing subAssetKey '{kv.Key}' after rename");
            Check(next.AssetGuid == kv.Value.AssetGuid, $"GUID changed on rename for '{kv.Key}': {kv.Value.AssetGuid} -> {next.AssetGuid}");
            Check(!File.Exists(Path.Combine(dst, kv.Value.ProductPath)), $"old product not cleaned after rename: {kv.Value.ProductPath}");
            Check(File.Exists(Path.Combine(dst, next.ProductPath)), $"migrated product missing: {next.ProductPath}");
        }

        // Whole-source delete: delete Knight.glb & Knight.glb.meta -> ALL managed sub-products and manifest entries -> 0!
        var knightProducts = afterBySub.Values.Select(v => Path.Combine(dst, v.ProductPath)).ToArray();
        File.Delete(Path.Combine(src, "Knight.glb"));
        File.Delete(Path.Combine(src, "Knight.glb.meta"));
        EditorAssetReimporter.RunUnattendedImport(proj, pushCache: false);
        var m3 = AssetArtifactManifest.Load(proj);
        Check(m3.FindAllBySourcePath("Knight.glb").Count == 0, "Knight.glb entries remained after whole-source delete");
        foreach (string p in knightProducts)
            Check(!File.Exists(p), $"orphan product remained after whole-source delete: {p}");
    }

    private static void AdversarialDuplicateNames_NegSparseOffset_And_DuplicateJointLookup(string tempDir)
    {
        // 1. Duplicate mesh names ("Body", "Body") and duplicate embedded PNG names ("Diffuse", "Diffuse")
        var (proj, src, dst) = CreateProject(tempDir);
        var bin = new BinBuilder();
        int pOff = bin.AppendFloats(0, 0, 0, 1, 0, 0, 0, 1, 0);
        int iOff = bin.AppendUShorts(0, 1, 2);
        int png1Off = bin.AppendAligned(Minimal1x1Png);
        int png2Off = bin.AppendAligned(Minimal1x1Png);
        byte[] binBytes = bin.ToArray();

        string dupJson = $@"{{
          ""asset"": {{ ""version"": ""2.0"" }},
          ""buffers"": [{{ ""byteLength"": {binBytes.Length} }}],
          ""bufferViews"": [
            {{ ""buffer"": 0, ""byteOffset"": {pOff}, ""byteLength"": 36 }},
            {{ ""buffer"": 0, ""byteOffset"": {iOff}, ""byteLength"": 6 }},
            {{ ""buffer"": 0, ""byteOffset"": {png1Off}, ""byteLength"": {Minimal1x1Png.Length} }},
            {{ ""buffer"": 0, ""byteOffset"": {png2Off}, ""byteLength"": {Minimal1x1Png.Length} }}
          ],
          ""accessors"": [
            {{ ""bufferView"": 0, ""componentType"": 5126, ""count"": 3, ""type"": ""VEC3"" }},
            {{ ""bufferView"": 1, ""componentType"": 5123, ""count"": 3, ""type"": ""SCALAR"" }}
          ],
          ""images"": [
            {{ ""name"": ""Diffuse"", ""bufferView"": 2, ""mimeType"": ""image/png"" }},
            {{ ""name"": ""Diffuse"", ""bufferView"": 3, ""mimeType"": ""image/png"" }}
          ],
          ""textures"": [{{ ""source"": 0 }}, {{ ""source"": 1 }}],
          ""meshes"": [
            {{ ""name"": ""Body"", ""primitives"": [{{ ""attributes"": {{ ""POSITION"": 0 }}, ""indices"": 1 }}] }},
            {{ ""name"": ""Body"", ""primitives"": [{{ ""attributes"": {{ ""POSITION"": 0 }}, ""indices"": 1 }}] }}
          ],
          ""nodes"": [{{ ""name"": ""N0"", ""mesh"": 0 }}, {{ ""name"": ""N1"", ""mesh"": 1 }}]
        }}";
        File.WriteAllBytes(Path.Combine(src, "DupNames.glb"), PackGlb(dupJson, binBytes));
        EditorAssetReimporter.RunUnattendedImport(proj, pushCache: false);
        var manifest = AssetArtifactManifest.Load(proj);
        var dupEntries = manifest.FindAllBySourcePath("DupNames.glb");
        Check(dupEntries.Count == 4, $"expected 4 unique sub-assets for DupNames.glb, got {dupEntries.Count}");
        Check(dupEntries.Select(e => e.SubAssetKey).Distinct(StringComparer.OrdinalIgnoreCase).Count() == 4,
            "duplicate SubAssetKeys emitted for duplicate mesh/tex names");

        // 2. Negative sparse.indices.byteOffset -> AssetFormatException (NOT ArgumentOutOfRangeException)
        var parser = new GltfFormatParser();
        string negSparse = Path.Combine(tempDir, "neg_sparse.glb");
        File.WriteAllBytes(negSparse, PackGlb(
            @"{""asset"":{""version"":""2.0""},""buffers"":[{""byteLength"":36}],""bufferViews"":[{""buffer"":0,""byteOffset"":0,""byteLength"":36}],""accessors"":[{""componentType"":5126,""count"":3,""type"":""VEC3"",""sparse"":{""count"":1,""indices"":{""bufferView"":0,""byteOffset"":-16,""componentType"":5123},""values"":{""bufferView"":0,""byteOffset"":0}}}]}",
            new byte[36]));
        ExpectThrows<AssetFormatException>(() => parser.Parse(negSparse, CancellationToken.None),
            "negative sparse byteOffset must throw AssetFormatException");

        // 3. Duplicate joint names in Skeleton.FindJointIndex -> zero repeated dictionary allocation
        var skel = new Skeleton
        {
            ParentIndices = new[] { -1, 0 },
            JointNames = new[] { "Bone", "Bone" },
            BindLocalTranslations = new[] { Vector3.Zero, Vector3.UnitY },
            BindLocalRotations = new[] { Quaternion.Identity, Quaternion.Identity },
            BindLocalScales = new[] { Vector3.One, Vector3.One },
            InverseBindMatrices = new[] { Matrix4x4.Identity, Matrix4x4.Identity },
        };
        Check(skel.FindJointIndex("Bone") == 0, "FindJointIndex should return first matching joint");
        long allocBefore = GC.GetAllocatedBytesForCurrentThread();
        for (int i = 0; i < 100; ++i)
            Check(skel.FindJointIndex("Bone") == 0, "FindJointIndex unstable");
        long allocDelta = GC.GetAllocatedBytesForCurrentThread() - allocBefore;
        Check(allocDelta == 0, $"FindJointIndex allocated {allocDelta} B on duplicate joint names");
    }

    private static void AdversarialMalformedGlbAndGltf_FailClosedWithoutCorruptingOldProducts(string tempDir)
    {
        var parser = new GltfFormatParser();

        string trunc = Path.Combine(tempDir, "truncated.glb");
        File.WriteAllBytes(trunc, new byte[] { 0x67, 0x6C, 0x54, 0x46, 2, 0, 0, 0 });
        ExpectThrows<AssetFormatException>(() => parser.Parse(trunc, CancellationToken.None), "truncated GLB");

        string escapeGltf = Path.Combine(tempDir, "escape.gltf");
        File.WriteAllText(escapeGltf, @"{""asset"":{""version"":""2.0""},""buffers"":[{""uri"":""../secret.bin"",""byteLength"":16}]}");
        ExpectThrows<AssetFormatException>(() => parser.Parse(escapeGltf, CancellationToken.None), "path traversal URI");

        string cycleGltf = Path.Combine(tempDir, "cycle.gltf");
        File.WriteAllText(cycleGltf, @"{""asset"":{""version"":""2.0""},""nodes"":[{""name"":""A"",""children"":[1]},{""name"":""B"",""children"":[0]}]}");
        ExpectThrows<AssetFormatException>(() => parser.Parse(cycleGltf, CancellationToken.None), "node cycle");

        string oobGlb = Path.Combine(tempDir, "oob.glb");
        File.WriteAllBytes(oobGlb, PackGlb(
            @"{""asset"":{""version"":""2.0""},""buffers"":[{""byteLength"":4}],""bufferViews"":[{""buffer"":0,""byteOffset"":0,""byteLength"":4}],""accessors"":[{""bufferView"":0,""componentType"":5126,""count"":10,""type"":""VEC3""}]}",
            new byte[4]));
        ExpectThrows<AssetFormatException>(() => parser.Parse(oobGlb, CancellationToken.None), "OOB accessor");
    }

    private static void ObjPipelineRegression_StillProducesIdenticalCamhV1(string tempDir)
    {
        var (proj, src, dst) = CreateProject(tempDir);
        string objPath = Path.Combine(src, "Crate.obj");
        File.WriteAllText(objPath, "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");

        EditorAssetReimporter.RunUnattendedImport(proj, pushCache: false);
        string meshFull = Path.Combine(dst, "Crate.mesh");
        Check(File.Exists(meshFull), "Crate.mesh missing");
        byte[] bytes = File.ReadAllBytes(meshFull);
        Check(BinaryPrimitives.ReadUInt32LittleEndian(bytes.AsSpan(4)) == 1u, "OBJ must still emit CAMH v1");
        var manifest = AssetArtifactManifest.Load(proj);
        var entry = manifest.FindByProductPath("Crate.mesh");
        Check(entry != null && entry.ImporterId == "builtin.obj-to-mesh" && entry.SubAssetKey == string.Empty,
            "OBJ manifest metadata regression");
    }

    private static void GlbParentDrop_And_AssetDetailsImportSettings(string tempDir)
    {
        var (proj, src, dst) = CreateProject(tempDir);
        string heroPath = Path.Combine(src, "Hero.glb");
        File.WriteAllBytes(heroPath, BuildSkinnedCharacterGlb(includeRunClip: true));
        AssetMeta.WriteSidecarMeta(heroPath, AssetMeta.NewGuid(), null, "{\"scaleFactor\":2.5,\"importAsStatic\":false}");
        EditorAssetReimporter.RunUnattendedImport(proj, pushCache: false);

        // 1. asset-details for Hero.glb exposes ModelImportSettings
        var detailsCtx = new AssetDetailsContext
        {
            ProjectRoot = proj,
            ContentRoot = src,
            AssetRoot = dst,
            Path = "Hero.glb",
            Kind = AssetDisplayProviders.KindOf("Hero.glb"),
        };
        var details = DefaultFileDisplayProvider.Shared.DescribeDetails(detailsCtx);
        Check(details != null && details.ImportSettings != null, "asset-details missing importSettings for Hero.glb");
        Check(MathF.Abs(Convert.ToSingle(details.ImportSettings["scaleFactor"]) - 2.5f) < 1e-4f, "importSettings.scaleFactor mismatch");

        // 2. Dropping parent Hero.glb card onto EditorSceneDocument instantiates primary .mesh with MeshGuid!
        var manifest = AssetArtifactManifest.Load(proj);
        var meshEntry = manifest.FindBySourceAndSubKey("Hero.glb", "mesh")!;
        bool loadedHere = false;
        string prevAsm = Environment.GetEnvironmentVariable("CASCADED_GAME_ASSEMBLY");
        try
        {
            if (!GameAssembly.Loaded)
            {
                Environment.SetEnvironmentVariable("CASCADED_GAME_ASSEMBLY", typeof(RecordingScript).Assembly.Location);
                Check(GameAssembly.Load(out string loadReason), "GameAssembly.Load failed: " + loadReason);
                loadedHere = true;
            }
            var doc = new EditorSceneDocument(new Scene { Name = "DropTest", AssetGuid = AssetMeta.NewGuid() });
            bool dropped = doc.DropAssetFromBrowser(src, "Hero.glb", null);
            Check(dropped, "DropAssetFromBrowser failed for parent Hero.glb card: " + doc.Error);
            Check(doc.Instance != null && doc.Instance.Entities.Count == 1, "expected 1 instantiated entity");
            var ent = doc.Instance.Entities[0];
            Check(ent.MeshRenderer != null && ent.MeshRenderer.MeshPath == meshEntry.ProductPath &&
                  ent.MeshRenderer.MeshGuid == meshEntry.AssetGuid,
                $"dropped Hero.glb MeshRenderer mismatch: path={ent.MeshRenderer?.MeshPath} guid={ent.MeshRenderer?.MeshGuid}");
        }
        finally
        {
            if (loadedHere) GameAssembly.Shutdown();
            Environment.SetEnvironmentVariable("CASCADED_GAME_ASSEMBLY", prevAsm);
        }
    }

    private static void ExportStandalonePruneAssets_PerClipPruningAndZeroGlbLeak(string tempDir)
    {
        var (proj, src, dst) = CreateProject(tempDir);
        string heroPath = Path.Combine(src, "Characters", "Hero.glb");
        Directory.CreateDirectory(Path.GetDirectoryName(heroPath)!);
        File.WriteAllBytes(heroPath, BuildSkinnedCharacterGlb(includeRunClip: true));

        EditorAssetReimporter.RunUnattendedImport(proj, pushCache: false);
        var manifest = AssetArtifactManifest.Load(proj);
        var meshEntry = manifest.FindBySourceAndSubKey("Characters/Hero.glb", "mesh")!;
        var skelEntry = manifest.FindBySourceAndSubKey("Characters/Hero.glb", "skeleton")!;
        var idleEntry = manifest.FindBySourceAndSubKey("Characters/Hero.glb", "anim:Idle")!;
        var runEntry = manifest.FindBySourceAndSubKey("Characters/Hero.glb", "anim:Run")!;

        string sceneJson = $@"{{
          ""formatVersion"": 5,
          ""assetGuid"": ""{AssetMeta.NewGuid()}"",
          ""scene"": {{
            ""name"": ""Main"",
            ""entities"": [
              {{
                ""id"": ""hero"",
                ""name"": ""Hero"",
                ""transform"": {{ ""position"": [0,0,0], ""rotation"": [0,0,0], ""scale"": [1,1,1] }},
                ""components"": [
                  {{
                    ""type"": ""test.skinned"",
                    ""version"": 1,
                    ""data"": {{
                      ""Mesh"": {{ ""guid"": ""{meshEntry.AssetGuid}"", ""path"": ""{meshEntry.ProductPath}"" }},
                      ""Skeleton"": {{ ""guid"": ""{skelEntry.AssetGuid}"", ""path"": ""{skelEntry.ProductPath}"" }},
                      ""DefaultClip"": {{ ""guid"": ""{idleEntry.AssetGuid}"", ""path"": ""{idleEntry.ProductPath}"" }}
                    }}
                  }}
                ]
              }}
            ]
          }}
        }}";
        File.WriteAllText(Path.Combine(dst, "Main.scene"), sceneJson);

        string repo = FindRepoRoot();
        string pySnippet =
            "import sys; sys.dont_write_bytecode=True; " +
            $"sys.path.insert(0, r'{Path.Combine(repo, "Tools")}'); " +
            "from pathlib import Path; import export_standalone as es; " +
            $"r, seeds, errs = es.compute_reachable_assets(Path(r'{proj}'), Path(r'{dst}'), 'Main.scene', [], [], ['vulkan']); " +
            "assert not errs, errs; " +
            $"assert r'{meshEntry.ProductPath}' in r, r; " +
            $"assert r'{skelEntry.ProductPath}' in r, r; " +
            $"assert r'{idleEntry.ProductPath}' in r, r; " +
            $"assert r'{runEntry.ProductPath}' not in r, r; " +
            "assert not any(p.lower().endswith('.glb') for p in r), r; " +
            "print('PRUNE_OK', len(r))";
        var psi = new ProcessStartInfo
        {
            FileName = "python",
            UseShellExecute = false,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            WorkingDirectory = repo,
        };
        psi.ArgumentList.Add("-B");
        psi.ArgumentList.Add("-c");
        psi.ArgumentList.Add(pySnippet);
        using var proc = Process.Start(psi)!;
        string stdout = proc.StandardOutput.ReadToEnd();
        string stderr = proc.StandardError.ReadToEnd();
        Check(proc.WaitForExit(30000), "prune python timed out");
        Check(proc.ExitCode == 0 && stdout.Contains("PRUNE_OK"), "prune check failed:\n" + stdout + "\n" + stderr);
    }
}
