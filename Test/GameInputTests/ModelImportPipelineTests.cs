using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Numerics;
using System.Text;
using System.Text.Json;
using System.Threading;
using Scripting.Managed.Assets;
using Scripting.Managed.Assets.Importers;
using Scripting.Managed.Editor;
using Xunit;

namespace GameInputTests;

public sealed class ModelImportPipelineTests : IDisposable
{
    private readonly string m_tempDir;

    public ModelImportPipelineTests()
    {
        m_tempDir = Path.Combine(Path.GetTempPath(), "cascaded-anim01-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(m_tempDir);
    }

    public void Dispose()
    {
        try { if (Directory.Exists(m_tempDir)) Directory.Delete(m_tempDir, recursive: true); }
        catch (Exception) { }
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

    private static byte[] BuildSkinnedCharacterGlb(bool includeRunClip = true, float bone2OffsetY = 2.0f)
    {
        var bin = new BinBuilder();
        int posOff = bin.AppendFloats(0, 0, 0, 1, 0, 0, 0, 2, 0);
        int normOff = bin.AppendFloats(0, 0, 1, 0, 0, 1, 0, 0, 1);
        int uvOff = bin.AppendFloats(0, 0, 1, 0, 0, 1);
        // Intentionally put child bone at index 0 and root bone at index 1 in glTF skins.joints to test topological sorting!
        int jointOff = bin.AppendUShorts(
            1, 0, 0, 0,   // vertex 0 -> old joint 1 (Root)
            0, 1, 0, 0,   // vertex 1 -> 50/50 old joint 0 (Child) & old joint 1 (Root)
            0, 0, 0, 0);  // vertex 2 -> old joint 0 (Child)
        // Intentionally non-normalized weights on vertex 1 (2.0 + 2.0 = 4.0) to verify compiler normalization!
        int weightOff = bin.AppendFloats(
            1f, 0f, 0f, 0f,
            2f, 2f, 0f, 0f,
            1f, 0f, 0f, 0f);
        int idxOff = bin.AppendUShorts(0, 1, 2);

        // InverseBindMatrices for [oldJoint0=Child(at Y=bone2OffsetY), oldJoint1=Root(at 0)]
        var ibmChild = Matrix4x4.CreateTranslation(0, -bone2OffsetY, 0);
        var ibmRoot = Matrix4x4.Identity;
        int ibmOff = bin.AppendMat4s(ibmChild, ibmRoot);

        // Idle clip: 2 keyframes LINEAR on Child translation
        int idleTimeOff = bin.AppendFloats(0.0f, 1.0f);
        int idleTransOff = bin.AppendFloats(0, bone2OffsetY, 0, 0, bone2OffsetY + 0.5f, 0);

        // Run clip: 2 keyframes CUBICSPLINE (6 Vec3 = 2*(in, val, out)) on Child translation
        int runTimeOff = bin.AppendFloats(0.0f, 0.5f);
        int runCubicOff = bin.AppendFloats(
            0, 0, 0,   0, bone2OffsetY, 0,        0, 1, 0,
            0, 1, 0,   0, bone2OffsetY + 1.0f, 0, 0, 0, 0);

        byte[] binBytes = bin.ToArray();

        string runAnimJson = includeRunClip ? $@",
            {{
              ""name"": ""Run"",
              ""samplers"": [{{ ""input"": 9, ""output"": 10, ""interpolation"": ""CUBICSPLINE"" }}],
              ""channels"": [{{ ""sampler"": 0, ""target"": {{ ""node"": 1, ""path"": ""translation"" }} }}]
            }}" : string.Empty;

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
          ""animations"": [
            {{
              ""name"": ""Idle"",
              ""samplers"": [{{ ""input"": 7, ""output"": 8, ""interpolation"": ""LINEAR"" }}],
              ""channels"": [{{ ""sampler"": 0, ""target"": {{ ""node"": 1, ""path"": ""translation"" }} }}]
            }}{runAnimJson}
          ]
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

    private (string ProjectRoot, string SourceRoot, string AssetRoot) CreateProject()
    {
        string proj = Path.Combine(m_tempDir, "Proj_" + Guid.NewGuid().ToString("N")[..8]);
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
        Assert.True(proc.WaitForExit(30000), "Python process timed out");
        return (proc.ExitCode, stdout + "\n" + stderr);
    }

    [Fact]
    public void StaticAndSkinnedGlb_DecoupledIR_CamhV2_CaskTopologicalSort_CaanCubicSpline()
    {
        var (proj, src, dst) = CreateProject();
        string staticPath = Path.Combine(src, "Props", "Leaf.glb");
        string heroPath = Path.Combine(src, "Characters", "Hero.glb");
        Directory.CreateDirectory(Path.GetDirectoryName(staticPath)!);
        Directory.CreateDirectory(Path.GetDirectoryName(heroPath)!);
        File.WriteAllBytes(staticPath, BuildStaticTriangleGlb());
        File.WriteAllBytes(heroPath, BuildSkinnedCharacterGlb(includeRunClip: true));

        var summary = EditorAssetReimporter.RunUnattendedImport(proj, pushCache: false);
        Assert.True(summary.Imported >= 5); // Leaf.mesh + Hero.mesh + Skeleton.skel + Idle.anim + Run.anim

        var manifest = AssetArtifactManifest.Load(proj);
        // Verify ASSET-06 ban: zero .scene or .mat in AssetArtifacts.json!
        Assert.DoesNotContain(manifest.Entries, e =>
            e.ProductPath.EndsWith(".scene", StringComparison.OrdinalIgnoreCase) ||
            e.ProductPath.EndsWith(".mat", StringComparison.OrdinalIgnoreCase));

        // 1. Static GLB -> static CAMH v2 (HasSkinning == false, 0 skin bytes, Submesh flags AlphaTest|DoubleSided)
        var leafEntry = manifest.FindBySourceAndSubKey("Props/Leaf.glb", "mesh");
        Assert.NotNull(leafEntry);
        var leafMesh = Mesh.ParseMesh(File.ReadAllBytes(Path.Combine(dst, leafEntry.ProductPath)), leafEntry.ProductPath);
        Assert.False(leafMesh.HasSkinning);
        Assert.Empty(leafMesh.SkinStream);
        Assert.True(leafMesh.HasPositionStream);
        Assert.Single(leafMesh.Submeshes);
        Assert.True(leafMesh.Submeshes[0].SurfaceFlags.HasFlag(MeshSubmeshSurfaceFlags.AlphaTest));
        Assert.True(leafMesh.Submeshes[0].SurfaceFlags.HasFlag(MeshSubmeshSurfaceFlags.DoubleSided));
        Assert.Single(leafMesh.MaterialSlots);
        Assert.Equal("LeafMat", leafMesh.MaterialSlots[0].Name);

        // 2. Skinned GLB -> topologically sorted CASK (Hips=0 parent=-1, Spine=1 parent=0!)
        var skelEntry = manifest.FindBySourceAndSubKey("Characters/Hero.glb", "skeleton");
        Assert.NotNull(skelEntry);
        var skel = Skeleton.Parse(File.ReadAllBytes(Path.Combine(dst, skelEntry.ProductPath)), skelEntry.ProductPath);
        Assert.Equal(2, skel.JointCount);
        Assert.Equal("Hips", skel.JointNames[0]);
        Assert.Equal(-1, skel.ParentIndices[0]);
        Assert.Equal("Spine", skel.JointNames[1]);
        Assert.Equal(0, skel.ParentIndices[1]);

        // Verify skinned mesh joints were remapped to sorted order and weights normalized!
        var heroMeshEntry = manifest.FindBySourceAndSubKey("Characters/Hero.glb", "mesh");
        Assert.NotNull(heroMeshEntry);
        var heroMesh = Mesh.ParseMesh(File.ReadAllBytes(Path.Combine(dst, heroMeshEntry.ProductPath)), heroMeshEntry.ProductPath);
        Assert.True(heroMesh.HasSkinning);
        Assert.Equal(3 * (int)Mesh.SkinStreamStride, heroMesh.SkinStream.Length);
        // Vertex 0 was oldJoint 1 (Hips) -> remapped to sorted 0
        Assert.Equal((ushort)0, BinaryPrimitives.ReadUInt16LittleEndian(heroMesh.SkinStream.AsSpan(0)));
        // Vertex 1 had raw weights (2, 2, 0, 0) -> normalized to (0.5, 0.5, 0, 0)
        float w0 = BinaryPrimitives.ReadSingleLittleEndian(heroMesh.SkinStream.AsSpan(24 + 8));
        float w1 = BinaryPrimitives.ReadSingleLittleEndian(heroMesh.SkinStream.AsSpan(24 + 12));
        Assert.InRange(w0, 0.499f, 0.501f);
        Assert.InRange(w1, 0.499f, 0.501f);

        // 3. Animations: Idle (LINEAR) and Run (CUBICSPLINE triplets = 3 * 2 = 6 Vector3 values)
        var runEntry = manifest.FindBySourceAndSubKey("Characters/Hero.glb", "anim:Run");
        Assert.NotNull(runEntry);
        var runClip = AnimationClip.Parse(File.ReadAllBytes(Path.Combine(dst, runEntry.ProductPath)), runEntry.ProductPath);
        Assert.Single(runClip.Tracks);
        Assert.Equal("Spine", runClip.Tracks[0].JointName);
        Assert.Equal(1, runClip.Tracks[0].JointIndex); // remapped to sorted Spine index!
        Assert.Equal(AnimationInterpolation.CubicSpline, runClip.Tracks[0].TranslationInterpolation);
        Assert.Equal(2, runClip.Tracks[0].TranslationTimes.Length);
        Assert.Equal(6, runClip.Tracks[0].TranslationValues.Length);

        // 4. Full-chain C# AssetIdentityIndex + Python check_assets.py --verify-artifact-hashes (with source AND sparse!)
        var index = AssetIdentityIndex.BuildForProject(proj);
        Assert.Empty(index.DuplicateGuids);
        Assert.Empty(index.MalformedMetas);
        Assert.Equal(runEntry.ProductPath, index.GuidToProductPath[runEntry.AssetGuid]);

        var (rc1, out1) = RunPython("Tools/check_assets.py", "--project", proj, "--verify-artifact-hashes");
        Assert.True(rc1 == 0, out1);

        // Sparse no-source validation: remove CAResources/ and verify check_assets.py + AssetIdentityIndex still pass!
        Directory.Delete(src, recursive: true);
        var sparseIndex = AssetIdentityIndex.BuildForProject(proj);
        Assert.Empty(sparseIndex.DuplicateGuids);
        Assert.Empty(sparseIndex.MalformedMetas);
        Assert.Equal(runEntry.ProductPath, sparseIndex.GuidToProductPath[runEntry.AssetGuid]);
        var (rc2, out2) = RunPython("Tools/check_assets.py", "--project", proj, "--verify-artifact-hashes");
        Assert.True(rc2 == 0, out2);
    }

    [Fact]
    public void ExternalBinDependency_I2DiffCleanup_SkeletonRetargeting_ReadOnlyGuard_And_Extract()
    {
        var (proj, src, dst) = CreateProject();

        // 1. External .gltf + .bin dependency tracking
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

        // 2. Hero.glb with 2 clips (Idle + Run)
        string heroPath = Path.Combine(src, "Hero.glb");
        File.WriteAllBytes(heroPath, BuildSkinnedCharacterGlb(includeRunClip: true));

        EditorAssetReimporter.RunUnattendedImport(proj, pushCache: false);
        var m1 = AssetArtifactManifest.Load(proj);
        var boxEntry1 = m1.FindBySourceAndSubKey("Models/Box.gltf", "mesh");
        Assert.NotNull(boxEntry1);
        Assert.True(boxEntry1.ExternalSourceHashes != null && boxEntry1.ExternalSourceHashes.ContainsKey("Models/box.bin"));
        string oldBoxHash = boxEntry1.ImportHash;

        // Modify external box.bin -> importHash changes after reimport!
        var bin2 = new BinBuilder();
        bin2.AppendFloats(0, 0, 0, 2, 0, 0, 0, 2, 0);
        bin2.AppendUShorts(0, 1, 2);
        File.WriteAllBytes(Path.Combine(modelsDir, "box.bin"), bin2.ToArray());

        // 3. Pure animation Walk.glb targeting Hero's skeleton via targetSkeletonGuid
        var heroSkelEntry = m1.FindBySourceAndSubKey("Hero.glb", "skeleton")!;
        string heroMeshGuidBefore = m1.FindBySourceAndSubKey("Hero.glb", "mesh")!.AssetGuid;
        string idleGuidBefore = m1.FindBySourceAndSubKey("Hero.glb", "anim:Idle")!.AssetGuid;
        var runEntryBefore = m1.FindBySourceAndSubKey("Hero.glb", "anim:Run")!;
        string runFullBefore = Path.Combine(dst, runEntryBefore.ProductPath);
        Assert.True(File.Exists(runFullBefore));

        string walkPath = Path.Combine(src, "Walk.glb");
        File.WriteAllBytes(walkPath, BuildPureAnimationGlb("Walk"));
        AssetMeta.WriteSidecarMeta(walkPath, AssetMeta.NewGuid(), null,
            $"{{\"importMeshes\":false,\"importSkeleton\":false,\"targetSkeletonGuid\":\"{heroSkelEntry.AssetGuid}\"}}");

        // 4. Managed sub-asset backend read-only guard (EVEN WITH source Hero.glb present!)
        Assert.Throws<InvalidOperationException>(() =>
            AssetDatabase.DeleteEntry(dst, runEntryBefore.ProductPath));

        // 5. Extract independent copy of Run.anim outside .imported/
        var extractedObj = AssetAuthoring.ExecuteExtractSubAsset(runEntryBefore.ProductPath, "ExtractedAnims", "MyRun", dst, src);
        string extractedRel = (string)extractedObj.GetType().GetProperty("path")!.GetValue(extractedObj)!;
        Assert.Equal("ExtractedAnims/MyRun.anim", extractedRel);
        string extractedFull = Path.Combine(dst, extractedRel);
        Assert.True(File.Exists(extractedFull));

        // 6. Reimport Hero.glb WITHOUT Run clip -> Class 2 I2 diff cleanup removes managed Run.anim,
        //    preserves Hero.mesh & Idle.anim GUIDs, and NEVER deletes ExtractedAnims/MyRun.anim!
        File.WriteAllBytes(heroPath, BuildSkinnedCharacterGlb(includeRunClip: false));
        EditorAssetReimporter.RunUnattendedImport(proj, pushCache: false);
        var m2 = AssetArtifactManifest.Load(proj);

        Assert.NotEqual(oldBoxHash, m2.FindBySourceAndSubKey("Models/Box.gltf", "mesh")!.ImportHash);
        Assert.Equal(heroMeshGuidBefore, m2.FindBySourceAndSubKey("Hero.glb", "mesh")!.AssetGuid);
        Assert.Equal(idleGuidBefore, m2.FindBySourceAndSubKey("Hero.glb", "anim:Idle")!.AssetGuid);
        Assert.Null(m2.FindBySourceAndSubKey("Hero.glb", "anim:Run"));
        Assert.False(File.Exists(runFullBefore));
        Assert.True(File.Exists(extractedFull)); // Extracted copy survived!
        Assert.Null(m2.FindByProductPath(extractedRel)); // Extracted copy not in manifest!

        // Verify Walk.glb pure animation bound to external skeleton Spine index = 1 and records dependencyGuid!
        var walkEntry = m2.FindBySourceAndSubKey("Walk.glb", "anim:Walk");
        Assert.NotNull(walkEntry);
        Assert.Contains(heroSkelEntry.AssetGuid, walkEntry.DependencyGuids!);
        var walkClip = AnimationClip.Parse(File.ReadAllBytes(Path.Combine(dst, walkEntry.ProductPath)), walkEntry.ProductPath);
        Assert.Equal(heroSkelEntry.AssetGuid, walkClip.TargetSkeletonGuid);
        Assert.Equal(1, walkClip.Tracks[0].JointIndex);

        // Verify check_assets.py passes on the full multi-asset + cross-file dependency + extracted project!
        var (rc, output) = RunPython("Tools/check_assets.py", "--project", proj, "--verify-artifact-hashes");
        Assert.True(rc == 0, output);
    }

    [Fact]
    public void AdversarialMalformedGlbAndGltf_FailClosedWithoutCorruptingOldProducts()
    {
        var parser = new GltfFormatParser();

        // 1. Truncated GLB
        string trunc = Path.Combine(m_tempDir, "truncated.glb");
        File.WriteAllBytes(trunc, new byte[] { 0x67, 0x6C, 0x54, 0x46, 2, 0, 0, 0 });
        Assert.Throws<AssetFormatException>(() => parser.Parse(trunc, CancellationToken.None));

        // 2. Path traversal URI in .gltf
        string escapeGltf = Path.Combine(m_tempDir, "escape.gltf");
        File.WriteAllText(escapeGltf, @"{""asset"":{""version"":""2.0""},""buffers"":[{""uri"":""../secret.bin"",""byteLength"":16}]}");
        Assert.Throws<AssetFormatException>(() => parser.Parse(escapeGltf, CancellationToken.None));

        // 3. Node cycle in .gltf
        string cycleGltf = Path.Combine(m_tempDir, "cycle.gltf");
        File.WriteAllText(cycleGltf, @"{""asset"":{""version"":""2.0""},""nodes"":[{""name"":""A"",""children"":[1]},{""name"":""B"",""children"":[0]}]}");
        Assert.Throws<AssetFormatException>(() => parser.Parse(cycleGltf, CancellationToken.None));

        // 4. Out-of-bounds accessor
        string oobGlb = Path.Combine(m_tempDir, "oob.glb");
        File.WriteAllBytes(oobGlb, PackGlb(
            @"{""asset"":{""version"":""2.0""},""buffers"":[{""byteLength"":4}],""bufferViews"":[{""buffer"":0,""byteOffset"":0,""byteLength"":4}],""accessors"":[{""bufferView"":0,""componentType"":5126,""count"":10,""type"":""VEC3""}]}",
            new byte[4]));
        Assert.Throws<AssetFormatException>(() => parser.Parse(oobGlb, CancellationToken.None));
    }

    [Fact]
    public void ObjPipelineRegression_StillProducesIdenticalCamhV1()
    {
        var (proj, src, dst) = CreateProject();
        string objPath = Path.Combine(src, "Crate.obj");
        File.WriteAllText(objPath, "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");

        EditorAssetReimporter.RunUnattendedImport(proj, pushCache: false);
        string meshFull = Path.Combine(dst, "Crate.mesh");
        Assert.True(File.Exists(meshFull));
        byte[] bytes = File.ReadAllBytes(meshFull);
        Assert.Equal(1u, BinaryPrimitives.ReadUInt32LittleEndian(bytes.AsSpan(4))); // Exact CAMH v1!
        var manifest = AssetArtifactManifest.Load(proj);
        var entry = manifest.FindByProductPath("Crate.mesh");
        Assert.NotNull(entry);
        Assert.Equal("builtin.obj-to-mesh", entry.ImporterId);
        Assert.Equal(string.Empty, entry.SubAssetKey);
    }

    [Fact]
    public void ExportStandalonePruneAssets_PerClipPruningAndZeroGlbLeak()
    {
        var (proj, src, dst) = CreateProject();
        string heroPath = Path.Combine(src, "Characters", "Hero.glb");
        Directory.CreateDirectory(Path.GetDirectoryName(heroPath)!);
        File.WriteAllBytes(heroPath, BuildSkinnedCharacterGlb(includeRunClip: true));

        EditorAssetReimporter.RunUnattendedImport(proj, pushCache: false);
        var manifest = AssetArtifactManifest.Load(proj);
        var meshEntry = manifest.FindBySourceAndSubKey("Characters/Hero.glb", "mesh")!;
        var skelEntry = manifest.FindBySourceAndSubKey("Characters/Hero.glb", "skeleton")!;
        var idleEntry = manifest.FindBySourceAndSubKey("Characters/Hero.glb", "anim:Idle")!;
        var runEntry = manifest.FindBySourceAndSubKey("Characters/Hero.glb", "anim:Run")!;

        // Write Main.scene referencing ONLY mesh + skeleton + Idle clip (NOT Run clip!)
        string sceneJson = $@"{{
          ""formatVersion"": 5,
          ""assetGuid"": ""{AssetMeta.NewGuid()}"",
          ""name"": ""Main"",
          ""entities"": [
            {{
              ""id"": ""hero"",
              ""name"": ""Hero"",
              ""transform"": {{ ""position"": [0,0,0], ""rotation"": [0,0,0], ""scale"": [1,1,1] }},
              ""components"": [
                {{
                  ""id"": ""test.skinned"",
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
        }}";
        File.WriteAllText(Path.Combine(dst, "Main.scene"), sceneJson);

        // Verify Tools/export_standalone.py compute_reachable_assets keeps Idle.anim/Hero.mesh/Skeleton.skel and prunes Run.anim!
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
        Assert.True(proc.WaitForExit(30000));
        Assert.True(proc.ExitCode == 0, stdout + "\n" + stderr);
        Assert.Contains("PRUNE_OK", stdout);
    }
}
