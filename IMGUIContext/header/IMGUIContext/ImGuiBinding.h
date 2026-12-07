#pragma once
#include <imgui.h>
#include <IMGUIContext/IImGui.h>

// IImGui 的引擎侧实现（imgui-editor-framework 1.2 / design D1）：逐个方法**直接转发** `ImGui::`，
// 自己不留状态、不做缓存（唯一例外：`SceneView` 要回调 IMGUIContext 的显示侧，所以持有它的指针）。
// C# 经 CodeGen 生成的函数表（`imgui_display__IImGui.Bindings.cpp`）调到这里的虚方法；实例由
// `IMGUIContext::Init` 经 `IScriptHost::SetInterfaceInstance` 登记，托管侧再用 `get_interface_api`
// 按编号取表 + 取实例指针。
//
// 红态约定（tasks 2.1）：把 `Button` 改成 `return false;`（或 `Checkbox` 改成 `return value;`）
// 必须让 `TestImGuiBinding` 变红 —— 所以这里每个方法都只做转发，任何"自己判断点击"的写法都会
// 让那条验收失去意义。
namespace imgui_display
{
	// 前向声明：`SceneView` 的实现要回调 IMGUIContext 的显示侧（开窗 / 绑纹理 / 记录矩形），
	// 而 IMGUIContext.h 在本头之后才定义完整类 —— 所以实现放 IMGUIContext.cpp，这里只声明。
	class IMGUIContext;

	class ImGuiBinding final : public IImGui
	{
	public:
		// 注入 IMGUIContext 指针（IMGUIContext::Init 里调一次）：只有 SceneView 需要它
		// （其余五个方法都是无状态转发，不经过它）。
		void SetContext(IMGUIContext* context) { m_Context = context; }
		bool Begin(castl::string const& name, int32_t flags) override
		{
			return ImGui::Begin(name.c_str(), nullptr, static_cast<ImGuiWindowFlags>(flags));
		}

		void End() override
		{
			ImGui::End();
		}

		bool Button(castl::string const& label) override
		{
			return ImGui::Button(label.c_str());
		}

		void Text(castl::string const& text) override
		{
			// 用 TextUnformatted 而不是 Text("%s", …)：标签里出现 '%' 时不会被当格式串。
			ImGui::TextUnformatted(text.c_str());
		}

		bool Checkbox(castl::string const& label, bool value) override
		{
			bool checked = value;
			ImGui::Checkbox(label.c_str(), &checked);
			return checked;
		}

		// 第六方法（imgui-docking-sceneview 4.1 / design D3）：记录窗矩形 + scene index、把外部
		// GPUTexture 绑采样显示、返回活窗内容区矩形。实现委托 IMGUIContext::DrawSceneView（见 .cpp）：
		// 直接转发 ImGui 拿不到"图内采样绑定"与"窗口矩形"这条链路。
		SceneViewRect SceneView(castl::string const& title, int32_t id,
			castl::shared_ptr<graphics_backend::GPUTexture> const& tex) override;

		float InputFloat(castl::string const& label, float value) override
		{
			// Align the property name before its editor. Keep the full label (including
			// the entity ID suffix) as the ID scope when two visible names are identical.
			ImGui::PushID(label.c_str());
			auto const hidden = label.find("##");
			if (hidden != 0 && !label.empty())
			{
				ImGui::AlignTextToFramePadding();
				ImGui::TextUnformatted(label.c_str(), label.c_str() + (hidden == label.npos ? label.size() : hidden));
				ImGui::SameLine();
			}
			ImGui::SetNextItemWidth(-1);
			ImGui::InputFloat("##value", &value);
			ImGui::PopID();
			return value;
		}

		bool Selectable(castl::string const& label, bool selected) override
		{
			return ImGui::Selectable(label.c_str(), selected);
		}

		void SameLine() override { ImGui::SameLine(); }
		void SeparatorText(castl::string const& label) override { ImGui::SeparatorText(label.c_str()); }

	private:
		IMGUIContext* m_Context = nullptr;
	};
}
