#pragma once
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <imgui.h>
#include <IMGUIContext/IImGui.h>

// IImGui 的引擎侧实现（imgui-editor-framework 1.2 / design D1）：逐个方法**直接转发** `ImGui::`，
// 持有显示侧回调对象和最近一次文本输入的提交结果。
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
		int64_t EmbeddedPress() override { return m_Press; }
		bool ItemHovered() override
		{
			if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) return false;
			if (m_Press >= 0) return true;
			// The cursor can move again before the UI draws the release frame.
			auto lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
			return m_Release.x >= lo.x && m_Release.y >= lo.y && m_Release.x < hi.x && m_Release.y < hi.y;
		}
		void StartPress() { m_Press = ++m_Serial; }
		void ReleasePress(ImVec2 point) { if (m_Press > 0) { m_Press = -m_Press; m_Release = point; } }
		void CancelPress() { m_Press = 0; }
		bool ItemActive() override { return ImGui::IsItemActive(); }
		bool InteractionCancelled() override { return m_Cancelled || ImGui::IsKeyPressed(ImGuiKey_Escape, false); }
		bool PrimaryDown() override { return ImGui::IsMouseDown(ImGuiMouseButton_Left); }
		ItemRect LastItemRect() override
		{
			ImVec2 const origin = ImGui::GetMainViewport()->Pos;
			ImVec2 const lo = ImGui::GetItemRectMin();
			ImVec2 const size = ImGui::GetItemRectSize();
			return { lo.x - origin.x, lo.y - origin.y, size.x, size.y };
		}
		bool BeginMainMenuBar() override { return ImGui::BeginMainMenuBar(); }
		void EndMainMenuBar() override { ImGui::EndMainMenuBar(); }
		bool BeginMenu(castl::string const& label, bool enabled) override
		{
			RegisterUtf8Glyphs(label);
			return ImGui::BeginMenu(label.c_str(), enabled);
		}
		void EndMenu() override { ImGui::EndMenu(); }
		bool MenuItem(castl::string const& label, bool selected, bool enabled) override
		{
			RegisterUtf8Glyphs(label);
			return ImGui::MenuItem(label.c_str(), nullptr, selected, enabled);
		}
		void Separator() override { ImGui::Separator(); }
		void BeginDisabled(bool disabled) override { ImGui::BeginDisabled(disabled); }
		void EndDisabled() override { ImGui::EndDisabled(); }
		bool BeginTopBar(castl::string const& id, float height) override;
		void EndTopBar() override;
		void SetCursorPosX(float x) override { ImGui::SetCursorPosX(x); }
		float ContentRegionWidth() override { return ImGui::GetContentRegionAvail().x; }
		void FocusWindow(castl::string const& name) override
		{
			if (!name.empty()) ImGui::SetWindowFocus(name.c_str());
		}
		void RequestResetDockLayout() override;
		bool WantTextInput() override { return ImGui::GetIO().WantTextInput; }
		bool KeyChordPressed(int32_t glfwKey, bool ctrl, bool shift, bool alt) override;
		bool BeginDragDropTextSource(castl::string const& payloadType, castl::string const& payload, castl::string const& previewText) override
		{
			if (!IsValidDragDropType(payloadType)) return false;
			if (!ImGui::BeginDragDropSource(0)) return false;
			void const* dataPtr = payload.empty() ? nullptr : payload.data();
			ImGui::SetDragDropPayload(payloadType.c_str(), dataPtr, payload.size());
			if (!previewText.empty())
			{
				RegisterUtf8Glyphs(previewText);
				ImGui::TextUnformatted(previewText.c_str());
			}
			ImGui::EndDragDropSource();
			return true;
		}
		bool AcceptDragDropTextTarget(castl::string const& payloadType) override
		{
			if (!IsValidDragDropType(payloadType)) return false;
			if (!ImGui::BeginDragDropTarget()) return false;
			bool accepted = false;
			if (ImGuiPayload const* p = ImGui::AcceptDragDropPayload(payloadType.c_str()))
			{
				if (p->Data && p->DataSize > 0)
					m_AcceptedText.assign(static_cast<char const*>(p->Data), static_cast<size_t>(p->DataSize));
				else
					m_AcceptedText.clear();
				accepted = true;
			}
			ImGui::EndDragDropTarget();
			return accepted;
		}
		void Indent(float width) override
		{
			if (std::isfinite(width) && width > 0.0f) ImGui::Indent(width);
		}
		void Unindent(float width) override
		{
			if (std::isfinite(width) && width > 0.0f) ImGui::Unindent(width);
		}
		uint32_t KeyModifiers() override
		{
			ImGuiIO const& io = ImGui::GetIO();
			uint32_t mods = kKeyModNone;
			if (io.KeyCtrl || ImGui::IsKeyDown(ImGuiKey_LeftCtrl) || ImGui::IsKeyDown(ImGuiKey_RightCtrl))
				mods |= kKeyModCtrl;
			if (io.KeyShift || ImGui::IsKeyDown(ImGuiKey_LeftShift) || ImGui::IsKeyDown(ImGuiKey_RightShift))
				mods |= kKeyModShift;
			if (io.KeyAlt || ImGui::IsKeyDown(ImGuiKey_LeftAlt) || ImGui::IsKeyDown(ImGuiKey_RightAlt))
				mods |= kKeyModAlt;
			return mods;
		}
		void CancelInteraction() { m_Cancelled = true; }
		void EndInputFrame() { m_Cancelled = false; if (m_Press < 0) CancelPress(); }

		void SetContext(IMGUIContext* context) { m_Context = context; }
		bool Begin(castl::string const& name, int32_t flags) override
		{
			RegisterUtf8Glyphs(name);
			return ImGui::Begin(name.c_str(), nullptr, static_cast<ImGuiWindowFlags>(flags));
		}

		void End() override
		{
			ImGui::End();
		}

		bool Button(castl::string const& label) override
		{
			RegisterUtf8Glyphs(label);
			return ImGui::Button(label.c_str());
		}

		void Text(castl::string const& text) override
		{
			RegisterUtf8Glyphs(text);
			// 用 TextUnformatted 而不是 Text("%s", …)：标签里出现 '%' 时不会被当格式串。
			ImGui::TextUnformatted(text.c_str());
		}

		void TextWrapped(castl::string const& text) override
		{
			RegisterUtf8Glyphs(text);
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextUnformatted(text.c_str());
			ImGui::PopTextWrapPos();
		}

		bool Checkbox(castl::string const& label, bool value) override
		{
			RegisterUtf8Glyphs(label);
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
			RegisterUtf8Glyphs(label);
			BeginInput(label);
			ImGui::InputFloat("##value", &value);
			ImGui::PopID();
			return value;
		}

		bool Selectable(castl::string const& label, bool selected) override
		{
			RegisterUtf8Glyphs(label);
			return ImGui::Selectable(label.c_str(), selected);
		}

		void SameLine() override { ImGui::SameLine(); }
		void SeparatorText(castl::string const& label) override
		{
			RegisterUtf8Glyphs(label);
			ImGui::SeparatorText(label.c_str());
		}

		bool InputTextOnEnter(castl::string const& label, castl::string const& value) override
		{
			RegisterUtf8Glyphs(label);
			RegisterUtf8Glyphs(value);
			BeginInput(label);
			m_AcceptedText = value;
			auto resize = [](ImGuiInputTextCallbackData* data) {
				auto& text = *static_cast<castl::string*>(data->UserData);
				text.resize(data->BufTextLen);
				data->Buf = text.data();
				return 0;
			};
			bool accepted = ImGui::InputText("##text", m_AcceptedText.data(),
				m_AcceptedText.capacity() + 1, ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_EnterReturnsTrue,
				resize, &m_AcceptedText);
			RegisterUtf8Glyphs(m_AcceptedText);
			ImGui::PopID();
			if (!accepted) m_AcceptedText.clear();
			return accepted;
		}

		bool InputText(castl::string const& label, castl::string const& value) override
		{
			RegisterUtf8Glyphs(label);
			RegisterUtf8Glyphs(value);
			BeginInput(label);
			m_AcceptedText = value;
			auto resize = [](ImGuiInputTextCallbackData* data) {
				auto& text = *static_cast<castl::string*>(data->UserData);
				text.resize(data->BufTextLen);
				data->Buf = text.data();
				return 0;
			};
			bool changed = ImGui::InputText("##text", m_AcceptedText.data(),
				m_AcceptedText.capacity() + 1, ImGuiInputTextFlags_CallbackResize,
				resize, &m_AcceptedText);
			RegisterUtf8Glyphs(m_AcceptedText);
			ImGui::PopID();
			return changed;
		}

		castl::string AcceptedText() const override { return m_AcceptedText; }

		ColorValue ColorEdit(castl::string const& label, ColorValue value, bool alpha) override
		{
			RegisterUtf8Glyphs(label);
			float rgba[] = {value.r, value.g, value.b, value.a};
			auto flags = ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_Float;
			if (!alpha) flags |= ImGuiColorEditFlags_NoAlpha;
			if (ImGui::ColorEdit4(label.c_str(), rgba, flags))
				return {rgba[0], rgba[1], rgba[2], alpha ? rgba[3] : value.a};
			return value;
		}

		float SliderFloat(castl::string const& label, float value, float minimum, float maximum) override
		{
			RegisterUtf8Glyphs(label);
			BeginInput(label);
			double v = value, lo = minimum, hi = maximum;
			ImGui::SliderScalar("##slider", ImGuiDataType_Double, &v, &lo, &hi, "%.4g",
				ImGuiSliderFlags_NoInput | ImGuiSliderFlags_NoRoundToFormat);
			ImGui::PopID();
			return static_cast<float>(v);
		}

		int32_t SliderInt(castl::string const& label, int32_t value, int32_t minimum, int32_t maximum) override
		{
			RegisterUtf8Glyphs(label);
			BeginInput(label);
			ImS64 v = value, lo = minimum, hi = maximum;
			ImGui::SliderScalar("##slider", ImGuiDataType_S64, &v, &lo, &hi, nullptr, ImGuiSliderFlags_NoInput);
			ImGui::PopID();
			return static_cast<int32_t>(v);
		}

		void SetNextWindowInitialSize(float width, float height) override
		{
			if (std::isfinite(width) && std::isfinite(height) && width > 0.0f && height > 0.0f)
				ImGui::SetNextWindowSize(ImVec2(width, height), ImGuiCond_FirstUseEver);
		}

		bool IsWindowFocused() override
		{
			return ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
		}

		void ProgressBar(float fraction, castl::string const& overlay) override
		{
			if (!overlay.empty()) RegisterUtf8Glyphs(overlay);
			float f = std::isfinite(fraction) ? fraction : 0.0f;
			float clamped = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
			ImGui::ProgressBar(clamped, ImVec2(-1.0f, 0.0f), overlay.empty() ? nullptr : overlay.c_str());
		}

		bool BeginTable(castl::string const& id, int32_t columns) override
		{
			if (columns <= 0) return false;
			RegisterUtf8Glyphs(id);
			ImGuiTableFlags flags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_BordersOuterH |
				ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;
			return ImGui::BeginTable(id.c_str(), columns, flags);
		}

		void TableNextRow() override { ImGui::TableNextRow(); }
		bool TableNextColumn() override { return ImGui::TableNextColumn(); }
		void EndTable() override { ImGui::EndTable(); }

		int32_t StackedBarChart(
			castl::string const& id,
			float height,
			float maxValue,
			float refLineA,
			float refLineB,
			int32_t selectedIndex,
			castl::string const& seriesData) override
		{
			float const h = (std::isfinite(height) && height > 24.0f) ? height : 140.0f;
			float const availW = ImGui::GetContentRegionAvail().x;
			float const w = (std::isfinite(availW) && availW > 40.0f) ? availW : 40.0f;

			ImVec2 const p0 = ImGui::GetCursorScreenPos();
			ImVec2 const p1(p0.x + w, p0.y + h);

			ImGui::InvisibleButton(id.c_str(), ImVec2(w, h));
			bool const hovered = ImGui::IsItemHovered();
			bool const clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);

			ImDrawList* dl = ImGui::GetWindowDrawList();
			dl->AddRectFilled(p0, p1, IM_COL32(20, 23, 29, 255), 4.0f);
			dl->AddRect(p0, p1, IM_COL32(62, 70, 86, 255), 4.0f);

			// Parse compact semicolon-delimited bars, each with up to 4 comma-delimited floats.
			struct Bar { float s[4]{}; float total = 0.0f; };
			constexpr int kMaxBars = 320;
			Bar bars[kMaxBars];
			int barCount = 0;
			float peak = (std::isfinite(maxValue) && maxValue > 1.0f) ? maxValue : 1.0f;

			char const* ptr = seriesData.c_str();
			char const* end = ptr + seriesData.size();
			while (ptr < end && barCount < kMaxBars)
			{
				Bar b{};
				int si = 0;
				while (ptr < end && *ptr != ';')
				{
					char* next = nullptr;
					float v = std::strtof(ptr, &next);
					if (next == ptr)
					{
						while (ptr < end && *ptr != ',' && *ptr != ';') ++ptr;
					}
					else
					{
						if (si < 4 && v > 0.0f && std::isfinite(v))
						{
							b.s[si] = v;
							b.total += v;
						}
						ptr = next;
					}
					++si;
					if (ptr < end && *ptr == ',') ++ptr;
				}
				if (ptr < end && *ptr == ';') ++ptr;
				if (b.total > peak) peak = b.total;
				bars[barCount++] = b;
			}

			float const padX = 4.0f;
			float const padTop = 6.0f;
			float const padBot = 4.0f;
			float const plotW = (w - padX * 2.0f) > 1.0f ? (w - padX * 2.0f) : 1.0f;
			float const plotH = (h - padTop - padBot) > 1.0f ? (h - padTop - padBot) : 1.0f;
			float const yBottom = p1.y - padBot;

			static ImU32 const kSeriesColors[4] = {
				IM_COL32(77, 163, 255, 235),  // Series 0: Blue (Script)
				IM_COL32(76, 217, 123, 235),  // Series 1: Green (GPUExecute)
				IM_COL32(184, 124, 255, 235), // Series 2: Purple (ImGui)
				IM_COL32(148, 163, 184, 220), // Series 3: Slate (Window/Other)
			};

			int32_t hoveredIdx = -1;
			int32_t clickedIdx = -1;
			if (barCount > 0)
			{
				float const stepX = plotW / static_cast<float>(barCount);
				float const barGap = stepX > 3.0f ? 1.0f : 0.0f;
				if (hovered)
				{
					float relX = ImGui::GetIO().MousePos.x - (p0.x + padX);
					int idx = static_cast<int>(relX / stepX);
					if (idx >= 0 && idx < barCount)
					{
						hoveredIdx = idx;
						if (clicked) clickedIdx = idx;
					}
				}

				for (int i = 0; i < barCount; ++i)
				{
					float const x0 = p0.x + padX + static_cast<float>(i) * stepX;
					float const x1 = (x0 + stepX - barGap) > (x0 + 1.0f) ? (x0 + stepX - barGap) : (x0 + 1.0f);
					float curY = yBottom;
					for (int k = 0; k < 4; ++k)
					{
						float v = bars[i].s[k];
						if (v <= 0.0f) continue;
						float segH = (v / peak) * plotH;
						float topY = curY - segH;
						if (topY < p0.y + padTop) topY = p0.y + padTop;
						dl->AddRectFilled(ImVec2(x0, topY), ImVec2(x1, curY), kSeriesColors[k]);
						curY = topY;
					}
					if (i == selectedIndex)
					{
						dl->AddRectFilled(ImVec2(x0, p0.y + padTop), ImVec2(x1, yBottom), IM_COL32(255, 215, 64, 55));
						dl->AddRect(ImVec2(x0, p0.y + padTop), ImVec2(x1, yBottom), IM_COL32(255, 215, 64, 240), 0.0f, 0, 1.5f);
					}
					else if (i == hoveredIdx)
					{
						dl->AddRectFilled(ImVec2(x0, p0.y + padTop), ImVec2(x1, yBottom), IM_COL32(255, 255, 255, 36));
					}
				}
			}

			auto drawRefLine = [&](float val, ImU32 col) {
				if (!std::isfinite(val) || val <= 0.0f || val > peak) return;
				float const y = yBottom - (val / peak) * plotH;
				dl->AddLine(ImVec2(p0.x + padX, y), ImVec2(p1.x - padX, y), col, 1.0f);
				char label[32];
				std::snprintf(label, sizeof(label), "%.2f", val);
				dl->AddText(ImVec2(p0.x + padX + 4.0f, y - 13.0f), col, label);
			};
			drawRefLine(refLineA, IM_COL32(120, 220, 150, 175));
			drawRefLine(refLineB, IM_COL32(255, 130, 100, 175));

			if (hoveredIdx >= 0 && hoveredIdx < barCount)
			{
				Bar const& hb = bars[hoveredIdx];
				ImGui::SetTooltip("#%d: %.2f (%.2f / %.2f / %.2f / %.2f)",
					hoveredIdx, hb.total, hb.s[0], hb.s[1], hb.s[2], hb.s[3]);
			}
			return clickedIdx;
		}

	private:
		void RegisterUtf8Glyphs(std::string_view utf8) const;
		static bool IsValidDragDropType(castl::string const& payloadType)
		{
			return !payloadType.empty() && payloadType[0] != '_' && payloadType.size() <= 31 &&
			       payloadType.find('\0') == castl::string::npos;
		}

		static void BeginInput(castl::string const& label)
		{
			// Align the property name before its editor. Keep the full label (including
			// the entity ID suffix) as the ID scope when two visible names are identical.
			ImGui::PushID(label.c_str());
			auto const hidden = label.find("##");
			if (hidden != 0 && !label.empty())
			{
				ImGui::AlignTextToFramePadding();
				auto end = label.c_str() + (hidden == label.npos ? label.size() : hidden);
				float width = ImGui::CalcTextSize(label.c_str(), end).x + ImGui::GetStyle().ItemSpacing.x;
				bool fits = width + ImGui::GetFrameHeight() * 2 <= ImGui::GetContentRegionAvail().x;
				if (!fits) ImGui::PushTextWrapPos(0.0f);
				ImGui::TextUnformatted(label.c_str(), end);
				if (!fits) ImGui::PopTextWrapPos();
				else ImGui::SameLine();
			}
			ImGui::SetNextItemWidth(-1);
		}

		bool m_Cancelled{};
		ImVec2 m_Release{};
		int64_t m_Serial{}, m_Press{};
		castl::string m_AcceptedText;
		IMGUIContext* m_Context = nullptr;
	};
}
