#pragma once
#include <CASTL/CAString.h>
#include <CASTL/CASharedPtr.h>
#include <stdint.h>
#include <CodeGenMeta.h>
#include <GPUTexture.h>

// C# 可调的 ImGui 窄面。
//
// 定位：这是**正向**绑定接口（引擎实现、C# 调）。首批五方法（`imgui-editor-framework`）为
//   Begin(标题, flags) -> 是否展开 / End() / Button(标签) -> 是否点击 /
//   Text(文本) / Checkbox(标签, 当前值) -> 新值；
// `imgui-docking-sceneview`（design D1/D3）把表面扩为**六方法**，新增
//   `SceneView(标题, sceneId, 外部纹理) -> SceneViewRect`（本文件里「只收五方法」的旧约束到此
//   superseded —— 不要再按那句话拒绝新的 ImGui 方法；仍不许把 docking / 反向回调塞进这个头：
//   docking 全在 IMGUIContext 的 C++ 侧，反向帧回调在 IImGuiUI）。
//
// 形状约定（全部落在生成器现有投影矩阵里，本批不改生成器）：
//   * `castl::string` 入参走 UTF-8 两段（`char const*` + 长度）；
//   * `int32_t` flags 按 `int32` 过界（ImGui 的 `ImGuiWindowFlags` 是 int 位掩码）；
//   * `bool` 返回按 `int32` 过界；
//   * `Checkbox` 的 `bool*` 出参改成**按值入、按新值返回**（出参 → 返回），
//     所以托管表面是 `bool Checkbox(string label, bool value)`，返回值就是勾选后的值。
//
// SceneView 的形状（imgui-docking-sceneview design D3，实测见代码生成器探针）：
//   * 外部纹理按**对象句柄**过界 ⇒ 入参必须是 `castl::shared_ptr<GPUTexture> const&`，托管表面收
//     生成的 `GPUTexture` 对象。**不是**裸接口 `GPUTexture const&`：生成器把它当镜像记录、直接
//     拒绝（"找不到类型定义"），也不返回值类。
//   * 返回值是**纯标量记录** `SceneViewRect`（内容区矩形、可见性及鼠标导航增量）⇒ 生成器出
//     C 镜像（bool 一字节）+ 逐字段布局自检。**不能用** `cawindow::FloatRect`：它是
//     `cacore::Rect<float>` 的别名（typedef/模板实例），返回位置的记录镜像按短名查定义、查不到
//     （同样实测拒绝）。
namespace imgui_display
{
	// SceneView 返回的活窗内容区矩形（左上角 + 宽高，单位是 ImGui 的主视口坐标）。
	// 四个 float + 一个可见性位、标准布局：生成器按公开记录出 C 镜像与托管同名记录（bool 字段在镜像里
	// 一字节、托管 C 形状里是 byte、公开记录里是 `[MarshalAs(UnmanagedType.I1)] bool`，逐字段偏移由
	// 生成的 static_assert 钉死）。
	//
	// `visible` = 本帧 `ImGui::Begin(标题)` 的返回值（dock-drop-retarget 1.3 / design D4）：窗口是节点里
	// **被选中的页签**时为 true；被并入节点但页签未选中（`DockTabIsVisible=false`）、折叠、裁剪时为 false。
	// C# 侧据它写 `cef_tab_visible` 读数并隔离输入（不可见时不转发鼠标），不另开 C++ 读数通道。
	inline constexpr uint32_t kSceneViewNavNone = 0u;
	inline constexpr uint32_t kSceneViewNavHovered = 1u << 0;
	inline constexpr uint32_t kSceneViewNavFocused = 1u << 1;
	inline constexpr uint32_t kSceneViewNavRightHeld = 1u << 2;
	inline constexpr uint32_t kSceneViewNavFastModifier = 1u << 3;
	inline constexpr uint32_t kSceneViewNavSlowModifier = 1u << 4;
	inline constexpr uint32_t kSceneViewNavFrameSelectedPressed = 1u << 5;
	inline constexpr uint32_t kSceneViewNavLeftClicked = 1u << 6;
	inline constexpr uint32_t kSceneViewNavLeftDown = 1u << 7;
	inline constexpr uint32_t kSceneViewNavLeftPressed = 1u << 8;
	inline constexpr uint32_t kSceneViewNavLeftReleased = 1u << 9;
	inline constexpr uint32_t kSceneViewNavCancelPressed = 1u << 10;
	inline constexpr uint32_t kSceneViewNavToolTranslate = 1u << 11;
	inline constexpr uint32_t kSceneViewNavToolRotate = 1u << 12;
	inline constexpr uint32_t kSceneViewNavToolScale = 1u << 13;

	inline constexpr uint32_t kKeyModNone = 0u;
	inline constexpr uint32_t kKeyModCtrl = 1u << 0;
	inline constexpr uint32_t kKeyModShift = 1u << 1;
	inline constexpr uint32_t kKeyModAlt = 1u << 2;

	struct SceneViewRect
	{
		float x;
		float y;
		float width;
		float height;
		bool visible;
		float orbitX, orbitY;
		float panX, panY;
		float zoom;
		int32_t pointerEvents, wheelEvents;
		float altOrbitX, altOrbitY;
		float moveRight, moveUp, moveForward;
		float deltaSeconds;
		float pointerX, pointerY;
		uint32_t navFlags;
	};

	struct ColorValue
	{
		float r, g, b, a;
	};

	struct ItemRect
	{
		float x, y, width, height;
	};

	CA_BIND()
	class IImGui
	{
	public:
		virtual ~IImGui() {}

		// 开一个窗口；返回 true = 窗口展开（false 时仍必须配对调用 End）。
		// flags 原样交给 `ImGui::Begin`（0 = 默认窗口标志）。
		virtual bool Begin(castl::string const& name, int32_t flags) = 0;

		// 收一个窗口（与 Begin 必须配对）。
		virtual void End() = 0;

		// 一个按钮；返回 true = 本帧发生了"按下并在按钮内释放"的点击。
		virtual bool Button(castl::string const& label) = 0;

		// 一行文本（按未格式化的原文显示，不把文本当 printf 格式串）。
		virtual void Text(castl::string const& text) = 0;

		// 一个复选框：`value` 是当前值，返回勾选后的新值（真转发 `ImGui::Checkbox`）。
		virtual bool Checkbox(castl::string const& label, bool value) = 0;

		// 一个 SceneView 窗口（第六方法，imgui-docking-sceneview design D3）：
		//   * 用 `title` 开窗（窗口名是 C++ DockBuilder 默认布局的分配键，契约名见 IMGUIContext.cpp）；
		//   * 把 `tex` 绑成采样纹理、铺满窗口内容区显示（外部 GPUTexture，后端全局登记、跨图共享）；
		//   * 记录活窗内容区矩形与 `id`（scene index），返回值就是该矩形。
		// rect 宽或高 <= 0（折叠窗 / 零尺寸节点）时显式跳过绘制 + 日志标记，MUST NOT 静默改绑字体纹理；
		// 返回值仍是内容区矩形（可能宽高 <= 0）。
		virtual SceneViewRect SceneView(castl::string const& title, int32_t id,
			castl::shared_ptr<graphics_backend::GPUTexture> const& tex) = 0;

		virtual float InputFloat(castl::string const& label, float value) = 0;
		virtual bool Selectable(castl::string const& label, bool selected) = 0;
		virtual void SameLine() = 0;
		virtual void SeparatorText(castl::string const& label) = 0;

		// Enter commits. Read the accepted UTF-8 text before the next InputTextOnEnter.
		virtual bool InputTextOnEnter(castl::string const& label, castl::string const& value) = 0;
		// Live edit text input. Returns true on edit; read updated UTF-8 text via AcceptedText().
		virtual bool InputText(castl::string const& label, castl::string const& value) = 0;
		virtual castl::string AcceptedText() const = 0;
		virtual ColorValue ColorEdit(castl::string const& label, ColorValue value, bool alpha) = 0;
		virtual float SliderFloat(castl::string const& label, float value, float minimum, float maximum) = 0;
		virtual int32_t SliderInt(castl::string const& label, int32_t value, int32_t minimum, int32_t maximum) = 0;
		virtual void TextWrapped(castl::string const& text) = 0;

		// Embedded primary press serial. Positive while held, negated for its release frame, zero on cancel.
		virtual int64_t EmbeddedPress() = 0;
		virtual bool ItemHovered() = 0;
		virtual bool ItemActive() = 0;
		virtual bool InteractionCancelled() = 0;
		virtual bool PrimaryDown() = 0;
		virtual ItemRect LastItemRect() = 0;
		virtual bool BeginMainMenuBar() = 0;
		virtual void EndMainMenuBar() = 0;
		virtual bool BeginMenu(castl::string const& label, bool enabled) = 0;
		virtual void EndMenu() = 0;
		virtual bool MenuItem(castl::string const& label, bool selected, bool enabled) = 0;
		virtual void Separator() = 0;
		virtual void BeginDisabled(bool disabled) = 0;
		virtual void EndDisabled() = 0;
		virtual bool BeginTopBar(castl::string const& id, float height) = 0;
		virtual void EndTopBar() = 0;
		virtual void SetCursorPosX(float x) = 0;
		virtual float ContentRegionWidth() = 0;
		virtual void FocusWindow(castl::string const& name) = 0;
		virtual void RequestResetDockLayout() = 0;
		virtual bool WantTextInput() = 0;
		virtual bool KeyChordPressed(int32_t glfwKey, bool ctrl, bool shift, bool alt) = 0;
		virtual bool BeginDragDropTextSource(castl::string const& payloadType, castl::string const& payload, castl::string const& previewText) = 0;
		virtual bool AcceptDragDropTextTarget(castl::string const& payloadType) = 0;
		virtual void Indent(float width) = 0;
		virtual void Unindent(float width) = 0;
		virtual uint32_t KeyModifiers() = 0;

		// Generic layout, focus, progress, table, and stacked bar chart primitives (zero domain coupling).
		virtual void SetNextWindowInitialSize(float width, float height) = 0;
		virtual bool IsWindowFocused() = 0;
		virtual void ProgressBar(float fraction, castl::string const& overlay) = 0;
		virtual bool BeginTable(castl::string const& id, int32_t columns) = 0;
		virtual void TableNextRow() = 0;
		virtual bool TableNextColumn() = 0;
		virtual void EndTable() = 0;
		// Renders a multi-series stacked bar chart (up to 4 series per bar, semicolon-delimited bars,
		// comma-delimited floats) with two reference lines. Returns clicked bar index [0..N-1] or -1.
		virtual int32_t StackedBarChart(
			castl::string const& id,
			float height,
			float maxValue,
			float refLineA,
			float refLineB,
			int32_t selectedIndex,
			castl::string const& seriesData) = 0;
	};
}
