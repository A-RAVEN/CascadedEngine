	auto& style = ImGui::GetStyle();
	float const line = ImGui::GetFontSize() + style.ItemSpacing.y;
	float const control = line + 2 * style.FramePadding.y;
	float const section = line + 2 * style.SeparatorTextPadding.y;
	auto clickRow = [&](char const* title, float x, float y) {
		auto window = panelOrigin(title);
		frameHost.syntheticMouse = true;
		frameHost.mouseX = window.x + x;
		frameHost.mouseY = window.y + y;
		auto origin = ImGui::GetMainViewport()->Pos;
		cawindow::WindowEvent pointer{cawindow::InputKind::Move};
		pointer.x = frameHost.mouseX - origin.x;
		pointer.y = frameHost.mouseY - origin.y;
		frameHost.mouseDown = false; sendInput(pointer); runFrames(2);
		pointer.kind = cawindow::InputKind::Button;
		pointer.action = 1; frameHost.mouseDown = true; sendInput(pointer); runFrames(1);
		pointer.action = 0; frameHost.mouseDown = false; sendInput(pointer); runFrames(1);
		frameHost.syntheticMouse = false;
	};
	auto selectFirstEntity = [&]() { clickRow("Hierarchy", 14, section + ImGui::GetFontSize() / 2); };
	auto clickSave = [&]() { clickRow("Inspector", 14, line + control / 2); };
	auto clickClose = [&]() {
		float closeX = ImGui::CalcTextSize("保存").x + 2 * style.FramePadding.x + style.ItemSpacing.x + 12;
		clickRow("Inspector", closeX, line + control / 2);
	};
	auto clickConfirmation = [&](int index) { clickRow("Inspector", 14, line * 2 + (index + .5f) * control); };
	auto replaceInput = [&](char const* value, bool pressEnter = true) {
		auto key = [&](int code, int action, int mods) {
			cawindow::WindowEvent event{cawindow::InputKind::Key};
			event.key = event.physicalKey = code; event.action = action; event.mods = mods;
			sendInput(event);
		};
		key(CA_KEY_LEFT_CONTROL, 1, 2); key('A', 1, 2); runFrames(1);
		key('A', 0, 2); key(CA_KEY_LEFT_CONTROL, 0, 0); runFrames(1);
		for (char c : std::string(value)) {
			cawindow::WindowEvent event{cawindow::InputKind::Character}; event.key = c; sendInput(event);
		}
		runFrames(1);
		if (!pressEnter) return;
		key(CA_KEY_ENTER, 1, 0); runFrames(1);
		key(CA_KEY_ENTER, 0, 0); runFrames(2);
	};
	auto setCoordinate = [&](int axis, char const* value, bool pressEnter = true) {
		clickRow("Inspector", 44, line + control + section + (axis + .5f) * control);
		replaceInput(value, pressEnter);
	};
