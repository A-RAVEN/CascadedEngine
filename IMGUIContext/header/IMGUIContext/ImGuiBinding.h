#pragma once
#include <imgui.h>
#include <IMGUIContext/IImGui.h>

// IImGui 的引擎侧实现（imgui-editor-framework 1.2 / design D1）：逐个方法**直接转发** `ImGui::`，
// 自己不留状态、不做缓存。C# 经 CodeGen 生成的函数表（`imgui_display__IImGui.Bindings.cpp`）调到
// 这里的虚方法；实例由 `IMGUIContext::Init` 经 `IScriptHost::SetInterfaceInstance` 登记，
// 托管侧再用 `get_interface_api` 按编号取表 + 取实例指针。
//
// 红态约定（tasks 2.1）：把 `Button` 改成 `return false;`（或 `Checkbox` 改成 `return value;`）
// 必须让 `TestImGuiBinding` 变红 —— 所以这里每个方法都只做转发，任何"自己判断点击"的写法都会
// 让那条验收失去意义。
namespace imgui_display
{
	class ImGuiBinding final : public IImGui
	{
	public:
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
	};
}
