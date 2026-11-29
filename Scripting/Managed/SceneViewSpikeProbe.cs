using System;
using System.Globalization;
using System.IO;
using System.Text;
using Scripting.Generated.Bindings;
using Scripting.Generated.Bindings.GraphicsBackend;

namespace Scripting.Managed
{
    /// <summary>
    /// imgui-docking-sceneview 1.1 的跨图排序 spike 探针（**不依赖任何新绑定**：只用现有
    /// `CreateGPUTexture` + `ScriptRenderTarget` + 图提交）。
    ///
    /// 它证明的是顺序问题：C# 在宿主 Tick 里把动态场景（帧号驱动颜色）渲进一张**外部 GPUTexture**
    /// 并立即执行；C++ 在同一次 Tick 返回之后把这张纹理交给 ImGui pass 采样，捕获到的中心像素必须是
    /// **当帧**颜色。红态：
    ///   * `norender` —— C# 从不渲场景（交出去的是全零纹理）⇒ 中心零、RT 哈希是零哈希；
    ///   * `late`     —— C# 在采样之后才渲当帧颜色 ⇒ 采样到上一帧颜色（旧帧 ≠ 当帧）。
    ///
    /// 门控：`CASCADED_IMGUI_SCENE_SPIKE` = 读数文件路径（不设 = Tick 零行为）。
    /// 相位：`CASCADED_IMGUI_SCENE_SPIKE_PHASE`（`green` / `norender` / `late`）；
    /// `late` 的补渲由 C++ 在采样之后设 `CASCADED_IMGUI_SCENE_SPIKE_RENDER_NOW=1` 再 Tick 一次触发。
    /// 读数 `rt_handle` 是 GPUTexture 的对象句柄（CSharpHost 句柄表里的强句柄），C++ 用后端目标类型表
    /// 的 `ResolveHandle` 解析成原生指针再显示。
    /// </summary>
    internal static unsafe class SceneViewSpikeProbe
    {
        internal const string ReadingsVariable = "CASCADED_IMGUI_SCENE_SPIKE";
        internal const string PhaseVariable = "CASCADED_IMGUI_SCENE_SPIKE_PHASE";
        internal const string RenderNowVariable = "CASCADED_IMGUI_SCENE_SPIKE_RENDER_NOW";

        private static DockingSceneTarget s_scene;
        private static GPUTexture s_zeroTexture;
        private static bool s_initialized;
        private static int s_renderFrames;
        /// <summary>纹理里当前装的是第几帧颜色（0 = 从没渲过 / 全零纹理）。</summary>
        private static int s_textureFrame;

        /// <summary>宿主每帧调用一次；读数文件没设时立即返回（生产零行为）。</summary>
        internal static void Tick(EngineApiMirror* api)
        {
            string path = Environment.GetEnvironmentVariable(ReadingsVariable);
            if (string.IsNullOrEmpty(path) || api == null)
            {
                return;
            }
            if (!s_initialized)
            {
                ScriptRenderBackend backend = Host.DockingRenderBackend();
                if (backend == null)
                {
                    Write("probe_error", "渲染后端糖层取不到（CRenderBackend 表未绑定）");
                    return;
                }
                s_scene = new DockingSceneTarget(backend);
                string error;
                if (!s_scene.EnsureSize(DockingSceneTarget.InitialSize, DockingSceneTarget.InitialSize, out error))
                {
                    Write("probe_error", error);
                    return;
                }
                s_initialized = true;
                Write("initialized", 1);
            }
            string phase = Environment.GetEnvironmentVariable(PhaseVariable) ?? "green";
            switch (phase)
            {
                case "green":
                    RenderFrame();
                    break;
                case "norender":
                    ZeroTexture();
                    Write("rendered_frame", 0);
                    Write("rendered_rgba", "0,0,0,0");
                    Write("scene_passes", 0);
                    Write("rt_handle", TextureHandle(ZeroTexture()));
                    Write("rt_width", 8);
                    Write("rt_height", 8);
                    Write("texture_frame", 0);
                    break;
                case "late":
                    if (Environment.GetEnvironmentVariable(RenderNowVariable) == "1")
                    {
                        // 红态②的补渲：C++ 在采样与图执行之后才调这次 Tick。
                        RenderFrame();
                        Write("late_render", s_renderFrames);
                    }
                    else
                    {
                        // 采样前**不渲**：纹理里是上一帧颜色。
                        Write("rendered_frame", 0);
                        Write("rt_handle", TextureHandle(DisplayedTexture()));
                        Write("rt_width", s_scene.Width);
                        Write("rt_height", s_scene.Height);
                        Write("texture_frame", s_textureFrame);
                    }
                    break;
                default:
                    Write("probe_error", "未知相位：" + phase);
                    break;
            }
        }

        private static void RenderFrame()
        {
            if (!s_scene.Ready)
            {
                Write("probe_error", "场景纹理未建");
                return;
            }
            ++s_renderFrames;
            DockingSceneColor.ForFrame(s_renderFrames, out byte red, out byte green, out byte blue);
            string error;
            if (!s_scene.Render(red, green, blue, false, out error))
            {
                Write("probe_error", error);
                return;
            }
            s_textureFrame = s_renderFrames;
            Write("rendered_frame", s_renderFrames);
            Write("rendered_rgba", red + "," + green + "," + blue + ",255");
            Write("scene_passes", 1);
            Write("rt_handle", TextureHandle(s_scene.Texture));
            Write("rt_width", s_scene.Width);
            Write("rt_height", s_scene.Height);
            Write("render_frames_total", s_scene.RenderFrames);
        }

        private static GPUTexture DisplayedTexture()
        {
            return s_scene != null && s_scene.Ready ? s_scene.Texture : ZeroTexture();
        }

        /// <summary>红态①：可读回的全零纹理（场景从未渲染）。</summary>
        private static GPUTexture ZeroTexture()
        {
            if (s_zeroTexture != null)
            {
                return s_zeroTexture;
            }
            ScriptRenderBackend backend = Host.DockingRenderBackend();
            if (backend == null)
            {
                Write("probe_error", "渲染后端糖层取不到");
                return null;
            }
            s_zeroTexture = DockingProbeSupport.CreateReadableZeroTexture(backend, "SpikeZeroScene", 8u, 8u);
            if (s_zeroTexture == null)
            {
                Write("probe_error", "零纹理创建失败：" + backend.GetLastError());
                return null;
            }
            return s_zeroTexture;
        }

        private static ulong TextureHandle(GPUTexture texture)
        {
            return texture == null ? 0UL : (ulong)(long)texture.Token;
        }

        private static void Write(string key, object value)
        {
            string path = Environment.GetEnvironmentVariable(ReadingsVariable);
            if (string.IsNullOrEmpty(path))
            {
                return;
            }
            string text = key + "=" + Convert.ToString(value, CultureInfo.InvariantCulture) + "\n";
            try
            {
                File.AppendAllText(path, text, new UTF8Encoding(false));
            }
            catch (Exception)
            {
                // 读数写不进去不影响引擎行为；C++ 侧读不到会自己报错。
            }
        }
    }
}
