using System;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.GraphicsBackend;

namespace Scripting.Managed
{
    /// <summary>
    /// imgui-docking-sceneview 的 C# 场景渲染材料（1.1 spike 与 5.1 demo 共用）。
    ///
    /// 用后端直建的**外部 GPUTexture**（`CreateGPUTexture`，eSampled|eRT|eTransferSrc|eTransferDst）
    /// 包成 `ScriptRenderTarget`，每帧把一张「帧号驱动颜色」的三角形场景渲进去并**立即**提交执行
    /// （`SubmitGraph` 内部就是 `ExecuteGraph` + `WaitIdle`）。交出去的是 GPUTexture 本身：
    /// 后端全局登记、跨图共享，C++ 的 ImGui pass 在**同一个引擎帧**里采样它。
    /// </summary>
    internal sealed class DockingSceneTarget : IDisposable
    {
        /// <summary>首帧尺寸；之后按 C++ 返回的窗内容区矩形在下一帧对齐（design D3 的「对齐下一帧」）。</summary>
        internal const int InitialSize = 128;

        private readonly ScriptRenderBackend m_Backend;
        private ScriptRenderTarget m_Target;
        private GPUTexture m_Texture;
        private int m_Width;
        private int m_Height;

        internal DockingSceneTarget(ScriptRenderBackend backend)
        {
            m_Backend = backend;
        }

        internal GPUTexture Texture => m_Texture;

        internal int Width => m_Width;

        internal int Height => m_Height;

        internal bool Ready => m_Texture != null && m_Target != null;

        /// <summary>已提交的场景帧数（读数用）。</summary>
        internal int RenderFrames;

        /// <summary>建（或按新尺寸重建）场景纹理。失败原因写进 <paramref name="error"/>。</summary>
        internal bool EnsureSize(int width, int height, out string error)
        {
            error = string.Empty;
            if (width <= 0 || height <= 0)
            {
                error = "场景纹理尺寸非法：" + width + "x" + height;
                return false;
            }
            if (m_Target != null && width == m_Width && height == m_Height)
            {
                return true;
            }
            // 1:1 跟随内容区时会在帧之间重建纹理：先等上一帧的在飞工作（含刚才那次 ImGui 采样图）
            // 结束，避免旧纹理在 GPU 仍引用时被释放（投递方图的缓存状态由采样方图驱动，跨帧释放不安全）。
            if (m_Target != null)
            {
                try
                {
                    m_Backend.WaitIdle();
                }
                catch (Exception)
                {
                    // 等待失败不改变重建流程；异常由下面的建纹理分支照常报出。
                }
            }
            DisposeResources();
            try
            {
                // 外部纹理要同时能：被 C# 当渲染目标写（eRT）、被 ImGui pass 采样（eSampled）、
                // 被测试按字节读回（eTransferSrc）、被上传 / 清屏（eTransferDst）。
                ETextureAccessType access = (ETextureAccessType)((byte)ETextureAccessType.eSampled |
                    (byte)ETextureAccessType.eRT | (byte)ETextureAccessType.eTransferSrc |
                    (byte)ETextureAccessType.eTransferDst);
                var descriptor = new GPUTextureDescriptor
                {
                    format = ETextureFormat.E_R8G8B8A8_UNORM,
                    textureType = ETextureType.e2D,
                    width = (uint)width,
                    height = (uint)height,
                    layers = 1u,
                    mipLevels = 1u,
                    samples = EMultiSampleCount.e1,
                };
                m_Texture = m_Backend.Native.CreateGPUTexture(descriptor, access);
                if (m_Texture == null)
                {
                    error = "CreateGPUTexture 返回空：" + m_Backend.GetLastError();
                    return false;
                }
                m_Target = new ScriptRenderTarget(ImageHandle.FromGPUTexture(m_Texture), (uint)width, (uint)height,
                    false, m_Texture, null);
                m_Width = width;
                m_Height = height;
                return true;
            }
            catch (Exception ex)
            {
                error = "建场景纹理异常：" + ex.GetType().Name + ":" + ex.Message;
                return false;
            }
        }

        /// <summary>
        /// 渲一帧动态场景并立即执行：
        ///   * 默认（showcase=false）：三角形三个顶点同色 = 当帧颜色，清屏色也相同 ⇒ 整张 RT 是纯色，
        ///     中心像素与 RT 哈希都可写死核对；帧号变颜色就变，所以「空 ≠ 旧帧 ≠ 当帧」；
        ///   * showcase=true：顶点红/绿/蓝 + 深色清屏 —— 只给 6.2 截图用，让 SceneView 里看得见
        ///     真正的三角形场景（headless 判据永不走这条）。
        /// </summary>
        internal bool Render(byte red, byte green, byte blue, bool showcase, out string error)
        {
            error = string.Empty;
            if (!Ready)
            {
                error = "场景纹理未建（先 EnsureSize）";
                return false;
            }
            float rf = red / 255.0f;
            float gf = green / 255.0f;
            float bf = blue / 255.0f;
            float[] values = showcase
                ? new[]
                {
                    -0.60f, -0.55f, 0.0f, 0.90f, 0.20f, 0.20f,
                     0.60f, -0.55f, 0.0f, 0.20f, 0.85f, 0.30f,
                     0.00f,  0.70f, 0.0f, 0.25f, 0.45f, 1.00f,
                }
                : new[]
                {
                    -0.25f, -0.25f, 0.0f, rf, gf, bf,
                     0.25f, -0.25f, 0.0f, rf, gf, bf,
                     0.00f,  0.50f, 0.0f, rf, gf, bf,
                };
            byte[] vertexBytes = new byte[values.Length * sizeof(float)];
            Buffer.BlockCopy(values, 0, vertexBytes, 0, vertexBytes.Length);
            // 截图模式的清屏色也换掉（深蓝黑），headless 模式清屏色 = 当帧颜色。
            float clearRed = showcase ? 0.05f : rf;
            float clearGreen = showcase ? 0.05f : gf;
            float clearBlue = showcase ? 0.10f : bf;
            return SubmitScene(vertexBytes, clearRed, clearGreen, clearBlue, 1.0f, out error);
        }

        /// <summary>
        /// 编辑器 ImGui 壳的**固定内容**（editor-imgui-shell 2.1 / design D4）：复用 EditorSceneView 的渲染材料
        /// （三个顶点全红 (1,0,0) + 着色器 `Shaders/Test/TestSimpleTriangle` + 清屏 (0,0.5,0,1,1)），经本类的
        /// 外部 GPUTexture 渲进 SceneView——**不是** EditorSceneView 那条窗口 target + capture + Present 路径。
        /// 读回值：背景 (0,128,0)、三角 (255,0,0)（与既有两个壳的像素口径逐字相同）。
        /// 帧号不参与颜色：编辑器壳要的是稳定画面，测试按写死色采样。
        /// </summary>
        internal bool RenderEditorScene(out string error)
        {
            float[] values =
            {
                -0.25f, -0.25f, 0.0f, 1.0f, 0.0f, 0.0f,
                 0.25f, -0.25f, 0.0f, 1.0f, 0.0f, 0.0f,
                 0.00f,  0.50f, 0.0f, 1.0f, 0.0f, 0.0f,
            };
            byte[] vertexBytes = new byte[values.Length * sizeof(float)];
            Buffer.BlockCopy(values, 0, vertexBytes, 0, vertexBytes.Length);
            return SubmitScene(vertexBytes, 0.0f, 0.5f, 0.0f, 1.0f, out error);
        }

        /// <summary>把一份顶点字节按「位置+颜色」流提交进本对象的外部纹理并等待完成（Render 两个入口共用）。</summary>
        private bool SubmitScene(byte[] vertexBytes, float clearRed, float clearGreen, float clearBlue, float clearAlpha,
            out string error)
        {
            error = string.Empty;
            if (!Ready)
            {
                error = "场景纹理未建（先 EnsureSize）";
                return false;
            }
            try
            {
                using (ScriptRenderGraph graph = m_Backend.CreateGraph())
                {
                    if (graph == null)
                    {
                        error = "CreateGraph 返回空：" + m_Backend.GetLastError();
                        return false;
                    }
                    int status = graph.AddBuffer("DockingSceneVertices",
                        new GPUBufferDescriptor { count = 3u, stride = 24u }, vertexBytes);
                    if (status != 0)
                    {
                        error = graph.GetLastError();
                        return false;
                    }
                    status = graph.SetPositionColorStream("DockingSceneVertices", 24u, 0u, 12u);
                    if (status != 0)
                    {
                        error = graph.GetLastError();
                        return false;
                    }
                    status = graph.AddTrianglePass(m_Target, "Shaders/Test/TestSimpleTriangle",
                        "DockingSceneVertices", "DockingSceneVertices", 3u, clearRed, clearGreen, clearBlue,
                        clearAlpha);
                    if (status != 0)
                    {
                        error = graph.GetLastError();
                        return false;
                    }
                    // 这里**故意不调 Finalize**：本图最后一步是把纹理当颜色附件写（RT 态），后端在图
                    // 执行完会把外部纹理的缓存状态记成 RT；下一帧 C++ 的 ImGui 采样图读到这个缓存状态，
                    // 就会自己发 RT→SHADER_READ_ONLY 的布局过渡。若在这里抢先 `Finalize(eSampled)`，
                    // 会出现"图内 finalize 过渡"与"图间缓存状态"两套口径打架的验证层错误
                    // （S5 Vulkan 验证层实测：RT→采样缺过渡）。跨图状态过渡由采样方图的缓存状态驱动。
                    status = m_Backend.SubmitGraph(graph);
                    if (status != 0)
                    {
                        error = "SubmitGraph 被拒绝：" + m_Backend.GetLastError();
                        return false;
                    }
                    // SubmitGraph 已经 ExecuteGraph（同步提交）；再 WaitIdle 保证渲染在本帧 ImGui
                    // 采样之前真正完成（与既有脚本渲染用例同一同步口径）。
                    m_Backend.WaitIdle();
                    ++RenderFrames;
                    return true;
                }
            }
            catch (Exception ex)
            {
                error = "渲场景异常：" + ex.GetType().Name + ":" + ex.Message;
                return false;
            }
        }

        public void Dispose()
        {
            DisposeResources();
        }

        private void DisposeResources()
        {
            if (m_Target != null)
            {
                m_Target.Dispose();
                m_Target = null;
            }
            if (m_Texture != null)
            {
                m_Texture.Dispose();
                m_Texture = null;
            }
            m_Width = 0;
            m_Height = 0;
        }
    }

    /// <summary>
    /// 场景颜色表（帧号 → RGB）：C# 与 C++ 测试各写一份**同一公式**，C++ 侧另外写死前几帧的具体值
    /// （期望不取自探针自报）。帧号从 1 开始；同一帧号两端必须得到同一颜色。
    /// </summary>
    internal static class DockingSceneColor
    {
        internal static void ForFrame(int frame, out byte red, out byte green, out byte blue)
        {
            int n = frame < 1 ? 1 : frame;
            red = (byte)(40 + (n * 37) % 200);
            green = (byte)(60 + (n * 53) % 180);
            blue = (byte)(80 + (n * 71) % 160);
        }

        /// <summary>
        /// 5.2 双 SceneView 的 A 窗（`SceneView`）颜色：偏红系，帧号驱动（帧号变颜色就变）。
        /// 红分量恒 ≥160；C++ 侧用同一公式 + 前 24 帧写死值独立核对。
        /// </summary>
        internal static void ForFrameViewA(int frame, out byte red, out byte green, out byte blue)
        {
            int n = frame < 1 ? 1 : frame;
            red = (byte)(160 + (n * 17) % 80);
            green = (byte)(30 + (n * 11) % 60);
            blue = (byte)(30 + (n * 7) % 50);
        }

        /// <summary>
        /// 5.2 双 SceneView 的 B 窗（`SceneView2`）颜色：偏蓝系，帧号驱动。红分量恒 ≤69、
        /// 蓝分量恒 ≥150，所以任何帧都与 A 窗颜色互异（共用一张 RT 的红态因此能被同色检出）。
        /// </summary>
        internal static void ForFrameViewB(int frame, out byte red, out byte green, out byte blue)
        {
            int n = frame < 1 ? 1 : frame;
            red = (byte)(20 + (n * 11) % 50);
            green = (byte)(40 + (n * 13) % 60);
            blue = (byte)(150 + (n * 19) % 90);
        }

        /// <summary>
        /// 多视口测试的浮动 SceneView（`SceneView Float`）颜色：绿系为主，帧号驱动。红分量恒 ≤49、
        /// 绿分量恒 ≥180、蓝分量恒 ≤69，所以任何帧都与 A（红≥160）、B（蓝≥150）以及单场景公式
        /// （绿=60..239、蓝=80..239）互异 —— 次级 OS 窗口的捕获像素因此能证明"浮窗显示的是自己的纹理"。
        /// </summary>
        internal static void ForFrameViewFloat(int frame, out byte red, out byte green, out byte blue)
        {
            int n = frame < 1 ? 1 : frame;
            red = (byte)(10 + (n * 19) % 40);
            green = (byte)(180 + (n * 13) % 60);
            blue = (byte)(20 + (n * 31) % 50);
        }
    }

    /// <summary>
    /// 探针用的小工具：一张**可读回**的全零外部纹理（红态①的"从未渲染"素材）。
    /// 不能用 `ScriptRenderBackend.CreateTexture`：它按时序只给 `eTransferDst|eSampled`，没有
    /// `eTransferSrc`，C++ 侧 `Readback` 会拿不到令牌、也就核不了"RT 哈希 = 零哈希"。
    /// </summary>
    internal static class DockingProbeSupport
    {
        internal static GPUTexture CreateReadableZeroTexture(ScriptRenderBackend backend, string name,
            uint width, uint height)
        {
            if (backend == null || width == 0u || height == 0u)
            {
                return null;
            }
            try
            {
                ETextureAccessType access = (ETextureAccessType)((byte)ETextureAccessType.eSampled |
                    (byte)ETextureAccessType.eTransferDst | (byte)ETextureAccessType.eTransferSrc);
                var descriptor = new GPUTextureDescriptor
                {
                    format = ETextureFormat.E_R8G8B8A8_UNORM,
                    textureType = ETextureType.e2D,
                    width = width,
                    height = height,
                    layers = 1u,
                    mipLevels = 1u,
                    samples = EMultiSampleCount.e1,
                };
                GPUTexture texture = backend.Native.CreateGPUTexture(descriptor, access);
                if (texture == null)
                {
                    return null;
                }
                texture.SetName(name);
                // 上传全零字节并转采样态（与 CreateTexture 的内部控制图同构，只是多带 eTransferSrc）。
                using (GPUGraph upload = GPUGraph.Create())
                {
                    ImageHandle image = ImageHandle.FromGPUTexture(texture);
                    ScriptUpload.ScheduleData(upload, image, new byte[width * height * 4u]);
                    upload.Finalize(image, ETextureAccessType.eSampled);
                    backend.Native.ExecuteGraph(upload);
                    backend.Native.WaitIdle();
                }
                return texture;
            }
            catch (Exception)
            {
                return null;
            }
        }
    }
}
